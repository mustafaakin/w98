// Metal backend for Direct3D. Draws are recorded on the CPU and encoded in batches.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "gpu.h"
#include "shader.h"
#include "host/hostint.h"
#include "host/gstat.h"
#include <unordered_map>
#include <array>
#include <map>

using hgfx::device;
using hgfx::queue;

namespace gpu {

struct Target {
    int w, h, iw, ih, samples;
    bool depth, stale = false;
    id<MTLTexture> col, res;
    Target* scratch = nullptr;
    float sx() const { return float(iw) / w; }
    float sy() const { return float(ih) / h; }
};

namespace {
struct Q { float dst[4], src[4], col[4], z; u32 mode; float scale[2]; };
enum Kind { K_DRAW, K_CLEAR, K_COPY, K_DEPTH, K_RESOLVE };
struct Cmd {
    Kind k = K_DRAW;
    Target *c = nullptr, *d = nullptr;
    Key key{};
    u32 first = 0, count = 0;
    u32 flags = 0, stencil = 0;
    Q q{};
    id<MTLTexture> src;
    Target* from = nullptr;
    bool full = false;
};
struct Ring { id<MTLBuffer> buf; id<MTLCommandBuffer> cb; };

struct {
    id<MTLLibrary> lib;
    id<MTLFunction> vs, fs, fsw, vq, ffill, fcopy, fdepth;
    std::unordered_map<u32, id<MTLRenderPipelineState>> pipes;
    std::unordered_map<u64, id<MTLDepthStencilState>> ds;
    std::unordered_map<u32, id<MTLSamplerState>> samp;
    id<MTLRenderPipelineState> gamma;
    id<MTLComputePipelineState> rdc, rdd, rddms;
    id<MTLTexture> dummy, out;
    id<MTLBuffer> rb;
    Ring ring[6];
    int ri = 0;
    std::vector<Vtx> v;
    std::vector<FState> st;
    std::vector<u32> spec;   // specialization id per state, 0 = ubershader
    std::map<std::array<u32, 18>, u32> specid;
    std::vector<std::array<u32, 18>> specs{1};
    std::unordered_map<u64, id<MTLRenderPipelineState>> spipes;
    std::vector<Cmd> cmd;
    std::vector<void*> dead;
    std::vector<Target*> deadt;
    Target *cur = nullptr, *curd = nullptr;
    int msaa = 1;
    bool tried = false, ok = false;
} R;

const MTLPixelFormat CF = MTLPixelFormatBGRA8Unorm, DF = MTLPixelFormatDepth32Float_Stencil8;

id<MTLComputePipelineState> cpipe(NSString* n) {
    NSError* e = nil;
    id<MTLComputePipelineState> p = [device() newComputePipelineStateWithFunction:[R.lib newFunctionWithName:n] error:&e];
    if (!p) logf("d3d: %s", e.localizedDescription.UTF8String);
    return p;
}

MTLBlendFactor bf(u32 f) {
    switch (f) {
    case 1: return MTLBlendFactorZero;
    case 2: return MTLBlendFactorOne;
    case 3: return MTLBlendFactorSourceColor;
    case 4: return MTLBlendFactorOneMinusSourceColor;
    case 5: return MTLBlendFactorSourceAlpha;
    case 6: return MTLBlendFactorOneMinusSourceAlpha;
    case 7: return MTLBlendFactorDestinationAlpha;
    case 8: return MTLBlendFactorOneMinusDestinationAlpha;
    case 9: return MTLBlendFactorDestinationColor;
    case 10: return MTLBlendFactorOneMinusDestinationColor;
    case 11: return MTLBlendFactorSourceAlphaSaturated;
    }
    return MTLBlendFactorOne;
}

// kind: 0 main, 1 wbuf, 2 fill, 3 copy, 4 depth-only upload, 5 fill without color
id<MTLRenderPipelineState> pipe(u32 kind, u32 blend, int samples) {
    u32 k = kind | samples << 4 | blend << 12;
    auto it = R.pipes.find(k);
    if (it != R.pipes.end()) return it->second;
    MTLRenderPipelineDescriptor* p = [MTLRenderPipelineDescriptor new];
    p.rasterSampleCount = samples;
    p.depthAttachmentPixelFormat = DF;
    p.stencilAttachmentPixelFormat = DF;
    auto* c = p.colorAttachments[0];
    c.pixelFormat = CF;
    switch (kind) {
    case 0: p.vertexFunction = R.vs; p.fragmentFunction = R.fs; break;
    case 1: p.vertexFunction = R.vs; p.fragmentFunction = R.fsw; break;
    case 2: p.vertexFunction = R.vq; p.fragmentFunction = R.ffill; break;
    case 3: p.vertexFunction = R.vq; p.fragmentFunction = R.fcopy; break;
    case 4: p.vertexFunction = R.vq; p.fragmentFunction = R.fdepth; c.pixelFormat = MTLPixelFormatInvalid; break;
    case 5: p.vertexFunction = R.vq; p.fragmentFunction = R.ffill; c.writeMask = MTLColorWriteMaskNone; break;
    }
    if (blend) {
        c.blendingEnabled = YES;
        c.sourceRGBBlendFactor = c.sourceAlphaBlendFactor = bf(blend & 255);
        c.destinationRGBBlendFactor = c.destinationAlphaBlendFactor = bf(blend >> 8 & 255);
    }
    id<MTLRenderPipelineState> ps;
    hgfx::main_stack([&] {
        NSError* e = nil;
        ps = [device() newRenderPipelineStateWithDescriptor:p error:&e];
        if (!ps) logf("d3d: pipeline %x: %s", k, e.localizedDescription.UTF8String);
    });
    R.pipes[k] = ps;
    return ps;
}

static bool uses1(u32 o) { return o != 3; }
static bool uses2(u32 o) { return o != 2 && o != 17; }
// Finds or assigns the specialized shader for a state.
u32 specialize(const FState& s) {
    if (s.nst > 2) return 0;
    std::array<u32, 18> k{};
    k[0] = s.nst; k[1] = s.flags; k[2] = s.afunc; k[3] = s.flags & FF_FOG ? s.fogmode : 0;
    for (u32 i = 0; i < s.nst; i++) {
        const Stage& g = s.s[i]; u32* o = &k[4 + 7 * i];
        o[0] = g.cop; o[1] = uses1(g.cop) ? g.ca1 & 0x3f : 0; o[2] = uses2(g.cop) ? g.ca2 & 0x3f : 0;
        if (g.cop != 24 && g.aop > 1) { o[3] = g.aop; o[4] = uses1(g.aop) ? g.aa1 & 0x3f : 0; o[5] = uses2(g.aop) ? g.aa2 & 0x3f : 0; }
        if (g.flags & SF_TEX) o[6] = g.flags | (g.bias != 0 || g.minlod != 0 ? 16 : 0);
    }
    auto it = R.specid.find(k);
    if (it != R.specid.end()) return it->second;
    u32 id = 0;
    if (R.specs.size() < 256) { id = u32(R.specs.size()); R.specs.push_back(k); }
    return R.specid[k] = id;
}
id<MTLRenderPipelineState> spipe(u32 sp, u32 blend, int samples) {
    if (!sp) return pipe(0, blend, samples);
    u64 k = u64(sp) << 32 | blend << 8 | samples;
    auto it = R.spipes.find(k);
    if (it != R.spipes.end()) return it->second;
    id<MTLRenderPipelineState> ps;
    hgfx::main_stack([&] {
        MTLFunctionConstantValues* v = [MTLFunctionConstantValues new];
        for (int i = 0; i < 18; i++) [v setConstantValue:&R.specs[sp][i] type:MTLDataTypeUInt atIndex:i];
        NSError* e = nil;
        id<MTLFunction> fn = [R.lib newFunctionWithName:@"fs_spec" constantValues:v error:&e];
        if (!fn) { logf("d3d: %s", e.localizedDescription.UTF8String); return; }
        MTLRenderPipelineDescriptor* p = [MTLRenderPipelineDescriptor new];
        p.rasterSampleCount = samples;
        p.depthAttachmentPixelFormat = DF; p.stencilAttachmentPixelFormat = DF;
        p.vertexFunction = R.vs; p.fragmentFunction = fn;
        auto* c = p.colorAttachments[0];
        c.pixelFormat = CF;
        if (blend) {
            c.blendingEnabled = YES;
            c.sourceRGBBlendFactor = c.sourceAlphaBlendFactor = bf(blend & 255);
            c.destinationRGBBlendFactor = c.destinationAlphaBlendFactor = bf(blend >> 8 & 255);
        }
        ps = [device() newRenderPipelineStateWithDescriptor:p error:&e];
        if (!ps) logf("d3d: pipeline %llx: %s", (unsigned long long)k, e.localizedDescription.UTF8String);
    });
    if (!ps) ps = pipe(0, blend, samples);
    return R.spipes[k] = ps;
}

MTLCompareFunction cf(u32 f) { return f >= 1 && f <= 8 ? MTLCompareFunction(f - 1) : MTLCompareFunctionAlways; }
MTLStencilOperation so(u32 o) {
    static const MTLStencilOperation m[] = {MTLStencilOperationKeep, MTLStencilOperationKeep, MTLStencilOperationZero,
        MTLStencilOperationReplace, MTLStencilOperationIncrementClamp, MTLStencilOperationDecrementClamp,
        MTLStencilOperationInvert, MTLStencilOperationIncrementWrap, MTLStencilOperationDecrementWrap};
    return o <= 8 ? m[o] : MTLStencilOperationKeep;
}
id<MTLDepthStencilState> dstate(u32 d, u32 s) {
    if (!(d & 32)) s = 0;
    u64 k = u64(d) << 32 | s;
    auto it = R.ds.find(k);
    if (it != R.ds.end()) return it->second;
    MTLDepthStencilDescriptor* x = [MTLDepthStencilDescriptor new];
    x.depthCompareFunction = cf(d & 15);
    x.depthWriteEnabled = (d & 16) != 0;
    if (d & 32) {
        MTLStencilDescriptor* t = [MTLStencilDescriptor new];
        t.stencilFailureOperation = so(s & 15);
        t.depthFailureOperation = so(s >> 4 & 15);
        t.depthStencilPassOperation = so(s >> 8 & 15);
        t.stencilCompareFunction = cf(s >> 12 & 15);
        t.readMask = s >> 16 & 255;
        t.writeMask = s >> 24;
        x.frontFaceStencil = t; x.backFaceStencil = t;
    }
    return R.ds[k] = [device() newDepthStencilStateWithDescriptor:x];
}

MTLSamplerAddressMode am(u32 a) {
    static bool ext = [device() supportsFamily:MTLGPUFamilyApple7];
    if (!ext && a == 4) return MTLSamplerAddressModeClampToZero;
    if (!ext && a == 5) return MTLSamplerAddressModeClampToEdge;
    switch (a) {
    case 2: return MTLSamplerAddressModeMirrorRepeat;
    case 3: return MTLSamplerAddressModeClampToEdge;
    case 4: return MTLSamplerAddressModeClampToBorderColor;
    case 5: return MTLSamplerAddressModeMirrorClampToEdge;
    }
    return MTLSamplerAddressModeRepeat;
}
id<MTLSamplerState> sstate(u32 k) {
    auto it = R.samp.find(k);
    if (it != R.samp.end()) return it->second;
    MTLSamplerDescriptor* d = [MTLSamplerDescriptor new];
    d.magFilter = k & 1 ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    d.minFilter = k & 2 ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    u32 mip = k >> 2 & 3;
    d.mipFilter = mip == 2 ? MTLSamplerMipFilterLinear : mip == 1 ? MTLSamplerMipFilterNearest : MTLSamplerMipFilterNotMipmapped;
    d.sAddressMode = am(k >> 4 & 7);
    d.tAddressMode = am(k >> 7 & 7);
    d.maxAnisotropy = std::clamp<u32>(k >> 10 & 31, 1, 16);
    u32 b = k >> 15 & 3;
    if (d.sAddressMode == MTLSamplerAddressModeClampToBorderColor || d.tAddressMode == MTLSamplerAddressModeClampToBorderColor) d.borderColor = b == 2 ? MTLSamplerBorderColorOpaqueWhite : b == 1 ? MTLSamplerBorderColorOpaqueBlack : MTLSamplerBorderColorTransparentBlack;
    return R.samp[k] = [device() newSamplerStateWithDescriptor:d];
}

id<MTLTexture> mk(int w, int h, MTLPixelFormat f, int samples) {
    MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:w height:h mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    d.storageMode = MTLStorageModePrivate;
    if (samples > 1) { d.textureType = MTLTextureType2DMultisample; d.sampleCount = samples; }
    return [device() newTextureWithDescriptor:d];
}

void resolve(id<MTLCommandBuffer> cb, Target* t) {
    if (!t || t->depth || t->samples == 1 || !t->stale) return;
    MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
    auto* a = rp.colorAttachments[0];
    a.texture = t->col; a.loadAction = MTLLoadActionLoad;
    a.resolveTexture = t->res; a.storeAction = MTLStoreActionStoreAndMultisampleResolve;
    [[cb renderCommandEncoderWithDescriptor:rp] endEncoding]; gstat::add(gstat::RESOLVE);
    t->stale = false;
}

Target* scratch(Target* c) {
    if (!c->scratch) {
        auto* d = new Target{c->w, c->h, c->iw, c->ih, c->samples, true};
        d->col = mk(c->iw, c->ih, DF, c->samples);
        c->scratch = d;
    }
    return c->scratch;
}

void ndc(Target* t, int x, int y, int w, int h, float* o) {
    o[0] = 2.f * x / t->w - 1; o[1] = 1 - 2.f * y / t->h;
    o[2] = 2.f * (x + w) / t->w - 1; o[3] = 1 - 2.f * (y + h) / t->h;
}
void rgba(u32 c, float* o) { o[0] = (c >> 16 & 255) / 255.f; o[1] = (c >> 8 & 255) / 255.f; o[2] = (c & 255) / 255.f; o[3] = (c >> 24) / 255.f; }

MTLScissorRect scissor(Target* t, const int* s) {
    int x0 = std::clamp(int(lroundf(s[0] * t->sx())), 0, t->iw), y0 = std::clamp(int(lroundf(s[1] * t->sy())), 0, t->ih);
    int x1 = std::clamp(int(lroundf((s[0] + s[2]) * t->sx())), x0, t->iw), y1 = std::clamp(int(lroundf((s[1] + s[3]) * t->sy())), y0, t->ih);
    return {NSUInteger(x0), NSUInteger(y0), NSUInteger(x1 - x0), NSUInteger(y1 - y0)};
}

id<MTLTexture> up_tex(int w, int h, MTLPixelFormat f, const void* px) {
    id<MTLTexture> t = hgfx::make_tex(w, h, f, MTLTextureUsageShaderRead, MTLStorageModeShared);
    [t replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:px bytesPerRow:w * 4];
    return t;
}
}  // namespace

bool init() {
    if (R.tried) return R.ok;
    R.tried = true;
    host_mtl_device();
    hgfx::main_stack([&] {
        @autoreleasepool {
            R.lib = hgfx::compile(kD3DShader, "d3d");
            if (!R.lib) return;
            R.vs = [R.lib newFunctionWithName:@"vs_main"];
            R.fs = [R.lib newFunctionWithName:@"fs_main"];
            R.fsw = [R.lib newFunctionWithName:@"fs_wbuf"];
            R.vq = [R.lib newFunctionWithName:@"vs_q"];
            R.ffill = [R.lib newFunctionWithName:@"fs_fill"];
            R.fcopy = [R.lib newFunctionWithName:@"fs_copy"];
            R.fdepth = [R.lib newFunctionWithName:@"fs_depth"];
            MTLRenderPipelineDescriptor* d = [MTLRenderPipelineDescriptor new];
            d.vertexFunction = R.vq;
            d.fragmentFunction = [R.lib newFunctionWithName:@"fs_gamma"];
            d.colorAttachments[0].pixelFormat = CF;
            R.gamma = [device() newRenderPipelineStateWithDescriptor:d error:nil];
            R.rdc = cpipe(@"rd_color"); R.rdd = cpipe(@"rd_depth"); R.rddms = cpipe(@"rd_depth_ms");
            u32 w = 0xffffffff;
            R.dummy = up_tex(1, 1, CF, &w);
            R.ok = R.gamma && R.rdc && R.rdd && R.rddms;
        }
    });
    int m = cfg.msaa >= 8 ? 8 : cfg.msaa >= 4 ? 4 : cfg.msaa >= 2 ? 2 : 1;
    while (m > 1 && ![device() supportsTextureSampleCount:m]) m /= 2;
    R.msaa = m;
    return R.ok;
}

Target* target(int w, int h, bool depth, bool scaled) {
    if (!init()) return nullptr;
    @autoreleasepool {
        float s = 1;
        if (scaled) {
            s = cfg.scale;
            if (s <= 0) {
                int sw = g_screen_w > 0 ? g_screen_w : w, sh = g_screen_h > 0 ? g_screen_h : h;
                if (cfg.headless || hgfx::is_headless()) s = 3;
                else {
                    int dw, dh; host_display_size(dw, dh);
                    s = std::max(1.f, std::min(float(dw) / sw, float(dh) / sh));
                }
            }
        }
        s = std::min(s, 8192.f / std::max(w, h));
        auto* t = new Target{w, h, std::max(1, int(lroundf(w * s))), std::max(1, int(lroundf(h * s))), R.msaa, depth};
        if (depth) t->col = mk(t->iw, t->ih, DF, t->samples);
        else {
            t->res = mk(t->iw, t->ih, CF, 1);
            t->col = t->samples > 1 ? mk(t->iw, t->ih, CF, t->samples) : t->res;
        }
        if (!t->col) { delete t; return nullptr; }
        if (depth) {
            Cmd c; c.k = K_CLEAR; c.d = t; c.flags = 6; c.q.z = 1;
            R.cmd.push_back(c);
        }
        return t;
    }
}
void target_free(Target* t) {
    if (!t) return;
    if (R.cur == t) R.cur = nullptr;
    if (R.curd == t) R.curd = nullptr;
    R.deadt.push_back(t);
    if (R.cmd.empty()) flush(false);
}
void target_size(Target* t, int& w, int& h) { w = t->iw; h = t->ih; }

void* tex(int w, int h, int levels, const u32* const* data) {
    gstat::add(gstat::TEX); gstat::add(gstat::TEXPX, w * h);
    @autoreleasepool {
        MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:CF width:w height:h mipmapped:NO];
        d.mipmapLevelCount = levels;
        d.usage = MTLTextureUsageShaderRead;
        d.storageMode = MTLStorageModeShared;
        id<MTLTexture> t = [device() newTextureWithDescriptor:d];
        if (!t) return nullptr;
        for (int l = 0; l < levels; l++) {
            int lw = std::max(1, w >> l), lh = std::max(1, h >> l);
            [t replaceRegion:MTLRegionMake2D(0, 0, lw, lh) mipmapLevel:l withBytes:data[l] bytesPerRow:lw * 4];
        }
        return (__bridge_retained void*)t;
    }
}
void tex_free(void* t) {
    if (!t) return;
    if (R.cmd.empty()) CFRelease(t); else R.dead.push_back(t);
}
void* target_tex(Target* t) {
    if (t->samples > 1) {
        bool pend = t->stale;
        for (auto& c : R.cmd) if (c.c == t) { pend = true; break; }
        if (pend) { Cmd c; c.k = K_RESOLVE; c.from = t; R.cmd.push_back(c); }
    }
    return (__bridge void*)t->res;
}

