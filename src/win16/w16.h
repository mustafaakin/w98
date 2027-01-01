// 16-bit Windows (Win16) support. Shared contract between the segmented CPU, the NE loader/KERNEL
// and the USER/GDI/MMSYSTEM translation layers.
#pragma once
#include "core.h"
#include <initializer_list>

// ---------------- selectors (core) ----------------
// A segptr is (selector << 16) | offset.
struct Seg16 { u32 base = 0, limit = 0; bool code = false, big = false, used = false; };
u16 seg_alloc(u32 base, u32 size, bool code = false);  // size > 64K allocates a tiled run (selector step 8)
void seg_free(u16 sel);
Seg16* seg_get(u16 sel);                               // nullptr if invalid
void seg_set(u16 sel, u32 base, u32 size);
u32 lin16(u32 segptr);                                 // 0 for null/invalid
static inline u32 mkseg(u16 sel, u16 off) { return u32(sel) << 16 | off; }

// ---------------- segmented CPU (src/win16/cpu16.cpp) ----------------
enum { S_ES, S_CS, S_SS, S_DS, S_FS, S_GS };
struct Cpu16 {
    u32 r[8] = {};
    u32 eip = 0, eflags = 0x202;
    u16 s[6] = {};
    Cpu* fpu = nullptr;  // x87 state lives in an ordinary Cpu
};
// Runs until execution reaches a trap selector (see trap16_sel) or the budget ends.
// Returns the trap index, or CPU_BUDGET.
int cpu16_run(Cpu16* c, s64 budget);
extern u16 trap16_sel;  // far jumps/calls to trap16_sel:N*4 return N
// Software interrupts (int 21h, 2Fh, 31h...). Return true if handled.
extern bool (*cpu16_int)(Cpu16* c, u8 n);

// ---------------- API registration (core) ----------------
// Arguments are read in Pascal order: a[0] is the first declared argument.
struct A16 {
    Cpu16* c; u32 sp;  // linear address of the last (lowest) argument
    const char* sig;   // one char per arg: w word, s s_word, l long, p ptr, z str, S segptr, P segstr
    u32 v[16];
    u32 operator[](int i) const { return v[i]; }
    s16 s(int i) const { return s16(v[i]); }
    s32 i(int i) const { return s32(v[i]); }
    // For 'p' and 'z' v[i] is already a linear address; for 'S' and 'P' it is the raw segptr.
};
typedef u32 (*Fn16)(const A16&);  // result goes to DX:AX
void api16(const char* mod, int ord, const char* name, const char* sig, Fn16 fn);
void api16_equate(const char* mod, int ord, u16 value);
#define W16(mod, ord, name, sig) \
    static u32 w16_##name(const A16& a); \
    static struct R16_##name { R16_##name() { api16(#mod, ord, #name, sig, w16_##name); } } r16_##name; \
    static u32 w16_##name([[maybe_unused]] const A16& a)

// ---------------- calling 16-bit code (core) ----------------
Cpu16* cpu16_cur();
// Pascal far call. sig uses 'w' and 'l'.
u32 call16(u32 segptr, const char* sig, std::initializer_list<u32> args);
// A 32-bit stdcall thunk that forwards to host code, so Win32 callbacks can reach 16-bit code.
u32 thunk32(const char* name, int nargs, std::function<u32(const Args&)> fn);
// Call an existing Win32 API implementation.
u32 w32api(const char* dll, const char* name, std::initializer_list<u32> args);

// ---------------- handles and memory (core) ----------------
// Win16 handles are 16-bit. 0 and small predefined values pass through unchanged.
u16 h16(u32 h32);
u32 h32(u16 h);
void h16_drop(u32 h32);
u16 gmem_alloc(u32 size, u16 flags = 0);  // GlobalAlloc; handle == selector
void gmem_free(u16 h);
u32 gmem_size(u16 h);
// Scratch memory valid until the current API call returns, addressable from both sides.
struct Tmp16 { u32 lin, seg; };
Tmp16 tmp16(u32 size);

// Resources of a 16-bit module, copied to linear memory. type/name are integer ids or linear string pointers.
u32 res16(u16 hinst, u32 type, u32 name, u32* size);
u16 w16_hinst();
bool w16_active();

