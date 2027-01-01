// Icons, cursors, bitmap loading and pixel helpers.
#include "uiint.h"
#include "mouse.h"

namespace ui {

static std::map<u32, Icon> icons;
static u32 inext = 0x40000;
static std::map<std::string, u32> icache;

static u16 g16(const u8* p) { u16 v; memcpy(&v, p, 2); return v; }
static u32 g32(const u8* p) { u32 v; memcpy(&v, p, 4); return v; }

bool decode_dib(const u8* d, u32 n, Img& out, const u8* bits, int forceh) {
    if (n < 12) return false;
    u32 hs = g32(d); int w, h, bpp; u32 comp = 0, used = 0; int pe = 4;
    if (hs == 12) { w = g16(d + 4); h = g16(d + 6); bpp = g16(d + 10); pe = 3; }
    else if (hs >= 40 && hs <= 124 && n >= 40) { w = g32(d + 4); h = g32(d + 8); bpp = g16(d + 14); comp = g32(d + 16); used = g32(d + 32); }
    else return false;
    bool td = h < 0; h = abs(h); if (forceh) h = forceh;
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return false;
    u32 nc = bpp <= 8 ? (used && used <= 256 ? used : 1u << bpp) : std::min<u32>(used, 256);
    const u8* pal = d + hs;
    u32 rm = 0x7c00, gm = 0x3e0, bm = 0x1f;
    if (comp == 3) { rm = g32(d + 40); gm = g32(d + 44); bm = g32(d + 48); if (hs == 40) pal += 12; }
    else if (bpp == 32) { rm = 0xff0000; gm = 0xff00; bm = 0xff; }
    if (!bits) bits = pal + nc * pe;
    const u8* end = d + n;
    u32 P[256] = {};
    if (bpp <= 8) for (u32 i = 0; i < nc && pal + i * pe + 3 <= end; i++) P[i] = 0xff000000 | pal[i * pe] | pal[i * pe + 1] << 8 | pal[i * pe + 2] << 16;
    out.w = w; out.h = h; out.px.assign(w * h, 0xff000000);
    auto row = [&](int y) { return &out.px[(td ? y : h - 1 - y) * w]; };
    if (comp == 1 || comp == 2) {
        const u8* p = bits; int x = 0, y = 0;
        auto put = [&](int v) { if (x < w && y < h) row(y)[x] = P[v]; x++; };
        while (p + 1 < end && y < h) {
            int c = p[0], v = p[1]; p += 2;
            if (c) { for (int i = 0; i < c; i++) put(comp == 1 ? v : (i & 1 ? v & 15 : v >> 4)); }
            else if (v == 0) { x = 0; y++; }
            else if (v == 1) break;
            else if (v == 2) { if (p + 1 >= end) break; x += p[0]; y += p[1]; p += 2; }
            else {
                int nb = comp == 1 ? v : (v + 1) / 2;
                if (p + nb > end) break;
                for (int i = 0; i < v; i++) put(comp == 1 ? p[i] : (i & 1 ? p[i / 2] & 15 : p[i / 2] >> 4));
                p += (nb + 1) & ~1;
            }
        }
        return true;
    }
    if (comp != 0 && comp != 3) return false;
    int stride = ((w * bpp + 31) / 32) * 4;
    auto chan = [](u32 v, u32 m) -> u32 { if (!m) return 0; int s = __builtin_ctz(m); u32 mm = m >> s; return ((v & m) >> s) * 255 / mm; };
    for (int y = 0; y < h; y++) {
        const u8* s = bits + (size_t)y * stride;
        if (s + stride > end && s + (w * bpp + 7) / 8 > end) break;
        u32* o = row(y);
        for (int x = 0; x < w; x++) switch (bpp) {
            case 1: o[x] = P[(s[x >> 3] >> (7 - (x & 7))) & 1]; break;
            case 4: o[x] = P[(s[x >> 1] >> ((x & 1) ? 0 : 4)) & 15]; break;
            case 8: o[x] = P[s[x]]; break;
            case 16: { u32 v = g16(s + 2 * x); o[x] = 0xff000000 | chan(v, rm) << 16 | chan(v, gm) << 8 | chan(v, bm); break; }
            case 24: o[x] = 0xff000000 | s[3 * x] | s[3 * x + 1] << 8 | s[3 * x + 2] << 16; break;
            case 32: { u32 v = g32(s + 4 * x); o[x] = comp == 3 ? 0xff000000 | chan(v, rm) << 16 | chan(v, gm) << 8 | chan(v, bm) : v; break; }
        }
    }
    return true;
}

static void bih(u32 p, int w, int h) { memset(gptr(p), 0, 40); w32(p, 40); w32(p + 4, w); w32(p + 8, -h); w16(p + 12, 1); w16(p + 14, 32); }
u32 make_bitmap(const Img& i) {
    if (i.w <= 0 || i.h <= 0) return 0;
    GBuf b(40 + i.px.size() * 4 + 8);
    bih(b, i.w, i.h);
    u32* d = (u32*)gptr(b + 40);
    for (size_t k = 0; k < i.px.size(); k++) d[k] = i.px[k] & 0xffffff;
    return gdi_load_dib(b);
}
u32 make_mask(const Img& i) {
    int st = ((i.w + 15) / 16) * 2; GBuf b(st * i.h + 4);
    for (int y = 0; y < i.h; y++) for (int x = 0; x < i.w; x++) if ((i.px[y * i.w + x] >> 24) < 128) MEM[b + y * st + x / 8] |= 0x80 >> (x & 7);
    return G("CreateBitmap", {(u32)i.w, (u32)i.h, 1, 1, b});
}
bool read_bitmap(u32 bmp, Img& out) {
    int w = 0, h = 0;
    if (!bmp || !gdi_bitmap_size(bmp, w, h) || w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
    GBuf b(48), px(w * h * 4);
    bih(b, w, h);
    u32 dc = G("CreateCompatibleDC", {0});
    u32 r = G("GetDIBits", {dc, bmp, 0, (u32)h, px, b, 0});
    G("DeleteDC", {dc});
    if (!r) return false;
    out.w = w; out.h = h; out.px.resize(w * h);
    bool td = (s32)r32(b + 8) < 0;
    for (int y = 0; y < h; y++) { const u32* s = (const u32*)gptr(px + 4 * w * (td ? y : h - 1 - y)); for (int x = 0; x < w; x++) out.px[y * w + x] = s[x] | 0xff000000; }
    return true;
}

void draw_img(u32 dc, int x, int y, const Img& im, int cx, int cy) {
    if (im.w <= 0 || im.h <= 0) return;
    if (cx <= 0) cx = im.w; if (cy <= 0) cy = im.h;
    if (hasG("GdiAlphaBlend") && hasG("CreateDIBSection")) {
        static u32 sdc, sbmp, sbits; static int sw, sh;
        if (!sdc) sdc = G("CreateCompatibleDC", {0});
        if (im.w > sw || im.h > sh) {
            if (sbmp) { G("DeleteDC", {sdc}); G("DeleteObject", {sbmp}); sdc = G("CreateCompatibleDC", {0}); }
            sw = std::max(sw, std::max(im.w, 64)); sh = std::max(sh, std::max(im.h, 64));
            GBuf b(48); bih(b, sw, sh);
            sbmp = G("CreateDIBSection", {0, b, 0, b + 40, 0, 0}); sbits = r32(b + 40);
            G("SelectObject", {sdc, sbmp});
        }
        if (sbits) {
            for (int j = 0; j < im.h; j++) {
                u32* d = (u32*)gptr(sbits + 4 * sw * j); const u32* s = &im.px[j * im.w];
                for (int i = 0; i < im.w; i++) {
                    u32 p = s[i], al = p >> 24;
                    if (al == 255) d[i] = p; else if (!al) d[i] = 0;
                    else d[i] = al << 24 | (((p >> 16) & 255) * al / 255) << 16 | (((p >> 8) & 255) * al / 255) << 8 | ((p & 255) * al / 255);
                }
            }
            G("GdiAlphaBlend", {dc, (u32)x, (u32)y, (u32)cx, (u32)cy, sdc, 0, 0, (u32)im.w, (u32)im.h, 0x01ff0000});
            return;
        }
    }
    for (int j = 0; j < cy; j++) {
        const u32* s = &im.px[(j * im.h / cy) * im.w];
        int i = 0;
        while (i < cx) {
            u32 p = s[i * im.w / cx];
            if ((p >> 24) < 128) { i++; continue; }
            int e = i + 1;
            while (e < cx && s[e * im.w / cx] == p) e++;
            gdi_fill(dc, x + i, y + j, x + e, y + j + 1, ((p >> 16) & 255) | (p & 0xff00) | ((p & 255) << 16));
            i = e;
        }
    }
}

// ---------- icons ----------
Icon* icon_get(u32 h) { auto it = icons.find(h); return it == icons.end() ? nullptr : &it->second; }
u32 icon_new(const Img& i, bool cursor, int hx, int hy) {
    Icon& c = icons[inext += 4]; c.img = i; c.cursor = cursor; c.hx = hx; c.hy = hy; return inext;
}
static bool decode_icon(const u8* d, u32 n, Img& out) {
    if (n < 40 || g32(d) != 40) return false;
    int w = g32(d + 4), h = abs((int)g32(d + 8)) / 2, bpp = g16(d + 14);
    if (w <= 0 || h <= 0 || w > 512 || h > 512) return false;
    if (!decode_dib(d, n, out, nullptr, h)) return false;
    u32 used = g32(d + 32), nc = bpp <= 8 ? (used ? used : 1u << bpp) : 0;
    const u8* mask = d + 40 + nc * 4 + ((w * bpp + 31) / 32) * 4 * h;
    int ms = ((w + 31) / 32) * 4;
    bool alpha = false;
    if (bpp == 32) for (u32 p : out.px) if (p >> 24) { alpha = true; break; }
    if (alpha) return true;
    bool hasmask = mask + ms * h <= d + n;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        u32& p = out.px[y * w + x];
        bool m = hasmask && (mask[(h - 1 - y) * ms + x / 8] >> (7 - (x & 7))) & 1;
        p = m ? ((p & 0xffffff) ? 0xff000000 : 0) : (p | 0xff000000);
    }
    return true;
}
static Img art(const char* const* rows, int n, int scale) {
    Img im; im.w = strlen(rows[0]) * scale; im.h = n * scale; im.px.resize(im.w * im.h);
    for (int y = 0; y < im.h; y++) for (int x = 0; x < im.w; x++) {
        u32 c = 0;
        switch (rows[y / scale][x / scale]) {
        case 'k': c = 0xff000000; break; case 'w': c = 0xffffffff; break; case 'g': c = 0xffc0c0c0; break; case 'd': c = 0xff808080; break;
        case 'r': c = 0xffff0000; break; case 'G': c = 0xff00a000; break; case 'b': c = 0xff0000c0; break; case 'y': c = 0xffffff00; break; case 'n': c = 0xff000080; break;
        }
        im.px[y * im.w + x] = c;
    }
    return im;
}
static const char* const A_APP[] = {"................", "................", "kkkkkkkkkkkkkkk.", "knnnnnnnnnnnnnk.", "knnnnnnnnnnnnnk.", "kkkkkkkkkkkkkkk.", "kwwwwwwwwwwwwwk.", "kwrrwGGwbbbwwwk.", "kwrrwGGwbbbwwwk.", "kwwwwwwwwwwwwwk.", "kwddddddddwwwwk.", "kwwwwwwwwwwwwwk.", "kwddddddwwwwwwk.", "kwwwwwwwwwwwwwk.", "kkkkkkkkkkkkkkk.", "................"};
static const char* const A_ERR[] = {"................", ".....rrrrrr.....", "...rrrrrrrrrr...", "..rrrrrrrrrrrr..", "..rrwwrrrrwwrr..", ".rrrrwwrrwwrrrr.", ".rrrrrwwwwrrrrr.", ".rrrrrrwwrrrrrr.", ".rrrrrrwwrrrrrr.", ".rrrrrwwwwrrrrr.", ".rrrrwwrrwwrrrr.", "..rrwwrrrrwwrr..", "..rrrrrrrrrrrr..", "...rrrrrrrrrr...", ".....rrrrrr.....", "................"};
static const char* const A_WARN[] = {".......kk.......", "......kyyk......", "......kyyk......", ".....kyyyyk.....", ".....kykkyk.....", "....kyykkyyk....", "....kyykkyyk....", "...kyyykkyyyk...", "...kyyykkyyyk...", "..kyyyykkyyyyk..", "..kyyyyyyyyyyk..", ".kyyyyykkyyyyyk.", ".kyyyyykkyyyyyk.", "kyyyyyyyyyyyyyyk", "kkkkkkkkkkkkkkkk", "................"};
static const char* const A_INFO[] = {"................", "....kkkkkkkk....", "..kkwwwwwwwwkk..", ".kwwwwwbbwwwwwk.", ".kwwwwwbbwwwwwk.", "kwwwwwwwwwwwwwwk", "kwwwwwbbbwwwwwwk", "kwwwwwwbbwwwwwwk", "kwwwwwwbbwwwwwwk", "kwwwwwwbbwwwwwwk", ".kwwwwbbbbwwwwk.", ".kwwwwwwwwwwwwk.", "..kkwwwwwwwwkk..", "....kkwwkkkk....", "......kwk.......", ".......k........"};
static const char* const A_QUES[] = {"................", "....kkkkkkkk....", "..kkwwwwwwwwkk..", ".kwwwwbbbbwwwwk.", ".kwwwbbwwbbwwwk.", "kwwwwbbwwbbwwwwk", "kwwwwwwwbbwwwwwk", "kwwwwwwbbwwwwwwk", "kwwwwwwbbwwwwwwk", "kwwwwwwwwwwwwwwk", ".kwwwwwbbwwwwwk.", ".kwwwwwwwwwwwwk.", "..kkwwwwwwwwkk..", "....kkwwkkkk....", "......kwk.......", ".......k........"};
static const char* const A_CUR[] = {"k..........", "kk.........", "kwk........", "kwwk.......", "kwwwk......", "kwwwwk.....", "kwwwwwk....", "kwwwwwwk...", "kwwwwwwwk..", "kwwwwwwwwk.", "kwwwwwkkkkk", "kwwkwwk....", "kwk.kwwk...", "kk..kwwk...", "k....kwwk..", ".....kwwk..", "......kk..."};

u32 sys_cursor(u32 id) {
    std::string k = "c" + std::to_string(id);
    auto it = icache.find(k); if (it != icache.end()) return it->second;
    Img im = art(A_CUR, 17, 1), full; full.w = full.h = 32; full.px.assign(1024, 0);
    for (int y = 0; y < im.h; y++) for (int x = 0; x < im.w; x++) full.px[y * 32 + x] = im.px[y * im.w + x];
    u32 h = icon_new(full, true); icons[h].shared = true; return icache[k] = h;
}
static u32 sys_icon(u32 id) {
    std::string k = "i" + std::to_string(id);
    auto it = icache.find(k); if (it != icache.end()) return it->second;
    const char* const* a = id == 32513 ? A_ERR : id == 32514 ? A_QUES : id == 32515 ? A_WARN : id == 32516 ? A_INFO : A_APP;
    u32 h = icon_new(art(a, 16, 2)); icons[h].shared = true; return icache[k] = h;
}
static int score(int w, int h, int bpp, int cx, int cy) {
    return abs(w - cx) * 100 + abs(h - cy) * 100 + (bpp > 8 ? 20 : 8 - std::min(bpp, 8)) + (w < cx ? 50 : 0);
}
static u32 icon_from_res(u32 data, u32 n, bool cursor) {
    const u8* d = MEM + data; int hx = 0, hy = 0;
    if (cursor) { if (n < 4) return 0; hx = g16(d); hy = g16(d + 2); d += 4; n -= 4; }
    Img im; if (!decode_icon(d, n, im)) return 0;
    return icon_new(im, cursor, hx, hy);
}
static u32 best_entry(u32 grp, u32 n, bool cursor, int cx, int cy) {
    if (n < 6) return 0;
    int cnt = r16(grp + 4), best = 1 << 30; u32 id = 0;
    for (int i = 0; i < cnt && 6 + 14 * i + 14 <= (int)n; i++) {
        u32 e = grp + 6 + 14 * i; int w, h, bpp;
        if (cursor) { w = r16(e); h = r16(e + 2) / 2; bpp = r16(e + 6); }
        else { w = r8(e) ? r8(e) : 256; h = r8(e + 1) ? r8(e + 1) : 256; bpp = r16(e + 6); if (!bpp) bpp = r8(e + 2) == 16 ? 4 : r8(e + 2) == 2 ? 1 : 8; }
        int s = score(w, h, bpp, cx ? cx : 32, cy ? cy : 32);
        if (s < best) { best = s; id = r16(e + 12); }
    }
    return id;
}
u32 load_icon(u32 inst, u32 name, bool cursor, int cx, int cy) {
    Module* m = inst ? mod_at(inst) : nullptr;
    if (!inst || !m || m->builtin) return cursor ? sys_cursor(name) : sys_icon(name);
    std::string k = std::to_string(inst) + (cursor ? "c" : "i") + (name < 0x10000 ? "#" + std::to_string(name) : lower(S(name))) + "/" + std::to_string(cx);
    auto it = icache.find(k); if (it != icache.end()) return it->second;
    u32 n = 0, grp = res_find(inst, cursor ? 12 : 14, name, &n);
    if (!grp) return 0;
    u32 id = best_entry(grp, n, cursor, cx, cy);
    u32 d = id ? res_find(inst, cursor ? 1 : 3, id, &n) : 0;
    u32 h = d ? icon_from_res(d, n, cursor) : 0;
    if (h) { icons[h].shared = true; icache[k] = h; }
    return h;
}
static u32 icon_from_file(const std::string& path, bool cursor, int cx, int cy) {
    std::vector<u8> f; if (!vfs_load(path, f) || f.size() < 22) return 0;
    const u8* d = f.data();
    if (f.size() > 12 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "ACON", 4)) {
        for (size_t i = 12; i + 22 < f.size(); i++) if (!memcmp(d + i, "icon", 4)) { f.erase(f.begin(), f.begin() + i + 8); d = f.data(); break; }
    }
    int type = g16(d + 2), cnt = g16(d + 4);
    if (g16(d) || (type != 1 && type != 2)) return 0;
    int best = 1 << 30, bi = -1;
    for (int i = 0; i < cnt && 6 + 16 * i + 16 <= (int)f.size(); i++) {
        const u8* e = d + 6 + 16 * i; int s = score(e[0] ? e[0] : 256, e[1] ? e[1] : 256, type == 2 ? 1 : (g16(e + 6) ? g16(e + 6) : 4), cx ? cx : 32, cy ? cy : 32);
        if (s < best) { best = s; bi = i; }
    }
    if (bi < 0) return 0;
    const u8* e = d + 6 + 16 * bi; u32 sz = g32(e + 8), off = g32(e + 12);
    if (off >= f.size()) return 0;
    Img im; if (!decode_icon(d + off, std::min<u32>(sz, f.size() - off), im)) return 0;
    return icon_new(im, cursor, type == 2 ? g16(e + 4) : 0, type == 2 ? g16(e + 6) : 0);
}
void draw_icon(u32 dc, int x, int y, u32 icon, int cx, int cy) { if (Icon* i = icon_get(icon)) draw_img(dc, x, y, i->img, cx, cy); }

