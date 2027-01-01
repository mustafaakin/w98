// OpenGL textures, pixel transfer, palettes and texture environment.
#include "glint.h"

using namespace ogl;

namespace ogl {

Tex::~Tex() { if (gpu) r_tex_free(gpu); }

template <class T> static inline T ld(const u8* p) { T v; memcpy(&v, p, sizeof v); return v; }
template <class T> static inline void st_(u8* p, T v) { memcpy(p, &v, sizeof v); }
static inline u32 rgba(u32 r, u32 g, u32 b, u32 a) { return r | g << 8 | b << 16 | a << 24; }
static inline u32 ex(u32 v, int bits) { return (v * 255 + ((1 << bits) - 1) / 2) / ((1 << bits) - 1); }

static int ncomp(u32 f) {
    switch (f) {
    case GL_RGBA: case GL_BGRA: case 0x8000: return 4;
    case GL_RGB: case GL_BGR: return 3;
    case GL_LUMINANCE_ALPHA: return 2;
    case GL_RED: case GL_GREEN: case GL_BLUE: case GL_ALPHA: case GL_LUMINANCE: case GL_COLOR_INDEX:
    case GL_DEPTH_COMPONENT: case GL_STENCIL_INDEX: case GL_INTENSITY: return 1;
    }
    return 0;
}
static int tsize(u32 t) {
    switch (t) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: return 2;
    case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT: return 4;
    }
    return 0;
}
static int psize(u32 t) {
    switch (t) {
    case GL_UNSIGNED_BYTE_3_3_2: case GL_UNSIGNED_BYTE_2_3_3_REV: return 1;
    case GL_UNSIGNED_SHORT_5_6_5: case GL_UNSIGNED_SHORT_5_6_5_REV: case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_4_4_4_4_REV:
    case GL_UNSIGNED_SHORT_5_5_5_1: case GL_UNSIGNED_SHORT_1_5_5_5_REV: return 2;
    case GL_UNSIGNED_INT_8_8_8_8: case GL_UNSIGNED_INT_8_8_8_8_REV: case GL_UNSIGNED_INT_10_10_10_2: case GL_UNSIGNED_INT_2_10_10_10_REV: return 4;
    }
    return 0;
}
int pix_size(u32 f, u32 t) {
    int n = ncomp(f);
    if (!n) return 0;
    if (int p = psize(t)) return p;
    return n * tsize(t);
}
struct Lay { size_t off, stride; int bpp; };
static Lay layout(int w, int bpp, const Store& s) {
    size_t row = size_t(s.rowlen > 0 ? s.rowlen : w) * bpp;
    size_t al = std::max(1, s.align);
    row = (row + al - 1) / al * al;
    return {row * s.skipr + size_t(s.skipp) * bpp, row, bpp};
}
size_t img_bytes(int w, int h, u32 f, u32 t, const Store& s) {
    int b = pix_size(f, t);
    if (!b || w <= 0 || h <= 0) return 0;
    Lay l = layout(w, b, s);
    return l.off + l.stride * (h - 1) + size_t(w) * b;
}

static u32 comp8(const u8* p, u32 t) {
    switch (t) {
    case GL_UNSIGNED_BYTE: return *p;
    case GL_BYTE: return b8(nrm(s8(*p)));
    case GL_UNSIGNED_SHORT: return ld<u16>(p) >> 8;
    case GL_SHORT: return b8(nrm(ld<s16>(p)));
    case GL_UNSIGNED_INT: return ld<u32>(p) >> 24;
    case GL_INT: return b8(nrm(ld<s32>(p)));
    case GL_FLOAT: return b8(ld<float>(p));
    }
    return 0;
}
static u32 compidx(const u8* p, u32 t) {
    switch (t) {
    case GL_UNSIGNED_BYTE: case GL_BYTE: return *p;
    case GL_UNSIGNED_SHORT: case GL_SHORT: return ld<u16>(p);
    case GL_UNSIGNED_INT: case GL_INT: return ld<u32>(p);
    case GL_FLOAT: return u32(ld<float>(p));
    }
    return 0;
}

bool unpack_img(int w, int h, u32 f, u32 t, const u8* src, const Store& s, std::vector<u32>& out, std::vector<u8>* idx) {
    int b = pix_size(f, t);
    if (!b) return false;
    Lay l = layout(w, b, s);
    out.resize(size_t(w) * h);
    if (idx) idx->resize(size_t(w) * h);
    bool pk = psize(t) != 0;
    int ts = tsize(t), n = ncomp(f);
    for (int y = 0; y < h; y++) {
        const u8* p = src + l.off + l.stride * y;
        u32* o = &out[size_t(y) * w];
        if (t == GL_UNSIGNED_BYTE && f == GL_RGBA) { memcpy(o, p, size_t(w) * 4); continue; }
        for (int x = 0; x < w; x++, p += b) {
            u32 c[4] = {0, 0, 0, 255};
            if (pk) {
                u32 v = b == 1 ? *p : b == 2 ? ld<u16>(p) : ld<u32>(p);
                switch (t) {
                case GL_UNSIGNED_BYTE_3_3_2: c[0] = ex(v >> 5, 3); c[1] = ex(v >> 2 & 7, 3); c[2] = ex(v & 3, 2); break;
                case GL_UNSIGNED_BYTE_2_3_3_REV: c[0] = ex(v & 7, 3); c[1] = ex(v >> 3 & 7, 3); c[2] = ex(v >> 6, 2); break;
                case GL_UNSIGNED_SHORT_5_6_5: c[0] = ex(v >> 11, 5); c[1] = ex(v >> 5 & 63, 6); c[2] = ex(v & 31, 5); break;
                case GL_UNSIGNED_SHORT_5_6_5_REV: c[0] = ex(v & 31, 5); c[1] = ex(v >> 5 & 63, 6); c[2] = ex(v >> 11, 5); break;
                case GL_UNSIGNED_SHORT_4_4_4_4: c[0] = (v >> 12) * 17; c[1] = (v >> 8 & 15) * 17; c[2] = (v >> 4 & 15) * 17; c[3] = (v & 15) * 17; break;
                case GL_UNSIGNED_SHORT_4_4_4_4_REV: c[0] = (v & 15) * 17; c[1] = (v >> 4 & 15) * 17; c[2] = (v >> 8 & 15) * 17; c[3] = (v >> 12) * 17; break;
                case GL_UNSIGNED_SHORT_5_5_5_1: c[0] = ex(v >> 11, 5); c[1] = ex(v >> 6 & 31, 5); c[2] = ex(v >> 1 & 31, 5); c[3] = (v & 1) * 255; break;
                case GL_UNSIGNED_SHORT_1_5_5_5_REV: c[0] = ex(v & 31, 5); c[1] = ex(v >> 5 & 31, 5); c[2] = ex(v >> 10 & 31, 5); c[3] = (v >> 15) * 255; break;
                case GL_UNSIGNED_INT_8_8_8_8: c[0] = v >> 24; c[1] = v >> 16 & 255; c[2] = v >> 8 & 255; c[3] = v & 255; break;
                case GL_UNSIGNED_INT_8_8_8_8_REV: c[0] = v & 255; c[1] = v >> 8 & 255; c[2] = v >> 16 & 255; c[3] = v >> 24; break;
                case GL_UNSIGNED_INT_10_10_10_2: c[0] = v >> 24; c[1] = v >> 14 & 255; c[2] = v >> 4 & 255; c[3] = (v & 3) * 85; break;
                case GL_UNSIGNED_INT_2_10_10_10_REV: c[0] = v >> 2 & 255; c[1] = v >> 12 & 255; c[2] = v >> 22 & 255; c[3] = (v >> 30) * 85; break;
                }
            } else if (f == GL_COLOR_INDEX || f == GL_STENCIL_INDEX) {
                u32 i = compidx(p, t);
                if (idx) (*idx)[size_t(y) * w + x] = i;
                c[0] = c[1] = c[2] = i & 255;
            } else for (int i = 0; i < n; i++) c[i] = comp8(p + i * ts, t);
            switch (f) {
            case GL_RGBA: case GL_RGB: case GL_COLOR_INDEX: case GL_STENCIL_INDEX: o[x] = rgba(c[0], c[1], c[2], c[3]); break;
            case GL_BGRA: case GL_BGR: o[x] = rgba(c[2], c[1], c[0], c[3]); break;
            case 0x8000: o[x] = rgba(c[3], c[2], c[1], c[0]); break;
            case GL_RED: o[x] = rgba(c[0], 0, 0, 255); break;
            case GL_GREEN: o[x] = rgba(0, c[0], 0, 255); break;
            case GL_BLUE: o[x] = rgba(0, 0, c[0], 255); break;
            case GL_ALPHA: o[x] = rgba(0, 0, 0, c[0]); break;
            case GL_LUMINANCE_ALPHA: o[x] = rgba(c[0], c[0], c[0], c[1]); break;
            case GL_INTENSITY: o[x] = rgba(c[0], c[0], c[0], c[0]); break;
            default: o[x] = rgba(c[0], c[0], c[0], 255);
            }
        }
    }
    return true;
}

