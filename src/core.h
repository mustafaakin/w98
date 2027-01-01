#pragma once
#include "rt.h"
#include "host.h"
#include <deque>
#include <map>
#include <memory>
#include <unordered_map>

struct Msg { u32 hwnd, msg, wp, lp, time; };

struct Thread {
    u32 id = 0, handle = 0;
    Cpu cpu{};
    void* sp = nullptr;
    void* stack = nullptr;
    u32 gstack = 0, gstack_size = 0, teb = 0;
    bool done = false;
    int suspended = 0;
    u32 exit_code = 0x103;
    u32 last_error = 0;
    int prio = 0;
    std::function<bool()> wait;
    u64 deadline = 0;
    bool timed_out = false;
    std::function<void()> body;
    std::deque<Msg> msgs;
    u32 tls[128] = {};
    int depth = 0;
    const char* in_api = nullptr;
    u64 spin_ic[2] = {}; int spins[2] = {};
};
extern Thread* cur;
extern std::vector<Thread*> threads;
Thread* thread_new(std::function<void()> body, u32 stack = 1 << 20);
void thread_exit(u32 code);
void sched_loop();
void run_guest(u32 stop);
extern u32 g_ret_thunk;

// handles
struct KObj {
    enum Kind { File, Event, Mutex, Sem, Thr, Mapping, Find, Other } kind = Other;
    virtual ~KObj() {}
};
u32 h_new(std::shared_ptr<KObj> o);
std::shared_ptr<KObj> h_get(u32 h);
template <class T> T* h_as(u32 h, KObj::Kind k) { auto o = h_get(h); return o && o->kind == k ? (T*)o.get() : nullptr; }
void h_close(u32 h);
u32 thread_handle(Thread* t);

// memory
u32 vm_alloc(u32 addr, u32 size);
void vm_free(u32 addr);
bool vm_query(u32 addr, u32& base, u32& size);

// loader
struct Module {
    std::string name, path;
    u32 base = 0, size = 0, entry = 0;
    bool builtin = false, inited = false;
    std::map<std::string, u32> exports;
    std::map<u32, u32> ordinals;
};
Module* mod_load(const std::string& name, bool is_exe = false);
Module* mod_find(const std::string& name);
Module* mod_at(u32 h);
u32 mod_proc(Module* m, const std::string& name);
u32 mod_proc_ord(Module* m, u32 ord);
u32 res_find(u32 mod, u32 type, u32 name, u32* size);
extern Module* g_exe;
std::string lower(std::string s);

// vfs
struct VEntry { std::string name; bool dir; u64 size; u64 mtime; };
void vfs_init();
std::string vfs_full(const std::string& p);
bool vfs_stat(const std::string& p, VEntry& e);
std::vector<VEntry> vfs_list(const std::string& dir);
bool vfs_mkdir(const std::string& p);
bool vfs_delete(const std::string& p);
bool vfs_move(const std::string& a, const std::string& b);
void vfs_trunc(VFile* f);
const std::string& vfs_cwd();
void vfs_chdir(const std::string& p);
std::string cd_label();
u32 cd_serial();
bool cd_present();
VFile* vfs_dup(VFile* f);

// input
void user_event(const HostEvent& e);
void pump_host();
void ddraw_tick();
void script_tick();
[[noreturn]] void quit(int code);
void save_png(const std::string& path, const u32* px, int w, int h);
void dump_state();
void clock_pause(bool p);
void tls_attach(Thread* t);
void spin_check(u64 limit);
extern bool g_idle_nap;
extern void (*g_exit_hook)(int);
extern std::string g_fatal_msg;
extern int (*g_ask_hook)(const std::string& title, const std::string& text, u32 type);
// Embedding interface for app hosts.
int w98_main(int argc, char** argv);
void w98_key(const std::string& name, bool down);void w98_command(const std::string& c);
void user_validate(u32 hwnd);
// COM class factory hook: modules register creators for CoCreateInstance.
void com_register(const std::string& clsid, std::function<u32(u32 iid, u32 out)> create);
// GDI bridge for DirectDraw surfaces. Bits are top-down in guest memory.
u32 gdi_surface_dc(u32 bits, int w, int h, int pitch, int bpp, u32 rmask, u32 gmask, u32 bmask, const u32* pal);
void gdi_release_dc(u32 dc);
void builtin_dll(const std::string& name);  // claim a DLL name as built in (call from a static constructor)
#define BUILTIN_DLL(var, name) static struct B_##var { B_##var() { builtin_dll(name); } } b_##var;
