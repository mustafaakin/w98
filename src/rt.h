// Runtime services shared by all Win32/DirectX/Glide implementations.
// Everything here runs on the single guest host thread (fibers); no locking needed between modules.
#pragma once
#include "cpu.h"
#include <functional>
#include <initializer_list>
#include <string>
#include <vector>

struct Config {
    std::string id, title, exe, iso, root, savedir, args;
    bool headless = false;
    bool trace = false;
    bool jit = true;
    bool fullscreen = false;
    int scale = 0;          // 3D internal resolution multiplier, 0 = auto (fit display)
    int msaa = 4;
    std::string upscale = "auto";  // off | auto | ai | sharp
    bool glide = true;
    bool lenient = false;   // unknown imports return 0 when their arg count is known
};
extern Config cfg;
extern bool g_verbose;
#define TRACE(...) do { if (g_verbose) logf(__VA_ARGS__); } while (0)
#define ONCE(...) do { static bool once_; if (!once_) { once_ = true; logf(__VA_ARGS__); } } while (0)

// ---- API registration ----
struct Args {
    Cpu* c;
    u32 sp;  // address of first arg
    u32 operator[](int i) const { return r32(sp + 4 * i); }
    s32 i(int i) const { return (s32)r32(sp + 4 * i); }
    float f(int i) const { return rf(sp + 4 * i); }
    const char* s(int i) const { u32 a = (*this)[i]; return a ? (const char*)(MEM + a) : nullptr; }
};
typedef u32 (*ApiFn)(const Args&);
// nargs: number of 32-bit stdcall args popped by callee. cdecl: pass -1.
void api_def(const char* dll, const char* name, int nargs, ApiFn fn);
u32 api_thunk(const char* name, int nargs, ApiFn fn);  // anonymous thunk, returns guest address
u32 api_find(const char* dll, const char* name);       // 0 if unknown

#define API(dll, name, n) \
    static u32 api_##name(const Args& a); \
    static struct Reg_##name { Reg_##name() { api_def(dll, #name, n, api_##name); } } reg_##name; \
    static u32 api_##name([[maybe_unused]] const Args& a)
#define API_AS(dll, str, name, n) \
    static u32 api_##name(const Args& a); \
    static struct Reg_##name { Reg_##name() { api_def(dll, str, n, api_##name); } } reg_##name; \
    static u32 api_##name([[maybe_unused]] const Args& a)

// Call a guest function (stdcall or cdecl) on the current thread, preserving registers.
u32 guest_call(u32 fn, std::initializer_list<u32> args);
Cpu* cur_cpu();

// ---- memory ----
u32 galloc(u32 size);  // zeroed
void gfree(u32 p);
u32 gsize(u32 p);
u32 grealloc(u32 p, u32 size);
u32 gstrdup(const std::string& s);
static inline const char* gstr(u32 a) { return a ? (const char*)(MEM + a) : ""; }
static inline void* gptr(u32 a) { return MEM + a; }
void gstrcpy(u32 dst, const std::string& s, u32 cap);

// ---- COM ----
struct ComMethod { const char* name; int nargs; ApiFn fn; };  // nargs excludes `this`; fn==null -> logs and returns E_NOTIMPL
u32 com_vtable(const char* iface, std::initializer_list<ComMethod> m);
u32 com_new(u32 vtbl, u32 id);  // object: [vtbl][id]
static inline u32 com_id(u32 obj) { return r32(obj + 4); }
std::string guid_str(u32 p);

// ---- time / scheduling ----
u64 now_us();
static inline u32 now_ms() { return (u32)(now_us() / 1000); }
#include <sched.h>
void rt_yield();
#define sched_yield rt_yield
void sched_sleep(u32 ms);
// Block current fiber until pred() is true or timeout (0xFFFFFFFF = forever). Returns pred result.
bool sched_wait(std::function<bool()> pred, u32 timeout_ms);
u32 thread_create(u32 fn, u32 arg);
void thread_create_host(std::function<void()> body);  // fiber running host code that may guest_call
void on_tick(std::function<void()> fn);               // called every ~1ms from the scheduler
void event_set(u32 handle);
void set_last_error(u32 e);

// ---- files ----
struct VFile;
VFile* vfs_open(const std::string& winpath, bool write = false, bool create = false, bool trunc = false);
s64 vfs_read(VFile* f, void* buf, u32 n);
s64 vfs_write(VFile* f, const void* buf, u32 n);
s64 vfs_seek(VFile* f, s64 off, int whence);
s64 vfs_size(VFile* f);
void vfs_close(VFile* f);
bool vfs_load(const std::string& winpath, std::vector<u8>& out);
VFile* handle_file(u32 h);  // file behind a kernel handle
std::string reg_get_str(const std::string& key, const std::string& name);

// CD audio
int cd_tracks();                       // number of tracks (0 if no disc)
bool cd_track(int n, u32& start_lba, u32& len, bool& audio);  // n is 1-based
bool cd_read_audio(u32 lba, u32 count, void* out);            // 2352 bytes per sector

// ---- window / input (user32) ----
void post_message(u32 hwnd, u32 msg, u32 wp, u32 lp);
u32 main_hwnd();
extern u8 g_keys[256];   // VK state, 0x80 = down
extern u8 g_dik[256];    // DIK scancode state
extern int g_mx, g_my;   // mouse in guest screen coords
extern int g_screen_w, g_screen_h;
void set_screen(int w, int h);
struct PadState { bool on; float x, y; u32 buttons; };  // buttons bit0=A 1=B 2=X 3=Y 4=LB 5=RB 6=back 7=start
extern PadState g_pad;
void dinput_key(int dik, bool down);
void dinput_mouse(int dx, int dy, int button, bool down);  // button -1 = move

// ---- module init hooks (called once before the guest starts) ----
void init_kernel();
void init_user();
void init_ddraw();
void init_dinput();
void init_audio();
void init_glide();
