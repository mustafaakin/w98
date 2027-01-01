// Glide 2.x API: state, drawing, textures, device.
#include "glide.h"
#include "games.h"
#include "host/hostint.h"
#include <unordered_map>

namespace gl {

Ctx G;

static std::unordered_map<std::string, ApiFn>& g2() { static std::unordered_map<std::string, ApiFn> m; return m; }
void glide2_def(const char* name, int n, ApiFn fn) { g2()[name] = fn; api_def("glide2x.dll", name, n, fn); }
ApiFn glide2_fn(const char* name) { auto i = g2().find(name); return i == g2().end() ? nullptr : i->second; }

Comb make_comb(u32 fn, u32 fac, bool inv) {
    static const u8 t[] = {CB_ZERO, CB_ZERO | CB_ADDC, CB_ZERO | CB_ADDA, 0, CB_ADDC, CB_ADDA, CB_SUB,
                           CB_SUB | CB_ADDC, CB_SUB | CB_ADDA, CB_ZERO | CB_SUB | CB_ADDC};
    Comb c;
    c.bits = fn < 10 ? t[fn] : fn == 0x10 ? (CB_ZERO | CB_SUB | CB_ADDA) : 0;
    if (inv) c.bits |= CB_INV;
    c.fac = fac & 15;
    return c;
}
static bool fac_used(Comb c) { return !(c.bits & CB_ZERO) || (c.bits & CB_SUB); }
static bool uses_other(Comb c) { return (comb_uses_other(c) && c.fac != FAC_ZERO) || (fac_used(c) && (c.fac & 7) == FAC_OTHER_ALPHA); }

void color_combine(u32 fn, u32 fac, u32 loc, u32 oth, bool inv) {
    G.s.cc = make_comb(fn, fac, inv);
    G.s.c_loc = loc & 3; G.s.c_oth = oth & 3;
    G.dirty = true;
}
void alpha_combine(u32 fn, u32 fac, u32 loc, u32 oth, bool inv) {
    G.s.ac = make_comb(fn, fac, inv);
    G.s.a_loc = loc & 3; G.s.a_oth = oth & 3;
    G.dirty = true;
}
void tex_combine(int tmu, u32 cf, u32 cfac, u32 af, u32 afac, bool ci, bool ai) {
    if (tmu < 0 || tmu >= NTMU) return;
    G.s.tmu[tmu].cc = make_comb(cf, cfac, ci);
    G.s.tmu[tmu].ac = make_comb(af, afac, ai);
    G.dirty = true;
}
void set_blend(u32 s, u32 d, u32 as, u32 ad) {
    G.s.bsrc = s & 15; G.s.bdst = d & 15;
    G.s.asrc = as == BL_ZERO ? BL_ZERO : BL_ONE;
    G.s.adst = ad == BL_ONE ? BL_ONE : BL_ZERO;
    G.dirty = true;
}
void tex_source(int tmu, u32 addr, u32 eo, const GrTexInfo& i) {
    if (tmu < 0 || tmu >= NTMU) return;
    TmuState& t = G.s.tmu[tmu];
    t.valid = tex_valid(i.small_lod, i.large_lod, i.aspect, i.format) && addr < TEXMEM && (eo & 3);
    if (!t.valid) ONCE("glide: invalid texture source %x lod %d..%d aspect %d fmt %d", addr, i.large_lod, i.small_lod, i.aspect, i.format);
    t.addr = addr; t.evenodd = eo & 3; t.info = i;
    G.dirty = true;
}

void scissor(int* sc) {
    const int* c = G.s.clip;
    int y0 = c[1], y1 = c[3];
    if (G.s.origin) { y0 = G.h - c[3]; y1 = G.h - c[1]; }
    int x0 = lroundf(c[0] * G.sx), x1 = lroundf(c[2] * G.sx);
    y0 = lroundf(y0 * G.sy); y1 = lroundf(y1 * G.sy);
    sc[0] = x0; sc[1] = y0; sc[2] = std::max(0, x1 - x0); sc[3] = std::max(0, y1 - y0);
}

static void present() {
    G.front_dirty = false;
    G.last_present = now_us();
    if (G.active) r_present(G.front, G.gamma);
}
void front_touched(bool now) {
    G.front_dirty = true;
    if (now && now_us() - G.last_present > 16000) present();
}
void touch(int t) {
    lfb_invalidate(t);
    if (t == G.front) G.front_dirty = true;
}

static bool alpha_buf() { return !G.s.zmode && G.s.mask_a; }
static u8 fix_bf(u8 f, bool abuf) {
    if (abuf) return f;
    return f == BL_DST_ALPHA ? BL_ONE : f == BL_OMDA ? BL_ZERO : f;  // no alpha planes: dst alpha reads as 1
}
static bool is_decal(Comb c) { return c.bits == (CB_ZERO | CB_ADDC) || (c.bits == (CB_ZERO | CB_ADDC | CB_SUB) && c.fac == 0); }
static bool is_pass(Comb c) { return c.bits == 0 && c.fac == FAC_ONE; }

static void build(GState& g, DrawKey& k, bool lfb) {
    State& s = G.s;
    memset(&g, 0, sizeof g);
    k = DrawKey{};
    g.cc = s.cc.bits; g.cf = s.cc.fac; g.ac = s.ac.bits; g.af = s.ac.fac;
    g.sel = s.c_loc | s.c_oth << 2 | s.a_loc << 4 | s.a_oth << 6;
    g.atest = s.atest; g.aref = s.aref;
    unpack(s.ccol, g.ccol); unpack(s.ckey, g.ckey); unpack(s.fogcol, g.fogcol);
    g.scale = G.sy;
    for (auto& t : g.tmu) t.us = t.vs = 1 / 256.f;

    u32 fm = s.fogmode & 0xff;
    if (fm >= 1 && fm <= 4 && !(lfb && (fm == 2 || fm == 4))) {
        g.fogmode = fm;
        if (s.fogmode & 0x100) g.flags |= F_FOGMULT;
        if (s.fogmode & 0x200) g.flags |= F_FOGADD;
        if (fm == 2 || fm == 4) {
            if (G.fog_dirty) { G.fog_ofs = r_fog(G.fog); G.fog_dirty = false; }
            g.fogofs = G.fog_ofs;
        }
    }
    if (s.ckey_on) g.flags |= F_CKEY;
    if (s.ckey_on && s.crange) { g.flags |= F_CRANGE; g.ckey2 = s.ckey2; }

    bool abuf = alpha_buf();
    u32 mask = (s.mask_rgb ? 1 : 0) | (abuf ? 2 : 0);
    bool z = s.zmode != 0;
    if (z) {
        g.zmode = (s.zmode == 2 || s.zmode == 4) ? 2 : 1;
        g.zbias = s.zbias;
        if (s.zfunc == CMP_EQUAL || s.zfunc == CMP_NOTEQUAL) g.flags |= F_ZQUANT;
        if (s.zmode >= 3 && !s.mask_z) { g.flags |= F_ZCMPBIAS; g.zbias = u16(s.zbias); }
        k.depth = s.zfunc | (s.mask_z ? 8 : 0);
    } else k.depth = CMP_ALWAYS;
    k.pipe = pipe_key(fix_bf(s.bsrc, abuf), fix_bf(s.bdst, abuf), s.asrc, s.adst, mask, z);
    k.target = phys(s.rbuf);
    scissor(k.sc);
    if (lfb) { g.flags |= F_LFB; return; }

    auto tfac = [](Comb c) { u32 f = c.fac & 7; return fac_used(c) && (f == FAC_TEX_ALPHA || f == FAC_TEX_RGB); };
    bool tex = (s.c_oth == OTH_TEX && (comb_uses_other(s.cc) || s.ckey_on)) || (s.a_oth == OTH_TEX && (comb_uses_other(s.ac) || (fac_used(s.cc) && (s.cc.fac & 7) == FAC_OTHER_ALPHA) || (fac_used(s.ac) && (s.ac.fac & 7) == FAC_OTHER_ALPHA))) ||
               tfac(s.cc) || tfac(s.ac) || s.itrgb_override;
    G.need_tex = tex; G.use0 = G.use1 = false;
    if (s.itrgb_override) g.flags |= F_ITRGB;
    if (tex) {
        g.flags |= F_TEX;
        TmuState &a = s.tmu[0], &b = s.tmu[1];
        G.use0 = comb_uses_local(a.cc) || comb_uses_local(a.ac);
        G.use1 = (uses_other(a.cc) || uses_other(a.ac)) && (comb_uses_local(b.cc) || comb_uses_local(b.ac));
        if (G.use0) g.flags |= F_TMU0;
        if (G.use1) g.flags |= F_TMU1;
        G.st1 = (!G.use0 || (s.hints & 0x10)) ? 1 : 0;
        bool tri = G.use0 && G.use1 && (a.cc.fac & 7) == 5 && a.lodblend;
        for (int i = 0; i < 2; i++) {
            TmuState& t = s.tmu[i];
            GTmu& o = g.tmu[i];
            o.cc = t.cc.bits; o.cf = t.cc.fac; o.ac = t.ac.bits; o.af = t.ac.fac;
            if (!(i ? G.use1 : G.use0)) continue;
            k.tex[i] = tex_get(i, t);
            o.lodmin = t.info.large_lod;
            o.lodmax = t.mip ? t.info.small_lod : t.info.large_lod;
            o.lodbias = t.lodbias;
            o.det_bias = t.det_bias; o.det_scale = t.det_scale; o.det_max = t.det_max;
            o.filt = t.minf | t.magf << 1 | (t.clamp_s == 1) << 2 | (t.clamp_t == 1) << 3 | (t.mip ? 16 : 0) | (t.mip == 2 ? 32 : 0) |
                     (t.clamp_s == 2) << 6 | (t.clamp_t == 2) << 7;
            if (tri) {
                u32 eo = t.evenodd != 3 ? t.evenodd : (a.evenodd != 3 ? 3 - a.evenodd : b.evenodd != 3 ? 3 - b.evenodd : ((a.cc.fac & 8) ? 2 : 1) ^ (i ? 3 : 0));
                o.split = eo;
            }
            int asp = t.info.aspect;
            o.us = (asp > 3 ? float(1 << (asp - 3)) : 1.f) / 256.f;
            o.vs = (asp < 3 ? float(1 << (3 - asp)) : 1.f) / 256.f;
        }
        if (s.ckey_on && !s.crange && s.c_oth == OTH_TEX) {
            TmuState* src = G.use0 && is_decal(a.cc) ? &a : (!G.use0 && G.use1 && is_pass(a.cc) && is_decal(b.cc)) ? &b : nullptr;
            if (src && (src->minf || src->magf)) g.flags |= F_CKEY_TEXEL;
        }
    }
    G.need_rgb = (s.c_loc == LOC_ITER && comb_uses_local(s.cc)) || (s.c_oth == OTH_ITER && (comb_uses_other(s.cc) || s.ckey_on)) || s.itrgb_override;
    G.need_a = (s.a_loc == LOC_ITER && (comb_uses_local(s.ac) || comb_uses_local(s.cc))) || (s.a_oth == OTH_ITER && (uses_other(s.ac) || uses_other(s.cc))) || fm == 1;
    G.need_z = g.zmode == 1 || s.a_loc == LOC_DEPTH || fm == 3;
    G.need_w = g.zmode == 2 || fm == 2 || fm == 4;
}

void prepare() {
    if (!G.dirty) return;
    GState g;
    build(g, G.key, false);
    G.st = r_state(g);
    G.dirty = false;
}

static void quad(const DrawKey& k, u32 st, float x0, float y0, float x1, float y1, float z, const float* c) {
    Vtx* v = r_verts(k, 6);
    const float xs[6] = {x0, x1, x0, x1, x1, x0}, ys[6] = {y0, y0, y1, y0, y1, y1};
    for (int i = 0; i < 6; i++) {
        v[i] = Vtx{};
        v[i].x = xs[i]; v[i].y = ys[i]; v[i].z = z; v[i].oow = v[i].w0 = v[i].w1 = 1;
        v[i].r = c[0]; v[i].g = c[1]; v[i].b = c[2]; v[i].a = c[3];
        v[i].st = st;
    }
}

// target 2 = depth only. `depth`: pixels carry a depth value to be written.
void lfb_draw(int t, int x, int y, int w, int h, const u32* px, bool pipe, bool depth, bool flip) {
    GState g; DrawKey k;
    if (pipe && t < 2) {
        build(g, k, true);
        // The LFB origin replaces the 3D origin for clipping.
        u8 o = G.s.origin; G.s.origin = flip; scissor(k.sc); G.s.origin = o;
        if (k.sc[2] <= 0 || k.sc[3] <= 0) return;
        k.target = t;
    } else {
        memset(&g, 0, sizeof g);
        for (auto& m : g.tmu) m.us = m.vs = 1 / 256.f;
        g.flags = F_LFB | F_RAW;
        k.target = t < 2 ? t : 0;
        k.pipe = pipe_key(BL_ONE, BL_ZERO, BL_ONE, BL_ZERO, t < 2 ? (alpha_buf() ? 3 : 1) : 0, depth);
        k.depth = CMP_ALWAYS | (depth ? 8 : 0);
        k.sc[2] = G.iw; k.sc[3] = G.ih;
    }
    g.lfbofs = r_lfb(px, w * h);
    g.lfb[0] = x; g.lfb[1] = y; g.lfb[2] = w; g.lfb[3] = h;
    const float c[4] = {0, 0, 0, 0};
    quad(k, r_state(g), x, y, x + w, y + h, 0, c);
}

// ---- vertices ----
static inline float unsnap(float v) { return v > 524288.f && v < 1048576.f ? v - 786432.f : v; }
void load_vtx(u32 p, GrVertex& v) {
    memcpy(&v, MEM + p, sizeof v);
    v.x = unsnap(v.x); v.y = unsnap(v.y);
}
static inline float fin(float v) { return std::isfinite(v) ? v : 0.f; }
static inline float c8(float v) { return (v > 0 ? (v < 255 ? v : 255.f) : 0.f) * (1 / 255.f); }

static inline void emit(Vtx& o, const GrVertex& v) {
    const State& s = G.s;
    o.x = v.x; o.y = s.origin ? G.h - v.y : v.y;
    o.z = G.need_z ? fin(v.ooz) : 0;
    o.oow = G.need_w ? fin(v.oow) : 1;
    if (G.need_rgb) {
        if (s.delta0) { o.r = c8(s.d0[0]); o.g = c8(s.d0[1]); o.b = c8(s.d0[2]); }
        else { o.r = c8(v.r); o.g = c8(v.g); o.b = c8(v.b); }
    } else o.r = o.g = o.b = 0;
    o.a = G.need_a ? c8(v.a) : 0;
    if (G.use0) {
        o.s0 = fin(v.tmu[0].sow); o.t0 = fin(v.tmu[0].tow);
        o.w0 = fin(s.hints & 2 ? v.tmu[0].oow : v.oow);
    } else { o.s0 = o.t0 = 0; o.w0 = 1; }
    if (G.use1) {
        o.s1 = fin(v.tmu[G.st1].sow); o.t1 = fin(v.tmu[G.st1].tow);
        o.w1 = fin(s.hints & 8 ? v.tmu[1].oow : (s.hints & 2) && G.use0 ? v.tmu[0].oow : v.oow);
    } else { o.s1 = o.t1 = 0; o.w1 = 1; }
    o.st = G.st; o.pad = 0;
    if ((s.fogmode & 0xff) == 4) memcpy(&o.pad, &v.z, 4);  // fog coordinate
}

static u32 g_batch;
static bool begin_draw() {
    if (!G.open) return false;
    if (lfb_locked()) lfb_sync();
    if (++g_batch > 200000) { g_batch = 0; r_flush(false); }
    prepare();
    if (G.key.sc[2] <= 0 || G.key.sc[3] <= 0) return false;
    touch(G.key.target);
    if (G.key.depth & 8) lfb_invalidate(2);
    return true;
}

static void tri(const GrVertex& a, const GrVertex& b, const GrVertex& c, bool cull) {
    float area = (a.x - b.x) * (b.y - c.y) - (b.x - c.x) * (a.y - b.y);
    if (area == 0 || !std::isfinite(area)) return;
    if (cull && ((G.s.cull == 1 && area < 0) || (G.s.cull == 2 && area > 0))) return;
    G.tris_out++;
    Vtx* v = r_verts(G.key, 3);
    emit(v[0], a); emit(v[1], b); emit(v[2], c);
}
void draw_tri(const GrVertex& a, const GrVertex& b, const GrVertex& c, bool cull) {
    G.tris_in++;
    if (begin_draw()) tri(a, b, c, cull);
}
void draw_poly(int n, u32 ilist, u32 vlist) {
    if (n < 3 || n > 65536 || !gok(vlist) || !begin_draw()) return;
    auto at = [&](int i, GrVertex& v) { load_vtx(vlist + 60 * (ilist ? r32(ilist + 4 * i) : u32(i)), v); };
    GrVertex a, b, c;
    at(0, a); at(1, b);
    for (int i = 2; i < n; i++) {
        at(i, c);
        G.tris_in++;
        tri(a, b, c, true);
        b = c;
    }
}
void draw_point(const GrVertex& p) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !begin_draw()) return;
    float x = floorf(p.x), y = floorf(p.y);
    GrVertex q[4] = {p, p, p, p};
    for (int i = 0; i < 4; i++) { q[i].x = x + (i & 1); q[i].y = y + (i >> 1); }
    tri(q[0], q[1], q[2], false); tri(q[1], q[3], q[2], false);
}
void draw_line(const GrVertex& a, const GrVertex& b) {
    float dx = fabsf(b.x - a.x), dy = fabsf(b.y - a.y);
    if (!(dx > 0 || dy > 0) || !begin_draw()) return;
    GrVertex q[4] = {a, a, b, b};
    if (dx >= dy) { q[0].y -= .5f; q[2].y -= .5f; q[1].y += .5f; q[3].y += .5f; }
    else { q[0].x -= .5f; q[2].x -= .5f; q[1].x += .5f; q[3].x += .5f; }
    tri(q[0], q[1], q[2], false); tri(q[1], q[3], q[2], false);
}

