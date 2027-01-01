// x86-32 -> AArch64 dynamic recompiler.
#include "internal.h"
#include <TargetConditionals.h>

#if !TARGET_OS_OSX || !defined(__aarch64__)
namespace x86 {
bool jit_init() { return false; }
int jit_run(Cpu*, s64) { return CPU_BUDGET; }
void jit_shutdown() {}
}
#else

#include "a64.h"
#include <sys/mman.h>
#include <pthread.h>
#include <libkern/OSCacheControl.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <memory>

namespace x86 {
namespace {

// Host register assignment.
constexpr int G0 = 19;     // w19..w26 = guest regs
constexpr int RMEM = 27;
constexpr int RCPU = 28;
constexpr int RBUD = 16;
constexpr int RSMC = 17;
constexpr int RPF = 14;    // low byte determines PF
constexpr int RAF = 13;    // bit 4 = AF
constexpr int REA = 8;
constexpr int T0 = 0, T1 = 1, T2 = 2, T3 = 3, T4 = 4, T5 = 5, T6 = 6, T7 = 7;
constexpr int TS = 9;      // smc scratch
constexpr int SA = 10, SB = 11;  // smc stub args
constexpr int TF = 12;     // flag scratch
constexpr int TX = 15;     // flag save scratch
inline int G(int r) { return G0 + r; }

enum { R_LINK, R_MISS, R_BUDGET, R_STEP };

struct JBlock;
struct JLink {
    u32* site;
    u32* stub;
    u32 target;
    JBlock* to;
};
struct JBlock {
    CBlock cb;
    u32* code;
    JLink links[2];
    int nlinks;
    int n;
    std::vector<JLink*> incoming;
};

constexpr size_t CODE_SIZE = 96u << 20;
u32* code_base;
u32* code_ptr;
u32* code_end;
u32* code_start;
std::vector<std::unique_ptr<JBlock>> blocks;
int depth = 0;
bool dump = false;

constexpr int LBITS = 14;
struct LEnt { u64 eip; u32* code; };
LEnt* ltab;
inline u32 lidx(u32 a) { return a & ((1u << LBITS) - 1); }

// Shared trampolines.
void* (*tr_enter)(Cpu*, void*);
u32 *tr_exit, *tr_smc, *tr_interp, *tr_disp;
u32 ftab[32];  // nzcv after fcmp -> x87 C bits; [16..] -> canonical nzcv | !PF

void jit_w(bool on) { pthread_jit_write_protect_np(on ? 0 : 1); }
void patch_b(u32* at, u32* to) {
    jit_w(true);
    *at = A64::enc_b(to - at);
    jit_w(false);
    sys_icache_invalidate(at, 4);
}

// ---- flag conversion ----
inline void flags_to_j(Priv* p) {
    u32 f = p->flags;
    p->j_nzcv = ((f & F_SF) ? 1u << 31 : 0) | ((f & F_ZF) ? 1u << 30 : 0) | ((f & F_CF) ? 0 : 1u << 29) | ((f & F_OF) ? 1u << 28 : 0);
    p->j_pf = (f & F_PF) ? 0 : 1;
    p->j_af = f & F_AF;
}
inline void flags_from_j(Priv* p) {
    u32 n = p->j_nzcv;
    u32 f = parity_tab[p->j_pf & 0xFF] | (p->j_af & F_AF);
    if (n & (1u << 31)) f |= F_SF;
    if (n & (1u << 30)) f |= F_ZF;
    if (!(n & (1u << 29))) f |= F_CF;
    if (n & (1u << 28)) f |= F_OF;
    p->flags = (p->flags & ~F_ARITH) | f;
}

u32 h_smc(u32 addr, u32 len) { return smc_write(addr, len) ? 1 : 0; }
// Returns nonzero if the block must be left.
u32 h_interp(Cpu* c, u32 next) {
    Priv* p = P(c);
    flags_from_j(p);
    u32 g = smc_gen;
    int n = interp_step(c);
    p->j_budget -= n - 1;
    flags_to_j(p);
    return (g != smc_gen || c->eip != next) ? 1 : 0;
}

// ---------------- trampolines ----------------
void emit_spill(A64& a) {
    for (int i = 0; i < 8; i += 2) a.stp(G(i), G(i + 1), RCPU, OFF_R(i));
    a.mrs_nzcv(TX);
    a.str(TX, RCPU, OFF_P(j_nzcv));
    a.str(RPF, RCPU, OFF_P(j_pf)); a.str(RAF, RCPU, OFF_P(j_af));
    a.str(RBUD, RCPU, OFF_P(j_budget), 8);
}
void emit_fill(A64& a) {
    for (int i = 0; i < 8; i += 2) a.ldp(G(i), G(i + 1), RCPU, OFF_R(i));
    a.ldr(TX, RCPU, OFF_P(j_nzcv));
    a.msr_nzcv(TX);
    a.ldr(RPF, RCPU, OFF_P(j_pf)); a.ldr(RAF, RCPU, OFF_P(j_af));
    a.ldr(RBUD, RCPU, OFF_P(j_budget), 8);
    a.ldr(RSMC, RCPU, OFF_P(j_smc), 8);
}

void build_trampolines() {
    A64 a;
    // enter(x0 = cpu, x1 = code)
    a.subi(SP, SP, 176, true);
    for (int i = 0; i < 10; i += 2) a.stp(19 + i, 20 + i, SP, i * 8, true);
    a.stp(29, 30, SP, 80, true);
    for (int i = 0; i < 8; i += 2) a.fstp(8 + i, 9 + i, SP, 96 + i * 8);
    a.mov(RCPU, 0, true);
    a.ldr(RMEM, RCPU, OFF_P(j_mem), 8);
    emit_fill(a);
    a.br(1);

    // exit: w0 = eip, x1 = link, w2 = reason
    int ex = a.pos();
    a.str(0, RCPU, offsetof(Cpu, eip));
    a.str(1, RCPU, OFF_P(j_link), 8);
    a.str(2, RCPU, OFF_P(j_reason));
    emit_spill(a);
    for (int i = 0; i < 10; i += 2) a.ldp(19 + i, 20 + i, SP, i * 8, true);
    a.ldp(29, 30, SP, 80, true);
    for (int i = 0; i < 8; i += 2) a.fldp(8 + i, 9 + i, SP, 96 + i * 8);
    a.addi(SP, SP, 176, true);
    a.ret();

    // indirect dispatch: w0 = eip. Clobbers x1-x3.
    int dp = a.pos();
    a.ldr(1, RCPU, OFF_P(j_ltab), 8);
    a.ubfx(2, 0, 0, LBITS);
    a.add(1, 1, 2, 4, 0, true);
    a.ldp(2, 3, 1, 0, true);
    a.eor(2, 2, 0);
    int miss = a.cbnz(2);
    a.br(3);
    a.here(miss);
    a.movi(1, 0);
    a.movi(2, R_MISS);
    a.patch(a.b(), ex);

    // smc slow: w10 = addr, w11 = len -> w10 = killed. Preserves everything else.
    int sm = a.pos();
    a.subi(SP, SP, 16 * 22, true);
    for (int i = 0; i < 10; i += 2) a.stp(i, i + 1, SP, i * 8, true);
    a.stp(12, 13, SP, 80, true); a.stp(14, 15, SP, 96, true); a.stp(16, 30, SP, 112, true);
    a.mrs_nzcv(0); a.str(0, SP, 128, 8);
    for (int i = 0; i < 8; i += 2) a.fstp(i, i + 1, SP, 144 + i * 8);
    for (int i = 0; i < 16; i += 2) a.fstp(16 + i, 17 + i, SP, 208 + i * 8);
    a.mov(0, SA); a.mov(1, SB);
    a.movi64(9, (u64)&h_smc); a.blr(9);
    a.mov(SA, 0);
    a.ldr(0, SP, 128, 8); a.msr_nzcv(0);
    for (int i = 0; i < 8; i += 2) a.fldp(i, i + 1, SP, 144 + i * 8);
    for (int i = 0; i < 16; i += 2) a.fldp(16 + i, 17 + i, SP, 208 + i * 8);
    for (int i = 0; i < 10; i += 2) a.ldp(i, i + 1, SP, i * 8, true);
    a.ldp(12, 13, SP, 80, true); a.ldp(14, 15, SP, 96, true); a.ldp(16, 30, SP, 112, true);
    a.ldr(RSMC, RCPU, OFF_P(j_smc), 8);
    a.addi(SP, SP, 16 * 22, true);
    a.ret();

    // interp: w0 = eip, w1 = next -> w0 = leave
    int in = a.pos();
    a.str(30, SP, 160, 8);  // on the stack: an exception hook may reenter cpu_run
    a.str(0, RCPU, offsetof(Cpu, eip));
    emit_spill(a);
    a.mov(0, RCPU, true);
    a.movi64(9, (u64)&h_interp); a.blr(9);
    emit_fill(a);
    a.ldr(30, SP, 160, 8);
    a.ret();

    jit_w(true);
    memcpy(code_ptr, a.c.data(), a.c.size() * 4);
    jit_w(false);
    sys_icache_invalidate(code_ptr, a.c.size() * 4);
    tr_enter = (void* (*)(Cpu*, void*))code_ptr;
    tr_exit = code_ptr + ex; tr_disp = code_ptr + dp; tr_smc = code_ptr + sm; tr_interp = code_ptr + in;
    code_ptr += (a.c.size() + 15) & ~15;
    code_start = code_ptr;
}

// ---------------- translator ----------------
enum FSt { CANON, ADDC, LOGC };
constexpr int CT = 100, CF_ = 101;  // constant true / false

struct FpuSt {
    bool on = false;
    int top = 0;          // relative to entry top
    s8 reg[8];            // host reg holding slot k (k = rel & 7), -1 if none
    bool dirty[8];
    s8 tag[8];            // -1 unknown, 0 empty, 1 valid
    u32 used = 0;         // host regs in use (bit per d16..d31)
    bool mm = false;      // MMX mode: mm0-7 cached in d8-d15
    u8 mm_have = 0, mm_dirty = 0;
};

struct Fix { int at; u32* to; };

struct Stub {
    enum K { SMC, BAIL, LINK, BUDGET, LEAVE } k;
    int at;        // branch site
    int resume;
    int reg, len;
    u32 eip;
    u32 arg;
    FSt fs;
    FpuSt fp;
    int link;
};

struct Jit {
    A64 a;
    std::vector<Fix> fixes;
    std::vector<Stub> stubs;
    JBlock* blk;
    FSt fs = CANON;
    FpuSt fp;
    const Insn* in;
    u32 live;      // flags live after current insn
    u32 live_in;   // flags live before current insn
    int remaining; // insns left in block incl. current
    int link_site[2];
    u32 link_tgt[2];
    int nlinks = 0;
    bool ended = false;

