// Microbenchmarks reporting guest MIPS for each backend.
#include "harness.h"
#include <time.h>

static double now() { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1e9; }
constexpr u32 CODE = 0x400000, DATA = 0x1000000, STK = 0x2000000;

struct B : Asm {
    size_t here() { return b.size(); }
    void jcc(int cc, size_t t) { u32 r = (u32)(t - (b.size() + 6)); (*this)(0x0F, 0x80 + cc).d32(r); }
    void jmp(size_t t) { u32 r = (u32)(t - (b.size() + 5)); (*this)(0xE9).d32(r); }
    void call(size_t t) { u32 r = (u32)(t - (b.size() + 5)); (*this)(0xE8).d32(r); }
    void done() { u32 r = TRAP_BASE - (u32)(CODE + b.size() + 5); (*this)(0xE9).d32(r); }
};

// Integer ALU loop.
static B k_alu(u32 n) {
    B a; a(0xB9).d32(n); a(0xB8).d32(12345); a(0x31, 0xD2); a(0xBB).d32(7);
    size_t l = a.here();
    a(0x69, 0xC0).d32(1103515245);  // imul eax,eax,K
    a(0x05).d32(12345);             // add eax,K
    a(0x89, 0xC6);                  // mov esi,eax
    a(0xC1, 0xEE, 7);               // shr esi,7
    a(0x01, 0xF2);                  // add edx,esi
    a(0x31, 0xD3);                  // xor ebx,edx
    a(0x8D, 0x7C, 0x1A, 0x10);      // lea edi,[edx+ebx+16]
    a(0x29, 0xFA);                  // sub edx,edi
    a(0x49);                        // dec ecx
    a.jcc(5, l); a.done(); return a;
}
// Memory copy/transform with byte and word accesses and branches.
static B k_mem(u32 n) {
    B a; a(0xB9).d32(n); a(0x31, 0xC0); a(0x31, 0xDB);
    size_t l = a.here();
    a(0x89, 0xCE); a(0x81, 0xE6).d32(0xFFF);          // esi = ecx & 0xfff
    a(0x8B, 0x14, 0xB5).d32(DATA);                     // mov edx,[esi*4+DATA]
    a(0x01, 0xD0);                                     // add eax,edx
    a(0xF6, 0xC2, 0x01);                               // test dl,1
    a(0x74, 0x03, 0x83, 0xC3, 0x05);                   // jz +3; add ebx,5
    a(0x89, 0x04, 0xB5).d32(DATA);                     // mov [esi*4+DATA],eax
    a(0x0F, 0xB6, 0xBE).d32(DATA + 0x8000);            // movzx edi,byte [esi+..]
    a(0x01, 0xFB);
    a(0x88, 0x9E).d32(DATA + 0x8000);                  // mov [esi+..],bl
    a(0x66, 0x01, 0x1C, 0x75).d32(DATA + 0xA000);      // add [esi*2+..],bx
    a(0x49); a.jcc(5, l); a.done(); return a;
}
// Calls, stack frames.
static B k_call(u32 n) {
    B a; a(0xB9).d32(n); a(0x31, 0xDB);
    size_t l = a.here();
    a(0x51, 0x53);                                     // push ecx; push ebx
    size_t cs = a.here(); a.call(0);
    a(0x83, 0xC4, 8); a(0x01, 0xC3); a(0x49); a.jcc(5, l); a.done();
    u32 rel = (u32)(a.here() - (cs + 5)); memcpy(&a.b[cs + 1], &rel, 4);
    a(0x55, 0x89, 0xE5, 0x56);                         // push ebp; mov ebp,esp; push esi
    a(0x8B, 0x45, 8, 0x8B, 0x75, 12);                  // mov eax,[ebp+8]; mov esi,[ebp+12]
    a(0x39, 0xF0, 0x7C, 0x04, 0x29, 0xF0, 0xEB, 0x02, 0x01, 0xF0);
    a(0x5E, 0x5D, 0xC3);
    return a;
}
// x87 vector math.
static B k_fpu(u32 n) {
    B a; a(0xB9).d32(n); a(0xBE).d32(DATA + 0x10000);
    size_t l = a.here();
    a(0xD9, 0x06);            // fld [esi]
    a(0xD8, 0x4E, 12);        // fmul [esi+12]
    a(0xD9, 0x46, 4);         // fld [esi+4]
    a(0xD8, 0x4E, 16);        // fmul [esi+16]
    a(0xDE, 0xC1);            // faddp
    a(0xD9, 0x46, 8);
    a(0xD8, 0x4E, 20);
    a(0xDE, 0xC1);
    a(0xD9, 0xC0);            // fld st0
    a(0xD8, 0xC9);            // fmul st1
    a(0xD9, 0x5E, 24);        // fstp [esi+24]
    a(0xD8, 0x56, 28);        // fcom [esi+28]
    a(0xDF, 0xE0, 0xF6, 0xC4, 0x41);  // fnstsw; test ah,0x41
    a(0x75, 0x02, 0xD9, 0xE0);        // jnz; fchs
    a(0xD9, 0x5E, 32);
    a(0x49); a.jcc(5, l); a.done(); return a;
}

