// Keeps guest-memory surfaces and their GPU copies coherent, and caches uploaded textures.
#include "sync.h"
#include "host/gstat.h"

namespace dd {

struct Gpu {
    gpu::Target* t = nullptr;
    bool gpu_new = false;   // GPU holds content not in guest memory
    bool cpu_new = false;   // guest memory may differ from shadow
    bool valid = false;     // shadow matches what the GPU had
    std::vector<u8> shadow;
    bool only2d = false;    // everything new on the GPU came from 2D fills and blits
    bool locks = false;     // the guest reads back after 2D work, so mirror that work in guest memory
};
struct TexCache {
    struct V { void* t = nullptr; u64 sig = 0; int levels = 0; } v[2];
};

static Rc full(const Surf* s) { return {0, 0, s->w, s->h}; }
static void snap(Surf* s) { Gpu* g = s->gpu; g->shadow.resize(s->bytes()); memcpy(g->shadow.data(), MEM + s->mem, s->bytes()); g->valid = true; g->cpu_new = false; }
static inline bool same(const u8* a, const u8* b, int n) {
    if (n == 2) { u16 x, y; memcpy(&x, a, 2); memcpy(&y, b, 2); return x == y; }
    if (n == 4) { u32 x, y; memcpy(&x, a, 4); memcpy(&y, b, 4); return x == y; }
    return !memcmp(a, b, n);
}

static u32 zmask(const Surf* s) {
    if (s->gm) return s->gm;
    return s->bpp >= 32 ? 0xffffffff : (1u << s->bpp) - 1;
}
static void depth_up(Surf* s) {
    std::vector<float> z(size_t(s->w) * s->h);
    u32 m = zmask(s); int sh = __builtin_ctz(m), b = s->Bpp(); double mx = m >> sh;
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++) z[y * s->w + x] = float(((getpx(MEM + s->mem + y * s->pitch + x * b, b) & m) >> sh) / mx);
    gpu::upload_depth(s->gpu->t, z.data());
}
static void depth_down(Surf* s) {
    std::vector<float> z(size_t(s->w) * s->h);
    gpu::read_depth(s->gpu->t, z.data());
    u32 m = zmask(s); int sh = __builtin_ctz(m), b = s->Bpp(); double mx = m >> sh;
    for (int y = 0; y < s->h; y++)
        for (int x = 0; x < s->w; x++) {
            u8* p = MEM + s->mem + y * s->pitch + x * b;
            putpx(p, b, (getpx(p, b) & ~m) | u32(std::clamp(z[y * s->w + x], 0.f, 1.f) * mx + 0.5) << sh);
        }
}

static void to_gpu(Surf* s) {
    Gpu* g = s->gpu;
    if (!g || !g->cpu_new) return;
    g->cpu_new = false;
    gstat::Scope tm(gstat::T_SYNC);
    const u8* mem = MEM + s->mem;
    if (g->valid && !memcmp(mem, g->shadow.data(), s->bytes())) return;
    if (s->zbuf) { depth_up(s); snap(s); return; }
    std::vector<u32> px;
    if (!g->valid) {
        px.resize(size_t(s->w) * s->h);
        decode(s, full(s), px.data());
        gpu::upload(g->t, 0, 0, s->w, s->h, px.data(), 0);
        snap(s); return;
    }
    // Upload only the pixels the CPU changed so untouched areas keep their internal resolution.
    int b = s->Bpp(), row = s->w * b;
    Rc r{s->w, s->h, 0, 0};
    for (int y = 0; y < s->h; y++) {
        const u8 *a = mem + y * s->pitch, *o = g->shadow.data() + y * s->pitch;
        if (!memcmp(a, o, row)) continue;
        r.t = std::min(r.t, y); r.b = y + 1;
        int x0 = 0; while (x0 < r.l && same(a + x0 * b, o + x0 * b, b)) x0++;
        r.l = std::min(r.l, x0);
        int x1 = s->w; while (x1 > r.r && same(a + (x1 - 1) * b, o + (x1 - 1) * b, b)) x1--;
        r.r = std::max(r.r, x1);
    }
    if (r.w() > 0 && r.h() > 0) {
        px.resize(size_t(r.w()) * r.h());
        decode(s, r, px.data());
        bool all = true;
        for (int y = r.t; y < r.b && all; y++) {
            const u8 *a = mem + y * s->pitch, *o = g->shadow.data() + y * s->pitch;
            for (int x = r.l; x < r.r; x++) if (same(a + x * b, o + x * b, b)) { all = false; break; }
        }
        if (!all) for (int y = r.t; y < r.b; y++) {
            const u8 *a = mem + y * s->pitch, *o = g->shadow.data() + y * s->pitch;
            u32* p = &px[(y - r.t) * r.w()];
            for (int x = r.l; x < r.r; x++) p[x - r.l] = !same(a + x * b, o + x * b, b) ? p[x - r.l] | 0xff000000 : 0;
        }
        gpu::upload(g->t, r.l, r.t, r.w(), r.h(), px.data(), all ? 0 : 1);
    }
    snap(s);
}

