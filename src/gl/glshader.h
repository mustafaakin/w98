// Metal Shading Language for the fixed-function OpenGL pipeline.
#pragma once
static const char* kOglShader = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct GVtx { packed_float4 pos; uint col, spec; float fog, clip; packed_float3 t0, t1, t2, t3; };
struct GUnit { uint mode, base, crgb, ca; uint srgb, sa, orgb, oa; float4 scale; float4 env; };
struct GState { uint flags, atest, fogmode, pad; float aref, fstart, fend, fdens; float4 fogcol; GUnit u[4]; };

struct V {
    float4 pos [[position]];
    float4 col;
    float4 spec;
    float fog;
    float3 t0, t1, t2, t3;
};
vertex V vs_main(uint i [[vertex_id]], device const GVtx* vb [[buffer(0)]]) {
    GVtx v = vb[i];
    V o;
    float4 p = float4(v.pos);
    o.pos = float4(p.xy, (p.z + p.w) * 0.5, p.w);
    o.col = unpack_unorm4x8_to_float(v.col);
    o.spec = unpack_unorm4x8_to_float(v.spec);
    o.fog = v.fog;
    o.t0 = float3(v.t0); o.t1 = float3(v.t1); o.t2 = float3(v.t2); o.t3 = float3(v.t3);
    return o;
}

static float2 proj(float3 t) { return t.z != 0.0 ? t.xy / t.z : t.xy; }

// base: 0 alpha, 1 luminance, 2 lum+alpha, 3 intensity, 4 rgb, 5 rgba
static float4 src(uint s, float4 tex, float4 cst, float4 prim, float4 prev, thread float4* ts) {
    switch (s) {
    case 0: return tex;
    case 1: return cst;
    case 2: return prim;
    case 3: return prev;
    default: return ts[(s - 4) & 3];
    }
}
static float3 opc(uint o, float4 c) { switch (o) { case 0: return c.rgb; case 1: return 1 - c.rgb; case 2: return c.aaa; default: return 1 - c.aaa; } }
static float opa(uint o, float4 c) { return o == 3 ? 1 - c.a : c.a; }
static float3 comb3(uint f, float3 a, float3 b, float3 c) {
    switch (f) {
    case 0: return a;
    case 1: return a * b;
    case 2: return a + b;
    case 3: return a + b - 0.5;
    case 4: return a * c + b * (1 - c);
    case 5: return a - b;
    default: return float3(4 * dot(a - 0.5, b - 0.5));
    }
}
static float comb1(uint f, float a, float b, float c) {
    switch (f) {
    case 0: return a;
    case 1: return a * b;
    case 2: return a + b;
    case 3: return a + b - 0.5;
    case 4: return a * c + b * (1 - c);
    case 5: return a - b;
    default: return a;
    }
}
#define F(x, i) (((x) >> (8 * (i))) & 255)

static float4 unit(constant GUnit& u, float4 t, float4 prim, float4 c, thread float4* ts) {
    uint b = u.base;
    bool rgb = b != 0, al = b == 0 || b == 2 || b == 3 || b == 5;
    float4 o = c;
    switch (u.mode) {
    case 1:  // modulate
        if (rgb) o.rgb = c.rgb * t.rgb;
        if (al) o.a = c.a * t.a;
        break;
    case 2:  // replace
        if (rgb) o.rgb = t.rgb;
        if (al) o.a = t.a;
        break;
    case 3:  // decal
        if (b == 4) o.rgb = t.rgb; else if (b == 5) o.rgb = mix(c.rgb, t.rgb, t.a);
        break;
    case 4:  // blend
        if (rgb) o.rgb = mix(c.rgb, u.env.rgb, t.rgb);
        if (b == 3) o.a = mix(c.a, u.env.a, t.a); else if (al) o.a = c.a * t.a;
        break;
    case 5:  // add
        if (rgb) o.rgb = c.rgb + t.rgb;
        if (b == 3) o.a = c.a + t.a; else if (al) o.a = c.a * t.a;
        break;
    case 6: {  // combine
        float3 x = opc(F(u.orgb, 0), src(F(u.srgb, 0), t, u.env, prim, c, ts));
        float3 y = opc(F(u.orgb, 1), src(F(u.srgb, 1), t, u.env, prim, c, ts));
        float3 z = opc(F(u.orgb, 2), src(F(u.srgb, 2), t, u.env, prim, c, ts));
        o.rgb = comb3(u.crgb, x, y, z) * u.scale.x;
        if (u.crgb == 7) o.a = saturate(o.r);
        else o.a = comb1(u.ca, opa(F(u.oa, 0), src(F(u.sa, 0), t, u.env, prim, c, ts)),
                         opa(F(u.oa, 1), src(F(u.sa, 1), t, u.env, prim, c, ts)),
                         opa(F(u.oa, 2), src(F(u.sa, 2), t, u.env, prim, c, ts))) * u.scale.y;
        break;
    }
    }
    return saturate(o);
}

