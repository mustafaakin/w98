// Predecoded threaded interpreter: basic blocks are translated once into an
// array of handler pointers dispatched with guaranteed tail calls.
#include "internal.h"
#include "mmx.h"
#include <cstdlib>
#include <vector>
#include <utility>
#include <algorithm>

namespace x86 {
namespace {

#if defined(__clang__) && __has_attribute(preserve_none) && defined(__aarch64__)
#define CC __attribute__((preserve_none))
#else
#define CC
#endif
#define TAIL(f) [[clang::musttail]] return (f)(ip, M, X, bud, fa, fb, fr, fk)
#define NEXT do { ip++; TAIL(ip->fn); } while (0)
#define ARGS Op* ip, u8* M, Ctx* X, s64 bud, u32 fa, u32 fb, u32 fr, u32 fk
#define INL static inline __attribute__((always_inline))

struct Op;
struct Ctx;
typedef CC void (*Fn)(ARGS);

struct Op {
    Fn fn;
    u8 d, s, base, idx;  // byte offsets into Ctx::r
    u32 disp;
    u32 imm;
    u32 eip;
    u8 sc, x, y, z;
    u32 w;
};

struct FBlock {
    CBlock cb;
    u32 n;
    u32 pad;
    Op ops[1];
};

struct Ctx {
    u32 r[12];  // 8 = 0, 9 = fsbase
    Cpu* c;
    Priv* p;
    u32 eip;
    s64 bud;
    u32 flags;
    int ret;
};

#define REG(o) (*(u32*)((u8*)X + (o)))
#define EA() ((u32)(REG(ip->base) + (REG(ip->idx) << ip->sc) + ip->disp))

template <class T> INL T L(u8* M, u32 a) { T v; memcpy(&v, M + a, sizeof v); return v; }
template <class T> INL void S(u8* M, u32 a, T v) { memcpy(M + a, &v, sizeof v); }

// ---------------- lazy flags ----------------
enum { K_EFL, K_ADD, K_SUB, K_LOG, K_INC, K_DEC, K_ADC, K_SBB, K_SHF, K_N };
// fk = kind | size index << 4.  K_EFL: fr = arith flags. K_INC/K_DEC: fb = carry.
// K_SHF: fa = carry, fb = overflow. K_ADC/K_SBB: carry-in was 1.
template <int B> constexpr u32 SZI = B == 32 ? 0 : B == 16 ? 1 : 2;
template <int B> constexpr u32 MSK = B == 32 ? 0xFFFFFFFFu : ((1u << B) - 1);
template <int K, int B> constexpr u32 FK = K | (SZI<B> << 4);

template <int B> INL u32 mat_t(u32 k, u32 a, u32 b, u32 r) {
    constexpr u32 SG = 1u << (B - 1);
    u32 f = szp(r, B);
    switch (k) {
    case K_ADD: f |= (a ^ b ^ r) & F_AF; if (r < a) f |= F_CF; if ((a ^ r) & (b ^ r) & SG) f |= F_OF; break;
    case K_ADC: f |= (a ^ b ^ r) & F_AF; if (r <= a) f |= F_CF; if ((a ^ r) & (b ^ r) & SG) f |= F_OF; break;
    case K_SUB: f |= (a ^ b ^ r) & F_AF; if (a < b) f |= F_CF; if ((a ^ b) & (a ^ r) & SG) f |= F_OF; break;
    case K_SBB: f |= (a ^ b ^ r) & F_AF; if (a <= b) f |= F_CF; if ((a ^ b) & (a ^ r) & SG) f |= F_OF; break;
    case K_INC: f |= ((a ^ 1 ^ r) & F_AF) | b; if (r == SG) f |= F_OF; break;
    case K_DEC: f |= ((a ^ 1 ^ r) & F_AF) | b; if (a == SG) f |= F_OF; break;
    case K_SHF: f |= a | (b ? F_OF : 0); break;
    }
    return f;
}
__attribute__((noinline)) u32 mat_slow(u32 fk, u32 a, u32 b, u32 r) {
    u32 k = fk & 15;
    switch (fk >> 4) {
    case 0: return mat_t<32>(k, a, b, r);
    case 1: return mat_t<16>(k, a, b, r);
    default: return mat_t<8>(k, a, b, r);
    }
}
INL u32 mat(u32 fk, u32 a, u32 b, u32 r) { return fk == K_EFL ? r : mat_slow(fk, a, b, r); }

INL u32 getcf(u32 fk, u32 a, u32 b, u32 r) {
    switch (fk & 15) {
    case K_EFL: return r & 1;
    case K_ADD: return r < a;
    case K_ADC: return r <= a;
    case K_SUB: return a < b;
    case K_SBB: return a <= b;
    case K_LOG: return 0;
    case K_SHF: return a;
    default: return b;
    }
}

template <int B> using UT = std::conditional_t<B == 32, u32, std::conditional_t<B == 16, u16, u8>>;
template <int B> using STy = std::conditional_t<B == 32, s32, std::conditional_t<B == 16, s16, s8>>;

template <int CC_> INL bool cc_sub32(u32 a, u32 b) {
    u32 r = a - b;
    switch (CC_) {
    case 0: return ((a ^ b) & (a ^ r)) >> 31;
    case 1: return !(((a ^ b) & (a ^ r)) >> 31);
    case 2: return a < b;
    case 3: return a >= b;
    case 4: return a == b;
    case 5: return a != b;
    case 6: return a <= b;
    case 7: return a > b;
    case 8: return (s32)r < 0;
    case 9: return (s32)r >= 0;
    case 10: return parity_tab[r & 0xFF];
    case 11: return !parity_tab[r & 0xFF];
    case 12: return (s32)a < (s32)b;
    case 13: return (s32)a >= (s32)b;
    case 14: return (s32)a <= (s32)b;
    default: return (s32)a > (s32)b;
    }
}
template <int CC_> INL bool cc_log32(u32 r) {
    switch (CC_) {
    case 0: case 2: return false;
    case 1: case 3: return true;
    case 4: case 6: return r == 0;
    case 5: case 7: return r != 0;
    case 8: case 12: return (s32)r < 0;
    case 9: case 13: return (s32)r >= 0;
    case 10: return parity_tab[r & 0xFF];
    case 11: return !parity_tab[r & 0xFF];
    case 14: return (s32)r <= 0;
    default: return (s32)r > 0;
    }
}

template <int C> __attribute__((noinline)) bool cc_slow(u32 fk, u32 a, u32 b, u32 r) { return cond(mat(fk, a, b, r), C); }

template <int C> INL bool evalcc(u32 fk, u32 a, u32 b, u32 r) {
    if constexpr (C == 4) { if (fk != K_EFL) return r == 0; return r & F_ZF; }
    if constexpr (C == 5) { if (fk != K_EFL) return r != 0; return !(r & F_ZF); }
    if constexpr (C == 2) return getcf(fk, a, b, r);
    if constexpr (C == 3) return !getcf(fk, a, b, r);
    if constexpr (C == 8 || C == 9) {
        bool v;
        if (fk == K_EFL) v = r & F_SF;
        else v = (r >> ((fk >> 4) == 0 ? 31 : (fk >> 4) == 1 ? 15 : 7)) & 1;
        return C == 8 ? v : !v;
    }
    if (fk == FK<K_SUB, 32>) return cc_sub32<C>(a, b);
    if (fk == FK<K_LOG, 32>) return cc_log32<C>(r);
    if (fk == K_EFL) return cond(r, C);
    return cc_slow<C>(fk, a, b, r);
}

// ---------------- block plumbing ----------------
constexpr u32 LBITS = 14;
struct LEnt { u32 eip; FBlock* b; };
LEnt ltab[1u << LBITS];
inline u32 lidx(u32 a) { return (a ^ (a >> LBITS)) & ((1u << LBITS) - 1); }

FBlock* get_block(u32 eip);
int depth = 0;
bool want_flush = false;

INL void sync_out(Ctx* X, u32 fk, u32 a, u32 b, u32 r) {
    memcpy(X->c->r, X->r, 32);
    X->p->flags = (X->p->flags & ~F_ARITH) | mat(fk, a, b, r);
}

CC void h_exit(ARGS) {  // ip->imm = eip
    sync_out(X, fk, fa, fb, fr);
    X->c->eip = ip->imm;
    X->bud = bud;
}
CC void h_exit_x(ARGS) {  // X->eip
    sync_out(X, fk, fa, fb, fr);
    X->c->eip = X->eip;
    X->bud = bud;
}

#define GOTO_BLK(B_) do { FBlock* _b = (B_); if (__builtin_expect(bud <= 0, 0)) { X->eip = _b->cb.start; TAIL(h_exit_x); } bud -= _b->n; ip = _b->ops; TAIL(ip->fn); } while (0)

CC void h_dispatch(ARGS) {
    u32 e = X->eip;
    LEnt& l = ltab[lidx(e)];
    FBlock* b = l.b;
    if (__builtin_expect(l.eip != e || !b, 0)) {
        if (is_trap(e) || bud <= 0 || want_flush) TAIL(h_exit_x);
        b = get_block(e);
        if (!b) TAIL(h_exit_x);
    }
    GOTO_BLK(b);
}

// Direct links live in the slot after the terminator: two pointers.
struct Link { FBlock* t[2]; u32 imm; };
#define LINK(i) (((Link*)(ip + 1))->t[i])

template <int I> CC void h_link(ARGS) {
    u32 e = I == 0 ? ip->imm : ip->w;
    if (is_trap(e) || bud <= 0 || want_flush) { X->eip = e; TAIL(h_exit_x); }
    FBlock* b = get_block(e);
    if (!b) { X->eip = e; TAIL(h_exit_x); }
    LINK(I) = b;
    GOTO_BLK(b);
}
#define GOTO_LINK(I) do { FBlock* _l = LINK(I); if (__builtin_expect(!_l, 0)) TAIL(h_link<I>); GOTO_BLK(_l); } while (0)

// Tombstone for killed blocks.
CC void h_dead(ARGS) { X->eip = ip->eip; TAIL(h_dispatch); }
// Placed after an op whose store killed its own block.
CC void h_resume(ARGS) { X->eip = ip->eip; TAIL(h_dispatch); }

__attribute__((noinline, cold)) void smc_hit(Op* ip, u32 a, u32 n) {
    if (!smc_write(a, n)) return;
    // Leaving the block after any kill is conservative but correct.
    ip[1].fn = h_resume;
}

template <class T> INL void ST_(u8* M, Op* ip, u32 a, T v) {
    S<T>(M, a, v);
    if (__builtin_expect(smc_map[smc_idx(a)], 0)) smc_hit(ip, a, sizeof(T));
}

// ---------------- operands ----------------
template <int B> INL u32 gr(Ctx* X, u32 o) { return *(UT<B>*)((u8*)X + o); }
template <int B> INL void sr(Ctx* X, u32 o, u32 v) { *(UT<B>*)((u8*)X + o) = (UT<B>)v; }
template <int B> INL u32 gm(u8* M, u32 a) { return L<UT<B>>(M, a); }
template <int B> INL void sm(u8* M, Op* ip, u32 a, u32 v) { ST_<UT<B>>(M, ip, a, (UT<B>)v); }

enum { RR, RM, MR, RI, MI };

// ---------------- ALU ----------------
template <int O, int B, bool FL> INL u32 do_alu(u32 a, u32 b, u32& fa, u32& fb, u32& fr, u32& fk) {
    u32 r;
    constexpr u32 m = MSK<B>;
    if constexpr (O == 0) { r = (a + b) & m; if (FL) { fa = a; fb = b; fr = r; fk = FK<K_ADD, B>; } }
    else if constexpr (O == 1) { r = a | b; if (FL) { fr = r; fk = FK<K_LOG, B>; } }
    else if constexpr (O == 4) { r = a & b; if (FL) { fr = r; fk = FK<K_LOG, B>; } }
    else if constexpr (O == 6) { r = a ^ b; if (FL) { fr = r; fk = FK<K_LOG, B>; } }
    else if constexpr (O == 2) { u32 c = getcf(fk, fa, fb, fr); r = (a + b + c) & m; if (FL) { fa = a; fb = b; fr = r; fk = c ? FK<K_ADC, B> : FK<K_ADD, B>; } }
    else if constexpr (O == 3) { u32 c = getcf(fk, fa, fb, fr); r = (a - b - c) & m; if (FL) { fa = a; fb = b; fr = r; fk = c ? FK<K_SBB, B> : FK<K_SUB, B>; } }
    else { r = (a - b) & m; if (FL) { fa = a; fb = b; fr = r; fk = FK<K_SUB, B>; } }
    return r;
}

// O == 8 is TEST.
template <int O, int B, int F, bool FL> CC void h_alu(ARGS) {
    constexpr int A = O == 8 ? 4 : O;
    constexpr bool WB = O < 7;
    if constexpr (F == RR) { u32 r = do_alu<A, B, FL>(gr<B>(X, ip->d), gr<B>(X, ip->s), fa, fb, fr, fk); if (WB) sr<B>(X, ip->d, r); }
    else if constexpr (F == RI) { u32 r = do_alu<A, B, FL>(gr<B>(X, ip->d), ip->imm, fa, fb, fr, fk); if (WB) sr<B>(X, ip->d, r); }
    else if constexpr (F == RM) { u32 r = do_alu<A, B, FL>(gr<B>(X, ip->d), gm<B>(M, EA()), fa, fb, fr, fk); if (WB) sr<B>(X, ip->d, r); }
    else { u32 e = EA(); u32 r = do_alu<A, B, FL>(gm<B>(M, e), F == MR ? gr<B>(X, ip->s) : ip->imm, fa, fb, fr, fk); if (WB) sm<B>(M, ip, e, r); }
    NEXT;
}

// FLM: 0 none, 1 flags without carry, 2 full
template <bool DEC, int B, bool MEMF, int FLM> CC void h_incdec(ARGS) {
    u32 e = 0, a, r;
    if constexpr (MEMF) { e = EA(); a = gm<B>(M, e); } else a = gr<B>(X, ip->d);
    r = (DEC ? a - 1 : a + 1) & MSK<B>;
    if constexpr (FLM) {
        u32 c = FLM == 2 ? getcf(fk, fa, fb, fr) : 0;
        fa = a; fb = c; fr = r; fk = DEC ? FK<K_DEC, B> : FK<K_INC, B>;
    }
    if constexpr (MEMF) sm<B>(M, ip, e, r); else sr<B>(X, ip->d, r);
    NEXT;
}

template <int B, int F> CC void h_mov(ARGS) {
    if constexpr (F == RR) sr<B>(X, ip->d, gr<B>(X, ip->s));
    else if constexpr (F == RI) sr<B>(X, ip->d, ip->imm);
    else if constexpr (F == RM) sr<B>(X, ip->d, gm<B>(M, EA()));
    else if constexpr (F == MR) sm<B>(M, ip, EA(), gr<B>(X, ip->s));
    else sm<B>(M, ip, EA(), ip->imm);
    NEXT;
}
// Specialized base+disp forms.
CC void h_ld32(ARGS) { REG(ip->d) = L<u32>(M, REG(ip->base) + ip->disp); NEXT; }
CC void h_st32(ARGS) { ST_<u32>(M, ip, REG(ip->base) + ip->disp, REG(ip->s)); NEXT; }
CC void h_sti32(ARGS) { ST_<u32>(M, ip, REG(ip->base) + ip->disp, ip->imm); NEXT; }
CC void h_lea(ARGS) { REG(ip->d) = EA(); NEXT; }
CC void h_lea1(ARGS) { REG(ip->d) = REG(ip->base) + ip->disp; NEXT; }
CC void h_nop(ARGS) { NEXT; }

template <int SB, bool SX, bool MEMF, int DB> CC void h_movx(ARGS) {
    u32 v = MEMF ? gm<SB>(M, EA()) : gr<SB>(X, ip->s);
    if (SX) v = (u32)(s32)(STy<SB>)v;
    sr<DB>(X, ip->d, v);
    NEXT;
}

template <int B, bool MEMF, int O> CC void h_un(ARGS) {  // O 0 not, 1 neg, 2 neg noflags
    u32 e = 0, a, r;
    if constexpr (MEMF) { e = EA(); a = gm<B>(M, e); } else a = gr<B>(X, ip->d);
    if constexpr (O == 0) r = ~a & MSK<B>;
    else r = do_alu<5, B, O == 1>(0, a, fa, fb, fr, fk);
    if constexpr (MEMF) sm<B>(M, ip, e, r); else sr<B>(X, ip->d, r);
    NEXT;
}

template <int O, int B, bool FL> INL u32 do_shift(u32 v, u32 n, u32& fa, u32& fb, u32& fr, u32& fk) {
    u32 r, cf, of;
    if constexpr (O == 4 || O == 6) {
        r = (u32)((u64)v << n) & MSK<B>;
        if (FL) { cf = ((u64)v << n >> B) & 1; of = ((r >> (B - 1)) ^ cf) & 1; fa = cf; fb = of; fr = r; fk = FK<K_SHF, B>; }
    } else if constexpr (O == 5) {
        r = (u32)((u64)v >> n);
        if (FL) { cf = ((u64)v >> (n - 1)) & 1; of = (v >> (B - 1)) & 1; fa = cf; fb = of; fr = r; fk = FK<K_SHF, B>; }
    } else if constexpr (O == 7) {
        s64 s = (STy<B>)v;
        r = (u32)(s >> n) & MSK<B>;
        if (FL) { cf = (s >> (n - 1)) & 1; fa = cf; fb = 0; fr = r; fk = FK<K_SHF, B>; }
    } else {
        u32 k = n % B;
        if constexpr (O == 0) {
            r = k ? ((v << k) | (v >> (B - k))) & MSK<B> : v;
            if (FL) { cf = r & 1; of = ((r >> (B - 1)) ^ cf) & 1; }
        } else {
            r = k ? ((v >> k) | (v << (B - k))) & MSK<B> : v;
            if (FL) { cf = (r >> (B - 1)) & 1; of = (cf ^ (r >> (B - 2))) & 1; }
        }
        if (FL) { fr = (mat(fk, fa, fb, fr) & ~(F_CF | F_OF)) | cf | (of ? F_OF : 0); fk = K_EFL; }
    }
    return r;
}
template <int O, int B, bool MEMF, bool CL, bool FL> CC void h_shift(ARGS) {
    u32 n = CL ? (X->r[ECX] & 31) : ip->imm;
    if (!CL || n) {
        if constexpr (MEMF) { u32 e = EA(); sm<B>(M, ip, e, do_shift<O, B, FL>(gm<B>(M, e), n, fa, fb, fr, fk)); }
        else sr<B>(X, ip->d, do_shift<O, B, FL>(gr<B>(X, ip->d), n, fa, fb, fr, fk));
    }
    NEXT;
}

template <int F, bool FL> CC void h_imul(ARGS) {  // RR, RM: d*=s ; RI, MI: d = s*imm
    s32 a, b;
    if constexpr (F == RR) { a = REG(ip->d); b = REG(ip->s); }
    else if constexpr (F == RM) { a = REG(ip->d); b = L<u32>(M, EA()); }
    else if constexpr (F == RI) { a = REG(ip->s); b = ip->imm; }
    else { a = L<u32>(M, EA()); b = ip->imm; }
    s64 r = (s64)a * b;
    REG(ip->d) = (u32)r;
    if (FL) { fa = fb = r != (s32)r; fr = (u32)r; fk = FK<K_SHF, 32>; }
    NEXT;
}
template <bool SG, bool MEMF> CC void h_mul1(ARGS) {
    u32 v = MEMF ? L<u32>(M, EA()) : REG(ip->s);
    u64 r = SG ? (u64)((s64)(s32)X->r[0] * (s32)v) : (u64)X->r[0] * v;
    X->r[0] = (u32)r; X->r[2] = (u32)(r >> 32);
    fa = fb = SG ? (s64)r != (s32)r : (r >> 32) != 0;
    fr = (u32)r; fk = FK<K_SHF, 32>;
    NEXT;
}

template <bool LEFT, bool CL> CC void h_shd(ARGS) {
    u32 n = CL ? (X->r[ECX] & 31) : ip->imm;
    if (n) {
        u32 d = REG(ip->d), s = REG(ip->s), r, cf;
        if (LEFT) { u64 w = ((u64)d << 32) | s; r = (u32)((w << n) >> 32); cf = (d >> (32 - n)) & 1; }
        else { u64 w = ((u64)s << 32) | d; r = (u32)(w >> n); cf = (d >> (n - 1)) & 1; }
        REG(ip->d) = r;
        fa = cf; fb = (r ^ d) >> 31; fr = r; fk = FK<K_SHF, 32>;
    }
    NEXT;
}

CC void h_cdq(ARGS) { X->r[2] = (u32)((s32)X->r[0] >> 31); NEXT; }
CC void h_cwde(ARGS) { X->r[0] = (u32)(s32)(s16)X->r[0]; NEXT; }
CC void h_xchg(ARGS) { std::swap(REG(ip->d), REG(ip->s)); NEXT; }
CC void h_bswap(ARGS) { REG(ip->d) = __builtin_bswap32(REG(ip->d)); NEXT; }
CC void h_sahf(ARGS) { fr = (mat(fk, fa, fb, fr) & F_OF) | ((X->r[0] >> 8) & 0xD5); fk = K_EFL; NEXT; }
CC void h_lahf(ARGS) { sr<8>(X, 1, (mat(fk, fa, fb, fr) & 0xD5) | 2); NEXT; }
template <int O> CC void h_cf(ARGS) {
    u32 f = mat(fk, fa, fb, fr);
    fr = O == 0 ? f & ~1u : O == 1 ? f | 1 : f ^ 1; fk = K_EFL; NEXT;
}

// ---------------- stack & control ----------------
CC void h_push(ARGS) { u32 v = REG(ip->s); u32 sp = X->r[ESP] -= 4; ST_<u32>(M, ip, sp, v); NEXT; }
CC void h_pushi(ARGS) { u32 sp = X->r[ESP] -= 4; ST_<u32>(M, ip, sp, ip->imm); NEXT; }
CC void h_pushm(ARGS) { u32 v = L<u32>(M, EA()); u32 sp = X->r[ESP] -= 4; ST_<u32>(M, ip, sp, v); NEXT; }
CC void h_pop(ARGS) { u32 v = L<u32>(M, X->r[ESP]); X->r[ESP] += 4; REG(ip->d) = v; NEXT; }
CC void h_leave(ARGS) { u32 sp = X->r[EBP]; X->r[EBP] = L<u32>(M, sp); X->r[ESP] = sp + 4; NEXT; }

CC void h_jmp(ARGS) { GOTO_LINK(0); }
template <int C> CC void h_jcc(ARGS) {
    if (evalcc<C>(fk, fa, fb, fr)) GOTO_LINK(0);
    GOTO_LINK(1);
}

// Fused producer + jcc. Producer: sub/cmp (O=5,7) add(0) test/and(8,4) dec(9) inc(10).
template <int O, int F, int C> CC void h_fused(ARGS) {
    u32 a, b = 0, r;
    if constexpr (F == MR || F == MI) a = L<u32>(M, EA()); else a = REG(ip->d);
    if constexpr (F == RR || F == MR) b = REG(ip->s);
    else if constexpr (F == RM) b = L<u32>(M, EA());
    else if constexpr (F == RI || F == MI) b = ((Link*)(ip + 1))->imm;
    bool t;
    if constexpr (O == 5 || O == 7) {
        r = a - b; fa = a; fb = b; fr = r; fk = FK<K_SUB, 32>;
        if (O == 5) REG(ip->d) = r;
        t = cc_sub32<C>(a, b);
    } else if constexpr (O == 4 || O == 8) {
        r = a & b; fr = r; fk = FK<K_LOG, 32>;
        if (O == 4) REG(ip->d) = r;
        t = cc_log32<C>(r);
    } else if constexpr (O == 9 || O == 10) {
        u32 c = getcf(fk, fa, fb, fr);
        r = O == 9 ? a - 1 : a + 1;
        REG(ip->d) = r; fa = a; fb = c; fr = r; fk = O == 9 ? FK<K_DEC, 32> : FK<K_INC, 32>;
        if constexpr (C == 4) t = r == 0;
        else if constexpr (C == 5) t = r != 0;
        else if constexpr (C == 8) t = (s32)r < 0;
        else if constexpr (C == 9) t = (s32)r >= 0;
        else t = evalcc<C>(fk, fa, fb, fr);
    }
    if (t) GOTO_LINK(0);
    GOTO_LINK(1);
}

INL void push_ret(u8* M, Ctx* X, u32 v) {
    u32 sp = X->r[ESP] -= 4;
    S<u32>(M, sp, v);
    if (__builtin_expect(smc_map[smc_idx(sp)], 0)) smc_write(sp, 4);
}
CC void h_call(ARGS) { push_ret(M, X, ip->w); GOTO_LINK(0); }
CC void h_callr(ARGS) { u32 t = REG(ip->s); push_ret(M, X, ip->w); X->eip = t; TAIL(h_dispatch); }
CC void h_callm(ARGS) { u32 t = L<u32>(M, EA()); push_ret(M, X, ip->w); X->eip = t; TAIL(h_dispatch); }
CC void h_jmpr(ARGS) { X->eip = REG(ip->s); TAIL(h_dispatch); }
CC void h_jmpm(ARGS) { X->eip = L<u32>(M, EA()); TAIL(h_dispatch); }
CC void h_ret(ARGS) { u32 sp = X->r[ESP]; X->eip = L<u32>(M, sp); X->r[ESP] = sp + 4 + ip->imm; TAIL(h_dispatch); }

template <int C, bool MEMF> CC void h_setcc(ARGS) {
    u32 v = evalcc<C>(fk, fa, fb, fr);
    if constexpr (MEMF) sm<8>(M, ip, EA(), v); else sr<8>(X, ip->d, v);
    NEXT;
}
template <int C, bool MEMF> CC void h_cmov(ARGS) {
    u32 v = MEMF ? L<u32>(M, EA()) : REG(ip->s);
    if (evalcc<C>(fk, fa, fb, fr)) REG(ip->d) = v;
    NEXT;
}

// ---------------- fallback ----------------
template <bool END> CC void h_interp(ARGS) {
    Cpu* c = X->c;
    sync_out(X, fk, fa, fb, fr);
    c->eip = ip->eip;
    u32 g = smc_gen;
    int n = interp_step(c);
    bud -= n - 1;
    memcpy(X->r, c->r, 32);
    fr = X->p->flags & F_ARITH; fk = K_EFL;
    if (END || g != smc_gen || c->eip != ip->w) { X->eip = c->eip; TAIL(h_dispatch); }
    NEXT;
}
CC void h_fpu(ARGS) {
    u32 g = smc_gen;
    fpu_exec(X->c, ip->eip, ip->x, ip->y, ip->z ? EA() : 0, false);
    if (__builtin_expect(g != smc_gen, 0)) { X->eip = ip->w; TAIL(h_dispatch); }
    NEXT;
}
CC void h_mmx(ARGS) {
    u32 g = smc_gen;
    if (!mmx_exec(X->c, ip->x, ip->y, ip->z ? EA() : 0, (u8)ip->imm)) TAIL(h_interp<true>);
    if (__builtin_expect(g != smc_gen, 0)) { X->eip = ip->w; TAIL(h_dispatch); }
    NEXT;
}

// ---------------- MMX fast paths ----------------
#define MM(o) (*(u64*)((u8*)X->p->mm + (o)))
#define MENTER if (__builtin_expect(ip->z, 0)) mmx_enter(X->p);
CC void h_movq_r(ARGS) { MENTER MM(ip->d) = MM(ip->s); NEXT; }
CC void h_movq_l(ARGS) { MENTER MM(ip->d) = L<u64>(M, EA()); NEXT; }
CC void h_movq_s(ARGS) { MENTER ST_<u64>(M, ip, EA(), MM(ip->s)); NEXT; }
CC void h_movd_r(ARGS) { MENTER MM(ip->d) = REG(ip->s); NEXT; }
CC void h_movd_l(ARGS) { MENTER MM(ip->d) = L<u32>(M, EA()); NEXT; }
CC void h_movd_o(ARGS) { MENTER REG(ip->d) = (u32)MM(ip->s); NEXT; }
CC void h_movd_s(ARGS) { MENTER ST_<u32>(M, ip, EA(), (u32)MM(ip->s)); NEXT; }
CC void h_emms(ARGS) { Priv* p = X->p; p->tags = 0; p->top = 0; p->exact_mask = 0; NEXT; }
#if defined(__aarch64__)
template <int O, bool MEMF> CC void h_mmx2(ARGS) {
    MENTER
    u64 b;
    if constexpr (!MEMF) b = MM(ip->s);
    else if constexpr (O <= 0x62) b = L<u32>(M, EA());
    else b = L<u64>(M, EA());
    MM(ip->d) = mmx_op<O>(MM(ip->d), b);
    NEXT;
}
template <int K, int W> CC void h_mmxsh(ARGS) { MENTER MM(ip->d) = mmx_shift<K, W>(MM(ip->d), ip->imm); NEXT; }
#endif
Fn mmx_sel(const Insn& in, Op& o) {
    u8 op = in.op & 0xFF;
    o.d = in.reg * 8; o.s = in.rm * 8;
    switch (op) {
    case 0x6F: return in.mem ? h_movq_l : h_movq_r;
    case 0x7F: o.d = in.rm * 8; o.s = in.reg * 8; return in.mem ? h_movq_s : h_movq_r;
    case 0x6E: o.s = in.rm * 4; return in.mem ? h_movd_l : h_movd_r;
    case 0x7E: o.d = in.rm * 4; o.s = in.reg * 8; return in.mem ? h_movd_s : h_movd_o;
    }
#if defined(__aarch64__)
    if (op >= 0x71 && op <= 0x73) {
        if (in.mem) return nullptr;
        o.d = in.rm * 8; o.imm = in.imm;
        switch ((op - 0x71) << 4 | in.reg) {
        case 0x02: return h_mmxsh<0, 16>;
        case 0x04: return h_mmxsh<1, 16>;
        case 0x06: return h_mmxsh<2, 16>;
        case 0x12: return h_mmxsh<0, 32>;
        case 0x14: return h_mmxsh<1, 32>;
        case 0x16: return h_mmxsh<2, 32>;
        case 0x22: return h_mmxsh<0, 64>;
        case 0x26: return h_mmxsh<2, 64>;
        }
        return nullptr;
    }
    switch (op) {
#define MSEL(O) case O: return in.mem ? h_mmx2<O, true> : h_mmx2<O, false>;
    MMX_OPS(MSEL)
#undef MSEL
    }
#endif
    return nullptr;
}

// ---------------- string ops ----------------
template <int K, int B> CC void h_str1(ARGS) {  // K 0 movs 1 stos 2 lods
    u32 st = (X->p->flags & F_DF) ? (u32)-(B / 8) : (u32)(B / 8);
    if constexpr (K == 0) { u32 v = gm<B>(M, X->r[ESI]); X->r[ESI] += st; u32 e = X->r[EDI]; X->r[EDI] += st; sm<B>(M, ip, e, v); }
    else if constexpr (K == 1) { u32 e = X->r[EDI]; X->r[EDI] += st; sm<B>(M, ip, e, gr<B>(X, 0)); }
    else { sr<B>(X, 0, gm<B>(M, X->r[ESI])); X->r[ESI] += st; }
    NEXT;
}
template <int K, int B> CC void h_strrep(ARGS) {
    constexpr u32 N = B / 8;
    u32 n = X->r[ECX];
    if (!n) NEXT;
    u32 bytes = n * N, dst = X->r[EDI], src = X->r[ESI];
    if ((X->p->flags & F_DF) || n > 0x10000 || dst + bytes < dst) TAIL(h_interp<false>);
    if constexpr (K == 0) {
        if (src + bytes < src || (dst > src && dst < src + bytes)) TAIL(h_interp<false>);
        memmove(M + dst, M + src, bytes);
        X->r[ESI] += bytes;
    } else if constexpr (B == 8) memset(M + dst, X->r[0], bytes);
    else { UT<B> v = (UT<B>)X->r[0]; for (u32 i = 0; i < n; i++) S<UT<B>>(M, dst + i * N, v); }
    X->r[EDI] += bytes; X->r[ECX] = 0;
    bud -= n / 8;
    u32 g0 = dst >> SMC_SHIFT, g1 = (dst + bytes - 1) >> SMC_SHIFT;
    for (u32 g = g0; g <= g1; g++) if (__builtin_expect(smc_map[g & SMC_MASK], 0)) { smc_hit(ip, dst, bytes); break; }
    NEXT;
}
template <int B> Fn str_sel(int k, bool rep) {
    if (rep) return k == 0 ? h_strrep<0, B> : k == 1 ? h_strrep<1, B> : nullptr;
    return k == 0 ? h_str1<0, B> : k == 1 ? h_str1<1, B> : h_str1<2, B>;
}
template <bool SET> CC void h_df(ARGS) { if (SET) X->p->flags |= F_DF; else X->p->flags &= ~F_DF; NEXT; }

// ---------------- x87 fast paths ----------------
#define FP (X->p)
INL double& FS(Priv* p, int i) { return p->st[(p->top + i) & 7]; }
INL void fpush_(Priv* p, double v) { p->top = (p->top - 1) & 7; p->st[p->top] = v; p->tags |= 1u << p->top; }
INL void fpop_(Priv* p) { p->tags &= ~(1u << p->top); p->top = (p->top + 1) & 7; }
#define FGUARD if (__builtin_expect(p->exact_mask, 0)) TAIL(h_fpu);

template <int K> INL double fload(u8* M, u32 a) {
    if constexpr (K == 0) return L<float>(M, a);
    else if constexpr (K == 1) return L<double>(M, a);
    else if constexpr (K == 2) return L<s32>(M, a);
    else return L<s16>(M, a);
}
template <int K> CC void h_fld(ARGS) { Priv* p = FP; FGUARD fpush_(p, fload<K>(M, EA())); NEXT; }
CC void h_fldr(ARGS) { Priv* p = FP; FGUARD fpush_(p, FS(p, ip->d)); NEXT; }
template <int K> CC void h_fldk(ARGS) { Priv* p = FP; FGUARD fpush_(p, K ? 1.0 : 0.0); NEXT; }
CC void h_fxch(ARGS) { Priv* p = FP; FGUARD std::swap(FS(p, 0), FS(p, ip->d)); p->tags |= (1u << p->top) | (1u << ((p->top + ip->d) & 7)); p->fsw &= ~C1; NEXT; }
template <int K, bool POP> CC void h_fst(ARGS) {
    Priv* p = FP; FGUARD
    u32 e = EA();
    if constexpr (K == 0) ST_<float>(M, ip, e, (float)p->st[p->top]); else ST_<double>(M, ip, e, p->st[p->top]);
    if (POP) fpop_(p);
    NEXT;
}
template <bool POP> CC void h_fstr(ARGS) { Priv* p = FP; FGUARD FS(p, ip->d) = FS(p, 0); p->tags |= 1u << ((p->top + ip->d) & 7); if (POP) fpop_(p); NEXT; }

template <int O> INL double farith(double a, double b) {
    double r;
    if constexpr (O == 0) r = a + b; else if constexpr (O == 1) r = a * b; else if constexpr (O == 4) r = a - b;
    else if constexpr (O == 5) r = b - a; else if constexpr (O == 6) r = a / b; else r = b / a;
    if (__builtin_expect(r != r, 0) && a == a && b == b) r = bitsd(0xFFF8000000000000ull);
    return r;
}
INL void fcom_(Priv* p, double a, double b) {
    u32 f = a > b ? 0 : a < b ? C0 : a == b ? C3 : (C0 | C2 | C3);
    p->fsw = (p->fsw & ~CALL_C) | f;
}
template <int O, int K> CC void h_farm(ARGS) {
    Priv* p = FP; FGUARD
    double b = fload<K>(M, EA());
    double& a = p->st[p->top];
    if constexpr (O == 2 || O == 3) { fcom_(p, a, b); if (O == 3) fpop_(p); }
    else { a = farith<O>(a, b); p->tags |= 1u << p->top; }
    NEXT;
}
// MODE 0: st0 op= sti ; 1: sti op= st0 ; 2: sti op= st0, pop
template <int O, int MODE> CC void h_farr(ARGS) {
    Priv* p = FP; FGUARD
    if constexpr (O == 2 || O == 3) { fcom_(p, FS(p, 0), FS(p, ip->d)); if (O == 3) fpop_(p); if (MODE == 2) fpop_(p); }
    else if constexpr (MODE == 0) { double& a = FS(p, 0); a = farith<O>(a, FS(p, ip->d)); p->tags |= 1u << p->top; }
    else { double& a = FS(p, ip->d); a = farith<O>(a, FS(p, 0)); p->tags |= 1u << ((p->top + ip->d) & 7); if (MODE == 2) fpop_(p); }
    NEXT;
}
template <int O> CC void h_fun(ARGS) {
    Priv* p = FP; FGUARD
    double& a = p->st[p->top];
    if constexpr (O == 0) { a = -a; p->fsw &= ~C1; }
    else if constexpr (O == 1) { a = fabs(a); p->fsw &= ~C1; }
    else { double r = sqrt(a); a = (r != r && a == a) ? bitsd(0xFFF8000000000000ull) : r; p->tags |= 1u << p->top; }
    NEXT;
}
CC void h_fnstsw(ARGS) { Priv* p = FP; sr<16>(X, 0, (p->fsw & ~0x3800u) | (p->top << 11)); NEXT; }
CC void h_fldcw(ARGS) { FP->fcw = L<u16>(M, EA()); NEXT; }
CC void h_fnstcw(ARGS) { ST_<u16>(M, ip, EA(), (u16)FP->fcw); NEXT; }
template <bool POP> CC void h_fist32(ARGS) {
    Priv* p = FP; FGUARD
    double v = p->st[p->top];
    switch ((p->fcw >> 10) & 3) {
    case 0: v = __builtin_roundeven(v); break;
    case 1: v = floor(v); break;
    case 2: v = ceil(v); break;
    default: v = trunc(v);
    }
    s32 r;
    if (v >= -2147483648.0 && v < 2147483648.0) r = (s32)v; else { p->fsw |= 1; r = INT32_MIN; }
    ST_<s32>(M, ip, EA(), r);
    if (POP) fpop_(p);
    NEXT;
}

// ---------------- tables ----------------
template <int O, int B, bool FL> struct AluRow { static constexpr Fn t[5] = {h_alu<O, B, RR, FL>, h_alu<O, B, RM, FL>, h_alu<O, B, MR, FL>, h_alu<O, B, RI, FL>, h_alu<O, B, MI, FL>}; };
template <int B, bool FL> Fn alu_fn(int o, int f) {
    static constexpr const Fn* t[9] = {AluRow<0, B, FL>::t, AluRow<1, B, FL>::t, AluRow<2, B, FL>::t, AluRow<3, B, FL>::t, AluRow<4, B, FL>::t,
                                       AluRow<5, B, FL>::t, AluRow<6, B, FL>::t, AluRow<7, B, FL>::t, AluRow<8, B, FL>::t};
    return t[o][f];
}
Fn alu_sel(int o, int b, int f, bool fl) {
    if (b == 32) return fl ? alu_fn<32, true>(o, f) : alu_fn<32, false>(o, f);
    if (b == 16) return fl ? alu_fn<16, true>(o, f) : alu_fn<16, false>(o, f);
    return fl ? alu_fn<8, true>(o, f) : alu_fn<8, false>(o, f);
}

template <int O, int B, bool MF, bool CL> Fn shf4(bool fl) { return fl ? h_shift<O, B, MF, CL, true> : h_shift<O, B, MF, CL, false>; }
template <int O, int B> Fn shf3(bool mf, bool cl, bool fl) {
    if (mf) return cl ? shf4<O, B, true, true>(fl) : shf4<O, B, true, false>(fl);
    return cl ? shf4<O, B, false, true>(fl) : shf4<O, B, false, false>(fl);
}
template <int B> Fn shf2(int o, bool mf, bool cl, bool fl) {
    switch (o) {
    case 0: return shf3<0, B>(mf, cl, fl);
    case 1: return shf3<1, B>(mf, cl, fl);
    case 4: case 6: return shf3<4, B>(mf, cl, fl);
    case 5: return shf3<5, B>(mf, cl, fl);
    case 7: return shf3<7, B>(mf, cl, fl);
    }
    return nullptr;
}

template <template <int> class T, int... I> struct Tab16 { static constexpr Fn t[16] = {T<I>::f...}; };
template <template <int> class T> const Fn* tab16() { return Tab16<T, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15>::t; }
template <int C> struct TJ { static constexpr Fn f = h_jcc<C>; };
template <int C> struct TSr { static constexpr Fn f = h_setcc<C, false>; };
template <int C> struct TSm { static constexpr Fn f = h_setcc<C, true>; };
template <int C> struct TCr { static constexpr Fn f = h_cmov<C, false>; };
template <int C> struct TCm { static constexpr Fn f = h_cmov<C, true>; };
template <int O, int F> struct TF { template <int C> struct W { static constexpr Fn f = h_fused<O, F, C>; }; };

Fn fused_sel(int o, int f, int cc) {
#define FS5(O) switch (f) { case RR: return tab16<TF<O, RR>::W>()[cc]; case RM: return tab16<TF<O, RM>::W>()[cc]; case MR: return tab16<TF<O, MR>::W>()[cc]; case RI: return tab16<TF<O, RI>::W>()[cc]; default: return tab16<TF<O, MI>::W>()[cc]; }
#define FS3(O) switch (f) { case RR: return tab16<TF<O, RR>::W>()[cc]; case RM: return tab16<TF<O, RM>::W>()[cc]; case RI: return tab16<TF<O, RI>::W>()[cc]; default: return nullptr; }
    switch (o) {
    case 7: FS5(7)
    case 8: FS5(8)
    case 5: FS3(5)
    case 4: FS3(4)
    case 9: return f == RR ? tab16<TF<9, RR>::W>()[cc] : nullptr;
    case 10: return f == RR ? tab16<TF<10, RR>::W>()[cc] : nullptr;
    }
    return nullptr;
}

template <int K> Fn farm_sel(int o) {
    static constexpr Fn t[8] = {h_farm<0, K>, h_farm<1, K>, h_farm<2, K>, h_farm<3, K>, h_farm<4, K>, h_farm<5, K>, h_farm<6, K>, h_farm<7, K>};
    return t[o];
}
template <int MD> Fn farr_sel(int o) {
    static constexpr Fn t[8] = {h_farr<0, MD>, h_farr<1, MD>, h_farr<2, MD>, h_farr<3, MD>, h_farr<4, MD>, h_farr<5, MD>, h_farr<6, MD>, h_farr<7, MD>};
    return t[o];
}

#define BYSZ(b, ...) ((b) == 32 ? ([&]<int B_ = 32>() -> Fn { return __VA_ARGS__; })() : (b) == 16 ? ([&]<int B_ = 16>() -> Fn { return __VA_ARGS__; })() : ([&]<int B_ = 8>() -> Fn { return __VA_ARGS__; })())

template <int B> Fn mov_sel(int f) { static constexpr Fn t[5] = {h_mov<B, RR>, h_mov<B, RM>, h_mov<B, MR>, h_mov<B, RI>, h_mov<B, MI>}; return t[f]; }
template <int B> Fn incdec_sel(bool dec, bool mf, int flm) {
    static constexpr Fn t[2][2][3] = {
        {{h_incdec<false, B, false, 0>, h_incdec<false, B, false, 1>, h_incdec<false, B, false, 2>}, {h_incdec<false, B, true, 0>, h_incdec<false, B, true, 1>, h_incdec<false, B, true, 2>}},
        {{h_incdec<true, B, false, 0>, h_incdec<true, B, false, 1>, h_incdec<true, B, false, 2>}, {h_incdec<true, B, true, 0>, h_incdec<true, B, true, 1>, h_incdec<true, B, true, 2>}}};
    return t[dec][mf][flm];
}
template <int B> Fn un_sel(bool mf, int o) {
    static constexpr Fn t[2][3] = {{h_un<B, false, 0>, h_un<B, false, 1>, h_un<B, false, 2>}, {h_un<B, true, 0>, h_un<B, true, 1>, h_un<B, true, 2>}};
    return t[mf][o];
}

inline u8 ro(int r, int b) { return b == 8 ? (r < 4 ? r * 4 : (r - 4) * 4 + 1) : r * 4; }

// ---------------- translation ----------------
std::vector<void*> chunks;
u8* arena = nullptr;
size_t arena_left = 0, arena_total = 0;
constexpr size_t CHUNK = 4 << 20, ARENA_MAX = 96 << 20;

void* aalloc(size_t n) {
    n = (n + 15) & ~15ul;
    if (n > arena_left) { arena = (u8*)malloc(CHUNK); chunks.push_back(arena); arena_left = CHUNK; arena_total += CHUNK; }
    void* p = arena; arena += n; arena_left -= n;
    return p;
}

void on_kill(CBlock* cb) {
    FBlock* b = (FBlock*)cb;
    b->ops[0].fn = h_dead;
    b->ops[0].eip = b->cb.start;
    LEnt& l = ltab[lidx(b->cb.start)];
    if (l.b == b) l.b = nullptr;
}

struct Tr {
    const Insn* in;
    Op o;
    bool setmem() {
        o.base = in->base < 0 ? 32 : in->base * 4;
        o.idx = in->index < 0 ? 32 : in->index * 4;
        o.sc = in->scale;
        o.disp = in->disp;
        if (in->seg == 0x64 && in->op != 0x8D) {
            if (in->base < 0) o.base = 36;
            else if (in->index < 0) { o.idx = 36; o.sc = 0; }
            else return false;
        }
        return true;
    }
};

u32 jtarget(const Insn& in) {
    u32 rel = (in.op >= 0x180 && in.op <= 0x18F) || in.op == 0xE8 || in.op == 0xE9 ? in.imm : (u32)(s32)(s8)in.imm;
    return in.eip + in.len + rel;
}
bool is_jcc(const Insn& in) { return !in.o16 && ((in.op >= 0x70 && in.op <= 0x7F) || (in.op >= 0x180 && in.op <= 0x18F)); }

// Describes an ALU-like instruction.
struct AluD { int o, b, f; u32 imm; u8 d, s; };
bool alu_desc(const Insn& in, AluD& a) {
    u32 op = in.op;
    int vb = in.o16 ? 16 : 32;
    a.imm = 0; a.d = a.s = 0;
    auto set = [&](int o, int b, int f, int d, int s) { a.o = o; a.b = b; a.f = f; a.d = ro(d, b); a.s = ro(s, b); return true; };
    if (op < 0x40 && (op & 7) < 6) {
        int o = op >> 3, b = (op & 1) ? vb : 8, f = op & 7;
        if (f >= 4) { a.imm = in.imm; return set(o, b, RI, 0, 0); }
        if (f < 2) return in.mem ? set(o, b, MR, 0, in.reg) : set(o, b, RR, in.rm, in.reg);
        return in.mem ? set(o, b, RM, in.reg, 0) : set(o, b, RR, in.reg, in.rm);
    }
    if (op >= 0x80 && op <= 0x83) {
        int b = (op & 1) ? vb : 8;
        a.imm = op == 0x83 ? ((u32)(s32)(s8)in.imm & (b == 16 ? 0xFFFF : ~0u)) : in.imm;
        return set(in.reg, b, in.mem ? MI : RI, in.rm, 0);
    }
    if (op == 0x84 || op == 0x85) { int b = (op & 1) ? vb : 8; return in.mem ? set(8, b, MR, 0, in.reg) : set(8, b, RR, in.rm, in.reg); }
    if (op == 0xA8 || op == 0xA9) { a.imm = in.imm; return set(8, (op & 1) ? vb : 8, RI, 0, 0); }
    if ((op == 0xF6 || op == 0xF7) && in.reg < 2) { a.imm = in.imm; return set(8, (op & 1) ? vb : 8, in.mem ? MI : RI, in.rm, 0); }
    return false;
}

Fn fpu_sel(const Insn& in, Op& o) {
    o.x = (u8)in.op; o.y = in.modrm; o.z = in.mem; o.d = in.rm;
    int r = in.reg;
    if (in.mem) {
        switch (in.op) {
        case 0xD8: return farm_sel<0>(r);
        case 0xDC: return farm_sel<1>(r);
        case 0xDA: return farm_sel<2>(r);
        case 0xDE: return farm_sel<3>(r);
        case 0xD9:
            switch (r) { case 0: return h_fld<0>; case 2: return h_fst<0, false>; case 3: return h_fst<0, true>; case 5: return h_fldcw; case 7: return h_fnstcw; }
            break;
        case 0xDD:
            switch (r) { case 0: return h_fld<1>; case 2: return h_fst<1, false>; case 3: return h_fst<1, true>; }
            break;
        case 0xDB:
            switch (r) { case 0: return h_fld<2>; case 2: return h_fist32<false>; case 3: return h_fist32<true>; }
            break;
        case 0xDF: if (r == 0) return h_fld<3>; break;
        }
        return nullptr;
    }
    switch (in.op) {
    case 0xD8: return farr_sel<0>(r);
    case 0xDC: if (r == 2 || r == 3) break; return farr_sel<1>(r < 4 ? r : r ^ 1);
    case 0xDE:
        if (in.modrm == 0xD9) return h_farr<3, 2>;
        if (r == 2 || r == 3) break;
        return farr_sel<2>(r < 4 ? r : r ^ 1);
    case 0xD9:
        if (r == 0) return h_fldr;
        if (r == 1) return h_fxch;
        switch (in.modrm) { case 0xE0: return h_fun<0>; case 0xE1: return h_fun<1>; case 0xFA: return h_fun<2>; case 0xE8: return h_fldk<1>; case 0xEE: return h_fldk<0>; case 0xD0: return h_nop; }
        break;
    case 0xDD:
        if (r == 2) return h_fstr<false>;
        if (r == 3) return h_fstr<true>;
        if (r == 4) return h_farr<2, 0>;
        if (r == 5) return h_farr<3, 0>;
        break;
    case 0xDA: if (in.modrm == 0xE9) return h_farr<3, 2>; break;
    case 0xDF: if (in.modrm == 0xE0) return h_fnstsw; break;
    }
    return nullptr;
}

FBlock* translate(u32 eip) {
    constexpr int MAXI = 64;
    Insn ins[MAXI];
    u32 live[MAXI];
    int n = 0;
    u32 pc = eip;
    int limit = cache_heat(eip) > 64 ? 1 : MAXI;
    while (n < limit) {
        Insn& in = ins[n];
        if (is_trap(pc)) break;
        if (!decode(pc, in)) { in.ok = false; in.eip = pc; in.len = 1; n++; break; }
        n++;
        pc += in.len;
        if (is_branch(in)) break;
    }
    u32 end = ins[n - 1].eip + ins[n - 1].len;
    u32 lv = F_ARITH;
    for (int i = n - 1; i >= 0; i--) {
        live[i] = lv;
        if (!ins[i].ok) { lv = F_ARITH; continue; }
        u32 w, r = flag_use(ins[i], &w);
        lv = (lv & ~w) | r;
    }

    Op out[MAXI + 4];
    int k = 0;
    bool term = false, in_mmx = false;
    auto link = [&](u32 imm = 0) { memset(&out[k], 0, sizeof(Op)); ((Link*)&out[k])->imm = imm; k++; };

    for (int i = 0; i < n && !term; i++) {
        const Insn& in = ins[i];
        Tr t; t.in = &in; memset(&t.o, 0, sizeof t.o);
        Op& o = t.o;
        o.eip = in.eip; o.w = in.eip + in.len; o.base = o.idx = 32;
        u32 op = in.op;
        int vb = in.o16 ? 16 : 32;
        bool fl = live[i] != 0;
        auto emit = [&](Fn f) { o.fn = f; out[k++] = o; };
        auto fallback = [&](bool e) { emit(e ? h_interp<true> : h_interp<false>); if (e) term = true; };

        if (!in.ok) { fallback(true); break; }
        bool was_mmx = in_mmx;
        if ((op >= 0xD8 && op <= 0xDF) || op == 0x177 || in.a16 || (in.mem && in.seg == 0x64)) in_mmx = false;
        if (in.a16) { fallback(is_branch(in)); continue; }
        if (in.mem && !t.setmem()) { fallback(is_branch(in)); continue; }

        AluD a;
        if (alu_desc(in, a)) {
            o.d = a.d; o.s = a.s; o.imm = a.imm;
            if (a.b == 32 && i + 1 < n && ins[i + 1].ok && is_jcc(ins[i + 1])) {
                Fn f = fused_sel(a.o, a.f, ins[i + 1].op & 15);
                if (f) {
                    o.imm = jtarget(ins[i + 1]); o.w = ins[i + 1].eip + ins[i + 1].len;
                    emit(f); link(a.imm); term = true; break;
                }
            }
            if ((a.o >= 7) && !fl) { emit(h_nop); continue; }
            emit(alu_sel(a.o, a.b, a.f, fl));
            continue;
        }
        auto incdec = [&](bool dec, int b, bool mf, int r) {
            o.d = ro(r, b);
            if (b == 32 && !mf && i + 1 < n && ins[i + 1].ok && is_jcc(ins[i + 1])) {
                o.imm = jtarget(ins[i + 1]); o.w = ins[i + 1].eip + ins[i + 1].len;
                emit(fused_sel(dec ? 9 : 10, RR, ins[i + 1].op & 15)); link(); term = true; return;
            }
            int flm = !(live[i] & ~F_CF) ? 0 : (live[i] & F_CF) ? 2 : 1;
            emit(BYSZ(b, incdec_sel<B_>(dec, mf, flm)));
        };
        auto mov = [&](int b, int f) {
            if (b == 32 && in.index < 0 && o.idx == 32) {
                if (f == RM) return emit(h_ld32);
                if (f == MR) return emit(h_st32);
                if (f == MI) return emit(h_sti32);
            }
            emit(BYSZ(b, mov_sel<B_>(f)));
        };

        switch (op) {
        case 0x40 ... 0x4F: incdec(op >= 0x48, vb, false, op & 7); continue;
        case 0x50 ... 0x57: if (in.o16) break; o.s = ro(op & 7, 32); emit(h_push); continue;
        case 0x58 ... 0x5F: if (in.o16) break; o.d = ro(op & 7, 32); emit(h_pop); continue;
        case 0x68: if (in.o16) break; o.imm = in.imm; emit(h_pushi); continue;
        case 0x6A: if (in.o16) break; o.imm = (u32)(s32)(s8)in.imm; emit(h_pushi); continue;
        case 0x69: case 0x6B:
            if (in.o16) break;
            o.d = ro(in.reg, 32); o.s = ro(in.rm, 32); o.imm = op == 0x6B ? (u32)(s32)(s8)in.imm : in.imm;
            emit(in.mem ? (fl ? h_imul<MI, true> : h_imul<MI, false>) : (fl ? h_imul<RI, true> : h_imul<RI, false>)); continue;
        case 0x1AF:
            if (in.o16) break;
            o.d = ro(in.reg, 32); o.s = ro(in.rm, 32);
            emit(in.mem ? (fl ? h_imul<RM, true> : h_imul<RM, false>) : (fl ? h_imul<RR, true> : h_imul<RR, false>)); continue;
        case 0x70 ... 0x7F: case 0x180 ... 0x18F:
            if (in.o16) break;
            o.imm = jtarget(in); emit(tab16<TJ>()[op & 15]); link(); term = true; continue;
        case 0x87:
            if (in.o16 || in.mem) break;
            o.d = ro(in.rm, 32); o.s = ro(in.reg, 32); emit(h_xchg); continue;
        case 0x88: case 0x89: { int b = (op & 1) ? vb : 8; o.s = ro(in.reg, b); o.d = ro(in.rm, b); mov(b, in.mem ? MR : RR); continue; }
        case 0x8A: case 0x8B: { int b = (op & 1) ? vb : 8; o.d = ro(in.reg, b); o.s = ro(in.rm, b); mov(b, in.mem ? RM : RR); continue; }
        case 0x8D: if (in.o16 || !in.mem) break; o.d = ro(in.reg, 32); emit(in.index < 0 ? h_lea1 : h_lea); continue;
        case 0x90: case 0x9B: emit(h_nop); continue;
        case 0x91 ... 0x97: if (in.o16) break; o.d = 0; o.s = ro(op & 7, 32); emit(h_xchg); continue;
        case 0x98: if (in.o16) break; emit(h_cwde); continue;
        case 0x99: if (in.o16) break; emit(h_cdq); continue;
        case 0x9E: emit(h_sahf); continue;
        case 0x9F: emit(h_lahf); continue;
        case 0xA0 ... 0xA3: mov((op & 1) ? vb : 8, op < 0xA2 ? RM : MR); continue;
        case 0xB0 ... 0xB7: o.d = ro(op & 7, 8); o.imm = in.imm; mov(8, RI); continue;
        case 0xB8 ... 0xBF: o.d = ro(op & 7, 32); o.imm = in.imm; mov(vb, RI); continue;
        case 0xC0: case 0xC1: case 0xD0 ... 0xD3: {
            int b = (op & 1) ? vb : 8;
            bool cl = op >= 0xD2;
            u32 cnt = op >= 0xD0 ? 1 : (in.imm & 31);
            if (in.reg == 2 || in.reg == 3) break;
            if (!cl && !cnt) { emit(h_nop); continue; }
            o.d = ro(in.rm, b); o.imm = cnt;
            emit(BYSZ(b, shf2<B_>(in.reg, in.mem, cl, fl))); continue;
        }
        case 0xC2: case 0xC3: if (in.o16) break; o.imm = op == 0xC2 ? in.imm : 0; emit(h_ret); term = true; continue;
        case 0xC6: case 0xC7: { if (in.reg) break; int b = (op & 1) ? vb : 8; o.d = ro(in.rm, b); o.imm = in.imm; mov(b, in.mem ? MI : RI); continue; }
        case 0xC9: if (in.o16) break; emit(h_leave); continue;
        case 0xD8 ... 0xDF: {
            if (in.o16) break;
            Fn f = fpu_sel(in, o);
            if (f) { emit(f); continue; }
            u32 w, r = flag_use(in, &w);
            if (r || w) break;
            emit(h_fpu); continue;
        }
        case 0xE8: if (in.o16) break; o.imm = jtarget(in); emit(h_call); link(); term = true; continue;
        case 0xE9: case 0xEB: if (in.o16) break; o.imm = jtarget(in); emit(h_jmp); link(); term = true; continue;
        case 0xF5: emit(h_cf<2>); continue;
        case 0xF8: emit(h_cf<0>); continue;
        case 0xF9: emit(h_cf<1>); continue;
        case 0xF6: case 0xF7: {
            int b = (op & 1) ? vb : 8;
            o.d = o.s = ro(in.rm, b);
            if (in.reg == 2 || in.reg == 3) { int u = in.reg == 2 ? 0 : fl ? 1 : 2; emit(BYSZ(b, un_sel<B_>(in.mem, u))); continue; }
            if (b == 32 && in.reg == 4) { emit(in.mem ? h_mul1<false, true> : h_mul1<false, false>); continue; }
            if (b == 32 && in.reg == 5) { emit(in.mem ? h_mul1<true, true> : h_mul1<true, false>); continue; }
            break;
        }
        case 0xFE: case 0xFF: {
            int b = (op & 1) ? vb : 8;
            if (in.reg < 2) { incdec(in.reg == 1, b, in.mem, in.rm); continue; }
            if (op == 0xFE || in.o16) break;
            o.s = ro(in.rm, 32);
            if (in.reg == 2) { emit(in.mem ? h_callm : h_callr); term = true; continue; }
            if (in.reg == 4) { emit(in.mem ? h_jmpm : h_jmpr); term = true; continue; }
            if (in.reg == 6) { emit(in.mem ? h_pushm : h_push); continue; }
            break;
        }
        case 0x140 ... 0x14F:
            if (in.o16) break;
            o.d = ro(in.reg, 32); o.s = ro(in.rm, 32);
            emit((in.mem ? tab16<TCm>() : tab16<TCr>())[op & 15]); continue;
        case 0x190 ... 0x19F: o.d = ro(in.rm, 8); emit((in.mem ? tab16<TSm>() : tab16<TSr>())[op & 15]); continue;
        case 0x1A4: case 0x1A5: case 0x1AC: case 0x1AD:
            if (in.o16 || in.mem) break;
            o.d = ro(in.rm, 32); o.s = ro(in.reg, 32); o.imm = in.imm & 31;
            emit(op == 0x1A4 ? h_shd<true, false> : op == 0x1A5 ? h_shd<true, true> : op == 0x1AC ? h_shd<false, false> : h_shd<false, true>); continue;
        case 0x1B6: case 0x1B7: case 0x1BE: case 0x1BF: {
            bool sx = op >= 0x1BE; int sb = (op & 1) ? 16 : 8;
            o.d = ro(in.reg, 32); o.s = ro(in.rm, sb);
            static constexpr Fn t[2][2][2][2] = {
                {{{h_movx<8, false, false, 32>, h_movx<8, false, true, 32>}, {h_movx<8, false, false, 16>, h_movx<8, false, true, 16>}},
                 {{h_movx<8, true, false, 32>, h_movx<8, true, true, 32>}, {h_movx<8, true, false, 16>, h_movx<8, true, true, 16>}}},
                {{{h_movx<16, false, false, 32>, h_movx<16, false, true, 32>}, {h_movx<16, false, false, 16>, h_movx<16, false, true, 16>}},
                 {{h_movx<16, true, false, 32>, h_movx<16, true, true, 32>}, {h_movx<16, true, false, 16>, h_movx<16, true, true, 16>}}}};
            emit(t[sb == 16][sx][in.o16][in.mem]); continue;
        }
        case 0x1C8 ... 0x1CF: if (in.o16) break; o.d = ro(op & 7, 32); emit(h_bswap); continue;
        case 0x10D: case 0x118 ... 0x11F: emit(h_nop); continue;
        case 0x177: emit(h_emms); continue;
        case 0xFC: emit(h_df<false>); continue;
        case 0xFD: emit(h_df<true>); continue;
        case 0xA4: case 0xA5: case 0xAA ... 0xAD: {
            if (in.seg == 0x64) break;
            int b = (op & 1) ? vb : 8, kind = op < 0xA6 ? 0 : op < 0xAC ? 1 : 2;
            Fn f = BYSZ(b, str_sel<B_>(kind, in.rep != 0));
            if (!f) break;
            emit(f); continue;
        }
        default:
            if (op >= 0x100 && mmx_is(op & 0xFF)) {
                o.z = !was_mmx;
                if (Fn f = mmx_sel(in, o)) { in_mmx = true; emit(f); continue; }
                in_mmx = false;
                if (in.mem || (op != 0x16E && op != 0x17E)) { o.x = op & 0xFF; o.y = in.modrm; o.z = in.mem; o.imm = in.imm; emit(h_mmx); continue; }
            }
        }
        fallback(is_branch(in));
    }
    if (!term) {
        Op& o = out[k++];
        memset(&o, 0, sizeof o);
        o.fn = h_jmp; o.eip = end; o.imm = end;
        link();
    }
    FBlock* b = (FBlock*)aalloc(offsetof(FBlock, ops) + k * sizeof(Op));
    b->cb.start = eip; b->cb.end = end; b->n = n;
    memcpy(b->ops, out, k * sizeof(Op));
    cache_add(&b->cb);
    return b;
}

FBlock* get_block(u32 eip) {
    FBlock* b = (FBlock*)cache_find(eip);
    if (!b) {
        if (arena_total >= ARENA_MAX && depth <= 1) { want_flush = true; return nullptr; }
        b = translate(eip);
    }
    ltab[lidx(eip)] = {eip, b};
    return b;
}

}  // namespace

void fast_reset() {
    cache_clear();
    for (void* c : chunks) free(c);
    chunks.clear();
    arena = nullptr; arena_left = arena_total = 0;
    memset(ltab, 0, sizeof ltab);
    want_flush = false; depth = 0;
    cache_on_kill = on_kill;
}

int fast_run(Cpu* c, s64 budget) {
    Ctx X;
    X.c = c; X.p = P(c);
    X.r[8] = 0; X.r[9] = c->fsbase;
    s64 left = budget;
    depth++;
    int ret;
    for (;;) {
        if (is_trap(c->eip)) { ret = (c->eip - TRAP_BASE) >> 2; break; }
        if (left <= 0) { ret = CPU_BUDGET; break; }
        if (want_flush && depth == 1) { fast_reset(); depth = 1; }
        FBlock* b = get_block(c->eip);
        if (!b) continue;
        memcpy(X.r, c->r, 32);
        b->ops[0].fn(b->ops, MEM, &X, left - b->n, 0, 0, X.p->flags & F_ARITH, K_EFL);
        left = X.bud;
    }
    depth--;
    g_icount += budget - left;
    return ret;
}

}  // namespace x86
