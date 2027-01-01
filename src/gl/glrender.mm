// Metal backend for OpenGL. Draws are recorded on the CPU and encoded in batches.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "glint.h"
#include "glshader.h"
#include "host/hostint.h"

using hgfx::device;
using hgfx::queue;

namespace ogl {

u32 r_epoch = 1;

namespace {
struct Cmd {
    bool clear = false;
    DrawKey k;
    u32 st = 0, first = 0, count = 0, mask = 0, stencil = 0;
    float rgba[4] = {}, z = 0;
};
struct Ring { id<MTLBuffer> buf; id<MTLCommandBuffer> cb; };
struct {
    id<MTLLibrary> lib;
    id<MTLFunction> vs, fs[2];
    std::unordered_map<u64, id<MTLRenderPipelineState>> pipes;
    std::unordered_map<u64, id<MTLDepthStencilState>> ds;
    std::unordered_map<u32, id<MTLSamplerState>> smp;
    id<MTLRenderPipelineState> outp;
    id<MTLComputePipelineState> rdc, rdd, rddms;
    id<MTLTexture> dummy, col, res, depth, out;
    id<MTLBuffer> rb;
    Ring ring[6];
    int ri = 0, w = 0, h = 0, iw = 0, ih = 0, msaa = 1;
    bool stale = false;
    std::vector<GVtx> v;
    std::vector<GState> st;
    std::vector<Cmd> cmd;
    std::vector<void*> dead;
} R;

id<MTLComputePipelineState> cpipe(NSString* n) {
    NSError* e = nil;
    id<MTLComputePipelineState> p = [device() newComputePipelineStateWithFunction:[R.lib newFunctionWithName:n] error:&e];
    if (!p) logf("gl: %s", e.localizedDescription.UTF8String);
    return p;
}
bool init_once() {
    if (R.lib) return true;
    host_mtl_device();
    bool ok = false;
    hgfx::main_stack([&] {
        R.lib = hgfx::compile(kOglShader, "gl");
        if (!R.lib) return;
        R.vs = [R.lib newFunctionWithName:@"vs_main"];
        R.fs[0] = [R.lib newFunctionWithName:@"fs_plain"];
        R.fs[1] = [R.lib newFunctionWithName:@"fs_test"];
        MTLRenderPipelineDescriptor* d = [MTLRenderPipelineDescriptor new];
        d.vertexFunction = [R.lib newFunctionWithName:@"vs_quad"];
        d.fragmentFunction = [R.lib newFunctionWithName:@"fs_out"];
        d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        R.outp = [device() newRenderPipelineStateWithDescriptor:d error:nil];
        R.rdc = cpipe(@"rd_color"); R.rdd = cpipe(@"rd_depth"); R.rddms = cpipe(@"rd_depth_ms");
        R.dummy = hgfx::make_tex(1, 1, MTLPixelFormatRGBA8Unorm, MTLTextureUsageShaderRead, MTLStorageModeShared);
        u32 z = 0;
        [R.dummy replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:&z bytesPerRow:4];
        ok = R.outp && R.rdc && R.rdd && R.rddms;
    });
    if (!ok) R.lib = nil;
    return ok;
}
id<MTLTexture> target(MTLPixelFormat f, int samples) {
    MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:R.iw height:R.ih mipmapped:NO];
    d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    d.storageMode = MTLStorageModePrivate;
    if (samples > 1) { d.textureType = MTLTextureType2DMultisample; d.sampleCount = samples; }
    return [device() newTextureWithDescriptor:d];
}

const MTLBlendFactor kBF[15] = {
    MTLBlendFactorZero, MTLBlendFactorOne, MTLBlendFactorSourceColor, MTLBlendFactorOneMinusSourceColor,
    MTLBlendFactorDestinationColor, MTLBlendFactorOneMinusDestinationColor, MTLBlendFactorSourceAlpha,
    MTLBlendFactorOneMinusSourceAlpha, MTLBlendFactorDestinationAlpha, MTLBlendFactorOneMinusDestinationAlpha,
    MTLBlendFactorSourceAlphaSaturated, MTLBlendFactorBlendColor, MTLBlendFactorOneMinusBlendColor,
    MTLBlendFactorBlendAlpha, MTLBlendFactorOneMinusBlendAlpha};
const MTLBlendOperation kBO[5] = {MTLBlendOperationAdd, MTLBlendOperationSubtract, MTLBlendOperationReverseSubtract, MTLBlendOperationMin, MTLBlendOperationMax};

id<MTLRenderPipelineState> pipe(u64 k) {
    auto it = R.pipes.find(k);
    if (it != R.pipes.end()) return it->second;
    u32 s = k & 15, d = k >> 4 & 15, as = k >> 8 & 15, ad = k >> 12 & 15, eq = k >> 16 & 7, mask = k >> 19 & 15;
    MTLRenderPipelineDescriptor* p = [MTLRenderPipelineDescriptor new];
    p.vertexFunction = R.vs;
    p.fragmentFunction = R.fs[k >> 23 & 1];
    p.rasterSampleCount = R.msaa;
    p.depthAttachmentPixelFormat = p.stencilAttachmentPixelFormat = MTLPixelFormatDepth32Float_Stencil8;
    auto* c = p.colorAttachments[0];
    c.pixelFormat = MTLPixelFormatBGRA8Unorm;
    c.writeMask = (mask & 1 ? MTLColorWriteMaskRed : 0) | (mask & 2 ? MTLColorWriteMaskGreen : 0) |
                  (mask & 4 ? MTLColorWriteMaskBlue : 0) | (mask & 8 ? MTLColorWriteMaskAlpha : 0);
    if (!(s == 1 && d == 0 && as == 1 && ad == 0 && eq == 0)) {
        c.blendingEnabled = YES;
        c.sourceRGBBlendFactor = kBF[s % 15]; c.destinationRGBBlendFactor = kBF[d % 15];
        c.sourceAlphaBlendFactor = kBF[as % 15]; c.destinationAlphaBlendFactor = kBF[ad % 15];
        c.rgbBlendOperation = c.alphaBlendOperation = kBO[eq % 5];
    }
    id<MTLRenderPipelineState> ps;
    hgfx::main_stack([&] {
        NSError* e = nil;
        ps = [device() newRenderPipelineStateWithDescriptor:p error:&e];
        if (!ps) logf("gl: pipeline %llx: %s", (unsigned long long)k, e.localizedDescription.UTF8String);
    });
    R.pipes[k] = ps;
    return ps;
}
id<MTLDepthStencilState> dstate(u64 k) {
    auto it = R.ds.find(k);
    if (it != R.ds.end()) return it->second;
    static const MTLStencilOperation ops[8] = {MTLStencilOperationKeep, MTLStencilOperationZero, MTLStencilOperationReplace,
        MTLStencilOperationIncrementClamp, MTLStencilOperationDecrementClamp, MTLStencilOperationInvert,
        MTLStencilOperationIncrementWrap, MTLStencilOperationDecrementWrap};
    MTLDepthStencilDescriptor* d = [MTLDepthStencilDescriptor new];
    d.depthCompareFunction = MTLCompareFunction(k & 7);
    d.depthWriteEnabled = (k & 8) != 0;
    if (k & 16) {
        MTLStencilDescriptor* s = [MTLStencilDescriptor new];
        s.stencilCompareFunction = MTLCompareFunction(k >> 5 & 7);
        s.stencilFailureOperation = ops[k >> 8 & 7];
        s.depthFailureOperation = ops[k >> 11 & 7];
        s.depthStencilPassOperation = ops[k >> 14 & 7];
        s.readMask = k >> 17 & 255; s.writeMask = k >> 25 & 255;
        d.frontFaceStencil = d.backFaceStencil = s;
    }
    return R.ds[k] = [device() newDepthStencilStateWithDescriptor:d];
}
id<MTLSamplerState> sampler(u32 k) {
    auto it = R.smp.find(k);
    if (it != R.smp.end()) return it->second;
    static const MTLSamplerAddressMode am[4] = {MTLSamplerAddressModeRepeat, MTLSamplerAddressModeClampToEdge, MTLSamplerAddressModeMirrorRepeat, MTLSamplerAddressModeRepeat};
    static const MTLSamplerMipFilter mf[4] = {MTLSamplerMipFilterNotMipmapped, MTLSamplerMipFilterNearest, MTLSamplerMipFilterLinear, MTLSamplerMipFilterLinear};
    MTLSamplerDescriptor* d = [MTLSamplerDescriptor new];
    d.minFilter = k & 1 ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    d.magFilter = k & 2 ? MTLSamplerMinMagFilterLinear : MTLSamplerMinMagFilterNearest;
    d.mipFilter = mf[k >> 2 & 3];
    d.sAddressMode = am[k >> 4 & 3]; d.tAddressMode = am[k >> 6 & 3];
    d.maxAnisotropy = std::clamp<u32>(k >> 8 & 31, 1, 16);
    return R.smp[k] = [device() newSamplerStateWithDescriptor:d];
}

id<MTLRenderCommandEncoder> begin(id<MTLCommandBuffer> cb, const Cmd* c, bool resolve = false) {
    MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
    auto* a = rp.colorAttachments[0];
    a.texture = R.col; a.loadAction = MTLLoadActionLoad; a.storeAction = MTLStoreActionStore;
    if (c && (c->mask & 1)) { a.loadAction = MTLLoadActionClear; a.clearColor = MTLClearColorMake(c->rgba[0], c->rgba[1], c->rgba[2], c->rgba[3]); }
    if (resolve) { a.resolveTexture = R.res; a.storeAction = MTLStoreActionStoreAndMultisampleResolve; }
    rp.depthAttachment.texture = rp.stencilAttachment.texture = R.depth;
    rp.depthAttachment.loadAction = rp.stencilAttachment.loadAction = MTLLoadActionLoad;
    rp.depthAttachment.storeAction = rp.stencilAttachment.storeAction = MTLStoreActionStore;
    if (c && (c->mask & 2)) { rp.depthAttachment.loadAction = MTLLoadActionClear; rp.depthAttachment.clearDepth = c->z; }
    if (c && (c->mask & 4)) { rp.stencilAttachment.loadAction = MTLLoadActionClear; rp.stencilAttachment.clearStencil = c->stencil; }
    return [cb renderCommandEncoderWithDescriptor:rp];
}
void resolve(id<MTLCommandBuffer> cb) {
    if (R.msaa > 1 && R.stale) [begin(cb, nullptr, true) endEncoding];
    R.stale = false;
}
void readback(id<MTLComputePipelineState> p, id<MTLTexture> t, void* out) {
    r_flush(false);
    @autoreleasepool {
        id<MTLCommandBuffer> cb = [queue() commandBuffer];
        resolve(cb);
        struct { float sx, sy; int w, h; } r{float(R.iw) / R.w, float(R.ih) / R.h, R.w, R.h};
        id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
        [e setComputePipelineState:p];
        [e setTexture:t atIndex:0];
        [e setBuffer:R.rb offset:0 atIndex:0];
        [e setBytes:&r length:sizeof r atIndex:1];
        [e dispatchThreads:MTLSizeMake(R.w, R.h, 1) threadsPerThreadgroup:MTLSizeMake(16, 16, 1)];
        [e endEncoding];
        [cb commit];
        [cb waitUntilCompleted];
        memcpy(out, R.rb.contents, size_t(R.w) * R.h * 4);
    }
}
}  // namespace

