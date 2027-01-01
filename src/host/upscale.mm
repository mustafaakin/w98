// Presentation upscalers.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#if __has_include(<MetalFX/MetalFX.h>)
#import <MetalFX/MetalFX.h>
#define HGFX_METALFX 1
#else
#define HGFX_METALFX 0
#endif
#include "hostint.h"

namespace hgfx {

static const char* kSrc = R"MSL(
#include <metal_stdlib>
using namespace metal;
struct V { float4 pos [[position]]; float2 uv; };
struct U { float2 src; float2 scale; };  // scale = dst / src

vertex V vs(uint i [[vertex_id]]) {
    float2 p = float2((i << 1) & 2, i & 2);
    V o; o.pos = float4(p * 2 - 1, 0, 1); o.uv = float2(p.x, 1 - p.y); return o;
}
constexpr sampler lin(filter::linear, address::clamp_to_edge);
constexpr sampler pnt(filter::nearest, address::clamp_to_edge);

fragment float4 fs_nearest(V in [[stage_in]], texture2d<float> t [[texture(0)]]) {
    return float4(t.sample(pnt, in.uv).rgb, 1);
}
fragment float4 fs_linear(V in [[stage_in]], texture2d<float> t [[texture(0)]]) {
    return float4(t.sample(lin, in.uv).rgb, 1);
}
// Sharp bilinear: flat texel interiors with a one-output-pixel transition.
fragment float4 fs_sharp(V in [[stage_in]], texture2d<float> t [[texture(0)]], constant U& u [[buffer(0)]]) {
    float2 texel = in.uv * u.src;
    float2 sc = max(floor(u.scale), float2(1));
    float2 region = 0.5 - 0.5 / sc;
    float2 fl = floor(texel), d = texel - fl - 0.5;
    float2 f = (d - clamp(d, -region, region)) * sc + 0.5;
    return float4(t.sample(lin, (fl + f) / u.src).rgb, 1);
}
// Box-filtered downsample for sources larger than the target.
fragment float4 fs_down(V in [[stage_in]], texture2d<float> t [[texture(0)]], constant U& u [[buffer(0)]]) {
    float2 foot = 1.0 / u.scale;  // source texels per output pixel
    int2 n = clamp(int2(ceil(foot * 0.5)), int2(1), int2(4));
    float2 c = in.uv * u.src;
    float3 acc = 0;
    for (int y = 0; y < n.y; y++)
        for (int x = 0; x < n.x; x++) {
            float2 o = ((float2(x, y) + 0.5) / float2(n) - 0.5) * foot;
            acc += t.sample(lin, (c + o) / u.src).rgb;
        }
    return float4(acc / float(n.x * n.y), 1);
}

// Edge-adaptive upscaler: estimate local gradient direction, then apply an
// anisotropic Lanczos-like kernel stretched along the edge, clamped to the 2x2 neighbourhood.
static float lum(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
fragment float4 fs_edge(V in [[stage_in]], texture2d<float> t [[texture(0)]], constant U& u [[buffer(0)]]) {
    float2 p = in.uv * u.src - 0.5;
    float2 fl = floor(p), f = p - fl;
    int2 b = int2(fl), mx = int2(u.src) - 1;
    float3 c[16]; float l[16];
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            c[y * 4 + x] = t.read(uint2(clamp(b + int2(x - 1, y - 1), int2(0), mx))).rgb;
            l[y * 4 + x] = lum(c[y * 4 + x]);
        }
    float3 J = 0;  // structure tensor
    for (int y = 1; y < 3; y++)
        for (int x = 1; x < 3; x++) {
            int i = y * 4 + x;
            float gx = l[i + 1] - l[i - 1], gy = l[i + 4] - l[i - 4];
            float w = (x == 1 ? 1 - f.x : f.x) * (y == 1 ? 1 - f.y : f.y);
            J += w * float3(gx * gx, gx * gy, gy * gy);
        }
    float tr = J.x + J.z;
    float dd = sqrt(max((J.x - J.z) * (J.x - J.z) + 4 * J.y * J.y, 0.0));
    float coh = tr > 1e-5 ? dd / tr : 0;
    coh *= saturate(tr * 60.0);
    float ang = 0.5 * atan2(2 * J.y, J.x - J.z + 1e-9);
    float2 nrm = float2(cos(ang), sin(ang)), tan_ = float2(-nrm.y, nrm.x);
    float sa = mix(1.0, 1.35, coh), sb = mix(1.0, 0.65, coh);
    float3 acc = 0; float ws = 0;
    for (int y = 0; y < 4; y++)
        for (int x = 0; x < 4; x++) {
            float2 o = float2(x - 1, y - 1) - f;
            float2 q = float2(dot(o, nrm) * sa, dot(o, tan_) * sb);
            float r2 = min(dot(q, q), 4.0);
            // Lanczos2 approximation
            float wb = 0.4 * r2 - 1.0, wa = 0.25 * r2 - 1.0;
            float w = (1.5625 * wb * wb - 0.5625) * wa * wa;
            acc += c[y * 4 + x] * w; ws += w;
        }
    float3 lo = min(min(c[5], c[6]), min(c[9], c[10])), hi = max(max(c[5], c[6]), max(c[9], c[10]));
    return float4(clamp(acc / max(ws, 1e-4), lo, hi), 1);
}
)MSL";

enum { P_NEAREST, P_LINEAR, P_SHARP, P_DOWN, P_EDGE, P_COUNT };
static struct {
    id<MTLRenderPipelineState> p[P_COUNT];
    bool fx = false;
#if HGFX_METALFX
    id<MTLFXSpatialScaler> scaler API_AVAILABLE(macos(13.0), ios(16.0));
    id<MTLTexture> fxout;
#endif
} S;