static void put8(u8* p, u32 t, u32 v) {
    switch (t) {
    case GL_UNSIGNED_BYTE: *p = v; break;
    case GL_BYTE: *p = v >> 1; break;
    case GL_UNSIGNED_SHORT: st_<u16>(p, v * 257); break;
    case GL_SHORT: st_<s16>(p, v * 32767 / 255); break;
    case GL_UNSIGNED_INT: st_<u32>(p, v * 0x01010101u); break;
    case GL_INT: st_<s32>(p, to_int(v / 255.f)); break;
    case GL_FLOAT: st_<float>(p, v / 255.f); break;
    }
}
void pack_img(int w, int h, u32 f, u32 t, const u32* src, u8* dst, const Store& s) {
    int b = pix_size(f, t);
    if (!b) { err(GL_INVALID_ENUM); return; }
    Lay l = layout(w, b, s);
    int ts = tsize(t), n = ncomp(f);
    for (int y = 0; y < h; y++) {
        u8* p = dst + l.off + l.stride * y;
        for (int x = 0; x < w; x++, p += b) {
            u32 v = src[size_t(y) * w + x];
            u32 r = v & 255, g = v >> 8 & 255, bl = v >> 16 & 255, a = v >> 24;
            u32 c[4] = {r, g, bl, a};
            switch (f) {
            case GL_BGR: case GL_BGRA: c[0] = bl; c[2] = r; break;
            case GL_GREEN: c[0] = g; break;
            case GL_BLUE: c[0] = bl; break;
            case GL_ALPHA: c[0] = a; break;
            case GL_LUMINANCE: case GL_LUMINANCE_ALPHA: c[0] = std::min(255u, r + g + bl); c[1] = a; break;
            }
            auto q = [&](int i, int bits) { return (c[i] * ((1 << bits) - 1) + 127) / 255; };
            switch (t) {
            case GL_UNSIGNED_BYTE_3_3_2: *p = q(0, 3) << 5 | q(1, 3) << 2 | q(2, 2); break;
            case GL_UNSIGNED_BYTE_2_3_3_REV: *p = q(0, 3) | q(1, 3) << 3 | q(2, 2) << 6; break;
            case GL_UNSIGNED_SHORT_5_6_5: st_<u16>(p, q(0, 5) << 11 | q(1, 6) << 5 | q(2, 5)); break;
            case GL_UNSIGNED_SHORT_5_6_5_REV: st_<u16>(p, q(0, 5) | q(1, 6) << 5 | q(2, 5) << 11); break;
            case GL_UNSIGNED_SHORT_4_4_4_4: st_<u16>(p, q(0, 4) << 12 | q(1, 4) << 8 | q(2, 4) << 4 | q(3, 4)); break;
            case GL_UNSIGNED_SHORT_4_4_4_4_REV: st_<u16>(p, q(0, 4) | q(1, 4) << 4 | q(2, 4) << 8 | q(3, 4) << 12); break;
            case GL_UNSIGNED_SHORT_5_5_5_1: st_<u16>(p, q(0, 5) << 11 | q(1, 5) << 6 | q(2, 5) << 1 | q(3, 1)); break;
            case GL_UNSIGNED_SHORT_1_5_5_5_REV: st_<u16>(p, q(0, 5) | q(1, 5) << 5 | q(2, 5) << 10 | q(3, 1) << 15); break;
            case GL_UNSIGNED_INT_8_8_8_8: st_<u32>(p, c[0] << 24 | c[1] << 16 | c[2] << 8 | c[3]); break;
            case GL_UNSIGNED_INT_8_8_8_8_REV: st_<u32>(p, rgba(c[0], c[1], c[2], c[3])); break;
            case GL_UNSIGNED_INT_10_10_10_2: st_<u32>(p, q(0, 10) << 22 | q(1, 10) << 12 | q(2, 10) << 2 | q(3, 2)); break;
            case GL_UNSIGNED_INT_2_10_10_10_REV: st_<u32>(p, q(0, 10) | q(1, 10) << 10 | q(2, 10) << 20 | q(3, 2) << 30); break;
            default: for (int i = 0; i < n; i++) put8(p + i * ts, t, c[i]);
            }
        }
    }
}

