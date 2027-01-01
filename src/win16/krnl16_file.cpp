// KERNEL: files, directories, profiles. LZEXPAND.
#include "core16.h"
#include <ctime>
using namespace k16;

extern std::string* g_out_tap;
static std::map<u16, u32> files;  // DOS handle -> Win32 handle

u16 hfile16(u32 h) {
    if (h == 0xffffffff || !h) return 0xffff;
    for (u16 i = 5; i < 0x400; i++) if (!files.count(i)) { files[i] = h; return i; }
    h_close(h); set_last_error(4); return 0xffff;
}
u32 hfile32(u16 h) { auto i = files.find(h); return i == files.end() ? 0xffffffff : i->second; }

namespace k16 {
static std::string clean(std::string p) { return trim(p); }
u16 file_open16(const std::string& p0, u32 mode) {
    std::string p = clean(p0);
    if (p.empty()) { set_last_error(2); return 0xffff; }
    VEntry e;
    if (vfs_stat(p, e) && e.dir) { set_last_error(5); return 0xffff; }
    return hfile16(k_open_file(p, (mode & 3) ? 0xc0000000 : 0x80000000, 3));
}
u16 file_create16(const std::string& p0, bool excl) {
    std::string p = clean(p0);
    if (p.empty()) { set_last_error(3); return 0xffff; }
    if (vfs_full(p)[0] == 'E') { set_last_error(5); return 0xffff; }
    return hfile16(k_open_file(p, 0xc0000000, excl ? 1 : 2));
}
u16 file_close16(u16 h) {
    auto i = files.find(h);
    if (i == files.end()) { if (h < 5) return 0; set_last_error(6); return 0xffff; }
    h_close(i->second); files.erase(i); return 0;
}
u16 file_dup16(u16 h, int to) {
    auto o = h_get(hfile32(h));
    if (!o) { if (h < 5) return to >= 0 ? to : h; set_last_error(6); return 0xffff; }
    if (to < 0) return hfile16(h_new(o));
    if (to == h) return h;
    if (files.count(to)) file_close16(to);
    files[to] = h_new(o); return to;
}
s32 file_read16(u16 h, u32 buf, u32 n) {
    VFile* f = handle_file(hfile32(h));
    if (!f) { if (h < 5) return 0; set_last_error(6); return -1; }
    if (!n) return 0;
    if (!buf) { set_last_error(5); return -1; }
    s64 r = vfs_read(f, gptr(buf), n); return r < 0 ? -1 : r;
}
s32 file_write16(u16 h, u32 buf, u32 n) {
    VFile* f = handle_file(hfile32(h));
    if (!f) {
        if (h < 5) {
            if (n && buf && (h == 1 || h == 2)) { std::string s((char*)gptr(buf), n); if (g_out_tap) *g_out_tap += s; TRACE("dos: %s", s.c_str()); }
            return n;
        }
        set_last_error(6); return -1;
    }
    if (!n) { vfs_trunc(f); return 0; }
    if (!buf) { set_last_error(5); return -1; }
    s64 r = vfs_write(f, gptr(buf), n);
    if (r < 0) { set_last_error(5); return -1; }
    return r;
}
s32 file_seek16(u16 h, s32 off, int wh) {
    VFile* f = handle_file(hfile32(h));
    if (!f) { set_last_error(6); return -1; }
    if (wh > 2) { set_last_error(1); return -1; }
    s64 r = vfs_seek(f, wh == 0 ? s64(u32(off)) : s64(off), wh);
    if (r < 0) { set_last_error(25); return -1; }
    return r;
}
u32 dos_time(u64 t) {
    time_t tt = t < 315532800 ? 315532800 : t; struct tm m; gmtime_r(&tt, &m);
    u32 d = (m.tm_year - 80) << 9 | (m.tm_mon + 1) << 5 | m.tm_mday, tm_ = m.tm_hour << 11 | m.tm_min << 5 | m.tm_sec / 2;
    return d << 16 | tm_;
}
u64 unix_time(u16 d, u16 t) {
    struct tm m{}; m.tm_year = (d >> 9) + 80; m.tm_mon = ((d >> 5) & 15) - 1; m.tm_mday = d & 31;
    m.tm_hour = t >> 11; m.tm_min = (t >> 5) & 63; m.tm_sec = (t & 31) * 2;
    return timegm(&m);
}
std::string short_name(const std::string& n) {
    if (n == "." || n == "..") return n;
    size_t d = n.rfind('.'); std::string b = n.substr(0, d), e = d == n.npos ? "" : n.substr(d + 1);
    if (b.size() <= 8 && e.size() <= 3 && n.find(' ') == n.npos && n.find('.') == d) return upper(n);
    auto cl = [](const std::string& s) { std::string o; for (char c : s) if (isalnum((u8)c) || c == '_' || c == '-') o += toupper((u8)c); return o; };
    b = cl(b).substr(0, 6) + "~1"; e = cl(e).substr(0, 3);
    return e.empty() ? b : b + "." + e;
}
u32 dos_attr(const std::string& p, const VEntry& e) {
    if (vfs_full(p)[0] == 'E') return e.dir ? 0x11 : 0x01;
    return e.dir ? 0x10 : 0x20;
}
}

