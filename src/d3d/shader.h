// Fixed-function Direct3D fragment pipeline as one ubershader, plus helper passes.
#pragma once

static const char* kD3DShader = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct Vtx { float4 pos; uint col, spec; float fog; uint st; packed_float3 tc[4]; };
struct Stage { uint cop, ca1, ca2, aop, aa1, aa2, flags, pad; float bias, minlod, p0, p1; };
struct FState {
    float4 factor, fogc;
    float fstart, fend, fdens, wscale;
    uint nst, flags, afunc, aref;
    uint fogmode, p0, p1, p2;
    Stage s[4];
};
struct VOut {
    float4 pos [[position]];
    float4 col, spec;
    float fog;
    float wz;
    uint st [[flat]];
    float3 t0, t1, t2, t3;
};
static float4 unpack(uint c) { return unpack_unorm4x8_to_float(c).zyxw; }

vertex VOut vs_main(uint vid [[vertex_id]], const device Vtx* v [[buffer(0)]]) {
    Vtx i = v[vid];
    VOut o;
    o.pos = i.pos; o.col = unpack(i.col); o.spec = unpack(i.spec);
    o.fog = i.fog; o.wz = i.pos.w; o.st = i.st;
    o.t0 = i.tc[0]; o.t1 = i.tc[1]; o.t2 = i.tc[2]; o.t3 = i.tc[3];
    return o;
}

static float4 arg(uint a, float4 d, float4 c, float4 t, float4 f, float4 s) {
    float4 r;
    switch (a & 15) {
    case 0: r = d; break;
    case 1: r = c; break;
    case 2: r = t; break;
    case 3: r = f; break;
    case 4: r = s; break;
    default: r = c;
    }
    if (a & 0x20) r = r.aaaa;
    if (a & 0x10) r = 1.0 - r;
    return r;
}
static float4 op(uint o, float4 a, float4 b, float4 d, float4 c, float4 t, float4 f) {
    switch (o) {
    case 2: return a;
    case 3: return b;
    case 4: return a * b;
    case 5: return a * b * 2.0;
    case 6: return a * b * 4.0;
    case 7: return a + b;
    case 8: return a + b - 0.5;
    case 9: return (a + b - 0.5) * 2.0;
    case 10: return a - b;
    case 11: return a + b - a * b;
    case 12: return mix(b, a, d.a);
    case 13: return mix(b, a, t.a);
    case 14: return mix(b, a, f.a);
    case 15: return a + b * (1.0 - t.a);
    case 16: return mix(b, a, c.a);
    case 17: return a;
    case 18: return a + a.a * b;
    case 19: return a * b + a.a;
    case 20: return a + (1.0 - a.a) * b;
    case 21: return (1.0 - a) * b + a.a;
    case 24: return float4(saturate(4.0 * dot(a.rgb - 0.5, b.rgb - 0.5)));
    }
    return c;
}
static bool cmp(uint f, float a, float b) {
    switch (f) {
    case 1: return false;
    case 2: return a < b;
    case 3: return a == b;
    case 4: return a <= b;
    case 5: return a > b;
    case 6: return a != b;
    case 7: return a >= b;
    }
    return true;
}
static float4 samp(texture2d<float> t, sampler s, float3 tc, uint fl, float bs, float ml, bool plain, thread bool& kill) {
    float2 uv = tc.xy;
    if (fl & 2) uv /= tc.z;
    float4 r = plain ? t.sample(s, uv) : t.sample(s, uv, bias(bs), min_lod_clamp(ml));
    if (fl & 4) { if (r.a < 0.5) kill = true; r.a = 1.0; }
    else if (fl & 8) { if (r.a < 0.5 / 255.0) kill = true; }
    return r;
}
static float4 stage(uint cop, uint ca1, uint ca2, uint aop, uint aa1, uint aa2, float4 d, float4 c, float4 t, float4 f, float4 sp) {
    float4 r = op(cop, arg(ca1, d, c, t, f, sp), arg(ca2, d, c, t, f, sp), d, c, t, f);
    if (cop != 24) {
        if (aop > 1) r.a = op(aop, arg(aa1, d, c, t, f, sp), arg(aa2, d, c, t, f, sp), d, c, t, f).a;
        else r.a = c.a;
    }
    return saturate(r);
}
static float fogk(uint mode, float k, constant FState& S) {
    if (mode == 1) k = exp(-S.fdens * k);
    else if (mode == 2) { float e = S.fdens * k; k = exp(-e * e); }
    else if (mode == 3) k = S.fend == S.fstart ? (k < S.fend ? 1.0 : 0.0) : (S.fend - k) / (S.fend - S.fstart);
    return saturate(k);
}

