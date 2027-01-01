// shell32.dll, shlwapi.dll, comdlg32.dll
#include "k32.h"
#define SH(n, c) KAPI("shell32.dll", n, c)
#define LW(n, c) KAPI("shlwapi.dll", n, c)
#define CD(n, c) KAPI("comdlg32.dll", n, c)

u32 k_malloc_obj();
u32 k_cocreate(u32 clsid, u32 outer, u32 iid, u32 out);
static u32 uapi(const char* n, std::initializer_list<u32> v) { u32 f = api_find("user32.dll", n); return f ? k_guest(f, v) : 0; }
static std::string fname(const std::string& p) { size_t s = p.find_last_of("\\/:"); return s == p.npos ? p : p.substr(s + 1); }
static std::string fext(const std::string& p) { std::string f = fname(p); size_t d = f.rfind('.'); return d == f.npos ? "" : f.substr(d); }
static std::string pjoin(std::string a, const std::string& b) {
    if (b.empty()) return a;
    if (a.empty()) return b;
    if (a.back() != '\\' && b[0] != '\\') a += '\\'; else if (a.back() == '\\' && b[0] == '\\') a.pop_back();
    return a + b;
}
static void mkdirs(const std::string& p) {
    std::string f = vfs_full(p); VEntry e;
    if (f[0] == 'E' || vfs_stat(f, e)) return;
    vfs_mkdir(f);
}

// ---- ShellExecute ----
static u32 shell_exec(const std::string& verb, const std::string& file, const std::string& params, const std::string& dir, u32* proc) {
    logf("ShellExecute(%s, %s, %s, %s)", verb.c_str(), file.c_str(), params.c_str(), dir.c_str());
    std::string f = trim(file); if (f.size() > 1 && f[0] == '"') f = f.substr(1, f.find('"', 1) - 1);
    if (f.find("://") != f.npos || lower(f).starts_with("mailto:") || lower(f).starts_with("www.")) return 42;
    std::string e = lower(fext(f));
    if (e == ".exe" || e == ".com" || e.empty()) {
        VEntry ve; std::string full = !dir.empty() && f.find(':') == f.npos ? pjoin(dir, f) : f;
        if (e.empty() && vfs_stat(full, ve) && ve.dir) return 42;
        std::string cmd = "\"" + f + "\"" + (params.empty() ? "" : " " + params);
        u32 h = k_spawn(f, cmd, dir);
        if (!h) return 2;
        if (proc) *proc = h; else h_close(h);
        return 42;
    }
    VEntry ve; std::string full = !dir.empty() && f.find(':') == f.npos ? pjoin(dir, f) : f;
    if (!vfs_stat(full, ve) && k_search_path(f).empty()) return 2;
    return 42;  // documents: pretend they were opened
}
SH(ShellExecuteA, 6) { return shell_exec(gstr(a[1]), gstr(a[2]), gstr(a[3]), gstr(a[4]), nullptr); }
SH(ShellExecuteW, 6) { return shell_exec(wtoa(a[1]), wtoa(a[2]), wtoa(a[3]), wtoa(a[4]), nullptr); }
static u32 exec_ex(u32 p, bool w) {
    auto g = [&](u32 o) { u32 s = r32(p + o); return w ? wtoa(s) : std::string(gstr(s)); };
    u32 h = 0, r = shell_exec(g(12), g(16), g(20), g(24), r32(p + 4) & 0x40 ? &h : nullptr);
    w32(p + 32, r); w32(p + 56, h);
    return r > 32 ? 1 : k_err(r);
}
SH(ShellExecuteExA, 1) { return exec_ex(a[0], false); }
SH(ShellExecuteExW, 1) { return exec_ex(a[0], true); }
SH(ShellExecuteEx, 1) { return exec_ex(a[0], false); }
SH(FindExecutableA, 3) { gstrcpy(a[2], "C:\\WINDOWS\\NOTEPAD.EXE", 260); return 42; }

