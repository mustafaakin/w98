// Glide 3.x API on top of the Glide 2.x core.
#include "glide.h"
#include <map>

using namespace gl;

namespace {

enum { P_XY, P_Z, P_W, P_Q, P_FOG, P_A, P_RGB, P_PARGB, P_ST0, P_ST1, P_Q0, P_Q1, P_N };
struct Layout {
    s32 ofs[P_N] = {};
    u32 on = 0;      // bit per parameter
    u32 packed = 0;  // last enabled color source was PARGB
    bool has(int p) const { return on >> p & 1; }
};
struct Ext {
    Layout l;
    u32 clip = 0;
    s32 vp[4] = {0, 0, 640, 480};
    float zn = 0, zf = 1;
    u32 fog = 0;
};
Ext X;
u32 n_points, n_lines;
struct Saved { State s; Ext x; };
std::vector<Saved> saved;
constexpr u32 CTX = 0x3df3, STATE_SIZE = 1024, LAYOUT_SIZE = 128;

int param(u32 p) {
    switch (p) {
    case 1: return P_XY; case 2: return P_Z; case 3: return P_W; case 4: return P_Q; case 5: return P_FOG;
    case 0x10: return P_A; case 0x20: return P_RGB; case 0x30: return P_PARGB;
    case 0x40: return P_ST0; case 0x41: return P_ST1; case 0x50: return P_Q0; case 0x51: return P_Q1;
    }
    return -1;
}

// Every TMU gets explicit coordinates and its own q.
void sync_hints() {
    if (G.s.hints != 0x1a) { G.s.hints = 0x1a; G.dirty = true; }
}

inline float ld(u32 p, int k) { return rf(p + X.l.ofs[k]); }

void tscale(int t, float& s, float& tt) {
    int asp = G.s.tmu[t].info.aspect;
    s = asp > 3 ? float(256 >> (asp - 3)) : 256.f;
    tt = asp < 3 && asp >= 0 ? float(256 >> (3 - asp)) : 256.f;
}

// Decodes a guest vertex. In clip space the result keeps homogeneous coordinates in
// x, y, z and w in `w`; colors and texture coordinates are already in window units.
struct CV { GrVertex v; float w, z; };

void load(u32 p, CV& o) {
    const Layout& l = X.l;
    GrVertex& v = o.v;
    v = GrVertex{};
    v.x = ld(p, P_XY); v.y = rf(p + l.ofs[P_XY] + 4);
    o.z = l.has(P_Z) ? ld(p, P_Z) : 0;
    o.w = X.clip && l.has(P_W) ? ld(p, P_W) : 1;
    float cs = X.clip ? 255.f : 1.f;
    if (l.packed) {
        if (l.has(P_PARGB)) {
            u32 c = r32(p + l.ofs[P_PARGB]);
            v.a = c >> 24; v.r = c >> 16 & 255; v.g = c >> 8 & 255; v.b = c & 255;
        }
    } else {
        if (l.has(P_RGB)) { u32 q = p + l.ofs[P_RGB]; v.r = rf(q) * cs; v.g = rf(q + 4) * cs; v.b = rf(q + 8) * cs; }
        if (l.has(P_A)) v.a = ld(p, P_A) * cs;
    }
    v.oow = l.has(P_Q) ? ld(p, P_Q) : 1;
    v.z = l.has(P_FOG) ? ld(p, P_FOG) : v.oow;
    float q0 = l.has(P_Q0) ? ld(p, P_Q0) : v.oow;
    float q1 = l.has(P_Q1) ? ld(p, P_Q1) : q0;
    int s0 = l.has(P_ST0) ? P_ST0 : -1, s1 = l.has(P_ST1) ? P_ST1 : s0;
    for (int t = 0; t < 2; t++) {
        int k = t ? s1 : s0;
        if (k >= 0) {
            v.tmu[t].sow = ld(p, k); v.tmu[t].tow = rf(p + l.ofs[k] + 4);
            if (X.clip) { float a, b; tscale(t, a, b); v.tmu[t].sow *= a; v.tmu[t].tow *= b; }
        }
        v.tmu[t].oow = t ? q1 : q0;
    }
    if (!X.clip) {
        auto unsnap = [](float f) { return f > 524288.f && f < 1048576.f ? f - 786432.f : f; };
        v.x = unsnap(v.x); v.y = unsnap(v.y);
        v.ooz = o.z;
    }
}

GrVertex project(const CV& c) {
    if (!X.clip) return c.v;
    GrVertex v = c.v;
    float iw = c.w != 0 ? 1 / c.w : 1;
    float hw = X.vp[2] * .5f, hh = X.vp[3] * .5f;
    v.x = c.v.x * iw * hw + X.vp[0] + hw;
    v.y = c.v.y * iw * hh + X.vp[1] + hh;
    v.ooz = (c.z * iw * (X.zf - X.zn) + (X.zf + X.zn)) * .5f * 65535.f;
    v.oow *= iw; v.z *= iw;
    for (auto& t : v.tmu) { t.sow *= iw; t.tow *= iw; t.oow *= iw; }
    return v;
}

CV lerp(const CV& a, const CV& b, float t) {
    CV r;
    const float *pa = (const float*)&a, *pb = (const float*)&b;
    float* pr = (float*)&r;
    for (size_t i = 0; i < sizeof(CV) / 4; i++) pr[i] = pa[i] + (pb[i] - pa[i]) * t;
    return r;
}
// Distance to the near plane in clip space.
inline float near_d(const CV& c) { return std::min(c.z + c.w, c.w - 1e-5f); }

void tri3(const CV& a, const CV& b, const CV& c) {
    if (!X.clip) { draw_tri(a.v, b.v, c.v); return; }
    float da = near_d(a), db = near_d(b), dc = near_d(c);
    if (da >= 0 && db >= 0 && dc >= 0) { draw_tri(project(a), project(b), project(c)); return; }
    const CV* in[3] = {&a, &b, &c};
    float d[3] = {da, db, dc};
    GrVertex out[4]; int n = 0;
    for (int i = 0; i < 3; i++) {
        int j = (i + 1) % 3;
        if (d[i] >= 0) out[n++] = project(*in[i]);
        if ((d[i] >= 0) != (d[j] >= 0)) out[n++] = project(lerp(*in[i], *in[j], d[i] / (d[i] - d[j])));
    }
    for (int i = 2; i < n; i++) draw_tri(out[0], out[i - 1], out[i]);
}
void line3(CV a, CV b) {
    n_lines++;
    if (X.clip) {
        float da = near_d(a), db = near_d(b);
        if (da < 0 && db < 0) return;
        if (da < 0) a = lerp(a, b, da / (da - db));
        else if (db < 0) b = lerp(a, b, da / (da - db));
    }
    draw_line(project(a), project(b));
}
void point3(const CV& a) {
    n_points++;
    if (!X.clip || near_d(a) >= 0) draw_point(project(a));
}
bool get(u32 p, CV& c) {
    if (!gok(p)) return false;
    load(p, c);
    return true;
}
void begin() { sync_hints(); }

CV cont[2];
u32 cont_n;

template <class F> void array(u32 mode, u32 n, F at) {
    if (!n || n > (1 << 20) || !G.open) return;
    begin();
    CV a, b, c;
    auto v = [&](u32 i, CV& o) { if (!get(at(i), o)) o = CV{}; };
    switch (mode) {
    case 0: for (u32 i = 0; i < n; i++) { v(i, a); point3(a); } break;
    case 1: v(0, a); for (u32 i = 1; i < n; i++) { v(i, b); line3(a, b); a = b; } break;
    case 2: for (u32 i = 0; i + 1 < n; i += 2) { v(i, a); v(i + 1, b); line3(a, b); } break;
    case 6: for (u32 i = 0; i + 2 < n; i += 3) { v(i, a); v(i + 1, b); v(i + 2, c); tri3(a, b, c); } break;
    case 3: case 5: case 8: {
        u32 i = 0;
        if (mode != 8) { v(0, cont[0]); cont_n = 1; i = 1; }
        for (; i < n; i++, cont_n++) {
            v(i, c);
            if (cont_n >= 2) tri3(cont[0], cont[1], c);
            cont[1] = c;
        }
        break;
    }
    case 4: case 7: {
        u32 i = 0;
        if (mode == 4) { v(0, cont[0]); cont_n = 1; i = 1; }
        for (; i < n; i++, cont_n++) {
            v(i, c);
            if (cont_n >= 2) {
                if (cont_n & 1) tri3(cont[1], cont[0], c); else tri3(cont[0], cont[1], c);
                cont[0] = cont[1];
            }
            cont[1] = c;
        }
        break;
    }
    }
}

inline int lod(int l) { return 8 - l; }
inline int asp(int a) { return 3 - a; }
bool tinfo(u32 p, GrTexInfo& i) {
    if (!gok(p)) return false;
    memcpy(&i, gptr(p), sizeof i);
    i.small_lod = lod(i.small_lod); i.large_lod = lod(i.large_lod); i.aspect = asp(i.aspect);
    return true;
}

u32 g2call(const char* n, const Args& a) { ApiFn f = glide2_fn(n); return f ? f(a) : 0; }

u32 gstring(const char* s) {
    static std::map<std::string, u32> m;
    u32& p = m[s];
    if (!p) { size_t n = strlen(s) + 1; p = galloc(n); memcpy(gptr(p), s, n); }
    return p;
}

void enable(u32 m, bool on) {
    if (m == 3) {  // GR_PASSTHRU
        G.active = on;
        if (on && G.open) G.front_dirty = true;
    }
}

struct ExtFn { const char* name; int n; ApiFn fn; u32 thunk; };
ExtFn exts[] = {
    {"grChromaRangeModeExt", 1, [](const Args& a) -> u32 { G.s.ckey_on = G.s.crange = a[0] != 0; G.dirty = true; return 0; }, 0},
    {"grChromaRangeExt", 3, [](const Args& a) -> u32 { G.s.ckey = col(a[0]) & 0xffffff; G.s.ckey2 = col(a[1]) & 0xffffff; G.dirty = true; return 0; }, 0},
    {"grTexChromaModeExt", 2, [](const Args& a) -> u32 { if (a[0] < NTMU) { G.s.tmu[a[0]].tkey_on = a[1] != 0; G.dirty = true; } return 0; }, 0},
    {"grTexChromaRangeExt", 4, [](const Args& a) -> u32 {
        if (a[0] < NTMU) { G.s.tmu[a[0]].tkey0 = col(a[1]) & 0xffffff; G.s.tmu[a[0]].tkey1 = col(a[2]) & 0xffffff; G.dirty = true; }
        return 0; }, 0},
    {"grTexDownloadTableExt", 3, [](const Args& a) -> u32 { if (gok(a[2])) { tex_table(a.i(1), MEM + a[2], 0, 255); G.dirty = true; } return 0; }, 0},
    {"guQueryResolutionXYExt", 3, [](const Args& a) -> u32 {
        int w = 0, h = 0; res_size(a[0], w, h);
        if (gok(a[1])) w32(a[1], w);
        if (gok(a[2])) w32(a[2], h);
        return 0; }, 0},
    {"grGetRegistryOrEnvironmentStringExt", 1, [](const Args&) -> u32 { return 0; }, 0},
    {"grSetNumPendingBuffers", 1, [](const Args&) -> u32 { return 0; }, 0},
};

}  // namespace

