// Minimal AArch64 encoder.
#pragma once
#include "internal.h"
#include <vector>

namespace x86 {

enum Cond { EQ, NE, CS, CC, MI, PL, VS, VC, HI, LS, GE, LT, GT, LE, AL };
constexpr int ZR = 31, SP = 31;

struct A64 {
    std::vector<u32> c;
    int pos() const { return (int)c.size(); }
    void e(u32 v) { c.push_back(v); }
    static u32 sf(bool x) { return x ? 0x80000000u : 0; }

    // add/sub imm
    void addi(int d, int n, u32 i, bool x = false) { e(sf(x) | 0x11000000 | (i & 0xFFF) << 10 | n << 5 | d); }
    void addsi(int d, int n, u32 i, bool x = false) { e(sf(x) | 0x31000000 | (i & 0xFFF) << 10 | n << 5 | d); }
    void subi(int d, int n, u32 i, bool x = false) { e(sf(x) | 0x51000000 | (i & 0xFFF) << 10 | n << 5 | d); }
    void subsi(int d, int n, u32 i, bool x = false) { e(sf(x) | 0x71000000 | (i & 0xFFF) << 10 | n << 5 | d); }
    void cmpi(int n, u32 i, bool x = false) { subsi(ZR, n, i, x); }
    // add/sub reg (shift: 0 lsl 1 lsr 2 asr)
    void add(int d, int n, int m, int sh = 0, int t = 0, bool x = false) { e(sf(x) | 0x0B000000 | t << 22 | m << 16 | sh << 10 | n << 5 | d); }
    void adds(int d, int n, int m, int sh = 0, int t = 0, bool x = false) { e(sf(x) | 0x2B000000 | t << 22 | m << 16 | sh << 10 | n << 5 | d); }
    void sub(int d, int n, int m, int sh = 0, int t = 0, bool x = false) { e(sf(x) | 0x4B000000 | t << 22 | m << 16 | sh << 10 | n << 5 | d); }
    void subs(int d, int n, int m, int sh = 0, int t = 0, bool x = false) { e(sf(x) | 0x6B000000 | t << 22 | m << 16 | sh << 10 | n << 5 | d); }
    void cmp(int n, int m, bool x = false) { subs(ZR, n, m, 0, 0, x); }
    void neg(int d, int m) { sub(d, ZR, m); }
    void addx_uxtw(int d, int n, int m, int sh = 0) { e(0x8B204000 | m << 16 | sh << 10 | n << 5 | d); }
    void adc(int d, int n, int m) { e(0x1A000000 | m << 16 | n << 5 | d); }
    void adcs(int d, int n, int m) { e(0x3A000000 | m << 16 | n << 5 | d); }
    void sbc(int d, int n, int m) { e(0x5A000000 | m << 16 | n << 5 | d); }
    void sbcs(int d, int n, int m) { e(0x7A000000 | m << 16 | n << 5 | d); }
    // logical reg
    void andr(int d, int n, int m, int sh = 0, int t = 0, bool x = false) { e(sf(x) | 0x0A000000 | t << 22 | m << 16 | sh << 10 | n << 5 | d); }
    void bic(int d, int n, int m, bool x = false) { e(sf(x) | 0x0A200000 | m << 16 | n << 5 | d); }
    void orr(int d, int n, int m, int sh = 0, int t = 0, bool x = false) { e(sf(x) | 0x2A000000 | t << 22 | m << 16 | sh << 10 | n << 5 | d); }
    void eor(int d, int n, int m, int sh = 0, int t = 0, bool x = false) { e(sf(x) | 0x4A000000 | t << 22 | m << 16 | sh << 10 | n << 5 | d); }
    void ands(int d, int n, int m, int sh = 0, int t = 0, bool x = false) { e(sf(x) | 0x6A000000 | t << 22 | m << 16 | sh << 10 | n << 5 | d); }
    void tst(int n, int m) { ands(ZR, n, m); }
    void mov(int d, int m, bool x = false) { if (d != m || !x) orr(d, ZR, m, 0, 0, x); }
    void mvn(int d, int m) { e(0x2A2003E0 | m << 16 | d); }

