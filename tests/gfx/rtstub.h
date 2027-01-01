// Minimal runtime for standalone tests of individual modules.
#pragma once
#include "core.h"
#include "games.h"
#include <cstdarg>
#include <cstdio>
#include <sys/mman.h>
#include <unistd.h>

static int g_checks, g_fails;
#define CHECK(x) do { g_checks++; if (!(x)) { g_fails++; fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define REQUIRE(x) do { g_checks++; if (!(x)) { fprintf(stderr, "%s:%d: REQUIRE failed: %s\n", __FILE__, __LINE__, #x); _exit(1); } } while (0)

u8* MEM;
Config cfg;
bool g_verbose;
int g_screen_w = 640, g_screen_h = 480;
u8 g_keys[256], g_dik[256];
PadState g_pad;
u64 g_frames;
static u64 clock_us = 10000000;
u64 now_us() { return clock_us; }
void logf(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); }
void fatal(const char* fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); fputc('\n', stderr); va_end(ap); _exit(2); }
void sched_sleep(u32 ms) { clock_us += ms * 1000; }
static std::vector<std::function<void()>> ticks;
void on_tick(std::function<void()> f) { ticks.push_back(f); }
[[maybe_unused]] static void tick(u32 ms = 20) { clock_us += ms * 1000; for (auto& f : ticks) f(); }
void set_screen(int w, int h) { g_screen_w = w; g_screen_h = h; }
void event_set(u32) {}
void set_last_error(u32) {}
u32 main_hwnd() { return 0x10010; }
std::string lower(std::string s) { for (auto& c : s) c = tolower((u8)c); return s; }
static u32 heap = 0x1000000;
u32 galloc(u32 n) { u32 p = heap; heap += (n + 15) & ~15u; memset(MEM + p, 0, n); return p; }
void gfree(u32) {}
u32 gstrdup(const std::string& s) { u32 p = galloc(s.size() + 1); memcpy(MEM + p, s.c_str(), s.size() + 1); return p; }
void gstrcpy(u32 d, const std::string& s, u32 cap) { if (d && cap) { u32 n = std::min<u32>(s.size(), cap - 1); memcpy(MEM + d, s.data(), n); MEM[d + n] = 0; } }
[[maybe_unused]] static u32 put(const void* p, u32 n) { u32 a = galloc(n); memcpy(MEM + a, p, n); return a; }
[[maybe_unused]] static u32 put(std::initializer_list<u32> v) { return put(v.begin(), v.size() * 4); }

struct Api { ApiFn fn; int n; std::string name; };
static std::vector<Api>& apis() { static std::vector<Api> v; return v; }
static std::map<std::string, u32>& apimap() { static std::map<std::string, u32> m; return m; }
u32 api_thunk(const char* name, int n, ApiFn fn) { apis().push_back({fn, n, name}); return TRAP_BASE + 4 * u32(apis().size() - 1); }
void api_def(const char* dll, const char* name, int n, ApiFn fn) {
    std::string k = std::string(dll) + "!" + name;
    if (apimap().count(k)) fatal("duplicate export %s", k.c_str());
    u32 t = api_thunk(name, n, fn);
    apimap()[k] = t; apimap().emplace(std::string("*!") + name, t);
}
u32 api_find(const char* dll, const char* name) {
    auto i = apimap().find(std::string(dll) + "!" + name);
    if (i == apimap().end()) i = apimap().find(std::string("*!") + name);
    return i == apimap().end() ? 0 : i->second;
}
void builtin_dll(const std::string&) {}
static u32 sp_top = 0x800000;
static u32 invoke(u32 t, const u32* args, int n) {
    REQUIRE(t >= TRAP_BASE && (t - TRAP_BASE) / 4 < apis().size());
    Api f = apis()[(t - TRAP_BASE) / 4];
    if (f.n != n) fatal("%s takes %d args, got %d", f.name.c_str(), f.n, n);
    sp_top -= 128;
    for (int i = 0; i < n; i++) w32(sp_top + 4 * i, args[i]);
    u32 r = f.fn(Args{nullptr, sp_top});
    sp_top += 128;
    return r;
}
u32 guest_call(u32 fn, std::initializer_list<u32> a) { return invoke(fn, a.begin(), a.size()); }
[[maybe_unused]] static u32 call(const char* n, std::initializer_list<u32> a = {}) {
    u32 t = api_find("*", n);
    if (!t) fatal("no export %s", n);
    return invoke(t, a.begin(), a.size());
}
u32 com_vtable(const char* iface, std::initializer_list<ComMethod> m) {
    u32 v = galloc(4 * m.size() + 64), i = 0;
    for (auto& e : m) w32(v + 4 * i++, api_thunk((std::string(iface) + "::" + e.name).c_str(), e.nargs + 1, e.fn));
    return v;
}
u32 com_new(u32 vtbl, u32 id) { u32 o = galloc(16); w32(o, vtbl); w32(o + 4, id); return o; }
static std::map<std::string, std::function<u32(u32, u32)>> classes;
void com_register(const std::string& c, std::function<u32(u32, u32)> f) { classes[c] = f; }

static void rt_init() {
    MEM = (u8*)mmap(nullptr, 1ull << 32, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON | MAP_NORESERVE, -1, 0);
    cfg.headless = true;
}
static int rt_done(const char* what) { printf("%s: %d checks, %d failed\n", what, g_checks, g_fails); return g_fails ? 1 : 0; }