// ---- formats ----
static Base base_of(u32 f) {
    if (f == 1 || f == GL_LUMINANCE || (f >= GL_LUMINANCE4 && f <= GL_LUMINANCE16) || f == GL_COMPRESSED_LUMINANCE || f == GL_RED) return B_LUM;
    if (f == 2 || f == GL_LUMINANCE_ALPHA || (f >= GL_LUMINANCE4_ALPHA4 && f <= GL_LUMINANCE16_ALPHA16) || f == GL_COMPRESSED_LUMINANCE_ALPHA) return B_LUMA;
    if (f == GL_ALPHA || (f >= GL_ALPHA4 && f <= GL_ALPHA16) || f == GL_COMPRESSED_ALPHA) return B_ALPHA;
    if (f == GL_INTENSITY || (f >= GL_INTENSITY4 && f <= GL_INTENSITY16) || f == GL_COMPRESSED_INTENSITY) return B_INT;
    if (f == 3 || f == GL_RGB || f == GL_BGR || f == GL_R3_G3_B2 || (f >= GL_RGB4 && f <= GL_RGB16) || f == GL_COMPRESSED_RGB || f == GL_COMPRESSED_RGB_S3TC_DXT1_EXT) return B_RGB;
    return B_RGBA;
}
static void to_base(Base b, u32* p, size_t n) {
    switch (b) {
    case B_RGBA: break;
    case B_RGB: for (size_t i = 0; i < n; i++) p[i] |= 0xff000000; break;
    case B_LUM: for (size_t i = 0; i < n; i++) p[i] = 0xff000000 | (p[i] & 255) * 0x010101; break;
    case B_LUMA: for (size_t i = 0; i < n; i++) p[i] = (p[i] & 0xff000000) | (p[i] & 255) * 0x010101; break;
    case B_ALPHA: for (size_t i = 0; i < n; i++) p[i] = (p[i] & 0xff000000) | 0xffffff; break;
    case B_INT: for (size_t i = 0; i < n; i++) p[i] = (p[i] & 255) * 0x01010101; break;
    }
}

static void dxt(u32 fmt, int w, int h, const u8* s, std::vector<u32>& out) {
    out.assign(size_t(w) * h, 0);
    bool d1 = fmt <= GL_COMPRESSED_RGBA_S3TC_DXT1_EXT;
    for (int by = 0; by < h; by += 4) for (int bx = 0; bx < w; bx += 4) {
        u8 al[16];
        if (!d1) {
            if (fmt == GL_COMPRESSED_RGBA_S3TC_DXT3_EXT) for (int i = 0; i < 16; i++) al[i] = (s[i / 2] >> (4 * (i & 1)) & 15) * 17;
            else {
                int a[8] = {s[0], s[1]};
                if (a[0] > a[1]) for (int i = 1; i < 7; i++) a[i + 1] = ((7 - i) * a[0] + i * a[1]) / 7;
                else { for (int i = 1; i < 5; i++) a[i + 1] = ((5 - i) * a[0] + i * a[1]) / 5; a[6] = 0; a[7] = 255; }
                u64 bits = ld<u64>(s) >> 16;
                for (int i = 0; i < 16; i++) al[i] = a[bits >> (3 * i) & 7];
            }
            s += 8;
        }
        u32 c0 = ld<u16>(s), c1 = ld<u16>(s + 2), bits = ld<u32>(s + 4);
        s += 8;
        int c[4][4] = {{int(ex(c0 >> 11, 5)), int(ex(c0 >> 5 & 63, 6)), int(ex(c0 & 31, 5)), 255},
                       {int(ex(c1 >> 11, 5)), int(ex(c1 >> 5 & 63, 6)), int(ex(c1 & 31, 5)), 255}, {0, 0, 0, 255}, {0, 0, 0, 255}};
        for (int i = 0; i < 3; i++) {
            if (c0 > c1 || !d1) { c[2][i] = (2 * c[0][i] + c[1][i]) / 3; c[3][i] = (c[0][i] + 2 * c[1][i]) / 3; }
            else c[2][i] = (c[0][i] + c[1][i]) / 2;
        }
        if (d1 && c0 <= c1 && fmt == GL_COMPRESSED_RGBA_S3TC_DXT1_EXT) c[3][3] = 0;
        for (int i = 0; i < 16; i++) {
            int x = bx + (i & 3), y = by + (i >> 2);
            if (x >= w || y >= h) continue;
            int* k = c[bits >> (2 * i) & 3];
            out[size_t(y) * w + x] = rgba(k[0], k[1], k[2], d1 ? k[3] : al[i]);
        }
    }
}
static size_t dxt_size(u32 fmt, int w, int h) { return size_t((w + 3) / 4) * ((h + 3) / 4) * (fmt <= GL_COMPRESSED_RGBA_S3TC_DXT1_EXT ? 8 : 16); }

// ---- objects ----
Tex* bound(int unit, u32 target) {
    Unit& u = C->s.u[unit];
    int i = target == GL_TEXTURE_1D ? 0 : target == GL_TEXTURE_2D ? 1 : -1;
    if (i < 0) return nullptr;
    u32 id = i ? u.b2 : u.b1;
    if (!id) return &C->sh->def[i];
    auto& t = C->sh->tex[id];
    if (!t) { t = std::make_unique<Tex>(); t->target = target; }
    return t.get();
}
Tex* active_tex(int unit) {
    Unit& u = C->s.u[unit];
    return u.t2 ? bound(unit, GL_TEXTURE_2D) : u.t1 ? bound(unit, GL_TEXTURE_1D) : nullptr;
}
static Palette& pal_of(Tex* t) { return C->s.sharedpal || t->pal.c.empty() ? C->sh->pal : t->pal; }
static void resolve_pal(Tex* t, Level& l) {
    if (l.idx.empty()) return;
    Palette& p = pal_of(t);
    l.px.resize(l.idx.size());
    for (size_t i = 0; i < l.idx.size(); i++) l.px[i] = p.c.empty() ? (0xff000000 | l.idx[i] * 0x010101) : p.c[l.idx[i] % p.c.size()];
}
static void gen_mips(Tex* t) {
    for (int i = t->base_lv; i + 1 < NLEVEL; i++) {
        Level &a = t->lv[i], &b = t->lv[i + 1];
        if (a.w <= 1 && a.h <= 1) break;
        b = Level{};
        b.w = std::max(1, a.w / 2); b.h = std::max(1, a.h / 2);
        b.px.resize(size_t(b.w) * b.h);
        for (int y = 0; y < b.h; y++) for (int x = 0; x < b.w; x++) {
            int x0 = std::min(2 * x, a.w - 1), x1 = std::min(2 * x + 1, a.w - 1), y0 = std::min(2 * y, a.h - 1), y1 = std::min(2 * y + 1, a.h - 1);
            u32 q[4] = {a.px[y0 * a.w + x0], a.px[y0 * a.w + x1], a.px[y1 * a.w + x0], a.px[y1 * a.w + x1]}, o = 0;
            for (int s = 0; s < 32; s += 8) o |= (((q[0] >> s & 255) + (q[1] >> s & 255) + (q[2] >> s & 255) + (q[3] >> s & 255) + 2) / 4) << s;
            b.px[y * b.w + x] = o;
        }
    }
}
static bool mipmapped(u32 f) { return f >= GL_NEAREST_MIPMAP_NEAREST && f <= GL_LINEAR_MIPMAP_LINEAR; }

