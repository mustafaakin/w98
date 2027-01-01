// Differential fuzzer: native x86 (Rosetta) vs interpreter vs JIT.
#include "harness.h"
#include <cmath>
#include <functional>
#include <map>
#include <unistd.h>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;

enum { CF = 1, PF = 4, AF = 0x10, ZF = 0x40, SF = 0x80, DF = 0x400, OF = 0x800, ALLF = 0x8D5, LOGF = ALLF & ~AF };

static u64 rs = 0x123456789abcdefull;
static u32 rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (u32)(rs >> 16); }
static u32 rn(u32 n) { return rnd() % n; }
static bool ch(int pct) { return (int)rn(100) < pct; }
static u32 val() {
    static const u32 sp[] = {0, 1, 2, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000u, 0xFFFFFFFFu, 0x0F, 0x10};
    switch (rn(6)) {
    case 0: case 1: return sp[rn(16)];
    case 2: return rn(256);
    case 3: return (u32)-(int)rn(100);
    default: return rnd() ^ (rnd() << 16);
    }
}

struct Case {
    std::string cat;
    TCase t;
    std::vector<u8> alt;  // guest encoding if different
    u32 fmask = ALLF | DF;
    bool native = true;
    // float outputs to compare with tolerance: (offset, kind)
    struct F { u32 off; int kind; double tol; };  // kind 0 f32 1 f64 2 i32 3 i64 4 i16 5 f80
    std::vector<F> fl;
    std::vector<std::pair<u32, u16>> mmask;  // 16-bit masks on memory
};

struct Gen {
    Case k;
    Asm a;
    Gen(const char* cat) {
        k.cat = cat;
        memset(&k.t, 0, sizeof k.t);
        for (int i = 0; i < 8; i++) k.t.r[i] = val();
        k.t.r[ESP] = T_MEM + 0xF00;
        k.t.flags = rnd() & ALLF;
        k.t.fcw = 0x37F;
        for (u32 i = 0; i < T_MEMSZ; i += 4) { u32 v = ch(30) ? val() : rnd(); memcpy(k.t.mem + i, &v, 4); }
    }
    u32& R(int i) { return k.t.r[i]; }
    void put(u32 off, const void* p, size_t n) { memcpy(k.t.mem + off, p, n); }
    template <class T> void put(u32 off, T v) { put(off, &v, sizeof v); }
    void op(u32 o) { if (o >= 0x100) a(0x0F); a.d8(o); }
    void sz(int b) { if (b == 16) a(0x66); }
    void imm(int b, u32 v) { if (b == 8) a.d8(v); else if (b == 16) a.d16(v); else a.d32(v); }
    int rr() { int r; do r = rn(8); while (r == ESP); return r; }
    int r8r() { return rn(8); }
    int rg(int b) { return b == 8 ? r8r() : rr(); }
    // Memory operand using EBX as base and ECX as index. Returns offset in window.
    u32 memop(int reg, int base = EBX, int idx = ECX) {
        u32 off = 0x400 + rn(0x600);
        u32 addr = T_MEM + off;
        int form = rn(7);
        switch (form) {
        case 0: R(base) = addr; a(reg << 3 | base); if (base == EBP) { a.b.back() = 0x40 | reg << 3 | base; a(0); } break;
        case 1: { int d = (s8)rnd(); R(base) = addr - d; a(0x40 | reg << 3 | base).d8(d); break; }
        case 2: { int d = (int)rn(0x100000) - 0x80000; R(base) = addr - d; a(0x80 | reg << 3 | base).d32(d); break; }
        case 3: a(reg << 3 | 4, 0x25).d32(addr); break;
        case 4: { int s = rn(4); u32 i = rn(64); R(idx) = i; R(base) = addr - (i << s); a(0x40 | reg << 3 | 4, s << 6 | idx << 3 | base, 0); break; }
        case 5: { int s = rn(4); u32 i = rn(64); int d = (s8)rnd(); R(idx) = i; R(base) = addr - (i << s) - d; a(0x40 | reg << 3 | 4, s << 6 | idx << 3 | base).d8(d); break; }
        default: { int s = rn(4); u32 i = rn(64); R(idx) = i; a(reg << 3 | 4, s << 6 | idx << 3 | 5).d32(addr - (i << s)); break; }
        }
        return off;
    }
    void abs(int reg, u32 off) { a(reg << 3 | 4, 0x25).d32(T_MEM + off); }
    // reg or mem operand
    bool rm(int reg, int b, int mempct = 40) {
        if (ch(mempct)) { memop(reg); return true; }
        a(0xC0 | reg << 3 | rg(b));
        return false;
    }
    Case done() { k.t.len = a.b.size(); memcpy(k.t.code, a.b.data(), a.b.size()); return k; }
};

static int rsz() { int x = rn(4); return x == 0 ? 8 : x == 1 ? 16 : 32; }
static int rszv() { return ch(30) ? 16 : 32; }
static const char* nm(const char* f, int b) { static char s[64]; snprintf(s, 64, "%s%d", f, b); return s; }

static u32 alu_mask(int op) { return (op == 1 || op == 4 || op == 6) ? LOGF | DF : ALLF | DF; }

static Case g_alu() {
    int b = rsz(), op = rn(8);
    static const char* n[] = {"add", "or", "adc", "sbb", "and", "sub", "xor", "cmp"};
    Gen g(nm(n[op], b));
    g.k.fmask = alu_mask(op);
    g.sz(b);
    int w = b != 8;
    switch (rn(5)) {
    case 0: g.op(op << 3 | w); g.rm(g.rg(b), b); break;
    case 1: g.op(op << 3 | 2 | w); g.rm(g.rg(b), b); break;
    case 2: g.op(op << 3 | 4 | w); g.imm(b, val()); break;
    case 3: g.op(0x80 | w); g.rm(op, b); g.imm(b, val()); break;
    default: if (w) { g.op(0x83); g.rm(op, b); g.a.d8(val()); } else { g.op(0x80); g.rm(op, b); g.a.d8(val()); }
    }
    return g.done();
}