    void babs(u32* to) { fixes.push_back({a.b(), to}); }
    void blabs(u32* to) { fixes.push_back({a.bl(), to}); }

    // ---------- flags ----------
    void canon() {
        if (fs != CANON) { a.cfinv(); fs = CANON; }
    }
    // Map x86 cc to an ARM condition, possibly canonicalizing.
    int cc(int c) {
        static const int sub[16] = {VS, VC, CC, CS, EQ, NE, LS, HI, MI, PL, -1, -1, LT, GE, LE, GT};
        static const int add[16] = {VS, VC, CS, CC, EQ, NE, -1, -1, MI, PL, -1, -1, LT, GE, LE, GT};
        static const int lg[16] = {CF_, CT, CF_, CT, EQ, NE, EQ, NE, MI, PL, -1, -1, MI, PL, -1, -1};
        if (c == 10 || c == 11) return parity_cc(c);
        int r = fs == CANON ? sub[c] : fs == ADDC ? add[c] : lg[c];
        if (r < 0) { canon(); r = sub[c]; }
        return r;
    }
    int parity_cc(int c) {
        // Test parity in NZCV; cc_done() restores the saved flags.
        canon();
        a.mrs_nzcv(TX);
        a.uxtb(TF, RPF);
        a.eor(TF, TF, TF, 4, 1);
        a.eor(TF, TF, TF, 2, 1);
        a.eor(TF, TF, TF, 1, 1);
        a.andsi(ZR, TF, 1);
        pf_saved = true;
        return c == 10 ? EQ : NE;
    }
    bool pf_saved = false;
    void cc_done() { if (pf_saved) { a.msr_nzcv(TX); pf_saved = false; } }

    void get_cf(int d) {  // d = CF (0/1)
        if (fs == LOGC) a.movi(d, 0);
        else a.cset(d, fs == CANON ? CC : CS);
    }
    void set_pf(int r) { if (live & F_PF) a.mov(RPF, r); }
    bool need_nzcv() { return live & (F_CF | F_ZF | F_SF | F_OF); }
    // Set NZCV from result in r (32-bit, sign in bit 31), cf in rc (0/1), of in ro (0/1 or -1 for 0).
    void build_flags(int r, int rc, int ro) {
        a.tst(r, r);
        if (rc >= 0) {
            a.eori(TF, rc, 1);
            if (ro >= 0) a.orr(TF, ro, TF, 1);
            else a.lsl(TF, TF, 1);
            a.rmif(TF, 0, 3);
        } else {
            if (ro >= 0) { a.orri(TF, ro, 2); a.rmif(TF, 0, 3); }
            else a.cfinv();
        }
        fs = CANON;
    }
    // Replace CF (and optionally OF) keeping the rest.
    void set_cf_of(int rc, int ro) {
        canon();
        a.eori(TF, rc, 1);
        if (ro >= 0) { a.orr(TF, ro, TF, 1); a.rmif(TF, 0, 3); }
        else a.rmif(TF, 63, 2);  // rotate right 63 => bit0 -> bit1
    }

    // ---------- operands ----------
    void addimm(int d, int n, u32 v) {
        if (!v) { a.mov(d, n); return; }
        if (v < 4096) a.addi(d, n, v);
        else if ((u32)-v < 4096) a.subi(d, n, (u32)-v);
        else if (!(v & 0xFFF) && v < (1u << 24)) a.e(0x11400000 | (v >> 12) << 10 | n << 5 | d);
        else { a.movi(T7, v); a.add(d, n, T7); }
    }
    int ea(bool seg = true) {
        const Insn& i = *in;
        bool f = seg && i.seg == 0x64;
        u32 d = (u32)i.disp;
        int r;
        if (i.base < 0 && i.index < 0) { a.movi(REA, d); r = REA; }
        else if (i.index < 0) {
            if (!d && !f) return G(i.base);
            addimm(REA, G(i.base), d); r = REA;
        } else if (i.base < 0) {
            if (i.scale) a.lsl(REA, G(i.index), i.scale); else a.mov(REA, G(i.index));
            addimm(REA, REA, d); r = REA;
        } else {
            a.add(REA, G(i.base), G(i.index), i.scale);
            addimm(REA, REA, d); r = REA;
        }
        if (f) { a.ldr(T7, RCPU, offsetof(Cpu, fsbase)); a.add(REA, r, T7); }
        return REA;
    }
    // guest register read, zero-extended
    int rd_r(int r, int b, int tmp) {
        if (b == 32) return G(r);
        if (b == 16) a.uxth(tmp, G(r));
        else if (r < 4) a.uxtb(tmp, G(r));
        else a.ubfx(tmp, G(r - 4), 8, 8);
        return tmp;
    }
    void wr_r(int r, int b, int src) {
        if (b == 32) a.mov(G(r), src);
        else if (b == 16) a.bfi(G(r), src, 0, 16);
        else if (r < 4) a.bfi(G(r), src, 0, 8);
        else a.bfi(G(r - 4), src, 8, 8);
    }
    int addr = -1;
    int rd_e(int b, int tmp) {
        if (!in->mem) return rd_r(in->rm, b, tmp);
        a.ldr_r(tmp, RMEM, addr, b / 8);
        return tmp;
    }
    void wr_e(int b, int src) {
        if (!in->mem) wr_r(in->rm, b, src);
        else a.str_r(src, RMEM, addr, b / 8);
    }
    // Destination register for computing a result destined for E or G.
    int dst_for(int r, int b, int tmp) { return b == 32 ? G(r) : tmp; }

    // ---------- side exits ----------
    void smc(int r, int len) {
        a.ubfx(TS, r, SMC_SHIFT, SMC_BITS);
        a.ldr_r(TS, RSMC, TS, 1);
        Stub s{}; s.k = Stub::SMC; s.at = a.cbnz(TS); s.resume = a.pos(); s.reg = r; s.len = len;
        s.eip = in->eip; s.arg = 1; s.fs = fs; s.fp = fp;
        stubs.push_back(s);
    }
    void bail(int at, u32 n = 1) {
        Stub s{}; s.k = Stub::BAIL; s.at = at; s.eip = in->eip; s.arg = n; s.fs = fs; s.fp = fp;
        stubs.push_back(s);
    }
    void mem_setup(int wlen) {
        addr = -1;
        if (in->mem) { addr = ea(); if (wlen) smc(addr, wlen); }
    }

    // ---------- ALU ----------
    // Computes dst = x op y. x, y are host regs holding zero-extended values (or raw for 32).
    // If immop, y is ignored and imm used.
    void alu(int op, int b, int dst, int x, int y, bool isimm, u32 imm) {
        u32 mask = b == 32 ? ~0u : (1u << b) - 1;
        imm &= mask;
        bool wb = op < 7;
        int o = op == 8 ? 4 : op;
        bool fl = need_nzcv();
        if (!wb && !live) return;
        int sh = 32 - b;

        if (o == 1 || o == 4 || o == 6) {
            int d = wb ? dst : T5;
            if (o == 4 && fl && b == 32) {
                if (isimm) { if (!a.andsi(wb ? d : ZR, x, imm)) { a.movi(T6, imm); a.ands(wb ? d : ZR, x, T6); } }
                else a.ands(wb ? d : ZR, x, y);
                fs = LOGC;
                if (live & F_PF) {
                    if (wb) a.mov(RPF, d);
                    else if (isimm) { a.movi(T6, imm & 0xFF); a.andr(RPF, x, T6); }
                    else a.andr(RPF, x, y);
                }
                if (live & F_AF) a.movi(RAF, 0);
                return;
            }
            if (isimm) {
                bool ok = o == 1 ? a.orri(d, x, imm) : o == 4 ? a.andi(d, x, imm) : a.eori(d, x, imm);
                if (!ok) {
                    if (o == 4 && imm == 0) a.movi(d, 0);
                    else if ((o == 1 || o == 6) && imm == 0) a.mov(d, x);
                    else if (o == 4 && imm == ~0u) a.mov(d, x);
                    else { a.movi(T6, imm); y = T6; isimm = false; }
                }
            }
            if (!isimm) { if (o == 1) a.orr(d, x, y); else if (o == 4) a.andr(d, x, y); else a.eor(d, x, y); }
            if (fl) { if (sh) { a.lsl(T4, d, sh); a.tst(T4, T4); } else a.tst(d, d); fs = LOGC; }
            set_pf(d);
            if (live & F_AF) a.movi(RAF, 0);
            return;
        }
        if (o == 2 || o == 3) {  // 32-bit only
            if (isimm) { a.movi(T6, imm); y = T6; }
            if (live & F_AF) a.eor(RAF, x, y);
            if (o == 2) {
                if (fs != ADDC) { if (fs == CANON) a.cfinv(); }
                a.adcs(dst, x, y); fs = ADDC;
            } else {
                canon();
                a.sbcs(dst, x, y); fs = CANON;
            }
            if (live & F_AF) a.eor(RAF, RAF, dst);
            set_pf(dst);
            return;
        }
        bool isadd = o == 0;
        if (!fl) {
            int d = wb ? dst : T5;
            if (isimm) addimm(d, x, isadd ? imm : (u32)-imm);
            else if (isadd) a.add(d, x, y); else a.sub(d, x, y);
            set_pf(d);
            return;
        }
        if (live & F_AF) {
            if (isimm) { a.movi(T6, imm & 0xFF); a.eor(RAF, x, T6); } else a.eor(RAF, x, y);
        }
        if (b == 32) {
            int d = wb ? dst : ZR;
            if (isimm) {
                if (imm < 4096) { if (isadd) a.addsi(d, x, imm); else a.subsi(d, x, imm); }
                else { a.movi(T6, imm); if (isadd) a.adds(d, x, T6); else a.subs(d, x, T6); }
            } else if (isadd) a.adds(d, x, y); else a.subs(d, x, y);
            if ((live & (F_PF | F_AF))) {
                int r = d;
                if (!wb) { if (isimm) addimm(T5, x, isadd ? imm : (u32)-imm); else if (isadd) a.add(T5, x, y); else a.sub(T5, x, y); r = T5; }
                set_pf(r);
                if (live & F_AF) a.eor(RAF, RAF, r);
            }
        } else {
            a.lsl(T4, x, sh);
            if (isimm) { a.movi(T6, imm << sh); y = T6; }
            int r = wb ? dst : T5;
            if (isadd) a.adds(T4, T4, y, isimm ? 0 : sh); else a.subs(T4, T4, y, isimm ? 0 : sh);
            a.lsr(r, T4, sh);
            set_pf(r);
            if (live & F_AF) a.eor(RAF, RAF, r);
        }
        fs = isadd ? ADDC : CANON;
    }