bool r_is_open() { return R.col != nil; }
void r_size(int& w, int& h, float& sx, float& sy) { w = R.w; h = R.h; sx = R.w ? float(R.iw) / R.w : 1; sy = R.h ? float(R.ih) / R.h : 1; }

bool r_open(int w, int h) {
    @autoreleasepool {
        if (!init_once()) return false;
        if (R.col) r_close();
        float s = cfg.scale;
        if (s <= 0) {
            if (cfg.headless || hgfx::is_headless()) s = 3;
            else { int dw, dh; host_display_size(dw, dh); s = std::max(1.f, std::min(float(dw) / w, float(dh) / h)); }
        }
        s = std::min(s, 8192.f / std::max(w, h));
        R.w = w; R.h = h;
        R.iw = std::max(1, int(lroundf(w * s))); R.ih = std::max(1, int(lroundf(h * s)));
        int m = cfg.msaa >= 8 ? 8 : cfg.msaa >= 4 ? 4 : cfg.msaa >= 2 ? 2 : 1;
        while (m > 1 && ![device() supportsTextureSampleCount:m]) m /= 2;
        if (m != R.msaa) R.pipes.clear();
        R.msaa = m;
        R.res = target(MTLPixelFormatBGRA8Unorm, 1);
        R.col = m > 1 ? target(MTLPixelFormatBGRA8Unorm, m) : R.res;
        R.depth = target(MTLPixelFormatDepth32Float_Stencil8, m);
        R.out = target(MTLPixelFormatBGRA8Unorm, 1);
        R.rb = [device() newBufferWithLength:size_t(w) * h * 4 options:MTLResourceStorageModeShared];
        if (!R.col || !R.depth || !R.out) { r_close(); return false; }
        const float black[4] = {0, 0, 0, 1};
        r_clear(7, black, 1, 0);
        r_flush(false);
        logf("gl: framebuffer %dx%d -> %dx%d msaa %dx", w, h, R.iw, R.ih, m);
        return true;
    }
}
void r_close() {
    @autoreleasepool {
        R.cmd.clear();
        r_flush(true);
        R.col = R.res = R.depth = R.out = nil;
        R.rb = nil;
        for (auto& r : R.ring) r = Ring{};
    }
}
u32 r_state(const GState& s) {
    if (!R.st.empty() && !memcmp(&R.st.back(), &s, sizeof s)) return u32(R.st.size() - 1);
    R.st.push_back(s);
    return u32(R.st.size() - 1);
}
GVtx* r_verts(const DrawKey& k, u32 st, int n) {
    if (R.v.size() > 1500000) {
        GState keep = R.st[st];
        r_flush(false);
        st = r_state(keep);
    }
    size_t at = R.v.size();
    if (!R.cmd.empty() && !R.cmd.back().clear && R.cmd.back().st == st && R.cmd.back().k == k) R.cmd.back().count += n;
    else { Cmd c; c.k = k; c.st = st; c.first = u32(at); c.count = n; R.cmd.push_back(c); }
    R.v.resize(at + n);
    return &R.v[at];
}
void r_clear(u32 mask, const float* rgba, float z, u32 stencil) {
    Cmd c; c.clear = true; c.mask = mask; c.z = z; c.stencil = stencil;
    memcpy(c.rgba, rgba, 16);
    R.cmd.push_back(c);
}

