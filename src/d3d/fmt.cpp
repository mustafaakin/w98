// Pixel format conversion between DirectDraw surfaces and 0xAARRGGBB.
#include "dd.h"

namespace dd {

int dxt_of(u32 f) {
    if ((f & 0xffffff) != FOURCC('D', 'X', 'T', 0)) return 0;
    int n = int(f >> 24) - '0';
    return n >= 1 && n <= 5 ? n : 0;
}

Pal* pal_of(const Surf* s) {
    if (s->pal) return s->pal;
    if (s->root && s->root->pal) return s->root->pal;
    return primary ? primary->pal : nullptr;
}
static bool indexed(const Surf* s) { return !s->dxt && !s->zbuf && s->bpp == 8 && ((s->pfflags & 0x20) || !(s->pfflags & 0xa0002)); }

bool has_alpha(const Surf* s) {
    if (s->dxt) return true;
    if (s->zbuf) return false;
    if (indexed(s)) { Pal* p = pal_of(s); return p && (p->caps & 0x400); }
    if (s->pfflags & 2) return true;
    return (s->pfflags & 1) && s->am;
}

struct Ch {
    u32 m = 0, mx = 0; int sh = 0;
    explicit Ch(u32 mask = 0) : m(mask) { if (m) { sh = __builtin_ctz(m); mx = m >> sh; } }
    u32 get(u32 v) const { return m ? u32((u64((v & m) >> sh) * 255 + mx / 2) / mx) : 0; }
    u32 put(u32 c) const { return m ? u32((u64(c) * mx + 127) / 255) << sh : 0; }
};

struct Fmt {
    Ch r, g, b, a;
    enum { RGB, LUM, ALPHA, IDX, BUMP } k = RGB;
    Fmt(const Surf* s) {
        if (indexed(s)) { k = IDX; return; }
        if (s->pfflags & 2) { k = ALPHA; a = Ch(s->bpp >= 32 ? ~0u : (1u << s->bpp) - 1); return; }
        if (s->pfflags & 0x20000) { k = LUM; r = g = b = Ch(s->rm); }
        else if (s->pfflags & 0x80000) { k = BUMP; r = Ch(s->rm); g = Ch(s->gm); b = Ch(s->bm); }
        else { r = Ch(s->rm); g = Ch(s->gm); b = Ch(s->bm); }
        if (s->pfflags & 1) a = Ch(s->am);
    }
    u32 dec(u32 v) const {
        u32 al = a.m ? a.get(v) : 255;
        switch (k) {
        case ALPHA: return al << 24;
        case BUMP: return 0xff000000 | ((r.get(v) + 128) & 255) << 16 | ((g.get(v) + 128) & 255) << 8 | (b.m ? b.get(v) : 255);
        default: return al << 24 | r.get(v) << 16 | g.get(v) << 8 | b.get(v);
        }
    }
    u32 enc(u32 c) const {
        u32 al = a.put(c >> 24);
        if (k == ALPHA) return al;
        return al | r.put(c >> 16 & 255) | g.put(c >> 8 & 255) | b.put(c & 255);
    }
};

static void pal_lut(const Surf* s, u32* lut) {
    Pal* p = pal_of(s);
    for (int i = 0; i < 256; i++) {
        if (!p) lut[i] = 0xff000000 | i * 0x010101;
        else lut[i] = (p->e[i] & 0xffffff) | u32(p->caps & 0x400 ? p->a[i] : 255) << 24;
    }
}

// Small cache of 16-bit decode tables.
struct Lut16 { u32 key[5]; std::vector<u32> t; };
static std::vector<Lut16> luts;
static const u32* lut16(const Surf* s, const Fmt& f) {
    u32 k[5] = {s->pfflags, s->rm, s->gm, s->bm, s->am};
    for (auto& l : luts) if (!memcmp(l.key, k, 20)) return l.t.data();
    if (luts.size() > 12) luts.erase(luts.begin());
    Lut16 l; memcpy(l.key, k, 20); l.t.resize(65536);
    for (u32 i = 0; i < 65536; i++) l.t[i] = f.dec(i);
    luts.push_back(std::move(l));
    return luts.back().t.data();
}

static u32 c565(u32 v) {
    u32 r = v >> 11, g = v >> 5 & 63, b = v & 31;
    return 0xff000000 | (r << 3 | r >> 2) << 16 | (g << 2 | g >> 4) << 8 | (b << 3 | b >> 2);
}
static u32 mixc(u32 a, u32 b, int wa, int wb) {
    u32 o = 0xff000000;
    for (int s = 0; s < 24; s += 8) o |= (((a >> s & 255) * wa + (b >> s & 255) * wb) / (wa + wb)) << s;
    return o;
}
static void dxt_block(const u8* p, int type, u32* o) {
    u8 al[16];
    memset(al, 255, 16);
    if (type == 2 || type == 3) {
        for (int i = 0; i < 16; i++) al[i] = ((p[i / 2] >> (i & 1) * 4) & 15) * 17;
        p += 8;
    } else if (type >= 4) {
        int t[8] = {p[0], p[1]};
        if (t[0] > t[1]) for (int i = 1; i < 7; i++) t[i + 1] = ((7 - i) * t[0] + i * t[1]) / 7;
        else { for (int i = 1; i < 5; i++) t[i + 1] = ((5 - i) * t[0] + i * t[1]) / 5; t[6] = 0; t[7] = 255; }
        u64 bits = 0; memcpy(&bits, p + 2, 6);
        for (int i = 0; i < 16; i++) al[i] = t[bits >> (3 * i) & 7];
        p += 8;
    }
    u32 c0 = p[0] | p[1] << 8, c1 = p[2] | p[3] << 8, c[4] = {c565(c0), c565(c1)};
    if (c0 > c1 || type > 1) { c[2] = mixc(c[0], c[1], 2, 1); c[3] = mixc(c[0], c[1], 1, 2); }
    else { c[2] = mixc(c[0], c[1], 1, 1); c[3] = 0; }
    for (int i = 0; i < 16; i++) {
        u32 v = c[p[4 + i / 4] >> (i & 3) * 2 & 3];
        o[i] = type > 1 ? (v & 0xffffff) | u32(al[i]) << 24 : v;
    }
}

void decode(const Surf* s, Rc r, u32* out, const Key* key) {
    const u8* base = MEM + s->mem;
    int w = r.w();
    if (s->dxt) {
        int bs = s->dxt == 1 ? 8 : 16; u32 blk[16];
        for (int by = r.t / 4; by <= (r.b - 1) / 4; by++)
            for (int bx = r.l / 4; bx <= (r.r - 1) / 4; bx++) {
                dxt_block(base + by * s->pitch + bx * bs, s->dxt, blk);
                for (int y = std::max(r.t, by * 4); y < std::min(r.b, by * 4 + 4); y++)
                    for (int x = std::max(r.l, bx * 4); x < std::min(r.r, bx * 4 + 4); x++)
                        out[(y - r.t) * w + x - r.l] = blk[(y & 3) * 4 + (x & 3)];
            }
        return;
    }
    Fmt f(s);
    int b = s->Bpp();
    u32 mask = b >= 4 ? ~0u : (1u << (b * 8)) - 1;
    if (f.k == Fmt::RGB) mask &= s->rm | s->gm | s->bm;
    bool kon = key && key->on;
    u32 lo = kon ? key->lo & mask : 0, hi = kon ? key->hi & mask : 0;
    u32 pl[256]; const u32* lut = nullptr;
    if (f.k == Fmt::IDX) { pal_lut(s, pl); lut = pl; }
    else if (b == 2 && w * r.h() > 256) lut = lut16(s, f);
    bool fast = f.k == Fmt::RGB && b == 4 && s->rm == 0xff0000 && s->gm == 0xff00 && s->bm == 0xff && (!f.a.m || s->am == 0xff000000);
    for (int y = r.t; y < r.b; y++, out += w) {
        const u8* row = base + y * s->pitch + r.l * b;
        if (fast && !kon) {
            memcpy(out, row, w * 4);
            if (!f.a.m) for (int x = 0; x < w; x++) out[x] |= 0xff000000;
            continue;
        }
        for (int x = 0; x < w; x++) {
            u32 v = getpx(row + x * b, b);
            u32 c = lut ? lut[v] : fast ? (f.a.m ? v : v | 0xff000000) : f.dec(v);
            if (kon) { u32 k = v & mask; if (k >= lo && k <= hi) c &= 0xffffff; }
            out[x] = c;
        }
    }
}

u32 decode1(const Surf* s, u32 v) {
    Fmt f(s);
    if (f.k == Fmt::IDX) { u32 pl[256]; pal_lut(s, pl); return pl[v & 255]; }
    return f.dec(v);
}

void encode(Surf* s, Rc r, const u32* in) {
    if (s->dxt) return;
    Fmt f(s);
    int b = s->Bpp(), w = r.w();
    u8* base = MEM + s->mem;
    bool f565 = b == 2 && s->rm == 0xf800 && s->gm == 0x7e0 && s->bm == 0x1f;
    bool f888 = b == 4 && s->rm == 0xff0000 && s->gm == 0xff00 && s->bm == 0xff;
    u32 amask = f.a.m ? 0xffffffff : 0xffffff;
    for (int y = r.t; y < r.b; y++, in += w) {
        u8* row = base + y * s->pitch + r.l * b;
        if (f888) for (int x = 0; x < w; x++) putpx(row + x * 4, 4, in[x] & amask);
        else if (f565) {
            u16* o = (u16*)row;
            for (int x = 0; x < w; x++) {
                u32 c = in[x];
                o[x] = u16(((c >> 16 & 255) * 31 + 127) / 255 << 11 | ((c >> 8 & 255) * 63 + 127) / 255 << 5 | ((c & 255) * 31 + 127) / 255);
            }
        }
        else if (f.k == Fmt::IDX) for (int x = 0; x < w; x++) row[x] = in[x] >> 8;
        else for (int x = 0; x < w; x++) putpx(row + x * b, b, f.enc(in[x]));
    }
}

}  // namespace dd
