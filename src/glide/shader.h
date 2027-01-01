// Metal Shading Language source for the Glide pipeline, compiled at runtime.
#pragma once
static const char* kGlideShader = R"MSL(
#include <metal_stdlib>
using namespace metal;

struct Vtx { packed_float4 pos; packed_float4 col; packed_float3 t0; packed_float3 t1; uint st; uint pad; };
struct GTmu {
    uint4 comb;      // cc, cf, ac, af
    float4 lod;      // min, max, bias, split
    packed_float3 det; uint filt;
    float4 uv;
};
struct GState {
    uint flags, cc, cf, ac;
    uint af, sel, atest, aref;
    uint zmode, fogmode, fogofs, lfbofs;
    float zbias, scale; uint ckey2, pad2;
    float4 ccol, ckey, fogcol;
    int4 lfb;
    GTmu tmu[2];
};
struct U { float2 inv; float2 scale; };

constant uint F_TEX = 1, F_TMU0 = 2, F_TMU1 = 4, F_CKEY = 8, F_CKEY_TEXEL = 16, F_ITRGB = 32, F_LFB = 64,
              F_RAW = 256, F_FOGMULT = 1024, F_FOGADD = 2048, F_ZQUANT = 4096, F_ZCMPBIAS = 8192, F_CRANGE = 16384;

struct V {
    float4 pos [[position]];
    float4 col [[centroid_no_perspective]];
    float3 zw [[centroid_no_perspective]];
    float3 t0 [[centroid_no_perspective]];
    float3 t1 [[centroid_no_perspective]];
    uint st [[flat]];
};

vertex V vs_main(uint i [[vertex_id]], device const Vtx* vb [[buffer(0)]], constant U& u [[buffer(1)]]) {
    Vtx v = vb[i];
    float4 p = float4(v.pos);
    V o;
    o.pos = float4(p.x * u.inv.x - 1, 1 - p.y * u.inv.y, 0.5, 1);
    o.zw = float3(p.zw, as_type<float>(v.pad));
    o.col = float4(v.col);
    o.t0 = float3(v.t0); o.t1 = float3(v.t1);
    o.st = v.st;
    return o;
}

static float wfloat(float oow) {
    if (oow >= 1.0) return 0.0;
    if (!(oow > 1.0 / 65536.0)) return 65535.0;
    float w = 1.0 / oow;
    int e;
    float m = frexp(w, e) * 2.0;  // [1,2)
    return min((float(e - 1) + 2.0 - 2.0 / m) * 4096.0, 65535.0);
}

static bool keyed(float3 c, float3 k) { return all(abs(c - k) < 1.5 / 255.0); }

static int wrapc(int c, int n, bool cl, bool mir) {
    if (mir) { int m = c & (2 * n - 1); return m < n ? m : 2 * n - 1 - m; }
    return cl ? clamp(c, 0, n - 1) : (c & (n - 1));
}

static float4 fetch(texture2d<float> t, int2 c, int lv, uint f) {
    int w = t.get_width(lv), h = t.get_height(lv);
    return t.read(uint2(wrapc(c.x, w, f & 4, f & 64), wrapc(c.y, h, f & 8, f & 128)), lv);
}

static float4 sample_level(texture2d<float> t, float2 uv, int lv, uint f, bool lin) {
    constexpr sampler s00(filter::nearest, mip_filter::nearest, address::repeat);
    constexpr sampler s01(filter::nearest, mip_filter::nearest, s_address::clamp_to_edge, t_address::repeat);
    constexpr sampler s10(filter::nearest, mip_filter::nearest, s_address::repeat, t_address::clamp_to_edge);
    constexpr sampler s11(filter::nearest, mip_filter::nearest, address::clamp_to_edge);
    constexpr sampler l00(filter::linear, mip_filter::nearest, address::repeat);
    constexpr sampler l01(filter::linear, mip_filter::nearest, s_address::clamp_to_edge, t_address::repeat);
    constexpr sampler l10(filter::linear, mip_filter::nearest, s_address::repeat, t_address::clamp_to_edge);
    constexpr sampler l11(filter::linear, mip_filter::nearest, address::clamp_to_edge);
    uint c = (f >> 2) & 3;
    if (f & 192) {  // mirrored repeat: fold into the first period and clamp
        float2 m = 1.0 - abs(fract(uv * 0.5) * 2.0 - 1.0);
        if (f & 64) { uv.x = m.x; c |= 1; }
        if (f & 128) { uv.y = m.y; c |= 2; }
    }
    float L = float(lv);
    if (lin) {
        switch (c) {
        case 0: return t.sample(l00, uv, level(L));
        case 1: return t.sample(l01, uv, level(L));
        case 2: return t.sample(l10, uv, level(L));
        default: return t.sample(l11, uv, level(L));
        }
    }
    switch (c) {
    case 0: return t.sample(s00, uv, level(L));
    case 1: return t.sample(s01, uv, level(L));
    case 2: return t.sample(s10, uv, level(L));
    default: return t.sample(s11, uv, level(L));
    }
}