void r_flush(bool wait) {
    @autoreleasepool {
        if (!R.cmd.empty() && R.col) {
            auto al = [](size_t n) { return (n + 255) & ~size_t(255); };
            size_t nv = R.v.size() * sizeof(GVtx), ns = R.st.size() * sizeof(GState);
            size_t os = al(nv + 16), tot = os + al(ns + 16);
            Ring& r = R.ring[R.ri];
            R.ri = (R.ri + 1) % 6;
            if (r.cb) [r.cb waitUntilCompleted];
            if (!r.buf || r.buf.length < tot)
                r.buf = [device() newBufferWithLength:std::max<size_t>(tot * 3 / 2, 1 << 20) options:MTLResourceStorageModeShared];
            u8* m = (u8*)r.buf.contents;
            if (nv) memcpy(m, R.v.data(), nv);
            if (ns) memcpy(m + os, R.st.data(), ns);
            id<MTLCommandBuffer> cb = [queue() commandBuffer];
            r.cb = cb;
            id<MTLRenderCommandEncoder> e = nil;
            DrawKey last; bool have = false; u32 lst = ~0u;
            auto open = [&](const Cmd* c) {
                if (e) [e endEncoding];
                e = begin(cb, c);
                have = false; lst = ~0u; R.stale = true;
                [e setVertexBuffer:r.buf offset:0 atIndex:0];
                [e setFragmentBuffer:r.buf offset:os atIndex:0];
                [e setFrontFacingWinding:MTLWindingCounterClockwise];
            };
            for (auto& c : R.cmd) {
                if (c.clear) { open(&c); continue; }
                if (!e) open(nullptr);
                const DrawKey& k = c.k;
                if (!have || k.pipe != last.pipe) {
                    id<MTLRenderPipelineState> p = pipe(k.pipe);
                    if (!p) { have = false; continue; }
                    [e setRenderPipelineState:p];
                }
                if (!have || k.depth != last.depth) [e setDepthStencilState:dstate(k.depth)];
                if (!have || k.sref != last.sref) [e setStencilReferenceValue:k.sref];
                if (!have || k.cull != last.cull) [e setCullMode:k.cull == 1 ? MTLCullModeFront : k.cull == 2 ? MTLCullModeBack : MTLCullModeNone];
                if (!have || memcmp(k.sc, last.sc, 16))
                    [e setScissorRect:(MTLScissorRect){NSUInteger(k.sc[0]), NSUInteger(k.sc[1]), NSUInteger(k.sc[2]), NSUInteger(k.sc[3])}];
                if (!have || memcmp(k.vp, last.vp, 24)) [e setViewport:(MTLViewport){k.vp[0], k.vp[1], k.vp[2], k.vp[3], k.vp[4], k.vp[5]}];
                if (!have || memcmp(k.bias, last.bias, 8)) [e setDepthBias:k.bias[0] slopeScale:k.bias[1] clamp:0];
                if (!have || memcmp(k.bcol, last.bcol, 16)) [e setBlendColorRed:k.bcol[0] green:k.bcol[1] blue:k.bcol[2] alpha:k.bcol[3]];
                for (int i = 0; i < NUNIT; i++) {
                    if (!have || k.tex[i] != last.tex[i]) [e setFragmentTexture:k.tex[i] ? (__bridge id<MTLTexture>)k.tex[i] : R.dummy atIndex:i];
                    if (!have || k.smp[i] != last.smp[i]) [e setFragmentSamplerState:sampler(k.smp[i]) atIndex:i];
                }
                if (c.st != lst) { [e setFragmentBufferOffset:os + c.st * sizeof(GState) atIndex:0]; lst = c.st; }
                [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:c.first vertexCount:c.count];
                last = k; have = true;
            }
            if (e) [e endEncoding];
            [cb commit];
            if (wait) [cb waitUntilCompleted];
        } else if (wait) {
            for (auto& r : R.ring) if (r.cb) [r.cb waitUntilCompleted];
        }
        R.v.clear(); R.st.clear(); R.cmd.clear();
        for (void* p : R.dead) CFRelease(p);
        R.dead.clear();
        r_epoch++;
    }
}