// ---------- bitmaps ----------
static void map3d(Img& im, u32 flags) {
    if (flags & LR_LOADMAP3DCOLORS) for (u32& p : im.px) {
        auto cv = [](u32 c) { return 0xff000000 | (c & 255) << 16 | (c & 0xff00) | ((c >> 16) & 255); };
        u32 c = p & 0xffffff;
        if (c == 0x808080) p = cv(syscolor(COLOR_3DSHADOW)); else if (c == 0xc0c0c0) p = cv(syscolor(COLOR_3DFACE)); else if (c == 0xdfdfdf) p = cv(syscolor(COLOR_3DLIGHT));
    }
    if ((flags & LR_LOADTRANSPARENT) && !im.px.empty()) {
        u32 k = im.px[0] & 0xffffff, c = syscolor((flags & LR_LOADMAP3DCOLORS) ? COLOR_3DFACE : COLOR_WINDOW);
        c = 0xff000000 | (c & 255) << 16 | (c & 0xff00) | ((c >> 16) & 255);
        for (u32& p : im.px) if ((p & 0xffffff) == k) p = c;
    }
}
static Img scaled(const Img& s, int cx, int cy) {
    if (cx <= 0 && cy <= 0) return s;
    if (cx <= 0) cx = s.w; if (cy <= 0) cy = s.h;
    if (cx == s.w && cy == s.h) return s;
    Img o; o.w = cx; o.h = cy; o.px.resize(cx * cy);
    for (int y = 0; y < cy; y++) for (int x = 0; x < cx; x++) o.px[y * cx + x] = s.px[(y * s.h / cy) * s.w + x * s.w / cx];
    return o;
}
static void opaque(Img& im) { for (u32& p : im.px) p |= 0xff000000; }
static u32 oem_bitmap(u32 id) {
    Img im; im.w = im.h = 13; im.px.assign(169, 0xffffffff);
    for (int i = 0; i < 7; i++) { im.px[(6 + (i < 3 ? i : 4 - i)) * 13 + 3 + i] = 0xff000000; }
    return make_bitmap(im);
}
static u32 load_bmp_ex(u32 inst, u32 name, u32 flags, int cx, int cy) {
    Img im; bool dec = false; u32 res = 0, n = 0; std::string path; std::vector<u8> f; u32 off = 0;
    bool mod = (flags & (LR_LOADMAP3DCOLORS | LR_LOADTRANSPARENT)) || cx > 0 || cy > 0;
    if (flags & LR_LOADFROMFILE) {
        path = S(name);
        if (!vfs_load(path, f) || f.size() < 26 || f[0] != 'B' || f[1] != 'M') { set_last_error(2); return 0; }
        off = g32(&f[10]);
        if (mod) dec = off < f.size() && decode_dib(&f[14], f.size() - 14, im, &f[off]);
    } else {
        if (!inst) return name >= 32734 && name < 32768 ? oem_bitmap(name) : 0;
        res = res_find(inst, 2, name, &n);
        if (!res) { set_last_error(1814); return 0; }
        if (mod) dec = decode_dib(MEM + res, n, im);
    }
    if (dec) {
        opaque(im);
        if ((flags & (LR_LOADMAP3DCOLORS | LR_LOADTRANSPARENT)) || (cx > 0 && cx != im.w) || (cy > 0 && cy != im.h)) {
            map3d(im, flags); return make_bitmap(scaled(im, cx, cy));
        }
    }
    if (flags & LR_CREATEDIBSECTION) {
        GBuf tmp(res ? 16 : f.size() + 16), out(4);
        u32 hdr = res, bits = 0;
        if (!res) { memcpy(gptr(tmp), f.data(), f.size()); hdr = tmp + 14; bits = tmp + off; }
        if (r32(hdr) == 40 && (r32(hdr + 16) == 0 || r32(hdr + 16) == 3)) {
            if (!bits) { u32 bpp = r16(hdr + 14), used = r32(hdr + 32); bits = hdr + 40 + 4 * (bpp <= 8 ? (used ? used : 1u << bpp) : used) + (r32(hdr + 16) == 3 ? 12 : 0); }
            u32 h = G("CreateDIBSection", {0, hdr, 0, out, 0, 0});
            if (h) { G("SetDIBits", {0, h, 0, (u32)abs((int)r32(hdr + 8)), bits, hdr, 0}); return h; }
        }
    }
    return res ? gdi_load_dib(res) : gdi_load_bmp(path);
}
u32 load_bitmap(u32 inst, u32 name, u32 flags) { return load_bmp_ex(inst, name, flags, 0, 0); }