static void clear(u32 color, u8 alpha, u16 depth) {
    if (!G.open) return;
    lfb_sync();
    State& s = G.s;
    bool abuf = alpha_buf(), z = s.zmode && s.mask_z;
    if (!s.mask_rgb && !abuf && !z) return;
    int t = phys(s.rbuf);
    float c[4];
    unpack(col(color), c);
    c[3] = abuf ? alpha / 255.f : 1;
    DrawKey k;
    scissor(k.sc);
    if (k.sc[2] <= 0 || k.sc[3] <= 0) return;
    if (s.mask_rgb || abuf) touch(t);
    if (z) lfb_invalidate(2);
    if (k.sc[2] == G.iw && k.sc[3] == G.ih && (s.mask_rgb || !abuf)) {
        r_clear_full(t, c, s.mask_rgb, z, depth / 65536.f);
        return;
    }
    GState g; memset(&g, 0, sizeof g);
    for (auto& m : g.tmu) m.us = m.vs = 1 / 256.f;
    g.flags = F_RAW;
    k.target = t;
    k.pipe = pipe_key(BL_ONE, BL_ZERO, BL_ONE, BL_ZERO, (s.mask_rgb ? 1 : 0) | (abuf ? 2 : 0), z);
    k.depth = CMP_ALWAYS | (z ? 8 : 0);
    quad(k, r_state(g), 0, 0, G.w, G.h, depth, c);
}

