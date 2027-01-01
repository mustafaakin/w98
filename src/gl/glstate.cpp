// OpenGL state, matrices, lighting, queries and display lists.
#include "glint.h"

using namespace ogl;

namespace ogl {

Mat inverse(const Mat& a) {
    const float* m = a.m; Mat r; float* o = r.m;
    o[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
    o[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
    o[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
    o[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
    o[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
    o[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
    o[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
    o[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
    o[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
    o[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
    o[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
    o[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
    o[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
    o[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
    o[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
    o[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
    float d = m[0] * o[0] + m[1] * o[4] + m[2] * o[8] + m[3] * o[12];
    if (d == 0 || !std::isfinite(d)) return Mat{};
    for (float& v : r.m) v /= d;
    return r;
}
static Stack& cur_stack() { return C->s.mmode == GL_PROJECTION ? C->pr : C->s.mmode == GL_TEXTURE ? C->tm[C->s.unit] : C->mv; }
Mat& cur_mat() { return cur_stack().top(); }
void mat_mul(const Mat& b) {
    Mat& a = cur_mat(); Mat r;
    for (int c = 0; c < 4; c++) for (int i = 0; i < 4; i++)
        r.m[c * 4 + i] = a.m[i] * b.m[c * 4] + a.m[4 + i] * b.m[c * 4 + 1] + a.m[8 + i] * b.m[c * 4 + 2] + a.m[12 + i] * b.m[c * 4 + 3];
    a = r; mdirty();
}

static bool* cap(u32 c) {
    State& s = C->s; Unit& u = s.u[s.unit]; Client& k = C->c;
    if (c >= GL_LIGHT0 && c < GL_LIGHT0 + NLIGHT) return &s.light[c - GL_LIGHT0].on;
    if (c >= GL_CLIP_PLANE0 && c < GL_CLIP_PLANE0 + NCLIP) return &s.clipon[c - GL_CLIP_PLANE0];
    switch (c) {
    case GL_BLEND: return &s.blend;
    case GL_ALPHA_TEST: return &s.atest;
    case GL_DEPTH_TEST: return &s.dtest;
    case GL_STENCIL_TEST: return &s.stest;
    case GL_SCISSOR_TEST: return &s.scissor;
    case GL_CULL_FACE: return &s.cull;
    case GL_FOG: return &s.fog;
    case GL_DITHER: return &s.dither;
    case GL_COLOR_LOGIC_OP: case GL_INDEX_LOGIC_OP: return &s.logic;
    case GL_POLYGON_OFFSET_FILL: return &s.poff;
    case GL_POLYGON_OFFSET_LINE: return &s.poff_l;
    case GL_POLYGON_OFFSET_POINT: return &s.poff_p;
    case GL_COLOR_SUM: return &s.csum;
    case GL_SHARED_TEXTURE_PALETTE_EXT: return &s.sharedpal;
    case GL_POINT_SMOOTH: return &s.smooth[0];
    case GL_LINE_SMOOTH: return &s.smooth[1];
    case GL_POLYGON_SMOOTH: return &s.smooth[2];
    case GL_LINE_STIPPLE: return &s.stipple[0];
    case GL_POLYGON_STIPPLE: return &s.stipple[1];
    case GL_NORMALIZE: return &s.normalize;
    case GL_RESCALE_NORMAL: return &s.rescale;
    case GL_LIGHTING: return &s.lighting;
    case GL_COLOR_MATERIAL: return &s.cmat;
    case GL_TEXTURE_1D: return &u.t1;
    case GL_TEXTURE_2D: return &u.t2;
    case GL_TEXTURE_GEN_S: case GL_TEXTURE_GEN_T: case GL_TEXTURE_GEN_R: case GL_TEXTURE_GEN_Q: return &u.gen[c - GL_TEXTURE_GEN_S];
    case GL_VERTEX_ARRAY: return &k.va.on;
    case GL_NORMAL_ARRAY: return &k.na.on;
    case GL_COLOR_ARRAY: return &k.ca.on;
    case GL_TEXTURE_COORD_ARRAY: return &k.ta[k.unit].on;
    case GL_SECONDARY_COLOR_ARRAY: return &k.sa.on;
    case GL_FOG_COORD_ARRAY: return &k.fa.on;
    }
    return nullptr;
}
void set_cap(u32 c, bool on) {
    bool* b = cap(c);
    if (!b) { C->caps[c] = on; return; }
    if (*b == on) return;
    *b = on; dirty();
    if (c == GL_COLOR_MATERIAL && on) track_color();
}
bool get_cap(u32 c) {
    if (bool* b = cap(c)) return *b;
    auto i = C->caps.find(c); return i != C->caps.end() && i->second;
}
void track_color() {
    State& s = C->s;
    for (int i = 0; i < 2; i++) {
        if ((i == 0 && s.cmface == GL_BACK) || (i == 1 && s.cmface == GL_FRONT)) continue;
        Material& m = s.mat[i];
        switch (s.cmmode) {
        case GL_AMBIENT: m.amb = s.color; break;
        case GL_DIFFUSE: m.dif = s.color; break;
        case GL_SPECULAR: m.spec = s.color; break;
        case GL_EMISSION: m.emi = s.color; break;
        default: m.amb = m.dif = s.color;
        }
    }
}

}  // namespace ogl

// A state setter with up to four decoded arguments, recordable in display lists.
#define SET1(name, T, get, ...) GLF(name, 1) { T x = get; op([=] { [[maybe_unused]] State& s = C->s; __VA_ARGS__; dirty(); }); return 0; }
#define SET2(name, T, g0, g1, ...) GLF(name, 2) { T x = g0, y = g1; op([=] { [[maybe_unused]] State& s = C->s; __VA_ARGS__; dirty(); }); return 0; }
#define SET3(name, T, g0, g1, g2, ...) GLF(name, 3) { T x = g0, y = g1, z = g2; op([=] { [[maybe_unused]] State& s = C->s; __VA_ARGS__; dirty(); }); return 0; }
#define SET4(name, T, g0, g1, g2, g3, ...) GLF(name, 4) { T x = g0, y = g1, z = g2, w = g3; op([=] { [[maybe_unused]] State& s = C->s; __VA_ARGS__; dirty(); }); return 0; }

GLF(glEnable, 1) { u32 c = a[0]; op([=] { set_cap(c, true); }); return 0; }
GLF(glDisable, 1) { u32 c = a[0]; op([=] { set_cap(c, false); }); return 0; }
GLF(glIsEnabled, 1) { return get_cap(a[0]); }
GLF(glGetError, 0) { u32 e = C->err; C->err = 0; return e; }
GLF(glClear, 1) { u32 m = a[0]; op([=] { clear(m); }); return 0; }
SET4(glClearColor, float, a.f(0), a.f(1), a.f(2), a.f(3), s.cclear = {sat(x), sat(y), sat(z), sat(w)})
GLF(glClearDepth, 2) { float d = sat(dbl(a, 0)); op([=] { C->s.dclear = d; }); return 0; }
SET1(glClearStencil, u32, a[0], s.sclear = x)
SET4(glColorMask, bool, a[0] & 255, a[1] & 255, a[2] & 255, a[3] & 255, s.cmask = x | y << 1 | z << 2 | w << 3)
SET1(glDepthMask, bool, a[0] & 255, s.dmask = x)
SET1(glDepthFunc, u32, a[0], s.dfunc = x)
GLF(glDepthRange, 4) { float n = sat(dbl(a, 0)), f = sat(dbl(a, 2)); op([=] { C->s.dn = n; C->s.df = f; dirty(); }); return 0; }
SET2(glBlendFunc, u32, a[0], a[1], s.bsrc = s.absrc = x; s.bdst = s.abdst = y)
GLX(glBlendFuncSeparate, 4) { u32 x = a[0], y = a[1], z = a[2], w = a[3]; op([=] { State& s = C->s; s.bsrc = x; s.bdst = y; s.absrc = z; s.abdst = w; dirty(); }); return 0; }
GLX(glBlendEquation, 1) { u32 x = a[0]; op([=] { C->s.beq = x; dirty(); }); return 0; }
GLX(glBlendColor, 4) { V4 c{a.f(0), a.f(1), a.f(2), a.f(3)}; op([=] { C->s.bcol = c; dirty(); }); return 0; }
GLF(glAlphaFunc, 2) { u32 f = a[0]; float r = sat(a.f(1)); op([=] { C->s.afunc = f; C->s.aref = r; dirty(); }); return 0; }
SET3(glStencilFunc, u32, a[0], a[1], a[2], s.sfunc = x; s.sref = std::clamp(s32(y), 0, 255); s.smask = z)
SET3(glStencilOp, u32, a[0], a[1], a[2], s.sfail = x; s.szfail = y; s.szpass = z)
SET1(glStencilMask, u32, a[0], s.swmask = x)
SET4(glViewport, int, a.i(0), a.i(1), a.i(2), a.i(3), s.vp[0] = x; s.vp[1] = y; s.vp[2] = std::max(z, 0); s.vp[3] = std::max(w, 0);
     if (x == 0 && y == 0) fit_framebuffer(z, w))
SET4(glScissor, int, a.i(0), a.i(1), a.i(2), a.i(3), s.sc[0] = x; s.sc[1] = y; s.sc[2] = std::max(z, 0); s.sc[3] = std::max(w, 0))
SET1(glCullFace, u32, a[0], s.cullf = x)
SET1(glFrontFace, u32, a[0], s.front = x)
SET1(glShadeModel, u32, a[0], s.shade = x)
SET2(glPolygonMode, u32, a[0], a[1], if (x != GL_BACK) s.pmode[0] = y; if (x != GL_FRONT) s.pmode[1] = y)
SET2(glPolygonOffset, float, a.f(0), a.f(1), s.pfactor = x; s.punits = y)
SET1(glPointSize, float, a.f(0), s.psize = x)
SET1(glLineWidth, float, a.f(0), s.lwidth = x)
SET1(glLogicOp, u32, a[0], s.logicop = x)
SET1(glDrawBuffer, u32, a[0], s.drawbuf = x)
SET1(glReadBuffer, u32, a[0], s.readbuf = x)
SET2(glColorMaterial, u32, a[0], a[1], s.cmface = x; s.cmmode = y; if (s.cmat) track_color())
SET1(glListBase, u32, a[0], s.listbase = x)
SET1(glMatrixMode, u32, a[0], s.mmode = x)
GLF(glHint, 2) { return 0; }
GLF(glLineStipple, 2) { return 0; }
GLF(glPolygonStipple, 1) { return 0; }
GLF(glGetPolygonStipple, 1) { if (gok(a[0])) memset(gptr(a[0]), 255, 128); return 0; }
GLF(glEdgeFlag, 1) { return 0; }
GLF(glEdgeFlagv, 1) { return 0; }
GLF(glRenderMode, 1) { return 0; }

// ---- matrices ----
namespace {
template <class X> Mat ldmat(u32 p, bool tr = false) {
    Mat m;
    if (gok(p)) for (int i = 0; i < 16; i++) m.m[tr ? (i & 3) * 4 + (i >> 2) : i] = float(rd<X>(p + i * sizeof(X)));
    return m;
}
void load(Mat m) { op([=] { cur_mat() = m; mdirty(); }); }
void mult(Mat m) { op([=] { mat_mul(m); }); }
void translate(float x, float y, float z) { Mat m; m.m[12] = x; m.m[13] = y; m.m[14] = z; mult(m); }
void scale(float x, float y, float z) { Mat m; m.m[0] = x; m.m[5] = y; m.m[10] = z; mult(m); }
void rotate(float deg, float x, float y, float z) {
    V4 v = norm3({x, y, z, 0}); x = v.x; y = v.y; z = v.z;
    float r = deg * float(M_PI) / 180, c = cosf(r), s = sinf(r), t = 1 - c;
    Mat m;
    m.m[0] = x * x * t + c; m.m[4] = x * y * t - z * s; m.m[8] = x * z * t + y * s;
    m.m[1] = y * x * t + z * s; m.m[5] = y * y * t + c; m.m[9] = y * z * t - x * s;
    m.m[2] = x * z * t - y * s; m.m[6] = y * z * t + x * s; m.m[10] = z * z * t + c;
    mult(m);
}
}
GLF(glLoadIdentity, 0) { load(Mat{}); return 0; }
GLF(glLoadMatrixf, 1) { load(ldmat<float>(a[0])); return 0; }
GLF(glLoadMatrixd, 1) { load(ldmat<double>(a[0])); return 0; }
GLF(glMultMatrixf, 1) { mult(ldmat<float>(a[0])); return 0; }
GLF(glMultMatrixd, 1) { mult(ldmat<double>(a[0])); return 0; }
GLX(glLoadTransposeMatrixf, 1) { load(ldmat<float>(a[0], true)); return 0; }
GLX(glLoadTransposeMatrixd, 1) { load(ldmat<double>(a[0], true)); return 0; }
GLX(glMultTransposeMatrixf, 1) { mult(ldmat<float>(a[0], true)); return 0; }
GLX(glMultTransposeMatrixd, 1) { mult(ldmat<double>(a[0], true)); return 0; }
GLF(glTranslatef, 3) { translate(a.f(0), a.f(1), a.f(2)); return 0; }
GLF(glTranslated, 6) { translate(dbl(a, 0), dbl(a, 2), dbl(a, 4)); return 0; }
GLF(glScalef, 3) { scale(a.f(0), a.f(1), a.f(2)); return 0; }
GLF(glScaled, 6) { scale(dbl(a, 0), dbl(a, 2), dbl(a, 4)); return 0; }
GLF(glRotatef, 4) { rotate(a.f(0), a.f(1), a.f(2), a.f(3)); return 0; }
GLF(glRotated, 8) { rotate(dbl(a, 0), dbl(a, 2), dbl(a, 4), dbl(a, 6)); return 0; }
GLF(glOrtho, 12) {
    double l = dbl(a, 0), r = dbl(a, 2), b = dbl(a, 4), t = dbl(a, 6), n = dbl(a, 8), f = dbl(a, 10);
    if (l == r || b == t || n == f) { err(GL_INVALID_VALUE); return 0; }
    Mat m;
    m.m[0] = 2 / (r - l); m.m[5] = 2 / (t - b); m.m[10] = -2 / (f - n);
    m.m[12] = -(r + l) / (r - l); m.m[13] = -(t + b) / (t - b); m.m[14] = -(f + n) / (f - n);
    mult(m); return 0;
}
GLF(glFrustum, 12) {
    double l = dbl(a, 0), r = dbl(a, 2), b = dbl(a, 4), t = dbl(a, 6), n = dbl(a, 8), f = dbl(a, 10);
    if (n <= 0 || f <= 0 || l == r || b == t || n == f) { err(GL_INVALID_VALUE); return 0; }
    Mat m;
    m.m[0] = 2 * n / (r - l); m.m[5] = 2 * n / (t - b); m.m[8] = (r + l) / (r - l); m.m[9] = (t + b) / (t - b);
    m.m[10] = -(f + n) / (f - n); m.m[11] = -1; m.m[14] = -2 * f * n / (f - n); m.m[15] = 0;
    mult(m); return 0;
}
GLF(glPushMatrix, 0) {
    op([] { Stack& s = cur_stack(); if (s.v.size() >= s.max) err(GL_STACK_OVERFLOW); else { Mat m = s.top(); s.v.push_back(m); } });
    return 0;
}
GLF(glPopMatrix, 0) {
    op([] { Stack& s = cur_stack(); if (s.v.size() <= 1) err(GL_STACK_UNDERFLOW); else { s.v.pop_back(); mdirty(); } });
    return 0;
}
GLF(glClipPlane, 2) {
    u32 i = a[0] - GL_CLIP_PLANE0;
    if (i >= NCLIP || !gok(a[1])) { err(GL_INVALID_ENUM); return 0; }
    V4 v; for (int k = 0; k < 4; k++) v[k] = rd<double>(a[1] + 8 * k);
    op([=] {
        Mat m = inverse(C->mv.top());
        for (int k = 0; k < 4; k++) C->s.clip[i][k] = dot4(v, {m.m[4 * k], m.m[4 * k + 1], m.m[4 * k + 2], m.m[4 * k + 3]});
    });
    return 0;
}
GLF(glGetClipPlane, 2) {
    u32 i = a[0] - GL_CLIP_PLANE0;
    if (i < NCLIP && gok(a[1])) for (int k = 0; k < 4; k++) wr<double>(a[1] + 8 * k, C->s.clip[i][k]);
    return 0;
}

// ---- fog and lighting ----
namespace {
V4 vf(u32 p, int n) { V4 v; if (gok(p)) memcpy(&v, gptr(p), 4 * n); return v; }
V4 vi(u32 p, int n, bool norm) { V4 v; if (gok(p)) for (int i = 0; i < n; i++) { s32 x = r32(p + 4 * i); v[i] = norm ? nrm(x) : float(x); } return v; }
void of(u32 p, const float* v, int n) { if (gok(p)) memcpy(gptr(p), v, 4 * n); }
void oi(u32 p, const float* v, int n, bool norm) { if (gok(p)) for (int i = 0; i < n; i++) w32(p + 4 * i, norm ? to_int(v[i]) : s32(lroundf(v[i]))); }

void fog(u32 p, V4 v) {
    op([=] {
        State& s = C->s;
        switch (p) {
        case GL_FOG_MODE: s.fogmode = u32(v.x); break;
        case GL_FOG_DENSITY: s.fdens = v.x; break;
        case GL_FOG_START: s.fstart = v.x; break;
        case GL_FOG_END: s.fend = v.x; break;
        case GL_FOG_COLOR: s.fogcol = v; break;
        case GL_FOG_COORD_SRC: s.fogsrc = u32(v.x); break;
        }
        dirty();
    });
}
int lcount(u32 p) { return p == GL_SPOT_DIRECTION ? 3 : p >= GL_AMBIENT && p <= GL_POSITION ? 4 : 1; }
bool lcol(u32 p) { return p >= GL_AMBIENT && p <= GL_SPECULAR; }
void lightp(u32 id, u32 p, V4 v) {
    u32 i = id - GL_LIGHT0;
    if (i >= NLIGHT) { err(GL_INVALID_ENUM); return; }
    op([=] {
        Light& l = C->s.light[i];
        switch (p) {
        case GL_AMBIENT: l.amb = v; break;
        case GL_DIFFUSE: l.dif = v; break;
        case GL_SPECULAR: l.spec = v; break;
        case GL_POSITION: l.pos = xf(C->mv.top(), v); break;
        case GL_SPOT_DIRECTION: l.dir = xf(C->mv.top(), {v.x, v.y, v.z, 0}); break;
        case GL_SPOT_EXPONENT: l.sexp = v.x; break;
        case GL_SPOT_CUTOFF: l.cut = v.x; break;
        case GL_CONSTANT_ATTENUATION: case GL_LINEAR_ATTENUATION: case GL_QUADRATIC_ATTENUATION: l.att[p - GL_CONSTANT_ATTENUATION] = v.x; break;
        }
    });
}
int getlight(u32 id, u32 p, float* o) {
    u32 i = id - GL_LIGHT0;
    if (i >= NLIGHT) return 0;
    Light& l = C->s.light[i];
    switch (p) {
    case GL_AMBIENT: memcpy(o, &l.amb, 16); return 4;
    case GL_DIFFUSE: memcpy(o, &l.dif, 16); return 4;
    case GL_SPECULAR: memcpy(o, &l.spec, 16); return 4;
    case GL_POSITION: memcpy(o, &l.pos, 16); return 4;
    case GL_SPOT_DIRECTION: memcpy(o, &l.dir, 12); return 3;
    case GL_SPOT_EXPONENT: *o = l.sexp; return 1;
    case GL_SPOT_CUTOFF: *o = l.cut; return 1;
    case GL_CONSTANT_ATTENUATION: case GL_LINEAR_ATTENUATION: case GL_QUADRATIC_ATTENUATION: *o = l.att[p - GL_CONSTANT_ATTENUATION]; return 1;
    }
    return 0;
}
bool mcol(u32 p) { return (p >= GL_AMBIENT && p <= GL_SPECULAR) || p == GL_EMISSION || p == GL_AMBIENT_AND_DIFFUSE; }
void matp(u32 face, u32 p, V4 v) {
    op([=] {
        for (int i = 0; i < 2; i++) {
            if ((i == 0 && face == GL_BACK) || (i == 1 && face == GL_FRONT)) continue;
            Material& m = C->s.mat[i];
            switch (p) {
            case GL_AMBIENT: m.amb = v; break;
            case GL_DIFFUSE: m.dif = v; break;
            case GL_SPECULAR: m.spec = v; break;
            case GL_EMISSION: m.emi = v; break;
            case GL_SHININESS: m.shin = v.x; break;
            case GL_AMBIENT_AND_DIFFUSE: m.amb = m.dif = v; break;
            }
        }
    });
}
int getmat(u32 face, u32 p, float* o) {
    Material& m = C->s.mat[face == GL_BACK];
    switch (p) {
    case GL_AMBIENT: memcpy(o, &m.amb, 16); return 4;
    case GL_DIFFUSE: memcpy(o, &m.dif, 16); return 4;
    case GL_SPECULAR: memcpy(o, &m.spec, 16); return 4;
    case GL_EMISSION: memcpy(o, &m.emi, 16); return 4;
    case GL_SHININESS: *o = m.shin; return 1;
    case GL_COLOR_INDEXES: o[0] = 0; o[1] = o[2] = 1; return 3;
    }
    return 0;
}
void lmodel(u32 p, V4 v) {
    op([=] {
        State& s = C->s;
        switch (p) {
        case GL_LIGHT_MODEL_AMBIENT: s.lamb = v; break;
        case GL_LIGHT_MODEL_LOCAL_VIEWER: s.lviewer = v.x != 0; break;
        case GL_LIGHT_MODEL_TWO_SIDE: s.twoside = v.x != 0; break;
        case GL_LIGHT_MODEL_COLOR_CONTROL: s.sepspec = u32(v.x) == GL_SEPARATE_SPECULAR_COLOR; break;
        }
        dirty();
    });
}
}
GLF(glFogf, 2) { fog(a[0], {a.f(1)}); return 0; }
GLF(glFogi, 2) { fog(a[0], {float(a.i(1))}); return 0; }
GLF(glFogfv, 2) { fog(a[0], vf(a[1], a[0] == GL_FOG_COLOR ? 4 : 1)); return 0; }
GLF(glFogiv, 2) { bool c = a[0] == GL_FOG_COLOR; fog(a[0], vi(a[1], c ? 4 : 1, c)); return 0; }
GLF(glLightf, 3) { lightp(a[0], a[1], {a.f(2)}); return 0; }
GLF(glLighti, 3) { lightp(a[0], a[1], {float(a.i(2))}); return 0; }
GLF(glLightfv, 3) { lightp(a[0], a[1], vf(a[2], lcount(a[1]))); return 0; }
GLF(glLightiv, 3) { lightp(a[0], a[1], vi(a[2], lcount(a[1]), lcol(a[1]))); return 0; }
GLF(glGetLightfv, 3) { float v[4]; of(a[2], v, getlight(a[0], a[1], v)); return 0; }
GLF(glGetLightiv, 3) { float v[4]; oi(a[2], v, getlight(a[0], a[1], v), lcol(a[1])); return 0; }
GLF(glMaterialf, 3) { matp(a[0], a[1], {a.f(2)}); return 0; }
GLF(glMateriali, 3) { matp(a[0], a[1], {float(a.i(2))}); return 0; }
GLF(glMaterialfv, 3) { matp(a[0], a[1], vf(a[2], mcol(a[1]) ? 4 : 1)); return 0; }
GLF(glMaterialiv, 3) { matp(a[0], a[1], vi(a[2], mcol(a[1]) ? 4 : 1, mcol(a[1]))); return 0; }
GLF(glGetMaterialfv, 3) { float v[4]; of(a[2], v, getmat(a[0], a[1], v)); return 0; }
GLF(glGetMaterialiv, 3) { float v[4]; oi(a[2], v, getmat(a[0], a[1], v), mcol(a[1])); return 0; }
GLF(glLightModelf, 2) { lmodel(a[0], {a.f(1)}); return 0; }
GLF(glLightModeli, 2) { lmodel(a[0], {float(a.i(1))}); return 0; }
GLF(glLightModelfv, 2) { lmodel(a[0], vf(a[1], a[0] == GL_LIGHT_MODEL_AMBIENT ? 4 : 1)); return 0; }
GLF(glLightModeliv, 2) { bool c = a[0] == GL_LIGHT_MODEL_AMBIENT; lmodel(a[0], vi(a[1], c ? 4 : 1, c)); return 0; }

// ---- attribute stacks ----
GLF(glPushAttrib, 1) {
    u32 m = a[0];
    op([=] { if (C->astack.size() >= 16) err(GL_STACK_OVERFLOW); else C->astack.push_back({m, C->s}); });
    return 0;
}
GLF(glPopAttrib, 0) {
    op([] {
        if (C->astack.empty()) { err(GL_STACK_UNDERFLOW); return; }
        u32 m = C->astack.back().mask; const State& o = C->astack.back().s; State& s = C->s;
#define R(...) __VA_ARGS__
#define CP(f) s.f = o.f
#define CA(f) memcpy(s.f, o.f, sizeof s.f)
        if (m & GL_CURRENT_BIT) { CP(color); CP(spec); CP(normal); CA(tc); CP(fogc); CP(rpos); CP(rcol); CP(rvalid); }
        if (m & GL_POINT_BIT) { CP(psize); CP(smooth[0]); }
        if (m & GL_LINE_BIT) { CP(lwidth); CP(smooth[1]); CP(stipple[0]); }
        if (m & GL_POLYGON_BIT) { CP(cull); CP(cullf); CP(front); CA(pmode); CP(poff); CP(poff_l); CP(poff_p); CP(pfactor); CP(punits); CP(smooth[2]); CP(stipple[1]); }
        if (m & GL_PIXEL_MODE_BIT) { CA(zoom); CP(readbuf); }
        if (m & GL_LIGHTING_BIT) { CP(lighting); CP(cmat); CP(lviewer); CP(twoside); CP(sepspec); CP(cmface); CP(cmmode); CP(lamb); CP(shade);
            for (int i = 0; i < NLIGHT; i++) CP(light[i]); CP(mat[0]); CP(mat[1]); }
        if (m & GL_FOG_BIT) { CP(fog); CP(fogmode); CP(fogsrc); CP(fdens); CP(fstart); CP(fend); CP(fogcol); CP(csum); }
        if (m & GL_DEPTH_BUFFER_BIT) { CP(dtest); CP(dfunc); CP(dmask); CP(dclear); }
        if (m & GL_STENCIL_BUFFER_BIT) { CP(stest); CP(sfunc); CP(sref); CP(smask); CP(swmask); CP(sfail); CP(szfail); CP(szpass); CP(sclear); }
        if (m & GL_VIEWPORT_BIT) { CA(vp); CP(dn); CP(df); }
        if (m & GL_TRANSFORM_BIT) { CP(mmode); CP(normalize); CP(rescale); CA(clipon); CA(clip); }
        if (m & GL_ENABLE_BIT) {
            CP(blend); CP(atest); CP(dtest); CP(stest); CP(scissor); CP(cull); CP(fog); CP(dither); CP(logic); CP(poff); CP(poff_l); CP(poff_p);
            CP(csum); CP(sharedpal); CA(smooth); CA(stipple); CP(normalize); CP(rescale); CA(clipon); CP(lighting); CP(cmat);
            for (int i = 0; i < NLIGHT; i++) CP(light[i].on);
            for (int i = 0; i < NUNIT; i++) { CP(u[i].t1); CP(u[i].t2); CA(u[i].gen); }
        }
        if (m & GL_COLOR_BUFFER_BIT) { CP(atest); CP(afunc); CP(aref); CP(blend); CP(bsrc); CP(bdst); CP(absrc); CP(abdst); CP(beq); CP(bcol);
            CP(dither); CP(drawbuf); CP(logic); CP(logicop); CP(cclear); CP(cmask); }
        if (m & GL_TEXTURE_BIT) { CP(unit); CP(sharedpal); for (int i = 0; i < NUNIT; i++) CP(u[i]); }
        if (m & GL_SCISSOR_BIT) { CP(scissor); CA(sc); }
        if (m & GL_LIST_BIT) CP(listbase);
#undef R
#undef CP
#undef CA
        C->astack.pop_back();
        dirty();
    });
    return 0;
}
GLF(glPushClientAttrib, 1) { if (C->cstack.size() >= 16) err(GL_STACK_OVERFLOW); else C->cstack.push_back({a[0], C->c}); return 0; }
GLF(glPopClientAttrib, 0) {
    if (C->cstack.empty()) { err(GL_STACK_UNDERFLOW); return 0; }
    SavedC o = C->cstack.back(); C->cstack.pop_back();
    Client k = o.mask & 2 ? o.c : C->c;
    const Client& p = o.mask & 1 ? o.c : C->c;
    k.pack = p.pack; k.unpack = p.unpack;
    C->c = k;
    return 0;
}

// ---- display lists ----
namespace {
void call_list(u32 id) {
    auto i = C->sh->lists.find(id);
    if (i == C->sh->lists.end() || !i->second || C->depth >= 64) return;
    std::shared_ptr<List> l = i->second;
    u32 comp = C->compiling; bool ex = C->exec;
    C->compiling = 0; C->exec = true; C->depth++;
    for (auto& f : l->ops) f();
    C->depth--; C->compiling = comp; C->exec = ex;
}
}
GLF(glGenLists, 1) {
    int n = a.i(0);
    if (n <= 0) return 0;
    auto& L = C->sh->lists;
    u32 base = 1, run = 0;
    for (u32 i = 1;; i++) {
        if (L.count(i)) { base = i + 1; run = 0; continue; }
        if (++run == u32(n)) break;
    }
    for (int i = 0; i < n; i++) L[base + i] = std::make_shared<List>();
    return base;
}
GLF(glDeleteLists, 2) { for (int i = 0; i < a.i(1); i++) C->sh->lists.erase(a[0] + i); return 0; }
GLF(glIsList, 1) { return C->sh->lists.count(a[0]) != 0; }
GLF(glNewList, 2) {
    if (!a[0]) { err(GL_INVALID_VALUE); return 0; }
    if (C->compiling) { err(GL_INVALID_OPERATION); return 0; }
    C->compiling = a[0]; C->exec = a[1] == GL_COMPILE_AND_EXECUTE; C->clist = std::make_shared<List>();
    return 0;
}
GLF(glEndList, 0) {
    if (!C->compiling) { err(GL_INVALID_OPERATION); return 0; }
    C->sh->lists[C->compiling] = C->clist;
    C->clist.reset(); C->compiling = 0; C->exec = true;
    return 0;
}
GLF(glCallList, 1) { u32 id = a[0]; op([=] { call_list(id); }); return 0; }
GLF(glCallLists, 3) {
    int n = a.i(0); u32 t = a[1], p = a[2];
    if (n <= 0 || n > (1 << 20) || !gok(p)) return 0;
    auto v = std::make_shared<std::vector<u32>>(n);
    for (int i = 0; i < n; i++) {
        u32 x = 0;
        switch (t) {
        case GL_BYTE: x = s8(r8(p + i)); break;
        case GL_UNSIGNED_BYTE: x = r8(p + i); break;
        case GL_SHORT: x = s16(r16(p + 2 * i)); break;
        case GL_UNSIGNED_SHORT: x = r16(p + 2 * i); break;
        case GL_INT: case GL_UNSIGNED_INT: x = r32(p + 4 * i); break;
        case GL_FLOAT: x = u32(rf(p + 4 * i)); break;
        case GL_2_BYTES: x = r8(p + 2 * i) << 8 | r8(p + 2 * i + 1); break;
        case GL_3_BYTES: x = r8(p + 3 * i) << 16 | r8(p + 3 * i + 1) << 8 | r8(p + 3 * i + 2); break;
        case GL_4_BYTES: x = __builtin_bswap32(r32(p + 4 * i)); break;
        }
        (*v)[i] = x;
    }
    op([=] { for (u32 x : *v) call_list(C->s.listbase + x); });
    return 0;
}

// ---- queries ----
namespace {
struct Q { double v[16]; int n = 0; bool norm = false; };
Q get(u32 p) {
    Q q; State& s = C->s; Client& c = C->c; Unit& u = s.u[s.unit];
    auto one = [&](double v, bool n = false) { q.v[0] = v; q.n = 1; q.norm = n; return q; };
    auto many = [&](std::initializer_list<double> l, bool n = false) { for (double v : l) q.v[q.n++] = v; q.norm = n; return q; };
    auto col = [&](V4 v) { return many({v.x, v.y, v.z, v.w}, true); };
    auto mat = [&](const Mat& m) { for (int i = 0; i < 16; i++) q.v[i] = m.m[i]; q.n = 16; return q; };
    auto box = [&](const int* b) { return many({double(b[0]), double(b[1]), double(b[2]), double(b[3])}); };
    switch (p) {
    case GL_CURRENT_COLOR: return col(s.color);
    case GL_CURRENT_SECONDARY_COLOR: return col(s.spec);
    case GL_CURRENT_NORMAL: return many({s.normal.x, s.normal.y, s.normal.z}, true);
    case GL_CURRENT_TEXTURE_COORDS: return many({s.tc[s.unit].x, s.tc[s.unit].y, s.tc[s.unit].z, s.tc[s.unit].w});
    case GL_CURRENT_RASTER_COLOR: return col(s.rcol);
    case GL_CURRENT_RASTER_POSITION: return many({s.rpos.x, s.rpos.y, s.rpos.z, s.rpos.w});
    case GL_CURRENT_RASTER_POSITION_VALID: return one(s.rvalid);
    case GL_CURRENT_FOG_COORD: return one(s.fogc);
    case GL_MODELVIEW_MATRIX: return mat(C->mv.top());
    case GL_PROJECTION_MATRIX: return mat(C->pr.top());
    case GL_TEXTURE_MATRIX: return mat(C->tm[s.unit].top());
    case GL_MODELVIEW_STACK_DEPTH: return one(C->mv.v.size());
    case GL_PROJECTION_STACK_DEPTH: return one(C->pr.v.size());
    case GL_TEXTURE_STACK_DEPTH: return one(C->tm[s.unit].v.size());
    case GL_MAX_MODELVIEW_STACK_DEPTH: return one(C->mv.max);
    case GL_MAX_PROJECTION_STACK_DEPTH: return one(C->pr.max);
    case GL_MAX_TEXTURE_STACK_DEPTH: return one(10);
    case GL_MATRIX_MODE: return one(s.mmode);
    case GL_ATTRIB_STACK_DEPTH: return one(C->astack.size());
    case GL_CLIENT_ATTRIB_STACK_DEPTH: return one(C->cstack.size());
    case GL_MAX_ATTRIB_STACK_DEPTH: case GL_MAX_CLIENT_ATTRIB_STACK_DEPTH: return one(16);
    case GL_MAX_LIST_NESTING: case GL_MAX_NAME_STACK_DEPTH: return one(64);
    case GL_MAX_EVAL_ORDER: return one(8);
    case GL_MAX_LIGHTS: return one(NLIGHT);
    case GL_MAX_CLIP_PLANES: return one(NCLIP);
    case GL_MAX_TEXTURE_SIZE: return one(MAXTEX);
    case GL_MAX_PIXEL_MAP_TABLE: return one(256);
    case GL_MAX_VIEWPORT_DIMS: return many({4096, 4096});
    case GL_MAX_TEXTURE_UNITS: return one(NUNIT);
    case GL_MAX_ELEMENTS_VERTICES: case GL_MAX_ELEMENTS_INDICES: return one(65536);
    case GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT: return one(16);
    case GL_MAX_TEXTURE_LOD_BIAS: return one(8);
    case GL_NUM_COMPRESSED_TEXTURE_FORMATS: return one(4);
    case GL_COMPRESSED_TEXTURE_FORMATS: return many({GL_COMPRESSED_RGB_S3TC_DXT1_EXT, GL_COMPRESSED_RGBA_S3TC_DXT1_EXT, GL_COMPRESSED_RGBA_S3TC_DXT3_EXT, GL_COMPRESSED_RGBA_S3TC_DXT5_EXT});
    case GL_ARRAY_ELEMENT_LOCK_FIRST_EXT: return one(c.lock0);
    case GL_ARRAY_ELEMENT_LOCK_COUNT_EXT: return one(c.lockn);
    case GL_SUBPIXEL_BITS: return one(4);
    case GL_RED_BITS: case GL_GREEN_BITS: case GL_BLUE_BITS: case GL_ALPHA_BITS: case GL_STENCIL_BITS: return one(8);
    case GL_DEPTH_BITS: return one(24);
    case GL_INDEX_BITS: case GL_AUX_BUFFERS: case GL_ACCUM_RED_BITS: case GL_ACCUM_GREEN_BITS: case GL_ACCUM_BLUE_BITS: case GL_ACCUM_ALPHA_BITS: return one(0);
    case GL_RGBA_MODE: case GL_DOUBLEBUFFER: return one(1);
    case GL_INDEX_MODE: case GL_STEREO: return one(0);
    case GL_VIEWPORT: return box(s.vp);
    case GL_SCISSOR_BOX: return box(s.sc);
    case GL_DEPTH_RANGE: return many({s.dn, s.df}, true);
    case GL_DEPTH_FUNC: return one(s.dfunc);
    case GL_DEPTH_WRITEMASK: return one(s.dmask);
    case GL_DEPTH_CLEAR_VALUE: return one(s.dclear, true);
    case GL_COLOR_CLEAR_VALUE: return col(s.cclear);
    case GL_COLOR_WRITEMASK: return many({double(s.cmask & 1), double(s.cmask >> 1 & 1), double(s.cmask >> 2 & 1), double(s.cmask >> 3 & 1)});
    case GL_BLEND_SRC: case GL_BLEND_SRC_RGB: return one(s.bsrc);
    case GL_BLEND_DST: case GL_BLEND_DST_RGB: return one(s.bdst);
    case GL_BLEND_SRC_ALPHA: return one(s.absrc);
    case GL_BLEND_DST_ALPHA: return one(s.abdst);
    case GL_BLEND_EQUATION: return one(s.beq);
    case GL_BLEND_COLOR: return col(s.bcol);
    case GL_ALPHA_TEST_FUNC: return one(s.afunc);
    case GL_ALPHA_TEST_REF: return one(s.aref, true);
    case GL_STENCIL_FUNC: return one(s.sfunc);
    case GL_STENCIL_REF: return one(s.sref);
    case GL_STENCIL_VALUE_MASK: return one(s.smask);
    case GL_STENCIL_WRITEMASK: return one(s.swmask);
    case GL_STENCIL_FAIL: return one(s.sfail);
    case GL_STENCIL_PASS_DEPTH_FAIL: return one(s.szfail);
    case GL_STENCIL_PASS_DEPTH_PASS: return one(s.szpass);
    case GL_STENCIL_CLEAR_VALUE: return one(s.sclear);
    case GL_CULL_FACE_MODE: return one(s.cullf);
    case GL_FRONT_FACE: return one(s.front);
    case GL_SHADE_MODEL: return one(s.shade);
    case GL_POLYGON_MODE: return many({double(s.pmode[0]), double(s.pmode[1])});
    case GL_POLYGON_OFFSET_FACTOR: return one(s.pfactor);
    case GL_POLYGON_OFFSET_UNITS: return one(s.punits);
    case GL_POINT_SIZE: return one(s.psize);
    case GL_LINE_WIDTH: return one(s.lwidth);
    case GL_POINT_SIZE_RANGE: case GL_LINE_WIDTH_RANGE: case GL_ALIASED_POINT_SIZE_RANGE: case GL_ALIASED_LINE_WIDTH_RANGE: return many({1, 64});
    case GL_POINT_SIZE_GRANULARITY: case GL_LINE_WIDTH_GRANULARITY: return one(0.125);
    case GL_LOGIC_OP_MODE: return one(s.logicop);
    case GL_DRAW_BUFFER: return one(s.drawbuf);
    case GL_READ_BUFFER: return one(s.readbuf);
    case GL_RENDER_MODE: return one(GL_RENDER);
    case GL_LIST_BASE: return one(s.listbase);
    case GL_LIST_INDEX: return one(C->compiling);
    case GL_LIST_MODE: return one(C->compiling ? (C->exec ? GL_COMPILE_AND_EXECUTE : GL_COMPILE) : 0);
    case GL_FOG_MODE: return one(s.fogmode);
    case GL_FOG_DENSITY: return one(s.fdens);
    case GL_FOG_START: return one(s.fstart);
    case GL_FOG_END: return one(s.fend);
    case GL_FOG_COLOR: return col(s.fogcol);
    case GL_FOG_COORD_SRC: return one(s.fogsrc);
    case GL_LIGHT_MODEL_AMBIENT: return col(s.lamb);
    case GL_LIGHT_MODEL_LOCAL_VIEWER: return one(s.lviewer);
    case GL_LIGHT_MODEL_TWO_SIDE: return one(s.twoside);
    case GL_LIGHT_MODEL_COLOR_CONTROL: return one(s.sepspec ? GL_SEPARATE_SPECULAR_COLOR : GL_SINGLE_COLOR);
    case GL_COLOR_MATERIAL_FACE: return one(s.cmface);
    case GL_COLOR_MATERIAL_PARAMETER: return one(s.cmmode);
    case GL_ACTIVE_TEXTURE: return one(GL_TEXTURE0 + s.unit);
    case GL_CLIENT_ACTIVE_TEXTURE: return one(GL_TEXTURE0 + c.unit);
    case GL_TEXTURE_BINDING_1D: return one(u.b1);
    case GL_TEXTURE_BINDING_2D: return one(u.b2);
    case GL_ZOOM_X: return one(s.zoom[0]);
    case GL_ZOOM_Y: return one(s.zoom[1]);
    case GL_UNPACK_ALIGNMENT: return one(c.unpack.align);
    case GL_UNPACK_ROW_LENGTH: return one(c.unpack.rowlen);
    case GL_UNPACK_SKIP_ROWS: return one(c.unpack.skipr);
    case GL_UNPACK_SKIP_PIXELS: return one(c.unpack.skipp);
    case GL_UNPACK_SWAP_BYTES: return one(c.unpack.swap);
    case GL_UNPACK_LSB_FIRST: return one(c.unpack.lsb);
    case GL_PACK_ALIGNMENT: return one(c.pack.align);
    case GL_PACK_ROW_LENGTH: return one(c.pack.rowlen);
    case GL_PACK_SKIP_ROWS: return one(c.pack.skipr);
    case GL_PACK_SKIP_PIXELS: return one(c.pack.skipp);
    case GL_PACK_SWAP_BYTES: return one(c.pack.swap);
    case GL_PACK_LSB_FIRST: return one(c.pack.lsb);
    case GL_VERTEX_ARRAY_SIZE: return one(c.va.size);
    case GL_VERTEX_ARRAY_TYPE: return one(c.va.type);
    case GL_VERTEX_ARRAY_STRIDE: return one(c.va.stride);
    case GL_NORMAL_ARRAY_TYPE: return one(c.na.type);
    case GL_NORMAL_ARRAY_STRIDE: return one(c.na.stride);
    case GL_COLOR_ARRAY_SIZE: return one(c.ca.size);
    case GL_COLOR_ARRAY_TYPE: return one(c.ca.type);
    case GL_COLOR_ARRAY_STRIDE: return one(c.ca.stride);
    case GL_TEXTURE_COORD_ARRAY_SIZE: return one(c.ta[c.unit].size);
    case GL_TEXTURE_COORD_ARRAY_TYPE: return one(c.ta[c.unit].type);
    case GL_TEXTURE_COORD_ARRAY_STRIDE: return one(c.ta[c.unit].stride);
    case GL_PERSPECTIVE_CORRECTION_HINT: case GL_POINT_SMOOTH_HINT: case GL_LINE_SMOOTH_HINT: case GL_POLYGON_SMOOTH_HINT:
    case GL_FOG_HINT: case GL_GENERATE_MIPMAP_HINT: case GL_TEXTURE_COMPRESSION_HINT: return one(GL_DONT_CARE);
    case GL_RED_SCALE: case GL_GREEN_SCALE: case GL_BLUE_SCALE: case GL_ALPHA_SCALE: case GL_DEPTH_SCALE: return one(1);
    case GL_RED_BIAS: case GL_GREEN_BIAS: case GL_BLUE_BIAS: case GL_ALPHA_BIAS: case GL_DEPTH_BIAS: return one(0);
    }
    if (bool* b = cap(p)) return one(*b);
    auto i = C->caps.find(p);
    if (i != C->caps.end()) return one(i->second);
    TRACE("gl: unknown query %x", p);
    err(GL_INVALID_ENUM);
    return q;
}
}
GLF(glGetFloatv, 2) { Q q = get(a[0]); for (int i = 0; i < q.n && gok(a[1]); i++) wr<float>(a[1] + 4 * i, q.v[i]); return 0; }
GLF(glGetDoublev, 2) { Q q = get(a[0]); for (int i = 0; i < q.n && gok(a[1]); i++) wr<double>(a[1] + 8 * i, q.v[i]); return 0; }
GLF(glGetIntegerv, 2) { Q q = get(a[0]); for (int i = 0; i < q.n && gok(a[1]); i++) w32(a[1] + 4 * i, q.norm ? u32(to_int(q.v[i])) : u32(s64(llround(q.v[i])))); return 0; }
GLF(glGetBooleanv, 2) { Q q = get(a[0]); for (int i = 0; i < q.n && gok(a[1]); i++) w8(a[1] + i, q.v[i] != 0); return 0; }
