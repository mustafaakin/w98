// Differential fuzzer: the same instructions on the DOS CPU (16-bit and 32-bit code
// segments) and on the flat 32-bit reference interpreter.
#include "harness.h"
using namespace dos;

static u64 rs = 0x9E3779B97F4A7C15ull;
static u32 rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (u32)(rs >> 16); }
static u32 rn(u32 n) { return rnd() % n; }
static u32 val() {
    static const u32 sp[] = {0, 1, 2, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFFu};
    switch (rn(5)) {
    case 0: return sp[rn(14)];
    case 1: return rn(256);
    case 2: return (u32)-(int)rn(100);
    default: return rnd();
    }
}
constexpr u32 CODE = 0x400000, DATA = 0x500000, WIN = 0x1000, DSZ = 0x400;

// Emits one instruction stream for a given mode.
struct E {
    Asm a; bool flat, big;
    void sz(int b) { if (b != 8 && ((b == 32) != big)) a(0x66); }
    void op(u32 o) { if (o >= 0x100) a(0x0F); a.d8(o); }
    void imm(int b, u32 v) { if (b == 8) a.d8(v); else if (b == 16) a.d16(v); else a.d32(v); }
    void rr(int g, int m) { a(0xC0 | g << 3 | m); }
    // Memory operand at offset `o` in the window; form selects the addressing used in 16-bit mode.
    void mem(int g, u32 o, int form) {
        u32 t = WIN + o;
        if (flat) { a(g << 3 | 5).d32(DATA + t); return; }
        if (big) { a(g << 3 | 5).d32(t); return; }
        switch (form) {
        case 0: a(g << 3 | 6).d16(t); break;
        case 1: a(0x80 | g << 3 | 7).d16(t - 0x100); break;          // [bx+d16]
        case 2: a(0x80 | g << 3 | 6).d16(t - 0x200); break;          // [bp+d16]
        case 3: a(0x80 | g << 3 | 0).d16(t - 0x130); break;          // [bx+si+d16]
        case 4: a(0x80 | g << 3 | 3).d16(t - 0x240); break;          // [bp+di+d16]
        case 5: a(0x80 | g << 3 | 4).d16(t - 0x30); break;           // [si+d16]
        default: a(0x80 | g << 3 | 5).d16(t - 0x40); break;          // [di+d16]
        }
    }
    void asz32() { if (!big) a(0x67); }
};

struct Ins { int k, b, o, g, m, form; bool mem; u32 off, imm; };

