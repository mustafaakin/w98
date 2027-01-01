// Runtime side of the iPad bridge: implements the host interface and the C API in w98rt.h.
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include "core.h"
#include "front.h"
#include "mouse.h"
#include "host/hostint.h"
#include "w98rt.h"
#include <atomic>
#include <csetjmp>
#include <cstdarg>
#include <csignal>
#include <fcntl.h>
#include <mutex>
#include <pthread.h>
#include <sys/mman.h>
#include <unistd.h>

using namespace hgfx;

// Optional cleanup entry points; weak fallbacks keep the build working if they move.
namespace gl { __attribute__((weak)) void r_close() {} }
size_t w98rt_heap_release();
bool w98rt_can_reset();
void w98rt_reset();
__attribute__((weak)) void pack_close() {}  // src/pack
__attribute__((weak)) std::string* g_out_tap;  // src/kernel.cpp

// ---- tracked mappings (the runtime is compiled with -Dmmap=w98rt_mmap) ----
static std::vector<std::pair<void*, size_t>> g_maps;
extern "C" void* w98rt_mmap(void* a, size_t n, int prot, int flags, int fd, off_t off) {
    void* p = mmap(a, n, prot, flags, fd, off);
    if (p != MAP_FAILED && !(flags & MAP_FIXED)) g_maps.push_back({p, n});
    return p;
}
extern "C" int w98rt_munmap(void* a, size_t n) {
    std::erase_if(g_maps, [&](auto& m) { return m.first == a; });
    return munmap(a, n);
}

struct Item { HostEvent e; std::string key, cmd; int ctx = -1; };

static struct Bridge {
    W98Host host{};
    std::mutex mu, gpu;
    std::vector<Item> q;
    HostPad pad;
    std::string want_up;
    W98State st{};
    std::atomic<int> dw{2360}, dh{1640};
    std::atomic<bool> visible{true}, dirty{false}, paused{false}, quit{false}, inited{false}, dead{false};
    CAMetalLayer* layer;
    pthread_t thread;
    sigjmp_buf jb;
    int code = 0;
    bool crashed = false;
    std::vector<std::string> triggers;
    bool log_files = false, log_triggers = false, out_triggers = false;
    std::string out, tail; size_t out_at = 0; std::string* out_src = nullptr;
    int cd = 0; u64 scene_at = 0;
} B;
__attribute__((section("__DATA,__w98keep"))) static struct { char fatal[512]; bool used; } K;

// vfs.cpp and core.cpp are compiled with some functions renamed, so that opened files ("path"),
// log lines ("log:text") and CD audio tracks ("cd:N") can select a control scene.
VFile* w98rt_vfs_open(const std::string&, bool, bool, bool);
bool w98rt_vfs_load(const std::string&, std::vector<u8>&);
bool w98rt_cd_read_audio(u32, u32, void*);
static void match(const std::string& f, const char* kind) {
    size_t kl = strlen(kind);
    for (size_t i = 0; i < B.triggers.size(); i++) {
        const std::string& t = B.triggers[i];
        bool tagged = t.starts_with("log:") || t.starts_with("cd:") || t.starts_with("out:");
        if (kl ? !t.starts_with(kind) : tagged) continue;
        if (kl == 3 ? t != f : f.find(t.c_str() + kl) == f.npos) continue;
        std::lock_guard<std::mutex> l(B.mu);
        u64 now = now_us();
        if (B.st.scene != int(i)) { B.st.scene = int(i); B.st.scene_seq++; B.scene_at = now; fprintf(stderr, "w98rt: scene trigger '%s' (%s)\n", t.c_str(), f.c_str()); }
        else if (now - B.scene_at > 1000000) { B.st.scene_seq++; B.scene_at = now; }  // repeats let the app resync after a manual switch
        return;
    }
}
static void seen(const std::string& p) {
    if (B.triggers.empty() && !B.log_files) return;
    std::string f = lower(vfs_full(p));
    if (B.log_files) logf("file %s", f.c_str());
    match(f, "");
}
void dos_file_seen(const std::string& p) {
    if (B.triggers.empty() && !B.log_files) return;
    std::string f = lower(p);
    if (B.log_files) logf("file %s", f.c_str());
    match(f, "");
}
void logf(const char* fmt, ...) {
    char b[2048]; va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    fprintf(stderr, "[%7.3f %x] %s\n", (now_us() - 10000000) / 1e6, cur ? cur->id : 0, b);
    if (B.log_triggers) match(lower(b), "log:");
}
bool cd_read_audio(u32 lba, u32 count, void* out) {
    bool r = w98rt_cd_read_audio(lba, count, out);
    if (B.log_files || !B.triggers.empty()) for (int n = cd_tracks(); n >= 1; n--) {
        u32 s, len; bool a;
        if (cd_track(n, s, len, a) && lba >= s && lba < s + len) {
            if (n != B.cd) { B.cd = n; if (B.log_files) logf("cdtrack %d", n); match("cd:" + std::to_string(n), "cd:"); }
            break;
        }
    }
    return r;
}
VFile* vfs_open(const std::string& p, bool w, bool c, bool t) { VFile* f = w98rt_vfs_open(p, w, c, t); if (f) seen(p); return f; }
bool vfs_load(const std::string& p, std::vector<u8>& o) { bool ok = w98rt_vfs_load(p, o); if (ok) seen(p); return ok; }

