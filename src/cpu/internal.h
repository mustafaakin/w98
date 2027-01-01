// Internal CPU state shared by the interpreter and the JIT.
#pragma once
#include "../cpu.h"
#include <cstddef>
#include <cmath>

namespace x86 {

enum : u32 {
    F_CF = 0x1, F_PF = 0x4, F_AF = 0x10, F_ZF = 0x40, F_SF = 0x80,
    F_TF = 0x100, F_IF = 0x200, F_DF = 0x400, F_OF = 0x800,
    F_AC = 0x40000, F_ID = 0x200000,
    F_ARITH = F_CF | F_PF | F_AF | F_ZF | F_SF | F_OF,
    F_USER = F_ARITH | F_DF | F_AC | F_ID | 0x4000,
};

enum : u32 { C0 = 0x100, C1 = 0x200, C2 = 0x400, C3 = 0x4000, CALL_C = C0 | C1 | C2 | C3 };

// Lives in Cpu::priv.
struct Priv {
    double st[8];      // x87 registers, physical order
    s64 exact[8];      // exact int64 value when bit i of exact_mask is set
    u64 mm[8];         // MMX registers
    u32 flags;         // EFLAGS
    u32 top;           // x87 TOP (0..7)
    u32 fcw;           // x87 control word
    u32 fsw;           // x87 status word without TOP
    u32 tags;          // bit i set => physical register i valid
    u32 exact_mask;    // bit i set => exact[i] holds the precise value of st[i]
    u16 seg[8];        // es cs ss ds fs gs
    // JIT scratch
    u32 j_nzcv, j_pf, j_af, j_reason;
    s64 j_budget;
    u64 j_link;
    u64 j_mem, j_smc, j_ltab, j_ftab;
    u64 j_save[4];
};
static_assert(sizeof(Priv) <= sizeof(Cpu::priv));

inline Priv* P(Cpu* c) { return reinterpret_cast<Priv*>(c->priv); }

#define OFF_R(i) ((int)(offsetof(Cpu, r) + 4 * (i)))
#define OFF_P(f) ((int)(offsetof(Cpu, priv) + offsetof(::x86::Priv, f)))

extern u8 parity_tab[256];
inline u32 szp(u32 r, int bits) {
    u32 f = parity_tab[r & 0xFF];
    if (bits == 32) { if (!r) f |= F_ZF; if (r & 0x80000000u) f |= F_SF; }
    else if (bits == 16) { r &= 0xFFFF; if (!r) f |= F_ZF; if (r & 0x8000) f |= F_SF; }
    else { r &= 0xFF; if (!r) f |= F_ZF; if (r & 0x80) f |= F_SF; }
    return f;
}

inline bool cond(u32 f, int cc) {
    bool r;
    switch (cc >> 1) {
    case 0: r = f & F_OF; break;
    case 1: r = f & F_CF; break;
    case 2: r = f & F_ZF; break;
    case 3: r = f & (F_CF | F_ZF); break;
    case 4: r = f & F_SF; break;
    case 5: r = f & F_PF; break;
    case 6: r = !(f & F_SF) != !(f & F_OF); break;
    default: r = (f & F_ZF) || (!(f & F_SF) != !(f & F_OF)); break;
    }
    return r ^ (cc & 1);
}

// ---- self-modifying code tracking (cache.cpp) ----
// One byte per 128-byte granule, hashed over 128 MiB of address space.
constexpr int SMC_SHIFT = 7;
constexpr int SMC_BITS = 20;
constexpr u32 SMC_MASK = (1u << SMC_BITS) - 1;
extern u8 smc_map[1u << SMC_BITS];
extern u32 smc_gen;  // bumped whenever any cached block is killed
inline u32 smc_idx(u32 a) { return (a >> SMC_SHIFT) & SMC_MASK; }
bool smc_write(u32 addr, u32 len);  // kills overlapping blocks; true if any died
inline void smc_note(u32 a, u32 n) {
    if (__builtin_expect(smc_map[smc_idx(a)] != 0, 0) || n > 16) smc_write(a, n);
}

struct CBlock {
    u32 start, end;  // guest byte range [start, end)
    bool dead;
    CBlock* hnext;
};
void cache_add(CBlock* b);
CBlock* cache_find(u32 eip);
void cache_kill(CBlock* b);
void cache_clear();
void cache_invalidate(u32 addr, u32 len);
extern void (*cache_on_kill)(CBlock*);
// Number of times code near eip has been invalidated by guest writes.
u32 cache_heat(u32 eip);

template <class T> inline void W(u32 a, T v) { wr<T>(a, v); smc_note(a, sizeof(T)); }
inline void Wbytes(u32 a, const void* p, u32 n) { memcpy(MEM + a, p, n); smc_note(a, n); }

[[noreturn]] void bad_insn(Cpu* c, u32 eip, const char* why = "unimplemented or invalid instruction");

// Offers an exception to cpu_exception_hook; returns only if handled (c->eip is then the new pc).
void raise_exc(Cpu* c, u32 eip, u32 code, const char* why, u32 info = 0, u32 resume = 0);
u32 port_in(u32 port, int bytes);
void port_out(u32 port, int bytes, u32 v);
void port_reset();
// Optional device emulation for other ports. Return true if the access was handled.
extern bool (*port_hook)(u32 port, bool out, u8& v);

// Execute one instruction. Returns approximate cost (>=1).
int interp_step(Cpu* c);
int interp_run(Cpu* c, s64 budget);
int fast_run(Cpu* c, s64 budget);
void fast_reset();

// x87 / MMX
void fpu_reset(Priv* p);
void fpu_exec(Cpu* c, u32 eip, u8 op, u8 modrm, u32 ea, bool opsz16);
bool mmx_exec(Cpu* c, u8 op, u8 modrm, u32 ea, u8 imm);
bool mmx_is(u8 op);
u64 tsc_now();

// JIT
bool jit_init();
int jit_run(Cpu* c, s64 budget);
void jit_shutdown();

extern u64 g_icount;
extern bool g_jit;

inline u64 dbits(double d) { u64 v; memcpy(&v, &d, 8); return v; }
inline double bitsd(u64 v) { double d; memcpy(&d, &v, 8); return d; }

// ---- decoder (for the JIT) ----
struct Insn {
    u32 eip;
    u8 len;
    u16 op;        // 0x000-0x0FF or 0x100-0x1FF for 0F xx
    u8 modrm;
    u8 mod, reg, rm;
    bool has_modrm;
    bool mem;
    bool o16, a16, lock;
    u8 rep;        // 0, 0xF2, 0xF3
    u8 seg;        // 0 none, 0x64 fs, other
    s8 base, index;  // -1 none
    u8 scale;
    s32 disp;
    u32 imm;
    u32 imm2;
    bool ok;
};
bool decode(u32 eip, Insn& in);
// Flag usage: returns flags read; *wr = flags definitely written.
u32 flag_use(const Insn& in, u32* wr);
u32 cc_flags(int cc);
bool is_branch(const Insn& in);
inline bool is_trap(u32 a) { return a - TRAP_BASE < 4 * TRAP_COUNT; }

}  // namespace x86