    void fix_live() {
        // AF/PF-only liveness: treat as needing full flags for simplicity.
        if (live) live |= F_ZF;
    }

    bool do_alu(int op, int b, int form, u32 imm) {
        // form 0: E op= G, 1: G op= E, 2: E op= imm, 3: acc op= imm
        bool wb = op < 7;
        if ((op == 2 || op == 3) && b != 32) return false;
        if (!wb && !live) return true;
        fix_live();
        if (form == 3) {
            int x = rd_r(0, b, T0);
            int d = dst_for(0, b, T0);
            alu(op, b, d, x, 0, true, imm);
            if (wb && b != 32) wr_r(0, b, d);
            return true;
        }
        mem_setup(form != 1 && wb ? b / 8 : 0);
        if (form == 1 || (form == 0 && !in->mem)) {
            int dr = form == 1 ? in->reg : in->rm;
            int y = form == 1 ? rd_e(b, T1) : rd_r(in->reg, b, T1);
            int x = rd_r(dr, b, T0);
            int d = dst_for(dr, b, T0);
            alu(op, b, d, x, y, false, 0);
            if (wb && b != 32) wr_r(dr, b, d);
        } else if (form == 0) {
            int x = rd_e(b, T0), y = rd_r(in->reg, b, T1);
            alu(op, b, T0, x, y, false, 0);
            if (wb) wr_e(b, T0);
        } else {
            int x = rd_e(b, T0);
            int d = in->mem ? T0 : dst_for(in->rm, b, T0);
            alu(op, b, d, x, 0, true, imm);
            if (wb && (in->mem || b != 32)) wr_e(b, d);
        }
        return true;
    }

    void incdec(bool dec, int b, int r) {  // r<0 => memory at addr
        int x, d;
        if (r < 0) { a.ldr_r(T0, RMEM, addr, b / 8); x = d = T0; }
        else { x = rd_r(r, b, T0); d = dst_for(r, b, T0); }
        u32 lv = live & ~F_CF;
        if (!lv) {
            if (dec) a.subi(d, x, 1); else a.addi(d, x, 1);
        } else {
            bool keepc = live & F_CF;
            if (keepc) get_cf(T3);
            if (live & F_AF) a.eori(RAF, x, 1);
            if (b == 32) { if (dec) a.subsi(d, x, 1); else a.addsi(d, x, 1); }
            else {
                a.lsl(T4, x, 32 - b);
                a.movi(T6, 1u << (32 - b));
                if (dec) a.subs(T4, T4, T6); else a.adds(T4, T4, T6);
                a.lsr(d, T4, 32 - b);
            }
            fs = dec ? CANON : ADDC;
            set_pf(d);
            if (live & F_AF) a.eor(RAF, RAF, d);
            if (keepc) {
                if (dec) { a.eori(T3, T3, 1); a.rmif(T3, 63, 2); }
                else a.rmif(T3, 63, 2);
            }
        }
        if (r < 0) a.str_r(d, RMEM, addr, b / 8);
        else if (b != 32) wr_r(r, b, d);
    }

    // ---------- shifts ----------
    bool shift_imm(int op, int b, u32 n) {
        n &= 31;
        if (op == 2 || op == 3) return false;
        if (op == 6) op = 4;
        if (!n) return true;
        if (b != 32 && n >= (u32)b) return false;
        mem_setup(b / 8);
        bool reg32 = !in->mem && b == 32;
        int x = rd_e(b, T0);
        int d = reg32 ? x : T1;
        if (op <= 1) {
            u32 k = n % b;
            bool fl = live & (F_CF | F_OF);
            if (b == 32) a.ror(d, x, op == 0 ? 32 - k : k);
            else {
                if (op == 0) { a.lsl(T2, x, k); a.orr(d, T2, x, b - k, 1); }
                else { a.lsr(T2, x, k); a.orr(d, T2, x, b - k); }
                if (b == 8) a.uxtb(d, d); else a.uxth(d, d);
            }
            if (fl) {
                if (op == 0) { a.ubfx(T2, d, 0, 1); a.ubfx(T3, d, b - 1, 1); a.eor(T3, T3, T2); }
                else { a.ubfx(T2, d, b - 1, 1); a.ubfx(T3, d, b - 2, 1); a.eor(T3, T3, T2); }
                set_cf_of(T2, T3);
            }
            if (!reg32) wr_e(b, d);
            return true;
        }
        bool fl = live != 0;
        if (fl) {
            if (op == 4) a.ubfx(T2, x, b - n, 1); else a.ubfx(T2, x, n - 1, 1);
            if (op == 5) a.ubfx(T3, x, b - 1, 1);
        }
        if (op == 4) { a.lsl(d, x, n); if (b == 8) a.uxtb(d, d); else if (b == 16) a.uxth(d, d); }
        else if (op == 5) a.lsr(d, x, n);
        else {
            if (b == 32) a.asr(d, x, n);
            else { if (b == 8) a.sxtb(T4, x); else a.sxth(T4, x); a.asr(d, T4, n); }
        }
        if (fl) {
            if (op == 4) { a.ubfx(T3, d, b - 1, 1); a.eor(T3, T3, T2); }
            int r = d;
            if (b != 32) { a.lsl(T4, d, 32 - b); r = T4; }
            build_flags(r, T2, op == 7 ? -1 : T3);
            set_pf(d);
            if (live & F_AF) a.movi(RAF, 0);
        }
        if (!reg32) wr_e(b, d);
        return true;
    }

    bool shift_cl(int op, int b) {
        if (op == 6) op = 4;
        if (b != 32 || op == 2 || op == 3) return false;
        if (op <= 1 && (live & (F_CF | F_OF))) return false;
        mem_setup(4);
        int x = rd_e(32, T0);
        int d = in->mem ? T0 : x;
        int cnt = G(ECX);
        if (op <= 1) {
            if (op == 0) { a.neg(T2, cnt); a.rorv(d, x, T2); } else a.rorv(d, x, cnt);
            if (in->mem) wr_e(32, d);
            return true;
        }
        auto sh = [&](int dd) { if (op == 4) a.lslv(dd, x, cnt); else if (op == 5) a.lsrv(dd, x, cnt); else a.asrv(dd, x, cnt); };
        if (!live) { sh(d); if (in->mem) wr_e(32, d); return true; }
        canon();
        a.ubfx(T5, cnt, 0, 5);
        int skip = a.cbz(T5);
        if (op == 4) { a.neg(T2, T5); a.lsrv(T2, x, T2); }
        else { a.subi(T2, T5, 1); a.lsrv(T2, x, T2); }
        a.ubfx(T2, T2, 0, 1);
        if (op == 5) a.lsr(T3, x, 31);
        sh(d);
        if (op == 4) a.eor(T3, T2, d, 31, 1);
        build_flags(d, T2, op == 7 ? -1 : T3);
        set_pf(d);
        if (live & F_AF) a.movi(RAF, 0);
        if (in->mem) wr_e(32, d);
        a.here(skip);
        return true;
    }

    bool shd(bool left, bool cl) {
        u32 n = in->imm & 31;
        if (cl) return false;
        if (!n) return true;
        mem_setup(4);
        int x = rd_e(32, T0), s = G(in->reg);
        int d = in->mem ? T1 : x;
        if (live) { a.ubfx(T2, x, left ? 32 - n : n - 1, 1); a.mov(T3, x); }
        if (left) a.extr(d, x, s, 32 - n); else a.extr(d, s, x, n);
        if (live) { a.eor(T3, T3, d); a.lsr(T3, T3, 31); build_flags(d, T2, T3); set_pf(d); if (live & F_AF) a.movi(RAF, 0); }
        if (in->mem) wr_e(32, d);
        return true;
    }

