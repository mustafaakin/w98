// Internals shared by the Win16 core, NE loader and KERNEL.
#pragma once
#include "w16.h"
#include "win32/k32.h"
#include <set>
#undef M

namespace k16 {

// ---- selectors / global heap ----
struct GBlock {
    u32 base = 0, size = 0, cap = 0;
    u16 sel = 0, flags = 0, owner = 0;
    int locks = 0, pagelocks = 0;
    bool own = true;      // base came from galloc
    bool discarded = false;
    u8 kind = 0;          // 0 data, 1 code, 2 dgroup, 3 module db
};
GBlock* gblock(u16 h);
u16 galloc16(u32 size, u16 flags, u16 owner = 0, bool code = false, u32 cap = 0);
u16 gwrap16(u32 base, u32 size, u16 owner, bool code = false);  // block over foreign memory
std::vector<GBlock*> gblocks();
int seg_count(u16 sel);
void seg_free_one(u16 sel);
u16 seg_clone(u16 sel);
u32 dosmem();                       // linear address of the emulated first megabyte
u32 dos_to_lin(u32 a);
u32 lin_to_dos(u32 a);

// ---- API table ----
struct Spec16 { const char* mod; int ord; const char* name; char kind; const char* sig; u32 val; };
const Spec16* spec_ord(const std::string& mod, int ord);
const Spec16* spec_name(const std::string& mod, const std::string& name);
bool builtin_known(const std::string& mod);
bool builtin_has_impl(const std::string& mod);
std::string canon_mod(const std::string& m);
// Resolve an import from a builtin module, creating a stub when needed.
u32 builtin_import(const std::string& mod, int ord, const std::string& name);
void set_equate(const std::string& mod, int ord, u16 v);
u32 builtin_var(const std::string& mod, int ord);  // linear address of a 'variable' export
void api16_weak(const char* mod, int ord, const char* name, const char* sig, Fn16 fn);
void stub16(const char* mod, std::initializer_list<std::pair<int, u32>> l);

#define K16(ord, name, sig) M16(KERNEL, ord, name, sig)
#define M16(mod, ord, name, sig) \
    static u32 k16_##name(const A16& a); \
    static struct KR_##name { KR_##name() { k16::api16_weak(#mod, ord, #name, sig, k16_##name); } } kr_##name; \
    static u32 k16_##name([[maybe_unused]] const A16& a)

// ---- execution ----
struct Frame16 { u16 ss, sp; };
struct Ctx16 {
    Cpu16 c;
    Cpu fpu{};
    Thread* t = nullptr;
    bool redirect = false;
    std::vector<Frame16> frames;
    u16 stack = 0;       // private stack
    bool borrowed = false;
    int depth = 0;
    struct Chunk { u32 lin; u16 sel; u32 size, used; };
    std::vector<Chunk> tmp;
    int scopes = 0;
};
Ctx16* ctx();
void run16(Ctx16* x);
void push16(Cpu16* c, u16 v);
u16 pop16(Cpu16* c);
inline u32 stack_lin(Cpu16* c) { return lin16(mkseg(c->s[S_SS], u16(c->r[ESP]))); }
void unwind16(u16 ss, u16 sp);  // drop call16 frames abandoned by Throw
void dump16();
void dump16_stats();

// ---- modules ----
struct NeSeg { u16 filepos = 0, size = 0, flags = 0, minsize = 0, sel = 0; };
struct NeEntry { u8 seg = 0, flags = 0; u16 off = 0; bool used = false; };
struct NeId { u16 id = 0; std::string s; };
struct NeRes {
    int type = 0;
    NeId name;
    u32 off = 0, size = 0;
    u16 flags = 0, h = 0;   // h = offset of NE_NAMEINFO in the module db
    u16 mem = 0; int refs = 0;
    u32 lin = 0;
};
struct NeType { NeId id; u32 handler = 0; u16 h = 0; };
struct Mod16 {
    std::string name, path, desc;  // name is upper case
    u16 hmod = 0, hinst = 0;
    u16 flags = 0, autodata = 0, heap = 0, stack = 0, align = 9, expver = 0;
    u32 csip = 0, sssp = 0;
    bool builtin = false, inited = false, attached = false, inittask = false;
    int refs = 0;
    std::vector<u8> file;
    u32 ne = 0;
    std::vector<NeSeg> segs;
    std::vector<NeEntry> entries;  // index = ordinal
    std::map<std::string, u16> names;
    std::vector<Mod16*> deps;
    std::vector<NeType> types;
    std::vector<NeRes> res;
    u16 nrnames = 0;
    bool lib() const { return flags & 0x8000; }
};
extern std::vector<Mod16*> mods;
Mod16* mod_of(u16 h);
Mod16* mod_by_name(const std::string& n);
Mod16* mod_load16(const std::string& n, u16* err, bool exe = false);
void mod_init16(Mod16* m);
void mod_free16(Mod16* m);
u32 mod_entry(Mod16* m, int ord);
u32 mod_export(Mod16* m, const std::string& n);
void mod_patch_prologs(Mod16* m, int seg);
NeRes* res_lookup(Mod16* m, u32 type, u32 name);
NeRes* res_by_handle(Mod16* m, u16 h);
u16 res_load(Mod16* m, NeRes* r);
u16 res_defload(Mod16* m, NeRes* r, u16 mem);
u32 res_defhandler();
std::string find_file16(const std::string& n);

// ---- task ----
struct Task16 {
    u16 htask = 0, psp = 0, env = 0, hinst = 0, cmdshow = 1, expver = 0x400;
    u32 dta = 0;
    Mod16* exe = nullptr;
    Ctx16* main = nullptr;
    bool pure = false, inited = false;
    u16 errmode = 0, queue = 0;
    int events = 1;
    u32 sigproc = 0;
};
extern Task16 task;
void task_create(Mod16* exe, const std::string& args);
[[noreturn]] void task_exit(u32 code);
void krnl_init();
bool int16(Cpu16* c, u8 n);
u32 int_vector_default(u8 n);
bool local_init(u16 sel, u16 start, u16 end);
u16 local_free_space(u16 sel);
u16 local_heap_size(u16 sel);
void local_drop(u16 sel);
u16 file_open16(const std::string& p, u32 mode);  // DOS open mode
u16 file_close16(u16 h);
u16 file_create16(const std::string& p, bool excl = false);
s32 file_read16(u16 h, u32 buf, u32 n);
s32 file_write16(u16 h, u32 buf, u32 n);
s32 file_seek16(u16 h, s32 off, int whence);
u16 file_dup16(u16 h, int to = -1);
u32 dos_time(u64 unix_t);  // date << 16 | time
u64 unix_time(u16 date, u16 time);
u32 dos_galloc(u32 size);
bool dos_gfree(u16 s);
u32 dos_avail();
std::string short_name(const std::string& n);
u32 dos_attr(const std::string& path, const VEntry& e);
u32 winflags16();
u32 version16();
inline u32 k32(const char* n, std::initializer_list<u32> a) { return w32api("kernel32.dll", n, a); }
inline u16 ds_of(const A16& a) { return a.c->s[S_DS]; }
inline std::string str16(u32 segptr) { return gstr(lin16(segptr)); }
inline u32 id16(u32 segptr) { return segptr >> 16 ? lin16(segptr) : segptr; }

}  // namespace k16
