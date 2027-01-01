// WGL contexts, pixel formats and the OpenGL export registry.
#include "glint.h"
#include "glstubs.h"
#include "core.h"
#include "games.h"

extern u64 g_frames;
bool user_client_rect(u32 hwnd, int& x, int& y, int& w, int& h);

using namespace ogl;

namespace ogl {
static Ctx* null_ctx() { static Ctx* c = new Ctx; return c; }
Ctx* C = null_ctx();
}

namespace {
struct Ent { ApiFn fn; int n; bool ext; u32 thunk; };
std::map<std::string, Ent>& reg() { static std::map<std::string, Ent> m; return m; }
std::map<u32, Ctx*> ctxs;
u32 next_ctx = 0x10001;
Ctx* current;
std::map<u32, u32> formats;  // window -> format
int interval = 1;
u64 last_swap, last_present;
bool front_dirty;

struct PF { u8 color, alpha, depth, stencil; };
const PF pfs[] = {{32, 8, 24, 8}, {32, 0, 24, 8}, {32, 8, 16, 0}, {32, 0, 16, 0}, {24, 0, 24, 8}, {16, 0, 16, 0}, {16, 0, 24, 8}, {32, 8, 32, 8}};
constexpr u32 NPF = std::size(pfs);

u32 win_of(u32 dc) {
    static u32 fn = api_find("user32.dll", "WindowFromDC");
    u32 w = fn && dc ? guest_call(fn, {dc}) : 0;
    return w ? w : main_hwnd();
}
void win_size(u32 dc, int& w, int& h) {
    int x, y;
    if (!user_client_rect(win_of(dc), x, y, w, h) || w < 16 || h < 16 || w > 4096 || h > 4096) {
        w = g_screen_w > 0 ? g_screen_w : 640; h = g_screen_h > 0 ? g_screen_h : 480;
    }
}
void open_fb(int w, int h) {
    if (g_screen_w != w || g_screen_h != h) set_screen(w, h);
    r_open(w, h);
    for (auto& [k, c] : ctxs) c->dirty = true;
}
float gamma_now() {
    static u32 fn = api_find("gdi32.dll", "GetDeviceGammaRamp"), buf;
    if (!fn) return 1;
    if (!buf) buf = galloc(1536);
    if (!guest_call(fn, {C->dc, buf})) return 1;
    double sum = 0; int n = 0;
    for (int i = 32; i < 224; i += 16) for (int c = 0; c < 3; c++) {
        double y = r16(buf + 2 * (c * 256 + i)) / 65535.0;
        if (y > .01 && y < .99) { sum += log(i / 255.0) / log(y); n++; }
    }
    float g = n ? std::clamp(float(sum / n), .2f, 5.f) : 1;
    return fabsf(g - 1) < .03f ? 1 : g;
}
void present() {
    static float g = 1; static u32 n;
    if (n++ % 30 == 0) g = gamma_now();
    front_dirty = false; last_present = now_us();
    g_frames++;
    r_present(g);
}

u32 gstring(const char* s) {
    static std::map<std::string, u32> m;
    u32& p = m[s];
    if (!p) p = gstrdup(s);
    return p;
}
const char* kExt =
    "GL_ARB_multitexture GL_ARB_texture_env_add GL_ARB_texture_env_combine GL_ARB_texture_env_dot3 GL_ARB_texture_env_crossbar "
    "GL_ARB_texture_compression GL_ARB_texture_mirrored_repeat GL_ARB_transpose_matrix "
    "GL_EXT_texture_env_add GL_EXT_texture_env_combine GL_EXT_texture_env_dot3 GL_EXT_compiled_vertex_array "
    "GL_EXT_draw_range_elements GL_EXT_vertex_array GL_EXT_texture_object GL_EXT_subtexture GL_EXT_copy_texture "
    "GL_EXT_paletted_texture GL_EXT_shared_texture_palette GL_EXT_bgra GL_EXT_abgr GL_EXT_packed_pixels "
    "GL_EXT_texture_edge_clamp GL_SGIS_texture_edge_clamp GL_EXT_texture_lod_bias GL_EXT_texture_filter_anisotropic "
    "GL_EXT_texture_compression_s3tc GL_SGIS_generate_mipmap GL_EXT_secondary_color GL_EXT_separate_specular_color "
    "GL_EXT_fog_coord GL_EXT_blend_minmax GL_EXT_blend_subtract GL_EXT_blend_color GL_EXT_blend_func_separate "
    "GL_EXT_stencil_wrap GL_EXT_rescale_normal WGL_EXT_swap_control WGL_EXT_extensions_string";
}

