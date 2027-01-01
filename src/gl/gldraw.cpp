// OpenGL vertex processing, lighting, primitive assembly and vertex arrays.
#include "glint.h"

using namespace ogl;
typedef Ctx::PV PV;

namespace ogl {

static u32 bfac(u32 f) {
    switch (f) {
    case GL_ZERO: return 0; case GL_ONE: return 1;
    case GL_SRC_COLOR: return 2; case GL_ONE_MINUS_SRC_COLOR: return 3;
    case GL_DST_COLOR: return 4; case GL_ONE_MINUS_DST_COLOR: return 5;
    case GL_SRC_ALPHA: return 6; case GL_ONE_MINUS_SRC_ALPHA: return 7;
    case GL_DST_ALPHA: return 8; case GL_ONE_MINUS_DST_ALPHA: return 9;
    case GL_SRC_ALPHA_SATURATE: return 10;
    case GL_CONSTANT_COLOR: return 11; case GL_ONE_MINUS_CONSTANT_COLOR: return 12;
    case GL_CONSTANT_ALPHA: return 13; case GL_ONE_MINUS_CONSTANT_ALPHA: return 14;
    }
    return 1;
}
static u32 beq(u32 e) {
    switch (e) { case GL_FUNC_SUBTRACT: return 1; case GL_FUNC_REVERSE_SUBTRACT: return 2; case GL_MIN: return 3; case GL_MAX: return 4; }
    return 0;
}
static u64 pipe(u32 s, u32 d, u32 as, u32 ad, u32 eq, u32 mask, bool test) {
    return s | d << 4 | as << 8 | ad << 12 | eq << 16 | mask << 19 | u32(test) << 23;
}
static u32 sop(u32 o) {
    switch (o) {
    case GL_ZERO: return 1; case GL_REPLACE: return 2; case GL_INCR: return 3; case GL_DECR: return 4;
    case GL_INVERT: return 5; case GL_INCR_WRAP: return 6; case GL_DECR_WRAP: return 7;
    }
    return 0;
}
static u64 dkey(u32 func, bool wr_) { return func | u32(wr_) << 3; }
static u64 skey(u32 f, u32 a, u32 b, u32 c, u32 rm, u32 wm) {
    return 16 | f << 5 | a << 8 | b << 11 | c << 14 | u64(rm & 255) << 17 | u64(wm & 255) << 25;
}
static u32 emode(u32 m) {
    switch (m) {
    case GL_REPLACE: case 0x8062: return 2; case GL_DECAL: return 3; case GL_BLEND: return 4;
    case GL_ADD: return 5; case GL_COMBINE: return 6;
    }
    return 1;
}
static u32 cfunc(u32 f) {
    switch (f) {
    case GL_REPLACE: return 0; case GL_ADD: return 2; case GL_ADD_SIGNED: return 3; case GL_INTERPOLATE: return 4;
    case GL_SUBTRACT: return 5; case GL_DOT3_RGB: return 6; case GL_DOT3_RGBA: return 7;
    }
    return 1;
}
static u32 csrc(u32 s) {
    if (s >= GL_TEXTURE0 && s < GL_TEXTURE0 + NUNIT) return 4 + s - GL_TEXTURE0;
    switch (s) { case GL_CONSTANT: return 1; case GL_PRIMARY_COLOR: return 2; case GL_PREVIOUS: return 3; }
    return 0;
}
static u32 cop(u32 o) { return o >= GL_SRC_COLOR && o <= GL_ONE_MINUS_SRC_ALPHA ? o - GL_SRC_COLOR : 0; }

static void scissor(int* o) {
    int w, h; float sx, sy; r_size(w, h, sx, sy);
    int iw = lroundf(w * sx), ih = lroundf(h * sy);
    const State& s = C->s;
    if (!s.scissor) { o[0] = o[1] = 0; o[2] = iw; o[3] = ih; return; }
    int x0 = std::clamp(int(lroundf(s.sc[0] * sx)), 0, iw), x1 = std::clamp(int(lroundf((s.sc[0] + s.sc[2]) * sx)), 0, iw);
    int y0 = std::clamp(int(lroundf((h - s.sc[1] - s.sc[3]) * sy)), 0, ih), y1 = std::clamp(int(lroundf((h - s.sc[1]) * sy)), 0, ih);
    o[0] = x0; o[1] = y0; o[2] = std::max(0, x1 - x0); o[3] = std::max(0, y1 - y0);
}
static void viewport(float* o) {
    int w, h; float sx, sy; r_size(w, h, sx, sy);
    const State& s = C->s;
    o[0] = s.vp[0] * sx; o[1] = (h - s.vp[1] - s.vp[3]) * sy; o[2] = s.vp[2] * sx; o[3] = s.vp[3] * sy;
    o[4] = s.dn; o[5] = s.df;
}
static Mat mul(const Mat& a, const Mat& b) {
    Mat r;
    for (int c = 0; c < 4; c++) for (int i = 0; i < 4; i++)
        r.m[c * 4 + i] = a.m[i] * b.m[c * 4] + a.m[4 + i] * b.m[c * 4 + 1] + a.m[8 + i] * b.m[c * 4 + 2] + a.m[12 + i] * b.m[c * 4 + 3];
    return r;
}

void prepare() {
    Ctx& c = *C;
    const State& s = c.s;
    if (c.dirty || c.epoch != r_epoch) {
        GState& g = c.gs; DrawKey& k = c.key;
        memset(&g, 0, sizeof g); k = DrawKey{};
        g.atest = s.atest ? s.afunc & 7 : 7; g.aref = s.aref;
        if (s.fog) {
            g.fogmode = s.fogmode == GL_LINEAR ? 1 : s.fogmode == GL_EXP ? 2 : 3;
            g.fstart = s.fstart; g.fend = s.fend; g.fdens = s.fdens;
            memcpy(g.fogcol, &s.fogcol, 16);
        }
        if (s.lighting ? s.sepspec : s.csum) g.flags |= GF_SPEC;
        bool gen = false, gn = false;
        for (int i = 0; i < NUNIT; i++) {
            Tex* t = active_tex(i);
            void* gpu = t ? tex_gpu(t) : nullptr;
            c.use[i] = gpu != nullptr;
            if (!gpu) continue;
            const Env& e = s.u[i].env; GUnit& u = g.u[i];
            k.tex[i] = gpu; k.smp[i] = tex_sampler(t);
            u.mode = emode(e.mode); u.base = t->base;
            u.crgb = cfunc(e.crgb); u.ca = cfunc(e.ca);
            for (int j = 0; j < 3; j++) {
                u.srgb |= csrc(e.srgb[j]) << 8 * j; u.sa |= csrc(e.sa[j]) << 8 * j;
                u.orgb |= cop(e.orgb[j]) << 8 * j; u.oa |= cop(e.oa[j]) << 8 * j;
            }
            u.scale[0] = e.srgb_s; u.scale[1] = e.sa_s; u.scale[2] = e.lodbias + t->lodbias;
            memcpy(u.env, &e.color, 16);
            for (int j = 0; j < 4; j++) if (s.u[i].gen[j]) {
                gen = true;
                u32 m = s.u[i].gmode[j];
                if (m == GL_SPHERE_MAP || m == GL_REFLECTION_MAP || m == GL_NORMAL_MAP) gn = true;
            }
        }
        u32 mask = s.drawbuf == GL_NONE ? 0 : s.cmask;
        bool test = g.atest != 7;
        k.pipe = s.blend ? pipe(bfac(s.bsrc), bfac(s.bdst), bfac(s.absrc), bfac(s.abdst), beq(s.beq), mask, test) : pipe(1, 0, 1, 0, 0, mask, test);
        k.depth = s.dtest ? dkey(s.dfunc & 7, s.dmask) : dkey(7, false);
        if (s.stest) { k.depth |= skey(s.sfunc & 7, sop(s.sfail), sop(s.szfail), sop(s.szpass), s.smask, s.swmask); k.sref = s.sref & 255; }
        if (s.cull) {
            bool back = s.cullf == GL_BACK;
            if (s.front == GL_CW) back = !back;
            k.cull = s.cullf == GL_FRONT_AND_BACK ? 3 : back ? 2 : 1;
        }
        scissor(k.sc); viewport(k.vp);
        if (s.poff) { k.bias[0] = s.punits * 16; k.bias[1] = s.pfactor; }
        memcpy(k.bcol, &s.bcol, 16);
        c.anyclip = false;
        for (bool b : s.clipon) c.anyclip |= b;
        c.needeye = s.lighting || s.fog || c.anyclip || gen;
        c.neednorm = s.lighting || gn;
        c.gst = r_state(g);
        c.epoch = r_epoch;
        c.dirty = false;
    }
    if (c.mdirty) {
        const Mat& m = c.mv.top();
        c.mvp = mul(c.pr.top(), m);
        Mat inv = inverse(m);
        for (int i = 0; i < 3; i++) for (int j = 0; j < 3; j++) c.nm[i * 3 + j] = inv.m[i * 4 + j];
        static const Mat id;
        for (int i = 0; i < NUNIT; i++) c.tm_id[i] = !memcmp(&c.tm[i].top(), &id, sizeof id);
        c.mdirty = false;
    }
}

void set_color(V4 c) {
    C->s.color = c;
    if (C->s.cmat) track_color();
}

static inline void madd(V4& o, V4 a, V4 b, float f = 1) { o.x += a.x * b.x * f; o.y += a.y * b.y * f; o.z += a.z * b.z * f; }

static void light(const Material& m, V4 eye, V4 n, u32& col, u32& spec) {
    const State& s = C->s;
    V4 c = m.emi, sp;
    madd(c, s.lamb, m.amb);
    V4 view = s.lviewer ? norm3({-eye.x, -eye.y, -eye.z, 0}) : V4{0, 0, 1, 0};
    for (const Light& l : s.light) {
        if (!l.on) continue;
        V4 L; float att = 1;
        if (l.pos.w == 0) L = norm3(l.pos);
        else {
            V4 p = l.pos.w == 1 ? l.pos : V4{l.pos.x / l.pos.w, l.pos.y / l.pos.w, l.pos.z / l.pos.w, 1};
            L = {p.x - eye.x, p.y - eye.y, p.z - eye.z, 0};
            float d = sqrtf(dot3(L, L));
            if (d > 0) { L.x /= d; L.y /= d; L.z /= d; }
            float den = l.att[0] + l.att[1] * d + l.att[2] * d * d;
            att = den > 0 ? 1 / den : 1;
        }
        if (l.cut != 180) {
            float sd = -dot3(L, norm3(l.dir));
            if (sd < cosf(l.cut * float(M_PI) / 180)) continue;
            if (l.sexp > 0) att *= powf(std::max(sd, 0.f), l.sexp);
        }
        madd(c, l.amb, m.amb, att);
        float nl = dot3(n, L);
        if (nl <= 0) continue;
        madd(c, l.dif, m.dif, att * nl);
        if ((m.spec.x > 0 || m.spec.y > 0 || m.spec.z > 0) && (l.spec.x > 0 || l.spec.y > 0 || l.spec.z > 0)) {
            V4 h = norm3({L.x + view.x, L.y + view.y, L.z + view.z, 0});
            float nh = std::max(dot3(n, h), 0.f);
            float f = m.shin > 0 ? powf(nh, m.shin) : 1;
            madd(sp, l.spec, m.spec, att * f);
        }
    }
    c.w = m.dif.w; sp.w = 1;
    if (!s.sepspec) { c.x += sp.x; c.y += sp.y; c.z += sp.z; sp = {}; }
    col = pack(c); spec = pack(sp);
}

static void shade(V4 p, PV& o) {
    Ctx& c = *C; const State& s = c.s;
    V4 q = xf(c.mvp, p);
    o.g.x = q.x; o.g.y = q.y; o.g.z = q.z; o.g.w = q.w; o.g.clip = 0; o.g.fog = 0;
    V4 eye, n;
    if (c.needeye) {
        eye = xf(c.mv.top(), p);
        if (s.fog) o.g.fog = s.fogsrc == GL_FOG_COORD ? s.fogc : fabsf(eye.w != 0 && eye.w != 1 ? eye.z / eye.w : eye.z);
        if (c.anyclip) for (int i = 0; i < NCLIP; i++) o.cd[i] = s.clipon[i] ? dot4(s.clip[i], eye) : 1;
    }
    if (c.neednorm) {
        const float* m = c.nm; V4 v = s.normal;
        n = {m[0] * v.x + m[1] * v.y + m[2] * v.z, m[3] * v.x + m[4] * v.y + m[5] * v.z, m[6] * v.x + m[7] * v.y + m[8] * v.z, 0};
        if (s.normalize || s.rescale) n = norm3(n);
    }
    if (s.lighting) {
        V4 e = eye.w != 0 && eye.w != 1 ? V4{eye.x / eye.w, eye.y / eye.w, eye.z / eye.w, 1} : eye;
        light(s.mat[0], e, n, o.g.col, o.g.spec);
        if (s.twoside) light(s.mat[1], e, {-n.x, -n.y, -n.z, 0}, o.bcol, o.bspec);
        else { o.bcol = o.g.col; o.bspec = o.g.spec; }
    } else {
        o.g.col = o.bcol = pack(s.color);
        o.g.spec = o.bspec = s.csum ? pack(s.spec) : 0;
    }
    for (int i = 0; i < NUNIT; i++) {
        float* t = o.g.t[i];
        if (!c.use[i]) { t[0] = t[1] = 0; t[2] = 1; continue; }
        const Unit& u = s.u[i];
        V4 tc = s.tc[i];
        if (u.gen[0] || u.gen[1] || u.gen[2] || u.gen[3]) {
            V4 r, nn;
            bool refl = false;
            for (int j = 0; j < 4; j++) {
                if (!u.gen[j]) continue;
                u32 m = u.gmode[j];
                if (m == GL_OBJECT_LINEAR) tc[j] = dot4(u.oplane[j], p);
                else if (m == GL_EYE_LINEAR) tc[j] = dot4(u.eplane[j], eye);
                else {
                    if (!refl) {
                        refl = true; nn = norm3(n);
                        V4 e = norm3(eye); float d = 2 * dot3(nn, e);
                        r = {e.x - d * nn.x, e.y - d * nn.y, e.z - d * nn.z, 0};
                    }
                    if (m == GL_SPHERE_MAP) {
                        float k = 2 * sqrtf(r.x * r.x + r.y * r.y + (r.z + 1) * (r.z + 1));
                        if (j < 2) tc[j] = k > 0 ? r[j] / k + .5f : .5f;
                    } else if (j < 3) tc[j] = m == GL_NORMAL_MAP ? nn[j] : r[j];
                }
            }
        }
        if (!c.tm_id[i]) tc = xf(c.tm[i].top(), tc);
        t[0] = tc.x; t[1] = tc.y; t[2] = tc.w;
    }
}

// ---- assembly ----
static u32 mixc(u32 a, u32 b, float t) {
    u32 o = 0;
    for (int s = 0; s < 32; s += 8) { float x = a >> s & 255, y = b >> s & 255; o |= u32(x + (y - x) * t + .5f) << s; }
    return o;
}
static PV lerp(const PV& a, const PV& b, float t) {
    PV r = a;
    auto L = [t](float x, float y) { return x + (y - x) * t; };
    r.g.x = L(a.g.x, b.g.x); r.g.y = L(a.g.y, b.g.y); r.g.z = L(a.g.z, b.g.z); r.g.w = L(a.g.w, b.g.w);
    r.g.fog = L(a.g.fog, b.g.fog);
    for (int i = 0; i < NUNIT; i++) for (int j = 0; j < 3; j++) r.g.t[i][j] = L(a.g.t[i][j], b.g.t[i][j]);
    for (int i = 0; i < NCLIP; i++) r.cd[i] = L(a.cd[i], b.cd[i]);
    r.g.col = mixc(a.g.col, b.g.col, t); r.g.spec = mixc(a.g.spec, b.g.spec, t);
    r.bcol = mixc(a.bcol, b.bcol, t); r.bspec = mixc(a.bspec, b.bspec, t);
    return r;
}
static GVtx* verts(const DrawKey& k, int n) {
    if (C->epoch != r_epoch) { C->gst = r_state(C->gs); C->epoch = r_epoch; }
    return r_verts(k, C->gst, n);
}

// Lines and points become screen-aligned quads in clip space.
static void emit_line(PV a, PV b) {
    if (C->anyclip) for (int i = 0; i < NCLIP; i++) {
        float da = a.cd[i], db = b.cd[i];
        if (da < 0 && db < 0) return;
        if (da < 0) a = lerp(a, b, da / (da - db)); else if (db < 0) b = lerp(a, b, da / (da - db));
    }
    float da = a.g.z + a.g.w, db = b.g.z + b.g.w;
    if (da < 0 && db < 0) return;
    if (da < 0) a = lerp(a, b, da / (da - db)); else if (db < 0) b = lerp(a, b, da / (da - db));
    if (a.g.w <= 0 || b.g.w <= 0) return;
    const State& s = C->s;
    float hw = s.vp[2] * .5f, hh = s.vp[3] * .5f;
    float dx = (b.g.x / b.g.w - a.g.x / a.g.w) * hw, dy = (b.g.y / b.g.w - a.g.y / a.g.w) * hh, l = sqrtf(dx * dx + dy * dy);
    if (l <= 0) return;
    float r = std::max(s.lwidth, 1.f) * .5f;
    float ox = -dy / l * r / hw, oy = dx / l * r / hh;
    DrawKey k = C->key; k.cull = 0;
    GVtx* v = verts(k, 6);
    auto put = [&](int i, const GVtx& g, float sg) { v[i] = g; v[i].x += sg * ox * g.w; v[i].y += sg * oy * g.w; };
    put(0, a.g, -1); put(1, b.g, -1); put(2, b.g, 1); put(3, a.g, -1); put(4, b.g, 1); put(5, a.g, 1);
}
static void emit_point(const PV& a) {
    if (C->anyclip) for (float d : a.cd) if (d < 0) return;
    if (a.g.w <= 0) return;
    const State& s = C->s;
    float r = std::max(s.psize, 1.f), ox = r / s.vp[2] * a.g.w, oy = r / s.vp[3] * a.g.w;
    DrawKey k = C->key; k.cull = 0;
    GVtx* v = verts(k, 6);
    static const float X[6] = {-1, 1, 1, -1, 1, -1}, Y[6] = {-1, -1, 1, -1, 1, 1};
    for (int i = 0; i < 6; i++) { v[i] = a.g; v[i].x += X[i] * ox; v[i].y += Y[i] * oy; }
}
static bool is_front(const GVtx& a, const GVtx& b, const GVtx& c) {
    float det = a.x * (b.y * c.w - c.y * b.w) - b.x * (a.y * c.w - c.y * a.w) + c.x * (a.y * b.w - b.y * a.w);
    return (det > 0) == (C->s.front == GL_CCW);
}
static void emit_tri(const PV* a, const PV* b, const PV* c) {
    if (C->key.cull == 3) return;
    if (C->anyclip) {
        bool out = false;
        for (int i = 0; i < NCLIP; i++) {
            if (a->cd[i] < 0 && b->cd[i] < 0 && c->cd[i] < 0) return;
            out |= a->cd[i] < 0 || b->cd[i] < 0 || c->cd[i] < 0;
        }
        if (out) {
            std::vector<PV> p{*a, *b, *c}, q;
            for (int i = 0; i < NCLIP && !p.empty(); i++) {
                if (!C->s.clipon[i]) continue;
                q.clear();
                for (size_t j = 0; j < p.size(); j++) {
                    const PV &u = p[j], &w = p[(j + 1) % p.size()];
                    if (u.cd[i] >= 0) q.push_back(u);
                    if ((u.cd[i] >= 0) != (w.cd[i] >= 0)) q.push_back(lerp(u, w, u.cd[i] / (u.cd[i] - w.cd[i])));
                }
                p.swap(q);
            }
            if (p.size() < 3) return;
            GVtx* v = verts(C->key, int(p.size() - 2) * 3);
            for (size_t j = 2; j < p.size(); j++) { *v++ = p[0].g; *v++ = p[j - 1].g; *v++ = p[j].g; }
            return;
        }
    }
    GVtx* v = verts(C->key, 3);
    v[0] = a->g; v[1] = b->g; v[2] = c->g;
}

static bool slow() {
    const State& s = C->s;
    return s.shade == GL_FLAT || (s.lighting && s.twoside) || s.pmode[0] != GL_FILL || s.pmode[1] != GL_FILL;
}
// Polygon with `n` corners; `prov` is the provoking vertex.
static void poly(const PV* const* in, int n, const PV* prov) {
    const State& s = C->s;
    if (n < 3) return;
    if (!slow()) { for (int i = 2; i < n; i++) emit_tri(in[0], in[i - 1], in[i]); return; }
    bool front = is_front(in[0]->g, in[1]->g, in[2]->g);
    static std::vector<PV> tmp;
    tmp.resize(n);
    for (int i = 0; i < n; i++) {
        tmp[i] = *in[i];
        const PV* src = s.shade == GL_FLAT ? prov : in[i];
        bool back = !front && s.lighting && s.twoside;
        tmp[i].g.col = back ? src->bcol : src->g.col;
        tmp[i].g.spec = back ? src->bspec : src->g.spec;
    }
    u32 mode = s.pmode[front ? 0 : 1];
    if (mode == GL_FILL) { for (int i = 2; i < n; i++) emit_tri(&tmp[0], &tmp[i - 1], &tmp[i]); return; }
    if (s.cull && (s.cullf == GL_FRONT_AND_BACK || (s.cullf == GL_FRONT) == front)) return;
    for (int i = 0; i < n; i++) {
        if (mode == GL_LINE) emit_line(tmp[i], tmp[(i + 1) % n]); else emit_point(tmp[i]);
    }
}
static void tri(const PV& a, const PV& b, const PV& c, const PV& p) {
    if (!slow()) { emit_tri(&a, &b, &c); return; }
    const PV* v[3] = {&a, &b, &c}; poly(v, 3, &p);
}
static void quad(const PV& a, const PV& b, const PV& c, const PV& d, const PV& p) {
    if (!slow()) { emit_tri(&a, &b, &c); emit_tri(&a, &c, &d); return; }
    const PV* v[4] = {&a, &b, &c, &d}; poly(v, 4, &p);
}
static void line(const PV& a, const PV& b) {
    if (C->s.shade == GL_FLAT) { PV t = a; t.g.col = b.g.col; t.g.spec = b.g.spec; emit_line(t, b); }
    else emit_line(a, b);
}
static bool drawable() { return r_is_open() && C->key.sc[2] > 0 && C->key.sc[3] > 0 && C->s.vp[2] > 0 && C->s.vp[3] > 0; }

static void assemble(u32 mode, const PV* v, int n) {
    if (!n || !drawable()) return;
    switch (mode) {
    case GL_POINTS: for (int i = 0; i < n; i++) emit_point(v[i]); break;
    case GL_LINES: for (int i = 0; i + 1 < n; i += 2) line(v[i], v[i + 1]); break;
    case GL_LINE_LOOP: if (n > 2) line(v[n - 1], v[0]); [[fallthrough]];
    case GL_LINE_STRIP: for (int i = 1; i < n; i++) line(v[i - 1], v[i]); break;
    case GL_TRIANGLES:
        if (!slow() && !C->anyclip) {
            if (C->key.cull == 3 || n < 3) break;
            GVtx* o = verts(C->key, n / 3 * 3);
            for (int i = 0; i < n / 3 * 3; i++) o[i] = v[i].g;
        } else for (int i = 0; i + 2 < n; i += 3) tri(v[i], v[i + 1], v[i + 2], v[i + 2]);
        break;
    case GL_TRIANGLE_STRIP:
        for (int i = 2; i < n; i++) i & 1 ? tri(v[i - 1], v[i - 2], v[i], v[i]) : tri(v[i - 2], v[i - 1], v[i], v[i]);
        break;
    case GL_TRIANGLE_FAN: for (int i = 2; i < n; i++) tri(v[0], v[i - 1], v[i], v[i]); break;
    case GL_QUADS: for (int i = 0; i + 3 < n; i += 4) quad(v[i], v[i + 1], v[i + 2], v[i + 3], v[i + 3]); break;
    case GL_QUAD_STRIP: for (int i = 0; i + 3 < n; i += 2) quad(v[i], v[i + 1], v[i + 3], v[i + 2], v[i + 3]); break;
    case GL_POLYGON:
        if (!slow()) for (int i = 2; i < n; i++) emit_tri(&v[0], &v[i - 1], &v[i]);
        else { std::vector<const PV*> p(n); for (int i = 0; i < n; i++) p[i] = &v[i]; poly(p.data(), n, &v[0]); }
        break;
    }
}

void begin(u32 mode) {
    if (mode > GL_POLYGON) { err(GL_INVALID_ENUM); return; }
    prepare();
    C->inside = true; C->prim = mode; C->pv.clear();
}
void end() {
    if (!C->inside) return;
    C->inside = false;
    assemble(C->prim, C->pv.data(), int(C->pv.size()));
    C->pv.clear();
}
void vertex(float x, float y, float z, float w) {
    if (!C->inside) return;
    shade({x, y, z, w}, C->pv.emplace_back());
}

void raster_pos(V4 p) {
    prepare();
    PV o; shade(p, o);
    State& s = C->s;
    const GVtx& g = o.g;
    s.rvalid = g.w > 0 && fabsf(g.x) <= g.w && fabsf(g.y) <= g.w && fabsf(g.z) <= g.w;
    if (C->anyclip) for (float d : o.cd) if (d < 0) s.rvalid = false;
    if (!s.rvalid) return;
    s.rpos = {s.vp[0] + (g.x / g.w + 1) * .5f * s.vp[2], s.vp[1] + (g.y / g.w + 1) * .5f * s.vp[3],
              s.dn + (g.z / g.w + 1) * .5f * (s.df - s.dn), g.w};
    s.rcol = unpack(g.col);
}

static void screen_quad(const DrawKey& k, u32 st, float x0, float y0, float x1, float y1, float z, u32 col) {
    GVtx* v = r_verts(k, st, 6);
    static const int I[6] = {0, 1, 2, 0, 2, 3};
    for (int i = 0; i < 6; i++) {
        int j = I[i]; bool r = j == 1 || j == 2, t = j >= 2;
        v[i] = GVtx{};
        v[i].x = r ? x1 : x0; v[i].y = t ? y1 : y0; v[i].z = z; v[i].w = 1; v[i].col = col;
        for (auto& tc : v[i].t) { tc[0] = r; tc[1] = t; tc[2] = 1; }
    }
}
static void full_vp(DrawKey& k) {
    int w, h; float sx, sy; r_size(w, h, sx, sy);
    k.vp[0] = k.vp[1] = 0; k.vp[2] = lroundf(w * sx); k.vp[3] = lroundf(h * sy); k.vp[4] = 0; k.vp[5] = 1;
}
void draw_image(int w, int h, const u32* px) {
    if (!r_is_open() || !C->s.rvalid) return;
    prepare();
    DrawKey k = C->key;
    if (k.sc[2] <= 0 || k.sc[3] <= 0) return;
    GState g{};
    g.atest = C->gs.atest; g.aref = C->gs.aref;
    g.u[0].mode = 2; g.u[0].base = B_RGBA;
    k = DrawKey{};
    k.pipe = C->key.pipe; k.depth = C->key.depth; k.sref = C->key.sref;
    memcpy(k.sc, C->key.sc, 16); memcpy(k.bcol, C->key.bcol, 16);
    full_vp(k);
    k.tex[0] = r_tex(w, h, 1, &px); k.smp[0] = 1 << 4 | 1 << 6 | 1 << 8;
    int fw, fh; float sx, sy; r_size(fw, fh, sx, sy);
    const State& s = C->s;
    auto X = [&](float x) { return x / fw * 2 - 1; }; auto Y = [&](float y) { return y / fh * 2 - 1; };
    screen_quad(k, r_state(g), X(s.rpos.x), Y(s.rpos.y), X(s.rpos.x + w * s.zoom[0]), Y(s.rpos.y + h * s.zoom[1]), s.rpos.z * 2 - 1, ~0u);
    r_tex_free(k.tex[0]);
}

void clear(u32 mask) {
    if (!r_is_open()) return;
    const State& s = C->s;
    DrawKey k; scissor(k.sc); full_vp(k);
    if (k.sc[2] <= 0 || k.sc[3] <= 0) return;
    u32 cm = (mask & GL_COLOR_BUFFER_BIT) && s.drawbuf != GL_NONE ? s.cmask : 0;
    bool z = (mask & GL_DEPTH_BUFFER_BIT) && s.dmask, st = (mask & GL_STENCIL_BUFFER_BIT) && (s.swmask & 255);
    if (!cm && !z && !st) return;
    bool full = k.sc[2] == int(k.vp[2]) && k.sc[3] == int(k.vp[3]);
    if (full && (cm == 0 || cm == 15) && (!st || (s.swmask & 255) == 255)) {
        r_clear((cm ? 1 : 0) | (z ? 2 : 0) | (st ? 4 : 0), &s.cclear.x, s.dclear, s.sclear & 255);
        return;
    }
    GState g{}; g.atest = 7;
    k.pipe = pipe(1, 0, 1, 0, 0, cm, false);
    k.depth = dkey(7, z) | (st ? skey(7, 2, 2, 2, 255, s.swmask) : 0);
    k.sref = s.sclear & 255;
    screen_quad(k, r_state(g), -1, -1, 1, 1, s.dclear * 2 - 1, pack(s.cclear));
}
void read_color(std::vector<u32>& out) {
    if (!r_is_open()) { out.clear(); return; }
    int w, h; float sx, sy; r_size(w, h, sx, sy);
    out.resize(size_t(w) * h); r_read(out.data());
}
void read_depth(std::vector<float>& out) {
    if (!r_is_open()) { out.clear(); return; }
    int w, h; float sx, sy; r_size(w, h, sx, sy);
    out.resize(size_t(w) * h); r_read_depth(out.data());
}

}  // namespace ogl