[[noreturn]] static void leave(int code) {
    if (!pthread_equal(pthread_self(), B.thread)) for (;;) sleep(1000);
    B.code = code;
    siglongjmp(B.jb, 1);
}
static void on_exit(int code) {
    if (code == 3 && g_fatal_msg == "The game crashed.") B.crashed = true;
    leave(code);
}
extern "C" [[noreturn]] void w98rt__exit(int code) {
    if (g_fatal_msg.empty() && code) g_fatal_msg = "The runtime stopped unexpectedly.";
    leave(code);
}

static void present(id<MTLCommandBuffer> cb) {
    std::lock_guard<std::mutex> g(B.gpu);
    if (!B.visible || !B.layer) { B.dirty = true; return; }
    B.dirty = false;
    id<CAMetalDrawable> d = [B.layer nextDrawable];
    if (!d) return;
    core_encode(cb, d.texture);
    [cb presentDrawable:d];
    int w, h; core_guest_size(w, h);
    std::lock_guard<std::mutex> l(B.mu);
    B.st.aspect = core_aspect(); B.st.guest_w = w; B.st.guest_h = h; B.st.frames++;
}
static void dsize(int& w, int& h) { w = B.dw; h = B.dh; }

int host_ask(const std::string& t, const std::string& m, unsigned type) {
    return B.host.ask ? B.host.ask(B.host.ctx, t.c_str(), m.c_str(), type & 15) : 1;
}

static void note_upscale() {
    std::string u = upscale_mode();
    std::lock_guard<std::mutex> l(B.mu);
    strlcpy(B.st.upscale, u.c_str(), sizeof B.st.upscale);
}

// Guest console and debug output. Shares the script's buffer when a script is tapping it too.
static void poll_output() {
    if (!g_out_tap) g_out_tap = &B.out;
    if (g_out_tap != B.out_src) { B.out_src = g_out_tap; B.out_at = 0; }
    std::string& o = *g_out_tap;
    if (o.size() < B.out_at) B.out_at = 0;
    if (o.size() == B.out_at) return;
    for (size_t i = B.out_at; i < o.size(); i++) { char c = o[i]; B.tail += c == '_' ? ' ' : c ? char(tolower((u8)c)) : ' '; }
    B.out_at = o.size();
    for (size_t a = 0; a < B.tail.size();) {
        size_t e = B.tail.find('\n', a);
        if (e == std::string::npos) { if (B.tail.size() - a < 512) { B.tail.erase(0, a); a = B.tail.size(); break; } e = B.tail.size(); }
        match(B.tail.substr(a, e - a), "out:");
        a = e + 1;
        if (a >= B.tail.size()) B.tail.clear();
    }
    if (g_out_tap == &B.out) { B.out.clear(); B.out_at = 0; }
}

void host_init(const std::string&, bool headless) {
    if (B.out_triggers) g_out_tap = &B.out;
    // The app owns termination signals.
    signal(SIGINT, SIG_DFL); signal(SIGTERM, SIG_DFL);
    PlatformHooks h; h.present = present; h.display_size = dsize;
    g_ask_hook = [](const std::string& t, const std::string& m, u32 ty) { return host_ask(t, m, ty); };
    core_init(headless, h);
    note_upscale();
    B.inited = true;
    if (B.paused) w98_set_paused(true);
}