    static bool logimm(u64 v, bool x, u32& enc) {
        int size = x ? 64 : 32;
        if (!x) v = (v & 0xFFFFFFFFu) | (v << 32);
        if (v == 0 || v == ~0ull) return false;
        int es = 64;
        while (es > 2) {
            int h = es / 2; u64 m = (1ull << h) - 1;
            if ((v & m) != ((v >> h) & m)) break;
            es = h;
        }
        u64 m = es == 64 ? ~0ull : (1ull << es) - 1;
        u64 el = v & m;
        int ones = __builtin_popcountll(el);
        // find rotation
        for (int r = 0; r < es; r++) {
            u64 base = ones == 64 ? ~0ull : (1ull << ones) - 1;
            u64 rot = r == 0 ? base : (((base >> r) | (base << (es - r))) & m);
            if (rot == el) {
                u32 N = es == 64, imms = ((~(es * 2 - 1)) & 0x3F) | (ones - 1);
                if (es == 64) imms = ones - 1;
                enc = N << 22 | r << 16 | imms << 10;
                (void)size;
                return true;
            }
        }
        return false;
    }
    bool andi(int d, int n, u64 v, bool x = false) { u32 k; if (!logimm(v, x, k)) return false; e(sf(x) | 0x12000000 | k | n << 5 | d); return true; }
    bool orri(int d, int n, u64 v, bool x = false) { u32 k; if (!logimm(v, x, k)) return false; e(sf(x) | 0x32000000 | k | n << 5 | d); return true; }
    bool eori(int d, int n, u64 v, bool x = false) { u32 k; if (!logimm(v, x, k)) return false; e(sf(x) | 0x52000000 | k | n << 5 | d); return true; }
    bool andsi(int d, int n, u64 v, bool x = false) { u32 k; if (!logimm(v, x, k)) return false; e(sf(x) | 0x72000000 | k | n << 5 | d); return true; }

    void movz(int d, u32 i, int hw = 0, bool x = false) { e(sf(x) | 0x52800000 | hw << 21 | (i & 0xFFFF) << 5 | d); }
    void movn(int d, u32 i, int hw = 0, bool x = false) { e(sf(x) | 0x12800000 | hw << 21 | (i & 0xFFFF) << 5 | d); }
    void movk(int d, u32 i, int hw = 0, bool x = false) { e(sf(x) | 0x72800000 | hw << 21 | (i & 0xFFFF) << 5 | d); }
    void movi(int d, u32 v) {
        if (v <= 0xFFFF) movz(d, v);
        else if (!(v & 0xFFFF)) movz(d, v >> 16, 1);
        else if ((~v) <= 0xFFFF) movn(d, ~v);
        else if (!((~v) & 0xFFFF)) movn(d, (~v) >> 16, 1);
        else if (!orri(d, ZR, v)) { movz(d, v & 0xFFFF); movk(d, v >> 16, 1); }
    }
    void movi64(int d, u64 v) {
        if (v <= 0xFFFFFFFFu) { movi(d, (u32)v); return; }
        bool first = true;
        for (int i = 0; i < 4; i++) {
            u32 h = (v >> (16 * i)) & 0xFFFF;
            if (!h) continue;
            if (first) { movz(d, h, i, true); first = false; } else movk(d, h, i, true);
        }
    }