// ---- folders and ID lists ----
static std::string folder(u32 id) {
    switch (id & 0xff) {
    case 0x00: case 0x10: case 0x19: return "C:\\WINDOWS\\Desktop";
    case 0x02: case 0x17: return "C:\\WINDOWS\\Start Menu\\Programs";
    case 0x05: case 0x2e: return "C:\\My Documents";
    case 0x06: case 0x1f: return "C:\\WINDOWS\\Favorites";
    case 0x07: case 0x18: return "C:\\WINDOWS\\Start Menu\\Programs\\StartUp";
    case 0x08: return "C:\\WINDOWS\\Recent";
    case 0x09: return "C:\\WINDOWS\\SendTo";
    case 0x0b: case 0x16: return "C:\\WINDOWS\\Start Menu";
    case 0x0d: case 0x35: return "C:\\My Documents\\My Music";
    case 0x0e: case 0x37: return "C:\\My Documents\\My Videos";
    case 0x14: return "C:\\WINDOWS\\FONTS";
    case 0x15: case 0x2d: return "C:\\WINDOWS\\ShellNew";
    case 0x1a: case 0x1c: case 0x23: return "C:\\WINDOWS\\Application Data";
    case 0x20: return "C:\\WINDOWS\\Temporary Internet Files";
    case 0x21: return "C:\\WINDOWS\\Cookies";
    case 0x22: return "C:\\WINDOWS\\History";
    case 0x24: return "C:\\WINDOWS";
    case 0x25: case 0x29: return "C:\\WINDOWS\\SYSTEM";
    case 0x26: case 0x2a: return "C:\\Program Files";
    case 0x27: case 0x36: return "C:\\My Documents\\My Pictures";
    case 0x28: return "C:\\WINDOWS";
    case 0x2b: case 0x2c: return "C:\\Program Files\\Common Files";
    }
    return "";
}
static u32 pidl(const std::string& p) { u32 b = galloc(p.size() + 8); w16(b, p.size() + 3); memcpy(gptr(b + 2), p.c_str(), p.size()); return b; }
static std::string unpidl(u32 b) { return b && r16(b) > 2 ? std::string(gstr(b + 2)) : ""; }
SH(SHGetSpecialFolderLocation, 3) { std::string f = folder(a[1]); if (f.empty()) { w32(a[2], 0); return E_INVALIDARG_; } mkdirs(f); w32(a[2], pidl(f)); return 0; }
SH(SHGetFolderLocation, 5) { return k_call(api_SHGetSpecialFolderLocation, {a[0], a[1], a[4]}); }
SH(SHGetPathFromIDListA, 2) { std::string f = unpidl(a[0]); gstrcpy(a[1], f, 260); return !f.empty(); }
SH(SHGetPathFromIDList, 2) { std::string f = unpidl(a[0]); gstrcpy(a[1], f, 260); return !f.empty(); }
SH(SHGetPathFromIDListW, 2) { std::string f = unpidl(a[0]); atow(a[1], f, 260); return !f.empty(); }
static u32 fpath(u32 id, u32 out, bool w) { std::string f = folder(id); if (f.empty()) return E_INVALIDARG_; mkdirs(f); if (w) atow(out, f, 260); else gstrcpy(out, f, 260); return 0; }
SH(SHGetFolderPathA, 5) { return fpath(a[1], a[4], false); }
SH(SHGetFolderPathW, 5) { return fpath(a[1], a[4], true); }
SH(SHGetSpecialFolderPathA, 4) { return !fpath(a[2], a[1], false); }
SH(SHGetSpecialFolderPathW, 4) { return !fpath(a[2], a[1], true); }
SH(SHGetMalloc, 1) { w32(a[0], k_malloc_obj()); return 0; }
SH(SHAlloc, 1) { return galloc(a[0]); }
SH(SHFree, 1) { gfree(a[0]); return 0; }
SH(ILFree, 1) { gfree(a[0]); return 0; }
SH(SHCreateDirectoryExA, 3) { VEntry e; if (vfs_stat(gstr(a[1]), e)) return 183; return vfs_mkdir(gstr(a[1])) ? 0 : 5; }
SH(SHCreateDirectory, 2) { std::string p = wtoa(a[1]); VEntry e; if (vfs_stat(p, e)) return 183; return vfs_mkdir(p) ? 0 : 5; }
SH(SHCoCreateInstance, 5) {
    GBuf c(16);
    if (a[1]) memcpy(gptr(c), gptr(a[1]), 16); else if (k_call("CLSIDFromString", {a[0], c})) return 0x80040154;
    return k_cocreate(c, a[2], a[3], a[4]);
}
static u32 fileinfo(const Args& a, bool w) {
    u32 fl = a[4], o = a[2]; std::string p = fl & 8 ? unpidl(a[0]) : w ? wtoa(a[0]) : std::string(gstr(a[0]));
    VEntry e{}; bool dir;
    if (fl & 0x10) dir = a[1] & 0x10; else { if (!vfs_stat(p, e)) return 0; dir = e.dir; }
    if (fl & 0x2000) return 0;
    if (!o) return 1;
    memset(gptr(o), 0, w ? 692 : 352);
    if (fl & 0x100) w32(o, uapi("LoadIconA", {0, 32512}));
    if (fl & 0x800) w32(o + 8, dir ? 0x20000000 | 0x40000000 : 0x40000000);
    std::string x = fext(p), t = dir ? "File Folder" : x.size() > 1 ? upper(x.substr(1)) + " File" : "File";
    if (w) { atow(o + 12, fname(p), 260); atow(o + 532, t, 80); } else { gstrcpy(o + 12, fname(p), 260); gstrcpy(o + 272, t, 80); }
    return 1;
}
SH(SHGetFileInfoA, 5) { return fileinfo(a, false); }
SH(SHGetFileInfo, 5) { return fileinfo(a, false); }
SH(SHGetFileInfoW, 5) { return fileinfo(a, true); }