void bind(Target* c, Target* d) {
    R.cur = c;
    R.curd = d && d->iw >= c->iw && d->ih >= c->ih ? d : nullptr;
}
u32 state(const FState& s) {
    if (!R.st.empty() && !memcmp(&R.st.back(), &s, sizeof s)) return u32(R.st.size() - 1);
    R.st.push_back(s);
    R.spec.push_back(specialize(s));
    return u32(R.st.size() - 1);
}
void reserve(int n) { if (R.v.size() + n > (1u << 20)) flush(false); }
Vtx* verts(const Key& k, int n) {
    size_t at = R.v.size();
    if (!R.cmd.empty() && R.cmd.back().k == K_DRAW && R.cmd.back().c == R.cur && R.cmd.back().d == R.curd && !memcmp(&R.cmd.back().key, &k, sizeof k) && R.cmd.back().flags == R.spec.back())
        R.cmd.back().count += n;
    else {
        Cmd c; c.c = R.cur; c.d = R.curd; c.key = k; c.first = u32(at); c.count = n; c.flags = R.spec.empty() ? 0 : R.spec.back();
        R.cmd.push_back(c);
    }
    R.v.resize(at + n);
    return &R.v[at];
}

void clear(int x, int y, int w, int h, u32 flags, u32 argb, float z, u32 stencil) {
    if (!R.cur) return;
    if (!R.curd) flags &= 1;
    if (!flags) return;
    Cmd c; c.k = K_CLEAR; c.c = R.cur; c.d = R.curd; c.flags = flags; c.stencil = stencil;
    c.full = x <= 0 && y <= 0 && x + w >= R.cur->w && y + h >= R.cur->h;
    ndc(R.cur, x, y, w, h, c.q.dst);
    rgba(argb, c.q.col);
    c.q.z = std::clamp(z, 0.f, 1.f);
    R.cmd.push_back(c);
}