static void emit(E& e, const Ins& i) {
    int b = i.b, w = b != 8;
    auto rm = [&](int g) { if (i.mem) e.mem(g, i.off, i.form); else e.rr(g, i.m); };
    switch (i.k) {
    case 0: e.sz(b); e.op(i.o << 3 | w); rm(i.g); break;
    case 1: e.sz(b); e.op(i.o << 3 | 2 | w); rm(i.g); break;
    case 2: e.sz(b); e.op(i.o << 3 | 4 | w); e.imm(b, i.imm); break;
    case 3: e.sz(b); e.op(0x80 | w); rm(i.o); e.imm(b, i.imm); break;
    case 4: if (w) { e.sz(b); e.op(0x83); rm(i.o); e.a.d8(i.imm); } break;
    case 5: e.sz(b); e.op(0x84 | w); rm(i.g); break;
    case 6: e.sz(b); e.op(0x88 | w | (i.o & 2)); rm(i.g); break;
    case 7: e.sz(b); e.op(0xC6 | w); rm(0); e.imm(b, i.imm); break;
    case 8: e.sz(b); e.op(0xFE | w); rm(i.o & 1); break;
    case 9: e.sz(b); e.op(0xF6 | w); rm(2 + (i.o & 1)); break;
    case 10: e.sz(b); e.op(0xF6 | w); rm(4 + (i.o & 1)); break;
    case 11: e.sz(b); e.op(0xC0 | w); rm(i.o); e.a.d8(i.imm & 31); break;
    case 12: e.sz(b); e.op(0xD0 | w | (i.imm & 2)); rm(i.o); break;
    case 13: e.sz(b); e.op(0x86 | w); rm(i.g); break;
    case 14: { int v = w ? b : 16; e.sz(v); e.op((i.o & 1 ? 0x1BE : 0x1B6) + (v == 32 && (i.o & 2))); rm(i.g); break; }
    case 15: { int v = w ? b : 16; e.sz(v); e.op(0x1AF); rm(i.g); break; }
    case 16: { int v = w ? b : 16; e.sz(v); e.op(0x6B); rm(i.g); e.a.d8(i.imm); break; }
    case 17: { int v = w ? b : 16; e.sz(v); e.op(i.o & 1 ? 0x1AC : 0x1A4); rm(i.g); e.a.d8(i.imm & (v - 1)); break; }
    case 18: { int v = w ? b : 16; e.sz(v); e.op(0x1BA); rm(4 + (i.o & 3)); e.a.d8(i.imm); break; }
    case 19: { int v = w ? b : 16; e.sz(v); e.op(0x1BC + (i.o & 1)); rm(i.g); break; }
    case 20: e.op(0x190 + (i.imm & 15)); rm(0); break;
    case 21: { int v = w ? b : 16; e.sz(v); e.op(0x40 + (i.o & 1) * 8 + i.m); break; }
    case 22: { int v = w ? b : 16; e.sz(v); e.op(0x98 + (i.o & 1)); break; }
    case 23: { static const u8 t[] = {0x9E, 0x9F, 0xF5, 0xF8, 0xF9, 0x27, 0x2F, 0x37}; e.op(t[i.o]); break; }
    case 24: { int v = w ? b : 32; e.sz(v); e.op(0xB8 + i.m); e.imm(v, i.imm); break; }
    case 25: e.sz(b); e.op((i.o & 1 ? 0x1C0 : 0x1B0) + w); rm(i.g); break;
    case 26: {  // jcc over an inc
        e.op(0x70 + (i.imm & 15)); e.a(1, 0x40 + i.g); if (e.big) { e.a.b[e.a.b.size() - 2] = 2; e.a.b.insert(e.a.b.end() - 1, 0x66); }
        break;
    }
    case 27: { int v = w ? b : 16; e.sz(v); e.op(0x50 + i.g); e.sz(v); e.op(0x58 + i.m); break; }
    case 30: { int v = w ? b : 32; e.sz(v); e.op(0xF7); rm(2 + (i.o & 1)); break; }
    case 31: e.sz(32); e.op(0x1BA); rm(4 + (i.o & 3)); e.a.d8(i.imm); break;
    case 28: {  // div with safe operands
        int v = w ? b : 16;
        if (i.o & 1) { e.sz(v); e.op(0x99); } else { e.sz(v); e.op(0x31); e.rr(EDX, EDX); }
        e.sz(v); e.op(0xB9); e.imm(v, (i.imm & 0x7FFF) | 1);
        e.sz(v); e.op(0xF7); e.rr(6 + (i.o & 1), ECX); break;
    }
    case 29: { int v = w ? b : 16; e.sz(v); e.op(0x140 + (i.imm & 15)); rm(i.g); break; }
    }
}