static Case g_misc() {
    int b = rsz(), w = b != 8;
    int k = rn(16);
    static const char* n[] = {"test", "inc", "dec", "neg", "not", "mov", "movi", "xchg", "lea", "movzx", "movsx", "bswap", "cwd", "flagop", "xadd", "cmpxchg"};
    Gen g(nm(n[k], b));
    switch (k) {
    case 0: g.k.fmask = LOGF | DF; g.sz(b);
        switch (rn(3)) { case 0: g.op(0x84 | w); g.rm(g.rg(b), b); break; case 1: g.op(0xA8 | w); g.imm(b, val()); break; default: g.op(0xF6 | w); g.rm(0, b); g.imm(b, val()); }
        break;
    case 1: case 2: g.sz(b);
        if (w && ch(50)) { int r = g.rr(); g.a(0xFF, 0xC0 | (k - 1) << 3 | r); g.k.alt = g.a.b; g.k.alt.resize(g.k.alt.size() - 2); g.k.alt.push_back((k == 1 ? 0x40 : 0x48) + r); }
        else { g.op(0xFE | w); g.rm(k - 1, b); }
        break;
    case 3: g.sz(b); g.op(0xF6 | w); g.rm(3, b); break;
    case 4: g.sz(b); g.op(0xF6 | w); g.rm(2, b); break;
    case 5: g.sz(b); g.op((ch(50) ? 0x88 : 0x8A) | w); g.rm(g.rg(b), b); break;
    case 6: g.sz(b); if (ch(50)) { g.op((w ? 0xB8 : 0xB0) + g.rg(b)); g.imm(b, val()); } else { g.op(0xC6 | w); g.rm(0, b); g.imm(b, val()); } break;
    case 7: g.sz(b); if (w && ch(40)) { int r; do r = g.rr(); while (!r); g.op(0x90 + r); } else { g.op(0x86 | w); g.rm(g.rg(b), b); } break;
    case 8: { b = rszv(); g.sz(b); g.op(0x8D); int base = g.rr(), idx = g.rr(), r = g.rr();
        int mod = rn(3), s = rn(4);
        if (ch(50)) { if (mod == 0 && base == EBP) mod = 1; g.a(mod << 6 | r << 3 | 4, s << 6 | idx << 3 | base); }
        else { if (mod == 0 && base == EBP) mod = 2; g.a(mod << 6 | r << 3 | base); }
        if (mod == 1) g.a.d8(rnd()); if (mod == 2) g.a.d32(val());
        break; }
    case 9: case 10: { int src = ch(50) ? 8 : 16; b = src == 8 ? rszv() : 32; g.sz(b); g.op((k == 9 ? 0x1B6 : 0x1BE) + (src == 16)); g.rm(g.rr(), src); break; }
    case 11: g.op(0x1C8 + g.rr()); break;
    case 12: g.sz(rszv()); g.op(ch(50) ? 0x98 : 0x99); break;
    case 13: { static const int o[] = {0xF5, 0xF8, 0xF9, 0xFC, 0xFD, 0x9E, 0x9F}; g.op(o[rn(7)]); break; }
    case 14: g.sz(b); if (ch(30)) { g.op(0x1C0 | w); g.memop(g.rg(b)); g.a.b.insert(g.a.b.begin(), 0xF0); } else { g.op(0x1C0 | w); g.rm(g.rg(b), b); } break;
    case 15: g.k.fmask = ZF | DF;  // Rosetta only produces ZF
        g.sz(b); g.op(0x1B0 | w);
        if (ch(50)) { u32 o = g.memop(g.rg(b)); if (ch(60)) g.put<u32>(o, g.R(0)); }
        else { int r = g.rg(b); if (ch(60) && b == 32) g.R(r) = g.R(0); g.a(0xC0 | g.rg(b) << 3 | r); }
        break;
    }
    return g.done();
}

static Case g_shift() {
    int b = rsz(), w = b != 8, op = rn(8);
    if (op == 6) op = 4;
    static const char* n[] = {"rol", "ror", "rcl", "rcr", "shl", "shr", "shl", "sar"};
    Gen g(nm(n[op], b));
    g.sz(b);
    int form = rn(3);
    u32 cnt = form == 0 ? 1 : ch(80) ? rn(b + 1) : rn(256);
    if (form == 0) { g.op(0xD0 | w); g.rm(op, b); }
    else if (form == 1) { g.op(0xC0 | w); g.rm(op, b); g.a.d8(cnt); }
    else { g.R(ECX) = (g.R(ECX) & ~0xFFu) | cnt; g.op(0xD2 | w); if (ch(40)) g.memop(op, EBX, ESI); else g.a(0xC0 | op << 3 | g.rg(b)); }
    u32 c = cnt & 31;
    if (c) {
        u32 m = ALLF;
        if (c != 1) m &= ~OF;
        if (op >= 4) { m &= ~AF; if (c >= (u32)b && op != 7) m &= ~CF; if (c >= (u32)b && op == 7) m &= ~CF; }
        if ((op == 2 || op == 3) && b < 32 && c % (b + 1) == 0) m &= ~OF;
        if ((op == 0 || op == 1) && b < 32 && c % b == 0) m &= ~CF;
        g.k.fmask = m | DF;
    }
    return g.done();
}

static Case g_shd() {
    int b = rszv(); bool left = ch(50), cl = ch(50);
    Gen g(nm(left ? "shld" : "shrd", b));
    g.sz(b);
    u32 cnt = b == 16 ? rn(17) : rn(40);
    g.op((left ? 0x1A4 : 0x1AC) + cl);
    int src = g.rr();
    if (cl) { g.R(ECX) = cnt; if (ch(40)) g.memop(src, EBX, ESI); else g.a(0xC0 | src << 3 | g.rr()); }
    else { g.rm(src, b); g.a.d8(cnt); }
    u32 c = cnt & 31;
    if (c) g.k.fmask = (ALLF & ~AF & (c == 1 ? ~0 : ~OF)) | DF;
    return g.done();
}