// ---- vertex arrays ----
namespace {
int tsz(u32 t) {
    switch (t) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: return 2;
    case GL_DOUBLE: return 8;
    }
    return 4;
}
template <bool N> float elem(u32 p, u32 t) {
    switch (t) {
    case GL_FLOAT: return rf(p);
    case GL_DOUBLE: return float(rd<double>(p));
    case GL_BYTE: return N ? nrm(s8(r8(p))) : float(s8(r8(p)));
    case GL_UNSIGNED_BYTE: return N ? nrm(r8(p)) : float(r8(p));
    case GL_SHORT: return N ? nrm(s16(r16(p))) : float(s16(r16(p)));
    case GL_UNSIGNED_SHORT: return N ? nrm(r16(p)) : float(r16(p));
    case GL_INT: return N ? nrm(s32(r32(p))) : float(s32(r32(p)));
    case GL_UNSIGNED_INT: return N ? nrm(r32(p)) : float(r32(p));
    }
    return 0;
}
template <bool N> V4 fetch(const Array& a, u32 i, V4 d) {
    int ts = tsz(a.type), n = a.size == GL_BGRA ? 4 : a.size;
    u32 p = a.ptr + i * (a.stride ? a.stride : ts * n);
    if (a.type == GL_FLOAT) memcpy(&d, MEM + p, 4 * n);
    else for (int k = 0; k < n; k++) d[k] = elem<N>(p + k * ts, a.type);
    if (a.size == GL_BGRA) std::swap(d.x, d.z);
    return d;
}
inline bool live(const Array& a) { return a.on && gok(a.ptr); }