static std::vector<State> g_saved;

void close_win() {
    if (!G.open) return;
    logf("glide: close after %llu swaps", (unsigned long long)G.swaps);
    lfb_close();
    tex_reset();
    r_close();
    G.open = false;
}

bool res_size(u32 res, int& w, int& h) {
    static const int R[24][2] = {{320, 200}, {320, 240}, {400, 256}, {512, 384}, {640, 200}, {640, 350}, {640, 400}, {640, 480},
                                 {800, 600}, {960, 720}, {856, 480}, {512, 256}, {1024, 768}, {1280, 1024}, {1600, 1200}, {400, 300},
                                 {1152, 864}, {1280, 960}, {1600, 1024}, {1792, 1344}, {1856, 1392}, {1920, 1440}, {2048, 1536}, {2048, 2048}};
    if (res >= 24) return false;
    w = R[res][0]; h = R[res][1];
    return true;
}
bool open_win(u32 res, u32 fmt, u32 origin, int ncol, int naux) {
    int w = 640, h = 480;
    if (res_size(res, w, h)) {}
    else if (res == 0xff) { if (g_screen_w > 0 && g_screen_h > 0) { w = g_screen_w; h = g_screen_h; } }
    else { logf("glide: unsupported resolution %u", res); return false; }
    close_win();
    set_screen(w, h);
    if (!r_open(w, h)) { logf("glide: renderer init failed"); return false; }
    G.cfmt = fmt & 3; G.ncol = ncol; G.naux = naux;
    G.front = 0; G.gamma = 1; G.active = true; G.front_dirty = false;
    G.swaps = 0; G.last_swap = 0;
    memset(G.fog, 0, sizeof G.fog);
    G.s = State{};
    G.s.origin = origin == 1;
    G.s.clip[2] = w; G.s.clip[3] = h;
    G.s.lfb_fmt = 0;
    color_combine(CF_SCALE_OTHER, FAC_ONE, LOC_ITER, OTH_ITER, false);
    alpha_combine(CF_SCALE_OTHER, FAC_ONE, LOC_CONST, OTH_CONST, false);
    for (int i = 0; i < NTMU; i++) {
        tex_combine(i, CF_ZERO, FAC_ZERO, CF_ZERO, FAC_ZERO, false, false);
        G.s.tmu[i].det_scale = 2 / 255.f;
    }
    tex_reset();
    gu_reset();
    g_saved.clear();
    G.open = G.dirty = G.fog_dirty = true;
    lfb_open();
    logf("glide: open %dx%d -> %dx%d msaa %dx (fmt %u, origin %s, %d+%d buffers)", w, h, G.iw, G.ih, G.msaa, fmt,
         origin ? "lower-left" : "upper-left", ncol, naux);
    return true;
}

