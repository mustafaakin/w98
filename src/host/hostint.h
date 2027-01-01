// Internal interface shared by the host and Glide modules.
#pragma once
#include "rt.h"
#include "host.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace hgfx {

// Runs fn on the real main-thread stack when called from a fiber stack.
// AppKit and some Metal paths inspect the thread's stack bounds.
void on_main_stack(void (*fn)(void*), void* ctx);
template <class F> inline void main_stack(F&& f) {
    on_main_stack([](void* p) { (*static_cast<F*>(p))(); }, &f);
}

bool is_headless();

// Test hooks: render the last frame through the presentation/upscale path
// into an offscreen target of the given size.
bool render_offscreen(int w, int h, std::vector<u32>& out);
void set_upscale(const std::string& mode);
std::string upscale_mode();
bool ai_available();
// Key mapping lookup (mac keycode -> vk/dik). Returns false if unmapped.
bool map_key(int mac, int& vk, int& dik);

}  // namespace hgfx

#ifdef __OBJC__
#import <Metal/Metal.h>
namespace hgfx {

enum class Up { Off, Sharp, Auto, AI };

id<MTLDevice> device();
id<MTLCommandQueue> queue();
id<MTLLibrary> compile(const char* src, const char* what);
id<MTLTexture> make_tex(int w, int h, MTLPixelFormat fmt, MTLTextureUsage usage, MTLStorageMode st = MTLStorageModePrivate);

// Shared Metal core (mtlcore.mm). Implements host_present, host_present_texture, host_capture,
// host_mtl_device, host_mtl_queue and host_display_size. A platform host calls core_init from
// host_init and supplies hooks to put frames on screen.
struct PlatformHooks {
    void (*present)(id<MTLCommandBuffer> cb) = nullptr;  // acquire a drawable, core_encode into it, schedule present
    void (*display_size)(int& w, int& h) = nullptr;
};
bool core_init(bool headless, const PlatformHooks& hooks);  // false if already initialized
void core_encode(id<MTLCommandBuffer> cb, id<MTLTexture> dst);  // letterboxed, upscaled last frame
void core_redraw();
bool core_has_frame();
float core_aspect();
void core_guest_size(int& w, int& h);
const char* core_cycle_upscale();

// Upscaler (upscale.mm). Draws src into the viewport rect of dst, clearing the rest to black.
struct VRect { int x, y, w, h; };
VRect fit(int w, int h, float aspect);
void upscale_init();
void upscale_encode(id<MTLCommandBuffer> cb, id<MTLTexture> src, id<MTLTexture> dst, VRect r, Up mode);
const char* upscale_name(Up m);
Up upscale_parse(const std::string& s);

// Neural upscaler (neural.mm). Returns a 2x texture or nil.
bool neural_load();
id<MTLTexture> neural_encode(id<MTLCommandBuffer> cb, id<MTLTexture> src);

}  // namespace hgfx
#endif