void cpu_read(Surf* s) {
    Gpu* g = s->gpu;
    if (!g || !g->gpu_new) return;
    if (g->only2d) g->locks = true;
    g->only2d = false;
    g->gpu_new = false;
    gstat::Scope tm(gstat::T_SYNC);
    if (s->zbuf) depth_down(s);
    else {
        encode(s, full(s), gpu::read_ptr(g->t));
    }
    snap(s);
}
void cpu_wrote(Surf* s) {
    s->gen++;
    if (s->gpu) s->gpu->cpu_new = true;
}

static Gpu* ensure(Surf* s) {
    if (s->gpu) return s->gpu;
    if (s->dead || s->dxt) return nullptr;
    gpu::Target* t = gpu::target(s->w, s->h, s->zbuf, true);
    if (!t) return nullptr;
    Gpu* g = s->gpu = new Gpu;
    g->t = t;
    if (s->zbuf) snap(s); else g->cpu_new = true;
    return g;
}

bool gpu_begin(Surf* rt, Surf* z, bool& have_z) {
    have_z = false;
    if (!rt || !ensure(rt)) return false;
    to_gpu(rt);
    gpu::Target* d = nullptr;
    if (z && ensure(z)) {
        int cw, ch, dw, dh; gpu::target_size(rt->gpu->t, cw, ch); gpu::target_size(z->gpu->t, dw, dh);
        if (dw >= cw && dh >= ch) { to_gpu(z); d = z->gpu->t; have_z = true; }
    }
    gpu::bind(rt->gpu->t, d);
    return true;
}
void gpu_wrote(Surf* rt, Surf* z) {
    if (rt && rt->gpu) { rt->gpu->gpu_new = true; rt->gpu->only2d = false; rt->gen++; }
    if (z && z->gpu) { z->gpu->gpu_new = true; z->gen++; }
}

static Rc clip(Rc r, const Surf* s) { return {std::max(r.l, 0), std::max(r.t, 0), std::min(r.r, s->w), std::min(r.b, s->h)}; }

// Games that lock a target right after 2D work on it would stall on a readback. When guest memory
// is current, apply the same work there too.
static bool mirror(Surf* s) { Gpu* g = s->gpu; return g->locks && g->valid && !g->gpu_new && !s->zbuf && (s->bpp == 16 || s->bpp == 32); }
static void wrote2d(Surf* s) { Gpu* g = s->gpu; if (!g->gpu_new) g->only2d = true; g->gpu_new = true; s->gen++; }
static void mirror_done(Surf* s, Rc r) {
    int b = s->Bpp();
    for (int y = r.t; y < r.b; y++) { size_t o = size_t(y) * s->pitch + r.l * b; memcpy(&s->gpu->shadow[o], MEM + s->mem + o, r.w() * b); }
    s->gen++;
}

