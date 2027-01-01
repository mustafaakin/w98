// Microbenchmark for the segmented CPU.
#include "harness.h"
#include <time.h>

constexpr u32 CB = 0x100000, DB = 0x200000;
static u16 cs, ds;

static double run(Asm a) {
    a.trap(0); a.put(CB);
    Cpu16 c; c.s[S_CS] = cs; c.s[S_DS] = c.s[S_ES] = c.s[S_SS] = ds; c.r[ESP] = 0xF000;
    u64 i0 = cpu_icount(), t = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    while (cpu16_run(&c, 200000) == CPU_BUDGET) {}
    return (cpu_icount() - i0) / ((clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t) / 1e3);
}
// Wraps body in a nested 16-bit loop using DI as outer counter.
static Asm loop(int outer, Asm body) {
    Asm a; a(0xBD).d16(0xEFF0)(0xBF).d16(outer);
    size_t o = a.here(); a(0xB9).d16(50000);
    size_t l = a.here(); a.b.insert(a.b.end(), body.b.begin(), body.b.end());
    u8 j1 = l - (a.here() + 3); a(0x49, 0x75, j1);
    u8 j2 = o - (a.here() + 3); a(0x4F, 0x75, j2);
    return a;
}

int main(int argc, char** argv) {
    mem_init();
    int k = argc > 1 ? atoi(argv[1]) : 20;
    cs = seg_alloc(CB, 0x10000, true); ds = seg_alloc(DB, 0x10000);
    Asm f; f(0x55, 0x8B, 0xEC, 0x8B, 0x46, 4, 0x03, 0x46, 6, 0x5D, 0xC2).d16(4); f.put(CB + 0x1000);
    Asm alu; alu(0x05).d16(12345)(0x8B, 0xF0, 0xC1, 0xEE, 7, 0x03, 0xD6, 0x33, 0xDA, 0x2B, 0xD3, 0xD1, 0xE3, 0x43);
    Asm mem; mem(0x8B, 0xD9, 0x81, 0xE3).d16(0xFFE)(0x8B, 0x87).d16(0x100)(0x03, 0x46, 0xF0, 0xA8, 1, 0x74, 3, 0x83, 0xC2, 5);
    mem(0x89, 0x46, 0xF0, 0x88, 0x97).d16(0x2000)(0x01, 0x97).d16(0x100);
    Asm call; call(0x50, 0x51, 0xE8).d16(0); u16 rel = 0x1000 - (9 + call.here()); memcpy(&call.b[call.here() - 2], &rel, 2);
    call(0x03, 0xD0);
    Asm a32; a32(0x66, 0x05).d32(12345)(0x66, 0x8B, 0xF0, 0x66, 0xC1, 0xEE, 7, 0x66, 0x03, 0xD6, 0x66, 0x33, 0xDA);
    printf("bench alu16   %6.0f MIPS\n", run(loop(k, alu)));
    printf("bench mem16   %6.0f MIPS\n", run(loop(k, mem)));
    printf("bench call16  %6.0f MIPS\n", run(loop(k, call)));
    printf("bench alu32   %6.0f MIPS\n", run(loop(k, a32)));
}