    // bitfield
    void ubfm(int d, int n, int r, int s, bool x = false) { e((x ? 0xD3400000 : 0x53000000) | r << 16 | s << 10 | n << 5 | d); }
    void sbfm(int d, int n, int r, int s, bool x = false) { e((x ? 0x93400000 : 0x13000000) | r << 16 | s << 10 | n << 5 | d); }
    void bfm(int d, int n, int r, int s, bool x = false) { e((x ? 0xB3400000 : 0x33000000) | r << 16 | s << 10 | n << 5 | d); }
    void lsl(int d, int n, int s, bool x = false) { int w = x ? 64 : 32; ubfm(d, n, (w - s) & (w - 1), w - 1 - s, x); }
    void lsr(int d, int n, int s, bool x = false) { ubfm(d, n, s, x ? 63 : 31, x); }
    void asr(int d, int n, int s, bool x = false) { sbfm(d, n, s, x ? 63 : 31, x); }
    void ubfx(int d, int n, int lsb, int w, bool x = false) { ubfm(d, n, lsb, lsb + w - 1, x); }
    void bfi(int d, int n, int lsb, int w, bool x = false) { int W = x ? 64 : 32; bfm(d, n, (W - lsb) & (W - 1), w - 1, x); }
    void bfxil(int d, int n, int lsb, int w) { bfm(d, n, lsb, lsb + w - 1); }
    void uxtb(int d, int n) { ubfm(d, n, 0, 7); }
    void uxth(int d, int n) { ubfm(d, n, 0, 15); }
    void sxtb(int d, int n) { sbfm(d, n, 0, 7); }
    void sxth(int d, int n) { sbfm(d, n, 0, 15); }
    void sxtw(int d, int n) { sbfm(d, n, 0, 31, true); }
    void extr(int d, int n, int m, int s) { e(0x13800000 | m << 16 | s << 10 | n << 5 | d); }
    void ror(int d, int n, int s) { extr(d, n, n, s); }
    void lslv(int d, int n, int m, bool x = false) { e(sf(x) | 0x1AC02000 | m << 16 | n << 5 | d); }
    void lsrv(int d, int n, int m, bool x = false) { e(sf(x) | 0x1AC02400 | m << 16 | n << 5 | d); }
    void asrv(int d, int n, int m, bool x = false) { e(sf(x) | 0x1AC02800 | m << 16 | n << 5 | d); }
    void rorv(int d, int n, int m) { e(0x1AC02C00 | m << 16 | n << 5 | d); }
    void udiv(int d, int n, int m, bool x = false) { e(sf(x) | 0x1AC00800 | m << 16 | n << 5 | d); }
    void sdiv(int d, int n, int m, bool x = false) { e(sf(x) | 0x1AC00C00 | m << 16 | n << 5 | d); }
    void mul(int d, int n, int m) { e(0x1B007C00 | m << 16 | n << 5 | d); }
    void msub(int d, int n, int m, int a, bool x = false) { e(sf(x) | 0x1B008000 | m << 16 | a << 10 | n << 5 | d); }
    void smull(int d, int n, int m) { e(0x9B207C00 | m << 16 | n << 5 | d); }
    void umull(int d, int n, int m) { e(0x9BA07C00 | m << 16 | n << 5 | d); }
    void rev(int d, int n) { e(0x5AC00800 | n << 5 | d); }
    void rbit(int d, int n) { e(0x5AC00000 | n << 5 | d); }
    void clz(int d, int n) { e(0x5AC01000 | n << 5 | d); }

    void csel(int d, int n, int m, int cc, bool x = false) { e(sf(x) | 0x1A800000 | m << 16 | cc << 12 | n << 5 | d); }
    void csinc(int d, int n, int m, int cc) { e(0x1A800400 | m << 16 | cc << 12 | n << 5 | d); }
    void csinv(int d, int n, int m, int cc) { e(0x5A800000 | m << 16 | cc << 12 | n << 5 | d); }
    void cset(int d, int cc) { csinc(d, ZR, ZR, cc ^ 1); }
    void csetm(int d, int cc) { csinv(d, ZR, ZR, cc ^ 1); }
    void ccmpi(int n, int imm, int nzcv, int cc) { e(0x7A400800 | imm << 16 | cc << 12 | n << 5 | nzcv); }

    void mrs_nzcv(int d) { e(0xD53B4200 | d); }
    void msr_nzcv(int n) { e(0xD51B4200 | n); }
    void cfinv() { e(0xD500401F); }
    void rmif(int n, int sh, int mask) { e(0xBA000400 | sh << 15 | n << 5 | mask); }  // mask: 8 N 4 Z 2 C 1 V

    // load/store [base, widx, uxtw]
    static u32 ldst_sz(int bytes) { return bytes == 1 ? 0 : bytes == 2 ? 1 : bytes == 4 ? 2 : 3; }
    void ldr_r(int t, int n, int m, int bytes = 4) { e(ldst_sz(bytes) << 30 | 0x38604800 | m << 16 | n << 5 | t); }
    void str_r(int t, int n, int m, int bytes = 4) { e(ldst_sz(bytes) << 30 | 0x38204800 | m << 16 | n << 5 | t); }
    void ldrs_r(int t, int n, int m, int bytes) { e(ldst_sz(bytes) << 30 | 0x38E04800 | m << 16 | n << 5 | t); }  // sign-extend to W
    void ldr_rx(int t, int n, int m, int bytes, bool scaled) { e(ldst_sz(bytes) << 30 | 0x38606800 | m << 16 | (scaled ? 1 << 12 : 0) | n << 5 | t); }
    void str_rx(int t, int n, int m, int bytes, bool scaled) { e(ldst_sz(bytes) << 30 | 0x38206800 | m << 16 | (scaled ? 1 << 12 : 0) | n << 5 | t); }
    void ldr(int t, int n, int off, int bytes = 4) { e(ldst_sz(bytes) << 30 | 0x39400000 | (off / bytes) << 10 | n << 5 | t); }
    void str(int t, int n, int off, int bytes = 4) { e(ldst_sz(bytes) << 30 | 0x39000000 | (off / bytes) << 10 | n << 5 | t); }
    void ldur(int t, int n, int off, int bytes = 4) { e(ldst_sz(bytes) << 30 | 0x38400000 | (off & 0x1FF) << 12 | n << 5 | t); }
    void stur(int t, int n, int off, int bytes = 4) { e(ldst_sz(bytes) << 30 | 0x38000000 | (off & 0x1FF) << 12 | n << 5 | t); }
    void ldp(int a, int b, int n, int off, bool x = false) { e((x ? 0xA9400000 : 0x29400000) | ((off / (x ? 8 : 4)) & 0x7F) << 15 | b << 10 | n << 5 | a); }
    void stp(int a, int b, int n, int off, bool x = false) { e((x ? 0xA9000000 : 0x29000000) | ((off / (x ? 8 : 4)) & 0x7F) << 15 | b << 10 | n << 5 | a); }

