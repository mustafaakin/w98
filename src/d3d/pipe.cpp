// Fixed-function pipeline: state, transform & lighting, primitive assembly.
#include "d3d.h"
#include <cstdio>

namespace d3d {

Mat mul(const Mat& a, const Mat& b) {
    Mat r;
    for (int i = 0; i < 4; i++) for (int j = 0; j < 4; j++)
        r(i, j) = a(i, 0) * b(0, j) + a(i, 1) * b(1, j) + a(i, 2) * b(2, j) + a(i, 3) * b(3, j);
    return r;
}

// ---------------- FVF ----------------
u32 fvf_of(int ver, u32 t) {
    if (ver <= 2) switch (t) { case 1: return 0x112; case 2: return 0x1e2; case 3: return 0x1c4; default: return 0; }
    return t;
}
static int tdim(u32 fvf, int i) { static const int d[4] = {2, 3, 4, 1}; return d[fvf >> (16 + 2 * i) & 3]; }
static int pos_floats(u32 fvf) {
    u32 p = fvf & 0xe;
    if (p == 2) return 3;
    if (p == 4) return 4;
    if (p >= 6) return 3 + (p - 4) / 2;
    return 0;
}
u32 fvf_size(u32 fvf) {
    u32 n = pos_floats(fvf) * 4;
    if (!n) return 0;
    if (fvf & 0x10) n += 12;
    if (fvf & 0x20) n += 4;
    if (fvf & 0x40) n += 4;
    if (fvf & 0x80) n += 4;
    int t = std::min<int>(fvf >> 8 & 15, 8);
    for (int i = 0; i < t; i++) n += tdim(fvf, i) * 4;
    return n;
}
static bool src_init(Src& s, u32 fvf) {
    s = Src{}; s.fvf = fvf;
    int pf = pos_floats(fvf);
    if (!pf) return false;
    s.rhw = (fvf & 0xe) == 4;
    s.nblend = s.rhw ? 0 : pf - 3;
    s.ntc = std::min<int>(fvf >> 8 & 15, 8);
    for (int i = 0; i < s.ntc; i++) s.tdim[i] = tdim(fvf, i);
    return true;
}
bool src_fvf(Src& s, u32 fvf, const u8* p) {
    if (!src_init(s, fvf) || !p) return false;
    u32 st = fvf_size(fvf);
    s.pos = p; s.ps = st; p += pos_floats(fvf) * 4;
    if (fvf & 0x10) { s.nrm = p; s.ns = st; p += 12; }
    if (fvf & 0x20) p += 4;
    if (fvf & 0x40) { s.dif = p; s.ds = st; p += 4; }
    if (fvf & 0x80) { s.spc = p; s.ss = st; p += 4; }
    for (int i = 0; i < s.ntc; i++) { s.tc[i] = p; s.ts[i] = st; p += s.tdim[i] * 4; }
    return true;
}
bool src_strided(Src& s, u32 fvf, u32 p) {
    if (!src_init(s, fvf) || !p) return false;
    auto get = [&](int i, const u8*& o, u32& st) { u32 a = r32(p + i * 8); o = a ? MEM + a : nullptr; st = r32(p + i * 8 + 4); };
    get(0, s.pos, s.ps);
    if (fvf & 0x10) get(1, s.nrm, s.ns);
    if (fvf & 0x40) get(2, s.dif, s.ds);
    if (fvf & 0x80) get(3, s.spc, s.ss);
    for (int i = 0; i < s.ntc; i++) get(4 + i, s.tc[i], s.ts[i]);
    return s.pos != nullptr;
}
template <class T> static inline T ld(const u8* p) { T v; memcpy(&v, p, sizeof v); return v; }

// ---------------- state ----------------
static void legacy_blend(Dev* d, u32 v) {
    u32* t = d->s.ts[0];
    auto set = [&](u32 c, u32 a) { t[COP] = c; t[CA1] = 2; t[CA2] = 1; t[AOP] = a; t[AA1] = 2; t[AA2] = 1; };
    switch (v) {
    case 1: case 7: set(2, 2); break;
    case 2: set(4, 2); break;
    case 3: case 5: set(13, 3); break;
    case 4: case 6: set(4, 4); break;
    case 8: set(7, 3); break;
    default: return;
    }
    d->legacy_blend = true;
}

void dev_init(Dev* d) {
    u32* r = d->s.rs;
    r[TEXADDR] = r[TEXADDRU] = r[TEXADDRV] = 1;
    r[TEXPERSP] = 1;
    r[ZENABLE] = surf_zbuf(d->rt) ? 1 : 0;
    r[FILLMODE] = 3; r[SHADEMODE] = 2; r[ZWRITE] = 1; r[LASTPIXEL] = 1;
    r[TEXMAG] = r[TEXMIN] = 1;
    r[SRCBLEND] = 2; r[DSTBLEND] = 1; r[TEXBLEND] = 2;
    r[CULLMODE] = 3; r[ZFUNC] = 4; r[AFUNC] = 8;
    r[FOGSTART] = U(0); r[FOGEND] = U(1); r[FOGDENS] = U(1);
    r[ANISO] = 1;
    r[SFAIL] = r[SZFAIL] = r[SPASS] = 1; r[SFUNC] = 8; r[SMASK] = r[SWMASK] = ~0u;
    r[TFACTOR] = ~0u;
    r[CLIPPING] = 1; r[LIGHTING] = 1; r[COLORVERTEX] = 1; r[LOCALVIEWER] = 1;
    r[DIFFSRC] = 1; r[SPECSRC] = 2;
    if (d->ver == 1) { r[CKEY] = 1; r[SPECULAR] = 1; }
    if (d->ver == 2) r[SPECULAR] = 1;
    if (d->ver < 7) r[NORMALIZE] = 1;
    for (int i = 0; i < 8; i++) {
        u32* t = d->s.ts[i];
        t[COP] = i ? 1 : 4; t[CA1] = 2; t[CA2] = 1;
        t[AOP] = i ? 1 : 2; t[AA1] = 2; t[AA2] = 1;
        t[TCI] = i; t[ADDR] = t[ADDRU] = t[ADDRV] = 1;
        t[MAGF] = t[MINF] = t[MIPF] = 1; t[MAXANISO] = 1;
    }
    d->ls[3] = 2; d->ls[5] = U(0); d->ls[6] = U(1); d->ls[7] = U(1); d->ls[8] = 1;
    d->s.vp = {0, 0, u32(d->rt->w), u32(d->rt->h), 0, 1};
    if (d->ver < 7) legacy_blend(d, 2);
}

static void ts_apply(State& s, u32 st, u32 k, u32 v) {
    s.ts[st][k] = v;
    if (k == ADDR) s.ts[st][ADDRU] = s.ts[st][ADDRV] = v;
}
void set_ts(Dev* d, u32 st, u32 k, u32 v) {
    if (st >= 8 || k >= 32) return;
    if (d->rec) {
        ts_apply(d->rec->s, st, k, v); d->rec->ts[st * 32 + k] = 1;
        if (k == ADDR) d->rec->ts[st * 32 + ADDRU] = d->rec->ts[st * 32 + ADDRV] = 1;
        return;
    }
    if (st == 0 && k >= COP && k <= AA2) d->legacy_blend = false;
    ts_apply(d->s, st, k, v);
}
void set_tex(Dev* d, u32 st, Surf* s) {
    if (st >= 8) return;
    if (d->rec) { d->rec->s.tex[st] = s; d->rec->tex[st] = 1; return; }
    d->s.tex[st] = s;
}
void set_xf(Dev* d, u32 k, const Mat& m) {
    if (k >= 24) return;
    if (d->rec) { d->rec->s.xf[k] = m; d->rec->xf[k] = 1; return; }
    d->s.xf[k] = m;
}

u32 set_rs(Dev* d, u32 k, u32 v) {
    if (k >= 256) return 0;
    if (d->rec) { d->rec->s.rs[k] = v; d->rec->rs[k] = 1; return 0; }
    u32* r = d->s.rs; u32* t = d->s.ts[0];
    r[k] = v;
    switch (k) {
    case TEXHANDLE: if (d->ver < 7) d->s.tex[0] = at(texhandles, v); break;
    case TEXADDR: r[TEXADDRU] = r[TEXADDRV] = v; ts_apply(d->s, 0, ADDR, v); break;
    case TEXADDRU: t[ADDRU] = v; break;
    case TEXADDRV: t[ADDRV] = v; break;
    case WRAPU: r[WRAP0] = (r[WRAP0] & ~1u) | (v ? 1 : 0); break;
    case WRAPV: r[WRAP0] = (r[WRAP0] & ~2u) | (v ? 2 : 0); break;
    case TEXMAG: t[MAGF] = v == 2 || v == 4 || v == 6 ? 2 : 1; break;
    case TEXMIN: {
        static const u8 mn[7] = {1, 1, 2, 1, 2, 1, 2}, mp[7] = {1, 1, 1, 2, 2, 3, 3};
        u32 i = v <= 6 ? v : 0; t[MINF] = mn[i]; t[MIPF] = mp[i]; break;
    }
    case TEXBLEND: if (d->ver < 7) legacy_blend(d, v); break;
    case BORDER: t[BORDERC] = v; break;
    case LODBIAS: t[MIPBIAS] = v; break;
    case ANISO: t[MAXANISO] = v; break;
    }
    return 0;
}
u32 get_rs(Dev* d, u32 k) {
    if (k >= 256) return 0;
    if (k == TEXHANDLE) return d->s.tex[0] && !d->s.tex[0]->dead ? d->s.tex[0]->texh : 0;
    return d->s.rs[k];
}
u32 set_ls(Dev* d, u32 k, u32 v) {
    if (k < 1 || k > 8) return E_INVAL;
    d->ls[k] = v;
    switch (k) {
    case 1: if (MatObj* m = at(mats, v)) d->s.mat = m->m; break;
    case 2: d->s.rs[AMBIENT] = v; break;
    case 4: d->s.rs[FOGVERT] = v; break;
    case 5: case 6: case 7: d->lfog[k - 5] = F(v); break;
    case 8: d->s.rs[COLORVERTEX] = v; break;
    }
    return 0;
}
u32 get_ls(Dev* d, u32 k) {
    if (k == 2) return d->s.rs[AMBIENT];
    return k <= 8 ? d->ls[k] : 0;
}

void vp_map(VpObj* v, Viewport& vp, Mat& clip) {
    const u32* r = v->raw;
    vp = {r[1], r[2], r[3], r[4], 0, 1};
    clip = Mat{};
    float a = F(r[5]), b = F(r[6]), c = F(r[7]), e = F(r[8]), zn = F(r[9]), zf = F(r[10]);
    if (v->kind == 1) {
        if (vp.w && a != 0) clip(0, 0) = 2 * a / vp.w;
        if (vp.h && b != 0) clip(1, 1) = 2 * b / vp.h;
    } else if (v->kind == 2) {
        if (c != 0) { clip(0, 0) = 2 / c; clip(3, 0) = -2 * a / c - 1; }
        if (e != 0) { clip(1, 1) = 2 / e; clip(3, 1) = -2 * b / e + 1; }
        if (zf != zn) { clip(2, 2) = 1 / (zf - zn); clip(3, 2) = -zn / (zf - zn); }
    }
}
void vp_activate(Dev* d, VpObj* v) {
    if (!v) return;
    if (v->kind) vp_map(v, d->s.vp, d->clipm);
    d->s.lights.clear();
    u32 i = 0;
    for (auto* l : v->lights) if (l->flags & 1) d->s.lights[i++] = {l->l, true, l->legacy};
}
Mat wvp(Dev* d) { return mul(mul(mul(d->s.xf[1], d->s.xf[2]), d->s.xf[3]), d->clipm); }

// ---------------- transform & lighting ----------------
static float fogf(u32 mode, float z, float s, float e, float k) {
    float f = 1;
    if (mode == 1) f = expf(-k * z);
    else if (mode == 2) f = expf(-(k * z) * (k * z));
    else if (mode == 3) f = e == s ? 0 : (e - z) / (e - s);
    return std::clamp(f, 0.f, 1.f);
}

// Inverse transpose of the upper 3x3.
static Mat normal_mat(const Mat& m) {
    Mat r;
    float a = m(0, 0), b = m(0, 1), c = m(0, 2), d = m(1, 0), e = m(1, 1), f = m(1, 2), g = m(2, 0), h = m(2, 1), i = m(2, 2);
    float A = e * i - f * h, B = f * g - d * i, C = d * h - e * g;
    float det = a * A + b * B + c * C;
    if (fabsf(det) < 1e-20f) return m;
    float k = 1 / det;
    r(0, 0) = A * k; r(0, 1) = B * k; r(0, 2) = C * k;
    r(1, 0) = (c * h - b * i) * k; r(1, 1) = (a * i - c * g) * k; r(1, 2) = (b * g - a * h) * k;
    r(2, 0) = (b * f - c * e) * k; r(2, 1) = (c * d - a * f) * k; r(2, 2) = (a * e - b * d) * k;
    return r;
}

struct EL { const Light* l; V3 pos, dir; float ct, cp; bool legacy; };

struct Ctx {
    Dev* d; const Src* s;
    Mat wv[4], nm[4], proj;
    int nb = 0;
    bool light = false, spec = false, localv = false, normz = false, ortho = false;
    std::vector<EL> L;
    C4 amb;
    u32 src[4];
    u32 tmode = 0, vmode = 0; float vf[3] = {};
    bool fog = false, range = false;
    struct TC { int idx, gen, dim; u32 ttff; const Mat* m; } tc[gpu::STAGES];
    int ntc = 0;
    int nclip = 0; V4 clip[6];
};

static void ctx_init(Ctx& c, Dev* d, const Src& s, bool light, int ntc) {
    State& S = d->s; const u32* r = S.rs;
    c.d = d; c.s = &s;
    const Mat& P = S.xf[3];
    c.ortho = P(0, 3) == 0 && P(1, 3) == 0 && P(2, 3) == 0 && P(3, 3) == 1;
    c.fog = r[FOGENABLE];
    c.tmode = c.fog ? r[FOGTABLE] : 0;
    // Pretransformed geometry with an eye-space fog range but no projection set: use w.
    if (s.rhw && c.tmode && c.ortho && (c.tmode != 3 || F(r[FOGEND]) > 1.0001f)) c.ortho = false;
    c.ntc = ntc;
    for (int i = 0; i < ntc; i++) {
        u32 t = S.ts[i][TCI];
        auto& o = c.tc[i];
        o.idx = t & 7; o.gen = s.rhw ? 0 : (t >> 16) & 15;
        o.dim = o.gen ? 3 : o.idx < s.ntc ? s.tdim[o.idx] : 0;
        o.ttff = s.rhw ? 0 : S.ts[i][TTFF];
        o.m = &S.xf[16 + i];
    }
    if (s.rhw) return;
    c.nb = std::min<int>(r[VBLEND] <= 3 ? r[VBLEND] : 0, s.nblend);
    for (int i = 0; i <= c.nb; i++) {
        c.wv[i] = mul(S.xf[i ? 3 + i : 1], S.xf[2]);
        if (s.nrm) c.nm[i] = normal_mat(c.wv[i]);
    }
    c.proj = d->ver < 7 ? mul(P, d->clipm) : P;
    c.light = light;
    c.spec = r[SPECULAR]; c.localv = r[LOCALVIEWER]; c.normz = r[NORMALIZE];
    if (c.fog && !c.tmode) {
        c.vmode = r[FOGVERT]; c.range = r[RANGEFOG];
        if (d->ver < 7) memcpy(c.vf, d->lfog, 12);
        else { c.vf[0] = F(r[FOGSTART]); c.vf[1] = F(r[FOGEND]); c.vf[2] = F(r[FOGDENS]); }
    }
    if (r[CLIPPING]) for (int i = 0; i < 6; i++) if (r[CLIPPLANE] >> i & 1) c.clip[c.nclip++] = S.clip[i];
    if (!light) return;
    c.amb = col(r[AMBIENT]);
    for (int i = 0; i < 4; i++) {
        u32 k = r[COLORVERTEX] ? r[DIFFSRC + i] : 0;
        if ((k == 1 && !s.dif) || (k == 2 && !s.spc) || k > 2) k = 0;
        c.src[i] = k;
    }
    for (auto& [i, l] : S.lights) {
        if (!l.on || !l.l.type) continue;
        EL e{&l.l, xf3(S.xf[2], l.l.pos), norm(xd(S.xf[2], l.l.dir)), cosf(l.l.theta / 2), cosf(l.l.phi / 2), l.legacy};
        if (l.l.type == 4) e.dir = norm(e.pos) * -1;  // parallel point: direction from light position
        c.L.push_back(e);
        if (c.L.size() >= 32) break;
    }
}

static inline void madd(C4& a, const C4& b, float k) { a.r += b.r * k; a.g += b.g * k; a.b += b.b * k; }

static void shade(const Ctx& c, V3 p, V3 n, u32 vc, u32 vs, PV& o) {
    const Material& m = c.d->s.mat;
    C4 v1 = col(vc), v2 = col(vs);
    auto pick = [&](int i, const C4& d) -> const C4& { return c.src[i] == 1 ? v1 : c.src[i] == 2 ? v2 : d; };
    const C4 &md = pick(0, m.diff), &ms = pick(1, m.spec), &ma = pick(2, m.amb), &me = pick(3, m.emis);
    C4 A = c.amb, D, Sp;
    V3 eye = c.localv ? norm(p) * -1 : V3{0, 0, -1};
    bool dospec = c.spec && (m.power > 0 || c.d->ver == 7);
    for (auto& e : c.L) {
        const Light& l = *e.l;
        V3 L; float att = 1;
        if (l.type == 3 || l.type == 4) L = e.dir * -1;
        else {
            L = e.pos - p; float dist = len(L);
            if (e.legacy) {
                if (l.range <= 0) continue;
                float k = (l.range - dist) / l.range;
                if (k <= 0) continue;
                att = l.a0 + l.a1 * k + l.a2 * k * k;
            } else {
                if (dist > l.range) continue;
                float den = l.a0 + l.a1 * dist + l.a2 * dist * dist;
                att = den > 0 ? 1 / den : 1;
            }
            L = dist > 1e-20f ? L * (1 / dist) : V3{};
            if (l.type == 2 || l.type == 5) {
                float rho = -dot(L, e.dir);
                if (rho <= e.cp) att = 0;
                else if (rho < e.ct) att *= powf((rho - e.cp) / (e.ct - e.cp), l.falloff);
            }
        }
        madd(A, l.amb, att);
        float nl = dot(n, L);
        if (nl > 0) {
            madd(D, l.diff, nl * att);
            if (dospec) {
                float h = dot(n, norm(L + eye));
                if (h > 0) madd(Sp, l.spec, powf(h, m.power) * att);
            }
        }
    }
    o.col = pack({me.r + ma.r * A.r + md.r * D.r, me.g + ma.g * A.g + md.g * D.g, me.b + ma.b * A.b + md.b * D.b, md.a});
    o.spec = c.spec ? pack({ms.r * Sp.r, ms.g * Sp.g, ms.b * Sp.b, 0}) : vs;
}

static void vertex(const Ctx& c, u32 i, PV& o) {
    const Src& s = *c.s;
    const u8* pp = s.pos + size_t(i) * s.ps;
    V3 p = ld<V3>(pp), ep = p, n;
    u32 vc = s.dif ? ld<u32>(s.dif + size_t(i) * s.ds) : 0xffffffff;
    u32 vs = s.spc ? ld<u32>(s.spc + size_t(i) * s.ss) : 0;
    o.col = vc; o.spec = vs;
    if (s.rhw) {
        float rhw = ld<float>(pp + 12);
        // Negative rhw marks a vertex behind the eye; keeping the sign lets the GPU clip it.
        if (rhw == 0 || !std::isfinite(rhw)) rhw = 1;
        o.rhw = rhw;
        o.c = {p.x, p.y, p.z, 1};   // screen space; converted when emitted
        o.fog = c.tmode ? (c.ortho ? p.z : fabsf(1 / rhw)) : (vs >> 24) / 255.f;
    } else {
        V3 nn = s.nrm ? ld<V3>(s.nrm + size_t(i) * s.ns) : V3{};
        if (c.nb) {
            float w[4], rest = 1;
            for (int k = 0; k < c.nb; k++) { w[k] = ld<float>(pp + 12 + 4 * k); rest -= w[k]; }
            w[c.nb] = rest;
            ep = {};
            for (int k = 0; k <= c.nb; k++) { ep = ep + xf3(c.wv[k], p) * w[k]; if (s.nrm) n = n + xd(c.nm[k], nn) * w[k]; }
        } else {
            ep = xf3(c.wv[0], p);
            if (s.nrm) n = xd(c.nm[0], nn);
        }
        if (c.normz) n = norm(n);
        o.c = xf(c.proj, ep);
        if (c.light) shade(c, ep, n, vc, vs, o);
        if (c.tmode) o.fog = c.ortho ? o.c.z : fabsf(ep.z);
        else if (c.vmode) o.fog = fogf(c.vmode, c.range ? len(ep) : fabsf(ep.z), c.vf[0], c.vf[1], c.vf[2]);
        else o.fog = (o.spec >> 24) / 255.f;
        if (c.nclip) {
            V3 w = xf3(c.d->s.xf[1], p);
            for (int k = 0; k < c.nclip; k++) o.cd[k] = c.clip[k].x * w.x + c.clip[k].y * w.y + c.clip[k].z * w.z + c.clip[k].w;
        }
    }
    for (int k = 0; k < c.ntc; k++) {
        auto& t = c.tc[k];
        float in[4] = {0, 0, 0, 0};
        switch (t.gen) {
        case 0: if (t.dim && s.tc[t.idx]) memcpy(in, s.tc[t.idx] + size_t(i) * s.ts[t.idx], t.dim * 4); break;
        case 1: in[0] = n.x; in[1] = n.y; in[2] = n.z; break;
        case 2: in[0] = ep.x; in[1] = ep.y; in[2] = ep.z; break;
        case 3: { V3 e = norm(ep), nn = norm(n); V3 r = e - nn * (2 * dot(e, nn)); in[0] = r.x; in[1] = r.y; in[2] = r.z; break; }
        }
        float* out = o.tc[k];
        out[0] = in[0]; out[1] = in[1]; out[2] = 1;
        int cnt = t.ttff & 0xff;
        bool proj = t.ttff & 0x100;
        if (cnt >= 1 && cnt <= 4) {
            if (t.dim < 4) in[t.dim] = 1;
            V4 r = xf(*t.m, V4{in[0], in[1], in[2], in[3]});
            float q[4] = {r.x, r.y, r.z, r.w};
            out[0] = q[0]; out[1] = cnt >= 2 ? q[1] : 0;
            if (proj) out[2] = q[cnt - 1];
        } else if (proj && t.dim) out[2] = in[t.dim - 1];
    }
}

void process(Dev* d, const Src& s, u32 first, u32 n, PV* out, bool light) {
    Ctx c; ctx_init(c, d, s, light, 1);
    c.tc[0] = {0, 0, s.ntc ? s.tdim[0] : 0, 0, &d->s.xf[16]};
    c.nclip = 0;
    for (u32 i = 0; i < n; i++) vertex(c, first + i, out[i]);
}

void to_screen(Dev* d, const PV& v, float* o) {
    const Viewport& vp = d->s.vp;
    float iw = v.c.w != 0 ? 1 / v.c.w : 1;
    o[0] = vp.x + (v.c.x * iw + 1) * 0.5f * vp.w;
    o[1] = vp.y + (1 - v.c.y * iw) * 0.5f * vp.h;
    o[2] = vp.zn + v.c.z * iw * (vp.zf - vp.zn);
    o[3] = iw;
}
u32 clip_code(const V4& c) {
    u32 k = 0;
    if (c.x < -c.w) k |= 1;
    if (c.x > c.w) k |= 2;
    if (c.y > c.w) k |= 4;
    if (c.y < -c.w) k |= 8;
    if (c.z < 0) k |= 16;
    if (c.z > c.w) k |= 32;
    return k;
}

// ---------------- render state -> backend ----------------
static bool uses1(u32 op) { return op > 1 && op != 3; }
static bool uses2(u32 op) { return op > 3 && op != 17; }
static bool istex(u32 a) { return (a & 15) == 2; }
static void f4(u32 c, float* o) { C4 k = col(c); memcpy(o, &k, 16); }

struct Draw { gpu::Key k; gpu::FState f; int ntc; bool have_z; Surf* z; };

static u32 blendf(u32 f, bool alpha, u32 def) {
    if (f < 1 || f > 11) return def;
    if (!alpha) { if (f == 7) return 2; if (f == 8) return 1; }
    return f;
}

static bool setup(Dev* d, Draw& D, bool rhw) {
    State& S = d->s; const u32* r = S.rs;
    D.z = surf_zbuf(d->rt);
    if (!gpu_begin(d->rt, D.z, D.have_z)) return false;
    memset(&D.k, 0, sizeof D.k); memset(&D.f, 0, sizeof D.f);
    gpu::Key& k = D.k; gpu::FState& f = D.f;
    bool alpha = has_alpha(d->rt);
    if (r[ABLEND]) {
        u32 s = r[SRCBLEND], t = r[DSTBLEND];
        if (s == 12) { s = 5; t = 6; } else if (s == 13) { s = 6; t = 5; }
        s = blendf(s, alpha, 2); t = blendf(t, alpha, 1);
        if (!(s == 2 && t == 1)) k.blend = s | t << 8;
    }
    k.depth = 8;
    if (D.have_z && r[ZENABLE]) {
        k.depth = std::clamp<u32>(r[ZFUNC], 1, 8) | (r[ZWRITE] ? 16 : 0);
        k.zbias = std::min<u32>(r[ZBIAS], 16);
        if (r[ZENABLE] == 2) {
            const Mat& P = S.xf[3];
            float far = P(2, 2) != P(2, 3) ? -P(3, 2) / (P(2, 2) - P(2, 3)) : 0;
            if (!(far > 0) || !std::isfinite(far) || P(2, 3) == 0) far = rhw ? 65536 : 0;
            if (far > 0) { k.wbuf = 1; f.wscale = 1 / far; }
        }
    }
    if (D.have_z && r[STENCIL]) {
        k.depth |= 32;
        k.stencil = (r[SFAIL] & 15) | (r[SZFAIL] & 15) << 4 | (r[SPASS] & 15) << 8 | (r[SFUNC] & 15) << 12 | (r[SMASK] & 255) << 16 | (r[SWMASK] & 255) << 24;
        k.sref = r[SREF] & 255;
    }
    k.sc[0] = S.vp.x; k.sc[1] = S.vp.y; k.sc[2] = S.vp.w; k.sc[3] = S.vp.h;
    k.cull = r[CULLMODE] >= 1 && r[CULLMODE] <= 3 ? r[CULLMODE] : 1;
    k.wire = r[FILLMODE] == 2;
    f4(r[TFACTOR], f.factor);
    f.afunc = r[ATEST] && r[AFUNC] >= 1 && r[AFUNC] <= 8 ? r[AFUNC] : 8;
    f.aref = r[AREF] & 255;
    if (r[SPECULAR]) f.flags |= gpu::FF_SPEC;
    if (!alpha && !k.blend) f.flags |= gpu::FF_OPAQUE;
    if (r[FOGENABLE]) {
        f.flags |= gpu::FF_FOG; f4(r[FOGCOLOR], f.fogc);
        f.fogmode = r[FOGTABLE] <= 3 ? r[FOGTABLE] : 0;
        f.fstart = F(r[FOGSTART]); f.fend = F(r[FOGEND]); f.fdens = F(r[FOGDENS]);
    }
    D.ntc = 0;
    for (int i = 0; i < gpu::STAGES; i++) {
        const u32* t = S.ts[i];
        if (t[COP] <= 1 || t[COP] > 24) break;
        gpu::Stage& g = f.s[i];
        g.cop = t[COP]; g.ca1 = t[CA1]; g.ca2 = t[CA2]; g.aop = t[AOP]; g.aa1 = t[AA1]; g.aa2 = t[AA2];
        Surf* tx = S.tex[i] && !S.tex[i]->dead ? S.tex[i] : nullptr;
        if (i == 0 && d->legacy_blend) {
            if (!tx) break;
            if (r[TEXBLEND] == 2) g.aop = has_alpha(tx) ? 2 : 3;
        }
        bool needc = (uses1(g.cop) && istex(g.ca1)) || (uses2(g.cop) && istex(g.ca2));
        bool needa = (uses1(g.aop) && istex(g.aa1)) || (uses2(g.aop) && istex(g.aa2));
        bool key = i == 0 && (r[CKEY] || r[CKEYBLEND]);
        int levels = 1; bool keyed = false;
        void* h = nullptr;
        if (tx && tx != d->rt && (needc || needa || g.cop == 13 || g.cop == 15 || key)) h = gpu_texture(tx, key, levels, keyed);
        if (!h) {
            if (needc) { g.cop = 2; g.ca1 = 1; }
            if (needa) { g.aop = 2; g.aa1 = 1; }
        } else {
            g.flags = gpu::SF_TEX;
            if (keyed) g.flags |= has_alpha(tx) ? gpu::SF_KEYA : gpu::SF_KEY;
            if (!rhw && (t[TTFF] & 0x100)) g.flags |= gpu::SF_PROJ;
            g.bias = F(t[MIPBIAS]);
            if (!std::isfinite(g.bias)) g.bias = 0;
            u32 mip = levels > 1 ? (t[MIPF] == 2 ? 1 : t[MIPF] == 3 || t[MIPF] == 0 ? 2 : 0) : 0;
            if (mip) g.minlod = std::min<u32>(std::max(t[MAXMIP], tx->lod), levels - 1);
            u32 an = (t[MINF] == 3 || t[MAGF] == 5) ? std::clamp<u32>(t[MAXANISO], 1, 16) : 1;
            u32 bc = t[BORDERC], b = (bc >> 24) < 128 ? 0 : (bc & 0xffffff) > 0x7f7f7f ? 2 : 1;
            k.tex[i] = h;
            k.samp[i] = gpu::sampler(t[MAGF] >= 2, t[MINF] >= 2, mip, t[ADDRU] & 7, t[ADDRV] & 7, an, b);
            D.ntc = i + 1;
        }
        if (g.cop == 22 || g.cop == 23) { g.cop = 2; g.ca1 = 1; g.aop = 2; g.aa1 = 1; }
        f.nst = i + 1;
    }
    return true;
}

// ---------------- emission ----------------
struct Emit {
    Dev* d; Draw* D;
    bool rhw, flat;
    float ax, bx, ay, by, za, zb;   // clip -> target clip
    u32 wrap[gpu::STAGES];
    int nclip;
    std::vector<gpu::Vtx> out;
    u32 st;
};

static void emit_init(Emit& e, Dev* d, Draw* D, bool rhw) {
    e.d = d; e.D = D; e.rhw = rhw;
    e.flat = d->s.rs[SHADEMODE] == 1;
    const Viewport& v = d->s.vp;
    float W = d->rt->w, H = d->rt->h;
    // D3D pixel centres sit on integer coordinates.
    if (rhw) { e.ax = 2 / W; e.bx = 1 / W - 1; e.ay = -2 / H; e.by = 1 - 1 / H; e.za = 1; e.zb = 0; }
    else {
        e.ax = v.w / W; e.bx = (2 * (v.x + 0.5f) + v.w) / W - 1;
        e.ay = v.h / H; e.by = 1 - (2 * (v.y + 0.5f) + v.h) / H;
        e.za = v.zf - v.zn; e.zb = v.zn;
    }
    for (int i = 0; i < gpu::STAGES; i++) e.wrap[i] = i < D->ntc ? d->s.rs[WRAP0 + i] & 3 : 0;
    e.nclip = 0;
    if (!rhw && d->s.rs[CLIPPING]) e.nclip = __builtin_popcount(d->s.rs[CLIPPLANE] & 63);
}

static inline void put(const Emit& e, const PV& v, gpu::Vtx& o) {
    if (e.rhw) {
        float w = 1 / v.rhw;
        o.x = (v.c.x * e.ax + e.bx) * w; o.y = (v.c.y * e.ay + e.by) * w;
        // Games leave arbitrary z in overlay vertices, so clamp instead of clipping.
        o.z = std::clamp(v.c.z, 0.f, 1.f) * w; o.w = w;
    } else {
        o.w = v.c.w;
        o.x = v.c.x * e.ax + e.bx * o.w; o.y = v.c.y * e.ay + e.by * o.w;
        o.z = v.c.z * e.za + e.zb * o.w;
    }
    o.col = v.col; o.spec = v.spec; o.fog = v.fog; o.st = e.st;
    memcpy(o.tc, v.tc, sizeof(float) * 3 * e.D->ntc);
}

static u32 lerpc(u32 a, u32 b, float t) {
    u32 o = 0;
    for (int s = 0; s < 32; s += 8) o |= u32((a >> s & 255) + (float(b >> s & 255) - float(a >> s & 255)) * t + 0.5f) << s;
    return o;
}
static PV lerp(const PV& a, const PV& b, float t) {
    auto L = [t](float x, float y) { return x + (y - x) * t; };
    PV o;
    o.c = {L(a.c.x, b.c.x), L(a.c.y, b.c.y), L(a.c.z, b.c.z), L(a.c.w, b.c.w)};
    o.col = lerpc(a.col, b.col, t); o.spec = lerpc(a.spec, b.spec, t);
    o.fog = L(a.fog, b.fog); o.rhw = L(a.rhw, b.rhw);
    for (int i = 0; i < gpu::STAGES; i++) for (int j = 0; j < 3; j++) o.tc[i][j] = L(a.tc[i][j], b.tc[i][j]);
    for (int i = 0; i < 6; i++) o.cd[i] = L(a.cd[i], b.cd[i]);
    return o;
}

static void tri_raw(Emit& e, const PV& a, const PV& b, const PV& c, const PV& lead) {
    size_t n = e.out.size(); e.out.resize(n + 3);
    gpu::Vtx* o = &e.out[n];
    put(e, a, o[0]); put(e, b, o[1]); put(e, c, o[2]);
    if (e.flat) for (int i = 0; i < 3; i++) { o[i].col = lead.col; o[i].spec = lead.spec; }
    for (int k = 0; k < e.D->ntc; k++) if (e.wrap[k]) for (int j = 0; j < 2; j++) if (e.wrap[k] >> j & 1)
        for (int i = 1; i < 3; i++) o[i].tc[k][j] -= roundf(o[i].tc[k][j] - o[0].tc[k][j]);
}

static void tri(Emit& e, const PV& a, const PV& b, const PV& c) {
    if (!e.nclip) { tri_raw(e, a, b, c, a); return; }
    PV buf[2][12]; int n = 3, cur = 0;
    buf[0][0] = a; buf[0][1] = b; buf[0][2] = c;
    for (int k = 0; k < e.nclip && n; k++) {
        PV *in = buf[cur], *o = buf[cur ^ 1]; int m = 0;
        for (int i = 0; i < n; i++) {
            const PV &p = in[i], &q = in[(i + 1) % n];
            bool pi = p.cd[k] >= 0, qi = q.cd[k] >= 0;
            if (pi) o[m++] = p;
            if (pi != qi) o[m++] = lerp(p, q, p.cd[k] / (p.cd[k] - q.cd[k]));
        }
        n = m; cur ^= 1;
    }
    for (int i = 2; i < n; i++) tri_raw(e, buf[cur][0], buf[cur][i - 1], buf[cur][i], a);
}

// Lines and points are expanded to quads one guest pixel wide.
static void quad(Emit& e, const gpu::Vtx& a, const gpu::Vtx& b, bool point) {
    float W = e.d->rt->w, H = e.d->rt->h;
    float ax = a.x / a.w * W / 2, ay = a.y / a.w * H / 2, bx = b.x / b.w * W / 2, by = b.y / b.w * H / 2;
    float dx = bx - ax, dy = by - ay, l = sqrtf(dx * dx + dy * dy);
    float nx, ny, ex = 0, ey = 0;
    if (point || l < 1e-4f) { nx = 0; ny = 0.5f; ex = 0.5f; }
    else { nx = -dy / l * 0.5f; ny = dx / l * 0.5f; }
    auto off = [&](gpu::Vtx v, float x, float y) { v.x += x * 2 / W * v.w; v.y += y * 2 / H * v.w; return v; };
    gpu::Vtx q[4] = {off(a, nx - ex, ny - ey), off(a, -nx - ex, -ny - ey), off(b, nx + ex, ny + ey), off(b, -nx + ex, -ny + ey)};
    for (int i : {0, 1, 2, 2, 1, 3}) e.out.push_back(q[i]);
}
static void line(Emit& e, PV a, PV b) {
    if (e.flat) { b.col = a.col; b.spec = a.spec; }
    if (e.rhw) { if (a.rhw < 0 || b.rhw < 0) return; }
    else {
        float da = a.c.z, db = b.c.z;
        if (da < 0 && db < 0) return;
        if (da < 0) a = lerp(a, b, da / (da - db)); else if (db < 0) b = lerp(b, a, db / (db - da));
        if (a.c.w <= 1e-6f || b.c.w <= 1e-6f) return;
    }
    gpu::Vtx x{}, y{}; put(e, a, x); put(e, b, y);
    quad(e, x, y, false);
}
static void point(Emit& e, const PV& a) {
    if (!e.rhw && (a.c.w <= 1e-6f || a.c.z < 0)) return;
    if (e.rhw && a.rhw < 0) return;
    gpu::Vtx x{}; put(e, a, x);
    quad(e, x, x, true);
}

static void assemble(Emit& e, u32 prim, const PV* v, u32 nv, const u16* idx, u32 n) {
    auto I = [&](u32 i) -> const PV& { u32 j = idx ? idx[i] : i; return v[j < nv ? j : nv - 1]; };
    u32 fill = e.d->s.rs[FILLMODE];
    auto T = [&](u32 a, u32 b, u32 c) {
        if (fill == 1) { point(e, I(a)); point(e, I(b)); point(e, I(c)); }
        else tri(e, I(a), I(b), I(c));
    };
    switch (prim) {
    case 1: for (u32 i = 0; i < n; i++) point(e, I(i)); e.d->stats[2] += n; break;
    case 2: for (u32 i = 0; i + 1 < n; i += 2) line(e, I(i), I(i + 1)); e.d->stats[1] += n / 2; break;
    case 3: for (u32 i = 0; i + 1 < n; i++) line(e, I(i), I(i + 1)); e.d->stats[1] += n - 1; break;
    case 4: e.out.reserve(n); for (u32 i = 0; i + 2 < n; i += 3) T(i, i + 1, i + 2); e.d->stats[0] += n / 3; break;
    case 5: for (u32 i = 0; i + 2 < n; i++) { if (i & 1) T(i, i + 2, i + 1); else T(i, i + 1, i + 2); } e.d->stats[0] += n > 2 ? n - 2 : 0; break;
    case 6:
        for (u32 i = 1; i + 1 < n; i++) {
            // Flat shading in a fan takes the colour of the second vertex.
            if (e.flat && fill != 1) T(i, i + 1, 0); else T(0, i, i + 1);
        }
        e.d->stats[0] += n > 2 ? n - 2 : 0; break;
    }
    if (prim <= 3 || fill == 1) e.D->k.cull = 1;
}

static void submit(Dev* d, Draw& D, Emit& e, u32 prim, const PV* v, u32 nv, const u16* idx, u32 n) {
    gpu::reserve(n * 6);
    e.st = gpu::state(D.f);
    e.out.clear();
    assemble(e, prim, v, nv, idx, n);
    if (e.out.empty()) return;
    memcpy(gpu::verts(D.k, int(e.out.size())), e.out.data(), e.out.size() * sizeof(gpu::Vtx));
    gpu_wrote(d->rt, D.have_z && (D.k.depth & 0x30) ? D.z : nullptr);
    if (d->rt == primary) surf_touch_primary(d->rt);
}


// W98_D3D_DUMP=<seconds> logs the draw calls of the first frame after that time.
bool dumping() {
    static const char* e = getenv("W98_D3D_DUMP");
    if (!e) return false;
    static u64 at = ~0ull;
    if (at == ~0ull && now_us() - 10000000 > u64(atof(e) * 1e6)) at = g_frames + 1;
    return g_frames == at;
}
static void dump(Dev* d, Draw& D, u32 prim, const Src& s, u32 nv, u32 n, const PV* v) {
    const u32* r = d->s.rs;
    char b[1024]; int o = snprintf(b, sizeof b, "draw p%u fvf=%x nv=%u n=%u z=%u/%u/%u bl=%u:%u,%u at=%u:%u,%u cull=%u sp=%u fog=%u:%u/%u %g-%g %g c=%x ck=%u tf=%x tb=%u L=%d",
        prim, s.fvf, nv, n, r[ZENABLE], r[ZWRITE], r[ZFUNC], r[ABLEND], r[SRCBLEND], r[DSTBLEND], r[ATEST], r[AFUNC], r[AREF], r[CULLMODE], r[SPECULAR],
        r[FOGENABLE], r[FOGTABLE], r[FOGVERT], F(r[FOGSTART]), F(r[FOGEND]), F(r[FOGDENS]), r[FOGCOLOR], r[CKEY], r[TFACTOR], r[TEXBLEND], d->legacy_blend);
    for (u32 i = 0; i < D.f.nst; i++) {
        auto& g = D.f.s[i]; Surf* t = d->s.tex[i];
        o += snprintf(b + o, sizeof b - o, " [%u %x %x/%u %x %x t%u %dx%d f%x/%d/%x/%x k%x]", g.cop, g.ca1, g.ca2, g.aop, g.aa1, g.aa2, t ? t->id : 0, t ? t->w : 0, t ? t->h : 0,
            t ? t->pfflags : 0, t ? t->bpp : 0, t ? t->gm : 0, t ? t->am : 0, t ? t->caps : 0);
    }
    logf("%s", b);
    logf("   v0 %g %g %g %g rhw=%g c=%08x s=%08x uv=%g %g fog=%g", v->c.x, v->c.y, v->c.z, v->c.w, v->rhw, v->col, v->spec, v->tc[0][0], v->tc[0][1], v->fog);
}

u32 draw(Dev* d, u32 prim, const Src& s, u32 nv, const u16* idx, u32 ni, u32 flags) {
    if (prim < 1 || prim > 6) return DDERR(736);
    u32 n = idx ? ni : nv;
    if (!nv || !n) return 0;
    if (d->ver < 7 && d->vp) vp_activate(d, d->vp);
    Draw D;
    if (!setup(d, D, s.rhw)) return 0;
    bool light = !s.rhw && (d->ver == 7 ? d->s.rs[LIGHTING] != 0 : d->ls[1] && s.nrm && !(flags & 0x10));
    Ctx c; ctx_init(c, d, s, light, D.ntc);
    static std::vector<PV> pv;
    static Emit e;
    u32 lo = 0, hi = nv - 1;
    if (idx) { lo = ~0u; hi = 0; for (u32 i = 0; i < ni; i++) { lo = std::min<u32>(lo, idx[i]); hi = std::max<u32>(hi, idx[i]); } }
    if (pv.size() < hi + 1) pv.resize(hi + 1);
    for (u32 i = lo; i <= hi; i++) vertex(c, i, pv[i]);
    d->stats[4] += hi - lo + 1;
    if (dumping()) dump(d, D, prim, s, nv, n, &pv[lo]);
    emit_init(e, d, &D, s.rhw);
    submit(d, D, e, prim, pv.data(), hi + 1, idx, n);
    return 0;
}

// Execute-buffer vertices: clip space, or screen space when flagged by the caller.
void draw_pv(Dev* d, u32 prim, const PV* v, u32 nv, const u16* idx, u32 ni, bool rhw) {
    if (!nv || !ni) return;
    Draw D;
    if (!setup(d, D, rhw)) return;
    if (dumping()) { Src s; s.fvf = rhw ? 0x1c4 : 0x1e2; dump(d, D, prim, s, nv, ni, &v[idx ? idx[0] : 0]); }
    static Emit e;
    emit_init(e, d, &D, rhw);
    e.nclip = 0;
    submit(d, D, e, prim, v, nv, idx, ni);
}

void clear(Dev* d, const Viewport& vp, u32 n, u32 rects, u32 flags, u32 color, float z, u32 stencil) {
    if (dumping()) logf("clear n=%u fl=%u c=%08x z=%g vp=%u,%u,%u,%u", n, flags, color, z, vp.x, vp.y, vp.w, vp.h);
    Surf* zs = surf_zbuf(d->rt); bool hz;
    if (!gpu_begin(d->rt, zs, hz)) return;
    if (!hz) flags &= 1;
    if (!has_alpha(d->rt)) color |= 0xff000000;
    Rc v{int(vp.x), int(vp.y), int(vp.x + vp.w), int(vp.y + vp.h)};
    v = {std::max(v.l, 0), std::max(v.t, 0), std::min(v.r, d->rt->w), std::min(v.b, d->rt->h)};
    auto one = [&](Rc r) {
        r = {std::max(r.l, v.l), std::max(r.t, v.t), std::min(r.r, v.r), std::min(r.b, v.b)};
        if (r.w() > 0 && r.h() > 0) gpu::clear(r.l, r.t, r.w(), r.h(), flags & 7, color, z, stencil);
    };
    if (!n || !rects) one(v);
    else for (u32 i = 0; i < n; i++) one(rd<Rc>(rects + 16 * i));
    gpu_wrote(flags & 1 ? d->rt : nullptr, flags & 6 ? zs : nullptr);
    if (d->rt == primary) surf_touch_primary(d->rt);
}

void process_vb(Dev* d, VBuf* dst, u32 di, u32 n, const Src& s, u32 si, u32 op, u32 flags) {
    if (d->ver < 7 && d->vp) vp_activate(d, d->vp);
    bool light = (op & 0x400) && (d->ver == 7 ? d->s.rs[LIGHTING] != 0 : d->ls[1] && s.nrm);
    Ctx c; ctx_init(c, d, s, light, 0);
    c.nclip = 0; c.tmode = 0;
    if (d->s.rs[FOGVERT]) {
        c.vmode = d->s.rs[FOGVERT]; c.range = d->s.rs[RANGEFOG];
        if (d->ver < 7) memcpy(c.vf, d->lfog, 12);
        else { c.vf[0] = F(d->s.rs[FOGSTART]); c.vf[1] = F(d->s.rs[FOGEND]); c.vf[2] = F(d->s.rs[FOGDENS]); }
    }
    u32 f = dst->fvf;
    int ntc = std::min<int>(f >> 8 & 15, 8);
    for (u32 i = 0; i < n && di + i < dst->n; i++) {
        PV v; vertex(c, si + i, v);
        u8* o = MEM + dst->mem + (di + i) * dst->stride;
        float sc[4]; to_screen(d, v, sc);
        memcpy(o, sc, 16); o += pos_floats(f) * 4;
        if (f & 0x10) o += 12;
        if (f & 0x20) o += 4;
        bool copy = !(flags & 1);
        if (f & 0x40) { if (light || (copy && s.dif)) memcpy(o, &v.col, 4); o += 4; }
        if (f & 0x80) {
            u32 sp = v.spec;
            if (c.vmode) sp = (sp & 0xffffff) | c8(v.fog) << 24;
            if (light || c.vmode || (copy && s.spc)) memcpy(o, &sp, 4);
            o += 4;
        }
        for (int k = 0; k < ntc; k++) {
            int dim = tdim(f, k);
            if (copy && k < s.ntc && s.tc[k]) memcpy(o, s.tc[k] + size_t(si + i) * s.ts[k], 4 * std::min(dim, s.tdim[k]));
            o += dim * 4;
        }
    }
}

}  // namespace d3d