void w98_host_event(const HostEvent& e);  // src/main.cpp: applies the game's key aliases
extern bool g_mouse_abs_host;
void host_poll(std::vector<HostEvent>&) {
    if (B.quit) quit(0);
    if (B.out_triggers) poll_output();
    std::vector<Item> q; std::string up;
    bool p = B.paused;
    {
        std::lock_guard<std::mutex> l(B.mu);
        if (!p) q.swap(B.q);
        up.swap(B.want_up);
        B.st.paused = p && B.paused;
    }
    for (auto& i : q) {
        if (!i.key.empty()) w98_key(i.key, i.e.down);
        else if (!i.cmd.empty()) w98_command(i.cmd);
        else if (i.ctx >= 0) { if (i.e.down) mouse_command("lazy"); mouse_context(i.ctx); }
        else {  // direct, so ordering holds and nothing is lost around a pause
            g_mouse_abs_host = i.e.type == HostEvent::MouseMove && !i.e.relative;
            w98_host_event(i.e);
            g_mouse_abs_host = false;
        }
    }
    { int m = mouse_mode(); std::lock_guard<std::mutex> l(B.mu); B.st.mouse = m; }
    if (!up.empty()) {
        if (up == "ai") {
            bool ok; @autoreleasepool { ok = neural_load(); }
            { std::lock_guard<std::mutex> l(B.mu); B.st.ai = ok; }
            if (!ok) up = "auto";
        }
        set_upscale(up); cfg.upscale = up; note_upscale(); B.dirty = true;
        logf("host: upscale %s", up.c_str());
    }
    if (B.dirty && B.visible && core_has_frame()) core_redraw();
}
HostPad host_pad() { std::lock_guard<std::mutex> l(B.mu); return B.pad; }
void host_show_cursor(bool s) { std::lock_guard<std::mutex> l(B.mu); B.st.cursor = s; }
void host_warp_mouse(float x, float y) { if (B.host.warp) B.host.warp(B.host.ctx, x, y); }
void host_message(const std::string& t, const std::string& m) { host_ask(t, m, 0); }
void host_set_status(const std::string& s) { std::lock_guard<std::mutex> l(B.mu); strlcpy(B.st.status, s.c_str(), sizeof B.st.status); }
void host_audio_start(AudioCb cb) { if (!cfg.headless && B.host.audio) B.host.audio(B.host.ctx, cb); }

// Close files the guest left open under its data, disc and save directories.
static void close_files() {
    std::vector<std::string> dirs;
    for (std::string d : {cfg.root, cfg.savedir, cfg.iso.substr(0, cfg.iso.rfind('/') == std::string::npos ? 0 : cfg.iso.rfind('/'))}) {
        char r[PATH_MAX];
        if (!d.empty() && realpath(d.c_str(), r)) dirs.push_back(std::string(r) + "/");
    }
    int n = std::min(getdtablesize(), 4096);
    for (int fd = 3; fd < n; fd++) {
        char p[PATH_MAX];
        if (fcntl(fd, F_GETPATH, p) == -1) continue;
        for (auto& d : dirs) if (!strncmp(p, d.c_str(), d.size())) { close(fd); break; }
    }
}

static void teardown() {
    if (B.host.audio) B.host.audio(B.host.ctx, nullptr);
    signal(SIGSEGV, SIG_DFL); signal(SIGBUS, SIG_DFL);
    stack_t ss{}; ss.ss_flags = SS_DISABLE; sigaltstack(&ss, nullptr);
    fflush(nullptr);
    @autoreleasepool {
        if (B.inited && queue()) {
            id<MTLCommandBuffer> cb = [queue() commandBuffer];
            [cb commit]; [cb waitUntilCompleted];
            if (!B.crashed && B.visible) gl::r_close();
        }
        B.layer = nil;
    }
    pack_close();
    close_files();
    cur = nullptr;
    for (auto& [p, n] : g_maps) munmap(p, n);
    fprintf(stderr, "w98rt: released %zu mappings\n", g_maps.size());
    MEM = nullptr;
    B.inited = false;
    B.dead = true; B.log_triggers = false;
    {
        std::lock_guard<std::mutex> l(B.mu);
        std::vector<Item>().swap(B.q); std::string().swap(B.want_up);
        std::vector<std::pair<void*, size_t>>().swap(g_maps); std::vector<std::string>().swap(B.triggers);
        g_out_tap = nullptr; std::string().swap(B.out); std::string().swap(B.tail);
        fprintf(stderr, "w98rt: released %zu MB of heap\n", w98rt_heap_release() >> 20);
    }
}