static Case g_muldiv() {
    int k = rn(6), b = rsz(), w = b != 8;
    static const char* n[] = {"mul", "imul1", "imul2", "imul3", "div", "idiv"};
    if (k == 2 || k == 3) { b = rszv(); w = 1; }
    Gen g(nm(n[k], b));
    g.sz(b);
    g.k.fmask = CF | OF | DF;
    if (k < 2) { g.op(0xF6 | w); g.rm(4 + k, b); return g.done(); }
    if (k == 2) { g.op(0x1AF); g.rm(g.rr(), b); return g.done(); }
    if (k == 3) { if (ch(50)) { g.op(0x6B); g.rm(g.rr(), b); g.a.d8(rnd()); } else { g.op(0x69); g.rm(g.rr(), b); g.imm(b, val()); } return g.done(); }
    g.k.fmask = DF;
    u32 mask = b == 32 ? ~0u : (1u << b) - 1;
    u32 d = val() & mask; if (!d) d = 7;
    int src = b == 8 ? (ch(50) ? ECX : EBX) : (ch(50) ? ESI : EDI);
    g.R(src) = (g.R(src) & ~mask) | d;
    if (k == 4) {
        u64 lo = val() & mask, hi = ch(50) ? 0 : (val() & mask) % d;
        if (b == 8) g.R(0) = (g.R(0) & 0xFFFF0000u) | (u32)(hi << 8 | lo);
        else { g.R(0) = (g.R(0) & ~mask) | (u32)lo; g.R(2) = (g.R(2) & ~mask) | (u32)hi; }
    } else {
        auto sx = [&](u32 v) -> s64 { return b == 8 ? (s8)v : b == 16 ? (s16)v : (s32)v; };
        s64 dv = sx(d);
        s64 lim = (s64)1 << (b - 1);
        s64 q = sx(val()); if (q == -lim) q++;
        s64 rem = dv == -1 ? 0 : (s64)((u64)(val()) % (u64)(dv < 0 ? -dv : dv));
        if (q < 0) rem = -rem;
        s64 nn = q * dv + rem;
        u64 u = (u64)nn;
        if (b == 8) g.R(0) = (g.R(0) & 0xFFFF0000u) | (u32)(u & 0xFFFF);
        else { g.R(0) = (g.R(0) & ~mask) | (u32)(u & mask); g.R(2) = (g.R(2) & ~mask) | (u32)((u >> b) & mask); }
    }
    g.op(0xF6 | w);
    if (ch(40)) { u32 o = g.memop(k == 4 ? 6 : 7); g.put<u32>(o, d); }
    else g.a(0xC0 | (k == 4 ? 6 : 7) << 3 | src);
    return g.done();
}

static Case g_bit() {
    int b = rszv(), k = rn(6);
    static const char* n[] = {"bt", "bts", "btr", "btc", "bsf", "bsr"};
    Gen g(nm(n[k], b));
    g.sz(b);
    if (k >= 4) {
        g.k.fmask = ZF | DF;
        g.op(k == 4 ? 0x1BC : 0x1BD);
        int r = g.rr();
        if (ch(40)) { u32 o = g.memop(r); g.put<u32>(o, ch(20) ? 0 : val() << rn(20)); }
        else { int s = g.rr(); if (ch(20)) g.R(s) = 0; g.a(0xC0 | r << 3 | s); }
        return g.done();
    }
    g.k.fmask = CF | DF;
    static const int o[] = {0x1A3, 0x1AB, 0x1B3, 0x1BB};
    if (ch(50)) { g.op(0x1BA); g.rm(4 + k, b); g.a.d8(rnd()); }
    else {
        g.op(o[k]);
        if (ch(50)) { g.R(ESI) = (u32)((int)rn(2000) - 1000); g.memop(ESI); }
        else g.a(0xC0 | g.rr() << 3 | g.rr());
    }
    return g.done();
}

static Case g_cond() {
    int k = rn(4), cc = rn(16);
    static const char* n[] = {"setcc", "cmov", "jcc8", "jcc32"};
    Gen g(n[k]);
    if (ch(70)) {  // producer
        int b = rsz(), w = b != 8;
        g.sz(b);
        switch (rn(6)) {
        case 0: g.op(0x38 | w); g.a(0xC0 | g.rg(b) << 3 | g.rg(b)); break;
        case 1: g.op(0x84 | w); g.a(0xC0 | g.rg(b) << 3 | g.rg(b)); g.k.fmask &= ~AF; break;
        case 2: g.op(0x00 | w); g.a(0xC0 | g.rg(b) << 3 | g.rg(b)); break;
        case 3: g.op(0xFE | w); g.a(0xC0 | rn(2) << 3 | g.rg(b)); break;
        case 4: g.op(0xD0 | w); g.a(0xE0 | (ch(50) ? 0 : (ch(50) ? 8 : 0x18)) | g.rg(b)); g.k.fmask &= ~AF; break;
        default: g.op(0x80 | w); g.a(0xF8 | g.rg(b)); g.imm(b, val());
        }
    }
    switch (k) {
    case 0: g.op(0x190 + cc); if (ch(40)) g.abs(0, 0x400 + rn(100)); else g.rm(0, 8, 0); break;
    case 1: g.sz(rszv()); g.op(0x140 + cc); if (ch(40)) g.abs(g.rr(), 0x400 + rn(100)); else g.rm(g.rr(), 32, 0); break;
    case 2: g.a(0x70 + cc, 5, 0xB8).d32(0x1234); break;
    default: g.op(0x180 + cc); g.a.d32(5); g.a(0xB8).d32(0x1234);
    }
    return g.done();
}

static Case g_str() {
    int b = rsz(), w = b != 8;
    static const int o[] = {0xA4, 0xA6, 0xAA, 0xAC, 0xAE};
    static const char* n[] = {"movs", "cmps", "stos", "lods", "scas"};
    int k = rn(5);
    Gen g(nm(n[k], b));
    int rep = rn(3);
    if (ch(40)) g.k.t.flags |= DF;
    u32 si = 0x400 + rn(0x100), di = ch(30) ? si + rn(16) - 8 : 0x800 + rn(0x100);
    g.R(ESI) = T_MEM + si; g.R(EDI) = T_MEM + di; g.R(ECX) = rn(40);
    if (k == 1 || k == 4) {
        for (u32 i = 0; i < T_MEMSZ; i++) g.k.t.mem[i] = rep == 1 ? (ch(8) ? 1 : 0) : (ch(8) ? 0 : 1 + rn(3));
        g.R(0) = 0;
    }
    if (rep) g.a(rep == 1 ? 0xF3 : 0xF2);
    g.sz(b); g.op(o[k] | w);
    return g.done();
}

