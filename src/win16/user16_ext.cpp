// Win16 companion modules of USER: KEYBOARD, COMMDLG, SHELL and LZEXPAND.
#include "user16.h"

using namespace u16w;

static u32 Z(u32 v) { return v < 0x10000 ? 0 : v; }

// ================= KEYBOARD =================
#define KB(o, n, s) W16(KEYBOARD, o, n, s)
KB(1, Inquire, "p") { if (a[0]) { memset(gptr(a[0]), 0, 6); w16(a[0] + 4, 16); } return 6; }
KB(2, Enable, "Sp") { if (a[1]) memset(gptr(a[1]), 0, 256); return 0; }
KB(3, Disable, "") { return 0; }
KB(5, AnsiToOem, "zp") { if (Z(a[0]) && a[1]) ua("CharToOemA", {a[0], a[1]}); return 0xffff; }
KB(6, OemToAnsi, "zp") { if (Z(a[0]) && a[1]) ua("OemToCharA", {a[0], a[1]}); return 0xffff; }
KB(7, SetSpeed, "w") { return 0xffff; }
KB(100, ScreenSwitchEnable, "w") { return 0; }
KB(132, GetKBCodePage, "") { return 437; }
KB(134, AnsiToOemBuff, "ppw") { if (a[2]) ua("CharToOemBuffA", {a[0], a[1], a[2]}); return 0; }
KB(135, OemToAnsiBuff, "ppw") { if (a[2]) ua("OemToCharBuffA", {a[0], a[1], a[2]}); return 0; }
FWD_TABLE(KEYBOARD, "user32.dll",
    {4, "ToAscii", "ToAscii", "wwPPw", 's'},
    {128, "OemKeyScan", "OemKeyScan", "w", 'l'},
    {129, "VkKeyScan", "VkKeyScanA", "w", 's'},
    {130, "GetKeyboardType", "GetKeyboardType", "w", 'w'},
    {131, "MapVirtualKey", "MapVirtualKeyA", "ww", 'w'},
    {133, "GetKeyNameText", "GetKeyNameTextA", "lPs", 'w'},
)

// ================= COMMDLG =================
#define CD(o, n, s) W16(COMMDLG, o, n, s)
static u32 cd(const char* n, std::initializer_list<u32> a = {}) { return api("comdlg32.dll", n, a); }
static u32 filedlg(u32 p, bool save) {
    if (!p) return 0;
    GBuf b(88);
    b.set(0, 76); b.set(1, to32(r16(p + 4))); b.set(2, r16(p + 6));
    b.set(3, lin(r32(p + 8))); b.set(4, lin(r32(p + 12))); b.set(5, r32(p + 16)); b.set(6, r32(p + 20));
    b.set(7, lin(r32(p + 24))); b.set(8, r32(p + 28)); b.set(9, lin(r32(p + 32))); b.set(10, r32(p + 36));
    b.set(11, lin(r32(p + 40))); b.set(12, lin(r32(p + 44))); b.set(13, r32(p + 48) & ~0xe0u);
    w32(b + 56, r32(p + 52)); b.set(15, lin(r32(p + 56))); b.set(16, r32(p + 60));
    u32 r = cd(save ? "GetSaveFileNameA" : "GetOpenFileNameA", {b});
    if (r) { w32(p + 20, b[6]); w32(p + 52, r32(b + 56)); }
    return ret16(r);
}
CD(1, GetOpenFileName, "p") { return filedlg(a[0], false); }
CD(2, GetSaveFileName, "p") { return filedlg(a[0], true); }
static u32 nodlg(const char* n) { GBuf b(128); b.set(0, 66); return ret16(cd(n, {b})); }
CD(5, ChooseColor, "p") { return nodlg("ChooseColorA"); }
CD(11, FindText, "p") { return nodlg("FindTextA"); }
CD(12, ReplaceText, "p") { return nodlg("ReplaceTextA"); }
CD(15, ChooseFont, "p") { return nodlg("ChooseFontA"); }
CD(20, PrintDlg, "p") { return nodlg("PrintDlgA"); }
CD(26, CommDlgExtendedError, "") { return cd("CommDlgExtendedError"); }
CD(27, GetFileTitle, "zpw") { return ret16(cd("GetFileTitleA", {Z(a[0]), a[1], a[2]})); }
CD(6, FileOpenDlgProc, "wwwl") { return 0; }
CD(7, FileSaveDlgProc, "wwwl") { return 0; }
CD(8, ColorDlgProc, "wwwl") { return 0; }
CD(13, FindTextDlgProc, "wwwl") { return 0; }
CD(14, ReplaceTextDlgProc, "wwwl") { return 0; }
CD(16, FormatCharDlgProc, "wwwl") { return 0; }
CD(21, PrintDlgProc, "wwwl") { return 0; }
CD(22, PrintSetupDlgProc, "wwwl") { return 0; }