void reset_images() { std::erase_if(icache, [](auto& e) { return e.first[0] != 'c' && e.first[0] != 'i'; }); }
U(LoadBitmapA, 2) { return load_bitmap(a[0], a[1]); }
U(LoadIconA, 2) { u32 h = load_icon(a[0], a[1], false); return h ? h : (a[1] >= 32512 && a[1] < 32518) ? sys_icon(a[1]) : 0; }
U(LoadCursorA, 2) { u32 h = load_icon(a[0], a[1], true); return h ? h : (a[1] >= 32512 && a[1] < 32700) ? sys_cursor(a[1]) : 0; }
U(LoadCursorFromFileA, 1) { return icon_from_file(S(a[0]), true, 32, 32); }
U(LoadImageA, 6) {
    u32 type = a[2], fl = a[5]; int cx = a.i(3), cy = a.i(4);
    if (type == IMAGE_BITMAP) return load_bmp_ex(a[0], a[1], fl, cx, cy);
    if (type > IMAGE_CURSOR) return 0;
    bool c = type == IMAGE_CURSOR;
    if (fl & LR_LOADFROMFILE) return icon_from_file(S(a[1]), c, cx, cy);
    return load_icon(a[0], a[1], c, cx, cy);
}
U(CopyImage, 5) {
    if (a[1] == IMAGE_BITMAP) { Img im; return read_bitmap(a[0], im) ? make_bitmap(scaled(im, a.i(2), a.i(3))) : 0; }
    Icon* i = icon_get(a[0]); if (!i) return 0;
    Icon c = *i; return icon_new(scaled(c.img, a.i(2), a.i(3)), c.cursor, c.hx, c.hy);
}
U(CopyIcon, 1) { Icon* i = icon_get(a[0]); if (!i) return 0; Icon c = *i; return icon_new(c.img, c.cursor, c.hx, c.hy); }
static u32 destroy_icon(u32 h) { Icon* i = icon_get(h); if (!i) return 0; if (!i->shared) icons.erase(h); return 1; }
U(DestroyIcon, 1) { return destroy_icon(a[0]); }
U(DestroyCursor, 1) { return destroy_icon(a[0]); }
U(LookupIconIdFromDirectoryEx, 5) { return okp(a[0]) ? best_entry(a[0], 6 + 14 * r16(a[0] + 4), !a[1], a.i(2), a.i(3)) : 0; }
U(LookupIconIdFromDirectory, 2) { return okp(a[0]) ? best_entry(a[0], 6 + 14 * r16(a[0] + 4), !a[1], 32, 32) : 0; }
U(CreateIconFromResourceEx, 7) { return okp(a[0]) ? icon_from_res(a[0], a[1], !a[2]) : 0; }
U(CreateIconFromResource, 4) { return okp(a[0]) ? icon_from_res(a[0], a[1], !a[2]) : 0; }