static Case g_misc2() {
    int k = rn(3);
    if (k == 0) {
        Gen g("cmpxchg8b"); g.k.fmask = ALLF | DF;
        g.op(0x1C7); u32 o = g.memop(1);
        if (ch(50)) { g.put<u32>(o, g.R(0)); g.put<u32>(o + 4, g.R(2)); }
        return g.done();
    }
    if (k == 1) { Gen g("xlat"); g.R(EBX) = T_MEM + 0x400; g.op(0xD7); return g.done(); }
    Gen g("jecxz/loop");
    g.R(ECX) = rn(10);
    int f = rn(4);
    if (f == 3) g.a(0xE3, 5, 0xB8).d32(5);
    else {
        g.R(ECX) = 1 + rn(10);
        // L: add eax, 3 ; cmp eax, imm ; loop* L
        g.a(0x83, 0xC0, 3, 0x83, 0xF8, 9, 0xE0 + f, 0xF8);
    }
    return g.done();
}

// ---------------- x87 ----------------
static double fval() {
    switch (rn(10)) {
    case 0: return 0.0;
    case 1: return (double)((int)rn(200) - 100);
    case 2: return ((int)rn(200) - 100) + 0.5;
    case 3: return ((int)rn(2000) - 1000) / 8.0;
    case 4: return (rn(100000)) * 0.37 - 10000;
    case 5: return ch(50) ? 1e10 * (1 + rn(100)) + 0.5 : -3.0e9 - rn(1000);
    case 6: return ldexp(1.0 + rn(1000) / 1000.0, (int)rn(80) - 40) * (ch(50) ? -1 : 1);
    default: return ((int)rn(20000) - 10000) / 64.0;
    }
}
static const double TOL = 1e-12;

struct FG : Gen {
    u32 in = 0x100, out = 0x800;
    int depth = 0;
    FG(const char* c) : Gen(c) { k.t.fcw = 0x37F | (ch(50) ? rn(4) << 10 : 0); k.fmask = ALLF | DF; }
    u32 cd(double v) { u32 o = in; put<double>(o, v); in += 8; return o; }
    u32 cf(float v) { u32 o = in; put<float>(o, v); in += 8; return o; }
    u32 ci(s32 v) { u32 o = in; put<s32>(o, v); in += 8; return o; }
    void ld(double v) { a(0xDD); abs(0, cd(v)); depth++; }
    void lds(int n) { for (int i = 0; i < n; i++) ld(fval()); }
    void st(double tol = TOL) { a(0xDD); abs(3, out); k.fl.push_back({out, 1, tol}); out += 8; depth--; }
    void drain(double tol = TOL) { while (depth > 0) st(tol); }
    void sw(u16 mask = 0x4500) { a(0xDF, 0xE0, 0x66, 0x25).d16(mask); }
};