    // branches (offsets in instructions)
    static u32 enc_b(s64 off) { return 0x14000000 | ((u32)off & 0x3FFFFFF); }
    static u32 enc_bl(s64 off) { return 0x94000000 | ((u32)off & 0x3FFFFFF); }
    int b() { e(0x14000000); return pos() - 1; }
    int bl() { e(0x94000000); return pos() - 1; }
    int bc(int cc) { e(0x54000000 | cc); return pos() - 1; }
    int cbz(int t, bool x = false) { e(sf(x) | 0x34000000 | t); return pos() - 1; }
    int cbnz(int t, bool x = false) { e(sf(x) | 0x35000000 | t); return pos() - 1; }
    int tbz(int t, int bit) { e(0x36000000 | (bit >> 5) << 31 | (bit & 31) << 19 | t); return pos() - 1; }
    int tbnz(int t, int bit) { e(0x37000000 | (bit >> 5) << 31 | (bit & 31) << 19 | t); return pos() - 1; }
    void patch(int at, int to) {
        u32 i = c[at]; s32 off = to - at;
        if ((i & 0x7C000000) == 0x14000000) c[at] = (i & 0xFC000000) | (off & 0x3FFFFFF);
        else if ((i & 0x7E000000) == 0x36000000) c[at] = (i & 0xFFF8001F) | (off & 0x3FFF) << 5;
        else c[at] = (i & 0xFF00001F) | (off & 0x7FFFF) << 5;
    }
    void here(int at) { patch(at, pos()); }
    void br(int n) { e(0xD61F0000 | n << 5); }
    void blr(int n) { e(0xD63F0000 | n << 5); }
    void ret() { e(0xD65F03C0); }
    void nop() { e(0xD503201F); }
    void adr(int d, int bytes) { e(0x10000000 | (bytes & 3) << 29 | ((bytes >> 2) & 0x7FFFF) << 5 | d); }

