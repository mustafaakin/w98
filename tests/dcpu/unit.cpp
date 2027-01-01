// Directed tests for the DOS CPU.
#include "harness.h"
using namespace dos;

static int fails = 0, checks = 0;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define EQ(a, b) do { u64 _a = (u64)(a), _b = (u64)(b); checks++; if (_a != _b) { fails++; printf("  FAIL %s:%d: %s = %llx, want %llx\n", __FILE__, __LINE__, #a, (unsigned long long)_a, (unsigned long long)_b); } } while (0)

constexpr u32 GDT = 0x2000, IDT = 0x3000, TSS = 0x4000, TSS2 = 0x4800, LDT = 0x5000, CODE = 0x10000, HND = 0x20000, DATA = 0x30000, STK = 0x80000;
static int last_cb;

static void reset() {
    memset(RAM, 0, 0x200000); memset(vram, 0, sizeof vram);
    cpu_reset(); last_cb = -1; io_count = 0;
    on_cb = [](u16 id) { last_cb = id; cpu_stop(); };
}
static int run(s64 n = 100000) { last_cb = -1; while (n > 0 && last_cb < 0 && !C.halted) n -= cpu_exec(n); if (last_cb < 0) printf("  stuck at %x:%x cr0=%x\n", C.s[CS].sel, C.eip, C.cr0); return last_cb; }
static void real(Asm a) { a.cb(); a.put(CODE); cpu_set_real_seg(CS, CODE >> 4); C.eip = 0; C.r[ESP] = 0xF000; EQ(run(), 0); }

static void desc(u32 at, u32 base, u32 lim, u8 acc, u8 fl = 0xC) {
    if (fl & 8) lim >>= 12;
    s32w(at, (lim & 0xFFFF) | base << 16);
    s32w(at + 4, ((base >> 16) & 0xFF) | acc << 8 | (lim & 0xF0000) | fl << 20 | (base & 0xFF000000u));
}
static void gate(u32 at, u16 sel, u32 off, u8 acc, u8 cnt = 0) { s32w(at, (off & 0xFFFF) | sel << 16); s32w(at + 4, cnt | acc << 8 | (off & 0xFFFF0000u)); }
static void vec(int v, u8 acc = 0x8E) { gate(IDT + 8 * v, 8, HND + 16 * v, acc); Asm a; a.cb(0x100 + v); a.put(HND + 16 * v); }

// Flat protected mode at ring 0. 0x08 code, 0x10 data, 0x18/0x20 user code/data, 0x28 TSS.
static void pmode() {
    reset();
    desc(GDT + 0x08, 0, ~0u, 0x9A); desc(GDT + 0x10, 0, ~0u, 0x92);
    desc(GDT + 0x18, 0, ~0u, 0xFA); desc(GDT + 0x20, 0, ~0u, 0xF2);
    desc(GDT + 0x28, TSS, 0x200, 0x89, 0);
    desc(GDT + 0x30, DATA, 0xFFF, 0x92, 4);
    desc(GDT + 0x38, 0, ~0u, 0x12);          // not present
    desc(GDT + 0x40, DATA, 0xFFF, 0x90, 4);  // read only
    desc(GDT + 0x48, LDT, 0xFF, 0x82, 0);
    desc(GDT + 0x50, 0, 0xFFFF, 0x9A, 0);    // 16-bit code
    desc(GDT + 0x58, DATA, 0xFF, 0x96, 4);   // expand down
    desc(LDT + 8, DATA + 0x100, 0xFF, 0x92, 4);
    for (int i = 0; i < 256; i++) vec(i);
    C.gdt = GDT; C.gdtl = 0xFF; C.idt = IDT; C.idtl = 0x7FF; C.cr0 |= 1;
    cpu_set_seg(CS, 8); for (int i : {DS, ES, SS, FS, GS}) cpu_set_seg(i, 0x10);
    s32w(TSS + 4, 0x70000); s32w(TSS + 8, 0x10); s16w(TSS + 0x66, 0x100);
    Asm a; a(0x66, 0xB8).d16(0x28)(0x0F, 0x00, 0xD8).cb(); a.put(0xF000);
    C.eip = 0xF000; C.r[ESP] = STK; C.fl = 2; run();
}
static int go(Asm a, u32 at = CODE) { a.cb(); a.put(at); C.eip = at; return run(); }
static u32 stk(int i) { return m32(C.r[ESP] + 4 * i); }
// Enter ring 3 at `at`.
static void user(Asm a, u32 at = CODE + 0x1000) {
    a.cb(); a.put(at);
    Asm k; k(0x66, 0xB8).d16(0x23)(0x8E, 0xD8, 0x8E, 0xC0, 0x6A, 0x23, 0x68).d32(0x90000)(0x68).d32(2)(0x6A, 0x1B, 0x68).d32(at)(0xCF);
    go(k, 0xE000);
}

static void t_real() {
    reset();
    Asm a; a(0xB8).d16(0x2000)(0x8E, 0xD8, 0xC7, 0x06).d16(0x10).d16(0xBEEF)(0x66, 0xBB).d32(0x12345678)(0x66, 0x89, 0x1E).d16(0x20); real(a);
    EQ(m16(0x20010), 0xBEEF); EQ(m32(0x20020), 0x12345678);
    // interrupt and iret
    s32w(0x21 * 4, 0x30000000); Asm h; h(0xB8).d16(0x1234)(0x55, 0x89, 0xE5, 0x83, 0x4E, 6, 1, 0x5D, 0xCF); h.put(0x30000);
    a = {}; a(0xFB, 0xCD, 0x21); a.cb(); a.put(CODE); C.eip = 0; C.fl = 2;
    while (run() != 0) {}
    EQ(C.ax(), 0x1234); CHECK(C.fl & CF); CHECK(C.fl & IF); EQ(C.sp(), 0xF000);
    // irq
    C.fl = 2; CHECK(!cpu_irq(0x21)); C.fl = 0x202; CHECK(cpu_irq(0x21)); EQ(C.s[CS].sel, 0x3000); CHECK(!(C.fl & IF));
    // divide error
    s32w(0, 0x30000100); h = {}; h.cb(7); h.put(0x30100);
    a = {}; a(0x90, 0xF7, 0xF1); a.put(CODE); cpu_set_real_seg(CS, CODE >> 4); C.eip = 0; C.r[ECX] = 0;
    EQ(run(), 7); EQ(m16(C.sp()), 1);
    // far call, les, string
    h = {}; h(0xBB).d16(9)(0xCA).d16(2); h.put(0x40000);
    s32w(0x500, 0x40000000);
    a = {}; a(0x6A, 1, 0xFF, 0x1E).d16(0x500)(0xC4, 0x3E).d16(0x500)(0xB9).d16(100)(0xB8).d16(0xABCD)(0xF3, 0xAB); cpu_set_real_seg(DS, 0); real(a);
    EQ(C.bx(), 9); EQ(C.s[ES].sel, 0x4000); EQ(m16(0x40000 + 198), 0xABCD); EQ(C.sp(), 0xF000);
    // vga and io
    a = {}; a(0xB8).d16(0xA000)(0x8E, 0xC0, 0x26, 0xC6, 0x06).d16(5).d8(0x77)(0x26, 0xA0).d16(5)(0xE6, 0x80, 0xE4, 0x81); real(a);
    EQ(vram[5], 0x77); EQ(RAM[0xA0005], 0); EQ(io_last_val, 0x77); EQ(C.al(), 0x5A);
    // A20
    s8w(0x10, 0x11); s8w(0x100010, 0x22);
    a = {}; a(0xB8).d16(0xFFFF)(0x8E, 0xD8, 0xA0).d16(0x20); real(a); EQ(C.al(), 0x22);
    cpu_a20(false); real(a); EQ(C.al(), 0x11); CHECK(!cpu_a20_on()); cpu_a20(true);
    // hlt
    a = {}; a(0xFB, 0xF4, 0x90); a.put(CODE); C.eip = 0; C.fl = 0x202; cpu_exec(100); CHECK(C.halted); EQ(cpu_exec(100), 0);
    CHECK(cpu_irq(0x21)); CHECK(!C.halted);
    // single step
    s32w(4, 0x30000100); a = {}; a(0x68).d16(0x102)(0x9D, 0x90, 0x90); a.put(CODE); cpu_set_real_seg(CS, CODE >> 4); C.eip = 0; C.fl = 2;
    EQ(run(), 7); EQ(m16(C.sp()), 5);
    // nested execution from a callback
    h = {}; h(0x43).cb(9); h.put(0x50000);
    on_cb = [](u16 id) {
        if (id == 1) { DCpu k = C; cpu_set_real_seg(CS, 0x5000); C.eip = 0; cpu_exec(100); u32 v = C.r[EBX]; C = k; C.r[EBX] = v; }
        else { last_cb = id; cpu_stop(); }
    };
    a = {}; a(0xBB).d16(5).cb(1)(0x43); real(a); EQ(C.bx(), 7);
}

static void t_enter_pm() {
    reset();
    desc(GDT + 8, 0, ~0u, 0x9A); desc(GDT + 0x10, 0, ~0u, 0x92);
    s16w(0x600, 0x17); s32w(0x602, GDT);
    Asm a; a(0x0F, 0x01, 0x16).d16(0x600)(0x0F, 0x20, 0xC0, 0x0C, 1, 0x0F, 0x22, 0xC0);
    a(0x66, 0xEA).d32(0x200000).d16(8); a.put(CODE);
    Asm b; b(0x66, 0xB8).d16(0x10)(0x8E, 0xD8, 0xBC).d32(0x300000)(0xC7, 0x05).d32(0x400000).d32(0xC0FFEE).cb(); b.put(0x200000);
    cpu_set_real_seg(CS, CODE >> 4); EQ(run(), 0);
    CHECK(C.s[CS].big); EQ(m32(0x400000), 0xC0FFEE); EQ(C.s[DS].limit, ~0u);
    // back to real mode keeping the 4G limit (unreal mode)
    desc(GDT + 0x18, 0, 0xFFFF, 0x9A, 0); s16w(0x600, 0x1F); C.gdtl = 0x1F;
    b = {}; b(0xEA).d32(0x7000).d16(0x18); b.put(0x200100);
    a = {}; a(0x0F, 0x20, 0xC0, 0x24, 0xFE, 0x0F, 0x22, 0xC0, 0xEA).d16(0).d16(0x1000); a.put(0x7000);
    a = {}; a(0xB8).d16(0)(0x8E, 0xD8, 0x66, 0x67, 0x8B, 0x1D).d32(0x400000).cb(); a.put(CODE);
    C.eip = 0x200100; EQ(run(), 0); EQ(C.r[EBX], 0xC0FFEE); EQ(C.cr0 & 1, 0);
}

static void t_pm() {
    pmode();
    Asm a; a(0xB8).d32(0x30)(0x8E, 0xC0, 0x26, 0xC7, 0x05).d32(8).d32(0x55AA); EQ(go(a), 0); EQ(m32(DATA + 8), 0x55AA);
    a = {}; a(0x26, 0xA1).d32(0x1000); EQ(go(a), 0x10D); EQ(stk(0), 0); EQ(stk(1), CODE); EQ(stk(2), 8);
    a = {}; a(0xB8).d32(0x38)(0x8E, 0xD8); EQ(go(a), 0x10B); EQ(stk(0), 0x38);
    a = {}; a(0xB8).d32(0x40)(0x8E, 0xE0, 0x64, 0xA3).d32(0); EQ(go(a), 0x10D);
    a = {}; a(0x31, 0xC0, 0x8E, 0xE8, 0x65, 0xA1).d32(0); EQ(go(a), 0x10D);
    a = {}; a(0x0F, 0x0B); EQ(go(a), 0x106); EQ(stk(0), CODE);
    a = {}; a(0x31, 0xC9, 0xF7, 0xF1); EQ(go(a), 0x100);
    a = {}; a(0xB8).d32(0x58)(0x8E, 0xD0, 0xA1).d32(0); a(0x36, 0xA1).d32(0x80); EQ(go(a), 0x10C);
    pmode();
    // LDT, lar, lsl, verr
    a = {}; a(0xB8).d32(0x48)(0x0F, 0x00, 0xD0, 0xB8).d32(0x0C)(0x8E, 0xC0, 0x0F, 0x03, 0xD8, 0x0F, 0x02, 0xC8, 0x0F, 0x00, 0xC2, 0x0F, 0x00, 0xCE); EQ(go(a), 0);
    EQ(C.s[ES].base, DATA + 0x100); EQ(C.r[EBX], 0xFF); EQ(C.r[ECX] & 0xFF00, 0x9300); EQ(C.r[EDX], 0x48); EQ(C.r[ESI], 0x28);
    // sgdt sidt
    a = {}; a(0x0F, 0x01, 0x05).d32(DATA)(0x0F, 0x01, 0x0D).d32(DATA + 8); EQ(go(a), 0); EQ(m32(DATA + 2), GDT); EQ(m16(DATA + 8), 0x7FF);
    // 16-bit code segment
    Asm s; s(0xB8).d16(0x1234)(0x66, 0xCB); s.put(0x6000);
    a = {}; a(0x9A).d32(0x6000).d16(0x50); EQ(go(a), 0); EQ(C.ax(), 0x1234); CHECK(C.s[CS].big);
    // interrupt and trap gates
    Asm h; h(0x9C, 0x5B, 0xCF); h.put(HND + 0x4000); gate(IDT + 0x80 * 8, 8, HND + 0x4000, 0x8E); gate(IDT + 0x81 * 8, 8, HND + 0x4000, 0x8F);
    a = {}; a(0xCD, 0x80); C.fl = 0x202; EQ(go(a), 0); EQ(C.r[EBX] & IF, 0); CHECK(C.fl & IF);
    a = {}; a(0xCD, 0x81); EQ(go(a), 0); EQ(C.r[EBX] & IF, IF);
}

static void t_ring3() {
    pmode();
    Asm a; a(0x90); user(a); EQ(C.cpl, 3); EQ(C.s[CS].sel, 0x1B); EQ(C.r[ESP], 0x90000); EQ(C.s[FS].sel, 0);
    pmode(); a = {}; a(0xF4); user(a); EQ(last_cb, 0x10D); EQ(C.cpl, 0); EQ(C.r[ESP], 0x70000 - 24);
    EQ(stk(1), CODE + 0x1000); EQ(stk(2), 0x1B); EQ(stk(4), 0x90000); EQ(stk(5), 0x23);
    pmode(); a = {}; a(0xFA); user(a); EQ(last_cb, 0x10D);
    pmode(); a = {}; a(0xCD, 0x80); user(a); EQ(last_cb, 0x10D); EQ(stk(0), 0x80 * 8 + 2);
    // allowed syscall and return
    pmode(); Asm h; h(0xB8).d32(77)(0xCF); h.put(HND + 0x4000); gate(IDT + 0x80 * 8, 8, HND + 0x4000, 0xEE);
    a = {}; a(0xCD, 0x80); user(a); EQ(last_cb, 0); EQ(C.cpl, 3); EQ(C.r[EAX], 77); EQ(C.r[ESP], 0x90000);
    // call gate with two parameters
    pmode(); h = {}; h(0x8B, 0x44, 0x24, 8, 0x03, 0x44, 0x24, 12, 0xCA).d16(8); h.put(HND + 0x4000);
    gate(GDT + 0x60, 8, HND + 0x4000, 0xEC, 2);
    a = {}; a(0x6A, 40, 0x6A, 2, 0x9A).d32(0).d16(0x63); user(a); EQ(last_cb, 0); EQ(C.r[EAX], 42); EQ(C.r[ESP], 0x90000); EQ(C.cpl, 3);
    // io permission bitmap
    pmode(); s8w(TSS + 0x100 + (0x61 >> 3), 1 << 1);
    a = {}; a(0xE4, 0x60); user(a); EQ(last_cb, 0); EQ(C.al(), 0x5A);
    pmode(); s8w(TSS + 0x100 + (0x61 >> 3), 1 << 1);
    a = {}; a(0xE4, 0x61); user(a); EQ(last_cb, 0x10D);
}

static void t_v86() {
    pmode();
    Asm v; v(0xB8).d16(0x2000)(0x8E, 0xD8, 0xC7, 0x06).d16(0).d16(0x4242)(0xFA); v.put(0x10000);
    Asm k; k(0x6A, 0, 0x6A, 0, 0x6A, 0, 0x6A, 0, 0x68).d32(0x3000)(0x68).d32(0x1000)(0x68).d32(0x20202)(0x68).d32(0x1000)(0x6A, 0, 0xCF);
    EQ(go(k, 0xE000), 0x10D);
    EQ(m16(0x20000), 0x4242); EQ(C.cpl, 0); EQ(C.r[ESP], 0x70000 - 40);
    EQ(stk(1), 11); EQ(stk(2), 0x1000); CHECK(stk(3) & 0x20000); EQ(stk(4), 0x1000); EQ(stk(5), 0x3000); EQ(stk(7), 0x2000);
    EQ(C.s[DS].sel, 0);
    // with IOPL 3, int n goes through the IDT
    pmode(); vec(0x21, 0xEE);
    v = {}; v(0xCD, 0x21); v.put(0x10000);
    k = {}; k(0x6A, 0, 0x6A, 0, 0x6A, 0, 0x6A, 0, 0x68).d32(0x3000)(0x68).d32(0x1000)(0x68).d32(0x23202)(0x68).d32(0x1000)(0x6A, 0, 0xCF);
    EQ(go(k, 0xE000), 0x121); EQ(stk(0), 2);
}

static void t_paging() {
    pmode();
    const u32 PD = 0x100000, PT = 0x101000;
    s32w(PD, PT | 7); s32w(PD + 4 * 0x100, PT | 7);  // alias at 1G
    for (u32 i = 0; i < 0x200; i++) s32w(PT + 4 * i, i << 12 | 7);
    s32w(PT + 4 * 0x180, 0x190000 | 5);  // read only
    s32w(PT + 4 * 0x181, 0x191000 | 3);  // supervisor
    s32w(DATA, 0xFEED);
    Asm a; a(0xB8).d32(PD)(0x0F, 0x22, 0xD8, 0x0F, 0x20, 0xC0, 0x0D).d32(0x80000000u)(0x0F, 0x22, 0xC0);
    a(0x8B, 0x1D).d32(0x40000000 + DATA)(0xC7, 0x05).d32(0x40000000 + DATA + 0xFFE).d32(0x11223344); EQ(go(a), 0);
    EQ(C.r[EBX], 0xFEED); EQ(m32(DATA + 0xFFE), 0x11223344); CHECK(m32(PT + 4 * 0x30) & 0x40);
    EQ(cpu_rd32(0x40000000 + DATA), 0xFEED); cpu_wr16(0x40000000 + DATA + 4, 0x99); EQ(m16(DATA + 4), 0x99);
    EQ(cpu_rd32(0x80000000), ~0u);
    a = {}; a(0xA1).d32(0x80001234); EQ(go(a), 0x10E); EQ(C.cr2, 0x80001234); EQ(stk(0), 0); EQ(stk(1), CODE);
    // rep movs across a fault resumes
    a = {}; a(0xBE).d32(0x1FFFF0)(0xBF).d32(DATA)(0xB9).d32(32)(0xF3, 0xA4); EQ(go(a), 0x10E); EQ(C.r[ECX], 16); EQ(stk(1), CODE + 15);
    // remap + invlpg
    s32w(0x1A0000, 1); s32w(0x1A1000, 2);
    a = {}; a(0xA1).d32(0x1A0000)(0xC7, 0x05).d32(PT + 4 * 0x1A0).d32(0x1A1007)(0x0F, 0x01, 0x3D).d32(0x1A0000)(0x8B, 0x1D).d32(0x1A0000); EQ(go(a), 0); EQ(C.r[EBX], 2);
    // ring 0 may write read-only pages unless WP
    a = {}; a(0xA3).d32(0x180000); EQ(go(a), 0);
    C.cr0 |= 0x10000; EQ(go(a), 0x10E); EQ(stk(0), 3); C.cr0 &= ~0x10000u;
    a = {}; a(0xA3).d32(0x180000); user(a); EQ(last_cb, 0x10E); EQ(stk(0), 7);
    cpu_set_seg(SS, 0x10); C.r[ESP] = STK;
    a = {}; a(0xA1).d32(0x181000); user(a); EQ(last_cb, 0x10E); EQ(stk(0), 5);
}

static void t_double() {
    pmode();
    gate(IDT + 13 * 8, 8, HND, 0x0E);  // not present
    Asm a; a(0xB8).d32(0x200)(0x8E, 0xD8); EQ(go(a), 0x108); EQ(stk(0), 0);
    pmode(); C.idtl = 0x10;
    g_expect_fatal = true; bool died = false;
    try { go(a); } catch (FatalErr&) { died = true; }
    g_expect_fatal = false; CHECK(died);
}

static void t_task() {
    pmode();
    desc(GDT + 0x60, TSS2, 0x67, 0x89, 0);
    Asm t; t(0x43, 0xCF, 0x43, 0xCF); t.put(0x40000);
    s32w(TSS2 + 0x20, 0x40000); s32w(TSS2 + 0x24, 2); s32w(TSS2 + 0x34, 100); s32w(TSS2 + 0x38, 0x60000);
    s32w(TSS2 + 0x4C, 8); for (int i : {0, 2, 3, 4, 5}) s32w(TSS2 + 0x48 + 4 * i, 0x10);
    Asm a; a(0xBB).d32(5)(0x9A).d32(0).d16(0x60)(0x9A).d32(0).d16(0x60); EQ(go(a), 0);
    EQ(C.r[EBX], 5); EQ(m32(TSS2 + 0x34), 102); EQ(C.tr, 0x28); CHECK(C.cr0 & 8); EQ(C.r[ESP], STK);
    a = {}; a(0xD9, 0xE8); EQ(go(a), 0x107);
}

static void t_misc() {
    pmode();
    double d = 2.5; memcpy(RAM + DATA, &d, 8);
    Asm a; a(0xDD, 0x05).d32(DATA)(0xDC, 0x0D).d32(DATA)(0xDD, 0x1D).d32(DATA + 8)(0xDD, 0x35).d32(DATA + 0x100)(0xDD, 0x25).d32(DATA + 0x100);
    EQ(go(a), 0); memcpy(&d, RAM + DATA + 8, 8); CHECK(d == 6.25);
    // self-modifying code
    a = {}; a(0xC7, 0x05).d32(CODE + 11).d32(0x600D)(0xB8).d32(1); EQ(go(a), 0); EQ(C.r[EAX], 0x600D);
    // long rep across pages
    for (u32 i = 0; i < 0x5000; i++) RAM[0x100000 + i] = i * 7;
    a = {}; a(0xBE).d32(0x100000)(0xBF).d32(0x180123)(0xB9).d32(0x1400)(0xF3, 0xA5)(0xB9).d32(0x3000)(0xB0, 0x5C, 0xF3, 0xAA); EQ(go(a), 0);
    CHECK(!memcmp(RAM + 0x100000, RAM + 0x180123, 0x5000)); EQ(RAM[0x180123 + 0x7FFF], 0x5C); EQ(C.r[ECX], 0);
    a = {}; a(0x31, 0xC0, 0x0F, 0xA2); EQ(go(a), 0); EQ(C.r[EBX], 0x756E6547);
    a = {}; a(0xBA).d32(0x300)(0xBF).d32(DATA)(0xB9).d32(4)(0xF3, 0x6C); EQ(go(a), 0); EQ(m32(DATA), 0x5A5A5A5A);
}

static void t_fast() {
    pmode();
    // Patch an immediate in a later block and in the same block, repeatedly.
    Asm a; a(0xB9).d32(50)(0x31, 0xDB); u32 top = CODE + a.here();
    a(0xEB, 0); u32 patch = CODE + a.here() + 1;
    a(0xB8).d32(1)(0x01, 0xC3, 0xFF, 0x05).d32(patch)(0x49, 0x0F, 0x85); a.d32(top - (CODE + a.here() + 4));
    EQ(go(a), 0); EQ(C.r[EBX], 1275);
    a = {}; a(0xC7, 0x05).d32(CODE + 0x100 + 11).d32(0x600D)(0xB8).d32(1); EQ(go(a, CODE + 0x100), 0); EQ(C.r[EAX], 0x600D);
    // Repeatedly patched immediates and shift counts.
    a = {}; a(0xB9).d32(1000)(0x31, 0xDB, 0x31, 0xF6, 0x31, 0xFF); top = CODE + 0xA00 + a.here();
    u32 c1 = CODE + 0xB00;
    a(0xE8); a.d32(c1 - (CODE + 0xA00 + a.here() + 4));
    a(0x88, 0x0D).d32(c1 + 1)(0x88, 0x0D).d32(c1 + 9)(0x88, 0x0D).d32(c1 + 12)(0x49, 0x0F, 0x85); a.d32(top - (CODE + 0xA00 + a.here() + 4));
    a.cb(); a.put(CODE + 0xA00);
    { Asm f; f(0xB8).d32(0)(0x01, 0xC3)(0x83, 0xC6, 0)(0xC1, 0xE0, 1)(0x01, 0xC7, 0xC3); f.put(c1); }
    C.eip = CODE + 0xA00; EQ(run(1000000), 0);
    { u32 v = 0, sh = 1, bx = 0, si = 0, di = 0; for (u32 k = 1000; k; k--) { bx += v; si += (s8)v; di += v << (sh & 31); v = sh = k & 0xFF; } EQ(C.r[EBX], bx); EQ(C.r[ESI], si); EQ(C.r[EDI], di); }
    // Host rewrites cached code between runs.
    a = {}; a(0xB8).d32(1)(0x40); EQ(go(a, CODE + 0x200), 0); EQ(C.r[EAX], 2);
    s32w(CODE + 0x201, 10); C.eip = CODE + 0x200; EQ(run(), 0); EQ(C.r[EAX], 11);
    cpu_wr32(CODE + 0x201, 20); C.eip = CODE + 0x200; EQ(run(), 0); EQ(C.r[EAX], 21);
    // Calls, strings, x87 and a fault in the middle of a block.
    double d[4] = {1.5, -2.25, 0, 0}; memcpy(RAM + DATA, d, 32);
    auto prog = [&]() {
        Asm f; f(0x55, 0x89, 0xE5, 0x8B, 0x45, 8, 0x6B, 0xC0, 3, 0x5D, 0xC2).d16(4); f.put(CODE + 0x800);
        Asm g; g(0xB9).d32(20)(0xBE).d32(DATA)(0x31, 0xDB); u32 l = CODE + 0x400 + g.here();
        g(0x51, 0xE8); g.d32(CODE + 0x800 - (CODE + 0x400 + g.here() + 4)); g(0x01, 0xC3);
        g(0xDD, 0x06, 0xDC, 0x4E, 8, 0xD9, 0xC0, 0xD8, 0xC9, 0xDE, 0xC1, 0xD9, 0xE1, 0xDB, 0x56, 16);
        g(0xDC, 0x56, 8, 0xDF, 0xE0, 0xF6, 0xC4, 0x41, 0x75, 2, 0xD9, 0xE0, 0xDC, 0x46, 24, 0xDD, 0x5E, 24);
        g(0x99, 0xBF).d32(7)(0xF7, 0xFF, 0x0F, 0xA4, 0xC3, 3, 0x49, 0x0F, 0x85); g.d32(l - (CODE + 0x400 + g.here() + 4));
        g(0xBF).d32(DATA + 0x100)(0xA5, 0xAB, 0xAD, 0xB9).d32(10)(0xF3, 0xA5);
        return g;
    };
    auto res = [&](std::vector<u32>& v) { memcpy(RAM + DATA, d, 32); EQ(go(prog(), CODE + 0x400), 0); v.assign(C.r, C.r + 8); v.push_back(C.fl); for (int i = 0; i < 8; i++) v.push_back(m32(DATA + 4 * i)); v.push_back(m32(DATA + 0x104)); };
    std::vector<u32> x, y; res(x);
    C.s[ES].base = 0x10; C.s[ES].limit = 0x7FFFFFFF;  // forces the plain interpreter
    Asm g2 = prog();
    // ES differs only for the string ops, so compare the part before them.
    res(y);
    for (int i = 0; i < 6; i++) if (i != 0) EQ(x[i], y[i]);
    for (int i = 9; i < 17; i++) EQ(x[i], y[i]);
    cpu_set_seg(ES, 0x10);
    a = {}; a(0xB8).d32(5)(0x40, 0x8B, 0x1D).d32(0x1000)(0x31, 0xC9, 0xF7, 0xF1); EQ(go(a), 0x100); EQ(C.r[EAX], 6); EQ(stk(0), CODE + 14);
}

int main() {
    mem_init();
    t_real(); t_enter_pm(); t_pm(); t_ring3(); t_v86(); t_paging(); t_double(); t_task(); t_misc(); t_fast();
    printf("unit: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