static Case g_fpu() {
    int k = rn(22);
    static const char* n[] = {"fld/fst", "farith_m", "farith_r", "fiarith", "fild", "fist", "fcom", "fucom", "fcomi", "fcmov", "fxch", "funary", "frndint", "fconst", "ftrans", "fprem", "fscale", "fxam", "f80", "fldcw", "fist64x", "fstenv"};
    FG g(n[k]);
    static const int ar[] = {0, 1, 4, 5, 6, 7};
    switch (k) {
    case 0:
        g.k.t.fcw = 0x37F;
        g.a(0xD9); g.abs(0, g.cf((float)fval())); g.depth++;
        g.ld(fval());
        g.a(0xD9, 0xC0 | rn(2)); g.depth++;
        g.a(0xD9); g.abs(2, g.out); g.k.fl.push_back({g.out, 0, TOL}); g.out += 8;
        g.a(0xDD); g.abs(2, g.out); g.k.fl.push_back({g.out, 1, TOL}); g.out += 8;
        g.a(0xDD, (ch(50) ? 0xD0 : 0xD8) | rn(3)); if ((g.a.b.back() & 0xF8) == 0xD8) g.depth--;
        g.a(0xD9); g.abs(3, g.out); g.k.fl.push_back({g.out, 0, TOL}); g.out += 8; g.depth--;
        g.drain(); break;
    case 1: g.ld(fval());
        if (ch(50)) { g.a(0xD8); g.abs(ar[rn(6)], g.cf((float)fval())); } else { g.a(0xDC); g.abs(ar[rn(6)], g.cd(fval())); }
        g.drain(); break;
    case 2: { g.lds(4); int o = ar[rn(6)], i = rn(4), f = rn(3);
        if (f == 0) g.a(0xD8, 0xC0 | o << 3 | i); else if (f == 1) g.a(0xDC, 0xC0 | o << 3 | i); else { g.a(0xDE, 0xC0 | o << 3 | i); g.depth--; }
        g.drain(); break; }
    case 3: g.ld(fval()); g.a(ch(50) ? 0xDA : 0xDE); g.abs(ar[rn(6)], g.ci((s32)val())); g.drain(); break;
    case 4: { int f = rn(3); s64 v = ((s64)val() << 32) | val(); if (ch(50)) v >>= 20;
        g.put<s64>(g.in, v); g.a(f == 0 ? 0xDF : f == 1 ? 0xDB : 0xDF); g.abs(f == 2 ? 5 : 0, g.in); g.in += 8; g.depth++; g.drain(g.k.t.fcw == 0x37F ? 0 : 1e-15); break; }
    case 5: case 20: {
        if (k == 20) { s64 v = ((s64)rnd() << 40) ^ ((s64)rnd() << 20) ^ rnd() ^ ((s64)rnd() << 60); g.put<s64>(g.in, v); g.a(0xDF); g.abs(5, g.in); g.in += 8;
            if (ch(50)) { g.ld(1.5); g.a(0xD9, 0xC9); g.a(0xD9, 0xC0); g.a(0xDF); g.abs(7, g.out); g.out += 8; g.a(0xDF); g.abs(7, g.out); g.out += 8; g.drain(); }
            else { g.a(0xDF); g.abs(7, g.out); }
            break; }
        double v = fval(); if (ch(20)) v = ((int)rn(70000) - 35000) * 0.75;
        g.ld(v);
        int f = rn(5);
        static const int o[][3] = {{0xDF, 2, 4}, {0xDF, 3, 4}, {0xDB, 2, 2}, {0xDB, 3, 2}, {0xDF, 7, 3}};
        g.a(o[f][0]); g.abs(o[f][1], g.out); g.out += 8;
        if (o[f][1] != 2) g.depth--;
        g.drain(); break; }
    case 6: case 7: {
        double x = fval(), y = ch(30) ? x : ch(10) ? NAN : fval();
        g.ld(y); g.ld(x);
        if (k == 6) switch (rn(6)) {
            case 0: g.a(0xD8, 0xD1); break;
            case 1: g.a(0xD8, 0xD9); g.depth--; break;
            case 2: g.a(0xDE, 0xD9); g.depth -= 2; break;
            case 3: g.a(0xDC); g.abs(2, g.cd(y)); break;
            case 4: g.a(0xDA); g.abs(3, g.ci((s32)val())); g.depth--; break;
            default: g.a(0xD9, 0xE4);
            }
        else switch (rn(3)) { case 0: g.a(0xDD, 0xE1); break; case 1: g.a(0xDD, 0xE9); g.depth--; break; default: g.a(0xDA, 0xE9); g.depth -= 2; }
        g.sw();
        if (ch(50)) { g.a(0x9E); g.a(0x0F, 0x90 | rn(16), 0xC3); }
        g.drain(); break; }
    case 8: { double x = fval(), y = ch(30) ? x : ch(10) ? NAN : fval(); g.ld(y); g.ld(x);
        g.a(ch(50) ? 0xDB : 0xDF, (ch(50) ? 0xE8 : 0xF0) | 1); if (g.a.b[g.a.b.size() - 2] == 0xDF) g.depth--;
        g.drain(); break; }
    case 9: g.lds(3); g.a(ch(50) ? 0xDA : 0xDB, 0xC0 | rn(4) << 3 | rn(3)); g.drain(); break;
    case 10: g.lds(5); for (int i = 0; i < 4; i++) g.a(0xD9, 0xC8 | rn(5)); g.drain(); break;
    case 11: g.ld(fval()); { static const int o[] = {0xE0, 0xE1, 0xFA, 0xD0}; g.a(0xD9, o[rn(4)]); } g.drain(); break;
    case 12: g.ld(fval()); g.a(0xD9, 0xFC); g.drain(0); break;
    case 13: for (int i = 0; i < 7; i++) { g.a(0xD9, 0xE8 + i); g.depth++; } g.drain(); break;
    case 14: {
        double u = (rn(10000) + 1) / 10000.0;
        g.k.t.fcw = 0x37F;
        switch (rn(9)) {
        case 0: g.ld(u * 2 - 1); g.a(0xD9, 0xF0); break;
        case 1: g.ld(u * 10 - 5); g.ld(u * 100); g.a(0xD9, 0xF1); g.depth--; break;
        case 2: g.ld(u * 2 - 1); g.a(0xD9, 0xF2); g.depth++; break;
        case 3: g.ld(u * 10 - 5); g.ld(fval()); g.a(0xD9, 0xF3); g.depth--; break;
        case 4: g.ld(u * 10 - 5); g.ld(u * 0.5 - 0.25); g.a(0xD9, 0xF9); g.depth--; break;
        case 5: g.ld(u * 20 - 10); g.a(0xD9, 0xFB); g.depth++; break;
        case 6: g.ld(u * 20 - 10); g.a(0xD9, 0xFE); break;
        case 7: g.ld(u * 20 - 10); g.a(0xD9, 0xFF); break;
        default: g.ld(fval()); g.a(0xD9, 0xF4); g.depth++;
        }
        g.drain(1e-9); break; }
    case 15: { g.k.t.fcw = 0x37F; double y = (rn(100) + 1) / 4.0 * (ch(50) ? -1 : 1), x = ((int)rn(4000) - 2000) / 8.0;
        g.ld(y); g.ld(x); g.a(0xD9, ch(50) ? 0xF8 : 0xF5); g.sw(0x4700); g.drain(); break; }
    case 16: g.ld(((int)rn(200) - 100) / 3.0); g.ld(fval()); g.a(0xD9, 0xFD); g.drain(); break;
    case 17: { int f = rn(6); double v[] = {fval(), 0.0, -0.0, INFINITY, -INFINITY, NAN};
        if (f == 0 && ch(20)) {} else g.ld(v[f]);
        g.a(0xD9, 0xE5); g.sw(g.depth ? 0x4700 : 0x4500); g.drain(); break; }
    case 18: g.ld(ch(20) ? 1e-310 * (1 + rn(100)) : fval()); g.a(0xDB); g.abs(7, g.out); g.a(0xDB); g.abs(5, g.out); g.out += 16; g.drain(0); break;
    case 19: g.a(0xD9); g.abs(7, g.out); g.out += 8; g.put<u16>(g.in, 0x27F | rn(4) << 10); g.a(0xD9); g.abs(5, g.in); g.in += 8;
        g.ld(fval() / 3); g.a(0xDB); g.abs(3, g.out); g.out += 8; g.depth--; g.a(0xD9); g.abs(7, g.out); g.out += 8; break;
    case 21: g.lds(1 + rn(4)); g.a(0xD9); g.abs(6, g.out);
        memset(g.k.t.mem + g.out, 0, 28);
        g.k.mmask.push_back({g.out + 2, 0}); g.k.mmask.push_back({g.out + 4, 0x3800}); g.k.mmask.push_back({g.out + 6, 0});
        g.k.mmask.push_back({g.out + 10, 0}); for (int i = 12; i < 28; i += 2) g.k.mmask.push_back({g.out + i, 0});
        g.a(0xD9); g.abs(4, g.out); g.out += 32; g.drain(); break;
    }
    return g.done();
}