static void swap(int interval) {
    if (!G.open) return;
    lfb_sync();
    G.front ^= 1;
    G.dirty = true;
    g_batch = 0;
    G.swaps++;
    static const bool vsync = g_game.num_opt("glidevsync", 0) != 0;  // glidevsync=1 caps games that swap without waiting
    if (vsync && interval <= 0) interval = 1;
    if (interval > 0) {
        u64 period = 16667ull * std::min(interval, 4), now = now_us();
        u64 next = G.last_swap + period;
        if (G.last_swap && next > now) {
            r_flush(false);
            sched_sleep(u32((next - now + 500) / 1000));
            if (!G.open) return;
            G.last_swap = next;
        } else G.last_swap = now;
    }
    present();
}

static bool in_retrace() { return now_us() % 16667 >= 15000; }
void idle() {
    if (!G.open) return;
    lfb_sync();
    if (G.front_dirty) front_touched(true);
}

}  // namespace gl

using namespace gl;

void gl_game_config();
void init_glide() {
    gl_game_config();
    on_tick([] {
        if (!G.open) return;
        u64 now = now_us();
        if (now - G.last_present < 16000) return;
        if (lfb_locked()) lfb_sync();
        if (G.front_dirty) present();
    });
}

#define SET(f, v) do { auto v_ = (v); if (G.s.f != v_) { G.s.f = v_; G.dirty = true; } } while (0)
#define TMU if (a[0] >= NTMU) return 0; TmuState& t = G.s.tmu[a[0]]
#define TSET(f, v) do { auto v_ = (v); if (t.f != v_) { t.f = v_; G.dirty = true; } } while (0)

