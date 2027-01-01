// Helpers shared by the kernel32 / advapi32 / system DLL implementations.
#pragma once
#include "core.h"
#include "games.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <set>

extern bool g_api_redirect;  // core.cpp

// ---- registration ----
// Our own table of implementations so wrappers can call each other directly.
std::unordered_map<std::string, ApiFn>& k_table();
void k_def(const char* dll, const char* name, int n, ApiFn fn);
#define KAPI(dll, name, n) \
    static u32 api_##name(const Args& a); \
    static struct Reg_##name { Reg_##name() { k_def(dll, #name, n, api_##name); } } reg_##name; \
    static u32 api_##name([[maybe_unused]] const Args& a)
#define KAPI_AS(dll, str, name, n) \
    static u32 api_##name(const Args& a); \
    static struct Reg_##name { Reg_##name() { k_def(dll, str, n, api_##name); } } reg_##name; \
    static u32 api_##name([[maybe_unused]] const Args& a)
#define KALIAS(dll, str, name, n) static struct Al_##name##_##__LINE__ { Al_##name##_##__LINE__() { k_def(dll, str, n, api_##name); } } al_##name##_##__LINE__;
// Table-driven stubs: STUBS(var, "dll", { {"Name", 2, 0}, ... })
struct KStub { const char* name; int n; u32 ret; u32 err = 0; };
struct KStubs { KStubs(const char* dll, std::initializer_list<KStub> l); };
#define KSTUBS(var, dll, ...) static KStubs stubs_##var(dll, {__VA_ARGS__})

u32 k_call(ApiFn fn, std::initializer_list<u32> args);
u32 k_call(const char* name, std::initializer_list<u32> args);
u32 k_callv(ApiFn fn, const std::vector<u32>& args);
u32 k_guest(u32 fn, const std::vector<u32>& args);  // guest_call with a runtime arg list
inline u32 k_com(u32 obj, int idx, std::initializer_list<u32> args) {
    std::vector<u32> v{obj}; v.insert(v.end(), args.begin(), args.end());
    return k_guest(r32(r32(obj) + 4 * idx), v);
}

// ---- strings ----
typedef std::u16string wstr;
u16 cp_to_w(u8 c);
u8 w_to_cp(u16 c);
u16 w_upper(u16 c);
u16 w_lower(u16 c);
wstr widen(const std::string& s);
std::string narrow(const wstr& s);
u32 wlen(u32 p);
wstr wget(u32 p, int n = -1);
std::string aget(u32 p, int n = -1);
inline std::string wtoa(u32 p, int n = -1) { return narrow(wget(p, n)); }
u32 wput(u32 d, const wstr& s, u32 cap);  // truncating copy, returns chars written
inline u32 atow(u32 d, const std::string& s, u32 cap) { return wput(d, widen(s), cap); }
u32 wdup(const wstr& s);
inline u32 adupw(const std::string& s) { return wdup(widen(s)); }
// GetCurrentDirectory-style: returns length, or needed size incl. NUL when too small.
u32 retstr(const std::string& s, u32 buf, u32 cap);
u32 retwstr(const std::string& s, u32 buf, u32 cap);
// Temporary guest string.
struct GStr {
    u32 p = 0;
    GStr() {}
    explicit GStr(const std::string& s) : p(gstrdup(s)) {}
    explicit GStr(const wstr& s) : p(wdup(s)) {}
    GStr(const GStr&) = delete;
    ~GStr() { if (p) gfree(p); }
    operator u32() const { return p; }
};
struct GBuf {
    u32 p;
    explicit GBuf(u32 n) : p(galloc(n)) {}
    GBuf(const GBuf&) = delete;
    ~GBuf() { gfree(p); }
    operator u32() const { return p; }
};
// ANSI copy of a wide arg, preserving NULL and integer ids.
struct WA {
    u32 p;
    bool own = false;
    explicit WA(u32 w) : p(w) { if (w >= 0x10000) { p = gstrdup(wtoa(w)); own = true; } }
    WA(const WA&) = delete;
    ~WA() { if (own) gfree(p); }
    operator u32() const { return p; }
};
std::string upper(std::string s);
std::string trim(const std::string& s);
inline bool k_valid(u32 p, u32 n = 1) { u32 b, s; return p >= 0x10000 && p < 0x80000000 && vm_query(p, b, s) && (u64)p + n <= (u64)b + s; }
inline u32 k_err(u32 e, u32 r = 0) { set_last_error(e); return r; }