static Case g_fpu_save() {
    FG g("fnsave");
    int n = 1 + rn(6);
    for (int i = 0; i < n; i++) g.ld(ch(10) ? 0.0 : fval());
    memset(g.k.t.mem + g.out, 0, 108);
    g.a(0xDD); g.abs(6, g.out);
    g.k.mmask.push_back({g.out + 2, 0}); g.k.mmask.push_back({g.out + 4, 0x3800}); g.k.mmask.push_back({g.out + 6, 0});
    g.k.mmask.push_back({g.out + 10, 0}); for (int i = 12; i < 28; i += 2) g.k.mmask.push_back({g.out + i, 0});
    for (int i = 28 + 10 * n; i < 108; i += 2) g.k.mmask.push_back({g.out + i, 0});
    g.a(0xDD); g.abs(4, g.out); g.out += 112;
    g.drain(0);
    return g.done();
}

static Case g_fpu_block() {
    FG g("fpu_block");
    g.k.t.fcw = 0x37F;
    g.R(ESI) = T_MEM + 0x100; g.R(EDI) = T_MEM + 0x800;
    for (int i = 0; i < 32; i++) g.put<float>(0x100 + 4 * i, (float)(((int)rn(2000) - 1000) / 16.0 + 0.0625));
    for (int i = 0; i < 32; i++) g.put<s32>(0x80 + 4 * i, (int)rn(200) - 100);
    g.a(0xD9, 0x06, 0xD9, 0x46, 4); g.depth = 2;
    static const int ar[] = {0, 1, 4, 5, 6, 7};
    int n = 5 + rn(20);
    for (int i = 0; i < n; i++) {
        int off = rn(32) * 4;
        switch (rn(12)) {
        case 0: if (g.depth < 7) { g.a(0xD9, 0x46, off); g.depth++; } break;
        case 1: if (g.depth < 7) { g.a(0xD9, 0xC0 | rn(g.depth)); g.depth++; } break;
        case 2: case 3: g.a(0xD8, 0x40 | ar[rn(6)] << 3 | 6, off); break;
        case 4: g.a(0xD8, 0xC0 | ar[rn(6)] << 3 | rn(g.depth)); break;
        case 5: g.a(0xDC, 0xC0 | ar[rn(6)] << 3 | rn(g.depth)); break;
        case 6: if (g.depth > 1) { g.a(0xDE, 0xC0 | ar[rn(6)] << 3 | (1 + rn(g.depth - 1))); g.depth--; } break;
        case 7: g.a(0xD9, 0xC8 | rn(g.depth)); break;
        case 8: if (g.depth > 1) { g.a(0xD9, 0x5F, (g.out - 0x800) & 0x7C); g.k.fl.push_back({0x800 + ((g.out - 0x800) & 0x7C), 0, 1e-5}); g.out += 4; g.depth--; } break;
        case 9: g.a(0xD8, 0x56, off, 0xDF, 0xE0, 0xF6, 0xC4, 0x41, 0x0F, 0x9A, 0xC3); g.a(0x66, 0x25).d16(0x4500); g.k.fmask &= ~AF; break;
        case 10: g.a(0xD9, ch(50) ? 0xE0 : 0xE1); break;
        default: if (g.depth < 7) { g.a(0xDB, 0x46, off - 0x80); g.a(0xD8, 0x4E, off); g.depth++; }
        }
        if (g.out > 0x870) g.out = 0x800;
    }
    g.out = 0x900;
    g.drain(1e-6);
    return g.done();
}

// ---------------- MMX ----------------
static Case g_mmx() {
    static const u8 ops[] = {0x60,0x61,0x62,0x63,0x64,0x65,0x66,0x67,0x68,0x69,0x6A,0x6B,0x6F,0x74,0x75,0x76,0xD1,0xD2,0xD3,0xD5,0xD8,0xD9,0xDB,0xDC,0xDD,0xDF,0xE1,0xE2,0xE5,0xE8,0xE9,0xEB,0xEC,0xED,0xEF,0xF1,0xF2,0xF3,0xF5,0xF8,0xF9,0xFA,0xFC,0xFD,0xFE};
    Gen g("mmx");
    for (int i = 0; i < 8; i++) { g.op(0x16F); g.abs(i, 0x100 + 8 * i); }
    for (int i = 0; i < 6; i++) {
        int f = rn(10);
        if (f == 0) { int w = rn(3); int k; do k = (int[]){2, 4, 6}[rn(3)]; while (w == 2 && k == 4); g.op(0x171 + w); g.a(0xC0 | k << 3 | rn(8), rn(70)); }
        else if (f == 1) { g.op(0x16E); if (ch(50)) g.abs(rn(8), 0x300); else g.rm(rn(8), 32, 0); }
        else if (f == 2) { g.op(0x17E); g.a(0xC0 | rn(8) << 3 | g.rr()); }
        else if (f == 8) {  // register-count shift
            static const u8 so[] = {0xD1, 0xD2, 0xD3, 0xE1, 0xE2, 0xF1, 0xF2, 0xF3};
            int s = rn(8); g.put<u64>(0x200 + 8 * i, rn(80)); g.op(0x16F); g.abs(s, 0x200 + 8 * i);
            g.op(0x100 | so[rn(8)]); g.a(0xC0 | rn(8) << 3 | s);
        }
        else if (f == 9) { if (ch(50)) { g.op(0x17F); g.abs(rn(8), 0x900 + 8 * i); } else { g.op(0x17E); g.abs(rn(8), 0x900 + 8 * i); } }
        else {
            u8 o = ops[rn(sizeof ops)];
            bool sh = (o >= 0xD1 && o <= 0xD3) || o == 0xE1 || o == 0xE2 || (o >= 0xF1 && o <= 0xF3);
            g.op(0x100 | o);
            if (sh || ch(40)) { u32 off = 0x200 + 8 * i; if (sh) g.put<u64>(off, ch(90) ? rn(70) : ~0ull); g.abs(rn(8), off); }
            else g.a(0xC0 | rn(8) << 3 | rn(8));
        }
    }
    for (int i = 0; i < 8; i++) { g.op(0x17F); g.abs(i, 0xA00 + 8 * i); }
    g.op(0x177);
    return g.done();
}