// ================= helpers provided by the core (additive) =================
// Conventions:
//  - Selectors are LDT selectors ((index << 3) | 7). Seg16::limit is the last valid offset (size - 1).
//    In a tiled run every selector's limit covers the rest of the block, as on Windows.
//  - 'z' arguments whose selector is 0 arrive unchanged (MAKEINTRESOURCE ids). 'p' with selector 0 is 0.
//  - A16::sp points at the lowest argument; the far return address is at sp-4. While an API runs,
//    SS:SP still points at that return address. Afterwards SP advances past the arguments and DX:AX
//    receives the result (upper halves of EAX/EDX are left alone).
//  - Entries that the Wine .spec marks cdecl/varargs (e.g. _wsprintf) are decoded in C order
//    (a[0] at a.sp) and their arguments stay on the stack. Prefix the sig with '@' to force this.
//  - Prefix the sig with '!' for a register call: the result is ignored and registers are whatever
//    the implementation left in a.c. Arguments after the '!' are still decoded and popped.
//  - api16() accepts ord <= 0 to look the ordinal up by name. A later registration of the same
//    ordinal replaces an earlier one, except that core fallbacks always yield to other modules.
//  - h16() passes values below 0x10000 through, maps 0xffffffff/0xfffffffe to 0xffff/0xfffe and
//    gives larger handles a 16-bit alias. h32() reverses it; unknown values pass through.
//  - tmp16() memory is zeroed. Outside an API call it lives until the enclosing thunk32 or call16 returns.
//  - call16() sets AX and DS to the instance of the module that owns the target and preserves all
//    caller registers. It may be used from any fiber.

static inline u16 seg16(u32 segptr) { return u16(segptr >> 16); }
static inline u16 off16(u32 segptr) { return u16(segptr); }
static inline u16 reg16(Cpu16* c, int r) { return u16(c->r[r]); }
static inline void setreg16(Cpu16* c, int r, u32 v) { c->r[r] = (c->r[r] & 0xffff0000u) | (v & 0xffff); }
u32 arg16(const A16& a, int i);       // raw (untranslated) value of argument i, e.g. the segptr behind a 'p'
void api16_redirect();                // inside an API: the implementation has set CS:IP and SP itself
u32 api16_addr(const char* mod, int ord, const char* name = nullptr);  // segptr of a builtin export, 0 if none
// Anonymous 16-bit entry point (same sig rules as api16). Returns a segptr.
u32 thunk16(const char* name, const char* sig, std::function<u32(const A16&)> fn);

Tmp16 tmp16_str(const std::string& s);
u32 seg_from_lin(u32 lin);            // segptr for an address inside a 16-bit block or tmp16 area, 0 if none
u32 mapls16(u32 lin);                 // MapLS: seg_from_lin, or a new mapping kept until unmapls16
void unmapls16(u32 segptr);
u16 gmem_realloc(u16 h, u32 size, u16 flags = 2);
u16 seg_alloc_n(int count);           // count consecutive selectors with base 0, limit 0

// File handles: 16-bit HFILEs are small DOS handles backed by Win32 handles.
u16 hfile16(u32 h32);                 // adopt a Win32 file handle (0xffffffff -> 0xffff)
u32 hfile32(u16 h);                   // 0xffffffff if invalid

// ---- modules and loading 16-bit DLLs from a 32-bit process (thunk16*) ----
// w16_init() brings up the selector table, the trap segment and a task for the 32-bit process.
// Every function below (and call16, seg_alloc, gmem_alloc, tmp16) calls it on demand.
// Each 32-bit thread gets its own Cpu16 and 64K 16-bit stack on first use.
void w16_init();
bool w16_is_ne(const std::string& path);
// LoadLibrary16: returns an HINSTANCE16 (>= 32) or a Win16 error code (< 32). Runs LibMain and,
// for 4.0 DLLs, DllEntryPoint(DLL_PROCESS_ATTACH).
u16 w16_load(const std::string& name);
void w16_free(u16 h);
u16 w16_module(const std::string& name);   // HMODULE16 of a loaded module, 0 if none
u16 w16_module_of(u16 h);                  // GetExePtr: module owning an instance/selector
u16 w16_instance(u16 hmod);                // HINSTANCE16 of a module
u32 w16_proc(u16 h, const char* name);     // GetProcAddress16 ("#N" accepted)
u32 w16_proc_ord(u16 h, int ord);
std::string w16_module_path(u16 h);
u16 w16_seg(u16 h, int n);                 // selector of segment n (1-based) of a module
u16 w16_task();                            // HTASK16
// Far call with raw stack words (words[0] ends up at the lowest address). Registers are preserved.
u32 call16_raw(u32 segptr, const u16* words, int nwords);
// Far call with explicit registers: regs supplies AX..DI (ESP ignored), DS, ES, FS, GS and eflags,
// and receives the final state. The stack is the current 16-bit stack.
void call16_regs(u32 segptr, Cpu16& regs, const u16* words = nullptr, int nwords = 0);
// Called after a native 16-bit DLL has been initialized (attach=true) and before it is unloaded.
void w16_on_module(std::function<void(u16 hinst, bool attach)> fn);

// Used by main.cpp: runs cfg.exe when it is an NE executable (does not return), else returns false.
bool w16_main();