void* tex_gpu(Tex* t) {
    if (t->paletted) {
        u32 g = pal_of(t).gen;
        if (g != t->palgen) { t->palgen = g; t->dirty = true; }
        t->base = base_of(pal_of(t).fmt);
    }
    if (!t->dirty) return t->gpu;
    t->dirty = false;
    r_tex_free(t->gpu); t->gpu = nullptr; t->nlv = 0;
    int b = std::clamp(t->base_lv, 0, NLEVEL - 1);
    Level& l0 = t->lv[b];
    if (!l0.w || !l0.h) return nullptr;
    if (t->paletted) for (auto& l : t->lv) resolve_pal(t, l);
    if (t->genmip) gen_mips(t);
    const u32* d[NLEVEL];
    int n = 0, w = l0.w, h = l0.h;
    for (int i = b; i < NLEVEL && i <= t->max_lv; i++) {
        Level& l = t->lv[i];
        if (l.w != w || l.h != h || l.px.empty()) break;
        d[n++] = l.px.data();
        if (w == 1 && h == 1) break;
        w = std::max(1, w / 2); h = std::max(1, h / 2);
    }
    if (!n) return nullptr;
    t->nlv = n;
    return t->gpu = r_tex(l0.w, l0.h, n, d);
}
u32 tex_sampler(Tex* t) {
    auto wrap = [](u32 m) -> u32 { return m == GL_REPEAT ? 0 : m == GL_MIRRORED_REPEAT ? 2 : 1; };
    u32 f = t->minf, k = 0;
    if (f == GL_LINEAR || f == GL_LINEAR_MIPMAP_NEAREST || f == GL_LINEAR_MIPMAP_LINEAR) k |= 1;
    if (t->magf == GL_LINEAR) k |= 2;
    if (mipmapped(f) && t->nlv > 1) k |= (f == GL_NEAREST_MIPMAP_LINEAR || f == GL_LINEAR_MIPMAP_LINEAR ? 2 : 1) << 2;
    k |= wrap(t->ws) << 4 | wrap(t->wt) << 6;
    k |= u32(std::clamp(t->aniso, 1.f, 16.f)) << 8;
    return k;
}

}  // namespace ogl

namespace {
Tex proxy[2];
u32 palgen = 1;
Tex* T(u32 target) {
    if (target == GL_PROXY_TEXTURE_1D) return &proxy[0];
    if (target == GL_PROXY_TEXTURE_2D) return &proxy[1];
    Tex* t = bound(C->s.unit, target);
    if (!t) err(GL_INVALID_ENUM);
    return t;
}
bool is_proxy(Tex* t) { return t == &proxy[0] || t == &proxy[1]; }
void touched(Tex* t) { t->dirty = true; dirty(); }

struct Img { std::shared_ptr<std::vector<u32>> px = std::make_shared<std::vector<u32>>(); std::shared_ptr<std::vector<u8>> idx; };

bool decode(int w, int h, u32 fmt, u32 type, u32 ptr, Img& im) {
    if (!pix_size(fmt, type)) { err(GL_INVALID_ENUM); return false; }
    if (!gok(ptr)) { im.px->assign(size_t(w) * h, 0); if (fmt == GL_COLOR_INDEX) im.idx = std::make_shared<std::vector<u8>>(size_t(w) * h); return true; }
    if (fmt == GL_COLOR_INDEX) im.idx = std::make_shared<std::vector<u8>>();
    return unpack_img(w, h, fmt, type, MEM + ptr, C->c.unpack, *im.px, im.idx.get());
}

void image(u32 target, int lv, u32 ifmt, int w, int h, int border, u32 fmt, u32 type, u32 ptr) {
    if (lv < 0 || lv >= NLEVEL || w < 0 || h < 0 || w > MAXTEX + 2 || h > MAXTEX + 2) { err(GL_INVALID_VALUE); return; }
    Img im;
    if (is_proxy(T(target))) {
        Tex* t = T(target);
        bool ok = w <= MAXTEX && h <= MAXTEX;
        t->lv[lv] = Level{}; t->ifmt = ifmt;
        if (ok) { t->lv[lv].w = w; t->lv[lv].h = h; }
        return;
    }
    if (w > MAXTEX || h > MAXTEX) { err(GL_INVALID_VALUE); return; }
    if (!decode(w, h, fmt, type, ptr, im)) return;
    op([=] {
        Tex* t = T(target);
        if (!t) return;
        Level& l = t->lv[lv];
        l = Level{}; l.w = w; l.h = h;
        bool pal = ifmt >= GL_COLOR_INDEX1_EXT && ifmt <= GL_COLOR_INDEX16_EXT;
        if (lv == t->base_lv || !t->lv[t->base_lv].w) { t->ifmt = ifmt; t->paletted = pal; t->base = base_of(ifmt); }
        if (pal) l.idx = im.idx ? *im.idx : std::vector<u8>(size_t(w) * h);
        else {
            l.px = *im.px;
            if (im.idx) {  // non-paletted internal format fed with indices
                Level tmp; tmp.idx = *im.idx; resolve_pal(t, tmp); l.px = tmp.px;
            }
            to_base(base_of(ifmt), l.px.data(), l.px.size());
        }
        touched(t);
    });
}
void sub_apply(u32 target, int lv, int x, int y, int w, int h, const Img& im) {
    Tex* t = T(target);
    if (!t || lv < 0 || lv >= NLEVEL) return;
    Level& l = t->lv[lv];
    if (x < 0 || y < 0 || x + w > l.w || y + h > l.h) { err(GL_INVALID_VALUE); return; }
    for (int j = 0; j < h; j++) {
        size_t d = size_t(y + j) * l.w + x, s = size_t(j) * w;
        if (!l.idx.empty()) { if (im.idx) memcpy(&l.idx[d], &(*im.idx)[s], w); }
        else if (!l.px.empty()) { memcpy(&l.px[d], &(*im.px)[s], w * 4); to_base(t->base, &l.px[d], w); }
    }
    touched(t);
}
void subimage(u32 target, int lv, int x, int y, int w, int h, u32 fmt, u32 type, u32 ptr) {
    if (w <= 0 || h <= 0 || w > MAXTEX || h > MAXTEX || !gok(ptr)) return;
    Img im;
    if (!decode(w, h, fmt, type, ptr, im)) return;
    op([=] { sub_apply(target, lv, x, y, w, h, im); });
}
Img grab(int x, int y, int w, int h) {
    Img im; im.px->assign(size_t(w) * h, 0);
    std::vector<u32> fb; read_color(fb);
    int fw, fh; float sx, sy; r_size(fw, fh, sx, sy);
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++)
        if (x + i >= 0 && x + i < fw && y + j >= 0 && y + j < fh && !fb.empty()) (*im.px)[size_t(j) * w + i] = fb[size_t(y + j) * fw + x + i];
    return im;
}
void copyimage(u32 target, int lv, u32 ifmt, int x, int y, int w, int h) {
    if (lv < 0 || lv >= NLEVEL || w <= 0 || h <= 0 || w > MAXTEX || h > MAXTEX) { err(GL_INVALID_VALUE); return; }
    op([=] {
        Tex* t = T(target);
        if (!t) return;
        Img im = grab(x, y, w, h);
        Level& l = t->lv[lv];
        l = Level{}; l.w = w; l.h = h; l.px = *im.px;
        t->ifmt = ifmt; t->paletted = false; t->base = base_of(ifmt);
        to_base(t->base, l.px.data(), l.px.size());
        touched(t);
    });
}
void copysub(u32 target, int lv, int xo, int yo, int x, int y, int w, int h) {
    if (w <= 0 || h <= 0 || w > MAXTEX || h > MAXTEX) return;
    op([=] { sub_apply(target, lv, xo, yo, w, h, grab(x, y, w, h)); });
}