void fill(Target* t, int x, int y, int w, int h, u32 argb) {
    Cmd c; c.k = K_CLEAR; c.c = t; c.d = t == R.cur ? R.curd : nullptr; c.flags = 1;
    c.full = x <= 0 && y <= 0 && x + w >= t->w && y + h >= t->h;
    ndc(t, x, y, w, h, c.q.dst); rgba(argb, c.q.col);
    R.cmd.push_back(c);
}
void clear_depth(Target* d, int x, int y, int w, int h, float z) {
    Cmd c; c.k = K_CLEAR; c.d = d; c.flags = 2; c.q.z = std::clamp(z, 0.f, 1.f);
    c.full = x <= 0 && y <= 0 && x + w >= d->w && y + h >= d->h;
    if (!c.full) {
        if (R.cur && R.curd == d) { c.c = R.cur; ndc(c.c, x, y, w, h, c.q.dst); }
        else c.full = true;
    }
    R.cmd.push_back(c);
}

void upload(Target* t, int x, int y, int w, int h, const u32* px, int mode) {
    if (w <= 0 || h <= 0) return;
    gstat::add(gstat::UP); gstat::add(gstat::UPPX, w * h);
    @autoreleasepool {
        Cmd c; c.k = K_COPY; c.c = t; c.d = t == R.cur ? R.curd : nullptr;
        c.src = up_tex(w, h, CF, px);
        ndc(t, x, y, w, h, c.q.dst);
        c.q.src[2] = c.q.src[3] = 1; c.q.mode = mode;
        R.cmd.push_back(c);
    }
}
void upload_depth(Target* d, const float* z) {
    @autoreleasepool {
        Cmd c; c.k = K_DEPTH; c.d = d;
        c.src = up_tex(d->w, d->h, MTLPixelFormatR32Float, z);
        ndc(d, 0, 0, d->w, d->h, c.q.dst);
        c.q.src[2] = c.q.src[3] = 1;
        R.cmd.push_back(c);
    }
}
void copy(Target* dst, const int* dr, Target* src, const int* sr, bool mx, bool my) {
    Cmd c; c.k = K_COPY; c.c = dst; c.d = dst == R.cur ? R.curd : nullptr; c.from = src;
    ndc(dst, dr[0], dr[1], dr[2], dr[3], c.q.dst);
    c.q.src[0] = float(sr[0]) / src->w; c.q.src[1] = float(sr[1]) / src->h;
    c.q.src[2] = float(sr[0] + sr[2]) / src->w; c.q.src[3] = float(sr[1] + sr[3]) / src->h;
    if (mx) std::swap(c.q.src[0], c.q.src[2]);
    if (my) std::swap(c.q.src[1], c.q.src[3]);
    c.q.mode = dr[2] != sr[2] || dr[3] != sr[3] ? 3 : 0;
    R.cmd.push_back(c);
}