void attrs(u32 i) {
    Client& c = C->c; State& s = C->s;
    if (live(c.ca)) set_color(fetch<true>(c.ca, i, {0, 0, 0, 1}));
    if (live(c.sa)) s.spec = fetch<true>(c.sa, i, {0, 0, 0, 1});
    if (live(c.na)) s.normal = fetch<true>(c.na, i, {});
    if (live(c.fa)) s.fogc = fetch<false>(c.fa, i, {}).x;
    for (int u = 0; u < NUNIT; u++) if (live(c.ta[u])) s.tc[u] = fetch<false>(c.ta[u], i, {0, 0, 0, 1});
}
void element(u32 i) {
    attrs(i);
    if (live(C->c.va)) { V4 v = fetch<false>(C->c.va, i, {0, 0, 0, 1}); vertex(v.x, v.y, v.z, v.w); }
}

// Snapshot of the enabled attributes, for recording into display lists.
struct Snap { V4 p, c, s, n, t[NUNIT]; float f; };
u32 snap_mask() {
    Client& c = C->c;
    u32 m = live(c.ca) | live(c.sa) << 1 | live(c.na) << 2 | live(c.fa) << 3 | live(c.va) << 4;
    for (int u = 0; u < NUNIT; u++) m |= live(c.ta[u]) << (5 + u);
    return m;
}
Snap snap(u32 i, u32 m) {
    Client& c = C->c; Snap o{};
    if (m & 1) o.c = fetch<true>(c.ca, i, {0, 0, 0, 1});
    if (m & 2) o.s = fetch<true>(c.sa, i, {0, 0, 0, 1});
    if (m & 4) o.n = fetch<true>(c.na, i, {});
    if (m & 8) o.f = fetch<false>(c.fa, i, {}).x;
    if (m & 16) o.p = fetch<false>(c.va, i, {0, 0, 0, 1});
    for (int u = 0; u < NUNIT; u++) if (m >> (5 + u) & 1) o.t[u] = fetch<false>(c.ta[u], i, {0, 0, 0, 1});
    return o;
}
void replay(const Snap& o, u32 m) {
    State& s = C->s;
    if (m & 1) set_color(o.c);
    if (m & 2) s.spec = o.s;
    if (m & 4) s.normal = o.n;
    if (m & 8) s.fogc = o.f;
    for (int u = 0; u < NUNIT; u++) if (m >> (5 + u) & 1) s.tc[u] = o.t[u];
    if (m & 16) vertex(o.p.x, o.p.y, o.p.z, o.p.w);
}

