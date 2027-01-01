// DIB pixel conversion and software video decoders (raw, MS RLE, MS Video 1, Cinepak).
#include "media.h"

namespace med {

const u32* pal332() {
    static u32 p[256];
    if (!p[255]) for (int i = 0; i < 256; i++) p[i] = 0xFF000000 | ((i >> 5) * 255 / 7) << 16 | (((i >> 2) & 7) * 255 / 7) << 8 | (i & 3) * 85;
    return p;
}

namespace {
struct Chan {
    u32 m = 0; int sh = 0; u32 mx = 0;
    explicit Chan(u32 mask) : m(mask) { if (m) { sh = __builtin_ctz(m); mx = m >> sh; } }
    u32 get(u32 v) const { return m ? ((v & m) >> sh) * 255 / mx : 0; }
    u32 put(u32 c) const { return m ? ((c * mx + 127) / 255) << sh : 0; }
};
inline u32 x555(u32 v) { u32 r = (v >> 10) & 31, g = (v >> 5) & 31, b = v & 31; return 0xFF000000 | (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2); }
inline u32 x565(u32 v) { u32 r = v >> 11, g = (v >> 5) & 63, b = v & 31; return 0xFF000000 | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2); }
inline u8 cl(int v) { return u8(v < 0 ? 0 : v > 255 ? 255 : v); }
inline u32 rgb(int r, int g, int b) { return 0xFF000000 | cl(r) << 16 | cl(g) << 8 | cl(b); }
}  // namespace

bool dib_parse(const u8* bi, size_t avail, Dib& d) {
    if (avail < 40) return false;
    u32 hs = ld<u32>(bi);
    if (hs < 40 || hs > 4096) return false;
    d.w = ld<s32>(bi + 4);
    s32 h = ld<s32>(bi + 8);
    d.topdown = h < 0; d.h = abs(h);
    d.bpp = ld<u16>(bi + 14); d.comp = ld<u32>(bi + 16); d.size = ld<u32>(bi + 20);
    if (d.w <= 0 || d.h <= 0 || d.w > 8192 || d.h > 8192) return false;
    d.pf = PixFmt{d.bpp, 0xFF0000, 0xFF00, 0xFF};
    if (d.bpp == 16) d.pf = {16, 0x7C00, 0x3E0, 0x1F};
    if (d.comp == 3 && avail >= 52) { d.pf.rm = ld<u32>(bi + 40); d.pf.gm = ld<u32>(bi + 44); d.pf.bm = ld<u32>(bi + 48); }
    d.ncol = 0;
    if (d.bpp <= 8 && d.bpp > 0) {
        u32 n = ld<u32>(bi + 32);
        if (!n || n > 256) n = 1 << d.bpp;
        if (avail > hs) n = std::min<u32>(n, u32((avail - hs) / 4)); else n = 0;
        d.ncol = n;
        for (u32 i = 0; i < 256; i++) d.pal[i] = i < n ? 0xFF000000 | (ld<u32>(bi + hs + 4 * i) & 0xFFFFFF) : pal332()[i];
    }
    return true;
}
bool dib_parse_g(u32 bi, Dib& d) { return gok(bi) && dib_parse(MEM + bi, 4096 + 1024, d); }

u32 bih_size(const PixFmt& pf) { return pf.bpp == 16 && pf.gm != 0x3E0 ? 52 : pf.bpp == 8 ? 40 + 1024 : 40; }
void make_bih(u8* bi, int w, int h, const PixFmt& pf, bool topdown) {
    u32 v[13] = {40, u32(w), u32(topdown ? -h : h), 1u | u32(pf.bpp) << 16, 0, u32(((w * pf.bpp + 31) / 32) * 4 * h)};
    u32 n = bih_size(pf);
    if (n == 52) { v[4] = 3; v[10] = pf.rm; v[11] = pf.gm; v[12] = pf.bm; }
    if (pf.bpp == 8) { v[8] = 256; for (int i = 0; i < 256; i++) { u32 c = pal332()[i] & 0xFFFFFF; memcpy(bi + 40 + 4 * i, &c, 4); } n = 40; }
    memcpy(bi, v, n);
}

