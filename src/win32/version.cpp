// version.dll and lz32.dll
#include "k32.h"
#define V(n, c) KAPI("version.dll", n, c)
#define L(n, c) KAPI("lz32.dll", n, c)

// ---- synthetic version info for built-in DLLs ----
struct VB {
    std::vector<u8> d;
    void w16_(u16 v) { d.push_back(v); d.push_back(v >> 8); }
    void al() { while (d.size() & 3) d.push_back(0); }
    void str(const std::string& s) { for (char c : s) w16_((u8)c); w16_(0); }
    size_t open(const std::string& k, u16 vl, u16 type) { al(); size_t o = d.size(); w16_(0); w16_(vl); w16_(type); str(k); al(); return o; }
    void close(size_t o) { u16 n = d.size() - o; d[o] = n; d[o + 1] = n >> 8; }
    void kv(const std::string& k, const std::string& v) { size_t o = open(k, v.size() + 1, 1); str(v); close(o); }
};
static std::vector<u8> synth(const std::string& n) {
    bool dx = n[0] == 'd' && n != "dciman32.dll";
    u32 ms = dx ? 0x00040008 : 0x0004000a, ls = dx ? 0x00010385 : 0x000008ae;
    std::string vs = dx ? "4.08.01.0881" : "4.10.2222";
    if (n == "comctl32.dll" || n == "shlwapi.dll" || n == "shell32.dll") { ms = 0x00040048; ls = 0x0c1e0000; vs = "4.72.3110.0"; }
    VB b; size_t r = b.open("VS_VERSION_INFO", 52, 0);
    u32 fi[13] = {0xFEEF04BD, 0x10000, ms, ls, ms, ls, 0x3f, 0, 0x10001, 2, 0, 0, 0};
    b.d.insert(b.d.end(), (u8*)fi, (u8*)fi + 52);
    size_t s = b.open("StringFileInfo", 0, 1), t = b.open("040904E4", 0, 1);
    b.kv("CompanyName", "Microsoft Corporation"); b.kv("FileDescription", n); b.kv("FileVersion", vs);
    b.kv("InternalName", n.substr(0, n.find('.'))); b.kv("LegalCopyright", "Copyright (C) Microsoft Corp. 1981-1999");
    b.kv("OriginalFilename", upper(n)); b.kv("ProductName", dx ? "Microsoft DirectX for Windows  95" : "Microsoft(R) Windows(R) Operating System");
    b.kv("ProductVersion", vs);
    b.close(t); b.close(s);
    size_t v = b.open("VarFileInfo", 0, 1), tr = b.open("Translation", 4, 0); b.w16_(0x409); b.w16_(1252); b.close(tr); b.close(v);
    b.close(r); return b.d;
}
static bool ver_load(const std::string& f, std::vector<u8>& out) {
    std::string p = k_search_path(f);
    std::vector<u8> d;
    if (!p.empty() && vfs_load(p, d) && pe_resource(d, 16, 0xffffffff, out)) return true;
    if (mod_is_builtin(f)) { out = synth(mod_norm(f)); return true; }
    set_last_error(p.empty() ? 2 : 1813); return false;
}
// Buffer layout: [wide resource][pad]["FE2X"][ansi scratch]
static u32 al4(u32 x) { return (x + 3) & ~3u; }
static u32 ver_size(const std::string& f, u32 h) {
    if (h) w32(h, 0);
    std::vector<u8> d; if (!ver_load(f, d)) return 0;
    return al4(d.size()) + 8 + d.size();
}
static u32 ver_get(const std::string& f, u32 n, u32 buf) {
    std::vector<u8> d; if (!ver_load(f, d)) return 0;
    memset(gptr(buf), 0, n);
    memcpy(gptr(buf), d.data(), std::min<u32>(n, d.size()));
    u32 o = al4(d.size());
    if (n >= o + 8 + d.size()) { memcpy(gptr(buf + o), "FE2X", 4); w32(buf + o + 4, o); }
    return 1;
}
struct Node { u32 at, len, vl, type, val, kids; std::string key; };
static Node node(u32 at) {
    Node n{at, r16(at), r16(at + 2), r16(at + 4), 0, 0, wtoa(at + 6)};
    n.val = al4(at + 6 + 2 * (n.key.size() + 1));
    n.kids = al4(n.val + (n.type ? 2 * n.vl : n.vl));
    return n;
}
static bool child(const Node& p, const std::string& k, Node& out) {
    for (u32 c = p.kids; c + 6 <= p.at + p.len;) {
        Node n = node(c); if (n.len < 6) break;
        if (lower(n.key) == lower(k)) { out = n; return true; }
        c = al4(c + n.len);
    }
    return false;
}
static u32 ver_query(u32 buf, const std::string& path, u32 pp, u32 pl, bool w) {
    if (!buf) return 0;
    Node n = node(buf);
    for (auto& part : split_str(path, '\\')) {
        if (part.empty()) continue;
        Node c;
        if (!child(n, part, c)) {
            // Fall back to the only string table present, as many callers hardcode 040904E4.
            if (lower(n.key) == "stringfileinfo" && n.kids + 6 <= n.at + n.len && r16(n.kids) >= 6) c = node(n.kids);
            else return k_err(1813);
        }
        n = c;
    }
    u32 val = n.val, len = n.vl;
    if (!w && n.type == 1 && len) {
        std::string s = wtoa(val);
        u32 total = al4(r16(buf)), dst = 0;
        // The resource length in the header may be shorter than the block we stored.
        for (u32 o = total; o < total + 64; o += 4) if (!memcmp(gptr(buf + o), "FE2X", 4)) { dst = buf + o + 8 + (val - buf); break; }
        if (!dst) { static std::map<u32, u32> spill; u32& sp = spill[val]; if (sp) gfree(sp); dst = sp = galloc(s.size() + 1); }
        gstrcpy(dst, s, s.size() + 1); val = dst; len = s.size() + 1;
    }
    if (pp) w32(pp, val);
    if (pl) w32(pl, len);
    return len || !n.type ? 1 : 0;
}
V(GetFileVersionInfoSizeA, 2) { return ver_size(gstr(a[0]), a[1]); }
V(GetFileVersionInfoSizeW, 2) { return ver_size(wtoa(a[0]), a[1]); }
V(GetFileVersionInfoA, 4) { return ver_get(gstr(a[0]), a[2], a[3]); }
V(GetFileVersionInfoW, 4) { return ver_get(wtoa(a[0]), a[2], a[3]); }
V(VerQueryValueA, 4) { return ver_query(a[0], gstr(a[1]), a[2], a[3], false); }
V(VerQueryValueW, 4) { return ver_query(a[0], wtoa(a[1]), a[2], a[3], true); }
V(VerLanguageNameA, 3) { std::string s = "English (United States)"; gstrcpy(a[1], s, a[2]); return std::min<u32>(s.size(), a[2] ? a[2] - 1 : 0); }
V(VerLanguageNameW, 3) { return atow(a[1], "English (United States)", a[2]); }
V(VerFindFileA, 8) { return 0; }
V(VerInstallFileA, 8) { return 0; }