K16(81, _lclose, "w") { return file_close16(a[0]); }
K16(82, _lread, "wpw") { return u16(file_read16(a[0], a[1], a[2])); }
K16(83, _lcreat, "zw") { return file_create16(gstr(a[0])); }
K16(84, _llseek, "wlw") { return file_seek16(a[0], a.i(1), a[2]); }
K16(85, _lopen, "zw") { return file_open16(gstr(a[0]), a[1]); }
K16(86, _lwrite, "wpw") { return u16(file_write16(a[0], a[1], a[2])); }
K16(349, _hread, "wpl") { return a.i(2) < 0 ? -1 : file_read16(a[0], a[1], a[2]); }
K16(350, _hwrite, "wpl") { return a.i(2) < 0 ? -1 : file_write16(a[0], a[1], a[2]); }

static u32 openfile(const A16& a) {
    u32 of = a[1], mode = a[2];
    std::string p = clean(gstr(a[0]));
    if ((mode & 0x8000) && of) p = gstr(of + 8);
    VEntry e{};
    bool ex = !p.empty() && vfs_stat(p, e);
    if (!ex && !(mode & 0x1300) && !p.empty()) {
        std::string s = find_file16(p);
        if (s.empty() && (mode & 0x400)) s = find_file16(p.substr(p.find_last_of("\\/:") + 1));
        if (!s.empty()) { p = s; ex = vfs_stat(p, e); }
    }
    std::string full = upper(vfs_full(p));
    if (of) {
        memset(gptr(of), 0, 136); w8(of, 136); w8(of + 1, 1);
        if (ex) w32(of + 4, dos_time(e.mtime));
        gstrcpy(of + 8, full, 128);
    }
    auto fail = [&](u32 err) -> u32 { TRACE("OpenFile16 %s (%x) -> err %u", p.c_str(), mode, err); if (of) w16(of + 2, err); set_last_error(err); return 0xffff; };
    if (mode & 0x100) return 0;
    if (mode & 0x200) return vfs_delete(p) ? 1 : fail(2);
    u16 h;
    if (mode & 0x1000) {
        h = file_create16(p);
        if (h == 0xffff) return fail(cur->last_error);
        if (of && vfs_stat(p, e)) w32(of + 4, dos_time(e.mtime));
    } else {
        h = file_open16(p, mode);
        if (h == 0xffff) return fail(cur->last_error ? cur->last_error : 2);
    }
    if (mode & 0x4000) { file_close16(h); return 1; }
    return h;
}
K16(74, OpenFile, "zpw") { return openfile(a); }
K16(360, OpenFileEx, "zpw") { return openfile(a); }

K16(92, GetTempDrive, "w") { return 0x13a43; }
K16(97, GetTempFileName, "wzwp") {
    std::string dir = "C:\\WINDOWS\\TEMP\\";
    char d = toupper(a[0] & 0x7f);
    if ((a[0] & 0x80) && d == 'D') dir = "D:\\";
    GStr g(dir);
    u32 r = k32("GetTempFileNameA", {g, a[1], a[2], a[3]});
    if (r && a[3]) for (u32 p = a[3]; r8(p); p++) w8(p, toupper(r8(p)));
    return r;
}
K16(134, GetWindowsDirectory, "pw") { return k32("GetWindowsDirectoryA", {a[0], a[1]}); }
K16(135, GetSystemDirectory, "pw") { return k32("GetSystemDirectoryA", {a[0], a[1]}); }
K16(136, GetDriveType, "w") {
    switch (a[0]) { case 2: case 3: return 3; case 4: return cd_present() ? 4 : 0; }
    return 0;
}
K16(199, SetHandleCount, "w") { return a[0]; }
K16(144, CreateDirectory, "zp") { return k32("CreateDirectoryA", {a[0], 0}); }
K16(145, RemoveDirectory, "z") { return k32("RemoveDirectoryA", {a[0]}); }
K16(146, DeleteFile, "z") { return k32("DeleteFileA", {a[0]}); }
K16(274, GetShortPathName, "zpw") { return k32("GetShortPathNameA", {a[0], a[1], a[2]}); }
K16(411, GetCurrentDirectory, "lp") { return k32("GetCurrentDirectoryA", {a[0], a[1]}); }
K16(412, SetCurrentDirectory, "z") { return k32("SetCurrentDirectoryA", {a[0]}); }
K16(413, FindFirstFile, "zp") { return hfile16(k32("FindFirstFileA", {a[0], a[1]})); }
K16(414, FindNextFile, "wp") { return k32("FindNextFileA", {hfile32(a[0]), a[1]}); }
K16(415, FindClose, "w") { return file_close16(a[0]) == 0; }
K16(420, GetFileAttributes, "z") { return k32("GetFileAttributesA", {a[0]}); }
K16(421, SetFileAttributes, "zl") { return k32("SetFileAttributesA", {a[0], a[1]}); }
K16(422, GetDiskFreeSpace, "zpppp") { return k32("GetDiskFreeSpaceA", {a[0], a[1], a[2], a[3], a[4]}); }