// ---- guid ----
bool guid_parse(const std::string& s, u32 out);
std::string guid_braced(u32 p);  // {UPPER}
void guid_random(u32 p);
inline bool guid_eq(u32 a, u32 b) { return !memcmp(gptr(a), gptr(b), 16); }
inline bool iid_is(u32 p, u32 d1) { return r32(p) == d1; }

// ---- time ----
inline u64 ft_from_unix(u64 t) { return (t + 11644473600ull) * 10000000ull; }
u64 ft_now();

// ---- kernel services ----
u32 k_open_file(const std::string& p, u32 acc, u32 disp);  // handle or -1
u32 k_file_handle(VFile* f, const std::string& p);
std::string k_handle_path(u32 h);
bool k_copy_file(const std::string& a, const std::string& b);
bool k_save_file(const std::string& p, const void* d, size_t n);
std::string k_search_path(const std::string& name, const std::string& ext = "", const char* path = nullptr);
std::string k_env_get(const std::string& k);
std::string k_expand_env(const std::string& s);
void k_set_cmdline(const std::string& exe, const std::string& cmdline);
// Launch another executable. Returns a process handle or 0.
u32 k_spawn(const std::string& exe, const std::string& cmdline, const std::string& dir, u32* pid = nullptr, u32* th = nullptr, u32* tid = nullptr);
bool k_spawn_cmd(const std::string& cmd, const std::string& dir = "");
void k_exit_process(u32 code);
u32 k_new_process_obj(u32 pid);
void k_process_done(u32 h, u32 code);
bool k_process_exited(u32 h, u32& code);

void k_chain_exec();  // does not return when a chained launch is pending

// ---- loader ----
const std::vector<Module*>& mod_list();
bool mod_is_builtin(const std::string& n);
std::string mod_norm(const std::string& n);
Module* mod_load_ex(const std::string& name, u32 flags);
void mod_thread_notify(u32 reason);
void mod_disable_thread_calls(Module* m);
void mod_unload_all();
u32 res_entry(u32 mod, u32 type, u32 name, u32 lang = 0xffff);  // address of IMAGE_RESOURCE_DATA_ENTRY
u32 res_root(u32 mod);
u32 res_handle(u32 mod, u32 type, u32 name, u32 lang = 0xffff);
// Find a resource inside a PE file image held in host memory.
bool pe_resource(const std::vector<u8>& d, u32 type, u32 name, std::vector<u8>& out);

// ---- registry ----
bool reg_exists(const std::string& k);
bool reg_get(const std::string& k, const std::string& n, u32& type, std::string& data);
std::string reg_str(const std::string& k, const std::string& n = "");
void reg_put_str(const std::string& k, const std::string& n, const std::string& v);
std::vector<std::string> reg_subkeys(const std::string& k);

// ---- vfs extras ----
bool vfs_rmdir(const std::string& p);
void vfs_set_mtime(const std::string& p, u64 t);

// ---- COM helpers ----
constexpr u32 S_OK_ = 0, S_FALSE_ = 1, E_NOTIMPL_ = 0x80004001, E_NOINTERFACE_ = 0x80004002, E_POINTER_ = 0x80004003,
    E_FAIL_ = 0x80004005, E_OUTOFMEMORY_ = 0x8007000e, E_INVALIDARG_ = 0x80070057;
#define M(name, n, ...) ComMethod{#name, n, [](const Args& a) -> u32 __VA_ARGS__}
#define MOK(name, n) ComMethod{#name, n, [](const Args&) -> u32 { return 0; }}
#define MRET(name, n, r) ComMethod{#name, n, [](const Args&) -> u32 { return r; }}
u32 k_vtable(const char* iface, const std::vector<ComMethod>& m);
// Object with refcount at +8 and an extra word at +12.
u32 k_obj(u32 vtbl, u32 id, u32 extra = 0);
inline u32 k_addref(const Args& a) { u32 r = r32(a[0] + 8) + 1; w32(a[0] + 8, r); return r; }
inline u32 k_release(const Args& a) { u32 r = r32(a[0] + 8); if (r) w32(a[0] + 8, --r); return r; }
inline u32 k_qi_self(const Args& a) { w32(a[2], a[0]); k_addref(a); return 0; }
#define IUNK ComMethod{"QueryInterface", 2, k_qi_self}, ComMethod{"AddRef", 0, k_addref}, ComMethod{"Release", 0, k_release}
u32 k_guid(const char* s);  // interned guest GUID