#define G3(name, n, bytes) \
    static u32 g3_##name(const Args& a); \
    API_AS("glide3x.dll", "_" #name "@" #bytes, name, n) { \
        if (g_verbose) { \
            if (n >= 3) logf("glide3: " #name "(%x, %x, %x)", a[0], a[1], a[2]); \
            else if (n == 2) logf("glide3: " #name "(%x, %x)", a[0], a[1]); \
            else if (n == 1) logf("glide3: " #name "(%x)", a[0]); \
            else logf("glide3: " #name "()"); \
        } \
        return g3_##name(a); \
    } \
    static u32 g3_##name([[maybe_unused]] const Args& a)

// Exports whose semantics match Glide 2.x.
#define FWD(name, bytes) \
    static struct F_##name { F_##name() { \
        api_def("glide3x.dll", "_" #name "@" #bytes, bytes / 4, [](const Args& a) -> u32 { \
            static ApiFn f = glide2_fn("_" #name "@" #bytes); return f(a); }); } } f_##name;
FWD(grAlphaBlendFunction, 16) FWD(grAlphaCombine, 20) FWD(grAlphaControlsITRGBLighting, 4)
FWD(grAlphaTestFunction, 4) FWD(grAlphaTestReferenceValue, 4) FWD(grBufferClear, 12) FWD(grBufferSwap, 4)
FWD(grCheckForRoom, 4) FWD(grChromakeyMode, 4) FWD(grChromakeyValue, 4) FWD(grClipWindow, 16)
FWD(grColorCombine, 20) FWD(grColorMask, 8) FWD(grConstantColorValue, 4) FWD(grCullMode, 4)
FWD(grDepthBiasLevel, 4) FWD(grDepthBufferFunction, 4) FWD(grDepthBufferMode, 4) FWD(grDepthMask, 4)
FWD(grDitherMode, 4) FWD(grErrorSetCallback, 4) FWD(grFogColorValue, 4) FWD(grFogTable, 4)
FWD(grGlideShutdown, 0) FWD(grLfbConstantAlpha, 4) FWD(grLfbConstantDepth, 4) FWD(grLfbLock, 24)
FWD(grLfbReadRegion, 28) FWD(grLfbUnlock, 8) FWD(grLfbWriteColorFormat, 4) FWD(grLfbWriteColorSwizzle, 8)
FWD(grRenderBuffer, 4) FWD(grSplash, 20) FWD(grSstConfigPipeline, 12) FWD(grSstOrigin, 4) FWD(grSstSelect, 4)
FWD(grSstVidMode, 8) FWD(grTexCombine, 28) FWD(grTexDetailControl, 16) FWD(grTexFilterMode, 12)
FWD(grTexLodBiasValue, 8) FWD(grTexMaxAddress, 4) FWD(grTexMinAddress, 4) FWD(grTexMipMapMode, 12)
FWD(grTexMultibase, 8) FWD(grTexMultibaseAddress, 20) FWD(gu3dfLoad, 8) FWD(guEncodeRLE16, 16)
FWD(guFogGenerateExp, 8) FWD(guFogGenerateExp2, 8) FWD(guFogGenerateLinear, 12) FWD(guFogTableIndexToW, 4)

// ---- device ----
G3(grGlideInit, 0, 0) { logf("glide3: init"); return 0; }
G3(grSstWinOpen, 7, 28) {
    if (!open_win(a[1], a[3], a[4], a.i(5), a.i(6))) return 0;
    X = Ext{};
    X.vp[2] = G.w; X.vp[3] = G.h;
    n_points = n_lines = cont_n = 0;
    saved.clear();
    sync_hints();
    return CTX;
}
G3(grSstWinClose, 1, 4) { close_win(); return 1; }
G3(grSelectContext, 1, 4) { return G.open && a[0] == CTX; }
G3(grFinish, 0, 0) { idle(); return 0; }
G3(grFlush, 0, 0) { idle(); return 0; }
G3(grSetNumPendingBuffers, 1, 4) { return 0; }
G3(grEnable, 1, 4) { enable(a[0], true); return 0; }
G3(grDisable, 1, 4) { enable(a[0], false); return 0; }
G3(grStippleMode, 1, 4) { return 0; }
G3(grStipplePattern, 1, 4) { return 0; }
G3(grDisableAllEffects, 0, 0) { X.fog = 0; return g2call("_grDisableAllEffects@0", a); }
G3(grFogMode, 1, 4) {
    X.fog = a[0];
    u32 m = a[0] & 0xff;
    m = m == 1 ? 4 : m == 4 ? 1 : m <= 3 ? m : 0;
    G.s.fogmode = m | (a[0] & 0x300);
    G.dirty = true;
    return 0;
}
G3(guGammaCorrectionRGB, 3, 12) {
    float g = (a.f(0) + a.f(1) + a.f(2)) / 3;
    if (g > 0.05f && g < 20) G.gamma = g;
    return 0;
}
G3(grLoadGammaTable, 4, 16) {
    u32 n = a[0];
    if (n < 4 || n > 4096 || !gok(a[1]) || !gok(a[2]) || !gok(a[3])) return 0;
    // The presenter applies a single exponent; fit one to the middle of the ramp.
    double sum = 0; int k = 0;
    for (u32 i = n / 8; i < n * 7 / 8; i++)
        for (int c = 1; c <= 3; c++) {
            double y = std::min<u32>(r32(a[c] + 4 * i), 255) / 255.0, x = double(i) / (n - 1);
            if (y > 0.01 && y < 0.99) { sum += log(x) / log(y); k++; }
        }
    if (k) {
        float g = std::clamp(float(sum / k), 0.2f, 5.f);
        G.gamma = fabsf(g - 1) < 0.02f ? 1 : g;
    }
    return 0;
}

G3(grGet, 3, 12) {
    u32 p = a[2];
    if (!gok(p)) return 0;
    s32 v[8] = {}; int n = 1;
    switch (a[0]) {
    case 0x01: v[0] = 16; break;
    case 0x02: n = 4; v[0] = 5; v[1] = 6; v[2] = 5; v[3] = 0; break;
    case 0x03: n = 2; v[0] = 0x3f; v[1] = 0x0ffff03f; break;
    case 0x04: v[0] = 64; break;
    case 0x05: v[0] = 256; break;
    case 0x06: v[0] = STATE_SIZE; break;
    case 0x07: v[0] = LAYOUT_SIZE; break;
    case 0x08: v[0] = 0; break;
    case 0x09: v[0] = 1; break;
    case 0x0a: v[0] = 256; break;
    case 0x0b: v[0] = 3; break;
    case 0x0c: v[0] = 8 << 20; break;
    case 0x0d: v[0] = TEXMEM; break;
    case 0x0e: v[0] = 0; break;
    case 0x0f: v[0] = 1; break;
    case 0x10: v[0] = 0; break;
    case 0x11: v[0] = 1; break;
    case 0x12: v[0] = 8; break;
    case 0x13: v[0] = NTMU; break;
    case 0x14: v[0] = 0; break;
    case 0x15: v[0] = 2; break;
    case 0x16: v[0] = 1; break;
    case 0x17: v[0] = n_lines; break;
    case 0x18: case 0x19: case 0x1a: case 0x1b: case 0x1c: v[0] = 0; break;
    case 0x1e: v[0] = n_points; break;
    case 0x1f: v[0] = G.tris_in; break;
    case 0x20: v[0] = G.tris_out; break;
    case 0x22: n = 8; break;
    case 0x23: v[0] = 1; break;
    case 0x24: v[0] = 16; break;
    case 0x25: n = 2; v[0] = (now_us() % 16667) * G.h / 16667; break;
    case 0x26: n = 4; memcpy(v, X.vp, 16); break;
    case 0x27: n = 2; v[0] = 0; v[1] = 0xffff; break;
    case 0x28: n = 2; v[0] = 0xffff; v[1] = 0; break;
    case 0x2a: v[0] = 8; break;
    default: logf("glide3: grGet(%x) unsupported", a[0]); return 0;
    }
    if (a[1] < u32(n * 4)) return 0;
    memcpy(gptr(p), v, n * 4);
    return n * 4;
}
G3(grGetString, 1, 4) {
    switch (a[0]) {
    case 0xa0: return gstring(" CHROMARANGE TEXCHROMA TEXMIRROR PALETTE6666 FOGCOORD RESOLUTION GETREGISTRY ");
    case 0xa1: return gstring("Voodoo2");
    case 0xa2: return gstring("Glide");
    case 0xa3: return gstring("3Dfx Interactive");
    case 0xa4: return gstring("3.03.00.0658");
    }
    return gstring("ERROR");
}
G3(grGetProcAddress, 1, 4) {
    std::string n = gok(a[0]) ? gstr(a[0]) : "";
    if (!n.empty() && n[0] == '_') n = n.substr(1, n.find('@') - 1);
    for (auto& e : exts) if (n == e.name) {
        if (!e.thunk) e.thunk = api_thunk(e.name, e.n, e.fn);
        return e.thunk;
    }
    logf("glide3: grGetProcAddress(%s) -> null", n.c_str());
    return 0;
}
G3(grReset, 1, 4) {
    switch (a[0]) {
    case 0x17: n_lines = 0; return 1;
    case 0x1d: return 1;
    case 0x1e: n_points = 0; return 1;
    case 0x21: G.tris_in = G.tris_out = 0; return 1;
    case 0x29: X.l = Layout{}; return 1;
    }
    return 0;
}
G3(grQueryResolutions, 2, 8) {
    if (!gok(a[0])) return 0;
    s32 q[4]; memcpy(q, gptr(a[0]), 16);
    if ((q[0] != -1 && (q[0] < 0 || q[0] > 23)) || (q[1] != -1 && q[1] != 0xff && (q[1] < 0 || q[1] > 8)) ||
        (q[2] != -1 && (q[2] < 1 || q[2] > 3)) || (q[3] != -1 && (q[3] < 0 || q[3] > 1))) return 0;
    static const int modes[] = {3, 7, 8, 9, 10, 12, 13, 14};
    u32 out = gok(a[1]) ? a[1] : 0, size = 0;
    for (int r : modes) {
        if (q[0] != -1 && q[0] != r) continue;
        for (int c = 2; c <= 3; c++) for (int x = 0; x <= 1; x++) {
            if ((q[2] != -1 && q[2] != c && !(q[2] == 1 && c == 2)) || (q[3] != -1 && q[3] != x)) continue;
            s32 e[4] = {r, q[1] >= 0 && q[1] <= 8 ? q[1] : 0, q[2] == 1 ? 1 : c, x};
            if (out) memcpy(gptr(out + size), e, 16);
            size += 16;
        }
    }
    return size;
}

G3(grGlideGetState, 1, 4) {
    if (!gok(a[0])) return 0;
    u32 i = 0;
    while (i < saved.size() && (memcmp(&saved[i].s, &G.s, sizeof(State)) || memcmp(&saved[i].x, &X, sizeof(Ext)))) i++;
    if (i == saved.size()) {
        if (i < 4096) saved.push_back({G.s, X});
        else { static u32 rr; i = rr++ % 4096; saved[i] = {G.s, X}; }
    }
    w32(a[0], 0x33534757); w32(a[0] + 4, i);
    return 0;
}
G3(grGlideSetState, 1, 4) {
    if (gok(a[0]) && r32(a[0]) == 0x33534757 && r32(a[0] + 4) < saved.size()) {
        G.s = saved[r32(a[0] + 4)].s; X = saved[r32(a[0] + 4)].x; G.dirty = true;
    }
    return 0;
}

// ---- vertices ----
G3(grVertexLayout, 3, 12) {
    int k = param(a[0]);
    if (k < 0) return 0;
    X.l.ofs[k] = a.i(1);
    if (a[2]) {
        X.l.on |= 1u << k;
        if (k == P_PARGB) X.l.packed = 1;
        else if (k == P_A || k == P_RGB) X.l.packed = 0;
    } else X.l.on &= ~(1u << k);
    return 0;
}
G3(grGlideGetVertexLayout, 1, 4) { if (gok(a[0])) memcpy(gptr(a[0]), &X.l, sizeof X.l); return 0; }
G3(grGlideSetVertexLayout, 1, 4) { if (gok(a[0])) memcpy(&X.l, gptr(a[0]), sizeof X.l); return 0; }
G3(grCoordinateSpace, 1, 4) { if (a[0] <= 1) X.clip = a[0]; return 0; }
G3(grViewport, 4, 16) { for (int i = 0; i < 4; i++) X.vp[i] = a.i(i); return 0; }
G3(grDepthRange, 2, 8) { X.zn = a.f(0); X.zf = a.f(1); return 0; }

static void api_tri3(const Args& a) {
    CV v[3];
    begin();
    if (get(a[0], v[0]) && get(a[1], v[1]) && get(a[2], v[2])) tri3(v[0], v[1], v[2]);
}
G3(grDrawTriangle, 3, 12) { api_tri3(a); return 0; }
G3(grAADrawTriangle, 6, 24) { api_tri3(a); return 0; }
G3(grDrawQuad, 4, 16) {
    CV v[4];
    begin();
    for (int i = 0; i < 4; i++) if (!get(a[i], v[i])) return 0;
    tri3(v[0], v[1], v[2]); tri3(v[0], v[2], v[3]);
    return 0;
}
G3(grDrawLine, 2, 8) { CV v[2]; begin(); if (get(a[0], v[0]) && get(a[1], v[1])) line3(v[0], v[1]); return 0; }
G3(grDrawPoint, 1, 4) { CV v; begin(); if (get(a[0], v)) point3(v); return 0; }
G3(grDrawVertexArray, 3, 12) {
    u32 p = a[2];
    if (gok(p)) array(a[0], a[1], [p](u32 i) { return r32(p + 4 * i); });
    return 0;
}
G3(grDrawVertexArrayContiguous, 4, 16) {
    u32 p = a[2], s = a[3];
    if (gok(p)) array(a[0], a[1], [p, s](u32 i) { return p + s * i; });
    return 0;
}

// ---- textures ----
G3(grTexCalcMemRequired, 4, 16) { return tex_mem_required(lod(a.i(0)), lod(a.i(1)), asp(a.i(2)), a.i(3), 3); }
G3(grTexTextureMemRequired, 2, 8) {
    GrTexInfo i;
    return tinfo(a[1], i) ? tex_mem_required(i.small_lod, i.large_lod, i.aspect, i.format, a[0] & 3) : 0;
}
G3(grTexSource, 4, 16) { GrTexInfo i; if (tinfo(a[3], i)) tex_source(a.i(0), a[1], a[2], i); return 0; }
G3(grTexDownloadMipMap, 4, 16) {
    GrTexInfo i;
    if (tinfo(a[3], i) && gok(i.data)) { tex_download(a.i(0), a[1], a[2] & 3, i, MEM + i.data); G.dirty = true; }
    return 0;
}
G3(grTexDownloadMipMapLevel, 8, 32) {
    if (gok(a[7])) { tex_download_level(a.i(0), a[1], lod(a.i(2)), lod(a.i(3)), asp(a.i(4)), a.i(5), a[6], MEM + a[7], 0, 255); G.dirty = true; }
    return 0;
}
G3(grTexDownloadMipMapLevelPartial, 10, 40) {
    if (!gok(a[7]) || a.i(8) < 0) return 0;
    tex_download_level(a.i(0), a[1], lod(a.i(2)), lod(a.i(3)), asp(a.i(4)), a.i(5), a[6], MEM + a[7], a.i(8), a.i(9));
    G.dirty = true;
    return 1;
}
G3(grTexDownloadTable, 2, 8) { if (gok(a[1])) { tex_table(a.i(0), MEM + a[1], 0, 255); G.dirty = true; } return 0; }
G3(grTexDownloadTablePartial, 4, 16) { if (gok(a[1])) { tex_table(a.i(0), MEM + a[1], a.i(2), a.i(3)); G.dirty = true; } return 0; }
G3(grTexNCCTable, 1, 4) { for (auto& t : G.s.tmu) t.ncc = a[0] == 1; G.dirty = true; return 0; }
G3(grTexClampMode, 3, 12) {
    if (a[0] >= NTMU) return 0;
    TmuState& t = G.s.tmu[a[0]];
    u8 s = a[1] <= 2 ? a[1] : 0, c = a[2] <= 2 ? a[2] : 0;
    if (t.clamp_s != s || t.clamp_t != c) { t.clamp_s = s; t.clamp_t = c; G.dirty = true; }
    return 0;
}
G3(gu3dfGetInfo, 2, 8) {
    if (!g2call("_gu3dfGetInfo@8", a)) return 0;
    u32 p = a[1];
    w32(p + 8, lod(r32(p + 8))); w32(p + 12, lod(r32(p + 12))); w32(p + 16, asp(r32(p + 16)));
    return 1;
}

// ---- LFB ----
G3(grLfbWriteRegion, 9, 36) { return lfb_write(a[0], a[1], a[2], a[3], a[4], a[5], a.i(7), a[8], a[6] != 0); }
