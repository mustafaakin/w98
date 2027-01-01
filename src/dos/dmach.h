// Internal glue between the machine core, input and DOS kernel.
#pragma once
#include "dos/dos.h"
#include "games.h"
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

namespace dos {

#define KTRACE(...) do { if (dos_trace) logf(__VA_ARGS__); } while (0)

// Guest memory through the CPU when needed.
static inline bool plain(u32 a, u32 n) { return !(C.cr0 & 0x80000000u) && (a + n <= 0xa0000 || (a >= 0xc0000 && u64(a) + n <= RAM_SIZE)); }
static inline u8 g8(u32 a) { return plain(a, 1) ? RAM[a] : cpu_rd8(a); }
static inline u16 g16(u32 a) { return plain(a, 2) ? m16(a) : cpu_rd16(a); }
static inline u32 g32(u32 a) { return plain(a, 4) ? m32(a) : cpu_rd32(a); }
static inline void p8(u32 a, u32 v) { if (plain(a, 1)) RAM[a] = v; else cpu_wr8(a, v); }
static inline void p16(u32 a, u32 v) { if (plain(a, 2)) s16w(a, v); else cpu_wr16(a, v); }
static inline void p32(u32 a, u32 v) { if (plain(a, 4)) s32w(a, v); else cpu_wr32(a, v); }
static inline void gread(u32 a, void* o, u32 n) { if (plain(a, n)) memcpy(o, RAM + a, n); else for (u32 i = 0; i < n; i++) ((u8*)o)[i] = cpu_rd8(a + i); }
static inline void gwrite(u32 a, const void* s, u32 n) { if (plain(a, n)) { memcpy(RAM + a, s, n); cpu_mem_changed(a, n); } else for (u32 i = 0; i < n; i++) cpu_wr8(a + i, ((const u8*)s)[i]); }
static inline u32 far2lin(u32 fp) { return lin(fp >> 16, fp & 0xffff); }
static inline u32 mkfar(u16 s, u16 o) { return u32(s) << 16 | o; }
static inline u32 romfar(u32 phys) { return mkfar(0xf000, phys & 0xffff); }
static inline std::string gstrz(u32 a, u32 max = 256) { std::string s; for (u32 i = 0; i < max; i++) { u8 c = g8(a + i); if (!c) break; s += char(c); } return s; }
static inline void gputz(u32 a, const std::string& s) { gwrite(a, s.c_str(), s.size() + 1); }
static inline void AX(u32 v) { C.w(EAX, v); } static inline void BX(u32 v) { C.w(EBX, v); }
static inline void CX(u32 v) { C.w(ECX, v); } static inline void DX(u32 v) { C.w(EDX, v); }
static inline void SI(u32 v) { C.w(ESI, v); } static inline void DI(u32 v) { C.w(EDI, v); }
static inline void AL(u32 v) { C.l(EAX, v); } static inline void AH(u32 v) { C.h(EAX, v); }
static inline void BL(u32 v) { C.l(EBX, v); } static inline void BH(u32 v) { C.h(EBX, v); }
static inline void CL(u32 v) { C.l(ECX, v); } static inline void CH(u32 v) { C.h(ECX, v); }
static inline void DL(u32 v) { C.l(EDX, v); } static inline void DH(u32 v) { C.h(EDX, v); }
static inline void carry(bool on) { C.flag(CF, on); }
static inline u32 dsdx() { return C.at(DS, C.dx()); }
static inline void setseg(int s, u16 v) { if (C.cr0 & 1) cpu_set_seg(s, v); else cpu_set_real_seg(s, v); }
static inline std::string upper(std::string s) { for (auto& c : s) c = toupper((u8)c); return s; }
static inline u8 bcd(int v) { return (v / 10) << 4 | v % 10; }
static inline int unbcd(u8 v) { return (v >> 4) * 10 + (v & 15); }

// machine
void mach_init();
void mach_run(const std::function<bool()>& done);
void mach_set_cycles(const std::string& s);
void mach_pm_seen();
void io_reg8(u16 port, u16 count, std::function<u8(u16)> in, std::function<void(u16, u8)> out);
u32 rom_code(std::initializer_list<u8> b);
void rom_put(u32 at, std::initializer_list<u8> b);
void int_hook_at(u8 vec, const char* name, u32 at, std::function<void()> fn);
void int_set(u8 vec, u32 far);
bool int_is_default(u8 vec);
void int_raw(u8 vec, u32 far, std::function<void()> fn);  // register a custom stub for int_call/int_chain
void call_int_safe(u8 vec);
void eoi(int irq);
bool irq_masked(int n);
void hw_init();
void pit_gate2(bool on);
void bios_init();
time_t rtc_now(int* ms = nullptr);
void rtc_set(time_t t);
void mach_dump(bool stats);
void stat_int(u8 vec, u8 ah);
bool trace_on(u8 vec, u16 ax);
void trace_int(u8 vec, const char* phase);
extern u64 mach_icount;

// input
void kbd_event(const HostEvent& e);
void kbd_release_all();
void kbd_auto_init();
void kbd_auto_waiting(bool on);
void kbd_auto_poll();
void mach_turbo(bool on);
bool kbd_peek(u16& k, bool ext = true);
u16 kbd_get(bool ext = true);
void kbd_flush();
void kbd_push(u16 k);
void mouse_event(const HostEvent& e);
void mouse_release_all();
void joy_init();
void joy_bios();
void input_init();

}  // namespace dos