// ---- device ----
GLAPI(grGlideInit, 0, 0) { logf("glide: init"); return 0; }
GLAPI(grGlideShutdown, 0, 0) { close_win(); return 0; }
GLAPI(grGlideGetVersion, 1, 4) { if (gok(a[0])) gstrcpy(a[0], "2.56", 80); return 0; }
GLAPI(grSstQueryBoards, 1, 4) { if (gok(a[0])) w32(a[0], 1); return 1; }
GLAPI(grSstQueryHardware, 1, 4) {
    if (!gok(a[0])) return 0;
    // The retail Voodoo2 driver reports GR_SSTTYPE_VOODOO with fbiRev = rev + 0x100.
    u32 hw[37] = {1, getenv("FX_GLIDE_REPORT_REAL_HW") ? 3u : 0u, 4, 0x102, NTMU, 0, 1, 4, 1, 4};
    memcpy(gptr(a[0]), hw, sizeof hw);
    return 1;
}
GLAPI(grSstSelect, 1, 4) { return 0; }
GLAPI(grSstWinOpen, 7, 28) { return open_win(a[1], a[3], a[4], a.i(5), a.i(6)); }
GLAPI(grSstWinClose, 0, 0) { close_win(); return 0; }
GLAPI(grSstScreenWidth, 0, 0) { return G.w; }
GLAPI(grSstScreenHeight, 0, 0) { return G.h; }
GLAPI(grSstControl, 1, 4) {
    if (a[0] == 1) { G.active = true; if (G.open) G.front_dirty = true; }
    else if (a[0] == 2) G.active = false;
    return 1;
}
GLAPI(grSstStatus, 0, 0) {
    idle();
    return 0x3f | (in_retrace() ? 0 : 0x40) | u32(G.front) << 10 | 0xffffu << 12;
}
GLAPI(grSstVRetraceOn, 0, 0) { idle(); return in_retrace(); }
GLAPI(grSstVideoLine, 0, 0) { return u32((now_us() % 16667) * G.h / 16667); }
GLAPI(grSstIdle, 0, 0) { idle(); return 0; }
GLAPI(grSstIsBusy, 0, 0) { return 0; }
GLAPI(grSstOrigin, 1, 4) { SET(origin, u8(a[0] == 1)); return 0; }
GLAPI(grSstPerfStats, 1, 4) { if (gok(a[0])) memset(gptr(a[0]), 0, 20); return 0; }
GLAPI(grSstResetPerfStats, 0, 0) { return 0; }
GLAPI(grSstVidMode, 2, 8) { return 0; }
GLAPI(grSstConfigPipeline, 3, 12) { return 0; }
GLAPI(grErrorSetCallback, 1, 4) { G.errcb = a[0]; return 0; }
GLAPI(grCheckForRoom, 1, 4) { return 0; }
GLAPI(grGlideShamelessPlug, 1, 4) { return 0; }
GLAPI(grSplash, 5, 20) { return 0; }
GLAPI(grResetTriStats, 0, 0) { G.tris_in = G.tris_out = 0; return 0; }
GLAPI(grTriStats, 2, 8) {
    if (gok(a[0])) w32(a[0], G.tris_in);
    if (gok(a[1])) w32(a[1], G.tris_out);
    return 0;
}
GLAPI(grHints, 2, 8) { if (a[0] == 0) SET(hints, a[1]); return 0; }
GLAPI(grGammaCorrectionValue, 1, 4) {
    float g = a.f(0);
    if (g > 0.05f && g < 20) G.gamma = g;
    return 0;
}
GLAPI(grGlideGetState, 1, 4) {
    if (!gok(a[0])) return 0;
    // Slots are immutable so that guest-side copies of the struct stay valid.
    u32 i = 0;
    while (i < g_saved.size() && memcmp(&g_saved[i], &G.s, sizeof(State))) i++;
    if (i == g_saved.size()) {
        if (i < 4096) g_saved.push_back(G.s);
        else { static u32 rr; i = rr++ % 4096; g_saved[i] = G.s; }
    }
    w32(a[0], 0x54534757); w32(a[0] + 4, i);
    return 0;
}
GLAPI(grGlideSetState, 1, 4) {
    if (gok(a[0]) && r32(a[0]) == 0x54534757 && r32(a[0] + 4) < g_saved.size()) { G.s = g_saved[r32(a[0] + 4)]; G.dirty = true; }
    return 0;
}