static id<MTLCommandBuffer> encode_cmds(bool res) {
    id<MTLCommandBuffer> out = nil;
    @autoreleasepool {
        gstat::Scope enc(gstat::T_ENC);
        if (!R.cmd.empty()) {
            gstat::add(gstat::FLUSH); gstat::add(gstat::VERT, R.v.size()); gstat::add(gstat::STATE, R.st.size());
            auto al = [](size_t n) { return (n + 255) & ~size_t(255); };
            size_t nv = R.v.size() * sizeof(Vtx), ns = R.st.size() * sizeof(FState);
            size_t os = al(nv + 16), tot = os + al(ns + 16);
            Ring& r = R.ring[R.ri];
            R.ri = (R.ri + 1) % 6;
            if (r.cb) { gstat::Scope w(gstat::T_WAIT); [r.cb waitUntilCompleted]; if (gstat::g.on) gstat::g.t[gstat::T_GPU] += (r.cb.GPUEndTime - r.cb.GPUStartTime) * 1000; }
            if (!r.buf || r.buf.length < tot)
                r.buf = [device() newBufferWithLength:std::max<size_t>(tot * 3 / 2, 1 << 20) options:MTLResourceStorageModeShared];
            u8* m = (u8*)r.buf.contents;
            if (nv) memcpy(m, R.v.data(), nv);
            if (ns) memcpy(m + os, R.st.data(), ns);
            id<MTLCommandBuffer> cb = [queue() commandBuffer];
            r.cb = cb; out = cb;
            id<MTLRenderCommandEncoder> e = nil;
            Target *cc = nullptr, *cd = nullptr;
            Key last{}; bool have = false; u32 lastsp = 0;
            // The last pass on each target resolves in place, saving a full reload of the samples.
            auto lastuse = [&](size_t i, Target* t) {
                if (!res || !t || t->samples == 1) return false;
                for (size_t j = i + 1; j < R.cmd.size(); j++) {
                    const Cmd& n = R.cmd[j];
                    if (n.from == t) return true;
                    if (n.c == t) return false;
                }
                return true;
            };
            size_t ci = 0;
            auto close = [&] { if (e) [e endEncoding]; e = nil; cc = cd = nullptr; have = false; };
            auto open = [&](Target* c, Target* d, const Cmd* cl) {
                close();
                MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
                if (c) {
                    auto* a = rp.colorAttachments[0];
                    a.texture = c->col; a.loadAction = MTLLoadActionLoad; a.storeAction = MTLStoreActionStore;
                    if (cl && (cl->flags & 1)) { a.loadAction = MTLLoadActionClear; a.clearColor = MTLClearColorMake(cl->q.col[0], cl->q.col[1], cl->q.col[2], cl->q.col[3]); }
                    c->stale = true;
                    if (res && c->samples > 1) {
                        size_t j = ci + 1;
                        while (j < R.cmd.size() && R.cmd[j].c == c && R.cmd[j].d == d && R.cmd[j].from != c &&
                               (R.cmd[j].k == K_DRAW || (R.cmd[j].k == K_COPY && !(R.cmd[j].from && R.cmd[j].from->stale && R.cmd[j].from->samples > 1)) || (R.cmd[j].k == K_CLEAR && !R.cmd[j].full))) j++;
                        if (lastuse(j - 1, c)) { a.resolveTexture = c->res; a.storeAction = MTLStoreActionStoreAndMultisampleResolve; c->stale = false; }
                    }
                    rp.renderTargetWidth = c->iw; rp.renderTargetHeight = c->ih;
                }
                Target* dd = d ? d : scratch(c);
                rp.depthAttachment.texture = dd->col;
                rp.depthAttachment.loadAction = d ? MTLLoadActionLoad : MTLLoadActionDontCare;
                rp.depthAttachment.storeAction = d ? MTLStoreActionStore : MTLStoreActionDontCare;
                rp.stencilAttachment.texture = dd->col;
                rp.stencilAttachment.loadAction = rp.depthAttachment.loadAction;
                rp.stencilAttachment.storeAction = rp.depthAttachment.storeAction;
                if (cl && (cl->flags & 2)) { rp.depthAttachment.loadAction = MTLLoadActionClear; rp.depthAttachment.clearDepth = cl->q.z; }
                if (cl && (cl->flags & 4)) { rp.stencilAttachment.loadAction = MTLLoadActionClear; rp.stencilAttachment.clearStencil = cl->stencil & 255; }
                e = [cb renderCommandEncoderWithDescriptor:rp]; gstat::add(gstat::PASS);
                cc = c; cd = d;
                [e setFrontFacingWinding:MTLWindingClockwise];
            };
            auto quad = [&](const Cmd& c, u32 kind, u32 depth, u32 sten) {
                id<MTLRenderPipelineState> p = pipe(kind, 0, (c.c ? c.c : c.d)->samples);
                if (!p) return;
                Target* t = c.c ? c.c : c.d;
                [e setRenderPipelineState:p];
                [e setDepthStencilState:dstate(depth, sten)];
                [e setStencilReferenceValue:c.stencil & 255];
                [e setScissorRect:(MTLScissorRect){0, 0, NSUInteger(t->iw), NSUInteger(t->ih)}];
                [e setCullMode:MTLCullModeNone];
                [e setTriangleFillMode:MTLTriangleFillModeFill];
                [e setDepthBias:0 slopeScale:0 clamp:0];
                [e setVertexBytes:&c.q length:sizeof(Q) atIndex:0];
                [e setFragmentBytes:&c.q length:sizeof(Q) atIndex:0];
                [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
                have = false;
            };
            for (ci = 0; ci < R.cmd.size(); ci++) {
                auto& c = R.cmd[ci];
                switch (c.k) {
                case K_RESOLVE:
                    if (c.from->stale && c.from->samples > 1) close();
                    resolve(cb, c.from);
                    break;
                case K_CLEAR: gstat::add(gstat::CLEAR);
                    if (c.full || !c.c) { open(c.c, c.d, &c); break; }
                    if (!e || cc != c.c || cd != c.d) open(c.c, c.d, nullptr);
                    quad(c, c.flags & 1 ? 2 : 5, 8 | (c.flags & 2 ? 16 : 0) | (c.flags & 4 ? 32 : 0), 3 | 3 << 4 | 3 << 8 | 8 << 12 | 0xffff0000u);
                    break;
                case K_DEPTH:
                    open(nullptr, c.d, nullptr);
                    [e setFragmentTexture:c.src atIndex:0];
                    quad(c, 4, 8 | 16, 0);
                    close();
                    break;
                case K_COPY: {
                    id<MTLTexture> s = c.src;
                    if (c.from) {
                        if (c.from->stale && c.from->samples > 1) close();
                        resolve(cb, c.from);
                        s = c.from->res;
                    }
                    if (!e || cc != c.c || cd != c.d) open(c.c, c.d, nullptr);
                    [e setFragmentTexture:s atIndex:0];
                    quad(c, 3, 8, 0);
                    break;
                }
                case K_DRAW: {
                    if (!e || cc != c.c || cd != c.d) open(c.c, c.d, nullptr);
                    const Key& k = c.key;
                    MTLScissorRect sc = scissor(c.c, k.sc);
                    if (!sc.width || !sc.height) break;
                    if (!have) {
                        [e setVertexBuffer:r.buf offset:0 atIndex:0];
                        [e setFragmentBuffer:r.buf offset:os atIndex:0];
                    }
                    if (!have || k.blend != last.blend || k.wbuf != last.wbuf || c.flags != lastsp) {
                        id<MTLRenderPipelineState> p = k.wbuf ? pipe(1, k.blend, c.c->samples) : spipe(c.flags, k.blend, c.c->samples);
                        if (!p) { have = false; break; }
                        [e setRenderPipelineState:p];
                    }
                    if (!have || k.depth != last.depth || k.stencil != last.stencil) [e setDepthStencilState:dstate(c.d ? k.depth : 8, k.stencil)];
                    if (!have || k.sref != last.sref) [e setStencilReferenceValue:k.sref & 255];
                    if (!have || memcmp(k.sc, last.sc, 16)) [e setScissorRect:sc];
                    if (!have || k.cull != last.cull) [e setCullMode:k.cull == 2 ? MTLCullModeFront : k.cull == 3 ? MTLCullModeBack : MTLCullModeNone];
                    if (!have || k.wire != last.wire) [e setTriangleFillMode:k.wire ? MTLTriangleFillModeLines : MTLTriangleFillModeFill];
                    if (!have || k.zbias != last.zbias) [e setDepthBias:-float(k.zbias) * 64 slopeScale:-float(k.zbias) * 0.5f clamp:0];
                    for (int i = 0; i < STAGES; i++) {
                        if (!have || k.tex[i] != last.tex[i]) [e setFragmentTexture:k.tex[i] ? (__bridge id<MTLTexture>)k.tex[i] : R.dummy atIndex:i];
                        if (!have || k.samp[i] != last.samp[i]) [e setFragmentSamplerState:sstate(k.samp[i]) atIndex:i];
                    }
                    gstat::add(gstat::DRAW); [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:c.first vertexCount:c.count];
                    last = k; lastsp = c.flags; have = true;
                    break;
                }
                }
            }
            close();
        }
        R.v.clear(); R.st.clear(); R.spec.clear(); R.cmd.clear();
        for (void* p : R.dead) CFRelease(p);
        R.dead.clear();
        for (Target* t : R.deadt) { delete t->scratch; delete t; }
        R.deadt.clear();
    }
    return out;
}
void flush(bool wait) {
    @autoreleasepool {
        id<MTLCommandBuffer> cb = encode_cmds(false);
        if (cb) { [cb commit]; if (wait) [cb waitUntilCompleted]; }
    }
}

static const void* readback(Target* t, void* out) {
    @autoreleasepool {
        size_t n = size_t(t->w) * t->h * 4;
        if (!R.rb || R.rb.length < n) R.rb = [device() newBufferWithLength:n options:MTLResourceStorageModeShared];
        id<MTLCommandBuffer> cb = encode_cmds(true);
        if (!cb) cb = [queue() commandBuffer];
        resolve(cb, t);
        struct { float sx, sy; u32 w, h; } r{t->sx(), t->sy(), u32(t->w), u32(t->h)};
        id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
        [e setComputePipelineState:!t->depth ? R.rdc : t->samples > 1 ? R.rddms : R.rdd];
        [e setTexture:t->depth ? t->col : t->res atIndex:0];
        [e setBuffer:R.rb offset:0 atIndex:0];
        [e setBytes:&r length:sizeof r atIndex:1];
        [e dispatchThreads:MTLSizeMake(t->w, t->h, 1) threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
        [e endEncoding];
        [cb commit];
        { gstat::Scope w(gstat::T_READ); [cb waitUntilCompleted]; }
        gstat::add(gstat::READ);
        if (out) memcpy(out, R.rb.contents, n);
        return R.rb.contents;
    }
}
void read(Target* t, u32* out) { readback(t, out); }
const u32* read_ptr(Target* t) { return (const u32*)readback(t, nullptr); }
void read_depth(Target* d, float* out) { readback(d, out); }

void present(Target* t, const u8* gamma) {
    gstat::frame();
    @autoreleasepool {
        id<MTLCommandBuffer> cb = encode_cmds(true);
        if (!cb) cb = [queue() commandBuffer];
        resolve(cb, t);
        id<MTLTexture> o = t->res;
        if (gamma) {
            if (!R.out || int(R.out.width) != t->iw || int(R.out.height) != t->ih) R.out = mk(t->iw, t->ih, CF, 1);
            MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
            rp.colorAttachments[0].texture = R.out;
            rp.colorAttachments[0].loadAction = MTLLoadActionDontCare;
            rp.colorAttachments[0].storeAction = MTLStoreActionStore;
            id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
            Q q{{-1, 1, 1, -1}, {0, 0, 1, 1}, {}, 0, 0, {}};
            [e setRenderPipelineState:R.gamma];
            [e setVertexBytes:&q length:sizeof q atIndex:0];
            [e setFragmentTexture:o atIndex:0];
            [e setFragmentBytes:gamma length:768 atIndex:0];
            [e drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
            [e endEncoding];
            o = R.out;
        }
        [cb commit];
        gstat::Scope pr(gstat::T_PRES); host_present_texture((__bridge void*)o, float(t->w) / t->h);
    }
}

}  // namespace gpu