void r_present(float gamma) {
    if (!R.col) return;
    r_flush(false);
    @autoreleasepool {
        id<MTLCommandBuffer> cb = [queue() commandBuffer];
        resolve(cb);
        MTLRenderPassDescriptor* rp = [MTLRenderPassDescriptor renderPassDescriptor];
        rp.colorAttachments[0].texture = R.out;
        rp.colorAttachments[0].loadAction = MTLLoadActionDontCare;
        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        id<MTLRenderCommandEncoder> e = [cb renderCommandEncoderWithDescriptor:rp];
        float g = fabsf(gamma - 1) > 0.001f ? 1 / gamma : 1;
        [e setRenderPipelineState:R.outp];
        [e setFragmentTexture:R.res atIndex:0];
        [e setFragmentBytes:&g length:4 atIndex:0];
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
        [e endEncoding];
        [cb commit];
        host_present_texture((__bridge void*)R.out, float(R.w) / R.h);
    }
}

void* r_tex(int w, int h, int levels, const u32* const* data) {
    @autoreleasepool {
        MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:w height:h mipmapped:NO];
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
void r_tex_free(void* t) { if (t) R.dead.push_back(t); }
void r_read(u32* out) { readback(R.rdc, R.res, out); }
void r_read_depth(float* out) { readback(R.msaa > 1 ? R.rddms : R.rdd, R.depth, out); }

}  // namespace ogl