    // ---------- mul/div ----------
    void mulflags(int lo) {  // T2 = overflow bit
        build_flags(lo, T2, T2);
        set_pf(lo);
        if (live & F_AF) a.movi(RAF, 0);
    }
    void imul2(int dr, int x, int y) {
        if (!(live & (F_CF | F_OF))) {
            a.mul(G(dr), x, y);
            if (live) { a.movi(T2, 0); mulflags(G(dr)); }
            return;
        }
        a.smull(T1, x, y);
        a.mov(G(dr), T1);
        ovf_s(T1);
        mulflags(G(dr));
    }
    void ovf_s(int r) {  // T2 = (sxtw(r) != r), no flags clobber
        a.sxtw(T2, r);
        a.eor(T2, T2, r, 0, 0, true);
        a.lsr(T2, T2, 32, true);
        a.sub(T3, ZR, T2, 0, 0, true);
        a.orr(T2, T2, T3, 0, 0, true);
        a.lsr(T2, T2, 63, true);
    }
    void mul1(bool sg) {
        mem_setup(0);
        int y = rd_e(32, T0);
        if (sg) a.smull(T1, G(0), y); else a.umull(T1, G(0), y);
        a.mov(G(0), T1);
        a.lsr(G(2), T1, 32, true);
        if (live) {
            if (sg) ovf_s(T1);
            else { a.lsr(T2, T1, 32, true); a.sub(T3, ZR, T2, 0, 0, true); a.orr(T2, T2, T3, 0, 0, true); a.lsr(T2, T2, 63, true); }
            mulflags(G(0));
        }
    }
    void div1(bool sg) {
        mem_setup(0);
        int y = rd_e(32, T0);
        bail(a.cbz(y));
        a.mov(T1, G(0));
        a.bfi(T1, G(2), 32, 32, true);
        if (sg) {
            a.sxtw(T3, y);
            a.sdiv(T4, T1, T3, true);
            a.sxtw(T5, T4);
            a.eor(T5, T5, T4, 0, 0, true);
            bail(a.cbnz(T5, true));
            a.msub(G(2), T4, T3, T1, true);
        } else {
            a.mov(T3, y);
            a.udiv(T4, T1, T3, true);
            a.lsr(T5, T4, 32, true);
            bail(a.cbnz(T5, true));
            a.msub(G(2), T4, T3, T1, true);
        }
        a.mov(G(0), T4);
        a.mov(G(2), G(2));
        if (live) { build_flags(G(0), -1, -1); set_pf(G(0)); if (live & F_AF) a.movi(RAF, 0); }
    }

    // ---------- control ----------
    void flush_all() { canon(); fp_flush(); }
    void link_to(u32 tgt) {
        if (is_trap(tgt)) { exit_to(tgt, R_MISS); return; }
        Stub s{}; s.k = Stub::LINK; s.at = a.b(); s.eip = tgt; s.link = nlinks;
        link_site[nlinks] = s.at; link_tgt[nlinks] = tgt; nlinks++;
        stubs.push_back(s);
    }
    void exit_to(u32 tgt, int reason) {
        a.movi(0, tgt); a.movi(1, 0); a.movi(2, reason); babs(tr_exit);
    }
    void goto_ind() { babs(tr_disp); }  // target in w0

    void push_prep() { a.subi(REA, G(ESP), 4); smc(REA, 4); }

    void interp(bool end) {
        flush_all();
        a.movi(0, in->eip);
        a.movi(1, end ? 0xFFFFFFFFu : in->eip + in->len);
        blabs(tr_interp);
        if (end) { a.ldr(0, RCPU, offsetof(Cpu, eip)); goto_ind(); ended = true; }
        else { Stub s{}; s.k = Stub::LEAVE; s.at = a.cbnz(0); stubs.push_back(s); }
    }

    // ---------- x87 ----------
    static constexpr int FB = 16;  // d16..d31 cache; d0..d3 temps
    void fp_enter() {
        if (fp.on) return;
        mm_flush();
        a.ldr(T0, RCPU, OFF_P(exact_mask));
        bail(a.cbnz(T0), remaining);
        fp = FpuSt{};
        fp.on = true;
        for (int i = 0; i < 8; i++) { fp.reg[i] = -1; fp.dirty[i] = false; fp.tag[i] = -1; }
    }
    int slot(int i) { return (fp.top + i) & 7; }
    int fp_alloc() {
        for (int i = 0; i < 16; i++) if (!(fp.used & (1u << i))) { fp.used |= 1u << i; return FB + i; }
        return -1;
    }
    void fp_free(int r) { fp.used &= ~(1u << (r - FB)); }
    // T6 = physical index of slot k. Requires entry top in memory.
    void fp_idx(int k) {
        a.ldr(T6, RCPU, OFF_P(top));
        if (k) { a.addi(T6, T6, k); a.andi(T6, T6, 7); }
        a.addi(T6, T6, OFF_P(st) / 8);
    }
    int fget(int i) {
        int k = slot(i);
        if (fp.reg[k] < 0) {
            int r = fp_alloc();
            fp_idx(k);
            a.fldr_rx(r, RCPU, T6);
            fp.reg[k] = r;
        }
        return fp.reg[k];
    }
    // Returns a host reg to receive a new value for st(i); old contents irrelevant.
    int fdef(int i) {
        int k = slot(i);
        if (fp.reg[k] < 0) fp.reg[k] = fp_alloc();
        fp.dirty[k] = true; fp.tag[k] = 1;
        return fp.reg[k];
    }
    int fmod_(int i) { int r = fget(i); int k = slot(i); fp.dirty[k] = true; fp.tag[k] = 1; return r; }
    void fpush_begin() { fp.top = (fp.top - 1) & 7; }
    int fpush_def() { fpush_begin(); return fdef(0); }
    void fpop() {
        int k = slot(0);
        if (fp.reg[k] >= 0) { fp_free(fp.reg[k]); fp.reg[k] = -1; }
        fp.dirty[k] = false; fp.tag[k] = 0;
        fp.top = (fp.top + 1) & 7;
    }
    void fp_flush() {
        mm_flush();
        if (!fp.on) return;
        bool any = false;
        for (int k = 0; k < 8; k++) if (fp.dirty[k]) any = true;
        u32 setm = 0, clrm = 0;
        for (int k = 0; k < 8; k++) { if (fp.tag[k] == 1) setm |= 1u << k; if (fp.tag[k] == 0) clrm |= 1u << k; }
        if (any || setm || clrm || fp.top) {
            a.ldr(T5, RCPU, OFF_P(top));
            a.addi(T4, RCPU, OFF_P(st), true);
            for (int k = 0; k < 8; k++) if (fp.dirty[k]) {
                if (k) { a.addi(T6, T5, k); a.andi(T6, T6, 7); a.fstr_rx(fp.reg[k], T4, T6); }
                else a.fstr_rx(fp.reg[k], T4, T5);
            }
            if (setm == 0xFF) { a.movi(T3, 0xFF); a.str(T3, RCPU, OFF_P(tags)); }
            else if (clrm == 0xFF) a.str(ZR, RCPU, OFF_P(tags));
            else if (setm || clrm) {
                a.ldr(T3, RCPU, OFF_P(tags));
                auto rot = [&](u32 m) { a.movi(T2, m | m << 8); a.lslv(T2, T2, T5); a.ubfx(T2, T2, 8, 8); };
                if (clrm) { rot(clrm); a.bic(T3, T3, T2); }
                if (setm) { rot(setm); a.orr(T3, T3, T2); }
                a.str(T3, RCPU, OFF_P(tags));
            }
            if (fp.top) { a.addi(T5, T5, fp.top); a.andi(T5, T5, 7); a.str(T5, RCPU, OFF_P(top)); }
        }
        fp.on = false;
    }
    void fload(int d, int kind) {  // 0 f32 1 f64 2 i32 3 i16
        switch (kind) {
        case 0: a.fldr_r(d, RMEM, addr, false); a.fcvt_ds(d, d); break;
        case 1: a.fldr_r(d, RMEM, addr, true); break;
        case 2: a.ldr_r(T1, RMEM, addr); a.scvtf(d, T1); break;
        default: a.ldrs_r(T1, RMEM, addr, 2); a.scvtf(d, T1);
        }
    }
    void farith(int op, int d, int x, int y) {
        switch (op) {
        case 0: a.fadd(d, x, y); break;
        case 1: a.fmul(d, x, y); break;
        case 4: a.fsub(d, x, y); break;
        case 5: a.fsub(d, y, x); break;
        case 6: a.fdiv(d, x, y); break;
        default: a.fdiv(d, y, x); break;
        }
    }
    void fsave_flags() { if (live) a.mrs_nzcv(TX); }
    void frest_flags() { if (live) a.msr_nzcv(TX); else fs = CANON; }
    void fcom(int x, int y) {
        fsave_flags();
        if (y < 0) a.fcmp0(x); else a.fcmp(x, y);
        a.mrs_nzcv(T1);
        a.lsr(T1, T1, 28);
        a.ldr(T2, RCPU, OFF_P(j_ftab), 8);
        a.ldr_rx(T1, T2, T1, 4, true);
        a.ldr(T2, RCPU, OFF_P(fsw));
        a.movi(T3, CALL_C);
        a.bic(T2, T2, T3);
        a.orr(T2, T2, T1);
        a.str(T2, RCPU, OFF_P(fsw));
        frest_flags();
    }
    void fcomi(int x, int y) {
        if (live) {
            a.fcmp(x, y);
            a.mrs_nzcv(T1);
            a.lsr(T1, T1, 28);
            a.ldr(T2, RCPU, OFF_P(j_ftab), 8);
            a.addi(T2, T2, 64, true);
            a.ldr_rx(T1, T2, T1, 4, true);
            a.msr_nzcv(T1);
            a.ubfx(RPF, T1, 0, 1);  // low bit carries inverted parity
            if (live & F_AF) a.movi(RAF, 0);
            fs = CANON;
        }
        clr_c1();
    }
    void clr_c1() {
        a.ldr(T2, RCPU, OFF_P(fsw));
        a.andi(T2, T2, ~(u32)C1);
        a.str(T2, RCPU, OFF_P(fsw));
    }
    void fround(int d, int s) {
        a.ldr(T1, RCPU, OFF_P(fcw));
        int b1 = a.tbnz(T1, 11);
        int b2 = a.tbnz(T1, 10);
        a.frint(d, s, 0); int e0 = a.b();
        a.here(b2); a.frint(d, s, 1); int e1 = a.b();
        a.here(b1);
        int b3 = a.tbnz(T1, 10);
        a.frint(d, s, 2); int e2 = a.b();
        a.here(b3); a.frint(d, s, 3);
        a.here(e0); a.here(e1); a.here(e2);
    }
    // Convert st0 to integer in x0 per current rounding; out-of-range bails to the interpreter.
    // Must run before side effects. Uses a scratch conversion first.
    void fist_prep(int bits) {
        int s = fget(0);
        fround(1, s);
        a.fcvtzs(T0, 1, true);
        // Validate by converting back: catches NaN, inf and saturation.
        a.scvtf(2, T0, true);
        fsave_flags();
        a.fcmp(1, 2);
        a.cset(T3, NE);
        frest_flags();
        if (bits == 64) {
            // fcvtzs saturates 2^63 to INT64_MAX, whose round trip gives 2^63 again.
            a.eori(T4, T0, 0x7FFFFFFFFFFFFFFFull, true);
            bail(a.cbz(T4, true), 1);
        } else {
            a.sbfm(T4, T0, 0, bits - 1, true);
            a.eor(T4, T4, T0, 0, 0, true);
            a.orr(T3, T3, T4, 0, 0, true);
        }
        bail(a.cbnz(T3, true), 1);
    }

