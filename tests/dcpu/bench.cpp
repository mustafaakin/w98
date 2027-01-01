// Microbenchmark for the DOS CPU in flat 32-bit mode.
#include "harness.h"
#include <time.h>
using namespace dos;
constexpr u32 CODE = 0x200000, DATA = 0x400000;

static double run(Asm a, bool pg) {
    cpu_reset(); C.cr0 |= 1;
    for (int k = 0; k < 6; k++) C.s[k] = DSeg{0x10, 0, ~0u, 0x93, true};
    C.s[CS] = DSeg{8, 0, ~0u, 0x9B, true};
    if (pg) {
        s32w(0x100000, 0x101003); s32w(0x100004, 0x102003);
        for (u32 i = 0; i < 2048; i++) s32w(0x101000 + 4 * i, i << 12 | 3);
        C.cr3 = 0x100000; C.cr0 |= 0x80000000u;
    }
    a.cb(); a.put(CODE); C.eip = CODE; C.r[ESP] = 0x700000;
    u64 t = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
    s64 n = cpu_exec(1ll << 40);
    return n / ((clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - t) / 1e3);
}
static Asm loop(u32 n, Asm body) {
    Asm a; a(0xB9).d32(n); u32 l = a.here();
    a.b.insert(a.b.end(), body.b.begin(), body.b.end());
    u32 r = l - (a.here() + 7); a(0x49, 0x0F, 0x85).d32(r);
    return a;
}
int main(int argc, char** argv) {
    mem_init();
    u32 n = argc > 1 ? atoi(argv[1]) : 2000000;
    Asm f; f(0x55, 0x89, 0xE5, 0x8B, 0x45, 8, 0x03, 0x45, 12, 0x5D, 0xC2).d16(8); f.put(CODE + 0x1000);
    Asm alu; alu(0x05).d32(12345)(0x89, 0xC6, 0xC1, 0xEE, 7, 0x01, 0xF2, 0x31, 0xD3, 0x29, 0xDA, 0xD1, 0xE3, 0x43);
    Asm mem; mem(0x89, 0xCE, 0x81, 0xE6).d32(0xFFF)(0x8B, 0x14, 0xB5).d32(DATA)(0x01, 0xD0, 0xF6, 0xC2, 1, 0x74, 3, 0x83, 0xC3, 5);
    mem(0x89, 0x04, 0xB5).d32(DATA)(0x0F, 0xB6, 0xBE).d32(DATA + 0x8000)(0x01, 0xFB, 0x88, 0x9E).d32(DATA + 0x8000);
    Asm call; call(0x50, 0x51); u32 r = 0x1000 - (5 + call.here() + 5); call(0xE8).d32(r)(0x01, 0xC3);
    for (int pg = 0; pg < 2; pg++) {
        const char* m = pg ? "paged" : "flat ";
        printf("bench %s alu  %5.0f MIPS\n", m, run(loop(n, alu), pg));
        printf("bench %s mem  %5.0f MIPS\n", m, run(loop(n, mem), pg));
        printf("bench %s call %5.0f MIPS\n", m, run(loop(n, call), pg));
    }
}