template <class F> void draw(u32 mode, int n, u32 lo, u32 hi, F idx) {
    if (mode > GL_POLYGON) { err(GL_INVALID_ENUM); return; }
    if (n <= 0 || n > (1 << 24) || !live(C->c.va)) return;
    if (rec()) {
        u32 m = snap_mask();
        auto v = std::make_shared<std::vector<Snap>>(n);
        for (int i = 0; i < n; i++) (*v)[i] = snap(idx(i), m);
        op([=] { begin(mode); for (auto& o : *v) replay(o, m); end(); });
        return;
    }
    prepare();
    if (!drawable()) return;
    static std::vector<PV> out, cache;
    static std::vector<u8> done;
    out.resize(n);
    const Array& va = C->c.va;
    if (hi >= lo && hi - lo < u32(n) && hi - lo < (1 << 20)) {
        cache.resize(hi - lo + 1); done.assign(hi - lo + 1, 0);
        for (int i = 0; i < n; i++) {
            u32 j = idx(i), k = j - lo;
            if (!done[k]) { done[k] = 1; attrs(j); shade(fetch<false>(va, j, {0, 0, 0, 1}), cache[k]); }
            out[i] = cache[k];
        }
    } else for (int i = 0; i < n; i++) { u32 j = idx(i); attrs(j); shade(fetch<false>(va, j, {0, 0, 0, 1}), out[i]); }
    assemble(mode, out.data(), n);
}
void elements(u32 mode, int n, u32 type, u32 p) {
    if (n <= 0 || n > (1 << 24) || !gok(p)) return;
    static std::vector<u32> ix;
    ix.resize(n);
    u32 lo = ~0u, hi = 0;
    for (int i = 0; i < n; i++) {
        u32 v = type == GL_UNSIGNED_SHORT ? r16(p + 2 * i) : type == GL_UNSIGNED_INT ? r32(p + 4 * i) : r8(p + i);
        ix[i] = v; lo = std::min(lo, v); hi = std::max(hi, v);
    }
    draw(mode, n, lo, hi, [](int i) { return ix[i]; });
}
Array* client(u32 cap) {
    Client& c = C->c;
    switch (cap) {
    case GL_VERTEX_ARRAY: return &c.va;
    case GL_NORMAL_ARRAY: return &c.na;
    case GL_COLOR_ARRAY: return &c.ca;
    case GL_TEXTURE_COORD_ARRAY: return &c.ta[c.unit];
    case GL_SECONDARY_COLOR_ARRAY: return &c.sa;
    case GL_FOG_COORD_ARRAY: return &c.fa;
    }
    return nullptr;
}
void setarr(Array& a, int size, u32 type, int stride, u32 ptr) {
    if (stride < 0 || ((size < 1 || size > 4) && size != GL_BGRA)) { err(GL_INVALID_VALUE); return; }
    a.size = size; a.type = type; a.stride = stride; a.ptr = ptr;
}
}  // namespace