void dib_to_image(const Dib& d, const u8* bits, Image& out) {
    if (out.w != d.w || out.h != d.h) out.size(d.w, d.h);
    int st = d.stride();
    Chan R(d.pf.rm), G(d.pf.gm), B(d.pf.bm);
    bool f555 = d.pf.rm == 0x7C00 && d.pf.gm == 0x3E0, f565 = d.pf.rm == 0xF800 && d.pf.gm == 0x7E0, f888 = d.pf.rm == 0xFF0000 && d.pf.gm == 0xFF00;
    for (int y = 0; y < d.h; y++) {
        const u8* s = bits + size_t(d.topdown ? y : d.h - 1 - y) * st;
        u32* o = &out.px[size_t(y) * d.w];
        switch (d.bpp) {
            case 1: for (int x = 0; x < d.w; x++) o[x] = d.pal[(s[x >> 3] >> (7 - (x & 7))) & 1]; break;
            case 4: for (int x = 0; x < d.w; x++) o[x] = d.pal[(s[x >> 1] >> ((x & 1) ? 0 : 4)) & 15]; break;
            case 8: for (int x = 0; x < d.w; x++) o[x] = d.pal[s[x]]; break;
            case 16:
                if (f555) for (int x = 0; x < d.w; x++) o[x] = x555(ld<u16>(s + 2 * x));
                else if (f565) for (int x = 0; x < d.w; x++) o[x] = x565(ld<u16>(s + 2 * x));
                else for (int x = 0; x < d.w; x++) { u32 v = ld<u16>(s + 2 * x); o[x] = 0xFF000000 | R.get(v) << 16 | G.get(v) << 8 | B.get(v); }
                break;
            case 24: for (int x = 0; x < d.w; x++) o[x] = 0xFF000000 | s[3 * x] | s[3 * x + 1] << 8 | s[3 * x + 2] << 16; break;
            case 32:
                if (f888) for (int x = 0; x < d.w; x++) o[x] = 0xFF000000 | ld<u32>(s + 4 * x);
                else for (int x = 0; x < d.w; x++) { u32 v = ld<u32>(s + 4 * x); o[x] = 0xFF000000 | R.get(v) << 16 | G.get(v) << 8 | B.get(v); }
                break;
        }
    }
}

void blit(const Image& src, Rect sr, u8* dst, int pitch, int dw, int dh, Rect dr, const PixFmt& pf) {
    if (src.px.empty() || dr.w <= 0 || dr.h <= 0 || sr.w <= 0 || sr.h <= 0) return;
    int x0 = std::max(dr.x, 0), x1 = std::min(dr.x + dr.w, dw), y0 = std::max(dr.y, 0), y1 = std::min(dr.y + dr.h, dh);
    if (x0 >= x1 || y0 >= y1) return;
    std::vector<int> xm(x1 - x0);
    for (int x = x0; x < x1; x++) xm[x - x0] = std::clamp(sr.x + int(s64(x - dr.x) * sr.w / dr.w), 0, src.w - 1);
    Chan R(pf.rm), G(pf.gm), B(pf.bm);
    bool f555 = pf.bpp == 16 && pf.rm == 0x7C00 && pf.gm == 0x3E0, f565 = pf.bpp == 16 && pf.rm == 0xF800 && pf.gm == 0x7E0;
    bool f888 = pf.bpp == 32 && pf.rm == 0xFF0000 && pf.gm == 0xFF00;
    for (int y = y0; y < y1; y++) {
        int sy = std::clamp(sr.y + int(s64(y - dr.y) * sr.h / dr.h), 0, src.h - 1);
        const u32* s = &src.px[size_t(sy) * src.w];
        u8* o = dst + ptrdiff_t(y) * pitch;
        for (int x = x0; x < x1; x++) {
            u32 c = s[xm[x - x0]];
            switch (pf.bpp) {
                case 8: o[x] = u8(((c >> 16) & 0xE0) | ((c >> 11) & 0x1C) | ((c >> 6) & 3)); break;
                case 16: {
                    u16 v = f565 ? u16(((c >> 8) & 0xF800) | ((c >> 5) & 0x7E0) | ((c >> 3) & 0x1F))
                          : f555 ? u16(((c >> 9) & 0x7C00) | ((c >> 6) & 0x3E0) | ((c >> 3) & 0x1F))
                          : u16(R.put((c >> 16) & 255) | G.put((c >> 8) & 255) | B.put(c & 255));
                    memcpy(o + 2 * x, &v, 2); break;
                }
                case 24: o[3 * x] = c; o[3 * x + 1] = c >> 8; o[3 * x + 2] = c >> 16; break;
                default: {
                    u32 v = f888 ? c : R.put((c >> 16) & 255) | G.put((c >> 8) & 255) | B.put(c & 255);
                    memcpy(o + 4 * x, &v, 4);
                }
            }
        }
    }
}