// ================= SHELL =================
#define SH(o, n, s) W16(SHELL, o, n, s)
static u32 sh(const char* n, std::initializer_list<u32> a) { return api("shell32.dll", n, a); }
static u32 rk(u32 k) { return k <= 1 ? 0x80000000 : k; }
static u32 rg(const char* n, std::initializer_list<u32> a) { return api("advapi32.dll", n, a); }
SH(1, RegOpenKey, "lzp") { return rg("RegOpenKeyA", {rk(a[0]), Z(a[1]), a[2]}); }
SH(2, RegCreateKey, "lzp") { return rg("RegCreateKeyA", {rk(a[0]), Z(a[1]), a[2]}); }
SH(3, RegCloseKey, "l") { return rg("RegCloseKey", {rk(a[0])}); }
SH(4, RegDeleteKey, "lz") { return rg("RegDeleteKeyA", {rk(a[0]), Z(a[1])}); }
SH(5, RegSetValue, "lzlzl") { return rg("RegSetValueA", {rk(a[0]), Z(a[1]), a[2], Z(a[3]), a[4]}); }
SH(6, RegQueryValue, "lzpp") { if (a[3]) w32(a[3], r32(a[3]) & 0xffff); return rg("RegQueryValueA", {rk(a[0]), Z(a[1]), a[2], a[3]}); }
SH(7, RegEnumKey, "llpl") { return rg("RegEnumKeyA", {rk(a[0]), a[1], a[2], a[3]}); }

SH(9, DragAcceptFiles, "ww") {
    if (Win* w = W(H(0))) w->exstyle = a[1] ? w->exstyle | WS_EX_ACCEPTFILES : w->exstyle & ~WS_EX_ACCEPTFILES;
    return ret16(sh("DragAcceptFiles", {H(0), a[1]}));
}
// DROPFILESTRUCT16: size, POINT16, fInNonClientArea, then a double-NUL terminated list.
SH(11, DragQueryFile, "wwpw") {
    u32 d = gmlin(a[0]), n = gmem_size(a[0]);
    if (!d || n < 8) return 0;
    u32 o = r16(d), i = 0;
    while (o < n && r8(d + o)) {
        std::string s(gstr(d + o), strnlen(gstr(d + o), n - o));
        if (i == a[1]) return a[2] && a[3] ? putstr(a[2], s, a[3]) : s.size();
        i++; o += s.size() + 1;
    }
    return a[1] == 0xffff ? i : 0;
}
SH(12, DragFinish, "w") { if (gmem_size(a[0])) gmem_free(a[0]); return 0; }
SH(13, DragQueryPoint, "wp") {
    u32 d = gmlin(a[0]); if (!d || gmem_size(a[0]) < 8) return 0;
    if (a[1]) w32(a[1], r32(d + 2));
    return !r16(d + 6);
}
SH(20, ShellExecute, "wzzzzs") {
    std::string f = S(a[2]), par = S(a[3]), dir = S(a[4]);
    std::string l = lower(f);
    if (l.ends_with(".exe") || l.ends_with(".com") || l.ends_with(".bat") || l.ends_with(".pif")) {
        std::string path = !dir.empty() && f.find_first_of("\\:") == std::string::npos ? dir + (dir.back() == '\\' ? "" : "\\") + f : f;
        VEntry e; if (!vfs_stat(path, e)) path = f;
        Tmp16 t = tmp16_str(par.empty() ? path : path + " " + par);
        return ret16(kern16(166, "lw", {t.seg, a[5]}));
    }
    return ret16(sh("ShellExecuteA", {H(0), Z(a[1]), Z(a[2]), Z(a[3]), Z(a[4]), I(5)}));
}
SH(21, FindExecutable, "zzp") { GBuf b(300); u32 r = sh("FindExecutableA", {Z(a[0]), Z(a[1]), b}); if (a[2]) gstrcpy(a[2], gstr(b), 128); return ret16(r); }
SH(22, ShellAbout, "wppw") { return ret16(sh("ShellAboutA", {H(0), a[1], a[2], H(3)})); }
SH(33, AboutDlgProc, "wwwl") { return 0; }