namespace ogl {
// Extension entry points are exported too: some engines resolve them with GetProcAddress.
void def(const char* name, int n, ApiFn fn, bool ext) {
    reg()[name] = {fn, n, ext, 0};
    api_def("opengl32.dll", name, n, fn);
    if (ext && name[0] == 'g' && !std::string(name).ends_with("EXT"))
        for (auto sfx : {"ARB", "EXT"}) { std::string k = std::string(name) + sfx; reg()[k] = {fn, n, ext, 0}; api_def("opengl32.dll", k.c_str(), n, fn); }
}
u32 find_proc(const std::string& n) {
    auto i = reg().find(n);
    if (i == reg().end()) return 0;
    return api_find("opengl32.dll", n.c_str());
}
void def_stubs() {
    for (auto& s : kStubs) def(s.name, s.n, [](const Args&) -> u32 { return 0; });
}
static struct Stubs { Stubs() { def_stubs(); } } stubs;
void fit_framebuffer(int w, int h) {
    if (!current || !r_is_open() || w < 320 || h < 200 || w > 4096 || h > 4096) return;
    int fw, fh; float sx, sy; r_size(fw, fh, sx, sy);
    if (w == fw && h == fh) return;
    int cw, ch; win_size(C->dc, cw, ch);
    // Follow the window, and grow when a full-window viewport exceeds what the window reported.
    if ((w == cw && h == ch) || w > fw || h > fh) open_fb(w == cw && h == ch ? w : std::max(w, fw), w == cw && h == ch ? h : std::max(h, fh));
}
}

// gldriver=<dll> in games/<id>.ini: a guest OpenGL driver that expects to intercept gdi32's pixel format calls.
static u32 guest_drv(const char* n) {
    static std::string drv = g_game.get("gldriver");
    if (drv.empty()) return 0;
    Module* m = mod_find(drv);
    return m && !m->builtin ? mod_proc(m, n) : 0;
}
u32 ogl_choose_pixel_format(u32 dc, u32 p) {
    if (u32 f = guest_drv("wglChoosePixelFormat")) return guest_call(f, {dc, p});
    if (!gok(p)) return 1;
    int color = r8(p + 9), alpha = r8(p + 16), depth = r8(p + 23), sten = r8(p + 24);
    if (!color) color = 32;
    int best = 0, score = 1 << 30;
    for (u32 i = 0; i < NPF; i++) {
        const PF& f = pfs[i];
        int s = abs(f.color - color) * 4 + (f.depth < depth ? 200 : (f.depth - depth)) + (f.stencil < sten ? 100 : 0) + (f.alpha < alpha ? 50 : 0);
        if (s < score) { score = s; best = i; }
    }
    return best + 1;
}
u32 ogl_describe_pixel_format(u32 dc, u32 i, u32 size, u32 p) {
    if (u32 f = guest_drv("wglDescribePixelFormat")) return guest_call(f, {dc, i, size, p});
    if (!gok(p)) return NPF;
    if (i < 1 || i > NPF) return 0;
    const PF& f = pfs[i - 1];
    u8 d[40] = {40, 0, 1, 0, 0x25};  // draw to window, OpenGL, double buffered
    d[9] = f.color;
    if (f.color == 16) { d[10] = 5; d[11] = 11; d[12] = 6; d[13] = 5; d[14] = 5; }
    else { d[10] = d[12] = d[14] = 8; d[11] = 16; d[13] = 8; }
    if (f.alpha) { d[16] = 8; d[17] = 24; }
    d[23] = f.depth; d[24] = f.stencil;
    memcpy(gptr(p), d, std::min<u32>(size, 40));
    return NPF;
}
u32 ogl_set_pixel_format(u32 dc, u32 i, u32 p) {
    if (u32 f = guest_drv("wglSetPixelFormat")) return guest_call(f, {dc, i, p});
    if (i < 1 || i > NPF) return 0;
    formats[win_of(dc)] = i;
    return 1;
}
u32 ogl_get_pixel_format(u32 dc) {
    if (u32 f = guest_drv("wglGetPixelFormat")) return guest_call(f, {dc});
    auto i = formats.find(win_of(dc)); return i == formats.end() ? 0 : i->second; }
u32 ogl_swap_buffers(u32 dc) {
    if (u32 f = guest_drv("wglSwapBuffers")) return guest_call(f, {dc});
    if (!r_is_open() || ctxs.empty()) return 1;
    static int force = g_game.num_opt("glvsync", -1);  // glvsync=1 caps games that turn vsync off
    int iv = force >= 0 ? force : interval;
    if (iv > 0) {
        u64 period = 16667ull * std::min(iv, 4), now = now_us(), next = last_swap + period;
        if (last_swap && next > now) { r_flush(false); sched_sleep(u32((next - now + 500) / 1000)); last_swap = next; }
        else last_swap = now;
    }
    present();
    return 1;
}