// Bilinear filtering that excludes chroma-keyed texels.
static float4 sample_keyed(texture2d<float> t, float2 uv, int lv, uint f, float3 key, thread bool& kill) {
    float2 p = uv * float2(t.get_width(lv), t.get_height(lv)) - 0.5;
    float2 fl = floor(p), fr = p - fl;
    int2 b = int2(fl);
    float4 acc = 0; float cov = 0;
    for (int i = 0; i < 4; i++) {
        int2 o = int2(i & 1, i >> 1);
        float w = (o.x ? fr.x : 1 - fr.x) * (o.y ? fr.y : 1 - fr.y);
        float4 c = fetch(t, b + o, lv, f);
        if (!keyed(c.rgb, key)) { acc += c * w; cov += w; }
    }
    if (cov < 0.5) { kill = true; return float4(key, 0); }
    return acc / cov;
}

static float3 comb3(uint bits, float3 f, float3 loc, float3 oth, float la) {
    float3 r = (bits & 1) ? float3(0) : oth;
    if (bits & 2) r -= loc;
    r *= f;
    if (bits & 4) r += loc;
    if (bits & 8) r += la;
    r = saturate(r);
    return (bits & 16) ? 1 - r : r;
}
static float comb1(uint bits, float f, float loc, float oth) {
    float r = (bits & 1) ? 0.0 : oth;
    if (bits & 2) r -= loc;
    r *= f;
    if (bits & 12) r += loc;
    r = saturate(r);
    return (bits & 16) ? 1 - r : r;
}
static float3 tfac(uint fac, float4 loc, float oa, float det, float lf) {
    float3 f = 0;
    switch (fac & 7) {
    case 1: f = loc.rgb; break;
    case 2: f = oa; break;
    case 3: f = loc.a; break;
    case 4: f = det; break;
    case 5: f = lf; break;
    }
    return (fac & 8) ? 1 - f : f;
}

static float2 proj(float3 t, float2 sc) {
    float w = abs(t.z) > 1e-20 ? t.z : 1e-20;
    return t.xy / w * sc;
}
// Absolute Glide LOD (0 = 256 texels across) for the current pixel.
static float lod_of(float2 uv, float2 sc) {
    float2 g = uv / sc;
    float2 dx = dfdx(g), dy = dfdy(g);
    float r = max(dot(dx, dx), dot(dy, dy));
    return r > 1e-12 ? 0.5 * log2(r) : -20.0;
}

