// Internal interface of the DPMI host.
#pragma once
#include "dmem.h"
#include <map>

namespace dos {
namespace dpmi {

struct Far { u16 sel = 0; u32 off = 0; bool operator==(const Far& o) const { return sel == o.sel && off == o.off; } };
struct DosBlk { u16 seg, paras, sel, nsel; };

struct Client {
    int id = 0;
    bool b32 = false;
    u16 psp = 0, psp_sel = 0, env_seg = 0, env_sel = 0;
    Far vec[256], exc[32], rexc[32];
    std::map<u32, u32> mem;          // handle -> address
    std::vector<DosBlk> dos;
    u16 rm_ss = 0, rm_sp = 0;        // real-mode stack at entry
    Far dta;                         // protected-mode DTA for the translator
    bool dta_set = false;
    u16 xbuf = 0;                    // translation buffer segment
    u8 fpu = 1;
    std::map<u16, u16> psp_map;
};

extern Client* cl;
extern bool trace;

// descriptors
enum { D_FREE, D_USER, D_HOST, D_DOS, D_FIXED };
u16 sel_alloc(int n = 1, int kind = D_USER);
void sel_free(u16 sel);
bool sel_valid(u16 sel);
u32 sel_base(u16 sel);
u32 sel_limit(u16 sel);
u16 sel_attr(u16 sel);
void sel_set(u16 sel, u32 base, u32 limit, u8 acc, bool big);
u16 sel_for_seg(u16 seg);

// client-relative register access
static inline u32 off(int r) { return cl->b32 ? C.r[r] : C.r[r] & 0xffff; }
static inline void setoff(int r, u32 v) { if (cl->b32) C.r[r] = v; else C.w(r, v); }
static inline u32 ptr(int s, int r) { return C.s[s].base + off(r); }
static inline u32 pair(int hi, int lo) { return u32(u16(C.r[hi])) << 16 | u16(C.r[lo]); }
static inline void setpair(int hi, int lo, u32 v) { C.w(hi, v >> 16); C.w(lo, v); }

// DOS blocks through the same bookkeeping as 0100h.
u16 dos_block(u16 paras, u16* sel, u16* largest);
bool dos_unblock(u16 sel);
bool dos_reblock(u16 sel, u16 paras, u16* largest);
DosBlk* dos_find(u16 sel);

// Synchronous real-mode interrupt with C in protected mode. Returns false if the client died meanwhile.
bool rm_call(u8 vec, RmRegs& r);
bool rm_farcall(u32 target, RmRegs& r);
void set_vec(u8 v, Far f);
Far get_vec(u8 v);
void set_seg_safe(int s, u16 sel);
u32 mouse_bridge(Far f);             // real-mode entry that forwards int 33h callbacks to a client handler

// dpmi_page.cpp: DPMI 1.0 linear memory, enabled on demand.
extern bool paging;
u32 page_dir();
u32 l2p(u32 a);
void lread(u32 a, void* o, u32 n);
void lwrite(u32 a, const void* i, u32 n);
static inline u16 l16(u32 a) { if (!paging) return m16(a); u16 v; lread(a, &v, 2); return v; }
static inline u32 l32(u32 a) { if (!paging) return m32(a); u32 v; lread(a, &v, 4); return v; }
static inline void l16w(u32 a, u16 v) { if (!paging) s16w(a, v); else lwrite(a, &v, 2); }
static inline void l32w(u32 a, u32 v) { if (!paging) s32w(a, v); else lwrite(a, &v, 4); }
std::string lstr(u32 a, u32 max = 256);
bool page_api(u16 fn);               // handles 0401h, 0502h-050Bh when applicable
void page_end(int owner);
void page_identity(u32 a, u32 n);
u32 new_handle();
void sel_move(u16 sel, u32 base);

// dpmi_xlate.cpp
bool xlate(u8 vec);                  // true if handled
bool xlate_on();
void xlate_end(Client* c);

}  // namespace dpmi
}  // namespace dos