void tparam(u32 target, u32 p, const float* v) {
    V4 c{v[0], v[1], v[2], v[3]};
    op([=] {
        Tex* t = T(target);
        if (!t) return;
        u32 e = u32(c.x);
        switch (p) {
        case GL_TEXTURE_MIN_FILTER: t->minf = e; break;
        case GL_TEXTURE_MAG_FILTER: t->magf = e; break;
        case GL_TEXTURE_WRAP_S: t->ws = e; break;
        case GL_TEXTURE_WRAP_T: t->wt = e; break;
        case GL_TEXTURE_BORDER_COLOR: t->border = c; break;
        case GL_TEXTURE_PRIORITY: t->prio = c.x; break;
        case GL_TEXTURE_BASE_LEVEL: t->base_lv = std::clamp(int(c.x), 0, NLEVEL - 1); t->dirty = true; break;
        case GL_TEXTURE_MAX_LEVEL: t->max_lv = std::max(0, int(c.x)); t->dirty = true; break;
        case GL_TEXTURE_MIN_LOD: t->minlod = c.x; break;
        case GL_TEXTURE_MAX_LOD: t->maxlod = c.x; break;
        case GL_TEXTURE_LOD_BIAS: t->lodbias = c.x; break;
        case GL_GENERATE_MIPMAP: t->genmip = c.x != 0; t->dirty = true; break;
        case GL_TEXTURE_MAX_ANISOTROPY_EXT: t->aniso = c.x; break;
        }
        dirty();
    });
}
int get_tparam(u32 target, u32 p, float* o) {
    Tex* t = T(target);
    if (!t) return 0;
    switch (p) {
    case GL_TEXTURE_MIN_FILTER: *o = t->minf; return 1;
    case GL_TEXTURE_MAG_FILTER: *o = t->magf; return 1;
    case GL_TEXTURE_WRAP_S: *o = t->ws; return 1;
    case GL_TEXTURE_WRAP_T: *o = t->wt; return 1;
    case GL_TEXTURE_BORDER_COLOR: memcpy(o, &t->border, 16); return 4;
    case GL_TEXTURE_PRIORITY: *o = t->prio; return 1;
    case GL_TEXTURE_RESIDENT: *o = 1; return 1;
    case GL_TEXTURE_BASE_LEVEL: *o = t->base_lv; return 1;
    case GL_TEXTURE_MAX_LEVEL: *o = t->max_lv; return 1;
    case GL_TEXTURE_MIN_LOD: *o = t->minlod; return 1;
    case GL_TEXTURE_MAX_LOD: *o = t->maxlod; return 1;
    case GL_TEXTURE_LOD_BIAS: *o = t->lodbias; return 1;
    case GL_GENERATE_MIPMAP: *o = t->genmip; return 1;
    case GL_TEXTURE_MAX_ANISOTROPY_EXT: *o = t->aniso; return 1;
    }
    err(GL_INVALID_ENUM); return 0;
}
int get_lparam(u32 target, int lv, u32 p) {
    Tex* t = T(target);
    if (!t || lv < 0 || lv >= NLEVEL) return 0;
    Level& l = t->lv[lv];
    Base b = base_of(t->ifmt);
    bool col = b == B_RGB || b == B_RGBA, al = b == B_ALPHA || b == B_LUMA || b == B_RGBA;
    switch (p) {
    case GL_TEXTURE_WIDTH: return l.w;
    case GL_TEXTURE_HEIGHT: return l.h;
    case GL_TEXTURE_INTERNAL_FORMAT: return t->ifmt;
    case GL_TEXTURE_BORDER: return 0;
    case GL_TEXTURE_RED_SIZE: case GL_TEXTURE_GREEN_SIZE: case GL_TEXTURE_BLUE_SIZE: return col ? 8 : 0;
    case GL_TEXTURE_ALPHA_SIZE: return al ? 8 : 0;
    case GL_TEXTURE_LUMINANCE_SIZE: return b == B_LUM || b == B_LUMA ? 8 : 0;
    case GL_TEXTURE_INTENSITY_SIZE: return b == B_INT ? 8 : 0;
    case GL_TEXTURE_COMPRESSED: return l.cfmt != 0;
    case GL_TEXTURE_COMPRESSED_IMAGE_SIZE: return l.comp.size();
    case GL_TEXTURE_INDEX_SIZE_EXT: return t->paletted ? 8 : 0;
    }
    return 0;
}

// ---- environment ----
float* envf(Env& e, u32 p) {
    return p == GL_RGB_SCALE ? &e.srgb_s : p == GL_ALPHA_SCALE ? &e.sa_s : p == GL_TEXTURE_LOD_BIAS ? &e.lodbias : nullptr;
}
u32* envi(Env& e, u32 p) {
    if (p == GL_TEXTURE_ENV_MODE) return &e.mode;
    if (p == GL_COMBINE_RGB) return &e.crgb;
    if (p == GL_COMBINE_ALPHA) return &e.ca;
    if (p >= GL_SRC0_RGB && p < GL_SRC0_RGB + 3) return &e.srgb[p - GL_SRC0_RGB];
    if (p >= GL_SRC0_ALPHA && p < GL_SRC0_ALPHA + 3) return &e.sa[p - GL_SRC0_ALPHA];
    if (p >= GL_OPERAND0_RGB && p < GL_OPERAND0_RGB + 3) return &e.orgb[p - GL_OPERAND0_RGB];
    if (p >= GL_OPERAND0_ALPHA && p < GL_OPERAND0_ALPHA + 3) return &e.oa[p - GL_OPERAND0_ALPHA];
    return nullptr;
}
void tenv(u32 target, u32 p, V4 v) {
    op([=] {
        Env& e = C->s.u[C->s.unit].env;
        if (target != GL_TEXTURE_ENV && target != GL_TEXTURE_FILTER_CONTROL) return;
        if (p == GL_TEXTURE_ENV_COLOR) e.color = v;
        else if (float* f = envf(e, p)) *f = v.x;
        else if (u32* i = envi(e, p)) *i = u32(v.x);
        else err(GL_INVALID_ENUM);
        dirty();
    });
}
int get_tenv(u32 p, float* o) {
    Env& e = C->s.u[C->s.unit].env;
    if (p == GL_TEXTURE_ENV_COLOR) { memcpy(o, &e.color, 16); return 4; }
    if (float* f = envf(e, p)) { *o = *f; return 1; }
    if (u32* i = envi(e, p)) { *o = *i; return 1; }
    err(GL_INVALID_ENUM); return 0;
}