// ---- buffers ----
GLAPI(grBufferClear, 3, 12) { clear(a[0], a[1], a[2]); return 0; }
GLAPI(grBufferSwap, 1, 4) { swap(a.i(0)); return 0; }
GLAPI(grBufferNumPending, 0, 0) { return 0; }
GLAPI(grRenderBuffer, 1, 4) { SET(rbuf, u8(a[0] == BUF_FRONT ? BUF_FRONT : BUF_BACK)); return 0; }

// ---- pipeline state ----
GLAPI(grAlphaBlendFunction, 4, 16) { set_blend(a[0], a[1], a[2], a[3]); return 0; }
GLAPI(grAlphaCombine, 5, 20) { alpha_combine(a[0], a[1], a[2], a[3], a[4]); return 0; }
GLAPI(grColorCombine, 5, 20) { color_combine(a[0], a[1], a[2], a[3], a[4]); return 0; }
GLAPI(grAlphaControlsITRGBLighting, 1, 4) { SET(itrgb_override, a[0] != 0); return 0; }
GLAPI(grAlphaTestFunction, 1, 4) { SET(atest, u8(a[0] & 7)); return 0; }
GLAPI(grAlphaTestReferenceValue, 1, 4) { SET(aref, u8(a[0])); return 0; }
GLAPI(grChromakeyMode, 1, 4) { SET(ckey_on, a[0] == 1); SET(crange, false); return 0; }
GLAPI(grChromakeyValue, 1, 4) { SET(ckey, col(a[0]) & 0xffffff); return 0; }
GLAPI(grConstantColorValue, 1, 4) { SET(ccol, col(a[0])); return 0; }
GLAPI(grConstantColorValue4, 4, 16) { G.s.d0[3] = a.f(0); G.s.d0[0] = a.f(1); G.s.d0[1] = a.f(2); G.s.d0[2] = a.f(3); return 0; }
GLAPI(grClipWindow, 4, 16) {
    u32 x1 = std::min<u32>(a[2], G.w), y1 = std::min<u32>(a[3], G.h);
    int c[4] = {int(std::min(a[0], x1)), int(std::min(a[1], y1)), int(x1), int(y1)};
    if (memcmp(c, G.s.clip, 16)) { memcpy(G.s.clip, c, 16); G.dirty = true; }
    return 0;
}
GLAPI(grColorMask, 2, 8) {
    SET(mask_rgb, a[0] != 0);
    if (!G.s.zmode) SET(mask_a, a[1] != 0);
    return 0;
}
GLAPI(grCullMode, 1, 4) { G.s.cull = a[0] & 3; return 0; }
GLAPI(grDepthBiasLevel, 1, 4) { SET(zbias, s16(a[0])); return 0; }
GLAPI(grDepthBufferFunction, 1, 4) { SET(zfunc, u8(a[0] & 7)); return 0; }
GLAPI(grDepthBufferMode, 1, 4) { SET(zmode, u8(a[0] <= 4 ? a[0] : 0)); return 0; }
GLAPI(grDepthMask, 1, 4) { SET(mask_z, a[0] != 0); return 0; }
GLAPI(grDitherMode, 1, 4) { G.s.dither = a[0]; return 0; }
GLAPI(grFogColorValue, 1, 4) { SET(fogcol, col(a[0])); return 0; }
GLAPI(grFogMode, 1, 4) { SET(fogmode, (a[0] & 0xff) == 4 ? a[0] & ~0xffu : a[0]); return 0; }
GLAPI(grFogTable, 1, 4) {
    if (gok(a[0]) && memcmp(G.fog, gptr(a[0]), 64)) { memcpy(G.fog, gptr(a[0]), 64); G.fog_dirty = G.dirty = true; }
    return 0;
}
GLAPI(grDisableAllEffects, 0, 0) {
    set_blend(BL_ONE, BL_ZERO, BL_ONE, BL_ZERO);
    G.s.atest = CMP_ALWAYS; G.s.ckey_on = false; G.s.zbias = 0; G.s.zmode = 0; G.s.fogmode = 0;
    return 0;
}