constant uint K_flags [[function_constant(0)]];
constant uint K_cc [[function_constant(1)]];
constant uint K_cf [[function_constant(2)]];
constant uint K_ac [[function_constant(3)]];
constant uint K_af [[function_constant(4)]];
constant uint K_sel [[function_constant(5)]];
constant uint K_atest [[function_constant(6)]];
constant uint K_zmode [[function_constant(7)]];
constant uint K_fogmode [[function_constant(8)]];
constant uint K_cc0 [[function_constant(9)]];
constant uint K_cf0 [[function_constant(10)]];
constant uint K_ac0 [[function_constant(11)]];
constant uint K_af0 [[function_constant(12)]];
constant uint K_filt0 [[function_constant(13)]];
constant uint K_split0 [[function_constant(14)]];
constant uint K_cc1 [[function_constant(15)]];
constant uint K_cf1 [[function_constant(16)]];
constant uint K_ac1 [[function_constant(17)]];
constant uint K_af1 [[function_constant(18)]];
constant uint K_filt1 [[function_constant(19)]];
constant uint K_split1 [[function_constant(20)]];
// The parts of GState that select code paths. Specialized pipelines fix them at compile time.
struct Cfg { uint flags, cc, cf, ac, af, sel, atest, zmode, fogmode; uint4 comb[2]; uint filt[2]; bool split[2]; };
static float4 tmu(device const GTmu& m, uint4 comb, uint filt, bool split, texture2d<float> t, float2 uv, float rawlod, bool use, float4 oth,
                  bool ck, float3 key, thread bool& kill) {
    float4 loc = 0;
    float det = 0, lf = 0;
    if (use) {
        uint f = filt;
        float lod = rawlod + m.lod.z;
        bool lin = lod > m.lod.x ? (f & 1) : (f & 2);
        det = clamp((m.det.x - lod) * m.det.y, 0.0, m.det.z);
        float L = (f & 16) ? clamp(lod, m.lod.x, m.lod.y) : m.lod.x;
        int base = int(m.lod.x);
        int lv = int(L);
        lf = L - float(lv);
        if (split) {
            int odd = lv & 1;
            bool isodd = m.lod.w == 2;
            if (odd) lf = 1 - lf;
            if (bool(odd) != isodd) lv = (lv + 1 <= int(m.lod.y)) ? lv + 1 : max(lv - 1, base);
        }
        lv -= base;
        if (ck && lin) loc = sample_keyed(t, uv, lv, f, key, kill);
        else if ((f & 32) && (f & 16) && m.lod.w == 0 && lv + base < int(m.lod.y))
            loc = mix(sample_level(t, uv, lv, f, lin), sample_level(t, uv, lv + 1, f, lin), lf);
        else loc = sample_level(t, uv, lv, f, lin);
    }
    float4 o;
    o.rgb = comb3(comb.x, tfac(comb.y, loc, oth.a, det, lf), loc.rgb, oth.rgb, loc.a);
    o.a = comb1(comb.z, tfac(comb.w, loc.aaaa, oth.a, det, lf).x, loc.a, oth.a);
    return o;
}

static float3 cfac(uint fac, float3 loc, float oa, float la, float4 tex) {
    float3 f = 0;
    switch (fac & 7) {
    case 1: f = loc; break;
    case 2: f = oa; break;
    case 3: f = la; break;
    case 4: f = tex.a; break;
    case 5: f = tex.rgb; break;
    }
    return (fac & 8) ? 1 - f : f;
}

struct Out { float4 c; float3 pre; float z; };

static Cfg cfg_of(device const GState& s) {
    Cfg k;
    k.flags = s.flags;
    k.cc = s.cc;
    k.cf = s.cf;
    k.ac = s.ac;
    k.af = s.af;
    k.sel = s.sel;
    k.atest = s.atest;
    k.zmode = s.zmode;
    k.fogmode = s.fogmode;
    for (int i = 0; i < 2; i++) { k.comb[i] = s.tmu[i].comb; k.filt[i] = s.tmu[i].filt; k.split[i] = s.tmu[i].lod.w != 0; }
    return k;
}
static Cfg cfg_k() {
    Cfg k;
    k.flags = K_flags;
    k.cc = K_cc;
    k.cf = K_cf;
    k.ac = K_ac;
    k.af = K_af;
    k.sel = K_sel;
    k.atest = K_atest;
    k.zmode = K_zmode;
    k.fogmode = K_fogmode;
    k.comb[0] = uint4(K_cc0, K_cf0, K_ac0, K_af0); k.filt[0] = K_filt0; k.split[0] = K_split0 != 0;
    k.comb[1] = uint4(K_cc1, K_cf1, K_ac1, K_af1); k.filt[1] = K_filt1; k.split[1] = K_split1 != 0;
    return k;
}