#define WGL(n, c) API("opengl32.dll", n, c)
static void init() {
    static bool done;
    if (done) return;
    done = true;
    on_tick([] { if (front_dirty && r_is_open() && now_us() - last_present > 16000) present(); });
}
static void flush(bool wait) {
    if (!current || !r_is_open()) return;
    r_flush(wait);
    u32 b = C->s.drawbuf;
    if (b == GL_FRONT || b == GL_FRONT_LEFT || b == GL_FRONT_AND_BACK) front_dirty = true;
}
GLF(glFlush, 0) { flush(false); return 0; }
GLF(glFinish, 0) { flush(true); return 0; }
GLF(glGetString, 1) {
    if (!current) return 0;
    switch (a[0]) {
    case GL_VENDOR: return gstring("w98");
    case GL_RENDERER: return gstring("w98 Metal");
    case GL_VERSION: return gstring("1.3.0");
    case GL_EXTENSIONS: return gstring(kExt);
    }
    err(GL_INVALID_ENUM); return 0;
}

WGL(wglCreateContext, 1) {
    init();
    auto* c = new Ctx;
    c->handle = next_ctx++; c->dc = a[0];
    ctxs[c->handle] = c;
    return c->handle;
}
WGL(wglCreateLayerContext, 2) { return a[1] ? 0 : api_wglCreateContext(a); }
WGL(wglMakeCurrent, 2) {
    init();
    if (!a[1]) { current = nullptr; C = null_ctx(); return 1; }
    auto i = ctxs.find(a[1]);
    if (i == ctxs.end()) return 0;
    current = C = i->second; C->dc = a[0];
    C->dirty = C->mdirty = true;
    if (!C->sized) {
        int w, h; win_size(a[0], w, h);
        int fw, fh; float sx, sy; r_size(fw, fh, sx, sy);
        if (!r_is_open() || fw != w || fh != h) open_fb(w, h);
        if (!r_is_open()) { current = nullptr; C = null_ctx(); return 0; }
        C->s.vp[2] = C->s.sc[2] = w; C->s.vp[3] = C->s.sc[3] = h;
        C->sized = true;
    }
    return 1;
}
WGL(wglDeleteContext, 1) {
    auto i = ctxs.find(a[0]);
    if (i == ctxs.end()) return 0;
    if (current == i->second) { current = nullptr; C = null_ctx(); }
    delete i->second; ctxs.erase(i);
    if (ctxs.empty()) r_close();
    return 1;
}
WGL(wglGetCurrentContext, 0) { return current ? current->handle : 0; }
WGL(wglGetCurrentDC, 0) { return current ? current->dc : 0; }
WGL(wglShareLists, 2) {
    auto x = ctxs.find(a[0]), y = ctxs.find(a[1]);
    if (x == ctxs.end() || y == ctxs.end()) return 0;
    y->second->sh = x->second->sh; return 1;
}
WGL(wglCopyContext, 3) {
    auto x = ctxs.find(a[0]), y = ctxs.find(a[1]);
    if (x == ctxs.end() || y == ctxs.end()) return 0;
    y->second->s = x->second->s; y->second->dirty = true; return 1;
}
WGL(wglGetProcAddress, 1) {
    init();
    std::string n = gok(a[0]) ? gstr(a[0]) : "";
    u32 r = find_proc(n);
    if (!r) logf("gl: wglGetProcAddress(%s) -> null", n.c_str());
    return r;
}
WGL(wglGetDefaultProcAddress, 1) { init(); return gok(a[0]) ? find_proc(gstr(a[0])) : 0; }
WGL(wglChoosePixelFormat, 2) { return ogl_choose_pixel_format(a[0], a[1]); }
WGL(wglDescribePixelFormat, 4) { return ogl_describe_pixel_format(a[0], a[1], a[2], a[3]); }
WGL(wglSetPixelFormat, 3) { return ogl_set_pixel_format(a[0], a[1], a[2]); }
WGL(wglGetPixelFormat, 1) { return ogl_get_pixel_format(a[0]); }
WGL(wglSwapBuffers, 1) { return ogl_swap_buffers(a[0]); }
WGL(wglSwapLayerBuffers, 2) { return ogl_swap_buffers(a[0]); }
WGL(wglDescribeLayerPlane, 5) { return 0; }
WGL(wglSetLayerPaletteEntries, 5) { return 0; }
WGL(wglGetLayerPaletteEntries, 5) { return 0; }
WGL(wglRealizeLayerPalette, 3) { return 0; }
static u32 font_lists(const Args& a) {
    if (!current || a[2] > 65536) return 0;
    for (u32 i = 0; i < a[2]; i++) {
        auto l = std::make_shared<List>();
        l->ops.push_back([] { C->s.rpos.x += 8; });
        C->sh->lists[a[3] + i] = l;
    }
    return 1;
}
WGL(wglUseFontBitmapsA, 4) { return font_lists(a); }
WGL(wglUseFontBitmapsW, 4) { return font_lists(a); }
WGL(wglUseFontOutlinesA, 8) { if (gok(a[7]) && a[2] < 65536) memset(gptr(a[7]), 0, 24 * a[2]); return font_lists(a); }
WGL(wglUseFontOutlinesW, 8) { if (gok(a[7]) && a[2] < 65536) memset(gptr(a[7]), 0, 24 * a[2]); return font_lists(a); }

