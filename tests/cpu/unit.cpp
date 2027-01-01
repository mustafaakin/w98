// Directed tests for behaviour the Rosetta fuzzer cannot reach.
#include "harness.h"
#include <cmath>
#include <time.h>

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("  FAIL [%s] %s:%d: %s\n", cpu_backend(), __FILE__, __LINE__, #c); } } while (0)
#define EQ(a, b) do { u64 _a = (u64)(a), _b = (u64)(b); checks++; if (_a != _b) { fails++; printf("  FAIL [%s] %s:%d: %s = %llx, want %llx\n", cpu_backend(), __FILE__, __LINE__, #a, (unsigned long long)_a, (unsigned long long)_b); } } while (0)

constexpr u32 C = 0x400000, D = 0x500000, S = 0x600000;
static Cpu cpu;

static void fin(Asm& a, u32 at) { u32 r = TRAP_BASE + 8 - (u32)(at + a.b.size() + 5); a(0xE9).d32(r); }
static void callrel(Asm& a, u32 t) { u32 r = t - (u32)(a.b.size() + 5); a(0xE8).d32(r); }
static int run(s64 bud = 100000) { int r; int guard = 0; while ((r = cpu_run(&cpu, bud)) == CPU_BUDGET && guard++ < 1000000) {} return r; }
static void prep() { cpu_init(&cpu); cpu.eip = C; cpu.r[ESP] = S; }
static void exec(Asm a, bool fresh = true) { fin(a, C); a.put(C); if (fresh) prep(); else cpu.eip = C; EQ(run(), 2); EQ(cpu.eip, TRAP_BASE + 8); }

static void t_stack() {
    Asm a;
    a(0xB8).d32(0x11223344)(0x50)(0x6A, 0xFF)(0x68).d32(0xCAFEBABE)(0x5B, 0x59, 0x5A);
    a(0x54, 0x5E);              // push esp; pop esi
    a(0x68).d32(77)(0x5C);      // pop esp
    a(0x89, 0xE7, 0xBC).d32(S);
    exec(a);
    EQ(cpu.r[EBX], 0xCAFEBABE); EQ(cpu.r[ECX], 0xFFFFFFFF); EQ(cpu.r[EDX], 0x11223344); EQ(cpu.r[ESI], S); EQ(cpu.r[EDI], 77);

    a = {}; for (int i = 0; i < 8; i++) if (i != 4) a(0xB8 + i).d32(100 + i);
    a(0x60); for (int i = 0; i < 8; i++) if (i != 4) a(0x31, 0xC0 | i << 3 | i);
    a(0x8B, 0x44, 0x24, 12, 0xA3).d32(D)(0x61);
    exec(a);
    for (int i = 0; i < 8; i++) if (i != 4) EQ(cpu.r[i], 100 + i);
    EQ(r32(D), S); EQ(cpu.r[ESP], S);

    // pushf/popf incl. ID bit
    a = {}; a(0x9C, 0x58, 0x35).d32(0x200000)(0x0D).d32(0x8D5)(0x50, 0x9D, 0x9C, 0x5B, 0x6A, 0, 0x9D);
    exec(a);
    EQ(cpu.r[EBX] & 0x2008D5, 0x2008D5);

    // enter/leave, call/ret n
    a = {};
    a(0xBD).d32(0x1234);                 // 0
    a(0x6A, 5);                          // 5
    a(0xE8).d32(4);                      // 7 -> 16
    a(0x89, 0xE3, 0xEB, 14);             // 12 -> 30
    a(0xC8).d16(16).d8(0);               // 16 enter 16,0
    a(0x8B, 0x45, 8, 0x89, 0xE1);        // 20
    a(0xC9, 0xC2).d16(4);                // 25
    a(0x90);                             // 29
    exec(a);
    EQ(cpu.r[EAX], 5); EQ(cpu.r[EBX], S); EQ(cpu.r[ECX], S - 12 - 16); EQ(cpu.r[EBP], 0x1234);

    // enter with nesting
    a = {}; a(0x89, 0xE5, 0x83, 0xEC, 16, 0xC8).d16(8).d8(2)(0x89, 0xE0, 0x8B, 0x5D, 0xF8, 0xC9);
    exec(a);
    EQ(cpu.r[EAX], S - 16 - 12 - 8); EQ(cpu.r[EBX], S - 20);

    // 16-bit push/pop, pop [esp], indirect call/jmp
    a = {}; a(0x66, 0x68).d16(0xBEEF)(0x66, 0x5B);
    a(0x6A, 1, 0x6A, 2, 0x8F, 0x04, 0x24, 0x59);
    a(0xFF, 0x15).d32(D)(0xFF, 0x25).d32(D + 4);
    u32 f1 = C + a.b.size(); a(0xBA).d32(42)(0xC3);
    u32 f2 = C + a.b.size(); a(0xBE).d32(43);
    w32(D, f1); w32(D + 4, f2);
    exec(a);
    EQ(cpu.r[EBX], 0xBEEF); EQ(cpu.r[ECX], 2); EQ(cpu.r[EDX], 42); EQ(cpu.r[ESI], 43);
}

static void t_bcd() {
    struct { std::vector<u8> pre; u32 ax; std::vector<u8> op; u32 want; int cf; } t[] = {
        {{0x04, 0x01}, 0x79, {0x27}, 0x80, 0},
        {{0x04, 0x01}, 0x99, {0x27}, 0x00, 1},
        {{0x2C, 0x01}, 0x10, {0x2F}, 0x09, 0},
        {{0x2C, 0x20}, 0x10, {0x2F}, 0x90, 1},
        {{0x04, 0x08}, 0x05, {0x37}, 0x0103, 1},
        {{0x2C, 0x01}, 0x0200, {0x3F}, 0x0109, 1},
        {{}, 63, {0xD4, 10}, 0x0603, 0},
        {{}, 0x0603, {0xD5, 10}, 63, 0},
    };
    for (auto& x : t) {
        Asm a; a(0xF8, 0xB8).d32(x.ax);
        if (x.pre.empty()) a(0x50, 0x31, 0xC0, 0x58);  // clear AF
        for (u8 b : x.pre) a.d8(b);
        for (u8 b : x.op) a.d8(b);
        a(0x0F, 0x92, 0xC3);
        exec(a);
        EQ(cpu.r[EAX], x.want); EQ(cpu.r[EBX], x.cf);
    }
}

static void t_sys() {
    Asm a;
    a(0x64, 0xA1).d32(0x18)(0x64, 0x8B, 0x1D).d32(0x18)(0xB9).d32(0x10)(0x64, 0x8B, 0x51, 8)(0x64, 0x8D, 0x71, 8);
    a(0x64, 0xC7, 0x05).d32(0x20).d32(0x55)(0x2E, 0x8B, 0x3D).d32(D + 0x20);
    w32(D + 0x18, 0xABCD);
    fin(a, C); a.put(C); prep(); cpu.fsbase = D; run();
    EQ(cpu.r[EAX], 0xABCD); EQ(cpu.r[EBX], 0xABCD); EQ(cpu.r[EDX], 0xABCD); EQ(cpu.r[ESI], 0x18); EQ(cpu.r[EDI], 0x55);

    a = {}; a(0x8C, 0xC8, 0x8C, 0xDB, 0x1E, 0x07, 0x8C, 0xC1, 0x0F, 0xA0, 0x5A, 0x8E, 0xE2);
    exec(a);
    CHECK(cpu.r[EAX] && cpu.r[EBX] && cpu.r[EAX] != cpu.r[EBX]); EQ(cpu.r[ECX], cpu.r[EBX]); CHECK(cpu.r[EDX]);

    a = {}; a(0x31, 0xC0, 0x0F, 0xA2); exec(a);
    EQ(cpu.r[EBX], 0x756E6547); EQ(cpu.r[EDX], 0x49656E69); EQ(cpu.r[ECX], 0x6C65746E);
    a = {}; a(0xB8).d32(1)(0x0F, 0xA2); exec(a);
    EQ((cpu.r[EAX] >> 8) & 15, 6);
    u32 want = 1 | 1 << 4 | 1 << 15 | 1 << 23;
    EQ(cpu.r[EDX] & want, want); EQ(cpu.r[EDX] & (3u << 25), 0);

    a = {}; a(0x0F, 0x31); exec(a);
    u64 t0 = (u64)cpu.r[EDX] << 32 | cpu.r[EAX];
    struct timespec ts = {0, 50000000}; nanosleep(&ts, nullptr);
    exec(a);
    u64 t1 = (u64)cpu.r[EDX] << 32 | cpu.r[EAX];
    CHECK(t1 - t0 > 20000000 && t1 - t0 < 200000000);

    // 0x67 addressing (16-bit offsets fall in the guard page, so route through fs)
    w32(0x124 + D, 0x99887766);
    a = {}; a(0xBB).d32(0x100)(0xBE).d32(0x20)(0x64, 0x67, 0x8B, 0x40, 0x04)(0x64, 0x67, 0x66, 0x8B, 0x0E).d16(0x124);
    fin(a, C); a.put(C); prep(); cpu.fsbase = D; run();
    EQ(cpu.r[EAX], 0x99887766); EQ(cpu.r[ECX], 0x7766);

    // les
    a = {}; w32(D + 0x40, 0x12345678); w16(D + 0x44, 0x13F);
    a(0xC4, 0x05).d32(D + 0x40); exec(a); EQ(cpu.r[EAX], 0x12345678);

    // salc
    a = {}; a(0xF9, 0xD6); exec(a); EQ(cpu.r[EAX], 0xFF);
}

static void t_fpu() {
    // exact int64 round trip through several paths
    s64 vals[] = {0x0123456789ABCDEFll, -0x7EDCBA9876543211ll, INT64_MAX, INT64_MIN, (1ll << 60) + 1, 12345};
    for (s64 v : vals) {
        wr<s64>(D, v); memset(MEM + D + 0x100, 0, 0x200);
        Asm a;
        a(0xDF, 0x2D).d32(D)(0xDF, 0x3D).d32(D + 0x100);
        a(0xDF, 0x2D).d32(D)(0xD9, 0xE8, 0xD9, 0xC9, 0xD9, 0xC0)(0xDF, 0x3D).d32(D + 0x108);
        a(0xDB, 0x3D).d32(D + 0x140)(0xDB, 0x2D).d32(D + 0x140);
        a(0xDD, 0x35).d32(D + 0x200)(0xDD, 0x25).d32(D + 0x200);
        a(0xDF, 0x3D).d32(D + 0x110)(0xDD, 0xD8);
        exec(a);
        EQ(rd<s64>(D + 0x100), v); EQ(rd<s64>(D + 0x108), v); EQ(rd<s64>(D + 0x110), v);
    }
    // fbld/fbstp
    u8 bcd[10] = {0x78, 0x56, 0x34, 0x12, 0, 0, 0, 0, 0, 0x80};
    memcpy(MEM + D, bcd, 10);
    Asm a; a(0xDF, 0x25).d32(D)(0xD9, 0xC0)(0xDB, 0x1D).d32(D + 0x20)(0xDF, 0x35).d32(D + 0x30);
    exec(a);
    EQ(r32(D + 0x20), (u32)-12345678); CHECK(!memcmp(MEM + D + 0x30, bcd, 10));
    // out of range fist
    wr<double>(D, 1e20);
    a = {}; a(0xDD, 0x05).d32(D)(0xDB, 0x15).d32(D + 0x20)(0xDF, 0x15).d32(D + 0x28)(0xDF, 0x3D).d32(D + 0x30);
    exec(a);
    EQ(r32(D + 0x20), 0x80000000); EQ(r16(D + 0x28), 0x8000); EQ(rd<u64>(D + 0x30), 1ull << 63);
    // fincstp/fdecstp
    a = {}; a(0xD9, 0xE8, 0xD9, 0xF7, 0xD9, 0xF6, 0xD9, 0xF6, 0xDF, 0xE0); exec(a);
    EQ((cpu.r[EAX] >> 11) & 7, 6);
}

static void t_smc() {
    // Patch an immediate in a later block, in a loop.
    Asm a;
    a(0xB9).d32(10)(0x31, 0xDB);
    size_t top = a.b.size();
    a(0xEB, 0);
    size_t patch = a.b.size() + 1;
    a(0xB8).d32(1)(0x01, 0xC3);
    a(0xFF, 0x05).d32(C + patch);
    { u8 j = (u8)(top - (a.b.size() + 3)); a(0x49, 0x75, j); }
    exec(a);
    EQ(cpu.r[EBX], 55);

    // Patch within the same block, ahead of eip.
    a = {};
    a(0xC7, 0x05).d32(C + 11).d32(0x600DF00D);
    a(0xB8).d32(1);
    exec(a);
    EQ(cpu.r[EAX], 0x600DF00D);

    // Patch via rep movsb, and via an unaligned straddling store.
    a = {};
    a(0xBE).d32(D)(0xBF).d32(C + 0x80)(0xB9).d32(8)(0xF3, 0xA4);
    callrel(a, 0x80);
    a(0x89, 0xC3);
    a(0x83, 0x05).d32(D + 1).d8(1);
    a(0xBE).d32(D)(0xBF).d32(C + 0x80)(0xB9).d32(8)(0xF3, 0xA4);
    callrel(a, 0x80);
    fin(a, C);
    a.b.resize(0x80, 0x90);
    a(0xB8).d32(0)(0xC3, 0x90, 0x90);
    u8 src[8] = {0xB8, 5, 0, 0, 0, 0xC3, 0x90, 0x90};
    memcpy(MEM + D, src, 8);
    a.put(C); prep(); run();
    EQ(cpu.r[EBX], 5); EQ(cpu.r[EAX], 6);

    // Straddling store that starts before the block.
    a = {}; a.b.resize(0x100, 0x90);
    a(0x05).d32(0); a(0xC3);  // add eax, imm32 at C+0x100
    Asm m; m(0x31, 0xC0)(0xE8).d32(0x100 - 7);
    m(0xC7, 0x05).d32(C + 0xFE).d32(0x07059090);  // nop nop add imm=7
    callrel(m, 0x100);
    fin(m, C);
    memcpy(a.b.data(), m.b.data(), m.b.size());
    a.put(C); prep(); run();
    EQ(cpu.r[EAX], 7);

    // cpu_invalidate after host write.
    a = {}; a(0xB8).d32(1); exec(a); EQ(cpu.r[EAX], 1);
    w32(C + 1, 2); cpu_invalidate(C, 5); prep(); run(); EQ(cpu.r[EAX], 2);

    // Self-overwriting store (instruction writes into its own bytes).
    a = {}; a(0xC6, 0x05).d32(C + 6).d8(0x33);
    exec(a); EQ(r8(C + 6), 0x33);

    // Heavy self modification.
    a = {}; a(0xB9).d32(2000)(0x31, 0xDB);
    top = a.b.size(); a(0xEB, 0); patch = a.b.size() + 1;
    a(0xB8).d32(0)(0x01, 0xC3)(0xFF, 0x05).d32(C + patch); { u8 j = (u8)(top - (a.b.size() + 3)); a(0x49, 0x75, j); }
    exec(a); EQ(cpu.r[EBX], 1999 * 1000);
}

static void t_sched() {
    Asm a; a(0x40, 0xEB, 0xFD); a.put(C); prep();
    u64 i0 = cpu_icount();
    EQ((u32)cpu_run(&cpu, 100000), (u32)CPU_BUDGET);
    u64 n = cpu_icount() - i0;
    CHECK(n > 50000 && n < 200000);
    CHECK(cpu.r[EAX] > 20000);
    // tiny budgets still make progress
    u32 before = cpu.r[EAX];
    for (int i = 0; i < 10; i++) cpu_run(&cpu, 1);
    CHECK(cpu.r[EAX] > before);

    // long rep stos is preemptible
    a = {}; a(0xBF).d32(0x1000000)(0xB9).d32(0x400000)(0xF3, 0xAB); fin(a, C); a.put(C); prep();
    EQ((u32)cpu_run(&cpu, 1000), (u32)CPU_BUDGET);
    CHECK(cpu.r[ECX] > 0 && cpu.r[ECX] < 0x400000);
    EQ(run(), 2); EQ(cpu.r[ECX], 0);

    // Nested call on the same Cpu from a trap, and interleaving two Cpus.
    a = {}; a(0xB8).d32(10)(0xF9)(0xE8).d32(TRAP_BASE + 4 - (C + 11))(0x83, 0xD0, 0)(0xE9).d32(0);
    u32 r = TRAP_BASE + 8 - (C + a.b.size()); memcpy(&a.b[a.b.size() - 4], &r, 4);
    a.put(C);
    Asm g; g(0xB8).d32(99)(0xF8, 0xC3); g.put(C + 0x1000);
    prep();
    EQ(run(), 1);
    u32 saved[8]; memcpy(saved, cpu.r, 32);
    cpu.r[ESP] -= 64; w32(cpu.r[ESP], TRAP_BASE + 12); cpu.eip = C + 0x1000;
    EQ(run(), 3); EQ(cpu.r[EAX], 99);
    memcpy(cpu.r, saved, 32); cpu.eip = r32(cpu.r[ESP]); cpu.r[ESP] += 4;
    EQ(run(), 2); EQ(cpu.r[EAX], 10);

    a = {}; a(0x40, 0xEB, 0xFD); a.put(C + 0x2000);
    static Cpu c2; prep(); cpu_init(&c2); cpu.eip = c2.eip = C + 0x2000; c2.r[EAX] = 1000000;
    for (int i = 0; i < 5; i++) { cpu_run(&cpu, 1000); cpu_run(&c2, 1000); }
    CHECK(cpu.r[EAX] > 1000 && cpu.r[EAX] < 10000); CHECK(c2.r[EAX] > 1001000 && c2.r[EAX] < 1010000);
}

static void t_io() {
    // PIT channel 2 calibration as done by Bugs Bunny.
    Asm a;
    a(0xB0, 0xB8, 0xE6, 0x43, 0xE4, 0x61, 0x0C, 1, 0xE6, 0x61, 0x30, 0xC0, 0xE6, 0x42, 0xE6, 0x42);
    a(0xE4, 0x61, 0x88, 0xC3);                       // bl = port 61 while counting
    a(0xE4, 0x42, 0x88, 0xC4, 0xE4, 0x42, 0x86, 0xE0, 0x66, 0xF7, 0xD8);
    exec(a);
    u32 t = cpu.r[EAX] & 0xFFFF;
    CHECK(t > 0 && t < 30000);
    EQ(cpu.r[EBX] & 0x21, 0x21);
    // one-shot expires
    a = {}; a(0xB0, 0xB0, 0xE6, 0x43, 0xB0, 100, 0xE6, 0x42, 0xB0, 0, 0xE6, 0x42, 0xE4, 0x61, 0xA8, 0x20, 0x74, 0xFA);
    exec(a); EQ(cpu.r[EAX] & 0x20, 0x20);
    // latched channel 0 moves
    a = {}; a(0xB0, 0, 0xE6, 0x43, 0xE4, 0x40, 0x88, 0xC3, 0xE4, 0x40, 0x88, 0xC7);
    a(0xB0, 0, 0xE6, 0x43, 0xE4, 0x40, 0x88, 0xC4, 0xE4, 0x40, 0x86, 0xE0);
    exec(a); CHECK((cpu.r[EAX] & 0xFFFF) != (cpu.r[EBX] & 0xFFFF));
    // unknown ports
    a = {}; a(0xBA).d32(0x300)(0xB8).d32(0x11223344)(0xEE, 0xEC, 0x89, 0xC3, 0x66, 0xED, 0x89, 0xC1, 0xED, 0xE7, 0x80, 0xE5, 0x80);
    exec(a); EQ(cpu.r[EBX], 0x112233FF); EQ(cpu.r[ECX], 0x1122FFFF); EQ(cpu.r[EAX], 0xFFFFFFFF);
    // ins/outs
    memset(MEM + D, 0, 16);
    a = {}; a(0xBA).d32(0x3C9)(0xBE).d32(D)(0xBF).d32(D + 8)(0xB9).d32(4)(0xF3, 0x6E)(0xB9).d32(2)(0xF3, 0x6D);
    exec(a); EQ(cpu.r[ESI], D + 4); EQ(cpu.r[EDI], D + 16); EQ(cpu.r[ECX], 0); EQ(r32(D + 12), 0xFFFFFFFF);
    // VGA retrace wait
    a = {}; a(0xBA).d32(0x3DA)(0xEC, 0xA8, 8, 0x75, 0xFB, 0xEC, 0xA8, 8, 0x74, 0xFB); exec(a);
    // CMOS seconds
    a = {}; a(0x30, 0xC0, 0xE6, 0x70, 0xE4, 0x71); exec(a); CHECK(cpu.r[EAX] <= 0x60);
    // cli/sti, prefetch
    a = {}; a(0xFA, 0x9C, 0x5B, 0xFB, 0x9C, 0x59, 0x0F, 0x0D, 0x08, 0x0F, 0x18, 0x08);
    exec(a); EQ(cpu.r[EBX] & 0x200, 0); EQ(cpu.r[ECX] & 0x200, 0x200);
}

static u32 x_code, x_addr, x_eip, x_info, x_n;
static bool x_ret;
static bool x_hook(Cpu* c, u32 code, u32 addr) {
    x_code = code; x_addr = addr; x_eip = c->eip; x_info = cpu_exception_info; x_n++;
    if (!x_ret) return false;
    Cpu keep = *c;  // nested execution from inside the hook
    c->eip = C + 0x800; c->r[ESP] -= 256; cpu_run(c, 1000); *c = keep;
    c->eip = C + 0x400; c->r[ESI] = 0x77;
    return true;
}
static void t_exc() {
    struct { std::vector<u8> op; u32 code, info, res; } t[] = {
        {{0xF7, 0xF1}, CPU_EXC_INT_DIVIDE_BY_ZERO, 0, 0},
        {{0xF7, 0xF9}, CPU_EXC_INT_DIVIDE_BY_ZERO, 0, 0},
        {{0xF6, 0xF1}, CPU_EXC_INT_DIVIDE_BY_ZERO, 0, 0},
        {{0x66, 0xF7, 0xF9}, CPU_EXC_INT_DIVIDE_BY_ZERO, 0, 0},
        {{0xBA, 9, 0, 0, 0, 0xF7, 0xF7}, CPU_EXC_INT_DIVIDE_BY_ZERO, 0, 0},
        {{0xCC}, CPU_EXC_BREAKPOINT, 3, 0},
        {{0xCD, 0x21}, CPU_EXC_ACCESS_VIOLATION, 0x21, 0},
        {{0xCE}, CPU_EXC_INT_OVERFLOW, 4, 1},
        {{0x0F, 0x0B}, CPU_EXC_ILLEGAL_INSN, 0, 0},
        {{0x0F, 0x58, 0xC1}, CPU_EXC_ILLEGAL_INSN, 0, 0},
    };
    Asm h; h(0x0F, 0x90, 0xC3); h(0xDD, 0x1D).d32(D); fin(h, C + 0x400); h.put(C + 0x400);
    Asm n; n(0x60, 0x61, 0x31, 0xC0); fin(n, C + 0x800); n.put(C + 0x800);
    for (auto& k : t) {
        Asm a; a(0x31, 0xC9, 0xBF).d32(1)(0xD9, 0xE8)(0xB8).d32(0x7FFFFFFF)(0x83, 0xC0, 1);  // sets OF
        u32 at = C + a.b.size() + (k.op.size() > 5 ? 5 : 0);
        for (u8 b : k.op) a.d8(b);
        a(0x31, 0xC0); fin(a, C); a.put(C);
        wr<double>(D, 0);
        cpu_exception_hook = x_hook; x_ret = true; x_n = 0;
        prep(); EQ(run(), 2);
        EQ(x_n, 1); EQ(x_code, k.code); EQ(x_addr, at); EQ(x_eip, at + k.res); EQ(x_info, k.info);
        EQ(cpu.r[ESI], 0x77); EQ(cpu.r[EBX], 1); CHECK(rd<double>(D) == 1.0);
        for (int i = 0; i < 2; i++) {
            x_ret = false; if (i) cpu_exception_hook = nullptr;
            bool died = false; g_expect_fatal = true; prep();
            try { run(); } catch (FatalErr&) { died = true; }
            g_expect_fatal = false; CHECK(died);
        }
    }
    cpu_exception_hook = nullptr;
    cpu_global_init(!strcmp(cpu_backend(), "jit-arm64"));
}

static void t_str_mmx() {
    for (int w = 0; w < 3; w++) for (u32 n : {0u, 1u, 3u, 8u, 13u, 100u, 5000u, 70000u}) {
        u32 sz = 1 << w, B = 0x1000000;
        memset(MEM + B, 0xEE, n * sz + 64);
        auto op = [&](Asm& a, int o) { a(0xF3); if (w == 1) a(0x66); a(o + (w != 0)); };
        Asm a; a(0xB8).d32(0x12345678)(0xBF).d32(B + 3)(0xB9).d32(n)(0xF9); op(a, 0xAA);
        a(0xBE).d32(B + 3)(0xBF).d32(B + 0x80000)(0xB9).d32(n); op(a, 0xA4); a(0x0F, 0x92, 0xC3);
        exec(a);
        EQ(cpu.r[ECX], 0); EQ(cpu.r[EDI], B + 0x80000 + n * sz); EQ(cpu.r[ESI], B + 3 + n * sz); EQ(cpu.r[EBX], 1);
        bool ok = r8(B + 2) == 0xEE && r8(B + 3 + n * sz) == 0xEE;
        for (u32 i = 0; i < n * sz; i++) if (r8(B + 3 + i) != (u8)(0x12345678 >> (8 * (i % sz)))) ok = false;
        CHECK(ok); CHECK(!memcmp(MEM + B + 3, MEM + B + 0x80000, n * sz));
    }
    // overlapping forward copy and backward copy
    for (int i = 0; i < 64; i++) w8(D + i, i);
    Asm a; a(0xBE).d32(D)(0xBF).d32(D + 1)(0xB9).d32(20)(0xF3, 0xA4);
    a(0xFD, 0xBE).d32(D + 40)(0xBF).d32(D + 60)(0xB9).d32(5)(0xF3, 0xA4, 0xA4, 0xAC, 0xFC);
    exec(a);
    EQ(r8(D + 20), 0); EQ(r8(D + 56), 36); EQ(r8(D + 55), 35); EQ(cpu.r[EAX], 34);

    // MMX mixed with x87, fallbacks, branches and SMC.
    a = {}; a(0xD9, 0xE8, 0xB8).d32(0x00030004)(0x0F, 0x6E, 0xC0, 0x0F, 0x62, 0xC0, 0x0F, 0xFD, 0xC0);
    a(0x60, 0x61, 0x0F, 0xFD, 0xC0, 0xEB, 0, 0x0F, 0x7E, 0xC3, 0x0F, 0x77, 0xD9, 0xE8, 0xDB, 0x1D).d32(D);
    a(0x0F, 0x6E, 0xCB, 0x0F, 0x7F, 0x0D).d32(C + 0x200);  // store near code
    a(0x0F, 0x7E, 0xCA);
    fin(a, C); a.b.resize(0x200, 0x90); a(0xC3);
    a.put(C); prep(); cpu.eip = C + 0x200; w32(S, TRAP_BASE); run();
    prep(); EQ(run(), 2);
    EQ(cpu.r[EBX], 0x000C0010); EQ(cpu.r[EDX], 0x000C0010); EQ(r32(D), 1); EQ(r32(C + 0x200), 0x000C0010);
}

// Random 32-bit-only code (stack, calls, inc/dec) compared across backends.
static u32 rs = 1;
static u32 rnd() { rs = rs * 1664525 + 1013904223; return rs >> 8; }
struct Snap { u32 r[8]; u32 f; u8 m[512]; };
static void gen_prog(Asm& a, u32 seed) {
    rs = seed;
    auto R = [] { u32 r = rnd() % 7; return r >= 4 ? r + 1 : r; };
    for (int i = 0; i < 8; i++) if (i != 4) a(0xB8 + i).d32(rnd() * 2654435761u);
    int depth = 0;
    for (int i = 0; i < 60; i++) {
        u32 r = R(), s = R();
        switch (rnd() % 16) {
        case 0: a(0x40 + r); break;
        case 1: a(0x48 + r); break;
        case 2: if (depth < 20) { a(0x50 + r); depth++; } break;
        case 3: if (depth) { a(0x58 + r); depth--; } break;
        case 4: if (depth < 20) { a(0x6A, rnd()); depth++; } break;
        case 5: if (depth) a(0x8B, 0x44 | r << 3, 0x24, 4 * (rnd() % depth)); break;
        case 6: if (depth) a(0x01 + 8 * (rnd() % 8), 0x44 | r << 3, 0x24, 4 * (rnd() % depth)); break;
        case 7: a(0x01 + 8 * (rnd() % 8), 0xC0 | s << 3 | r); break;
        case 8: a(0x70 + rnd() % 16, 2, 0x11, 0xC0 | s << 3 | r); break;
        case 9: a(0xE8).d32(2)(0xEB, 4, 0x40 + r, 0x19, 0xC0 | s << 3 | r, 0xC3); break;
        case 10: a(0x60, 0x31, 0xC0 | r << 3 | r, 0x61); break;
        case 11: a(0x9C, 0x58 + r); break;
        case 12: a(0xD3, 0xC0 | (rnd() % 8) << 3 | r); break;
        case 13: a(0x0F, 0xA5, 0xC0 | s << 3 | r); break;
        case 14: if (depth < 20 && depth) { a(0xFF, 0x34, 0x24); depth++; } break;
        case 15: a(0xF7, 0xE0 | (4 + rnd() % 2) << 3 | r); break;
        }
    }
    a(0x9C, 0x8F, 0x05).d32(D);
    a(0xBC).d32(S);
}
static void snap(Snap& s) { memcpy(s.r, cpu.r, 32); s.f = r32(D); memcpy(s.m, MEM + S - 512, 512); }

int main() {
    mem_init();
    const int N = 500;
    std::vector<Snap> ref(N);
    setenv("W98_CPU", "ref", 1);
    for (int mode = 0; mode < 3; mode++) {
        if (mode) unsetenv("W98_CPU");
        cpu_global_init(mode == 2);
        int f0 = fails, c0 = checks;
        t_stack(); t_bcd(); t_sys(); t_fpu(); t_smc(); t_sched(); t_io(); t_exc(); t_str_mmx();
        for (int i = 0; i < N; i++) {
            Asm a; gen_prog(a, i * 7919 + 1);
            memset(MEM + S - 512, 0, 512);
            fin(a, C); a.put(C); prep(); run(i & 1 ? 37 : 100000);
            Snap s; snap(s);
            if (!mode) ref[i] = s;
            else CHECK(!memcmp(&s, &ref[i], sizeof s));
        }
        printf("unit %-16s: %d checks, %d failed\n", cpu_backend(), checks - c0, fails - f0);
    }
    return fails ? 1 : 0;
}