    bool fpu() {
        const Insn& i = *in;
        int op = i.op, r = i.reg, m = i.rm;
        if (i.mem) {
            switch (op) {
            case 0xD8: case 0xDC: case 0xDA: case 0xDE: {
                int kind = op == 0xD8 ? 0 : op == 0xDC ? 1 : op == 0xDA ? 2 : 3;
                fp_enter(); mem_setup(0);
                fload(0, kind);
                if (r == 2 || r == 3) { fcom(fget(0), 0); if (r == 3) fpop(); }
                else { int d = fmod_(0); farith(r, d, d, 0); }
                return true;
            }
            case 0xD9: case 0xDD: {
                int kind = op == 0xDD;
                if (r == 0) { fp_enter(); mem_setup(0); fload(fpush_def(), kind); return true; }
                if (r == 2 || r == 3) {
                    fp_enter(); mem_setup(kind ? 8 : 4);
                    int s = fget(0);
                    if (kind) a.fstr_r(s, RMEM, addr, true);
                    else { a.fcvt_sd(0, s); a.fstr_r(0, RMEM, addr, false); }
                    if (r == 3) fpop();
                    return true;
                }
                if (op == 0xD9 && r == 5) { mem_setup(0); a.ldr_r(T0, RMEM, addr, 2); a.str(T0, RCPU, OFF_P(fcw)); return true; }
                if (op == 0xD9 && r == 7) { mem_setup(2); a.ldr(T0, RCPU, OFF_P(fcw)); a.str_r(T0, RMEM, addr, 2); return true; }
                if (op == 0xDD && r == 7) { mem_setup(2); get_fsw(T0); a.str_r(T0, RMEM, addr, 2); return true; }
                return false;
            }
            case 0xDB: case 0xDF: {
                if (r == 0) { fp_enter(); mem_setup(0); fload(fpush_def(), op == 0xDB ? 2 : 3); return true; }
                if (r == 2 || r == 3 || (op == 0xDF && r == 7)) {
                    int bits = r == 7 ? 64 : op == 0xDB ? 32 : 16;
                    fp_enter(); mem_setup(bits / 8);
                    fist_prep(bits);
                    a.str_r(T0, RMEM, addr, bits / 8);
                    if (r != 2) fpop();
                    return true;
                }
                if (op == 0xDF && r == 5) {
                    fp_enter(); mem_setup(0);
                    a.ldr_r(T0, RMEM, addr, 8);
                    a.scvtf(0, T0, true);
                    a.fcvtzs(T1, 0, true);
                    a.eor(T1, T1, T0, 0, 0, true);
                    bail(a.cbnz(T1, true));
                    a.eori(T1, T0, 0x7FFFFFFFFFFFFFFFull, true);
                    bail(a.cbz(T1, true));
                    a.fmov(fpush_def(), 0);
                    return true;
                }
                return false;
            }
            }
            return false;
        }
        switch (op) {
        case 0xD8:
            fp_enter();
            if (r == 2 || r == 3) { int x = fget(0), y = fget(m); fcom(x, y); if (r == 3) fpop(); }
            else { int y = fget(m); int d = fmod_(0); farith(r, d, d, y); }
            return true;
        case 0xDC: case 0xDE:
            if (i.modrm == 0xD9 && op == 0xDE) { fp_enter(); int x = fget(0), y = fget(1); fcom(x, y); fpop(); fpop(); return true; }
            if (r == 2 || r == 3) return false;
            {
                fp_enter();
                int y = fget(0); int d = fmod_(m);
                farith(r < 4 ? r : r ^ 1, d, d, y);
                if (op == 0xDE) fpop();
            }
            return true;
        case 0xD9:
            if (r == 0) { fp_enter(); a.fmov(0, fget(m)); a.fmov(fpush_def(), 0); return true; }
            if (r == 1) {
                fp_enter();
                fget(0); fget(m);
                int p = slot(0), q = slot(m);
                std::swap(fp.reg[p], fp.reg[q]);
                fp.dirty[p] = fp.dirty[q] = true; fp.tag[p] = fp.tag[q] = 1;
                clr_c1();
                return true;
            }
            switch (i.modrm) {
            case 0xD0: return true;
            case 0xE0: { fp_enter(); int d = fget(0); fp.dirty[slot(0)] = true; a.fneg(d, d); clr_c1(); return true; }
            case 0xE1: { fp_enter(); int d = fget(0); fp.dirty[slot(0)] = true; a.fabs_(d, d); clr_c1(); return true; }
            case 0xE4: fp_enter(); fcom(fget(0), -1); return true;
            case 0xE8: fp_enter(); a.fmov1(fpush_def()); return true;
            case 0xEE: fp_enter(); a.fmov_dx(fpush_def(), ZR); return true;
            case 0xFA: { fp_enter(); int d = fmod_(0); a.fsqrt(d, d); return true; }
            case 0xFC: { fp_enter(); int d = fmod_(0); fround(d, d); return true; }
            }
            return false;
        case 0xDA: case 0xDB:
            if (r < 4) {
                static const int ccs[4] = {2, 4, 6, 10};
                fp_enter();
                int y = fget(m), d = fget(0);
                int c = cc(ccs[r] + (op == 0xDB));
                if (c == CT) a.fmov(d, y); else if (c != CF_) a.fcsel(d, y, d, c);
                cc_done();
                fp.dirty[slot(0)] = true;
                return true;
            }
            if (op == 0xDA && i.modrm == 0xE9) { fp_enter(); int x = fget(0), y = fget(1); fcom(x, y); fpop(); fpop(); return true; }
            if (op == 0xDB && (r == 5 || r == 6)) { fp_enter(); int x = fget(0), y = fget(m); fcomi(x, y); return true; }
            return false;
        case 0xDD:
            if (r == 2 || r == 3) {
                fp_enter();
                int s = fget(0);
                if (m) a.fmov(fdef(m), s); else fdef(0);
                if (r == 3) fpop();
                return true;
            }
            if (r == 4 || r == 5) { fp_enter(); int x = fget(0), y = fget(m); fcom(x, y); if (r == 5) fpop(); return true; }
            return false;
        case 0xDF:
            if (i.modrm == 0xE0) { get_fsw(T0); wr_r(0, 16, T0); return true; }
            if (r == 5 || r == 6) { fp_enter(); int x = fget(0), y = fget(m); fcomi(x, y); fpop(); return true; }
            return false;
        }
        return false;
    }
    void get_fsw(int d) {
        a.ldr(d, RCPU, OFF_P(fsw));
        a.ldr(T1, RCPU, OFF_P(top));
        if (fp.on && fp.top) { a.addi(T1, T1, fp.top); a.andi(T1, T1, 7); }
        a.bfi(d, T1, 11, 3);
    }

    // ---------- MMX ----------
    void mm_enter() {
        if (fp.mm) return;
        fp_flush();
        fp.mm = true; fp.mm_have = fp.mm_dirty = 0;
        a.str(ZR, RCPU, OFF_P(top));
        a.movi(T0, 0xFF); a.str(T0, RCPU, OFF_P(tags));
        a.str(ZR, RCPU, OFF_P(exact_mask));
    }
    void mm_flush() {
        if (!fp.mm) return;
        for (int i = 0; i < 8; i++) if (fp.mm_dirty & (1 << i)) a.fstr(8 + i, RCPU, OFF_P(mm) + 8 * i);
        fp.mm = false; fp.mm_have = fp.mm_dirty = 0;
    }
    int mget(int i) {
        if (!(fp.mm_have & (1 << i))) { a.fldr(8 + i, RCPU, OFF_P(mm) + 8 * i); fp.mm_have |= 1 << i; }
        return 8 + i;
    }
    int mdef(int i) { fp.mm_have |= 1 << i; fp.mm_dirty |= 1 << i; return 8 + i; }
    int mmod(int i) { fp.mm_dirty |= 1 << i; return mget(i); }