static int api_run(const W98Host* h, int argc, char** argv, const char** fatal_out) {
    B.host = *h;
    K.used = true;
    B.log_files = getenv("W98_FILES") != nullptr;
    if (h->triggers) for (const char* t = h->triggers; *t;) {
        const char* e = strchr(t, '\n'); size_t n = e ? size_t(e - t) : strlen(t);
        std::string tr = lower(std::string(t, n));
        if (tr.starts_with("out:")) { B.out_triggers = true; std::replace(tr.begin(), tr.end(), '_', ' '); }
        else if (!tr.starts_with("log:")) std::replace(tr.begin(), tr.end(), '/', '\\');
        B.triggers.push_back(tr.empty() ? std::string("\x01") : tr);
        if (B.triggers.back().starts_with("log:")) B.log_triggers = true;
        t += n + (e ? 1 : 0);
    }
    B.layer = (__bridge CAMetalLayer*)h->layer;
    B.thread = pthread_self();
    g_exit_hook = on_exit;
    if (!sigsetjmp(B.jb, 1)) {
        B.code = w98_main(argc, argv);
        if (B.code && g_fatal_msg.empty()) g_fatal_msg = "The game could not be started.";
    }
    strlcpy(K.fatal, g_fatal_msg.c_str(), sizeof K.fatal);
    teardown();
    if (fatal_out) *fatal_out = K.fatal;
    return B.code;
}

static void push(Item i) { std::lock_guard<std::mutex> l(B.mu); if (!B.dead) B.q.push_back(std::move(i)); }

static void api_event(const W98Event* w) {
    Item i{};
    HostEvent& e = i.e;
    switch (w->type) {
    case W98RT_KEY: e.type = HostEvent::Key; break;
    case W98RT_MOVE: e.type = HostEvent::MouseMove; e.relative = true; break;
    case W98RT_POINT: e.type = HostEvent::MouseMove; break;
    case W98RT_BUTTON: e.type = HostEvent::MouseButton; break;
    case W98RT_WHEEL: e.type = HostEvent::Wheel; break;
    case W98RT_CONTEXT: i.ctx = w->button; break;
    default: e.type = HostEvent::Focus; break;
    }
    e.vk = w->vk; e.dik = w->dik; e.ch = w->ch; e.down = w->down; e.repeat = w->repeat; e.button = w->button;
    e.x = w->x; e.y = w->y; e.dx = w->dx; e.dy = w->dy;
    push(std::move(i));
}
static void api_key(const char* n, int d) { if (!*n || B.dead) return; Item i{}; i.key = n; i.e.down = d; push(std::move(i)); }
static void api_cmd(const char* c) { if (!*c || B.dead) return; Item i{}; i.cmd = c; push(std::move(i)); }
static void api_pad(const W98Pad* p) { std::lock_guard<std::mutex> l(B.mu); B.pad = {bool(p->on), p->x, p->y, p->buttons}; }
static void api_pause(int p) { B.paused = p; w98_set_paused(p); if (!p) { std::lock_guard<std::mutex> l(B.mu); B.st.paused = 0; } }
static void api_visible(int v) {
    { std::lock_guard<std::mutex> g(B.gpu); B.visible = v; }
    if (v) B.dirty = true;
}
static void api_resize(int w, int h) { if (w > 0 && h > 0) { B.dw = w; B.dh = h; B.dirty = true; } }
static void api_upscale(const char* m) { std::lock_guard<std::mutex> l(B.mu); if (!B.dead) B.want_up = m; }
static void api_shot() { w98_screenshot(); }
static void api_quit() { B.quit = true; }
static void api_state(W98State* o) { std::lock_guard<std::mutex> l(B.mu); *o = B.st; }
static int api_map(int mac, int* vk, int* dik) { return map_key(mac, *vk, *dik); }

static void init_state() {
    B.st.aspect = 4.f / 3; B.st.guest_w = 640; B.st.guest_h = 480; B.st.cursor = 1; B.st.ai = -1; B.st.scene = -1;
    strlcpy(B.st.upscale, "auto", sizeof B.st.upscale);
}
static int api_reset() {
    if (!K.used) return 1;
    if (!B.dead || !w98rt_can_reset()) return 0;
    w98rt_reset();
    K.used = false;
    init_state();
    return 1;
}

extern "C" __attribute__((visibility("default"))) const W98Api* w98rt_api() {
    static const W98Api api = {W98RT_ABI, api_run, api_event, api_key, api_pad, api_pause, api_visible, api_resize,
                               api_upscale, api_shot, api_cmd, api_quit, api_state, api_map, api_reset};
    if (!K.used) init_state();
    return &api;
}