void tgen(u32 coord, u32 p, V4 v) {
    if (coord < GL_S || coord > GL_Q) { err(GL_INVALID_ENUM); return; }
    int i = coord - GL_S;
    op([=] {
        Unit& u = C->s.u[C->s.unit];
        if (p == GL_TEXTURE_GEN_MODE) u.gmode[i] = u32(v.x);
        else if (p == GL_OBJECT_PLANE) u.oplane[i] = v;
        else if (p == GL_EYE_PLANE) {
            Mat m = inverse(C->mv.top());
            V4 r;
            for (int k = 0; k < 4; k++) r[k] = dot4(v, {m.m[4 * k], m.m[4 * k + 1], m.m[4 * k + 2], m.m[4 * k + 3]});
            u.eplane[i] = r;
        } else err(GL_INVALID_ENUM);
        dirty();
    });
}
int get_tgen(u32 coord, u32 p, float* o) {
    if (coord < GL_S || coord > GL_Q) return 0;
    Unit& u = C->s.u[C->s.unit]; int i = coord - GL_S;
    if (p == GL_TEXTURE_GEN_MODE) { *o = u.gmode[i]; return 1; }
    if (p == GL_OBJECT_PLANE) { memcpy(o, &u.oplane[i], 16); return 4; }
    if (p == GL_EYE_PLANE) { memcpy(o, &u.eplane[i], 16); return 4; }
    return 0;
}

// ---- palettes ----
Palette* pal_target(u32 target) {
    if (target == GL_SHARED_TEXTURE_PALETTE_EXT) return &C->sh->pal;
    Tex* t = bound(C->s.unit, target);
    if (t) return &t->pal;
    if (target == GL_COLOR_TABLE) return &C->sh->pal;
    return nullptr;
}
void ctable(u32 target, u32 ifmt, int n, u32 fmt, u32 type, u32 ptr) {
    if (n < 0 || n > 65536) { err(GL_INVALID_VALUE); return; }
    Img im;
    if (!decode(n, 1, fmt, type, ptr, im)) return;
    op([=] {
        Palette* p = pal_target(target);
        if (!p) return;
        p->c = *im.px; p->fmt = ifmt; p->gen = ++palgen;
        to_base(base_of(ifmt), p->c.data(), p->c.size());
        dirty();
    });
}
void csub(u32 target, int start, int n, u32 fmt, u32 type, u32 ptr) {
    if (start < 0 || n <= 0 || n > 65536) return;
    Img im;
    if (!decode(n, 1, fmt, type, ptr, im)) return;
    op([=] {
        Palette* p = pal_target(target);
        if (!p || size_t(start + n) > p->c.size()) return;
        memcpy(&p->c[start], im.px->data(), n * 4);
        to_base(base_of(p->fmt), &p->c[start], n);
        p->gen = ++palgen; dirty();
    });
}
int get_ctable(u32 target, u32 p) {
    Palette* pl = pal_target(target);
    if (!pl) return p == GL_COLOR_TABLE_WIDTH ? 256 : 8;
    if (p == GL_COLOR_TABLE_FORMAT) return pl->fmt;
    if (p == GL_COLOR_TABLE_WIDTH) return pl->c.size();
    return 8;
}

template <class X> V4 vec(u32 p, int n, bool norm = false) {
    V4 v;
    if (!gok(p)) return v;
    for (int i = 0; i < n; i++) { X x = rd<X>(p + i * sizeof(X)); v[i] = norm ? nrm(x) : float(x); }
    return v;
}
void outf(u32 p, const float* v, int n) { if (gok(p)) memcpy(gptr(p), v, 4 * n); }
void outi(u32 p, const float* v, int n, bool norm) { if (gok(p)) for (int i = 0; i < n; i++) w32(p + 4 * i, norm ? to_int(v[i]) : s32(lroundf(v[i]))); }

void store(u32 p, int v) {
    Store& s = (p >= GL_UNPACK_SWAP_BYTES && p <= GL_UNPACK_ALIGNMENT) ? C->c.unpack : C->c.pack;
    switch (p) {
    case GL_UNPACK_SWAP_BYTES: case GL_PACK_SWAP_BYTES: s.swap = v; break;
    case GL_UNPACK_LSB_FIRST: case GL_PACK_LSB_FIRST: s.lsb = v; break;
    case GL_UNPACK_ROW_LENGTH: case GL_PACK_ROW_LENGTH: s.rowlen = std::max(v, 0); break;
    case GL_UNPACK_SKIP_ROWS: case GL_PACK_SKIP_ROWS: s.skipr = std::max(v, 0); break;
    case GL_UNPACK_SKIP_PIXELS: case GL_PACK_SKIP_PIXELS: s.skipp = std::max(v, 0); break;
    case GL_UNPACK_ALIGNMENT: case GL_PACK_ALIGNMENT: if (v == 1 || v == 2 || v == 4 || v == 8) s.align = v; else err(GL_INVALID_VALUE); break;
    }
}
}  // namespace

GLF(glGenTextures, 2) {
    for (int i = 0; i < a.i(0) && gok(a[1]); i++) {
        while (C->sh->tex.count(C->sh->next)) C->sh->next++;
        u32 id = C->sh->next++;
        C->sh->tex[id] = std::make_unique<Tex>();
        w32(a[1] + 4 * i, id);
    }
    return 0;
}
GLF(glDeleteTextures, 2) {
    for (int i = 0; i < a.i(0) && gok(a[1]); i++) {
        u32 id = r32(a[1] + 4 * i);
        if (!id) continue;
        C->sh->tex.erase(id);
        for (auto& u : C->s.u) { if (u.b1 == id) u.b1 = 0; if (u.b2 == id) u.b2 = 0; }
    }
    dirty(); return 0;
}
GLF(glIsTexture, 1) { auto i = C->sh->tex.find(a[0]); return i != C->sh->tex.end() && i->second && i->second->target; }
GLF(glBindTexture, 2) {
    u32 tg = a[0], id = a[1];
    op([=] {
        Unit& u = C->s.u[C->s.unit];
        if (tg == GL_TEXTURE_2D) u.b2 = id; else if (tg == GL_TEXTURE_1D) u.b1 = id; else { err(GL_INVALID_ENUM); return; }
        bound(C->s.unit, tg)->target = tg;
        dirty();
    });
    return 0;
}
GLF(glAreTexturesResident, 3) { for (int i = 0; i < a.i(0) && gok(a[2]); i++) w8(a[2] + i, 1); return 1; }
GLF(glPrioritizeTextures, 3) { return 0; }