int main(int argc, char** argv) {
    int N = argc > 1 ? atoi(argv[1]) : 20000;
    if (argc > 2) rs ^= strtoull(argv[2], 0, 0) * 0x2545F4914F6CDD1Dull;
    mem_init();
    setenv("W98_CPU", "ref", 1); cpu_global_init(false);
    cpu_reset(); C.cr0 |= 1;
    static Cpu ref;
    int fails = 0;
    u8 init[DSZ], want[DSZ];
    for (int n = 0; n < N; n++) {
        u32 r[8]; for (auto& x : r) x = val();
        r[ESP] = 0x8000;
        u32 fl = rnd() & 0x8D5;
        for (auto& x : init) x = rnd();
        bool memmode = n & 1;
        if (memmode) { r[EBX] = 0x100; r[EBP] = 0x200; r[ESI] = 0x30; r[EDI] = 0x40; }
        auto pick = [&](int b) { static const int p[] = {0, 1, 2}; if (!memmode) { int x; do x = rn(8); while (b != 8 && x == 4); return x; } return b == 8 ? (int[]){0, 1, 2, 4, 5, 6}[rn(6)] : p[rn(3)]; };
        std::vector<Ins> prog(1 + rn(12));
        for (auto& i : prog) {
            i.k = rn(32); i.b = (int[]){8, 16, 16, 32}[rn(4)]; i.o = rn(8);
            i.g = pick(i.k == 14 || i.k >= 15 ? 16 : i.b); i.m = pick(i.b);
            if (i.k == 21 || i.k == 24 || i.k == 27 || i.k == 14 || (i.k >= 15 && i.k <= 19) || i.k == 29 || i.k >= 30) { i.g = pick(16); i.m = pick(16); }
            i.mem = memmode && rn(3); i.form = rn(7); i.off = rn(DSZ - 8); i.imm = val();
        }
        // reference
        E f{{}, true, true};
        for (auto& i : prog) emit(f, i);
        u32 end = CODE + f.a.here() + 5; f.a(0xE9).d32(TRAP_BASE - end); memcpy(MEM + CODE, f.a.b.data(), f.a.here());
        memcpy(MEM + DATA + WIN, init, DSZ);
        cpu_init(&ref); memcpy(ref.r, r, 32); ref.r[ESP] += DATA; ref.eip = CODE; x86::P(&ref)->flags = fl | 0x202;
        cpu_run(&ref, 1000);
        ref.r[ESP] -= DATA;
        memcpy(want, MEM + DATA + WIN, DSZ);
        for (int big = 0; big < 3; big++) {
            E g{{}, false, big != 0};
            for (auto& i : prog) emit(g, i);
            g.a.cb(); g.a.put(CODE);
            memcpy(RAM + DATA + WIN, init, DSZ);
            memcpy(C.r, r, 32); C.fl = fl | 0x202; C.eip = 0;
            for (int k = 0; k < 6; k++) C.s[k] = DSeg{0x10, DATA, 0xFFFF, 0x93, false};
            C.s[CS] = DSeg{8, CODE, 0xFFFF, 0x9B, big != 0};
            u32 endip = g.a.here();
            if (big == 2) {  // flat segments: predecoded path
                E h{{}, true, true};
                for (auto& i : prog) emit(h, i);
                h.a.cb(); h.a.put(CODE);
                for (int k = 0; k < 6; k++) C.s[k] = DSeg{0x10, 0, ~0u, 0x93, true};
                C.s[CS] = DSeg{8, 0, ~0u, 0x9B, true};
                C.r[ESP] += DATA; C.eip = CODE; endip += CODE;
            }
            cpu_exec(1000);
            if (big == 2) C.r[ESP] -= DATA;
            bool ok = C.eip == endip && !memcmp(C.r, ref.r, 32) && !((C.fl ^ x86::P(&ref)->flags) & 0x8D5) && !memcmp(want, RAM + DATA + WIN, DSZ);
            if (!ok && fails++ < 10) {
                printf("FAIL case %d big=%d:", n, big);
                for (u8 x : g.a.b) printf(" %02x", x);
                printf("\n  flags %x want %x\n", C.fl, x86::P(&ref)->flags);
                for (int k = 0; k < 8; k++) if (C.r[k] != ref.r[k]) printf("  r%d %x want %x (in %x)\n", k, C.r[k], ref.r[k], r[k]);
            }
        }
    }
    printf("fuzz: %d cases x3 modes, %d failed\n", N, fails);
    return fails != 0;
}