    bool mmx() {
        const Insn& i = *in;
        int op = i.op & 0xFF, g = i.reg, m = i.rm;
        switch (op) {
        case 0x6E:
            mm_enter(); mem_setup(0);
            if (i.mem) a.fldr_r(mdef(g), RMEM, addr, false); else a.fmov_sw(mdef(g), G(m));
            return true;
        case 0x7E:
            mm_enter(); mem_setup(4);
            if (i.mem) a.fstr_r(mget(g), RMEM, addr, false); else a.fmov_ws(G(m), mget(g));
            return true;
        case 0x6F:
            mm_enter(); mem_setup(0);
            if (i.mem) a.fldr_r(mdef(g), RMEM, addr); else { int s = mget(m); a.vmov(mdef(g), s); }
            return true;
        case 0x7F:
            mm_enter(); mem_setup(8);
            if (i.mem) a.fstr_r(mget(g), RMEM, addr); else { int s = mget(g); a.vmov(mdef(m), s); }
            return true;
        case 0x71: case 0x72: case 0x73: {
            int w = 16 << (op - 0x71), n = i.imm;
            if (i.mem || !(g == 2 || g == 6 || (g == 4 && w < 64))) return false;
            mm_enter();
            if (!n) return true;
            if (g == 4) { int d = mmod(m); a.vsshr(w, d, d, n > w ? w : n); }
            else if (n >= w) a.vzero(mdef(m));
            else if (g == 2) { int d = mmod(m); a.vushr(w, d, d, n); }
            else { int d = mmod(m); a.vshl(w, d, d, n); }
            return true;
        }
        }
        mm_enter(); mem_setup(0);
        int s;
        if (i.mem) { a.fldr_r(0, RMEM, addr, op > 0x62); s = 0; } else s = mget(m);
        if (s == 8 + g && (op == 0xEF || op == 0xDF || (op >= 0xF8 && op <= 0xFA) || op == 0xD8 || op == 0xD9 || op == 0xE8 || op == 0xE9)) { a.vzero(mdef(g)); return true; }
        int d = mmod(g);
        auto v = [&](u32 base, int sz) { a.v3(base, sz, d, d, s); };
        switch (op) {
        case 0x60: case 0x61: case 0x62: v(A64::V_ZIP1, op - 0x60); break;
        case 0x68: case 0x69: case 0x6A: v(A64::V_ZIP2, op - 0x68); break;
        case 0x64: case 0x65: case 0x66: v(A64::V_CMGT, op - 0x64); break;
        case 0x74: case 0x75: case 0x76: v(A64::V_CMEQ, op - 0x74); break;
        case 0x63: case 0x67: case 0x6B:
            a.vmov(1, d); a.vins_d1(1, s);
            if (op == 0x67) a.vsqxtun(0, d, 1); else a.vsqxtn(op == 0x6B, d, 1);
            break;
        case 0xD1: case 0xD2: case 0xD3: case 0xE1: case 0xE2: case 0xF1: case 0xF2: case 0xF3: {
            int sz = op & 3;
            a.fmov_xd(T1, s);
            // Clamp to 64 without touching flags: if any bit above 6 is set use 64.
            a.lsr(T2, T1, 6, true);
            int done = a.cbz(T2, true);
            a.movi(T1, 64); a.here(done);
            if ((op >> 4) != 0xF) a.neg(T1, T1);
            if (sz == 3) { a.sxtw(T1, T1); a.fmov_dx(1, T1); a.v3(0x7E204400, 3, d, d, 1); }
            else { a.vdup(sz, 1, T1); a.v3((op >> 4) == 0xE ? A64::V_SSHL : A64::V_USHL, sz, d, d, 1); }
            break;
        }
        case 0xD5: v(A64::V_MUL, 1); break;
        case 0xE5: a.v3(A64::V_SMULL, 1, 1, d, s); a.vshrn(16, d, 1, 16); break;
        case 0xF5: a.v3(A64::V_SMULL, 1, 1, d, s); a.v3(A64::V_ADDP | 0x40000000, 2, d, 1, 1); break;
        case 0xD8: case 0xD9: v(A64::V_UQSUB, op - 0xD8); break;
        case 0xDC: case 0xDD: v(A64::V_UQADD, op - 0xDC); break;
        case 0xE8: case 0xE9: v(A64::V_SQSUB, op - 0xE8); break;
        case 0xEC: case 0xED: v(A64::V_SQADD, op - 0xEC); break;
        case 0xDB: v(A64::V_AND, 0); break;
        case 0xDF: a.v3(A64::V_BIC, 0, d, s, d); break;
        case 0xEB: v(A64::V_ORR, 0); break;
        case 0xEF: v(A64::V_EOR, 0); break;
        case 0xF8: case 0xF9: case 0xFA: v(A64::V_SUB, op - 0xF8); break;
        case 0xFC: case 0xFD: case 0xFE: v(A64::V_ADD, op - 0xFC); break;
        }
        return true;
    }

    // ---------- string ops ----------
    bool strop(int b) {
        int op = in->op, n = b / 8;
        int kind = op < 0xA6 ? 0 : op < 0xAC ? 1 : 2;  // movs stos lods
        if (in->seg == 0x64 && kind != 1) return false;
        if (!in->rep) {
            a.ldr(T1, RCPU, OFF_P(flags));
            bail(a.tbnz(T1, 10));
            if (kind != 2) smc(G(EDI), n);
            if (kind == 0) { a.ldr_r(T0, RMEM, G(ESI), n); a.str_r(T0, RMEM, G(EDI), n); a.addi(G(ESI), G(ESI), n); a.addi(G(EDI), G(EDI), n); }
            else if (kind == 1) { a.str_r(G(0), RMEM, G(EDI), n); a.addi(G(EDI), G(EDI), n); }
            else if (b == 32) { a.ldr_r(G(0), RMEM, G(ESI)); a.addi(G(ESI), G(ESI), n); }
            else { a.ldr_r(T0, RMEM, G(ESI), n); wr_r(0, b, T0); a.addi(G(ESI), G(ESI), n); }
            return true;
        }
        if (kind == 2) return false;
        int skip = a.cbz(G(ECX));
        a.ldr(T1, RCPU, OFF_P(flags));
        bail(a.tbnz(T1, 10));
        a.lsr(T1, G(ECX), 12);  // long runs go to the bulk path in the interpreter
        bail(a.cbnz(T1));
        int sh = n == 1 ? 0 : n == 2 ? 1 : 2;
        a.add(T2, G(EDI), G(ECX), sh);
        a.lsr(T3, T2, 31); bail(a.cbnz(T3));
        // Any marked granule in the destination range sends the whole op to the interpreter.
        a.lsr(T3, G(EDI), SMC_SHIFT);
        a.subi(T4, T2, 1); a.lsr(T4, T4, SMC_SHIFT);
        int chk = a.pos();
        a.andi(T5, T3, SMC_MASK);
        a.ldr_r(T5, RSMC, T5, 1);
        bail(a.cbnz(T5));
        a.eor(T5, T3, T4); a.addi(T3, T3, 1);
        a.patch(a.cbnz(T5), chk);
        a.lsr(T5, G(ECX), 3); a.sub(RBUD, RBUD, T5, 0, 0, true);
        if (kind == 0) {
            int l = a.pos();
            a.ldr_r(T0, RMEM, G(ESI), n); a.str_r(T0, RMEM, G(EDI), n);
            a.addi(G(ESI), G(ESI), n); a.addi(G(EDI), G(EDI), n);
            a.subi(G(ECX), G(ECX), 1);
            a.patch(a.cbnz(G(ECX)), l);
        } else {
            int v = rd_r(0, b, T0);
            a.mov(T1, v);
            if (b == 8) a.orr(T1, T1, T1, 8);
            if (b <= 16) a.orr(T1, T1, T1, 16);
            a.orr(T1, T1, T1, 32, 0, true);
            int per = 8 / n;
            a.lsr(T3, G(ECX), 3 - sh);
            int no8 = a.cbz(T3);
            int l8 = a.pos();
            a.str_r(T1, RMEM, G(EDI), 8); a.addi(G(EDI), G(EDI), 8);
            a.subi(T3, T3, 1);
            a.patch(a.cbnz(T3), l8);
            a.here(no8);
            a.andi(G(ECX), G(ECX), per - 1);
            int no1 = a.cbz(G(ECX));
            int l = a.pos();
            a.str_r(T1, RMEM, G(EDI), n); a.addi(G(EDI), G(EDI), n);
            a.subi(G(ECX), G(ECX), 1);
            a.patch(a.cbnz(G(ECX)), l);
            a.here(no1);
        }
        a.here(skip);
        return true;
    }

    // ---------- main ----------
    u32 jtarget() {
        u32 rel = (in->op >= 0x180 && in->op <= 0x18F) || in->op == 0xE8 || in->op == 0xE9 ? in->imm : (u32)(s32)(s8)in->imm;
        return in->eip + in->len + rel;
    }

