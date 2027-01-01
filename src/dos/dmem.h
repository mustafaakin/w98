// Internal interface shared by dmem*, dpmi* and dcd*.
#pragma once
#include "dos.h"
#include "games.h"
#include <algorithm>
#include <string>
#include <vector>

namespace dos {

extern bool dmem_trace;
#define DTRACE(...) do { if (dmem_trace) logf(__VA_ARGS__); } while (0)

void dmem_setup();                       // idempotent
// Private low memory in [DMEM_PRIV_BASE, DMEM_PRIV_END), paragraph aligned. Returns the segment.
u16 dmem_low(u32 bytes);

// Extended memory pool.
u32 ext_alloc_top(u32 bytes);            // allocate from the top of the pool
bool ext_resize(u32 addr, u32 bytes);    // in place
u32 ext_size(u32 addr);
u32 ext_total_free();
u32 ext_total();
u32 ext_realloc(u32 addr, u32 bytes);    // may move; 0 on failure (block untouched)

// Real-mode helpers.
static inline u32 farp(u16 seg, u16 off) { return u32(seg) << 16 | off; }
static inline u32 farlin(u32 p) { return lin(p >> 16, p & 0xffff); }
static inline u32 ivt(u8 v) { return m32(v * 4); }
static inline void ivt_set(u8 v, u32 p) { s32w(v * 4, p); }
constexpr u32 STATUS_FLAGS = CF | PF | AF | ZF | SF | OF;

// Real-mode register set.
struct RmRegs { u32 r[8] = {}; u16 fl = 0x202, es = 0, ds = 0, fs = 0, gs = 0, ip = 0, cs = 0, sp = 0, ss = 0; };
void rm_load(const RmRegs& r);           // general regs + data segments into C
void rm_store(RmRegs& r);

// Copy between physical ranges, honoring the video window.
void phys_copy(u32 dst, u32 src, u32 n);
void phys_read(u32 src, void* out, u32 n);
void phys_write(u32 dst, const void* in, u32 n);
std::string phys_str(u32 a, u32 max = 256);

void dmem_add_device(const char* name, u32 hdr);

}  // namespace dos