bool gpu_fill(Surf* d, Rc r, u32 c) {
    Gpu* g = d->gpu;
    if (!g) return false;
    r = clip(r, d);
    if (r.w() <= 0 || r.h() <= 0) return true;
    bool whole = r.w() == d->w && r.h() == d->h;
    bool keep = mirror(d);
    if (whole && g->cpu_new && !keep) g->cpu_new = false;
    to_gpu(d);
    if (d->zbuf) {
        u32 m = zmask(d); int sh = __builtin_ctz(m);
        float z = float(((c & m) >> sh) / double(m >> sh));
        gpu::clear_depth(g->t, r.l, r.t, r.w(), r.h(), z);
        gpu_wrote(d, nullptr); return true;
    } else {
        gpu::fill(g->t, r.l, r.t, r.w(), r.h(), decode1(d, c));
        if (keep) {
            int b = d->Bpp();
            u8* p = MEM + d->mem + r.t * d->pitch + r.l * b;
            for (int x = 0; x < r.w(); x++) putpx(p + x * b, b, c);
            for (int y = 1; y < r.h(); y++) memcpy(p + y * d->pitch, p, r.w() * b);
            mirror_done(d, r); return true;
        }
    }
    wrote2d(d);
    return true;
}

bool gpu_blit(Surf* d, Rc dr, Surf* s, Rc sr, const Key& sk, const Key& dk, u32 fx) {
    if (!d->gpu && !s->gpu) return false;
    if (dk.on || d->zbuf || s->zbuf || d == s || d->mem == s->mem) return false;
    if (dr.w() <= 0 || dr.h() <= 0 || sr.w() <= 0 || sr.h() <= 0) return false;
    bool mx = fx & 2, my = fx & 4;
    if (s->gpu && !sk.on) {
        // Windowed presentation blits the back buffer onto a CPU-only primary.
        if (!d->gpu) { if (d != primary || !ensure(d)) return false; }
        to_gpu(s); to_gpu(d);
        int a[4] = {dr.l, dr.t, dr.w(), dr.h()}, b[4] = {sr.l, sr.t, sr.w(), sr.h()};
        gpu::copy(d->gpu->t, a, s->gpu->t, b, mx, my);
        gpu_wrote(d, nullptr);
        return true;
    }
    if (!d->gpu) return false;
    cpu_read(s);
    to_gpu(d);
    Rc c = clip(dr, d);
    if (c.w() <= 0 || c.h() <= 0) return true;
    Rc sc = clip(sr, s);
    if (sc.w() <= 0 || sc.h() <= 0) return true;
    std::vector<u32> src(size_t(sc.w()) * sc.h());
    bool key = sk.on && !s->dxt;
    decode(s, sc, src.data(), key ? &sk : nullptr);
    bool alpha = has_alpha(d);
    if (key) for (u32& p : src) if (p >> 24) p |= 0xff000000;
    if (!key && !alpha) for (u32& p : src) p |= 0xff000000;
    bool exact = dr.w() == sr.w() && dr.h() == sr.h() && !mx && !my && sc.w() == sr.w() && sc.h() == sr.h() && c.w() == dr.w() && c.h() == dr.h();
    auto done = [&](const std::vector<u32>& px, bool holes) {
        gpu::upload(d->gpu->t, c.l, c.t, c.w(), c.h(), px.data(), holes ? 1 : 0);
        if (!mirror(d)) { wrote2d(d); return true; }
        if (!holes) encode(d, c, px.data());
        else {
            int b = d->Bpp();
            static std::vector<u8> old;
            for (int y = c.t; y < c.b; y++) {
                u8* row = MEM + d->mem + y * d->pitch + c.l * b;
                old.assign(row, row + c.w() * b);
                const u32* p = &px[size_t(y - c.t) * c.w()];
                encode(d, {c.l, y, c.r, y + 1}, p);
                for (int x = 0; x < c.w(); x++) if (!(p[x] >> 31)) memcpy(row + x * b, &old[x * b], b);
            }
        }
        mirror_done(d, c);
        return true;
    };
    if (exact) return done(src, key);
    std::vector<u32> out(size_t(c.w()) * c.h(), 0);
    bool holes = key;
    for (int y = c.t; y < c.b; y++) {
        int yy = y - dr.t; if (my) yy = dr.h() - 1 - yy;
        int sy = sr.t + int(s64(yy) * sr.h() / dr.h()) - sc.t;
        for (int x = c.l; x < c.r; x++) {
            int xx = x - dr.l; if (mx) xx = dr.w() - 1 - xx;
            int sx = sr.l + int(s64(xx) * sr.w() / dr.w()) - sc.l;
            if (sy < 0 || sy >= sc.h() || sx < 0 || sx >= sc.w()) { holes = true; continue; }
            out[(y - c.t) * c.w() + x - c.l] = src[sy * sc.w() + sx];
        }
    }
    if (holes) for (u32& p : out) if (p) p |= 0xff000000;
    return done(out, holes);
}