// Icons stored in an NE executable on disk.
struct NeIcons {
    std::vector<u8> f; std::vector<std::pair<u32, u32>> groups; std::map<u32, std::pair<u32, u32>> icons;
    u32 W_(u32 o) const { return o + 2 <= f.size() ? f[o] | f[o + 1] << 8 : 0; }
    bool load(const std::string& p) {
        if (!vfs_load(p, f) || f.size() < 64 || f[0] != 'M' || f[1] != 'Z') return false;
        u32 ne = W_(0x3c) | W_(0x3e) << 16;
        if (W_(ne) != 0x454e) return false;
        u32 t = ne + W_(ne + 0x24); if (t == ne + W_(ne + 0x26)) return true;
        u32 shift = W_(t), o = t + 2;
        for (u32 ty; (ty = W_(o));) {
            u32 cnt = W_(o + 2); o += 8;
            for (u32 i = 0; i < cnt && o + 12 <= f.size(); i++, o += 12) {
                u32 off = W_(o) << shift, len = W_(o + 2) << shift;
                if (off >= f.size()) continue;
                len = std::min<u32>(len, f.size() - off);
                if (ty == 0x800e) groups.push_back({off, len});
                if (ty == 0x8003) icons[W_(o + 6) & 0x7fff] = {off, len};
            }
        }
        return true;
    }
    u32 get(u32 i, int sz = 32) {
        if (i >= groups.size()) return 0;
        GBuf g(groups[i].second + 16); memcpy(gptr(g), &f[groups[i].first], groups[i].second);
        u32 id = ua("LookupIconIdFromDirectoryEx", {g, 1, (u32)sz, (u32)sz, 0});
        auto it = icons.find(id); if (it == icons.end()) return 0;
        GBuf d(it->second.second + 16); memcpy(gptr(d), &f[it->second.first], it->second.second);
        return icon_from(d, it->second.second, false);
    }
};
SH(34, ExtractIcon, "wzs") {
    NeIcons n; if (!n.load(S(a[1]))) return 0;
    if (a.s(2) == -1) return n.groups.size();
    return to16(n.get(a.s(2)));
}
SH(36, ExtractAssociatedIcon, "wpp") {
    NeIcons n; u32 h = 0;
    if (a[1] && n.load(gstr(a[1]))) h = n.get(a[2] ? r16(a[2]) : 0);
    return to16(h ? h : ua("LoadIconA", {0, IDI_APPLICATION}));
}
SH(39, InternalExtractIcon, "wpsw") {
    NeIcons n; if (!a[3] || !n.load(S(a[1]))) return 0;
    u16 g = gmem_alloc(2 * a[3], 0x40); if (!g) return 0;
    u32 d = gmlin(g);
    if (a.s(2) == -1) w16(d, n.groups.size());
    else for (u32 i = 0; i < a[3]; i++) w16(d + 2 * i, to16(n.get(a.s(2) + i)));
    return g;
}
SH(40, ExtractIconEx, "zsppw") {
    NeIcons n; if (!n.load(S(a[0]))) return 0;
    if (a.s(1) == -1) return n.groups.size();
    u32 k = 0;
    for (; k < a[4] && a.s(1) + k < n.groups.size(); k++) {
        if (a[2]) w16(a[2] + 2 * k, to16(n.get(a.s(1) + k)));
        if (a[3]) w16(a[3] + 2 * k, to16(n.get(a.s(1) + k, 16)));
    }
    return k;
}
SH(37, DoEnvironmentSubst, "pw") {
    if (!a[0] || !a[1]) return 0;
    GBuf b(a[1] + 8); u32 n = ka("ExpandEnvironmentStringsA", {a[0], b, a[1]});
    if (!n || n > a[1]) return a[1];
    gstrcpy(a[0], gstr(b), a[1]);
    return mklong(strlen(gstr(a[0])), 1);
}
SH(38, FindEnvironmentString, "p") {
    if (!a[0]) return 0;
    u32 env = kern16(131, ""), e = lin(env); std::string k = S(a[0]);
    if (!e) return 0;
    for (u32 o = 0; r8(e + o); o += strlen(gstr(e + o)) + 1)
        if (!strncasecmp(gstr(e + o), k.c_str(), k.size()) && r8(e + o + k.size()) == '=') return env + o + k.size() + 1;
    return 0;
}
SH(102, RegisterShellHook, "ww") { return a[1] == 2 || a[1] == 3; }
SH(103, ShellHookProc, "wwl") { return 0; }
SH(262, DriveType, "l") { return ret16(kern16(136, "w", {a[0] & 0xffff})); }