GLF(glTexImage2D, 9) { image(a[0], a.i(1), a[2], a.i(3), a.i(4), a.i(5), a[6], a[7], a[8]); return 0; }
GLF(glTexImage1D, 8) { image(a[0], a.i(1), a[2], a.i(3), 1, a.i(4), a[5], a[6], a[7]); return 0; }
GLF(glTexSubImage2D, 9) { subimage(a[0], a.i(1), a.i(2), a.i(3), a.i(4), a.i(5), a[6], a[7], a[8]); return 0; }
GLF(glTexSubImage1D, 7) { subimage(a[0], a.i(1), a.i(2), 0, a.i(3), 1, a[4], a[5], a[6]); return 0; }
GLF(glCopyTexImage2D, 8) { copyimage(a[0], a.i(1), a[2], a.i(3), a.i(4), a.i(5), a.i(6)); return 0; }
GLF(glCopyTexImage1D, 7) { copyimage(a[0], a.i(1), a[2], a.i(3), a.i(4), a.i(5), 1); return 0; }
GLF(glCopyTexSubImage2D, 8) { copysub(a[0], a.i(1), a.i(2), a.i(3), a.i(4), a.i(5), a.i(6), a.i(7)); return 0; }
GLF(glCopyTexSubImage1D, 6) { copysub(a[0], a.i(1), a.i(2), 0, a.i(3), a.i(4), a.i(5), 1); return 0; }
GLF(glGetTexImage, 5) {
    Tex* t = T(a[0]);
    if (!t || a[1] >= NLEVEL || !gok(a[4])) return 0;
    Level& l = t->lv[a[1]];
    if (t->paletted) resolve_pal(t, l);
    if (!l.px.empty()) pack_img(l.w, l.h, a[2], a[3], l.px.data(), MEM + a[4], C->c.pack);
    return 0;
}

GLX(glCompressedTexImage2D, 8) {
    u32 tg = a[0], fmt = a[2]; int lv = a.i(1), w = a.i(3), h = a.i(4);
    if (fmt < GL_COMPRESSED_RGB_S3TC_DXT1_EXT || fmt > GL_COMPRESSED_RGBA_S3TC_DXT5_EXT) { err(GL_INVALID_ENUM); return 0; }
    if (lv < 0 || lv >= NLEVEL || w <= 0 || h <= 0 || w > MAXTEX || h > MAXTEX || !gok(a[7])) { err(GL_INVALID_VALUE); return 0; }
    auto data = std::make_shared<std::vector<u8>>(MEM + a[7], MEM + a[7] + dxt_size(fmt, w, h));
    op([=] {
        Tex* t = T(tg);
        if (!t) return;
        Level& l = t->lv[lv];
        l = Level{}; l.w = w; l.h = h; l.cfmt = fmt; l.comp = *data;
        dxt(fmt, w, h, data->data(), l.px);
        t->ifmt = fmt; t->paletted = false; t->base = base_of(fmt);
        touched(t);
    });
    return 0;
}
GLX(glCompressedTexSubImage2D, 9) {
    u32 tg = a[0], fmt = a[6]; int lv = a.i(1), x = a.i(2), y = a.i(3), w = a.i(4), h = a.i(5);
    if (fmt < GL_COMPRESSED_RGB_S3TC_DXT1_EXT || fmt > GL_COMPRESSED_RGBA_S3TC_DXT5_EXT || w <= 0 || h <= 0 || w > MAXTEX || h > MAXTEX || !gok(a[8])) return 0;
    Img im; dxt(fmt, w, h, MEM + a[8], *im.px);
    op([=] { sub_apply(tg, lv, x, y, w, h, im); });
    return 0;
}
GLX(glCompressedTexImage1D, 7) { err(GL_INVALID_ENUM); return 0; }
GLX(glCompressedTexImage3D, 9) { err(GL_INVALID_ENUM); return 0; }
GLX(glGetCompressedTexImage, 3) {
    Tex* t = T(a[0]);
    if (t && a[1] < NLEVEL && gok(a[2])) memcpy(gptr(a[2]), t->lv[a[1]].comp.data(), t->lv[a[1]].comp.size());
    return 0;
}

GLF(glTexParameteri, 3) { float v[4] = {float(a.i(2))}; tparam(a[0], a[1], v); return 0; }
GLF(glTexParameterf, 3) { float v[4] = {a.f(2)}; tparam(a[0], a[1], v); return 0; }
GLF(glTexParameteriv, 3) { bool c = a[1] == GL_TEXTURE_BORDER_COLOR; V4 v = vec<s32>(a[2], c ? 4 : 1, c); tparam(a[0], a[1], &v.x); return 0; }
GLF(glTexParameterfv, 3) { V4 v = vec<float>(a[2], a[1] == GL_TEXTURE_BORDER_COLOR ? 4 : 1); tparam(a[0], a[1], &v.x); return 0; }
GLF(glGetTexParameterfv, 3) { float v[4]; outf(a[2], v, get_tparam(a[0], a[1], v)); return 0; }
GLF(glGetTexParameteriv, 3) { float v[4]; outi(a[2], v, get_tparam(a[0], a[1], v), a[1] == GL_TEXTURE_BORDER_COLOR); return 0; }
GLF(glGetTexLevelParameteriv, 4) { if (gok(a[3])) w32(a[3], get_lparam(a[0], a.i(1), a[2])); return 0; }
GLF(glGetTexLevelParameterfv, 4) { if (gok(a[3])) wr<float>(a[3], get_lparam(a[0], a.i(1), a[2])); return 0; }

GLF(glTexEnvi, 3) { tenv(a[0], a[1], {float(a.i(2))}); return 0; }
GLF(glTexEnvf, 3) { tenv(a[0], a[1], {a.f(2)}); return 0; }
GLF(glTexEnviv, 3) { bool c = a[1] == GL_TEXTURE_ENV_COLOR; tenv(a[0], a[1], vec<s32>(a[2], c ? 4 : 1, c)); return 0; }
GLF(glTexEnvfv, 3) { tenv(a[0], a[1], vec<float>(a[2], a[1] == GL_TEXTURE_ENV_COLOR ? 4 : 1)); return 0; }
GLF(glGetTexEnvfv, 3) { float v[4]; outf(a[2], v, get_tenv(a[1], v)); return 0; }
GLF(glGetTexEnviv, 3) { float v[4]; outi(a[2], v, get_tenv(a[1], v), a[1] == GL_TEXTURE_ENV_COLOR); return 0; }