    bool emit() {
        const Insn& i = *in;
        u32 op = i.op;
        int vb = i.o16 ? 16 : 32;
        int b = (op & 1) ? vb : 8;
        if (i.a16) return false;
        if (op < 0x40) {
            int f = op & 7;
            if (f >= 6) return false;
            if (f < 2) return do_alu(op >> 3, b, 0, 0);
            if (f < 4) return do_alu(op >> 3, b, 1, 0);
            return do_alu(op >> 3, b, 3, i.imm);
        }
        switch (op) {
        case 0x40 ... 0x4F: incdec(op >= 0x48, vb, op & 7); return true;
        case 0x50 ... 0x57:
            if (i.o16) return false;
            push_prep(); a.str_r(G(op & 7), RMEM, REA); a.mov(G(ESP), REA); return true;
        case 0x58 ... 0x5F:
            if (i.o16) return false;
            if ((op & 7) == ESP) { a.ldr_r(G(ESP), RMEM, G(ESP)); return true; }
            a.ldr_r(G(op & 7), RMEM, G(ESP)); a.addi(G(ESP), G(ESP), 4); return true;
        case 0x68: case 0x6A:
            if (i.o16) return false;
            push_prep(); a.movi(T0, op == 0x6A ? (u32)(s32)(s8)i.imm : i.imm);
            a.str_r(T0, RMEM, REA); a.mov(G(ESP), REA); return true;
        case 0x69: case 0x6B:
            if (i.o16) return false;
            mem_setup(0);
            { int x = rd_e(32, T0); a.movi(T4, op == 0x6B ? (u32)(s32)(s8)i.imm : i.imm); imul2(i.reg, x, T4); }
            return true;
        case 0x1AF:
            if (i.o16) return false;
            mem_setup(0); imul2(i.reg, G(i.reg), rd_e(32, T0)); return true;
        case 0x70 ... 0x7F: case 0x180 ... 0x18F: {
            if (i.o16) return false;
            u32 t = jtarget(), nx = i.eip + i.len;
            fp_flush();
            int c = i.op & 15;
            if (c == 10 || c == 11) {
                canon();
                a.uxtb(TF, RPF); a.eor(TF, TF, TF, 4, 1); a.eor(TF, TF, TF, 2, 1); a.eor(TF, TF, TF, 1, 1);
                int br = c == 10 ? a.tbnz(TF, 0) : a.tbz(TF, 0);
                link_to(t); a.here(br); link_to(nx);
            } else {
                canon();
                int br = a.bc(cc(c) ^ 1);
                link_to(t); a.here(br); link_to(nx);
            }
            ended = true; return true;
        }
        case 0x80 ... 0x83: return do_alu(i.reg, b, 2, op == 0x83 ? (u32)(s32)(s8)i.imm : i.imm);
        case 0x84: case 0x85: return do_alu(8, b, 0, 0);
        case 0xA8: case 0xA9: return do_alu(8, b, 3, i.imm);
        case 0x86: case 0x87:
            if (i.mem) return false;
            if (b == 32) { a.mov(T0, G(i.rm)); a.mov(G(i.rm), G(i.reg)); a.mov(G(i.reg), T0); }
            else { rd_r(i.rm, b, T0); rd_r(i.reg, b, T1); wr_r(i.rm, b, T1); wr_r(i.reg, b, T0); }
            return true;
        case 0x88: case 0x89:
            mem_setup(b / 8);
            if (i.mem && b == 8 && i.reg < 4) a.str_r(G(i.reg), RMEM, addr, 1);
            else if (i.mem && b == 16) a.str_r(G(i.reg), RMEM, addr, 2);
            else wr_e(b, rd_r(i.reg, b, T0));
            return true;
        case 0x8A: case 0x8B:
            mem_setup(0);
            if (b == 32) { if (i.mem) a.ldr_r(G(i.reg), RMEM, addr); else a.mov(G(i.reg), G(i.rm)); }
            else wr_r(i.reg, b, rd_e(b, T0));
            return true;
        case 0x8D: {
            if (i.o16 || !i.mem) return false;
            int d = G(i.reg);
            if (i.base < 0 && i.index < 0) a.movi(d, i.disp);
            else if (i.index < 0) addimm(d, G(i.base), i.disp);
            else if (i.base < 0) { if (i.scale) a.lsl(d, G(i.index), i.scale); else a.mov(d, G(i.index)); addimm(d, d, i.disp); }
            else { a.add(d, G(i.base), G(i.index), i.scale); addimm(d, d, i.disp); }
            return true;
        }
        case 0x90: case 0x9B: case 0x10D: case 0x118 ... 0x11F: return true;
        case 0xA4: case 0xA5: case 0xAA ... 0xAD: return strop(b);
        case 0xFC: case 0xFD:
            a.ldr(T0, RCPU, OFF_P(flags));
            if (op == 0xFC) a.andi(T0, T0, ~(u32)F_DF); else a.orri(T0, T0, F_DF);
            a.str(T0, RCPU, OFF_P(flags)); return true;
        case 0x177:
            fp_flush();
            a.str(ZR, RCPU, OFF_P(tags)); a.str(ZR, RCPU, OFF_P(top)); a.str(ZR, RCPU, OFF_P(exact_mask));
            return true;
        case 0x91 ... 0x97:
            if (i.o16) return false;
            a.mov(T0, G(0)); a.mov(G(0), G(op & 7)); a.mov(G(op & 7), T0); return true;
        case 0x98: if (i.o16) return false; a.sxth(G(0), G(0)); return true;
        case 0x99: if (i.o16) return false; a.asr(G(2), G(0), 31); return true;
        case 0x9E: {  // sahf
            if (!live) return true;
            if (live & F_OF) a.cset(T0, VS); else a.movi(T0, 0);
            a.ubfx(T1, G(0), 8, 8);
            // N = bit7, Z = bit6, C = !bit0
            a.ubfx(T2, T1, 6, 2);
            a.orr(T0, T0, T2, 2);
            a.eori(T3, T1, 1); a.andi(T3, T3, 1);
            a.orr(T0, T0, T3, 1);
            a.rmif(T0, 0, 15);
            fs = CANON;
            a.ubfx(RPF, T1, 2, 1); a.eori(RPF, RPF, 1);
            a.andi(RAF, T1, 0x10);
            return true;
        }
        case 0xA0 ... 0xA3:
            mem_setup(op >= 0xA2 ? b / 8 : 0);
            if (op < 0xA2) { if (b == 32) a.ldr_r(G(0), RMEM, addr); else { a.ldr_r(T0, RMEM, addr, b / 8); wr_r(0, b, T0); } }
            else a.str_r(G(0), RMEM, addr, b / 8);
            return true;
        case 0xB0 ... 0xB7: a.movi(T0, i.imm); wr_r(op & 7, 8, T0); return true;
        case 0xB8 ... 0xBF: if (i.o16) { a.movi(T0, i.imm); wr_r(op & 7, 16, T0); } else a.movi(G(op & 7), i.imm); return true;
        case 0xC0: case 0xC1: return shift_imm(i.reg, b, i.imm);
        case 0xD0: case 0xD1: return shift_imm(i.reg, b, 1);
        case 0xD2: case 0xD3: return shift_cl(i.reg, b);
        case 0xC2: case 0xC3:
            if (i.o16) return false;
            flush_all();
            a.ldr_r(0, RMEM, G(ESP));
            addimm(G(ESP), G(ESP), 4 + (op == 0xC2 ? i.imm : 0));
            goto_ind(); ended = true; return true;
        case 0xC6: case 0xC7:
            if (i.reg) return false;
            mem_setup(b / 8);
            if (!i.mem && b == 32) a.movi(G(i.rm), i.imm);
            else if (i.mem && !i.imm) a.str_r(ZR, RMEM, addr, b / 8);
            else { a.movi(T0, i.imm); wr_e(b, T0); }
            return true;
        case 0xC9:
            if (i.o16) return false;
            a.addi(G(ESP), G(EBP), 4); a.ldr_r(G(EBP), RMEM, G(EBP)); return true;
        case 0xD8 ... 0xDF: return fpu();
        case 0xE8:
            if (i.o16) return false;
            push_prep(); flush_all();
            a.movi(T0, i.eip + i.len); a.str_r(T0, RMEM, REA); a.mov(G(ESP), REA);
            link_to(jtarget()); ended = true; return true;
        case 0xE9: case 0xEB:
            if (i.o16) return false;
            flush_all(); link_to(jtarget()); ended = true; return true;
        case 0xE3:
            if (i.o16) return false;
            flush_all();
            { int br = a.cbnz(G(ECX)); link_to(jtarget()); a.here(br); link_to(i.eip + i.len); }
            ended = true; return true;
        case 0xE2:
            if (i.o16) return false;
            flush_all(); a.subi(G(ECX), G(ECX), 1);
            { int br = a.cbz(G(ECX)); link_to(jtarget()); a.here(br); link_to(i.eip + i.len); }
            ended = true; return true;
        case 0xF8: case 0xF9: case 0xF5:
            if (!(live & F_CF)) return true;
            canon();
            if (op == 0xF5) a.cfinv();
            else { a.movi(TF, op == 0xF8 ? 2 : 0); a.rmif(TF, 0, 2); }
            return true;
        case 0xF6: case 0xF7:
            switch (i.reg) {
            case 0: case 1: return do_alu(8, b, 2, i.imm);
            case 2:
                mem_setup(b / 8);
                if (!i.mem && b == 32) a.mvn(G(i.rm), G(i.rm));
                else if (!i.mem) {
                    if (b == 16) a.eori(G(i.rm), G(i.rm), 0xFFFF);
                    else if (i.rm < 4) a.eori(G(i.rm), G(i.rm), 0xFF);
                    else a.eori(G(i.rm - 4), G(i.rm - 4), 0xFF00);
                } else { rd_e(b, T0); a.mvn(T0, T0); wr_e(b, T0); }
                return true;
            case 3: {
                fix_live();
                mem_setup(b / 8);
                int y = rd_e(b, T1);
                int d = i.mem ? T0 : dst_for(i.rm, b, T0);
                alu(5, b, d, ZR, y, false, 0);
                if (i.mem || b != 32) wr_e(b, d);
                return true;
            }
            case 4: case 5: if (b != 32) return false; mul1(i.reg == 5); return true;
            default: if (b != 32) return false; div1(i.reg == 7); return true;
            }
        case 0xFE: case 0xFF:
            if (i.reg < 2) { mem_setup(b / 8); incdec(i.reg == 1, b, i.mem ? -1 : i.rm); return true; }
            if (op == 0xFE || i.o16) return false;
            if (i.reg == 6) {
                mem_setup(0);
                int v = rd_e(32, T1);
                push_prep(); a.str_r(v, RMEM, REA); a.mov(G(ESP), REA); return true;
            }
            if (i.reg == 4) { mem_setup(0); int v = rd_e(32, T0); fp_flush(); canon(); a.mov(0, v); goto_ind(); ended = true; return true; }
            if (i.reg == 2) {
                mem_setup(0); a.mov(T1, rd_e(32, T1));
                push_prep(); flush_all();
                a.movi(T0, i.eip + i.len); a.str_r(T0, RMEM, REA); a.mov(G(ESP), REA);
                a.mov(0, T1); goto_ind(); ended = true; return true;
            }
            return false;
        case 0x140 ... 0x14F: {
            if (i.o16) return false;
            mem_setup(0);
            int v = rd_e(32, T0);
            int c = cc(op & 15);
            if (c == CT) a.mov(G(i.reg), v); else if (c != CF_) a.csel(G(i.reg), v, G(i.reg), c);
            cc_done(); return true;
        }
        case 0x190 ... 0x19F: {
            mem_setup(1);
            int c = cc(op & 15);
            if (c == CT || c == CF_) a.movi(T0, c == CT); else a.cset(T0, c);
            cc_done();
            wr_e(8, T0); return true;
        }
        case 0x1A4: case 0x1AC: if (i.o16) return false; return shd(op == 0x1A4, false);
        case 0x1B6: case 0x1B7: case 0x1BE: case 0x1BF: {
            int sb = (op & 1) ? 16 : 8; bool sx = op >= 0x1BE;
            mem_setup(0);
            int d = i.o16 ? T0 : G(i.reg);
            if (i.mem) { if (sx) a.ldrs_r(d, RMEM, addr, sb / 8); else a.ldr_r(d, RMEM, addr, sb / 8); }
            else {
                int lsb = (sb == 8 && i.rm >= 4) ? 8 : 0, src = G(lsb ? i.rm - 4 : i.rm);
                if (sx) a.sbfm(d, src, lsb, lsb + sb - 1); else a.ubfm(d, src, lsb, lsb + sb - 1);
            }
            if (i.o16) wr_r(i.reg, 16, d);
            return true;
        }
        case 0x1BA: {  // bt* imm
            if (i.o16 || i.reg < 4) return false;
            int k = i.reg - 4; u32 bit = i.imm & 31;
            mem_setup(k ? 4 : 0);
            int x = rd_e(32, T0);
            if (live & F_CF) { a.ubfx(T2, x, bit, 1); set_cf_of(T2, -1); }
            if (k) {
                int d = i.mem ? T0 : x; u32 m = 1u << bit;
                if (k == 1) a.orri(d, x, m); else if (k == 2) a.andi(d, x, ~m); else a.eori(d, x, m);
                if (i.mem) wr_e(32, d);
            }
            return true;
        }
        case 0x1C8 ... 0x1CF: if (i.o16) return false; a.rev(G(op & 7), G(op & 7)); return true;
        }
        if (op >= 0x100 && mmx_is(op & 0xFF)) return mmx();
        return false;
    }
};

void on_kill(CBlock* cb) {
    JBlock* b = (JBlock*)cb;
    for (JLink* l : b->incoming) { patch_b(l->site, l->stub); l->to = nullptr; }
    b->incoming.clear();
    for (int i = 0; i < b->nlinks; i++) {
        JLink* l = &b->links[i];
        if (l->to) {
            auto& v = l->to->incoming;
            auto it = std::find(v.begin(), v.end(), l);
            if (it != v.end()) { *it = v.back(); v.pop_back(); }
            l->to = nullptr;
        }
    }
    LEnt& e = ltab[lidx(b->cb.start)];
    if (e.eip == b->cb.start) e = {~0ull, nullptr};
}

void flush_cache() {
    cache_clear();
    blocks.clear();
    code_ptr = code_start;
    for (u32 i = 0; i < (1u << LBITS); i++) ltab[i] = {~0ull, nullptr};
}

void do_link(JLink* l, JBlock* to) {
    if (l->to) return;
    l->to = to;
    to->incoming.push_back(l);
    patch_b(l->site, to->code);
}

JBlock* translate(u32 eip) {
    constexpr int MAXI = 80;
    Insn ins[MAXI];
    u32 live[MAXI], lin[MAXI];
    int n = 0;
    u32 pc = eip;
    while (n < MAXI && !is_trap(pc)) {
        Insn& in = ins[n];
        if (!decode(pc, in)) { in.ok = false; in.eip = pc; in.len = 1; n++; break; }
        n++;
        pc += in.len;
        if (is_branch(in)) break;
    }
    u32 end = ins[n - 1].eip + ins[n - 1].len;
    u32 lv = F_ARITH;
    for (int i = n - 1; i >= 0; i--) {
        live[i] = lv;
        if (!ins[i].ok) lv = F_ARITH;
        else { u32 w, r = flag_use(ins[i], &w); lv = (lv & ~w) | r; }
        lin[i] = lv;
    }

    auto bp = std::make_unique<JBlock>();
    JBlock* b = bp.get();
    b->cb.start = eip; b->cb.end = end; b->n = n;

    Jit j;
    j.blk = b;
    A64& a = j.a;
    a.c.reserve(1024);
    a.subi(RBUD, RBUD, n, true);
    { Stub s{}; s.k = Stub::BUDGET; s.at = a.tbnz(RBUD, 63); s.eip = eip; s.arg = n; j.stubs.push_back(s); }

    for (int i = 0; i < n && !j.ended; i++) {
        j.in = &ins[i];
        j.live = live[i];
        j.live_in = lin[i];
        j.remaining = n - i;
        if (!ins[i].ok) { j.interp(true); break; }
        if (!j.emit()) j.interp(is_branch(ins[i]));
    }
    if (!j.ended) { j.flush_all(); j.link_to(end); }

    int stub_at[2] = {0, 0};
    for (size_t k = 0; k < j.stubs.size(); k++) {
        Stub s = j.stubs[k];
        switch (s.k) {
        case Stub::BUDGET:
            a.here(s.at);
            a.addi(RBUD, RBUD, s.arg, true);
            j.exit_to(s.eip, R_BUDGET);
            break;
        case Stub::LINK:
            stub_at[s.link] = a.pos();
            a.here(s.at);
            a.movi(0, s.eip);
            a.movz(1, 0, 0, true); a.movk(1, 0, 1, true); a.movk(1, 0, 2, true); a.movk(1, 0, 3, true);
            {
                u64 v = (u64)&b->links[s.link];
                int at = a.pos() - 4;
                for (int h = 0; h < 4; h++) a.c[at + h] |= ((v >> (16 * h)) & 0xFFFF) << 5;
            }
            a.movi(2, R_LINK);
            j.babs(tr_exit);
            break;
        case Stub::LEAVE:
            a.here(s.at);
            a.ldr(0, RCPU, offsetof(Cpu, eip));
            j.goto_ind();
            break;
        case Stub::SMC:
            a.here(s.at);
            a.mov(SA, s.reg); a.movi(SB, s.len);
            j.blabs(tr_smc);
            a.patch(a.cbz(SA), s.resume);
            [[fallthrough]];
        case Stub::BAIL:
            if (s.k == Stub::BAIL) a.here(s.at);
            j.fs = s.fs; j.fp = s.fp;
            j.flush_all();
            a.movi(0, s.eip); a.movi(1, s.arg); a.movi(2, R_STEP);
            j.babs(tr_exit);
            break;
        }
    }

    u32* code = code_ptr;
    for (auto& f : j.fixes) {
        u32 op = a.c[f.at] & 0xFC000000;
        a.c[f.at] = op | ((u32)(f.to - (code + f.at)) & 0x3FFFFFF);
    }
    jit_w(true);
    memcpy(code, a.c.data(), a.c.size() * 4);
    jit_w(false);
    sys_icache_invalidate(code, a.c.size() * 4);
    code_ptr += (a.c.size() + 3) & ~3ul;
    b->code = code;
    b->nlinks = j.nlinks;
    cache_add(&b->cb);
    for (int i = 0; i < j.nlinks; i++) {
        JLink* l = &b->links[i];
        *l = {code + j.link_site[i], code + stub_at[i], j.link_tgt[i], nullptr};
        if (CBlock* t = cache_find(l->target)) do_link(l, (JBlock*)t);
    }
    if (dump) {
        fprintf(stderr, "block %08x:", eip);
        for (u32 w : a.c) fprintf(stderr, "%02x%02x%02x%02x", w & 255, (w >> 8) & 255, (w >> 16) & 255, w >> 24);
        fprintf(stderr, "\n");
    }
    blocks.push_back(std::move(bp));
    return b;
}

}  // namespace

bool jit_init() {
    if (getenv("W98_NOJIT")) return false;
    void* m = mmap(nullptr, CODE_SIZE, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANON | MAP_JIT, -1, 0);
    if (m == MAP_FAILED) return false;
    code_base = code_ptr = (u32*)m;
    code_end = (u32*)((u8*)m + CODE_SIZE);
    ltab = (LEnt*)calloc(1u << LBITS, sizeof(LEnt));
    for (int i = 0; i < 16; i++) {
        bool N = i & 8, Z = i & 4, C = i & 2, V = i & 1;
        u32 f, nz;
        if (V) { f = C0 | C2 | C3; nz = 0x40000000; }             // unordered: ZF PF CF
        else if (Z) { f = C3; nz = 0x60000000 | 1; }              // equal
        else if (N || !C) { f = C0; nz = 0x00000000 | 1; }        // less
        else { f = 0; nz = 0x20000000 | 1; }                      // greater
        ftab[i] = f; ftab[16 + i] = nz;
    }
    dump = getenv("W98_JITDUMP") != nullptr;
    build_trampolines();
    flush_cache();
    cache_on_kill = on_kill;
    return true;
}

void jit_shutdown() {
    flush_cache();
    cache_on_kill = nullptr;
    munmap(code_base, CODE_SIZE);
    free(ltab);
    code_base = nullptr; ltab = nullptr; depth = 0;
}

int jit_run(Cpu* c, s64 budget) {
    Priv* p = P(c);
    s64 left = budget;
    int ret;
    depth++;
    for (;;) {
        u32 eip = c->eip;
        if (is_trap(eip)) { ret = (eip - TRAP_BASE) >> 2; break; }
        if (left <= 0) { ret = CPU_BUDGET; break; }
        JBlock* b = (JBlock*)cache_find(eip);
        if (!b) {
            if (cache_heat(eip) > 200) {  // heavily self-modifying page
                for (int i = 0; i < 32 && left > 0 && !is_trap(c->eip); i++) left -= interp_step(c);
                continue;
            }
            if ((u8*)code_end - (u8*)code_ptr < (1 << 20)) {
                if (depth > 1) { left -= interp_step(c); continue; }
                flush_cache();
            }
            b = translate(eip);
        }
        ltab[lidx(eip)] = {eip, b->code};
        for (;;) {
            p->j_mem = (u64)MEM; p->j_smc = (u64)smc_map; p->j_ltab = (u64)ltab; p->j_ftab = (u64)ftab;
            p->j_budget = left;
            flags_to_j(p);
            tr_enter(c, b->code);
            flags_from_j(p);
            left = p->j_budget;
            u32 reason = p->j_reason;
            if (reason == R_STEP) {
                for (u64 i = 0; i < p->j_link; i++) {
                    if (i && (is_trap(c->eip) || left <= 0)) break;
                    left -= interp_step(c);
                }
                break;
            }
            if (reason == R_BUDGET) {
                if (left == budget) {  // guarantee progress on tiny budgets
                    JBlock* nb = (JBlock*)cache_find(c->eip);
                    int k = nb ? nb->n : 1;
                    for (int i = 0; i < k && !is_trap(c->eip); i++) left -= interp_step(c);
                }
                ret = is_trap(c->eip) ? (int)((c->eip - TRAP_BASE) >> 2) : CPU_BUDGET;
                goto out;
            }
            eip = c->eip;
            if (is_trap(eip) || left <= 0) break;
            JLink* l = reason == R_LINK ? (JLink*)p->j_link : nullptr;
            b = (JBlock*)cache_find(eip);
            if (!b) {
                if (cache_heat(eip) > 200 || (u8*)code_end - (u8*)code_ptr < (1 << 20)) break;
                b = translate(eip);
            }
            if (l) do_link(l, b);
            ltab[lidx(eip)] = {eip, b->code};
        }
    }
out:
    depth--;
    g_icount += budget - left;
    return ret;
}

}  // namespace x86
#endif