bool gpu_present(Surf* s, const u8* gamma) {
    if (!s->gpu || s->zbuf) return false;
    to_gpu(s);
    gpu::present(s->gpu->t, gamma);
    return true;
}

void gpu_drop(Surf* s) {
    if (s->gpu) { gpu::target_free(s->gpu->t); delete s->gpu; s->gpu = nullptr; }
    if (s->tex) { for (auto& v : s->tex->v) gpu::tex_free(v.t); delete s->tex; s->tex = nullptr; }
}

// Spread neighbouring colours into keyed texels so filtering doesn't pull in the key colour.
static void bleed(u32* p, int w, int h) {
    std::vector<u32> o(p, p + size_t(w) * h);
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        if (p[y * w + x] >> 24) continue;
        u32 r = 0, g = 0, b = 0, n = 0;
        for (int j = std::max(0, y - 1); j <= std::min(h - 1, y + 1); j++)
            for (int i = std::max(0, x - 1); i <= std::min(w - 1, x + 1); i++) {
                u32 c = p[j * w + i];
                if (c >> 24) { r += c >> 16 & 255; g += c >> 8 & 255; b += c & 255; n++; }
            }
        o[y * w + x] = n ? (r / n) << 16 | (g / n) << 8 | b / n : 0;
    }
    memcpy(p, o.data(), o.size() * 4);
}

void* gpu_texture(Surf* s, bool want_key, int& levels, bool& keyed) {
    keyed = false; levels = 1;
    if (!s || s->dead || s->zbuf) return nullptr;
    if (s->gpu) { to_gpu(s); return gpu::target_tex(s->gpu->t); }
    Key k = s->skey.on ? s->skey : s->root ? s->root->skey : Key{};
    keyed = want_key && k.on && !s->dxt;
    if (!s->tex) s->tex = new TexCache;
    auto& v = s->tex->v[keyed];
    u64 sig = 1469598103934665603ull;
    auto mix = [&](u64 x) { sig = (sig ^ x) * 1099511628211ull; };
    int n = 0;
    for (Surf* m = s; m && !m->dead; m = m->next) {
        if (m->w != std::max(1, s->w >> n) || m->h != std::max(1, s->h >> n)) break;
        mix(m->gen); mix(m->mem); n++;
        if (m->w == 1 && m->h == 1) break;
    }
    if (s->bpp == 8) if (Pal* p = pal_of(s)) { mix(p->gen); mix(uintptr_t(p)); }
    if (keyed) { mix(k.lo); mix(k.hi); }
    if (v.t && v.sig == sig) { levels = v.levels; return v.t; }
    std::vector<std::vector<u32>> data(n);
    gstat::Scope tm(gstat::T_TEX);
    std::vector<const u32*> ptr(n);
    bool alpha = has_alpha(s);
    Surf* m = s;
    for (int i = 0; i < n; i++, m = m->next) {
        cpu_read(m);
        auto& d = data[i];
        d.resize(size_t(m->w) * m->h);
        if (keyed && alpha) {
            decode(m, full(m), d.data());
            for (u32& c : d) if (!(c >> 24)) c |= 0x01000000;
            int b = m->Bpp();
            for (int y = 0; y < m->h; y++) for (int x = 0; x < m->w; x++) {
                u32 raw = getpx(MEM + m->mem + y * m->pitch + x * b, b);
                u32 mask = m->bpp == 8 ? 255 : m->rm | m->gm | m->bm;
                if (((raw & mask) >= (k.lo & mask)) && ((raw & mask) <= (k.hi & mask))) d[y * m->w + x] &= 0xffffff;
            }
        } else {
            decode(m, full(m), d.data(), keyed ? &k : nullptr);
            if (keyed || m->dxt == 1) bleed(d.data(), m->w, m->h);
        }
        ptr[i] = d.data();
    }
    gpu::tex_free(v.t);
    v.t = gpu::tex(s->w, s->h, n, ptr.data());
    v.sig = sig; v.levels = levels = n;
    return v.t;
}

}  // namespace dd