    // FP (double unless noted)
    void fldr_r(int t, int n, int m, bool dbl = true) { e((dbl ? 0xFC604800 : 0xBC604800) | m << 16 | n << 5 | t); }
    void fstr_r(int t, int n, int m, bool dbl = true) { e((dbl ? 0xFC204800 : 0xBC204800) | m << 16 | n << 5 | t); }
    void fldr_rx(int t, int n, int m) { e(0xFC607800 | m << 16 | n << 5 | t); }
    void fstr_rx(int t, int n, int m) { e(0xFC207800 | m << 16 | n << 5 | t); }
    void fldr(int t, int n, int off) { e(0xFD400000 | (off / 8) << 10 | n << 5 | t); }
    void fstr(int t, int n, int off) { e(0xFD000000 | (off / 8) << 10 | n << 5 | t); }
    void fldp(int a, int b, int n, int off) { e(0x6D400000 | ((off / 8) & 0x7F) << 15 | b << 10 | n << 5 | a); }
    void fstp(int a, int b, int n, int off) { e(0x6D000000 | ((off / 8) & 0x7F) << 15 | b << 10 | n << 5 | a); }
    void fmul(int d, int n, int m) { e(0x1E600800 | m << 16 | n << 5 | d); }
    void fdiv(int d, int n, int m) { e(0x1E601800 | m << 16 | n << 5 | d); }
    void fadd(int d, int n, int m) { e(0x1E602800 | m << 16 | n << 5 | d); }
    void fsub(int d, int n, int m) { e(0x1E603800 | m << 16 | n << 5 | d); }
    void fmov(int d, int n) { if (d != n) e(0x1E604000 | n << 5 | d); }
    void fabs_(int d, int n) { e(0x1E60C000 | n << 5 | d); }
    void fneg(int d, int n) { e(0x1E614000 | n << 5 | d); }
    void fsqrt(int d, int n) { e(0x1E61C000 | n << 5 | d); }
    void fcvt_ds(int d, int n) { e(0x1E22C000 | n << 5 | d); }  // s -> d
    void fcvt_sd(int d, int n) { e(0x1E624000 | n << 5 | d); }  // d -> s
    void frint(int d, int n, int rc) { static const u32 o[4] = {0x1E644000, 0x1E654000, 0x1E64C000, 0x1E65C000}; e(o[rc] | n << 5 | d); }
    void fcmp(int n, int m) { e(0x1E602000 | m << 16 | n << 5); }
    void fcmp0(int n) { e(0x1E602008 | n << 5); }
    void fcsel(int d, int n, int m, int cc) { e(0x1E600C00 | m << 16 | cc << 12 | n << 5 | d); }
    void fmov_dx(int d, int n) { e(0x9E670000 | n << 5 | d); }
    void fmov_xd(int d, int n) { e(0x9E660000 | n << 5 | d); }
    void fmov1(int d) { e(0x1E6E1000 | d); }
    void scvtf(int d, int n, bool x = false) { e((x ? 0x9E620000 : 0x1E620000) | n << 5 | d); }
    void fcvtzs(int d, int n, bool x = false) { e((x ? 0x9E780000 : 0x1E780000) | n << 5 | d); }
    void fmov_sw(int d, int n) { e(0x1E270000 | n << 5 | d); }
    void fmov_ws(int d, int n) { e(0x1E260000 | n << 5 | d); }

    // NEON. sz: 0 b 1 h 2 s 3 d. Bases are for the 64-bit (Q=0) form.
    enum : u32 {
        V_ADD = 0x0E208400, V_SUB = 0x2E208400, V_SQADD = 0x0E200C00, V_UQADD = 0x2E200C00,
        V_SQSUB = 0x0E202C00, V_UQSUB = 0x2E202C00, V_CMGT = 0x0E203400, V_CMEQ = 0x2E208C00,
        V_MUL = 0x0E209C00, V_SSHL = 0x0E204400, V_USHL = 0x2E204400, V_ADDP = 0x0E20BC00,
        V_AND = 0x0E201C00, V_BIC = 0x0E601C00, V_ORR = 0x0EA01C00, V_EOR = 0x2E201C00,
        V_ZIP1 = 0x0E003800, V_ZIP2 = 0x0E007800, V_SMULL = 0x0E20C000,
    };
    void v3(u32 base, int sz, int d, int n, int m) { e(base | sz << 22 | m << 16 | n << 5 | d); }
    void vmov(int d, int n) { if (d != n) v3(V_ORR, 0, d, n, n); }
    void vzero(int d) { e(0x2F00E400 | d); }                       // movi d, #0
    void vdup(int sz, int d, int n) { e(0x0E000C00 | (1 << sz) << 16 | n << 5 | d); }
    void vins_d1(int d, int n) { e(0x6E180400 | n << 5 | d); }     // ins vd.d[1], vn.d[0]
    void vsqxtn(int sz, int d, int n) { e(0x0E214800 | sz << 22 | n << 5 | d); }
    void vsqxtun(int sz, int d, int n) { e(0x2E212800 | sz << 22 | n << 5 | d); }
    void vshrn(int w, int d, int n, int s) { e(0x0F008400 | (2 * w - s) << 16 | n << 5 | d); }
    // Immediate shifts; w = lane bits, s in [1, w] for right and [0, w) for left.
    void vshift(u32 base, int w, int d, int n, int s) {
        u32 b = w == 64 ? (base & 0x20000000) | 0x5F000400 : base;
        e(b | (2 * w - s) << 16 | n << 5 | d);
    }
    void vsshr(int w, int d, int n, int s) { vshift(0x0F000400, w, d, n, s); }
    void vushr(int w, int d, int n, int s) { vshift(0x2F000400, w, d, n, s); }
    void vshl(int w, int d, int n, int s) { e((w == 64 ? 0x5F005400 : 0x0F005400) | (w + s) << 16 | n << 5 | d); }
};

}  // namespace x86