// ---- drawing ----
static void api_tri(const Args& a) {
    if (!gok(a[0]) || !gok(a[1]) || !gok(a[2])) return;
    GrVertex v[3];
    for (int i = 0; i < 3; i++) load_vtx(a[i], v[i]);
    draw_tri(v[0], v[1], v[2]);
}
static void api_line(const Args& a) {
    if (!gok(a[0]) || !gok(a[1])) return;
    GrVertex v[2];
    load_vtx(a[0], v[0]); load_vtx(a[1], v[1]);
    draw_line(v[0], v[1]);
}
static void api_point(const Args& a) {
    if (!gok(a[0])) return;
    GrVertex v; load_vtx(a[0], v); draw_point(v);
}
GLAPI(grDrawTriangle, 3, 12) { api_tri(a); return 0; }
GLAPI(grAADrawTriangle, 6, 24) { api_tri(a); return 0; }
GLAPI(guDrawTriangleWithClip, 3, 12) { api_tri(a); return 0; }
GLAPI(guAADrawTriangleWithClip, 3, 12) { api_tri(a); return 0; }
GLAPI(grDrawLine, 2, 8) { api_line(a); return 0; }
GLAPI(grAADrawLine, 2, 8) { api_line(a); return 0; }
GLAPI(grDrawPoint, 1, 4) { api_point(a); return 0; }
GLAPI(grAADrawPoint, 1, 4) { api_point(a); return 0; }
GLAPI(grDrawPolygon, 3, 12) { if (gok(a[1])) draw_poly(a.i(0), a[1], a[2]); return 0; }
GLAPI(grDrawPlanarPolygon, 3, 12) { if (gok(a[1])) draw_poly(a.i(0), a[1], a[2]); return 0; }
GLAPI(grAADrawPolygon, 3, 12) { if (gok(a[1])) draw_poly(a.i(0), a[1], a[2]); return 0; }
GLAPI(grDrawPolygonVertexList, 2, 8) { draw_poly(a.i(0), 0, a[1]); return 0; }
GLAPI(grDrawPlanarPolygonVertexList, 2, 8) { draw_poly(a.i(0), 0, a[1]); return 0; }
GLAPI(grAADrawPolygonVertexList, 2, 8) { draw_poly(a.i(0), 0, a[1]); return 0; }
GLAPI(guDrawPolygonVertexListWithClip, 2, 8) { draw_poly(a.i(0), 0, a[1]); return 0; }