// ---------------- software decoders ----------------
namespace {
struct Raw : SoftCodec {
    Dib d;
    bool decode(const u8* p, u32 n) override {
        if (n < u32(d.stride()) * d.h) return false;
        dib_to_image(d, p, img);
        return true;
    }
};

struct Rle : SoftCodec {
    Dib d;
    void put(int x, int y, int c) { if (x >= 0 && x < d.w && y >= 0 && y < d.h) img.px[size_t(d.h - 1 - y) * d.w + x] = d.pal[c]; }
    bool decode(const u8* p, u32 n) override {
        int x = 0, y = 0; bool r4 = d.comp == 2;
        for (u32 i = 0; i + 1 < n;) {
            int c = p[i], v = p[i + 1]; i += 2;
            if (c) { for (int k = 0; k < c; k++) put(x++, y, r4 ? ((k & 1) ? v & 15 : v >> 4) : v); continue; }
            if (v == 0) { x = 0; y++; }
            else if (v == 1) break;
            else if (v == 2) { if (i + 1 >= n) break; x += p[i]; y += p[i + 1]; i += 2; }
            else {
                u32 nb = r4 ? (v + 1) / 2 : v;
                if (i + nb > n) break;
                for (int k = 0; k < v; k++) put(x++, y, r4 ? ((k & 1) ? p[i + k / 2] & 15 : p[i + k / 2] >> 4) : p[i + k]);
                i += (nb + 1) & ~1u;
            }
        }
        return true;
    }
};

struct MsVideo1 : SoftCodec {
    Dib d;
    bool decode(const u8* p, u32 n) override {
        bool b8 = d.bpp == 8;
        u32 i = 0; int skip = 0;
        auto col = [&]() -> u32 {
            if (b8) return i < n ? d.pal[p[i++]] : 0xFF000000;
            if (i + 1 >= n) { i = n; return 0xFF000000; }
            i += 2; return x555(ld<u16>(p + i - 2));
        };
        for (int by = d.h / 4 - 1; by >= 0; by--) for (int bx = 0; bx < d.w / 4; bx++) {
            if (skip) { skip--; continue; }
            if (i + 1 >= n) return true;
            u32 a = p[i], b = p[i + 1]; i += 2;
            if (!a && !b && i >= n) return true;
            if ((b & 0xFC) == 0x84) { skip = ((b - 0x84) << 8) + a - 1; continue; }
            u32 c[8]; int mode = 0;  // 0 two colors, 1 eight, 2 one
            if (b < 0x80) { c[0] = col(); c[1] = col(); if (!b8 && (p[i - 3] & 0x80)) { for (int k = 2; k < 8; k++) c[k] = col(); mode = 1; } }
            else if (b8 && b >= 0x90) { for (auto& k : c) k = col(); mode = 1; }
            else { c[0] = b8 ? d.pal[a] : x555(a | b << 8); mode = 2; }
            u32 fl = a | b << 8;
            for (int py = 0; py < 4; py++) for (int px = 0; px < 4; px++, fl >>= 1) {
                int q = mode == 1 ? ((py & 2) << 1) + (px & 2) : 0;
                img.px[size_t(by * 4 + 3 - py) * d.w + bx * 4 + px] = mode == 2 ? c[0] : c[q + ((fl & 1) ^ 1)];
            }
        }
        return true;
    }
};

struct Cinepak : SoftCodec {
    struct Strip { u32 v4[256][4] = {}, v1[256][4] = {}; };
    std::vector<Strip> strips;
    static u32 b16(const u8* p) { return p[0] << 8 | p[1]; }
    static u32 b24(const u8* p) { return p[0] << 16 | p[1] << 8 | p[2]; }
    static u32 b32(const u8* p) { return u32(p[0]) << 24 | b24(p + 1); }
    static void book(u32 (*cb)[4], int id, const u8* p, const u8* e) {
        int n = (id & 4) ? 4 : 6; u32 fl = 0, mask = 0;
        for (int i = 0; i < 256; i++) {
            if ((id & 1) && !(mask >>= 1)) { if (p + 4 > e) return; fl = b32(p); p += 4; mask = 0x80000000; }
            if ((id & 1) && !(fl & mask)) continue;
            if (p + n > e) return;
            for (int k = 0; k < 4; k++) {
                int y = p[k];
                if (n == 6) { int u = s8(p[4]), v = s8(p[5]); cb[i][k] = rgb(y + v * 2, y - u / 2 - v, y + u * 2); }
                else cb[i][k] = rgb(y, y, y);
            }
            p += n;
        }
    }
    void px(int x, int y, u32 c) { if (x < img.w && y < img.h) img.px[size_t(y) * img.w + x] = c; }
    void vecs(Strip& s, int id, int x1, int y1, int x2, int y2, const u8* p, const u8* e) {
        u32 fl = 0, mask = 0;
        auto bit = [&](bool& out) {
            if (!(mask >>= 1)) { if (p + 4 > e) return false; fl = b32(p); p += 4; mask = 0x80000000; }
            out = fl & mask; return true;
        };
        for (int y = y1; y < y2; y += 4) for (int x = x1; x < x2; x += 4) {
            bool b;
            if (id & 1) { if (!bit(b)) return; if (!b) continue; }
            bool four = false;
            if (!(id & 2) && !bit(four)) return;
            if (!four) {
                if (p >= e) return;
                u32* c = s.v1[*p++];
                for (int j = 0; j < 4; j++) for (int i = 0; i < 4; i++) px(x + i, y + j, c[(j >> 1) * 2 + (i >> 1)]);
            } else {
                if (p + 4 > e) return;
                for (int q = 0; q < 4; q++) {
                    u32* c = s.v4[*p++];
                    for (int k = 0; k < 4; k++) px(x + (q & 1) * 2 + (k & 1), y + (q >> 1) * 2 + (k >> 1), c[k]);
                }
            }
        }
    }
    bool decode(const u8* d, u32 n) override {
        if (n < 10) return false;
        int flags = d[0], ns = std::min<int>(b16(d + 8), 32), y0 = 0;
        if ((int)strips.size() < ns) strips.resize(ns);
        const u8 *p = d + 10, *e = d + n;
        for (int i = 0; i < ns && p + 12 <= e; i++) {
            u32 sz = b16(p + 2);
            if (sz < 12) return false;
            int y1 = b16(p + 4), x1 = b16(p + 6), y2 = b16(p + 8), x2 = b16(p + 10);
            if (!y1) { y1 = y0; y2 += y0; }
            y0 = y2;
            x2 = std::min(x2, img.w); y2 = std::min(y2, img.h);
            const u8* se = p + std::min<size_t>(sz, e - p);
            if (i > 0 && !(flags & 1)) strips[i] = strips[i - 1];
            for (const u8* c = p + 12; c + 4 <= se;) {
                int id = c[0]; u32 cs = b24(c + 1);
                if (cs < 4) break;
                const u8* ce = c + std::min<size_t>(cs, se - c);
                if (id >= 0x20 && id <= 0x27) book((id & 2) ? strips[i].v1 : strips[i].v4, id, c + 4, ce);
                else if (id >= 0x30 && id <= 0x32) { vecs(strips[i], id, x1, y1, x2, y2, c + 4, ce); break; }
                c += cs;
            }
            p += sz;
        }
        return true;
    }
};

int kind(const Dib& d) {
    u32 c = fcc_up(d.comp);
    if (d.rgb()) return d.bpp == 1 || d.bpp == 4 || d.bpp == 8 || d.bpp == 16 || d.bpp == 24 || d.bpp == 32 ? 1 : 0;
    if (c == fourcc("DIB ") || c == fourcc("RAW ")) return d.bpp >= 8 ? 1 : 0;
    if ((d.comp == 1 || d.comp == 2 || c == fourcc("MRLE")) && d.bpp <= 8) return 2;
    if ((c == fourcc("CRAM") || c == fourcc("MSVC") || c == fourcc("WHAM")) && (d.bpp == 8 || d.bpp == 16)) return 3;
    if (c == fourcc("CVID")) return 4;
    return 0;
}
}  // namespace

bool soft_supported(const Dib& d) { return kind(d) != 0; }
std::unique_ptr<SoftCodec> soft_open(const Dib& d) {
    std::unique_ptr<SoftCodec> c;
    switch (kind(d)) {
        case 1: { auto x = std::make_unique<Raw>(); x->d = d; c = std::move(x); break; }
        case 2: { auto x = std::make_unique<Rle>(); x->d = d; if (d.comp > 2) x->d.comp = d.bpp == 4 ? 2 : 1; c = std::move(x); break; }
        case 3: { auto x = std::make_unique<MsVideo1>(); x->d = d; c = std::move(x); break; }
        case 4: c = std::make_unique<Cinepak>(); break;
        default: return nullptr;
    }
    c->img.size(d.w, d.h);
    return c;
}
}  // namespace med