#define TGEN(sfx, X) \
    GLF(glTexGen##sfx, 3) { tgen(a[0], a[1], vec<X>(a[2], a[1] == GL_TEXTURE_GEN_MODE ? 1 : 4)); return 0; }
TGEN(fv, float) TGEN(dv, double) TGEN(iv, s32)
GLF(glTexGenf, 3) { tgen(a[0], a[1], {a.f(2)}); return 0; }
GLF(glTexGeni, 3) { tgen(a[0], a[1], {float(a.i(2))}); return 0; }
GLF(glTexGend, 4) { tgen(a[0], a[1], {float(dbl(a, 2))}); return 0; }
GLF(glGetTexGenfv, 3) { float v[4]; outf(a[2], v, get_tgen(a[0], a[1], v)); return 0; }
GLF(glGetTexGeniv, 3) { float v[4]; outi(a[2], v, get_tgen(a[0], a[1], v), false); return 0; }
GLF(glGetTexGendv, 3) { float v[4]; int n = get_tgen(a[0], a[1], v); for (int i = 0; i < n && gok(a[2]); i++) wr<double>(a[2] + 8 * i, v[i]); return 0; }

GLX(glActiveTexture, 1) {
    u32 u = a[0] - GL_TEXTURE0;
    if (u >= NUNIT) { err(GL_INVALID_ENUM); return 0; }
    op([=] { C->s.unit = u; });
    return 0;
}
GLX(glClientActiveTexture, 1) {
    u32 u = a[0] - GL_TEXTURE0;
    if (u >= NUNIT) err(GL_INVALID_ENUM); else C->c.unit = u;
    return 0;
}
GLX(glColorTable, 6) { ctable(a[0], a[1], a.i(2), a[3], a[4], a[5]); return 0; }
GLX(glColorSubTable, 6) { csub(a[0], a.i(1), a.i(2), a[3], a[4], a[5]); return 0; }
GLX(glGetColorTable, 4) {
    Palette* p = pal_target(a[0]);
    if (p && !p->c.empty() && gok(a[3])) pack_img(p->c.size(), 1, a[1], a[2], p->c.data(), MEM + a[3], C->c.pack);
    return 0;
}
GLX(glGetColorTableParameteriv, 3) { if (gok(a[2])) w32(a[2], get_ctable(a[0], a[1])); return 0; }
GLX(glGetColorTableParameterfv, 3) { if (gok(a[2])) wr<float>(a[2], get_ctable(a[0], a[1])); return 0; }

// ---- pixels ----
GLF(glPixelStorei, 2) { store(a[0], a.i(1)); return 0; }
GLF(glPixelStoref, 2) { store(a[0], int(a.f(1))); return 0; }
GLF(glPixelZoom, 2) { float x = a.f(0), y = a.f(1); op([=] { C->s.zoom[0] = x; C->s.zoom[1] = y; }); return 0; }
GLF(glPixelTransferi, 2) { return 0; }
GLF(glPixelTransferf, 2) { return 0; }

GLF(glReadPixels, 7) {
    int x = a.i(0), y = a.i(1), w = a.i(2), h = a.i(3);
    u32 fmt = a[4], type = a[5];
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384 || !gok(a[6])) return 0;
    if (fmt == GL_DEPTH_COMPONENT) {
        int b = tsize(type);
        if (!b) { err(GL_INVALID_ENUM); return 0; }
        std::vector<float> z; read_depth(z);
        int fw, fh; float sx, sy; r_size(fw, fh, sx, sy);
        Lay l = layout(w, b, C->c.pack);
        for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
            int X = x + i, Y = y + j;
            float d = X >= 0 && X < fw && Y >= 0 && Y < fh && !z.empty() ? sat(z[size_t(Y) * fw + X]) : 1;
            u8* p = MEM + a[6] + l.off + l.stride * j + i * b;
            switch (type) {
            case GL_FLOAT: st_<float>(p, d); break;
            case GL_UNSIGNED_SHORT: st_<u16>(p, u16(d * 65535 + .5f)); break;
            case GL_SHORT: st_<s16>(p, s16(d * 32767)); break;
            case GL_UNSIGNED_INT: st_<u32>(p, u32(double(d) * 4294967295.0)); break;
            case GL_INT: st_<s32>(p, to_int(d)); break;
            default: put8(p, type, b8(d));
            }
        }
        return 0;
    }
    if (fmt == GL_STENCIL_INDEX) {
        int b = tsize(type);
        if (!b) return 0;
        Lay l = layout(w, b, C->c.pack);
        for (int j = 0; j < h; j++) memset(MEM + a[6] + l.off + l.stride * j, 0, size_t(w) * b);
        return 0;
    }
    Img im = grab(x, y, w, h);
    pack_img(w, h, fmt, type, im.px->data(), MEM + a[6], C->c.pack);
    return 0;
}
GLF(glDrawPixels, 5) {
    int w = a.i(0), h = a.i(1);
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192 || !gok(a[4])) return 0;
    if (a[2] == GL_DEPTH_COMPONENT || a[2] == GL_STENCIL_INDEX) return 0;
    Img im;
    if (!decode(w, h, a[2], a[3], a[4], im)) return 0;
    op([=] {
        if (im.idx) { Level l; l.idx = *im.idx; Tex tmp; resolve_pal(&tmp, l); draw_image(w, h, l.px.data()); }
        else draw_image(w, h, im.px->data());
    });
    return 0;
}
GLF(glCopyPixels, 5) {
    int x = a.i(0), y = a.i(1), w = a.i(2), h = a.i(3);
    if (a[4] != GL_COLOR || w <= 0 || h <= 0 || w > 8192 || h > 8192) return 0;
    op([=] { Img im = grab(x, y, w, h); draw_image(w, h, im.px->data()); });
    return 0;
}
GLF(glBitmap, 7) {
    int w = std::clamp(a.i(0), 0, 4096), h = std::clamp(a.i(1), 0, 4096);
    float xo = a.f(2), yo = a.f(3), xm = a.f(4), ym = a.f(5);
    auto bits = std::make_shared<std::vector<u8>>();
    if (gok(a[6]) && w && h) {
        const Store& s = C->c.unpack;
        int rl = s.rowlen > 0 ? s.rowlen : w, stride = ((rl + 7) / 8 + s.align - 1) / s.align * s.align;
        bits->resize(size_t(w) * h);
        for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) {
            int b = i + s.skipp; u8 v = r8(a[6] + (j + s.skipr) * stride + b / 8);
            (*bits)[size_t(j) * w + i] = s.lsb ? v >> (b & 7) & 1 : v >> (7 - (b & 7)) & 1;
        }
    }
    op([=] {
        State& s = C->s;
        if (!s.rvalid) return;
        if (!bits->empty()) {
            u32 c = pack(s.rcol) | 0xff000000;
            std::vector<u32> px(bits->size());
            for (size_t i = 0; i < px.size(); i++) px[i] = (*bits)[i] ? c : 0;
            V4 keep = s.rpos; float z0 = s.zoom[0], z1 = s.zoom[1];
            bool at = s.atest; u32 af = s.afunc; float ar = s.aref;
            s.rpos.x = floorf(s.rpos.x - xo); s.rpos.y = floorf(s.rpos.y - yo);
            s.zoom[0] = s.zoom[1] = 1; s.atest = true; s.afunc = GL_GREATER; s.aref = 0.5f; dirty();
            draw_image(w, h, px.data());
            s.rpos = keep; s.zoom[0] = z0; s.zoom[1] = z1; s.atest = at; s.afunc = af; s.aref = ar; dirty();
        }
        s.rpos.x += xm; s.rpos.y += ym;
    });
    return 0;
}