// ---- textures ----
static bool tinfo(u32 p, GrTexInfo& i) {
    if (!gok(p)) return false;
    memcpy(&i, gptr(p), sizeof i);
    return true;
}
GLAPI(grTexCalcMemRequired, 4, 16) { return tex_mem_required(a.i(0), a.i(1), a.i(2), a.i(3), 3); }
GLAPI(grTexTextureMemRequired, 2, 8) {
    GrTexInfo i;
    return tinfo(a[1], i) ? tex_mem_required(i.small_lod, i.large_lod, i.aspect, i.format, a[0] & 3) : 0;
}
GLAPI(grTexMinAddress, 1, 4) { return 0; }
GLAPI(grTexMaxAddress, 1, 4) { return a[0] < NTMU ? TEXMEM - 8 : 0; }
GLAPI(grTexClampMode, 3, 12) { TMU; TSET(clamp_s, u8(a[1] == 1)); TSET(clamp_t, u8(a[2] == 1)); return 0; }
GLAPI(grTexFilterMode, 3, 12) { TMU; TSET(minf, u8(a[1] == 1)); TSET(magf, u8(a[2] == 1)); return 0; }
GLAPI(grTexMipMapMode, 3, 12) { TMU; if (a[1] <= 2) { TSET(mip, u8(a[1])); TSET(lodblend, u8(a[2] != 0)); } return 0; }
GLAPI(grTexLodBiasValue, 2, 8) { TMU; float b = a.f(1); if (std::isfinite(b)) TSET(lodbias, std::clamp(b, -8.f, 7.75f)); return 0; }
GLAPI(grTexNCCTable, 2, 8) { TMU; TSET(ncc, u8(a[1] == 1)); return 0; }
GLAPI(grTexDetailControl, 4, 16) {
    TMU;
    int bias = (a.i(1) & 63); if (bias & 32) bias -= 64;
    TSET(det_bias, float(bias));
    TSET(det_scale, float(1 << (a[2] & 7)) / 255.f);
    TSET(det_max, std::clamp(a.f(3), 0.f, 1.f));
    return 0;
}
GLAPI(grTexCombine, 7, 28) { tex_combine(a.i(0), a[1], a[2], a[3], a[4], a[5], a[6]); return 0; }
GLAPI(grTexSource, 4, 16) { GrTexInfo i; if (tinfo(a[3], i)) tex_source(a.i(0), a[1], a[2], i); return 0; }
GLAPI(grTexDownloadMipMap, 4, 16) {
    GrTexInfo i;
    if (tinfo(a[3], i) && gok(i.data)) { tex_download(a.i(0), a[1], a[2] & 3, i, MEM + i.data); G.dirty = true; }
    return 0;
}
GLAPI(grTexDownloadMipMapLevel, 8, 32) {
    if (gok(a[7])) { tex_download_level(a.i(0), a[1], a.i(2), a.i(3), a.i(4), a.i(5), a[6], MEM + a[7], 0, 255); G.dirty = true; }
    return 0;
}
GLAPI(grTexDownloadMipMapLevelPartial, 10, 40) {
    if (gok(a[7]) && a.i(8) >= 0) { tex_download_level(a.i(0), a[1], a.i(2), a.i(3), a.i(4), a.i(5), a[6], MEM + a[7], a.i(8), a.i(9)); G.dirty = true; }
    return 0;
}
GLAPI(grTexDownloadTable, 3, 12) { if (gok(a[2])) { tex_table(a.i(1), MEM + a[2], 0, 255); G.dirty = true; } return 0; }
GLAPI(grTexDownloadTablePartial, 5, 20) { if (gok(a[2])) { tex_table(a.i(1), MEM + a[2], a.i(3), a.i(4)); G.dirty = true; } return 0; }
GLAPI(grTexMultibase, 2, 8) { if (a[1]) ONCE("glide: grTexMultibase unsupported"); return 0; }
GLAPI(grTexMultibaseAddress, 5, 20) { return 0; }
GLAPI(ConvertAndDownloadRle, 16, 64) { ONCE("glide: ConvertAndDownloadRle unsupported"); return 0; }

// ---- LFB ----
GLAPI(grLfbLock, 6, 24) { return lfb_lock(a[0], a[1], a[2], a[3], a[4], a[5]); }
GLAPI(grLfbUnlock, 2, 8) { return lfb_unlock(a[0], a[1]); }
GLAPI(grLfbWriteRegion, 8, 32) { return lfb_write(a[0], a[1], a[2], a[3], a[4], a[5], a.i(6), a[7]); }
GLAPI(grLfbReadRegion, 7, 28) { return lfb_read(a[0], a[1], a[2], a[3], a[4], a.i(5), a[6]); }
GLAPI(grLfbConstantAlpha, 1, 4) { G.s.lfb_alpha = a[0]; return 0; }
GLAPI(grLfbConstantDepth, 1, 4) { G.s.lfb_depth = a[0]; return 0; }
GLAPI(grLfbWriteColorFormat, 1, 4) { G.s.lfb_fmt = a[0] & 3; return 0; }
GLAPI(grLfbWriteColorSwizzle, 2, 8) { G.s.lfb_swz = a[0]; G.s.lfb_swap = a[1]; return 0; }
GLAPI(guFbReadRegion, 6, 24) { lfb_read(G.s.rbuf, a[0], a[1], a[2], a[3], a.i(5), a[4]); return 0; }
GLAPI(guFbWriteRegion, 6, 24) { lfb_write(G.s.rbuf, a[0], a[1], LM_565, a[2], a[3], a.i(5), a[4]); return 0; }