// ---------------- profiles ----------------
static inline u32 S(u32 v) { return v < 0x10000 ? 0 : v; }
K16(57, GetProfileInt, "zzs") { return u16(k32("GetProfileIntA", {S(a[0]), S(a[1]), a[2]})); }
K16(58, GetProfileString, "zzzpw") { return k32("GetProfileStringA", {S(a[0]), S(a[1]), S(a[2]), a[3], a[4]}); }
K16(59, WriteProfileString, "zzz") { return k32("WriteProfileStringA", {S(a[0]), S(a[1]), S(a[2])}); }
K16(127, GetPrivateProfileInt, "zzsz") { return u16(k32("GetPrivateProfileIntA", {S(a[0]), S(a[1]), a[2], S(a[3])})); }
K16(128, GetPrivateProfileString, "zzzpwz") {
    u32 r = k32("GetPrivateProfileStringA", {S(a[0]), S(a[1]), S(a[2]), a[3], a[4], S(a[5])});
    TRACE("ini %s [%s] %s = %s", gstr(S(a[5])), gstr(S(a[0])), gstr(S(a[1])), gstr(a[3]));
    return r;
}
K16(129, WritePrivateProfileString, "zzzz") { return k32("WritePrivateProfileStringA", {S(a[0]), S(a[1]), S(a[2]), S(a[3])}); }
K16(142, GetProfileSectionNames, "pw") { GStr w("win.ini"); return k32("GetPrivateProfileSectionNamesA", {a[0], a[1], w}); }
K16(143, GetPrivateProfileSectionNames, "pwz") { return k32("GetPrivateProfileSectionNamesA", {a[0], a[1], S(a[2])}); }
K16(406, WritePrivateProfileStruct, "zzpwz") { return k32("WritePrivateProfileStructA", {a[0], a[1], a[2], a[3], a[4]}); }
K16(407, GetPrivateProfileStruct, "zzpwz") { return k32("GetPrivateProfileStructA", {a[0], a[1], a[2], a[3], a[4]}); }
K16(416, WritePrivateProfileSection, "zpz") { return k32("WritePrivateProfileSectionA", {a[0], a[1], a[2]}); }
K16(417, WriteProfileSection, "zp") { return k32("WriteProfileSectionA", {a[0], a[1]}); }
K16(418, GetPrivateProfileSection, "zpwz") { return k32("GetPrivateProfileSectionA", {a[0], a[1], a[2], a[3]}); }
K16(419, GetProfileSection, "zpw") { return k32("GetProfileSectionA", {a[0], a[1], a[2]}); }
K16(315, WriteOutProfiles, "") { return 1; }

// ---------------- LZEXPAND ----------------
static u32 lz(const char* n, std::initializer_list<u32> a) { return w32api("lz32.dll", n, a); }
static bool islz(u16 h) { return h >= 0x400 && h < 0x800; }
static u32 lzh(u16 h) { return islz(h) ? h : hfile32(h); }
M16(LZEXPAND, 1, LZCopy, "ww") { return lz("LZCopy", {lzh(a[0]), lzh(a[1])}); }
M16(LZEXPAND, 8, CopyLZFile, "ww") { return lz("LZCopy", {lzh(a[0]), lzh(a[1])}); }
M16(LZEXPAND, 3, LZInit, "w") {
    u32 h = hfile32(a[0]); if (h == 0xffffffff) return 0xffff;
    u32 r = lz("LZInit", {h});
    if (r == h) return a[0];
    if (s32(r) > 0) files.erase(a[0]);
    return u16(r);
}
M16(LZEXPAND, 2, LZOpenFile, "zpw") {
    u32 r = lz("LZOpenFileA", {a[0], a[1], a[2]});
    if (a[1]) for (u32 p = a[1] + 8; r8(p); p++) w8(p, toupper(r8(p)));
    if (r == 0xffffffff || (a[2] & 0x4300)) return u16(r);
    return r >= 0x400 && r < 0x800 ? r : hfile16(r);
}
M16(LZEXPAND, 4, LZSeek, "wlw") { return lz("LZSeek", {lzh(a[0]), a[1], a[2]}); }
M16(LZEXPAND, 5, LZRead, "wpw") { return u16(lz("LZRead", {lzh(a[0]), a[1], u32(a.s(2))})); }
M16(LZEXPAND, 6, LZClose, "w") { if (islz(a[0])) lz("LZClose", {a[0]}); else file_close16(a[0]); return 0; }
M16(LZEXPAND, 7, LZStart, "") { return 1; }
M16(LZEXPAND, 9, LZDone, "") { return 0; }
M16(LZEXPAND, 10, GetExpandedName, "zp") { return u16(lz("GetExpandedNameA", {a[0], a[1]})); }