GLX(wglSwapIntervalEXT, 1) { interval = std::max(0, a.i(0)); return 1; }
GLX(wglGetSwapIntervalEXT, 0) { return interval; }
GLX(wglGetExtensionsStringEXT, 0) { return gstring("WGL_EXT_swap_control WGL_EXT_extensions_string WGL_ARB_extensions_string"); }
GLX(wglGetExtensionsStringARB, 1) { return gstring("WGL_EXT_swap_control WGL_EXT_extensions_string WGL_ARB_extensions_string"); }

// EXT_vertex_array variants carry an extra count argument.
static u32 via(const char* n, std::initializer_list<u32> v) {
    static u32 buf = galloc(64);
    int i = 0; for (u32 x : v) w32(buf + 4 * i++, x);
    return reg()[n].fn(Args{nullptr, buf});
}
GLX(glVertexPointerEXT, 5) { return via("glVertexPointer", {a[0], a[1], a[2], a[4]}); }
GLX(glColorPointerEXT, 5) { return via("glColorPointer", {a[0], a[1], a[2], a[4]}); }
GLX(glTexCoordPointerEXT, 5) { return via("glTexCoordPointer", {a[0], a[1], a[2], a[4]}); }
GLX(glNormalPointerEXT, 4) { return via("glNormalPointer", {a[0], a[1], a[3]}); }
GLX(glIndexPointerEXT, 4) { return 0; }
GLX(glEdgeFlagPointerEXT, 3) { return 0; }
GLX(glArrayElementArrayEXT, 3) { return 0; }
GLX(glAddSwapHintRectWIN, 4) { return 0; }
// EXT aliases of core entry points.
GLX(glGenTexturesEXT, 2) { return via("glGenTextures", {a[0], a[1]}); }
GLX(glDeleteTexturesEXT, 2) { return via("glDeleteTextures", {a[0], a[1]}); }
GLX(glBindTextureEXT, 2) { return via("glBindTexture", {a[0], a[1]}); }
GLX(glIsTextureEXT, 1) { return via("glIsTexture", {a[0]}); }
GLX(glAreTexturesResidentEXT, 3) { return via("glAreTexturesResident", {a[0], a[1], a[2]}); }
GLX(glPrioritizeTexturesEXT, 3) { return via("glPrioritizeTextures", {a[0], a[1], a[2]}); }
GLX(glTexSubImage1DEXT, 7) { return via("glTexSubImage1D", {a[0], a[1], a[2], a[3], a[4], a[5], a[6]}); }
GLX(glTexSubImage2DEXT, 9) { return via("glTexSubImage2D", {a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8]}); }
GLX(glCopyTexImage1DEXT, 7) { return via("glCopyTexImage1D", {a[0], a[1], a[2], a[3], a[4], a[5], a[6]}); }
GLX(glCopyTexImage2DEXT, 8) { return via("glCopyTexImage2D", {a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]}); }
GLX(glCopyTexSubImage1DEXT, 6) { return via("glCopyTexSubImage1D", {a[0], a[1], a[2], a[3], a[4], a[5]}); }
GLX(glCopyTexSubImage2DEXT, 8) { return via("glCopyTexSubImage2D", {a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]}); }
GLX(glArrayElementEXT, 1) { return via("glArrayElement", {a[0]}); }
GLX(glDrawArraysEXT, 3) { return via("glDrawArrays", {a[0], a[1], a[2]}); }
GLX(glGetPointervEXT, 2) { return via("glGetPointerv", {a[0], a[1]}); }
GLX(glPolygonOffsetEXT, 2) { return via("glPolygonOffset", {a[0], a[1]}); }