// ---- lz32: SZDD (LZSS) decompression ----
u32 k_openfile16(const std::string& name, u32 of, u32 mode);
struct LZ { std::vector<u8> d; u32 pos = 0; u32 h; };
static std::map<u32, LZ> lzs;
static u32 lznext = 0x400;
static const u8 SZDD[8] = {'S', 'Z', 'D', 'D', 0x88, 0xf0, 0x27, 0x33};

static std::vector<u8> unszdd(const u8* s, size_t n, u32 outlen) {
    std::vector<u8> o; o.reserve(outlen);
    u8 win[4096]; memset(win, ' ', sizeof win); u32 wp = 4096 - 16; size_t i = 0;
    while (i < n && o.size() < outlen) {
        u8 ctl = s[i++];
        for (int b = 0; b < 8 && i < n && o.size() < outlen; b++, ctl >>= 1) {
            if (ctl & 1) { u8 c = s[i++]; o.push_back(c); win[wp] = c; wp = (wp + 1) & 4095; }
            else {
                if (i + 1 >= n) { i = n; break; }
                u32 m = s[i] | (s[i + 1] & 0xf0) << 4, l = (s[i + 1] & 15) + 3; i += 2;
                while (l-- && o.size() < outlen) { u8 c = win[m]; m = (m + 1) & 4095; o.push_back(c); win[wp] = c; wp = (wp + 1) & 4095; }
            }
        }
    }
    return o;
}
static u32 lz_init(u32 h) {
    VFile* f = handle_file(h); if (!f) return -1;
    u8 hd[14]; s64 o = vfs_seek(f, 0, 1);
    vfs_seek(f, 0, 0);
    if (vfs_read(f, hd, 14) != 14 || memcmp(hd, SZDD, 8)) { vfs_seek(f, o, 0); return h; }
    if (hd[8] != 'A') return -8;
    u32 len; memcpy(&len, hd + 10, 4);
    std::vector<u8> c(vfs_size(f) - 14); vfs_read(f, c.data(), c.size());
    u32 id = lznext++; if (lznext > 0x7ff) lznext = 0x400;
    lzs[id] = {unszdd(c.data(), c.size(), len), 0, h};
    return id;
}
static std::string mangle(std::string p) { if (!p.empty()) p.back() = '_'; return p; }
static u32 lz_open(const std::string& p, u32 of, u32 mode) {
    u32 h = k_openfile16(p, of, mode);
    if (h == 0xffffffff && !(mode & 0x1200)) { u32 h2 = k_openfile16(mangle(p), of, mode); if (h2 != 0xffffffff) h = h2; else k_openfile16(p, of, mode); }
    if (h == 0xffffffff || (mode & 0x4303)) return h;
    return lz_init(h);
}
L(LZOpenFileA, 3) { return lz_open(gstr(a[0]), a[1], a[2]); }
L(LZOpenFileW, 3) { return lz_open(wtoa(a[0]), a[1], a[2]); }
L(LZInit, 1) { return lz_init(a[0]); }
L(LZStart, 0) { return 1; }
L(LZDone, 0) { return 0; }
L(LZRead, 3) {
    if (a.i(2) < 0) return -7;
    auto it = lzs.find(a[0]);
    if (it == lzs.end()) { VFile* f = handle_file(a[0]); return f ? (u32)vfs_read(f, gptr(a[1]), a[2]) : -1; }
    auto& z = it->second; u32 n = z.pos < z.d.size() ? std::min<u32>(a[2], z.d.size() - z.pos) : 0;
    memcpy(gptr(a[1]), z.d.data() + std::min<u32>(z.pos, z.d.size()), n); z.pos += n; return n;
}
L(LZSeek, 3) {
    auto it = lzs.find(a[0]);
    if (it == lzs.end()) { VFile* f = handle_file(a[0]); if (!f) return -1; s64 r = vfs_seek(f, a.i(1), a[2]); return r < 0 ? -7 : r; }
    auto& z = it->second; s64 b = a[2] == 0 ? 0 : a[2] == 1 ? z.pos : z.d.size(), r = b + a.i(1);
    if (r < 0 || a[2] > 2) return -7;
    return z.pos = r;
}
L(LZClose, 1) {
    auto it = lzs.find(a[0]);
    if (it == lzs.end()) h_close(a[0]); else { h_close(it->second.h); lzs.erase(it); }
    return 0;
}
static u32 lz_copy(u32 s, u32 d) {
    VFile* o = handle_file(d); if (!o) return -2;
    std::vector<u8> buf;
    auto it = lzs.find(s);
    if (it != lzs.end()) buf = it->second.d;
    else {
        u32 h = lz_init(s); if ((s32)h < 0) return h;
        if (h != s) { buf = lzs[h].d; lzs.erase(h); }
        else { VFile* f = handle_file(s); vfs_seek(f, 0, 0); buf.resize(vfs_size(f)); vfs_read(f, buf.data(), buf.size()); }
    }
    return vfs_write(o, buf.data(), buf.size()) < 0 ? -4 : buf.size();
}
L(LZCopy, 2) { return lz_copy(a[0], a[1]); }
L(CopyLZFile, 2) { return lz_copy(a[0], a[1]); }
L(GetExpandedNameA, 2) {
    std::string p = gstr(a[0]); VFile* f = vfs_open(p); if (!f) return -1;
    u8 hd[14] = {}; vfs_read(f, hd, 14); vfs_close(f);
    if (!memcmp(hd, SZDD, 8) && !p.empty() && p.back() == '_') p.back() = hd[9];
    gstrcpy(a[1], p, p.size() + 1); return 1;
}