static Out shade(Cfg k, V in, device const GState* states, device const float* fog, device const uint2* lfb,
                 constant U& u, texture2d<float> t0, texture2d<float> t1) {
    device const GState& s = states[in.st];
    Out o;
    uint fl = k.flags;
    float4 it = in.col;
    float zraw = in.zw.x, oow = in.zw.y;

    // Derivatives first, outside divergent control flow.
    float2 uv0 = proj(in.t0, s.tmu[0].uv.xy), uv1 = proj(in.t1, s.tmu[1].uv.xy);
    float l0 = lod_of(uv0, s.tmu[0].uv.xy), l1 = lod_of(uv1, s.tmu[1].uv.xy);

    if (fl & F_LFB) {
        int2 p = clamp(int2(floor(in.pos.xy / u.scale)) - s.lfb.xy, int2(0), s.lfb.zw - 1);
        uint2 px = lfb[s.lfbofs + p.y * s.lfb.z + p.x];
        if (!(px.y & 0x10000)) discard_fragment();
        it = unpack_unorm4x8_to_float(px.x).zyxw;
        zraw = float(px.y & 0xffff);
    }
    if (fl & F_RAW) {
        o.c = it; o.pre = it.rgb; o.z = zraw / 65536.0;
        return o;
    }
    it = saturate(it);
    float z = clamp(zraw, 0.0, 65535.0);

    float4 tex = 0;
    bool kill = false;
    if (fl & F_TEX) {
        bool ck = fl & F_CKEY_TEXEL;
        bool c1 = ck && !(fl & F_TMU0);
        tex = tmu(s.tmu[1], k.comb[1], k.filt[1], k.split[1], t1, uv1, l1, fl & F_TMU1, float4(0), c1, s.ckey.rgb, kill);
        tex = tmu(s.tmu[0], k.comb[0], k.filt[0], k.split[0], t0, uv0, l0, fl & F_TMU0, tex, ck && !c1, s.ckey.rgb, kill);
    }

    uint cl = k.sel & 3, co = (k.sel >> 2) & 3, al = (k.sel >> 4) & 3, ao = (k.sel >> 6) & 3;
    float3 cloc = cl == 0 ? it.rgb : s.ccol.rgb;
    if (fl & F_ITRGB) cloc = tex.a >= 0.5 ? s.ccol.rgb : it.rgb;
    float3 coth = co == 0 ? it.rgb : co == 1 ? tex.rgb : s.ccol.rgb;
    float aloc = al == 0 ? it.a : al == 2 ? floor(z / 256.0) / 255.0 : s.ccol.a;
    float aoth = ao == 0 ? it.a : ao == 1 ? tex.a : s.ccol.a;

    if (fl & F_CKEY) {
        if (fl & F_CRANGE) {
            float3 hi = unpack_unorm4x8_to_float(s.ckey2).zyx;
            if (all(coth >= s.ckey.rgb - 0.5 / 255.0) && all(coth <= hi + 0.5 / 255.0)) discard_fragment();
        } else if (fl & F_CKEY_TEXEL ? kill : keyed(coth, s.ckey.rgb)) discard_fragment();
    }
    float3 c = comb3(k.cc, cfac(k.cf, cloc, aoth, aloc, tex), cloc, coth, aloc);
    float a = comb1(k.ac, cfac(k.af, float3(aloc), aoth, aloc, tex).x, aloc, aoth);

    if (k.atest != 7) {
        uint q = uint(a * 255.0 + 0.5);
        uint r = q < s.aref ? 1 : q == s.aref ? 2 : 4;
        if (!(k.atest & r)) discard_fragment();
    }

    o.pre = c;
    float wf = (k.zmode == 2 || k.fogmode == 2) ? wfloat(oow) : 0.0;
    if (k.fogmode) {
        float f;
        if (k.fogmode == 1) f = it.a;
        else if (k.fogmode == 3) f = floor(z / 256.0) / 255.0;
        else {
            float fi = (k.fogmode == 4 ? wfloat(in.zw.z) : wf) / 1024.0;
            int i = min(int(fi), 63), j = min(i + 1, 63);
            f = mix(fog[s.fogofs + i], fog[s.fogofs + j], fi - float(i));
        }
        float3 fc = (fl & F_FOGADD) ? float3(0) : s.fogcol.rgb;
        float3 cc = (fl & F_FOGMULT) ? float3(0) : c;
        c = mix(cc, fc, f);
    }
    o.c = float4(c, a);

    float d = (fl & F_LFB) ? z : (k.zmode == 2 ? wf : z);
    if (fl & F_ZCMPBIAS) d = s.zbias;
    else if (!(fl & F_LFB)) d = clamp(d + s.zbias, 0.0, 65535.0);
    if (fl & F_ZQUANT) d = floor(d);
    o.z = d / 65536.0;
    return o;
}