static std::vector<std::string> mlist(u32 p, bool w) {
    std::vector<std::string> v; if (!p) return v;
    for (;;) { std::string s = w ? wtoa(p) : std::string(gstr(p)); if (s.empty()) return v; p += (s.size() + 1) * (w ? 2 : 1); v.push_back(s); }
}
static bool rmrf(const std::string& p) {
    VEntry e; if (!vfs_stat(p, e)) return false;
    if (!e.dir) return vfs_delete(p);
    for (auto& k : vfs_list(p)) rmrf(pjoin(p, k.name));
    return vfs_rmdir(p);
}
static bool cprf(const std::string& s, const std::string& d) {
    VEntry e; if (!vfs_stat(s, e)) return false;
    if (!e.dir) return k_copy_file(s, d);
    vfs_mkdir(d); bool ok = true; for (auto& k : vfs_list(s)) ok &= cprf(pjoin(s, k.name), pjoin(d, k.name)); return ok;
}
static u32 fileop(u32 p, bool w) {
    u32 fn = r32(p + 4); auto from = mlist(r32(p + 8), w), to = mlist(r32(p + 12), w);
    w32(p + 20, 0); u32 err = 0;
    for (size_t i = 0; i < from.size(); i++) {
        std::string f = vfs_full(from[i]);
        std::vector<std::string> items;
        if (f.find_first_of("*?") != f.npos) {
            GStr pat(f); GBuf fd(320); u32 h = k_call("FindFirstFileA", {pat, fd});
            if (h != ~0u) { do { std::string n = gstr(fd + 44); if (n != "." && n != "..") items.push_back(f.substr(0, f.rfind('\\') + 1) + n); } while (k_call("FindNextFileA", {h, fd})); k_call("FindClose", {h}); }
        } else items.push_back(f);
        for (auto& it : items) {
            if (fn == 3) { if (!rmrf(it)) err = 2; continue; }
            if (to.empty()) return 87;
            std::string d = vfs_full(to[std::min(i, to.size() - 1)]); VEntry e;
            if (fn != 4 && vfs_stat(d, e) && e.dir) d = pjoin(d, fname(it));
            if (fn == 2) { if (!cprf(it, d)) err = 5; }
            else if (!vfs_move(it, d)) err = 5;
        }
    }
    return err;
}
SH(SHFileOperationA, 1) { return fileop(a[0], false); }
SH(SHFileOperation, 1) { return fileop(a[0], false); }
SH(SHFileOperationW, 1) { return fileop(a[0], true); }
SH(ExtractIconA, 3) { return 0; }
SH(CommandLineToArgvW, 2) {
    std::string c = wtoa(a[0]); std::vector<std::string> v; std::string t; bool q = false, any = false;
    for (char ch : c) {
        if (ch == '"') { q = !q; any = true; }
        else if (!q && (ch == ' ' || ch == '\t')) { if (any) v.push_back(t); t.clear(); any = false; }
        else { t += ch; any = true; }
    }
    if (any) v.push_back(t);
    u32 n = 4 * (v.size() + 1); for (auto& s : v) n += 2 * (s.size() + 1);
    u32 b = galloc(n), s = b + 4 * (v.size() + 1);
    for (size_t i = 0; i < v.size(); i++) { w32(b + 4 * i, s); atow(s, v[i], v[i].size() + 1); s += 2 * (v[i].size() + 1); }
    w32(a[1], v.size()); return b;
}
static u32 dllver(const Args& a) { u32 p = a[0]; w32(p + 4, 4); w32(p + 8, 72); w32(p + 12, 3110); w32(p + 16, 1); return 0; }
SH(DllGetVersion, 1) { return dllver(a); }
KSTUBS(sh, "shell32.dll", {"DragAcceptFiles", 2, 0}, {"DragFinish", 1, 0}, {"DragQueryFileA", 4, 0}, {"DragQueryFile", 4, 0}, {"DragQueryFileW", 4, 0},
    {"DragQueryPoint", 2, 0}, {"SHAppBarMessage", 2, 0}, {"Shell_NotifyIconA", 2, 1}, {"Shell_NotifyIcon", 2, 1}, {"Shell_NotifyIconW", 2, 1},
    {"SHChangeNotify", 4, 0}, {"SHAddToRecentDocs", 2, 0}, {"ExtractIconExA", 5, 0}, {"ExtractIcon", 3, 0}, {"ExtractIconW", 3, 0},
    {"SHBrowseForFolderA", 1, 0}, {"SHBrowseForFolder", 1, 0}, {"SHBrowseForFolderW", 1, 0}, {"ShellAboutA", 4, 1}, {"IsUserAnAdmin", 0, 1},
    {"SHGetDesktopFolder", 1, 0x80004001});