static float4 shade(VOut in, constant FState& S, texture2d<float> x0, texture2d<float> x1, texture2d<float> x2, texture2d<float> x3,
                    sampler s0, sampler s1, sampler s2, sampler s3) {
    float4 tx[4] = {float4(1), float4(1), float4(1), float4(1)};
    bool kill = false;
#define SAMP(i) if (S.nst > i && (S.s[i].flags & 1)) tx[i] = samp(x##i, s##i, in.t##i, S.s[i].flags, S.s[i].bias, S.s[i].minlod, false, kill);
    SAMP(0) SAMP(1) SAMP(2) SAMP(3)
    if (kill) discard_fragment();
    float4 d = in.col, sp = in.spec, f = S.factor, c = d;
    for (uint i = 0; i < S.nst; i++) {
        constant Stage& g = S.s[i];
        c = stage(g.cop, g.ca1, g.ca2, g.aop, g.aa1, g.aa2, d, c, tx[i], f, sp);
    }
    if (S.afunc != 8 && !cmp(S.afunc, rint(c.a * 255.0), float(S.aref))) discard_fragment();
    if (S.flags & 1) c.rgb = saturate(c.rgb + sp.rgb);
    if (S.flags & 2) c.rgb = mix(S.fogc.rgb, c.rgb, fogk(S.fogmode, in.fog, S));
    if (S.flags & 4) c.a = 1.0;
    return c;
}

#define FARGS VOut in [[stage_in]], constant FState* st [[buffer(0)]], \
    texture2d<float> x0 [[texture(0)]], texture2d<float> x1 [[texture(1)]], texture2d<float> x2 [[texture(2)]], texture2d<float> x3 [[texture(3)]], \
    sampler s0 [[sampler(0)]], sampler s1 [[sampler(1)]], sampler s2 [[sampler(2)]], sampler s3 [[sampler(3)]]
fragment float4 fs_main(FARGS) { return shade(in, st[in.st], x0, x1, x2, x3, s0, s1, s2, s3); }
struct WOut { float4 c [[color(0)]]; float d [[depth(any)]]; };
fragment WOut fs_wbuf(FARGS) {
    WOut o; o.c = shade(in, st[in.st], x0, x1, x2, x3, s0, s1, s2, s3);
    o.d = saturate(in.wz * st[in.st].wscale);
    return o;
}

// The same pipeline with its configuration fixed at compile time, for up to two stages.
// The interpreter above is too heavy for mobile GPUs at high resolution with MSAA.
#define K(n, i) constant uint n [[function_constant(i)]];
K(K_NST, 0) K(K_FL, 1) K(K_AF, 2) K(K_FOG, 3)
K(A_COP, 4) K(A_CA1, 5) K(A_CA2, 6) K(A_AOP, 7) K(A_AA1, 8) K(A_AA2, 9) K(A_FL, 10)
K(B_COP, 11) K(B_CA1, 12) K(B_CA2, 13) K(B_AOP, 14) K(B_AA1, 15) K(B_AA2, 16) K(B_FL, 17)
constant bool K_T0 = K_NST > 0 && (A_FL & 1), K_T1 = K_NST > 1 && (B_FL & 1);
fragment float4 fs_spec(VOut in [[stage_in]], constant FState* st [[buffer(0)]],
                        texture2d<float> x0 [[texture(0), function_constant(K_T0)]], texture2d<float> x1 [[texture(1), function_constant(K_T1)]],
                        sampler s0 [[sampler(0), function_constant(K_T0)]], sampler s1 [[sampler(1), function_constant(K_T1)]]) {
    constant FState& S = st[in.st];
    float4 t0 = 1, t1 = 1;
    bool kill = false;
    if (K_T0) t0 = samp(x0, s0, in.t0, A_FL, S.s[0].bias, S.s[0].minlod, !(A_FL & 16), kill);
    if (K_T1) t1 = samp(x1, s1, in.t1, B_FL, S.s[1].bias, S.s[1].minlod, !(B_FL & 16), kill);
    if (kill) discard_fragment();
    float4 d = in.col, sp = in.spec, f = S.factor, c = d;
    if (K_NST > 0) c = stage(A_COP, A_CA1, A_CA2, A_AOP, A_AA1, A_AA2, d, c, t0, f, sp);
    if (K_NST > 1) c = stage(B_COP, B_CA1, B_CA2, B_AOP, B_AA1, B_AA2, d, c, t1, f, sp);
    if (K_AF != 8 && !cmp(K_AF, rint(c.a * 255.0), float(S.aref))) discard_fragment();
    if (K_FL & 1) c.rgb = saturate(c.rgb + sp.rgb);
    if (K_FL & 2) c.rgb = mix(S.fogc.rgb, c.rgb, fogk(K_FOG, in.fog, S));
    if (K_FL & 4) c.a = 1.0;
    return c;
}