#define ARGS V in [[stage_in]], device const GState* st [[buffer(0)]], device const float* fog [[buffer(1)]], \
    device const uint2* lfb [[buffer(2)]], constant U& u [[buffer(3)]], \
    texture2d<float> t0 [[texture(0)]], texture2d<float> t1 [[texture(1)]]
#define CALL shade(cfg_of(st[in.st]), in, st, fog, lfb, u, t0, t1)

struct O1 { float4 c [[color(0)]]; };
struct O2 { float4 c [[color(0)]]; float z [[depth(any)]]; };
struct O3 { float4 c [[color(0), index(0)]]; float4 p [[color(0), index(1)]]; };
struct O4 { float4 c [[color(0), index(0)]]; float4 p [[color(0), index(1)]]; float z [[depth(any)]]; };
fragment O1 fs0(ARGS) { Out o = CALL; return {o.c}; }
fragment O2 fs1(ARGS) { Out o = CALL; return {o.c, o.z}; }
fragment O3 fs2(ARGS) { Out o = CALL; return {o.c, float4(o.pre, 1)}; }
fragment O4 fs3(ARGS) { Out o = CALL; return {o.c, float4(o.pre, 1), o.z}; }
#define CALLS shade(cfg_k(), in, st, fog, lfb, u, t0, t1)
fragment O1 fss0(ARGS) { Out o = CALLS; return {o.c}; }
fragment O2 fss1(ARGS) { Out o = CALLS; return {o.c, o.z}; }
fragment O3 fss2(ARGS) { Out o = CALLS; return {o.c, float4(o.pre, 1)}; }
fragment O4 fss3(ARGS) { Out o = CALLS; return {o.c, float4(o.pre, 1), o.z}; }

// ---- utility passes ----
struct Q { float4 pos [[position]]; };
vertex Q vs_quad(uint i [[vertex_id]]) {
    float2 p = float2((i << 1) & 2, i & 2);
    return {float4(p * 2 - 1, 0, 1)};
}
fragment float4 fs_gamma(Q in [[stage_in]], texture2d<float> t [[texture(0)]], constant float& g [[buffer(0)]]) {
    return float4(pow(t.read(uint2(in.pos.xy)).rgb, float3(g)), 1);
}
struct R { float2 scale; int2 size; };
kernel void rd_color(texture2d<float> t [[texture(0)]], device uint* o [[buffer(0)]], constant R& r [[buffer(1)]], uint2 g [[thread_position_in_grid]]) {
    if (int(g.x) >= r.size.x || int(g.y) >= r.size.y) return;
    o[g.y * r.size.x + g.x] = pack_float_to_unorm4x8(t.read(uint2((float2(g) + 0.5) * r.scale)).zyxw);
}
kernel void rd_depth(depth2d<float> t [[texture(0)]], device ushort* o [[buffer(0)]], constant R& r [[buffer(1)]], uint2 g [[thread_position_in_grid]]) {
    if (int(g.x) >= r.size.x || int(g.y) >= r.size.y) return;
    o[g.y * r.size.x + g.x] = ushort(min(t.read(uint2((float2(g) + 0.5) * r.scale)) * 65536.0, 65535.0));
}
kernel void rd_depth_ms(depth2d_ms<float> t [[texture(0)]], device ushort* o [[buffer(0)]], constant R& r [[buffer(1)]], uint2 g [[thread_position_in_grid]]) {
    if (int(g.x) >= r.size.x || int(g.y) >= r.size.y) return;
    o[g.y * r.size.x + g.x] = ushort(min(t.read(uint2((float2(g) + 0.5) * r.scale), 0) * 65536.0, 65535.0));
}
)MSL";