// ================= LZEXPAND =================
#define LZ(o, n, s) W16(LZEXPAND, o, n, s)
static u32 lz(const char* n, std::initializer_list<u32> a = {}) { return api("lz32.dll", n, a); }
static std::map<u16, u16> lzfiles;  // LZ handle -> DOS handle it was opened from
static bool islz(u32 h) { return h >= 0x400 && h < 0x800; }
static u32 lzh(u32 h) { return islz(h) ? h : hfile32(h); }
static u32 lzinit(u16 h) {
    u32 f = hfile32(h); if (f == 0xffffffff) return 0xffff;
    u32 r = lz("LZInit", {f});
    if (r == f) return h;
    if ((s32)r > 0) lzfiles[r] = h;
    return ret16(r);
}
LZ(1, LZCopy, "ww") { return lz("LZCopy", {lzh(a[0]), hfile32(a[1])}); }
LZ(8, CopyLZFile, "ww") { return lz("LZCopy", {lzh(a[0]), hfile32(a[1])}); }
LZ(3, LZInit, "w") { return lzinit(a[0]); }
LZ(2, LZOpenFile, "zSw") {
    std::string p = S(a[0]); u32 mode = a[2];
    u32 of = a[1] ? a[1] : tmp16(140).seg;
    u16 h = kern16(74, "llw", {tmp16_str(p).seg, of, mode});
    if (h == 0xffff && !(mode & 0x9300) && !p.empty()) {
        std::string m = p; m.back() = '_';
        h = kern16(74, "llw", {tmp16_str(m).seg, of, mode});
        if (h == 0xffff) kern16(74, "llw", {tmp16_str(p).seg, of, mode});
    }
    if (h == 0xffff || (mode & 0x5303)) return h;
    return lzinit(h);
}
LZ(4, LZSeek, "wlw") { return lz("LZSeek", {lzh(a[0]), a[1], a[2]}); }
LZ(5, LZRead, "wps") { return ret16(lz("LZRead", {lzh(a[0]), a[1], I(2)})); }
LZ(6, LZClose, "w") {
    if (islz(a[0])) {
        auto it = lzfiles.find(a[0]);
        if (it != lzfiles.end()) { kern16(81, "w", {it->second}); lzfiles.erase(it); }
        lz("LZClose", {a[0]});
    } else kern16(81, "w", {a[0]});
    return 0;
}
LZ(7, LZStart, "") { return 1; }
LZ(9, LZDone, "") { return 0; }
LZ(10, GetExpandedName, "zp") { return ret16(lz("GetExpandedNameA", {Z(a[0]), a[1]})); }