// ---------------- multi-instruction blocks ----------------
// Emits one register-only or [esi+disp]-based instruction. Returns flags defined mask; reads in *rd.
static void blk_insn(Gen& g, u32& defined) {
    int b = ch(70) ? 32 : (ch(50) ? 16 : 8), w = b != 8;
    auto R = [&]() { static const int r[] = {0, 1, 2, 3, 5, 7}; return b == 8 ? (int)rn(8) : r[rn(6)]; };
    auto M = [&](int reg) { if (ch(30)) g.a(0x46 | reg << 3, rn(100)); else g.a(0xC0 | reg << 3 | R()); };
    auto need = [&](u32 m) { if ((defined & m) != m) { g.a(0x39, 0xC0 | R() % 4); defined = ALLF; } };
    auto needcc = [&](int cc) { static const u32 n[] = {OF, CF, ZF, CF | ZF, SF, PF, SF | OF, SF | OF | ZF}; need(n[cc >> 1]); };
    switch (rn(20)) {
    case 0: case 1: case 2: case 3: { int op = rn(8); if (op == 2 || op == 3) need(CF); g.sz(b); g.op(op << 3 | w | (ch(50) ? 2 : 0)); M(R()); defined = alu_mask(op) & ALLF; break; }
    case 4: case 5: { int op = rn(8); if (op == 2 || op == 3) need(CF); g.sz(b);
        if (w && ch(60)) { g.op(0x83); M(op); g.a.d8(val()); } else { g.op(0x80 | w); M(op); g.imm(b, val()); }
        defined = alu_mask(op) & ALLF; break; }
    case 6: g.sz(b); g.op(0xFE | w); M(rn(2)); defined |= ALLF & ~CF; break;
    case 7: case 8: g.sz(b); g.op((ch(50) ? 0x88 : 0x8A) | w); M(R()); break;
    case 9: g.sz(b); g.op(0x84 | w); M(R()); defined = LOGF; break;
    case 10: case 11: { static const int o[] = {0, 1, 4, 5, 7, 4, 5, 7}; int op = o[rn(8)]; u32 c = 1 + rn(b - 1);
        g.sz(b); if (c == 1) { g.op(0xD0 | w); M(op); } else { g.op(0xC0 | w); M(op); g.a.d8(c); }
        u32 keep = op < 4 ? (defined & ~(CF | OF)) : 0;
        defined = keep | CF | (c == 1 ? OF : 0) | (op >= 4 ? (ZF | SF | PF) : 0); break; }
    case 12: { int op = (int[]){4, 5, 7, 0, 1}[rn(5)]; g.a(0x80, 0xE1, 0x0F, 0x80, 0xC9, 0x01);  // cl in 1..15
        g.sz(b == 8 ? 32 : b); g.op(0xD3); g.a(0xC0 | op << 3 | (int[]){0, 2, 3, 5, 7}[rn(5)]);
        defined = op < 4 ? CF : (CF | ZF | SF | PF); break; }
    case 13: { int cc = rn(16); needcc(cc); g.op(0x190 + cc); g.a(0xC0 | rn(8)); break; }
    case 14: { int cc = rn(16); needcc(cc); g.op(0x140 + cc); g.a(0xC0 | (int[]){0, 1, 2, 3, 5, 7}[rn(6)] << 3 | (int[]){0, 1, 2, 3, 5, 7}[rn(6)]); break; }
    case 15: { g.sz(b); g.op(0xF6 | w); int k = ch(50) ? 3 : 2; M(k); if (k == 3) defined = ALLF; break; }
    case 16: { int r = (int[]){0, 1, 2, 3, 5, 7}[rn(6)]; g.op(0x1AF); g.a(0xC0 | r << 3 | (int[]){0, 1, 2, 3, 5, 7}[rn(6)]); defined = CF | OF; break; }
    case 17: { int r = (int[]){0, 1, 2, 3, 5, 7}[rn(6)]; g.op((int[]){0x1B6, 0x1B7, 0x1BE, 0x1BF}[rn(4)]); g.a(0x46 | r << 3, rn(100)); break; }
    case 18: { int r = (int[]){0, 1, 2, 3, 5, 7}[rn(6)]; g.a(0x8D, 0x44 | r << 3, rn(256), rnd()); break; }
    default: { int cc = rn(16); needcc(cc); g.a(0x70 + cc, 3, 0x83, 0xC0 | (int[]){0, 1, 2, 3, 5, 7}[rn(6)], 5);
        // flags after merge may differ in definedness; re-establish
        g.a(0x39, 0xD8); defined = ALLF; }
    }
}

static Case g_block() {
    Gen g("block");
    g.R(ESI) = T_MEM + 0x400;
    u32 def = ALLF;
    int n = 4 + rn(24);
    if (ch(30)) {
        // counted loop using [esi+0x7c] as counter via a separate pointer is awkward; use memory counter at fixed addr
        g.put<u32>(0xF80, 1 + rn(8));
        size_t top = g.a.b.size();
        for (int i = 0; i < 6; i++) blk_insn(g, def);
        g.a(0xFF); g.abs(1, 0xF80);
        int rel = (int)top - (int)(g.a.b.size() + 2);
        g.a(0x75, rel);
        def = ALLF & ~CF;
    } else for (int i = 0; i < n; i++) blk_insn(g, def);
    g.k.fmask = def | DF;
    return g.done();
}