GLF(glBegin, 1) { u32 m = a[0]; op([=] { begin(m); }); return 0; }
GLF(glEnd, 0) { op([] { end(); }); return 0; }
GLF(glEnableClientState, 1) { if (Array* r = client(a[0])) r->on = true; return 0; }
GLF(glDisableClientState, 1) { if (Array* r = client(a[0])) r->on = false; return 0; }
GLF(glVertexPointer, 4) { setarr(C->c.va, a.i(0), a[1], a.i(2), a[3]); return 0; }
GLF(glColorPointer, 4) { setarr(C->c.ca, a.i(0), a[1], a.i(2), a[3]); return 0; }
GLF(glTexCoordPointer, 4) { setarr(C->c.ta[C->c.unit], a.i(0), a[1], a.i(2), a[3]); return 0; }
GLF(glNormalPointer, 3) { setarr(C->c.na, 3, a[0], a.i(1), a[2]); return 0; }
GLF(glIndexPointer, 3) { return 0; }
GLF(glEdgeFlagPointer, 2) { return 0; }
GLX(glSecondaryColorPointer, 4) { setarr(C->c.sa, a.i(0), a[1], a.i(2), a[3]); return 0; }
GLX(glFogCoordPointer, 3) { setarr(C->c.fa, 1, a[0], a.i(1), a[2]); return 0; }
GLX(glLockArraysEXT, 2) { C->c.lock0 = a.i(0); C->c.lockn = a.i(1); return 0; }
GLX(glUnlockArraysEXT, 0) { C->c.lock0 = C->c.lockn = 0; return 0; }
GLF(glArrayElement, 1) {
    if (rec()) { u32 m = snap_mask(); Snap o = snap(a[0], m); op([=] { replay(o, m); }); }
    else element(a[0]);
    return 0;
}
GLF(glDrawArrays, 3) { u32 f = a[1]; draw(a[0], a.i(2), 1, 0, [f](int i) { return f + i; }); return 0; }
GLF(glDrawElements, 4) { elements(a[0], a.i(1), a[2], a[3]); return 0; }
GLX(glDrawRangeElements, 6) { elements(a[0], a.i(3), a[4], a[5]); return 0; }
GLF(glInterleavedArrays, 3) {
    struct L { int t, c; bool ub, n; int v; };
    static const L tab[] = {{0, 0, 0, 0, 2}, {0, 0, 0, 0, 3}, {0, 4, 1, 0, 2}, {0, 4, 1, 0, 3}, {0, 3, 0, 0, 3}, {0, 0, 0, 1, 3},
        {0, 4, 0, 1, 3}, {2, 0, 0, 0, 3}, {4, 0, 0, 0, 4}, {2, 4, 1, 0, 3}, {2, 3, 0, 0, 3}, {2, 0, 0, 1, 3}, {2, 4, 0, 1, 3}, {4, 4, 0, 1, 4}};
    u32 f = a[0] - GL_V2F;
    if (f >= std::size(tab)) { err(GL_INVALID_ENUM); return 0; }
    L l = tab[f];
    int cb = l.ub ? 4 : l.c * 4, st = a.i(1) ? a.i(1) : l.t * 4 + cb + l.n * 12 + l.v * 4;
    Client& c = C->c; u32 p = a[2];
    Array& t = c.ta[c.unit];
    t.on = l.t; c.ca.on = l.c; c.na.on = l.n; c.va.on = true;
    if (l.t) { setarr(t, l.t, GL_FLOAT, st, p); p += l.t * 4; }
    if (l.c) { setarr(c.ca, l.c, l.ub ? GL_UNSIGNED_BYTE : GL_FLOAT, st, p); p += cb; }
    if (l.n) { setarr(c.na, 3, GL_FLOAT, st, p); p += 12; }
    setarr(c.va, l.v, GL_FLOAT, st, p);
    return 0;
}
GLF(glGetPointerv, 2) {
    Client& c = C->c; u32 v = 0;
    switch (a[0]) {
    case GL_VERTEX_ARRAY_POINTER: v = c.va.ptr; break;
    case GL_NORMAL_ARRAY_POINTER: v = c.na.ptr; break;
    case GL_COLOR_ARRAY_POINTER: v = c.ca.ptr; break;
    case GL_TEXTURE_COORD_ARRAY_POINTER: v = c.ta[c.unit].ptr; break;
    case GL_SECONDARY_COLOR_ARRAY_POINTER: v = c.sa.ptr; break;
    case GL_FOG_COORD_ARRAY_POINTER: v = c.fa.ptr; break;
    }
    if (gok(a[1])) w32(a[1], v);
    return 0;
}
