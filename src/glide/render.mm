// Metal backend for Glide. Draws are recorded on the CPU and encoded in batches.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "glide.h"
#include "shader.h"
#include "host/hostint.h"
#include "host/gstat.h"
#include <unordered_map>
#include <array>
#include <map>

using hgfx::device;
using hgfx::queue;

namespace gl {

struct Cmd {
    bool clear = false;
    DrawKey k;
    u32 first = 0, count = 0;
    u32 spec = 0;
    float rgba[4] = {}, z = 0;
    bool cc = false, cz = false;
};
typedef std::array<u32, 21> Spec;
struct Ring { id<MTLBuffer> buf; id<MTLCommandBuffer> cb; };

static struct {
    id<MTLLibrary> lib;
    id<MTLFunction> vs, fs[4];
    std::unordered_map<u64, id<MTLRenderPipelineState>> pipes;
    id<MTLDepthStencilState> ds[16];
    id<MTLRenderPipelineState> gamma;
    id<MTLComputePipelineState> rdc, rdd, rddms;
    id<MTLTexture> dummy;

    id<MTLTexture> col[2], res[2], depth, out;
    bool stale[2] = {};
    id<MTLBuffer> rb;
    Ring ring[6];
    int ri = 0;

    std::vector<Vtx> v;
    std::vector<GState> st;
    std::vector<u32> spec;
    std::map<Spec, u32> specid;
    std::vector<Spec> specs{1};
    std::vector<float> fog;
    std::vector<u32> lfb;
    std::vector<Cmd> cmd;
    std::vector<void*> dead;
} R;

static id<MTLComputePipelineState> cpipe(NSString* n) {
    NSError* e = nil;
    id<MTLComputePipelineState> p = [device() newComputePipelineStateWithFunction:[R.lib newFunctionWithName:n] error:&e];
    if (!p) logf("glide: %s", e.localizedDescription.UTF8String);
    return p;
}

static bool init_once() {
    if (R.lib) return true;
    host_mtl_device();
    bool ok = false;
    hgfx::main_stack([&] {
        R.lib = hgfx::compile(kGlideShader, "glide");
        if (!R.lib) return;
        R.vs = [R.lib newFunctionWithName:@"vs_main"];
        for (int i = 0; i < 4; i++) R.fs[i] = [R.lib newFunctionWithName:[NSString stringWithFormat:@"fs%d", i]];
        for (int i = 0; i < 16; i++) {
            MTLDepthStencilDescriptor* d = [MTLDepthStencilDescriptor new];
            d.depthCompareFunction = MTLCompareFunction(i & 7);  // same ordering as GrCmpFnc_t
            d.depthWriteEnabled = (i & 8) != 0;
            R.ds[i] = [device() newDepthStencilStateWithDescriptor:d];
        }
        MTLRenderPipelineDescriptor* d = [MTLRenderPipelineDescriptor new];
        d.vertexFunction = [R.lib newFunctionWithName:@"vs_quad"];
        d.fragmentFunction = [R.lib newFunctionWithName:@"fs_gamma"];
        d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        R.gamma = [device() newRenderPipelineStateWithDescriptor:d error:nil];
        R.rdc = cpipe(@"rd_color"); R.rdd = cpipe(@"rd_depth"); R.rddms = cpipe(@"rd_depth_ms");
        R.dummy = hgfx::make_tex(1, 1, MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead, MTLStorageModeShared);
        u32 z = 0;
        [R.dummy replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:&z bytesPerRow:4];
        ok = R.gamma && R.rdc && R.rdd && R.rddms;
    });
    if (!ok) R.lib = nil;
    return ok;
}

static id<MTLTexture> target(MTLPixelFormat f, int samples) {
    MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:G.iw height:G.ih mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    d.storageMode = MTLStorageModePrivate;
    if (samples > 1) { d.textureType = MTLTextureType2DMultisample; d.sampleCount = samples; }
    return [device() newTextureWithDescriptor:d];
}

bool r_open(int w, int h) {
    @autoreleasepool {
        if (!init_once()) return false;
        float s = cfg.scale;
        if (s <= 0) {
            if (cfg.headless || hgfx::is_headless()) s = 3;
            else {
                int dw, dh; host_display_size(dw, dh);
                s = std::max(1.f, std::min(float(dw) / w, float(dh) / h));
            }
        }
        s = std::min(s, 8192.f / std::max(w, h));
        G.w = w; G.h = h;
        G.iw = std::max(1, int(lroundf(w * s))); G.ih = std::max(1, int(lroundf(h * s)));
        G.sx = float(G.iw) / w; G.sy = float(G.ih) / h;
        int m = cfg.msaa >= 8 ? 8 : cfg.msaa >= 4 ? 4 : cfg.msaa >= 2 ? 2 : 1;
        while (m > 1 && ![device() supportsTextureSampleCount:m]) m /= 2;
        if (m != G.msaa) R.pipes.clear();
        G.msaa = m;
        for (int i = 0; i < 2; i++) {
            R.res[i] = target(MTLPixelFormatBGRA8Unorm, 1);
            R.col[i] = m > 1 ? target(MTLPixelFormatBGRA8Unorm, m) : R.res[i];
            R.stale[i] = false;
        }
        R.depth = target(MTLPixelFormatDepth32Float, m);
        R.out = target(MTLPixelFormatBGRA8Unorm, 1);
        R.rb = [device() newBufferWithLength:w * h * 4 options:MTLResourceStorageModeShared];
        if (!R.col[0] || !R.col[1] || !R.depth || !R.out) { r_close(); return false; }
        const float black[4] = {0, 0, 0, 1};
        r_clear_full(1, black, true, false, 1);
        r_clear_full(0, black, true, true, 65535 / 65536.f);
        r_flush(false);
        return true;
    }
}

void r_close() {
    @autoreleasepool {
        R.cmd.clear();
        r_flush(true);
        for (int i = 0; i < 2; i++) R.col[i] = R.res[i] = nil;
        R.depth = R.out = nil;
        R.rb = nil;
        for (auto& r : R.ring) r = Ring{};
    }
}

u32 pipe_key(u8 s, u8 d, u8 as, u8 ad, u32 mask, bool z) {
    return s | d << 4 | (as == BL_ONE) << 8 | (ad == BL_ONE) << 9 | mask << 10 | u32(z) << 12;
}
static MTLBlendFactor bf(u32 f, bool src) {
    switch (f) {
    case BL_ZERO: return MTLBlendFactorZero;
    case BL_SRC_ALPHA: return MTLBlendFactorSourceAlpha;
    case BL_COLOR: return src ? MTLBlendFactorDestinationColor : MTLBlendFactorSourceColor;
    case BL_DST_ALPHA: return MTLBlendFactorDestinationAlpha;
    case BL_ONE: return MTLBlendFactorOne;
    case BL_OMSA: return MTLBlendFactorOneMinusSourceAlpha;
    case BL_OMCOLOR: return src ? MTLBlendFactorOneMinusDestinationColor : MTLBlendFactorOneMinusSourceColor;
    case BL_OMDA: return MTLBlendFactorOneMinusDestinationAlpha;
    case BL_SAT: return src ? MTLBlendFactorSourceAlphaSaturated : MTLBlendFactorSource1Color;
    }
    return src ? MTLBlendFactorOne : MTLBlendFactorZero;
}
// The ubershader is costly on mobile GPUs, so each combiner setup gets a specialized copy.
static u32 specialize(const GState& g) {
    Spec k{g.flags, g.cc, g.cf, g.ac, g.af, g.sel, g.atest, g.zmode, g.fogmode};
    if (g.flags & F_TEX) for (int i = 0; i < 2; i++) {
        const GTmu& m = g.tmu[i]; u32* o = &k[9 + 6 * i];
        o[0] = m.cc; o[1] = m.cf; o[2] = m.ac; o[3] = m.af; o[4] = m.filt; o[5] = m.split != 0;
    }
    auto it = R.specid.find(k);
    if (it != R.specid.end()) return it->second;
    u32 n = 0;
    if (R.specs.size() < 256) { n = u32(R.specs.size()); R.specs.push_back(k); }
    return R.specid[k] = n;
}
static id<MTLRenderPipelineState> pipe(u32 k, u32 spec) {
    u64 key = u64(spec) << 32 | k;
    auto it = R.pipes.find(key);
    if (it != R.pipes.end()) return it->second;
    u32 s = k & 15, d = k >> 4 & 15, as = k >> 8 & 1, ad = k >> 9 & 1, mask = k >> 10 & 3;
    MTLRenderPipelineDescriptor* p = [MTLRenderPipelineDescriptor new];
    p.vertexFunction = R.vs;
    int fsi = (k >> 12 & 1) | (d == BL_SAT ? 2 : 0);
    p.fragmentFunction = R.fs[fsi];
    p.rasterSampleCount = G.msaa;
    p.depthAttachmentPixelFormat = MTLPixelFormatDepth32Float;
    auto* c = p.colorAttachments[0];
    c.pixelFormat = MTLPixelFormatBGRA8Unorm;
    c.writeMask = (mask & 1 ? MTLColorWriteMaskRed | MTLColorWriteMaskGreen | MTLColorWriteMaskBlue : 0) | (mask & 2 ? MTLColorWriteMaskAlpha : 0);
    if (!(s == BL_ONE && d == BL_ZERO && as && !ad)) {
        c.blendingEnabled = YES;
        c.sourceRGBBlendFactor = bf(s, true);
        c.destinationRGBBlendFactor = bf(d, false);
        c.sourceAlphaBlendFactor = as ? MTLBlendFactorOne : MTLBlendFactorZero;
        c.destinationAlphaBlendFactor = ad ? MTLBlendFactorOne : MTLBlendFactorZero;
    }
    id<MTLRenderPipelineState> ps;
    hgfx::main_stack([&] {
        NSError* e = nil;
        if (spec) {
            MTLFunctionConstantValues* v = [MTLFunctionConstantValues new];
            for (int i = 0; i < 21; i++) [v setConstantValue:&R.specs[spec][i] type:MTLDataTypeUInt atIndex:i];
            id<MTLFunction> fn = [R.lib newFunctionWithName:[NSString stringWithFormat:@"fss%d", fsi] constantValues:v error:&e];
            if (fn) p.fragmentFunction = fn; else logf("glide: %s", e.localizedDescription.UTF8String);
        }
        ps = [device() newRenderPipelineStateWithDescriptor:p error:&e];
        if (!ps) logf("glide: pipeline %x: %s", k, e.localizedDescription.UTF8String);
    });
    R.pipes[key] = ps;
    return ps;
}

u32 r_state(const GState& s) {
    if (!R.st.empty() && !memcmp(&R.st.back(), &s, sizeof s)) return u32(R.st.size() - 1);
    R.st.push_back(s);
    R.spec.push_back(specialize(s));
    return u32(R.st.size() - 1);
}
u32 r_fog(const u8* t) {
    u32 o = u32(R.fog.size());
    for (int i = 0; i < 64; i++) R.fog.push_back(t[i] / 255.f);
    return o;
}
u32 r_lfb(const u32* px, int n) {
    gstat::add(gstat::UP); gstat::add(gstat::UPPX, n);
    u32 o = u32(R.lfb.size() / 2);
    R.lfb.insert(R.lfb.end(), px, px + 2 * n);
    return o;
}
Vtx* r_verts(const DrawKey& k, int n) {
    size_t at = R.v.size();
    if (!R.cmd.empty() && !R.cmd.back().clear && R.cmd.back().k == k && R.cmd.back().spec == R.spec.back()) R.cmd.back().count += n;
    else { Cmd c; c.k = k; c.spec = R.spec.back(); c.first = u32(at); c.count = n; R.cmd.push_back(c); }
    R.v.resize(at + n);
    return &R.v[at];
}
void r_clear_full(int t, const float* rgba, bool color, bool depth, float z) {
    Cmd c; c.clear = true; c.k.target = t; c.cc = color; c.cz = depth; c.z = z;
    memcpy(c.rgba, rgba, 16);
    R.cmd.push_back(c);
}

static id<MTLRenderCommandEncoder> begin(id<MTLCommandBuffer> cb, int t, const Cmd* c, bool resolve = false) {
    MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
    auto* a = rp.colorAttachments[0];
    a.texture = R.col[t];
    a.loadAction = MTLLoadActionLoad;
    a.storeAction = MTLStoreActionStore;
    if (c && c->cc) { a.loadAction = MTLLoadActionClear; a.clearColor = MTLClearColorMake(c->rgba[0], c->rgba[1], c->rgba[2], c->rgba[3]); }
    if (resolve) { a.resolveTexture = R.res[t]; a.storeAction = MTLStoreActionStoreAndMultisampleResolve; }
    rp.depthAttachment.texture = R.depth;
    rp.depthAttachment.loadAction = MTLLoadActionLoad;
    rp.depthAttachment.storeAction = MTLStoreActionStore;
    if (c && c->cz) { rp.depthAttachment.loadAction = MTLLoadActionClear; rp.depthAttachment.clearDepth = c->z; }
    return [cb renderCommandEncoderWithDescriptor:rp];
}

static void resolve(id<MTLCommandBuffer> cb, int t) {
    if (G.msaa > 1 && R.stale[t]) gstat::add(gstat::RESOLVE);
    if (G.msaa > 1 && R.stale[t]) [begin(cb, t, nullptr, true) endEncoding];
    R.stale[t] = false;
}

static id<MTLTexture> tx(void* p) { return p ? (__bridge id<MTLTexture>)p : R.dummy; }

static id<MTLCommandBuffer> encode_cmds(int res) {
    id<MTLCommandBuffer> out = nil;
    @autoreleasepool {
        gstat::Scope enc(gstat::T_ENC);
        if (!R.cmd.empty()) {
            gstat::add(gstat::FLUSH); gstat::add(gstat::VERT, R.v.size()); gstat::add(gstat::STATE, R.st.size());
            auto al = [](size_t n) { return (n + 255) & ~size_t(255); };
            size_t nv = R.v.size() * sizeof(Vtx), ns = R.st.size() * sizeof(GState), nf = R.fog.size() * 4, nl = R.lfb.size() * 4;
            size_t os = al(nv + 16), of = os + al(ns + 16), ol = of + al(nf + 16), tot = ol + al(nl + 16);
            Ring& r = R.ring[R.ri];
            R.ri = (R.ri + 1) % 6;
            if (r.cb) { gstat::Scope w(gstat::T_WAIT); [r.cb waitUntilCompleted]; if (gstat::g.on) gstat::g.t[gstat::T_GPU] += (r.cb.GPUEndTime - r.cb.GPUStartTime) * 1000; }
            if (!r.buf || r.buf.length < tot)
                r.buf = [device() newBufferWithLength:std::max<size_t>(tot * 3 / 2, 1 << 20) options:MTLResourceStorageModeShared];
            u8* m = (u8*)r.buf.contents;
            if (nv) memcpy(m, R.v.data(), nv);
            if (ns) memcpy(m + os, R.st.data(), ns);
            if (nf) memcpy(m + of, R.fog.data(), nf);
            if (nl) memcpy(m + ol, R.lfb.data(), nl);
            id<MTLCommandBuffer> cb = [queue() commandBuffer];
            r.cb = cb; out = cb;
            float u[4] = {2.f / G.w, 2.f / G.h, G.sx, G.sy};
            id<MTLRenderCommandEncoder> e = nil;
            int cur = -1;
            DrawKey last; bool have = false; u32 lastsp = 0;
            size_t ci = 0;
            auto open = [&](int t, const Cmd* c) {
                if (e) [e endEncoding];
                // Resolve inside the last pass on the target that is about to be read or shown.
                bool rs = false;
                if (t == res && G.msaa > 1) {
                    size_t j = ci + 1;
                    while (j < R.cmd.size() && !R.cmd[j].clear && int(R.cmd[j].k.target) == t) j++;
                    rs = true;
                    for (; j < R.cmd.size(); j++) if (int(R.cmd[j].k.target) == t) { rs = false; break; }
                }
                e = begin(cb, t, c, rs); gstat::add(gstat::PASS);
                cur = t; have = false; R.stale[t] = !rs;
                [e setVertexBuffer:r.buf offset:0 atIndex:0];
                [e setVertexBytes:u length:sizeof u atIndex:1];
                [e setFragmentBuffer:r.buf offset:os atIndex:0];
                [e setFragmentBuffer:r.buf offset:of atIndex:1];
                [e setFragmentBuffer:r.buf offset:ol atIndex:2];
                [e setFragmentBytes:u length:sizeof u atIndex:3];
            };
            for (ci = 0; ci < R.cmd.size(); ci++) {
                auto& c = R.cmd[ci];
                int t = c.k.target;
                if (c.clear) { gstat::add(gstat::CLEAR); open(t, &c); continue; }
                if (cur != t) open(t, nullptr);
                const DrawKey& k = c.k;
                if (!have || k.pipe != last.pipe || c.spec != lastsp) {
                    id<MTLRenderPipelineState> p = pipe(k.pipe, c.spec);
                    if (!p) { have = false; continue; }
                    [e setRenderPipelineState:p];
                }
                if (!have || k.depth != last.depth) [e setDepthStencilState:R.ds[k.depth & 15]];
                if (!have || memcmp(k.sc, last.sc, 16))
                    [e setScissorRect:(MTLScissorRect){NSUInteger(k.sc[0]), NSUInteger(k.sc[1]), NSUInteger(k.sc[2]), NSUInteger(k.sc[3])}];
                for (int i = 0; i < 2; i++) if (!have || k.tex[i] != last.tex[i]) [e setFragmentTexture:tx(k.tex[i]) atIndex:i];
                gstat::add(gstat::DRAW); [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:c.first vertexCount:c.count];
                last = k; lastsp = c.spec; have = true;
            }
            if (e) [e endEncoding];
        }
        R.v.clear(); R.st.clear(); R.spec.clear(); R.fog.clear(); R.lfb.clear(); R.cmd.clear();
        for (void* p : R.dead) CFRelease(p);
        R.dead.clear();
        G.dirty = G.fog_dirty = true;
    }
    return out;
}
void r_flush(bool wait) {
    @autoreleasepool {
        id<MTLCommandBuffer> cb = encode_cmds(-1);
        if (cb) { [cb commit]; if (wait) [cb waitUntilCompleted]; }
    }
}

void r_present(int t, float gamma) {
    gstat::frame();
    @autoreleasepool {
        id<MTLCommandBuffer> cb = encode_cmds(t);
        if (!cb) cb = [queue() commandBuffer];
        resolve(cb, t);
        id<MTLTexture> o = R.res[t];
        if (fabsf(gamma - 1) > 0.001f) {
            MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
            rp.colorAttachments[0].texture = R.out;
            rp.colorAttachments[0].loadAction = MTLLoadActionDontCare;
            rp.colorAttachments[0].storeAction = MTLStoreActionStore;
            id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
            float g = 1 / gamma;
            [e setRenderPipelineState:R.gamma];
            [e setFragmentTexture:o atIndex:0];
            [e setFragmentBytes:&g length:4 atIndex:0];
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
            [e endEncoding];
            o = R.out;
        }
        [cb commit];
        gstat::Scope pr(gstat::T_PRES); host_present_texture((__bridge void*)o, float(G.w) / G.h);
    }
}

void* r_tex(int w, int h, int levels, const u32* const* data) {
    gstat::add(gstat::TEX); gstat::add(gstat::TEXPX, w * h);
    @autoreleasepool {
        MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
        d.mipmapLevelCount = levels;
        d.usage = MTLTextureUsageShaderRead;
        d.storageMode = MTLStorageModeShared;
        id<MTLTexture> t = [device() newTextureWithDescriptor:d];
        for (int l = 0; l < levels; l++) {
            int lw = std::max(1, w >> l), lh = std::max(1, h >> l);
            [t replaceRegion:MTLRegionMake2D(0, 0, lw, lh) mipmapLevel:l withBytes:data[l] bytesPerRow:lw * 4];
        }
        return (__bridge_retained void*)t;
    }
}
void r_tex_free(void* t) {
    if (!t) return;
    R.dead.push_back(t);
    G.dirty = true;
}

static void readback(id<MTLComputePipelineState> p, id<MTLTexture> t, int tgt, void* out, size_t n) {
    @autoreleasepool {
        id<MTLCommandBuffer> cb = encode_cmds(tgt);
        if (!cb) cb = [queue() commandBuffer];
        if (tgt >= 0) resolve(cb, tgt);
        struct { float sx, sy; int w, h; } r{G.sx, G.sy, G.w, G.h};
        id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
        [e setComputePipelineState:p];
        [e setTexture:t atIndex:0];
        [e setBuffer:R.rb offset:0 atIndex:0];
        [e setBytes:&r length:sizeof r atIndex:1];
        [e dispatchThreads:MTLSizeMake(G.w, G.h, 1) threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
        [e endEncoding];
        [cb commit];
        { gstat::Scope w(gstat::T_READ); [cb waitUntilCompleted]; }
        gstat::add(gstat::READ);
        memcpy(out, R.rb.contents, n);
    }
}
void r_read(int t, u32* out) { readback(R.rdc, R.res[t], t, out, size_t(G.w) * G.h * 4); }
void r_read_depth(u16* out) { readback(G.msaa > 1 ? R.rddms : R.rdd, R.depth, -1, out, size_t(G.w) * G.h * 2); }

}  // namespace gl