// ---- helper passes ----
struct Q { float4 dst; float4 src; float4 col; float z; uint mode; float2 scale; };
struct QOut { float4 pos [[position]]; float2 uv; };
vertex QOut vs_q(uint vid [[vertex_id]], constant Q& q [[buffer(0)]]) {
    float2 k = float2(vid & 1, vid >> 1);
    QOut o;
    o.pos = float4(mix(q.dst.xy, q.dst.zw, k), q.z, 1);
    o.uv = mix(q.src.xy, q.src.zw, k);
    return o;
}
fragment float4 fs_fill(QOut in [[stage_in]], constant Q& q [[buffer(0)]]) { return q.col; }
fragment float4 fs_copy(QOut in [[stage_in]], constant Q& q [[buffer(0)]], texture2d<float> t [[texture(0)]]) {
    constexpr sampler s(filter::nearest, address::clamp_to_edge);
    constexpr sampler l(filter::linear, address::clamp_to_edge);
    float4 c = q.mode == 3 ? t.sample(l, in.uv) : t.sample(s, in.uv);
    if (q.mode == 1) { if (c.a < 0.5) discard_fragment(); c.a = 1; }
    return c;
}
struct DOut { float d [[depth(any)]]; };
fragment DOut fs_depth(QOut in [[stage_in]], texture2d<float> t [[texture(0)]]) {
    constexpr sampler s(filter::nearest, address::clamp_to_edge);
    DOut o; o.d = t.sample(s, in.uv).r; return o;
}
fragment float4 fs_gamma(QOut in [[stage_in]], texture2d<float> t [[texture(0)]], constant uchar* g [[buffer(0)]]) {
    uint3 c = uint3(rint(t.read(uint2(in.pos.xy)).rgb * 255.0));
    return float4(g[c.r] / 255.0, g[256 + c.g] / 255.0, g[512 + c.b] / 255.0, 1);
}

struct RB { float2 scale; uint2 size; };
kernel void rd_color(texture2d<float> t [[texture(0)]], device uint* o [[buffer(0)]], constant RB& r [[buffer(1)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= r.size.x || g.y >= r.size.y) return;
    float4 c = t.read(uint2((float2(g) + 0.5) * r.scale));
    o[g.y * r.size.x + g.x] = pack_float_to_unorm4x8(c.zyxw);
}
kernel void rd_depth(depth2d<float> t [[texture(0)]], device float* o [[buffer(0)]], constant RB& r [[buffer(1)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= r.size.x || g.y >= r.size.y) return;
    o[g.y * r.size.x + g.x] = t.read(uint2((float2(g) + 0.5) * r.scale));
}
kernel void rd_depth_ms(depth2d_ms<float> t [[texture(0)]], device float* o [[buffer(0)]], constant RB& r [[buffer(1)]], uint2 g [[thread_position_in_grid]]) {
    if (g.x >= r.size.x || g.y >= r.size.y) return;
    o[g.y * r.size.x + g.x] = t.read(uint2((float2(g) + 0.5) * r.scale), 0);
}
)MSL";