#define ARGS V in [[stage_in]], constant GState& s [[buffer(0)]], \
    texture2d<float> t0 [[texture(0)]], texture2d<float> t1 [[texture(1)]], texture2d<float> t2 [[texture(2)]], texture2d<float> t3 [[texture(3)]], \
    sampler m0 [[sampler(0)]], sampler m1 [[sampler(1)]], sampler m2 [[sampler(2)]], sampler m3 [[sampler(3)]]

static float4 shade(V in, constant GState& s, texture2d<float> t0, texture2d<float> t1, texture2d<float> t2, texture2d<float> t3,
                    sampler m0, sampler m1, sampler m2, sampler m3) {
    float4 ts[4] = {float4(0), float4(0), float4(0), float4(0)};
    if (s.u[0].mode) ts[0] = t0.sample(m0, proj(in.t0), bias(s.u[0].scale.z));
    if (s.u[1].mode) ts[1] = t1.sample(m1, proj(in.t1), bias(s.u[1].scale.z));
    if (s.u[2].mode) ts[2] = t2.sample(m2, proj(in.t2), bias(s.u[2].scale.z));
    if (s.u[3].mode) ts[3] = t3.sample(m3, proj(in.t3), bias(s.u[3].scale.z));
    float4 c = in.col;
    for (int i = 0; i < 4; i++) if (s.u[i].mode) c = unit(s.u[i], ts[i], in.col, c, ts);
    if (s.flags & 1) c.rgb = saturate(c.rgb + in.spec.rgb);
    if (s.fogmode) {
        float d = abs(in.fog), f;
        if (s.fogmode == 1) f = s.fend != s.fstart ? (s.fend - d) / (s.fend - s.fstart) : (d < s.fend ? 1.0 : 0.0);
        else if (s.fogmode == 2) f = exp(-s.fdens * d);
        else { float e = s.fdens * d; f = exp(-e * e); }
        c.rgb = mix(s.fogcol.rgb, c.rgb, saturate(f));
    }
    return c;
}
#define CALL shade(in, s, t0, t1, t2, t3, m0, m1, m2, m3)
fragment float4 fs_plain(ARGS) { return CALL; }
fragment float4 fs_test(ARGS) {
    float4 c = CALL;
    uint q = uint(c.a * 255.0 + 0.5), r = uint(s.aref * 255.0 + 0.5);
    uint k = q < r ? 1 : q == r ? 2 : 4;
    if (!(s.atest & k)) discard_fragment();
    return c;
}

struct Q { float4 pos [[position]]; };
vertex Q vs_quad(uint i [[vertex_id]]) { float2 p = float2((i << 1) & 2, i & 2); return {float4(p * 2 - 1, 0, 1)}; }
fragment float4 fs_out(Q in [[stage_in]], texture2d<float> t [[texture(0)]], constant float& g [[buffer(0)]]) {
    float3 c = t.read(uint2(in.pos.xy)).rgb;
    return float4(g == 1.0 ? c : pow(c, float3(g)), 1);
}
struct R { float2 scale; int2 size; };
static uint2 at(uint2 g, constant R& r) { return uint2((float2(g.x, r.size.y - 1 - int(g.y)) + 0.5) * r.scale); }
kernel void rd_color(texture2d<float> t [[texture(0)]], device uint* o [[buffer(0)]], constant R& r [[buffer(1)]], uint2 g [[thread_position_in_grid]]) {
    if (int(g.x) >= r.size.x || int(g.y) >= r.size.y) return;
    o[g.y * r.size.x + g.x] = pack_float_to_unorm4x8(t.read(at(g, r)));
}
kernel void rd_depth(depth2d<float> t [[texture(0)]], device float* o [[buffer(0)]], constant R& r [[buffer(1)]], uint2 g [[thread_position_in_grid]]) {
    if (int(g.x) >= r.size.x || int(g.y) >= r.size.y) return;
    o[g.y * r.size.x + g.x] = t.read(at(g, r));
}
kernel void rd_depth_ms(depth2d_ms<float> t [[texture(0)]], device float* o [[buffer(0)]], constant R& r [[buffer(1)]], uint2 g [[thread_position_in_grid]]) {
    if (int(g.x) >= r.size.x || int(g.y) >= r.size.y) return;
    o[g.y * r.size.x + g.x] = t.read(at(g, r), 0);
}
)MSL";