// MMX blend loop.
static B k_mmx(u32 n) {
    B a; a(0xB9).d32(n); a(0xBE).d32(DATA); a(0x0F, 0xEF, 0xFF);
    a(0x0F, 0x6F, 0x76, 0x40);
    size_t l = a.here();
    a(0x89, 0xC8, 0x25).d32(0xFF);
    a(0x0F, 0x6F, 0x04, 0xC6);        // movq mm0,[esi+eax*8]
    a(0x0F, 0x6F, 0xC8);              // movq mm1,mm0
    a(0x0F, 0x60, 0xC7);              // punpcklbw
    a(0x0F, 0x68, 0xCF);              // punpckhbw
    a(0x0F, 0xD5, 0xC6);              // pmullw
    a(0x0F, 0x71, 0xD0, 4);           // psrlw
    a(0x0F, 0xFD, 0xC1);              // paddw
    a(0x0F, 0x67, 0xC1);              // packuswb
    a(0x0F, 0xDC, 0xC6);              // paddusb
    a(0x0F, 0x7F, 0x84, 0xC6).d32(0x1000);
    a(0x49); a.jcc(5, l); a(0x0F, 0x77); a.done(); return a;
}
// Short rep movs/stos.
static B k_str(u32 n) {
    B a; a(0xBB).d32(n / 4 + 1);
    size_t l = a.here();
    a(0xBE).d32(DATA)(0xBF).d32(DATA + 0x4000)(0xB9).d32(16)(0xF3, 0xA5);
    a(0xB9).d32(16)(0xF3, 0xAB)(0xA5, 0xA5, 0xAA);
    a(0x4B); a.jcc(5, l); a.done(); return a;
}

static double run(B& k, u64* ic) {
    static Cpu c;
    for (u32 i = 0; i < 0x10000; i += 4) w32(DATA + i, i * 2654435761u);
    float f[10] = {1.5f, -2.25f, 3.0f, 0.5f, 0.25f, 2.0f, 0, 1.0f, 0, 0};
    memcpy(MEM + DATA + 0x10000, f, sizeof f);
    k.put(CODE);
    cpu_init(&c); c.eip = CODE; c.r[ESP] = STK;
    u64 i0 = cpu_icount(); double t = now();
    while (cpu_run(&c, 400000) == CPU_BUDGET) {}
    t = now() - t;
    *ic = cpu_icount() - i0;
    return *ic / t / 1e6;
}

int main(int argc, char** argv) {
    mem_init();
    double scale = argc > 1 ? atof(argv[1]) : 1;
    struct K { const char* n; B (*f)(u32); } ks[] = {{"alu", k_alu}, {"mem", k_mem}, {"call", k_call}, {"fpu", k_fpu}, {"mmx", k_mmx}, {"str", k_str}};
    printf("%-6s %14s %14s\n", "kernel", "interp MIPS", "jit MIPS");
    double res[6][2];
    for (int j = 0; j < 2; j++) {
        cpu_global_init(j);
        for (int i = 0; i < 6; i++) {
            u64 ic;
            B w = ks[i].f(1000); run(w, &ic);
            B k = ks[i].f((u32)((j ? 40000000 : 5000000) * scale));
            res[i][j] = run(k, &ic);
        }
    }
    for (int i = 0; i < 6; i++) printf("%-6s %14.0f %14.0f\n", ks[i].n, res[i][0], res[i][1]);
}