// ---------------- reference process ----------------
static int to_ref, from_ref;
static pid_t ref_pid;
static void start_ref(const char* path) {
    int a[2], b[2];
    pipe(a); pipe(b);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, a[0], 0);
    posix_spawn_file_actions_adddup2(&fa, b[1], 1);
    posix_spawn_file_actions_addclose(&fa, a[1]);
    posix_spawn_file_actions_addclose(&fa, b[0]);
    char* argv[] = {(char*)path, nullptr};
    if (posix_spawn(&ref_pid, path, &fa, nullptr, argv, environ)) { perror("spawn"); exit(1); }
    close(a[0]); close(b[1]);
    to_ref = a[1]; from_ref = b[0];
}
static void io(int fd, void* p, size_t n, bool w) {
    char* c = (char*)p;
    while (n) { ssize_t k = w ? write(fd, c, n) : read(fd, c, n); if (k <= 0) { fprintf(stderr, "ref helper died\n"); exit(1); } c += k; n -= k; }
}

static bool fclose_(double x, double y, double tol) {
    if (x != x || y != y) return x != x && y != y;
    if (x == y) return true;
    if (std::isinf(x) || std::isinf(y)) return false;
    double d = fabs(x - y), m = std::max(fabs(x), fabs(y));
    return d <= tol * m || d <= tol * 1e-3;
}

static std::string diff(const Case& k, const TResult& e, const TResult& o) {
    static const char* rn_[] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
    std::string s; char b[200];
    for (int i = 0; i < 8; i++) if (e.r[i] != o.r[i]) { snprintf(b, 200, "  %s: in=%08x ref=%08x got=%08x\n", rn_[i], k.t.r[i], e.r[i], o.r[i]); s += b; }
    if ((e.flags ^ o.flags) & k.fmask) { snprintf(b, 200, "  flags: in=%03x ref=%03x got=%03x diff=%03x\n", k.t.flags, e.flags & k.fmask, o.flags & k.fmask, (e.flags ^ o.flags) & k.fmask); s += b; }
    if (memcmp(e.mem, o.mem, T_MEMSZ)) {
        u8 x[T_MEMSZ], y[T_MEMSZ];
        memcpy(x, e.mem, T_MEMSZ); memcpy(y, o.mem, T_MEMSZ);
        for (auto& m : k.mmask) { u16 p, q; memcpy(&p, x + m.first, 2); memcpy(&q, y + m.first, 2); p &= m.second; q &= m.second; memcpy(x + m.first, &p, 2); memcpy(y + m.first, &q, 2); }
        for (auto& f : k.fl) {
            double p, q; int n = f.kind == 0 ? 4 : 8;
            if (f.kind == 0) { float u, v; memcpy(&u, x + f.off, 4); memcpy(&v, y + f.off, 4); p = u; q = v; }
            else { memcpy(&p, x + f.off, 8); memcpy(&q, y + f.off, 8); }
            if (!fclose_(p, q, f.tol)) { snprintf(b, 200, "  float@%x: ref=%.17g got=%.17g\n", f.off, p, q); s += b; }
            memset(x + f.off, 0, n); memset(y + f.off, 0, n);
        }
        int shown = 0;
        for (u32 i = 0; i < T_MEMSZ && shown < 8; i++) if (x[i] != y[i]) { snprintf(b, 200, "  mem[%x]: in=%02x ref=%02x got=%02x\n", i, k.t.mem[i], x[i], y[i]); s += b; shown++; }
    }
    return s;
}

int main(int argc, char** argv) {
    if (argc < 2) { fprintf(stderr, "usage: fuzz <ref_x86> [scale] [filter] [seed]\n"); return 2; }
    double scale = argc > 2 ? atof(argv[2]) : 1;
    const char* filt = argc > 3 && *argv[3] ? argv[3] : nullptr;
    if (argc > 4) rs = strtoull(argv[4], 0, 0) * 0x9E3779B97F4A7C15ull + 1;
    mem_init();
    start_ref(argv[1]);
    struct G { Case (*f)(); int n; } gens[] = {
        {g_alu, 6000}, {g_misc, 6000}, {g_shift, 6000}, {g_shd, 1000}, {g_muldiv, 3000}, {g_bit, 2000},
        {g_cond, 4000}, {g_str, 1500}, {g_misc2, 600}, {g_fpu, 8000}, {g_fpu_save, 200}, {g_fpu_block, 1000},
        {g_mmx, 3000}, {g_block, 5000}};
    std::vector<Case> cases;
    for (auto& g : gens) for (int i = 0; i < g.n * scale; i++) { Case c = g.f(); if (!filt || c.cat.find(filt) != std::string::npos) cases.push_back(std::move(c)); }
    std::vector<TResult> ref(cases.size());
    for (size_t i = 0; i < cases.size(); i++) { io(to_ref, &cases[i].t, sizeof(TCase), true); io(from_ref, &ref[i], sizeof(TResult), false); }
    close(to_ref); waitpid(ref_pid, nullptr, 0);

    int total_fail = 0;
    std::vector<TResult> ires(cases.size());
    static Cpu cpu;
    for (int jit = 0; jit < 2; jit++) {
        cpu_global_init(jit);
        build_setup();
        std::map<std::string, int> fails;
        int nf = 0, skipped = 0;
        for (size_t i = 0; i < cases.size(); i++) {
            Case& k = cases[i];
            if (ref[i].status) { skipped++; if (skipped < 5 && !jit) printf("ref fault %u in %s: %s\n", ref[i].status, k.cat.c_str(), hex(k.t.code, k.t.len).c_str()); continue; }
            TResult o;
            run_case(&cpu, k.t, o, k.alt.empty() ? nullptr : &k.alt);
            if (!jit) ires[i] = o;
            std::string d = diff(k, ref[i], o);
            if (d.empty() && jit) { d = diff(k, ires[i], o); if (!d.empty()) { d = "  (vs interpreter)\n" + d; } }
            if (!d.empty()) {
                nf++;
                if (fails[k.cat]++ < 2 && nf < 400) printf("[%s] FAIL %s fcw=%x code=%s\n%s", cpu_backend(), k.cat.c_str(), k.t.fcw, hex(k.t.code, k.t.len).c_str(), d.c_str());
            }
        }
        for (auto& f : fails) printf("  %-14s %d failures\n", f.first.c_str(), f.second);
        printf("fuzz %-12s: %zu cases, %d failed, %d skipped\n", cpu_backend(), cases.size() - skipped, nf, skipped);
        total_fail += nf + skipped;
    }
    return total_fail ? 1 : 0;
}
