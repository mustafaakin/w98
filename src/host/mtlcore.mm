// Platform-neutral Metal core shared by the AppKit host and any other host (e.g. UIKit):
// device, queue, frame ownership, presentation, capture and upscaler selection.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include "hostint.h"
#include <pthread.h>

using namespace hgfx;

// ---------------------------------------------------------------- fiber -> main stack
extern "C" void hgfx_call_on_stack(void (*fn)(void*), void* ctx, void* sp);
asm(R"(
.text
.p2align 2
.private_extern _hgfx_call_on_stack
_hgfx_call_on_stack:
    stp x29, x30, [sp, #-32]!
    str x19, [sp, #16]
    mov x29, sp
    mov x19, sp
    mov sp, x2
    mov x9, x0
    mov x0, x1
    blr x9
    mov sp, x19
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
)");

static uintptr_t g_stack_top, g_stack_bot, g_anchor;
static bool g_hopped;

static uintptr_t cur_sp() { uintptr_t sp; asm volatile("mov %0, sp" : "=r"(sp)); return sp; }

void hgfx::on_main_stack(void (*fn)(void*), void* ctx) {
    if (!pthread_main_np()) return fn(ctx);
    if (!g_stack_top) {
        g_stack_top = uintptr_t(pthread_get_stackaddr_np(pthread_self()));
        g_stack_bot = g_stack_top - pthread_get_stacksize_np(pthread_self());
    }
    uintptr_t sp = cur_sp();
    if (sp > g_stack_bot && sp <= g_stack_top) {
        if (!g_hopped && (!g_anchor || sp < g_anchor)) g_anchor = sp;
        return fn(ctx);
    }
    if (g_hopped) return fn(ctx);
    // The scheduler frame that switched to this fiber sits near the anchor; stay well below it.
    uintptr_t base = g_anchor ? g_anchor : g_stack_top;
    uintptr_t margin = std::min<uintptr_t>(1 << 20, (g_stack_top - g_stack_bot) / 4);  // iOS main stacks are ~1 MiB
    uintptr_t target = (base - margin) & ~uintptr_t(15);
    if (target < g_stack_bot + margin) return fn(ctx);
    g_hopped = true;
    hgfx_call_on_stack(fn, ctx, (void*)target);
    g_hopped = false;
}

static struct {
    bool inited = false, headless = true;
    id<MTLDevice> dev;
    id<MTLCommandQueue> q;
    id<MTLTexture> frame;        // owned copy of the last presented frame
    // On iOS a drawable can hold up the queue it is drawn on for most of a refresh, stalling any
    // readback behind it. Draw to the screen from a second queue and rotate the frame copies.
    id<MTLCommandQueue> pq;
    id<MTLEvent> ready, shown;
    u64 seq = 0;
    id<MTLTexture> ring[4];
    u64 used[4] = {};
    int fi = 0;
    id<MTLBuffer> upload[3];
    int upi = 0;
    dispatch_semaphore_t inflight;
    float aspect = 4.0f / 3.0f;
    int gw = 640, gh = 480;      // guest-ish size for relative motion
    Up mode = Up::Auto;
    PlatformHooks hooks;
} H;

namespace hgfx {
id<MTLDevice> device() { return H.dev; }
id<MTLCommandQueue> queue() { return H.q; }
bool is_headless() { return H.headless; }
id<MTLLibrary> compile(const char* src, const char* what) {
    NSError* err = nil;
    id<MTLLibrary> lib = [H.dev newLibraryWithSource:[NSString stringWithUTF8String:src] options:nil error:&err];
    if (!lib) logf("host: %s shader: %s", what, err.localizedDescription.UTF8String);
    return lib;
}
id<MTLTexture> make_tex(int w, int h, MTLPixelFormat fmt, MTLTextureUsage usage, MTLStorageMode st) {
    MTLTextureDescriptor* d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:fmt width:w height:h mipmapped:NO];
    d.usage = usage;
    d.storageMode = st;
    return [H.dev newTextureWithDescriptor:d];
}
}  // namespace hgfx

VRect hgfx::fit(int w, int h, float aspect) {
    int rw = w, rh = int(lroundf(w / aspect));
    if (rh > h) { rh = h; rw = int(lroundf(h * aspect)); }
    rw = std::clamp(rw, 1, std::max(w, 1)); rh = std::clamp(rh, 1, std::max(h, 1));
    return {(w - rw) / 2, (h - rh) / 2, rw, rh};
}

static void ensure_frame(int w, int h) {
    if (H.pq) {
        H.fi = (H.fi + 1) & 3;
        id<MTLTexture> t = H.ring[H.fi];
        if (!t || int(t.width) != w || int(t.height) != h)
            H.ring[H.fi] = t = make_tex(w, h, MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget);
        H.frame = t;
        return;
    }
    if (H.frame && int(H.frame.width) == w && int(H.frame.height) == h) return;
    H.frame = make_tex(w, h, MTLPixelFormatBGRA8Unorm, MTLTextureUsageShaderRead | MTLTextureUsageRenderTarget);
}

static id<MTLCommandBuffer> begin_cb() {
    dispatch_semaphore_wait(H.inflight, DISPATCH_TIME_FOREVER);
    id<MTLCommandBuffer> cb = [H.q commandBuffer];
    if (H.pq) return cb;
    dispatch_semaphore_t s = H.inflight;
    [cb addCompletedHandler:^(id<MTLCommandBuffer>) { dispatch_semaphore_signal(s); }];
    return cb;
}


bool hgfx::core_init(bool headless, const PlatformHooks& hooks) {
    if (H.inited) return false;
    H.inited = true;
    H.headless = headless;
    H.hooks = hooks;
    main_stack([&] {
        @autoreleasepool {
            H.dev = MTLCreateSystemDefaultDevice();
            if (!H.dev) fatal("host: no Metal device");
            H.q = [H.dev newCommandQueueWithMaxCommandBufferCount:256];
            H.inflight = dispatch_semaphore_create(3);
#if TARGET_OS_IOS
            if (hooks.present) {
                H.pq = [H.dev newCommandQueue];
                H.ready = [H.dev newEvent]; H.shown = [H.dev newEvent];
            }
#endif
            upscale_init();
            H.mode = upscale_parse(cfg.upscale);
            if (H.mode == Up::AI && !neural_load()) {
                logf("host: 'ai' upscaler unavailable, falling back to 'auto'");
                H.mode = Up::Auto;
            }
        }
    });
    return true;
}

static void finish_cb(id<MTLCommandBuffer> cb) {
    if (H.pq) {
        dispatch_semaphore_t s = H.inflight;
        u64 n = ++H.seq;
        [cb encodeSignalEvent:H.ready value:n];
        [cb commit];
        id<MTLCommandBuffer> p = [H.pq commandBuffer];
        [p encodeWaitForEvent:H.ready value:n];
        H.hooks.present(p);
        [p encodeSignalEvent:H.shown value:n];
        [p addCompletedHandler:^(id<MTLCommandBuffer>) { dispatch_semaphore_signal(s); }];
        [p commit];
        H.used[H.fi] = n;
        return;
    }
    if (H.frame && H.hooks.present) H.hooks.present(cb);
    [cb commit];
}
static id<MTLCommandBuffer> frame_cb() {
    id<MTLCommandBuffer> cb = begin_cb();
    if (H.pq && H.used[H.fi]) [cb encodeWaitForEvent:H.shown value:H.used[H.fi]];
    return cb;
}

void hgfx::core_encode(id<MTLCommandBuffer> cb, id<MTLTexture> dst) {
    if (H.frame) upscale_encode(cb, H.frame, dst, fit(int(dst.width), int(dst.height), H.aspect), H.mode);
}
void hgfx::core_redraw() {
    if (!H.frame || !H.hooks.present) return;
    @autoreleasepool {
        finish_cb(begin_cb());
    }
}
bool hgfx::core_has_frame() { return H.frame != nil; }
float hgfx::core_aspect() { return H.aspect; }
void hgfx::core_guest_size(int& w, int& h) { w = H.gw; h = H.gh; }

const char* hgfx::core_cycle_upscale() {
    static const Up order[] = {Up::Auto, Up::AI, Up::Sharp, Up::Off};
    int i = 0;
    while (order[i] != H.mode) i++;
    do {
        i = (i + 1) % 4;
        H.mode = order[i];
    } while (H.mode == Up::AI && !neural_load());
    cfg.upscale = upscale_name(H.mode);
    logf("host: upscale %s", upscale_name(H.mode));
    return upscale_name(H.mode);
}

static void ensure_init() { if (!H.inited) host_init(cfg.title, cfg.headless); }

// Frame recorder hook (src/rec.cpp). Null pixels mean the frame must be read back.
void (*g_present_hook)(const u32* px, int w, int h);

void host_present(const u32* bgra, int w, int h) {
    if (!bgra || w <= 0 || h <= 0) return;
    ensure_init();
    main_stack([&] {
        @autoreleasepool {
            ensure_frame(w, h);
            H.aspect = float(w) / h;
            H.gw = w; H.gh = h;
            id<MTLCommandBuffer> cb = frame_cb();
            size_t n = size_t(w) * h * 4;
            H.upi = (H.upi + 1) % 3;
            if (!H.upload[H.upi] || H.upload[H.upi].length < n)
                H.upload[H.upi] = [H.dev newBufferWithLength:n options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];
            memcpy(H.upload[H.upi].contents, bgra, n);
            id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
            [b copyFromBuffer:H.upload[H.upi] sourceOffset:0 sourceBytesPerRow:w * 4 sourceBytesPerImage:n
                   sourceSize:MTLSizeMake(w, h, 1) toTexture:H.frame destinationSlice:0 destinationLevel:0
            destinationOrigin:MTLOriginMake(0, 0, 0)];
            [b endEncoding];
            finish_cb(cb);
        }
    });
    if (g_present_hook) g_present_hook(bgra, w, h);
}

void host_present_texture(void* tex, float aspect) {
    if (!tex) return;
    ensure_init();
    main_stack([&] {
        @autoreleasepool {
            id<MTLTexture> t = (__bridge id<MTLTexture>)tex;
            int w = int(t.width), h = int(t.height);
            ensure_frame(w, h);
            H.aspect = aspect > 0.1f && aspect < 10 ? aspect : float(w) / h;
            H.gh = g_screen_h > 0 ? g_screen_h : 480;
            H.gw = g_screen_w > 0 ? g_screen_w : 640;
            id<MTLCommandBuffer> cb = frame_cb();
            if (t.pixelFormat == MTLPixelFormatBGRA8Unorm) {
                id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
                [b copyFromTexture:t toTexture:H.frame];
                [b endEncoding];
            } else upscale_encode(cb, t, H.frame, {0, 0, w, h}, Up::Off);
            finish_cb(cb);
        }
    });
    if (g_present_hook) g_present_hook(nullptr, 0, 0);
}

static void readback(id<MTLTexture> t, std::vector<u32>& out) {
    int w = int(t.width), h = int(t.height);
    size_t n = size_t(w) * h * 4;
    id<MTLBuffer> buf = [H.dev newBufferWithLength:n options:MTLResourceStorageModeShared];
    id<MTLCommandBuffer> cb = [H.q commandBuffer];
    id<MTLBlitCommandEncoder> b = [cb blitCommandEncoder];
    [b copyFromTexture:t sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0) sourceSize:MTLSizeMake(w, h, 1)
              toBuffer:buf destinationOffset:0 destinationBytesPerRow:w * 4 destinationBytesPerImage:n];
    [b endEncoding];
    [cb commit];
    [cb waitUntilCompleted];
    out.resize(size_t(w) * h);
    memcpy(out.data(), buf.contents, n);
    for (auto& p : out) p |= 0xFF000000;
}