// ---- shlwapi ----
static std::string G(u32 p, bool w) { return w ? wtoa(p) : std::string(gstr(p)); }
static void P_(u32 p, const std::string& s, bool w, u32 cap = 260) { if (w) atow(p, s, cap); else gstrcpy(p, s, cap); }
static u32 off(u32 p, size_t i, bool w) { return p + i * (w ? 2 : 1); }
static size_t fpos(const std::string& s) { size_t i = s.size(); while (i > 1 && s[i - 1] == '\\') i--; i = s.find_last_of("\\/:", i ? i - 1 : 0); return i == s.npos ? 0 : i + 1; }
static size_t epos(const std::string& s) { size_t d = s.rfind('.'), b = s.find_last_of("\\ "); return d == s.npos || (b != s.npos && b > d) ? s.size() : d; }
static std::string canonp(const std::string& s) {
    if (s.size() >= 2 && s[1] == ':') { std::string r = vfs_full(s); if (r.size() > 3 && s.back() == '\\') r += '\\'; return r; }
    return s;
}
static std::string rmspec(const std::string& s) { size_t i = s.find_last_of('\\'); if (i == s.npos) return ""; return i == 2 && s[1] == ':' ? s.substr(0, 3) : s.substr(0, i); }
#define BOTH(name, n, ...) \
    static u32 lw_##name(const Args& a, bool w) __VA_ARGS__ \
    KAPI("shlwapi.dll", name##A, n) { return lw_##name(a, false); } \
    KAPI("shlwapi.dll", name##W, n) { return lw_##name(a, true); }
BOTH(PathAppend, 2, { std::string b = G(a[1], w); while (!b.empty() && b[0] == '\\') b.erase(0, 1); P_(a[0], canonp(pjoin(G(a[0], w), b)), w); return 1; })
BOTH(PathCombine, 3, { std::string d = G(a[1], w), f = G(a[2], w); bool abs_ = f.size() > 1 && f[1] == ':';
    std::string r = abs_ ? f : (!f.empty() && f[0] == '\\' && d.size() > 1) ? d.substr(0, 2) + f : pjoin(d, f); P_(a[0], canonp(r), w); return a[0]; })
BOTH(PathCanonicalize, 2, { P_(a[0], canonp(G(a[1], w)), w); return 1; })
BOTH(PathFileExists, 1, { VEntry e; return vfs_stat(G(a[0], w), e); })
BOTH(PathIsDirectory, 1, { VEntry e; return vfs_stat(G(a[0], w), e) && e.dir ? 0x10 : 0; })
BOTH(PathFindFileName, 1, { return off(a[0], fpos(G(a[0], w)), w); })
BOTH(PathFindExtension, 1, { return off(a[0], epos(G(a[0], w)), w); })
BOTH(PathRemoveExtension, 1, { std::string s = G(a[0], w); P_(off(a[0], epos(s), w), "", w, 1); return 0; })
BOTH(PathRenameExtension, 2, { std::string s = G(a[0], w); P_(a[0], s.substr(0, epos(s)) + G(a[1], w), w); return 1; })
BOTH(PathAddExtension, 2, { std::string s = G(a[0], w); if (epos(s) < s.size()) return 0; P_(a[0], s + (a[1] ? G(a[1], w) : ".exe"), w); return 1; })
BOTH(PathRemoveFileSpec, 1, { std::string s = G(a[0], w), r = rmspec(s); P_(a[0], r, w); return r != s; })
BOTH(PathStripPath, 1, { std::string s = G(a[0], w); P_(a[0], s.substr(fpos(s)), w); return 0; })
BOTH(PathAddBackslash, 1, { std::string s = G(a[0], w); if (!s.empty() && s.back() != '\\') { s += '\\'; P_(a[0], s, w); } return off(a[0], s.size(), w); })
BOTH(PathRemoveBackslash, 1, { std::string s = G(a[0], w); if (s.size() > 3 && s.back() == '\\') { s.pop_back(); P_(a[0], s, w); return off(a[0], s.size(), w); } return off(a[0], s.empty() ? 0 : s.size() - 1, w); })
BOTH(PathIsRelative, 1, { std::string s = G(a[0], w); return !(!s.empty() && (s[0] == '\\' || (s.size() > 1 && s[1] == ':'))); })
BOTH(PathIsRoot, 1, { std::string s = G(a[0], w); return s == "\\" || (s.size() == 3 && s[1] == ':'); })
BOTH(PathStripToRoot, 1, { std::string s = G(a[0], w); if (s.size() < 2 || s[1] != ':') return 0; P_(a[0], s.substr(0, 2) + "\\", w); return 1; })
BOTH(PathGetDriveNumber, 1, { std::string s = G(a[0], w); return s.size() > 1 && s[1] == ':' ? (u32)(toupper((u8)s[0]) - 'A') : -1; })
BOTH(PathQuoteSpaces, 1, { std::string s = G(a[0], w); if (s.find(' ') != s.npos) P_(a[0], "\"" + s + "\"", w); return 0; })
BOTH(PathUnquoteSpaces, 1, { std::string s = G(a[0], w); if (s.size() > 1 && s[0] == '"' && s.back() == '"') P_(a[0], s.substr(1, s.size() - 2), w); return 0; })
BOTH(PathMatchSpec, 2, { for (auto& p : split_str(G(a[1], w), ';')) { std::string q = lower(trim(p)), n = lower(fname(G(a[0], w)));
    if (q == "*.*" || q == "*") return 1; if (q.starts_with("*.") && n.ends_with(q.substr(1))) return 1; if (q == n) return 1; } return 0; })
BOTH(StrStrI, 2, { size_t i = lower(G(a[0], w)).find(lower(G(a[1], w))); return i == std::string::npos ? 0 : off(a[0], i, w); })
BOTH(StrStr, 2, { size_t i = G(a[0], w).find(G(a[1], w)); return i == std::string::npos ? 0 : off(a[0], i, w); })
BOTH(StrChr, 2, { size_t i = G(a[0], w).find(char(a[1])); return i == std::string::npos ? 0 : off(a[0], i, w); })
BOTH(StrRChr, 3, { std::string s = G(a[0], w); if (a[1]) s.resize((a[1] - a[0]) / (w ? 2 : 1)); size_t i = s.rfind(char(a[2])); return i == s.npos ? 0 : off(a[0], i, w); })
BOTH(StrCmpI, 2, { return strcasecmp(G(a[0], w).c_str(), G(a[1], w).c_str()); })
BOTH(StrCmpNI, 3, { return strncasecmp(G(a[0], w).c_str(), G(a[1], w).c_str(), a[2]); })
BOTH(StrCmpN, 3, { return strncmp(G(a[0], w).c_str(), G(a[1], w).c_str(), a[2]); })
BOTH(StrToInt, 1, { return atoi(G(a[0], w).c_str()); })
BOTH(StrDup, 1, { return w ? wdup(wget(a[0])) : gstrdup(gstr(a[0])); })
BOTH(StrCpyN, 3, { P_(a[0], G(a[1], w), w, a[2]); return a[0]; })
LW(StrCmpW, 2) { return k_call("lstrcmpW", {a[0], a[1]}); }
LW(StrCpyW, 2) { return k_call("lstrcpyW", {a[0], a[1]}); }
LW(StrCatW, 2) { return k_call("lstrcatW", {a[0], a[1]}); }
KAPI_AS("shlwapi.dll", "DllGetVersion", lw_ver, 1) { return dllver(a); }
LW(SHGetValueA, 6) { GBuf h(4); u32 r = k_call("RegOpenKeyA", {a[0], a[1], h}); if (r) return r; r = k_call("RegQueryValueExA", {r32(h), a[2], 0, a[3], a[4], a[5]}); k_call("RegCloseKey", {r32(h)}); return r; }
LW(SHSetValueA, 6) { GBuf h(4); u32 r = k_call("RegCreateKeyA", {a[0], a[1], h}); if (r) return r; r = k_call("RegSetValueExA", {r32(h), a[2], 0, a[3], a[4], a[5]}); k_call("RegCloseKey", {r32(h)}); return r; }
LW(SHDeleteKeyA, 2) { return k_call("RegDeleteKeyA", {a[0], a[1]}); }
LW(SHDeleteValueA, 3) { GBuf h(4); u32 r = k_call("RegOpenKeyA", {a[0], a[1], h}); if (r) return r; r = k_call("RegDeleteValueA", {r32(h), a[2]}); k_call("RegCloseKey", {r32(h)}); return r; }

// ---- comdlg32 ----
// There is no file picker UI. A game can preset an answer with openfile= / savefile= in its ini;
// otherwise the dialog reports that the user cancelled.
static u32 cderr;
static u32 filedlg(u32 o, bool save, bool w) {
    cderr = 0;
    std::string init = G(r32(o + 28), w), dir = G(r32(o + 44), w), pick = g_game.get(save ? "savefile" : "openfile");
    logf("%s dialog (initial '%s' in '%s') -> %s", save ? "save" : "open", init.c_str(), dir.c_str(), pick.empty() ? "cancelled" : pick.c_str());
    if (pick.empty()) return 0;
    pick = vfs_full(pick);
    if (pick.size() >= r32(o + 32)) { cderr = 0x3003; w16(r32(o + 28), pick.size() + 1); return 0; }
    P_(r32(o + 28), pick, w, r32(o + 32));
    if (r32(o + 36)) P_(r32(o + 36), fname(pick), w, r32(o + 40));
    w16(o + 56, fpos(pick)); size_t e = epos(pick); w16(o + 58, e < pick.size() ? e + 1 : 0);
    return 1;
}
CD(CommDlgExtendedError, 0) { return cderr; }
CD(GetOpenFileNameA, 1) { return filedlg(a[0], false, false); }
CD(GetSaveFileNameA, 1) { return filedlg(a[0], true, false); }
CD(GetOpenFileNameW, 1) { return filedlg(a[0], false, true); }
CD(GetSaveFileNameW, 1) { return filedlg(a[0], true, true); }
static u32 title(const std::string& p, u32 b, u32 cap, bool w) {
    std::string f = fname(p); if (f.empty()) return 0xffff;
    if (!b || cap <= f.size()) return f.size() + 1;
    P_(b, f, w, cap); return 0;
}
CD(GetFileTitleA, 3) { return title(gstr(a[0]), a[1], a[2] & 0xffff, false); }
CD(GetFileTitleW, 3) { return title(wtoa(a[0]), a[1], a[2] & 0xffff, true); }
CD(ChooseColorA, 1) { cderr = 0; return 0; }
CD(ChooseFontA, 1) { cderr = 0; return 0; }
CD(PrintDlgA, 1) { cderr = 0x1008; return 0; }  // PDERR_NODEFAULTPRN
CD(PageSetupDlgA, 1) { cderr = 0x1008; return 0; }
CD(FindTextA, 1) { cderr = 0; return 0; }
CD(ReplaceTextA, 1) { cderr = 0; return 0; }