void upscale_init() {
    id<MTLLibrary> lib = compile(kSrc, "upscale");
    if (!lib) fatal("host: cannot compile presentation shaders");
    NSString* names[P_COUNT] = {@"fs_nearest", @"fs_linear", @"fs_sharp", @"fs_down", @"fs_edge"};
    for (int i = 0; i < P_COUNT; i++) {
        MTLRenderPipelineDescriptor* d = [MTLRenderPipelineDescriptor new];
        d.vertexFunction = [lib newFunctionWithName:@"vs"];
        d.fragmentFunction = [lib newFunctionWithName:names[i]];
        d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        NSError* err = nil;
        S.p[i] = [device() newRenderPipelineStateWithDescriptor:d error:&err];
        if (!S.p[i]) fatal("host: %s", err.localizedDescription.UTF8String);
    }
#if HGFX_METALFX
    if (@available(macOS 13.0, iOS 16.0, *))
        S.fx = [MTLFXSpatialScalerDescriptor supportsDevice:device()] && !getenv("W98_NO_METALFX");
#endif
}

const char* upscale_name(Up m) {
    switch (m) {
    case Up::Off: return "off";
    case Up::Sharp: return "sharp";
    case Up::Auto: return "auto";
    case Up::AI: return "ai";
    }
    return "auto";
}
Up upscale_parse(const std::string& s) {
    if (s == "off" || s == "nearest" || s == "none") return Up::Off;
    if (s == "sharp") return Up::Sharp;
    if (s == "ai") return Up::AI;
    return Up::Auto;
}

static void blit(id<MTLCommandBuffer> cb, int pipe, id<MTLTexture> src, id<MTLTexture> dst, VRect r) {
    MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = dst;
    rp.colorAttachments[0].loadAction = MTLLoadActionClear;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 1);
    id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
    [e setRenderPipelineState:S.p[pipe]];
    [e setViewport:(MTLViewport){double(r.x), double(r.y), double(r.w), double(r.h), 0, 1}];
    float u[4] = {float(src.width), float(src.height), float(r.w) / src.width, float(r.h) / src.height};
    [e setFragmentBytes:u length:sizeof u atIndex:0];
    [e setFragmentTexture:src atIndex:0];
    [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [e endEncoding];
}

#if HGFX_METALFX
API_AVAILABLE(macos(13.0), ios(16.0))
static id<MTLTexture> metalfx(id<MTLCommandBuffer> cb, id<MTLTexture> src, int w, int h) {
    if (!S.fx) return nil;
    if (!S.scaler || S.scaler.inputWidth != src.width || S.scaler.inputHeight != src.height ||
        S.scaler.outputWidth != NSUInteger(w) || S.scaler.outputHeight != NSUInteger(h) ||
        S.scaler.colorTextureFormat != src.pixelFormat) {
        MTLFXSpatialScalerDescriptor* d = [MTLFXSpatialScalerDescriptor new];
        d.inputWidth = src.width; d.inputHeight = src.height;
        d.outputWidth = w; d.outputHeight = h;
        d.colorTextureFormat = src.pixelFormat;
        d.outputTextureFormat = MTLPixelFormatBGRA8Unorm;
        d.colorProcessingMode = MTLFXSpatialScalerColorProcessingModePerceptual;
        S.scaler = [d newSpatialScalerWithDevice:device()];
        if (!S.scaler) { S.fx = false; logf("host: MetalFX unavailable, using shader upscaler"); return nil; }
        S.fxout = make_tex(w, h, MTLPixelFormatBGRA8Unorm, S.scaler.outputTextureUsage | MTLTextureUsageShaderRead);
    }
    if ((src.usage & S.scaler.colorTextureUsage) != S.scaler.colorTextureUsage) return nil;
    S.scaler.colorTexture = src;
    S.scaler.outputTexture = S.fxout;
    S.scaler.inputContentWidth = src.width;
    S.scaler.inputContentHeight = src.height;
    [S.scaler encodeToCommandBuffer:cb];
    return S.fxout;
}
#endif

static void resample(id<MTLCommandBuffer> cb, id<MTLTexture> src, id<MTLTexture> dst, VRect r) {
    float sy = float(r.h) / src.height;
    if (int(src.width) == r.w && int(src.height) == r.h) return blit(cb, P_NEAREST, src, dst, r);
    if (sy < 0.98f) return blit(cb, P_DOWN, src, dst, r);
    if (sy < 1.1f) return blit(cb, P_LINEAR, src, dst, r);
#if HGFX_METALFX
    if (@available(macOS 13.0, iOS 16.0, *))
        if (id<MTLTexture> t = metalfx(cb, src, r.w, r.h)) return blit(cb, P_NEAREST, t, dst, r);
#endif
    blit(cb, P_EDGE, src, dst, r);
}

void upscale_encode(id<MTLCommandBuffer> cb, id<MTLTexture> src, id<MTLTexture> dst, VRect r, Up mode) {
    if (r.w <= 0 || r.h <= 0) return;
    switch (mode) {
    case Up::Off: return blit(cb, P_NEAREST, src, dst, r);
    case Up::Sharp:
        return blit(cb, r.h < int(src.height) ? P_DOWN : P_SHARP, src, dst, r);
    case Up::AI:
        // Only worth running for genuine upscales of low-resolution sources.
        if (r.h > src.height * 1.2 && src.width * src.height <= 1100000) {
            if (id<MTLTexture> t = neural_encode(cb, src)) src = t;
        }
        return resample(cb, src, dst, r);
    case Up::Auto: return resample(cb, src, dst, r);
    }
}

}  // namespace hgfx