bool host_capture(std::vector<u32>& bgra, int& w, int& h) {
    if (!H.frame) return false;
    main_stack([&] {
        @autoreleasepool {
            readback(H.frame, bgra);
            w = int(H.frame.width); h = int(H.frame.height);
        }
    });
    return true;
}

void* host_mtl_device() { ensure_init(); return (__bridge void*)H.dev; }
void* host_mtl_queue() { ensure_init(); return (__bridge void*)H.q; }

void host_display_size(int& w, int& h) {
    ensure_init();
    if (H.hooks.display_size) main_stack([&] { H.hooks.display_size(w, h); });
    else { w = 1920; h = 1440; }
}

bool hgfx::render_offscreen(int w, int h, std::vector<u32>& out) {
    if (!H.frame) return false;
    @autoreleasepool {
        id<MTLTexture> t = make_tex(w, h, MTLPixelFormatBGRA8Unorm, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead);
        id<MTLCommandBuffer> cb = [H.q commandBuffer];
        upscale_encode(cb, H.frame, t, fit(w, h, H.aspect), H.mode);
        [cb commit];
        readback(t, out);
    }
    return true;
}
void hgfx::set_upscale(const std::string& m) { H.mode = upscale_parse(m); }
std::string hgfx::upscale_mode() { return upscale_name(H.mode); }
bool hgfx::ai_available() { ensure_init(); return neural_load(); }

