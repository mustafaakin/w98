// Weak stand-ins for the CPU so the tree links before dcpu* lands.
#include "dos/dos.h"
#define WEAK __attribute__((weak))
namespace dos {
WEAK DCpu C;
WEAK void cpu_reset() { fatal("dos: no CPU core in this build"); }
WEAK void cpu_set_seg(int s, u16 v) { C.s[s].sel = v; C.s[s].base = u32(v) << 4; }
WEAK void cpu_set_real_seg(int s, u16 v) { C.s[s].sel = v; C.s[s].base = u32(v) << 4; }
WEAK s64 cpu_exec(s64) { return 0; }
WEAK bool cpu_irq(u8) { return false; }
WEAK void cpu_int(u8) {}
WEAK void cpu_stop() {}
WEAK u8 cpu_rd8(u32 a) { return a < RAM_SIZE ? RAM[a] : 0xff; }
WEAK u16 cpu_rd16(u32 a) { return a + 1 < RAM_SIZE ? m16(a) : 0xffff; }
WEAK u32 cpu_rd32(u32 a) { return a + 3 < RAM_SIZE ? m32(a) : ~0u; }
WEAK void cpu_wr8(u32 a, u8 v) { if (a < RAM_SIZE) RAM[a] = v; }
WEAK void cpu_wr16(u32 a, u16 v) { if (a + 1 < RAM_SIZE) s16w(a, v); }
WEAK void cpu_wr32(u32 a, u32 v) { if (a + 3 < RAM_SIZE) s32w(a, v); }
}