static Img from_ddb(int w, int h, int bpp, u32 andb, u32 xorb) {
    Img im; im.w = w; im.h = h; im.px.assign(w * h, 0);
    int ms = ((w + 15) / 16) * 2, xs = ((w * bpp + 15) / 16) * 2;
    static const u32 vga[16] = {0, 0x800000, 0x8000, 0x808000, 0x80, 0x800080, 0x8080, 0xc0c0c0, 0x808080, 0xff0000, 0xff00, 0xffff00, 0xff, 0xff00ff, 0xffff, 0xffffff};
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        bool m = okp(andb) && (r8(andb + y * ms + x / 8) >> (7 - (x & 7))) & 1;
        u32 c = 0, p = xorb + y * xs;
        if (okp(xorb)) switch (bpp) {
            case 1: c = (r8(p + x / 8) >> (7 - (x & 7))) & 1 ? 0xffffff : 0; break;
            case 4: c = vga[(r8(p + x / 2) >> ((x & 1) ? 0 : 4)) & 15]; break;
            case 8: c = r8(p + x) * 0x010101; break;
            case 16: { u32 v = r16(p + 2 * x); c = ((v >> 11) * 255 / 31) << 16 | (((v >> 5) & 63) * 255 / 63) << 8 | ((v & 31) * 255 / 31); break; }
            case 24: c = r8(p + 3 * x) | r8(p + 3 * x + 1) << 8 | r8(p + 3 * x + 2) << 16; break;
            case 32: c = r32(p + 4 * x) & 0xffffff; break;
        }
        im.px[y * w + x] = m ? 0 : c | 0xff000000;
    }
    return im;
}
U(CreateIcon, 7) { int w = a.i(1), h = a.i(2); if (w <= 0 || h <= 0 || w > 512 || h > 512) return 0; return icon_new(from_ddb(w, h, (a[3] & 255) * (a[4] & 255), a[5], a[6])); }
U(CreateCursor, 7) { int w = a.i(3), h = a.i(4); if (w <= 0 || h <= 0 || w > 512 || h > 512) return 0; return icon_new(from_ddb(w, h, 1, a[5], a[6]), true, a.i(1), a.i(2)); }
U(CreateIconIndirect, 1) {
    u32 p = a[0]; Img mask, col, im;
    if (!read_bitmap(r32(p + 12), mask)) return 0;
    if (r32(p + 16) && read_bitmap(r32(p + 16), col)) {
        im = col;
        for (size_t i = 0; i < im.px.size() && i < mask.px.size(); i++) im.px[i] = (mask.px[i] & 0xffffff) ? 0 : im.px[i] | 0xff000000;
    } else {
        im.w = mask.w; im.h = mask.h / 2; im.px.resize(im.w * im.h);
        for (size_t i = 0; i < im.px.size(); i++) im.px[i] = (mask.px[i] & 0xffffff) ? 0 : mask.px[i + im.px.size()] | 0xff000000;
    }
    return icon_new(im, !r32(p), r32(p + 4), r32(p + 8));
}
U(GetIconInfo, 2) {
    Icon* i = icon_get(a[0]); if (!i) return 0;
    Img c = i->img;
    for (size_t k = 0; k < c.px.size(); k++) { bool t = (c.px[k] >> 24) < 128; c.px[k] = t ? 0xff000000 : c.px[k] | 0xff000000; }
    u32 v[] = {!i->cursor, (u32)(i->cursor ? i->hx : i->img.w / 2), (u32)(i->cursor ? i->hy : i->img.h / 2), make_mask(i->img), make_bitmap(c)};
    memcpy(gptr(a[1]), v, 20); return 1;
}
// ---------- cursor ----------
static int cursor_count = 0;
static void upd_cursor() { host_show_cursor(cursor_count >= 0 && g_cursor); }
void set_cursor(u32 c) { if (c == g_cursor) return; bool was = g_cursor != 0; g_cursor = c; if (was != (c != 0)) upd_cursor(); }
U(SetCursor, 1) { u32 o = g_cursor; g_cursor = a[0]; upd_cursor(); return o; }
U(GetCursor, 0) { return g_cursor; }
U(ShowCursor, 1) { cursor_count += a[0] ? 1 : -1; host_show_cursor(cursor_count >= 0); return cursor_count; }
U(SetSystemCursor, 2) { return 1; }
U(GetCursorPos, 1) { if (g_mouse_hooks) g_mouse_hooks->get_pos(); w32(a[0], g_mx); w32(a[0] + 4, g_my); return 1; }
U(SetCursorPos, 2) { if (g_mouse_hooks) g_mouse_hooks->set_pos(a.i(0), a.i(1)); g_mx = a.i(0); g_my = a.i(1); host_warp_mouse((g_mx + .5f) / g_screen_w, (g_my + .5f) / g_screen_h); return 1; }
static Rc cliprc; static bool clipped;
U(ClipCursor, 1) { clipped = okp(a[0]); if (clipped) cliprc = getrc(a[0]); return 1; }
U(GetClipCursor, 1) { putrc(a[0], clipped ? cliprc : Rc{0, 0, g_screen_w, g_screen_h}); return 1; }

}  // namespace ui
