// Predecoded threaded interpreter for 32-bit protected-mode code. Included by dcpu.cpp.
// Handlers reach memory only through TLB hits; anything unusual bails to step() before side effects.

#if defined(__clang__) && __has_attribute(preserve_none) && defined(__aarch64__)
#define FCC __attribute__((preserve_none))
#else
#define FCC
#endif
#define FARGS FOp* o, u32* r, u32 fl, s64 bud
#define FTAIL(f) [[clang::musttail]] return (f)(o, r, fl, bud)
#define FNEXT do { o++; FTAIL(o->fn); } while (0)
#define FBAIL FTAIL(f_bail)

struct FOp;
typedef FCC void (*FFn)(FARGS);
struct FOp {
    FFn fn;
    u8 d, s, b, i;   // byte offsets into fx
    u8 sc, x, y, z;
    u32 disp, imm, eip, nx;
};
struct FBlk {
    u32 eip, len, n, epoch;
    u8* host;
    u8* bytes;
    FBlk* link[2];
    FBlk* pnext;
    u32 phys;
    bool dead, vol;
    FOp ops[1];
};

alignas(16) u32 fx[12];   // shadow of C.r; [8] = 0
u32 fbase, flim, fcbase, fclim;
bool f_enabled = true, f_dirty = true, f_ok;
FBlk* fcur;
u64 fst_blk, fst_bail, fst_kill, fst_ins;

#define FRG(off) (*(u32*)((u8*)r + (off)))
#define FEA ((u32)(FRG(o->b) + (FRG(o->i) << o->sc) + o->disp))

template <int N> AI u8* fptr(TlbE* t, u32 a) {
    if (__builtin_expect(a > flim, 0)) return nullptr;
    u32 l = a + fbase;
    TlbE& e = t[(l >> 12) & (TLBN - 1)];
    if (__builtin_expect(e.tag != ((l + N - 1) & ~0xFFFu) || (N > 1 && (l & 0xFFF) > 0x1000 - N), 0)) return nullptr;
    return (u8*)(e.add + l);
}
template <int B> AI u32 fgr(u32* r, u32 off) { return *(UT<B>*)((u8*)r + off); }
template <int B> AI void fsr(u32* r, u32 off, u32 v) { *(UT<B>*)((u8*)r + off) = (UT<B>)v; }
template <class T> AI T fld_(u8* p) { T v; memcpy(&v, p, sizeof v); return v; }
template <class T> AI void fst_(u8* p, T v) { memcpy(p, &v, sizeof v); }
template <int B> AI u32 fgm(u8* p) { return fld_<UT<B>>(p); }
template <int B> AI void fsm(u8* p, u32 v) { fst_<UT<B>>(p, (UT<B>)v); }
#define FLD(p, N, a) u8* p = fptr<N>(tlbr, a); if (__builtin_expect(!p, 0)) FBAIL
#define FST(p, N, a) u8* p = fptr<N>(tlbw, a); if (__builtin_expect(!p, 0)) FBAIL

AI void f_out(u32 fl) { memcpy(C.r, fx, 32); C.fl = fl; }
AI void f_in() { memcpy(fx, C.r, 32); }

// ---------------- cache ----------------
constexpr u32 FHN = 1 << 15;
FBlk* fhash[FHN];
AI u32 fh(u32 a) { return (a ^ (a >> 15)) & (FHN - 1); }
struct FPage { FBlk* list; u64 mask; u16 heat; u8 on; u8* vol; };  // vol: bytes the guest has patched
std::vector<FPage> fpages;
std::vector<u8*> fchunks;
u8* farena; size_t fleft, ftotal;
constexpr size_t FCHUNK = 4 << 20, FMAX = 64 << 20;

void* falloc(size_t n) {
    n = (n + 15) & ~15ul;
    if (n > fleft) { farena = (u8*)malloc(FCHUNK); fchunks.push_back(farena); fleft = FCHUNK; ftotal += FCHUNK; }
    void* p = farena; farena += n; fleft -= n; return p;
}
void f_reset() {
    for (u8* c : fchunks) free(c);
    fchunks.clear(); farena = nullptr; fleft = ftotal = 0;
    memset(fhash, 0, sizeof fhash);
    for (auto& pg : fpages) free(pg.vol);
    fpages.assign(((u64)RAM_SIZE + cpu_ram_extra) / 4096 + 1, FPage{});
    fcur = nullptr;
    tlb_flush();
}
bool f_codepage(u32 p) { u32 i = p >> 12; return i < fpages.size() && fpages[i].on; }
AI u64 fmask(u32 off, u32 n) {
    u32 a = off >> 6, b = std::min<u32>(off + n - 1, 0xFFF) >> 6;
    u64 m = b - a == 63 ? ~0ull : ((1ull << (b - a + 1)) - 1) << a;
    return m;
}
void f_kill(FBlk* b) {
    if (b->dead) return;
    b->dead = true; fst_kill++;
    FBlk*& h = fhash[fh(b->eip)]; if (h == b) h = nullptr;
}
void f_drop_page(u32 i) {
    FPage& pg = fpages[i];
    for (FBlk* b = pg.list; b; b = b->pnext) f_kill(b);
    pg.list = nullptr; pg.mask = 0; pg.on = 0;
}
// Returns true if the page still holds code.
bool f_written(u32 p, u32 n) {
    FPage& pg = fpages[p >> 12];
    if (!(pg.mask & fmask(p & 0xFFF, n))) return true;
    bool hit = false;
    FBlk** pp = &pg.list;
    while (*pp) {
        FBlk* b = *pp;
        bool kill = false;
        if (!b->dead && b->phys < p + n && p < b->phys + b->len) {
            for (u32 i = 0; i < n; i++) {
                u32 a = p + i;
                if (a < b->phys || a >= b->phys + b->len) continue;
                if (pg.vol && pg.vol[a & 0xFFF] == 2 && b->vol) continue;  // read live by the handler
                kill = true;
            }
            if (kill) {
                if (!pg.vol) pg.vol = (u8*)calloc(4096, 1);
                for (u32 i = 0; i < n; i++) if (!pg.vol[(p + i) & 0xFFF]) pg.vol[(p + i) & 0xFFF] = 1;
            }
        }
        if (b->dead || kill) { if (!b->dead) { f_kill(b); hit = true; } *pp = b->pnext; }
        else pp = &b->pnext;
    }
    if (hit && pg.heat < 0xFFFF) pg.heat++;
    if (!pg.list || pg.heat > 400) { f_drop_page(p >> 12); return false; }
    return true;
}

// ---------------- control ----------------
FCC void f_bail(FARGS) { f_out(fl); ip = o->eip; fbud = bud; fbail = true; fst_bail++; }

FBlk* f_get(u32 eip);
FCC void f_disp(FARGS) {
    if (bud <= 0) { f_out(fl); fbud = bud; return; }
    FBlk* b = fhash[fh(ip)];
    if (__builtin_expect(!b || b->eip != ip || b->epoch != fepoch, 0)) {
        b = f_get(ip);
        if (!b) { f_out(fl); fbud = bud; fbail = true; return; }
    }
    fcur = b; bud -= b->n; o = b->ops; FTAIL(o->fn);
}
template <int I> FCC void f_link(FARGS) {
    FBlk* from = fcur;
    u32 t = I ? o->nx : o->imm;
    if (bud <= 0) { ip = t; f_out(fl); fbud = bud; return; }
    FBlk* b = f_get(t);
    if (!b) { ip = t; f_out(fl); fbud = bud; fbail = true; return; }
    from->link[I] = b;
    fcur = b; bud -= b->n; o = b->ops; FTAIL(o->fn);
}
#define FGOTO(I) do { FBlk* _l = fcur->link[I]; \
    if (__builtin_expect(!_l || _l->dead || _l->epoch != fepoch || bud <= 0, 0)) FTAIL(f_link<I>); \
    fcur = _l; bud -= _l->n; o = _l->ops; FTAIL(o->fn); } while (0)

bool f_check();
// Run one instruction in the interpreter and continue in the block if nothing changed.
template <bool END> FCC void f_step(FARGS) {
    FBlk* b = fcur;
    f_out(fl); ip = o->eip;
    fbud = bud;
    step();
    bud -= cost - 1;
    f_in(); fl = C.fl;
    if (END) { fbud = bud; return; }
    if (__builtin_expect(b->dead || stopreq || ip != o->nx, 0)) { fbud = bud; return; }
    FNEXT;
}

// Reload a patched immediate or displacement from guest memory.
FCC void f_live(FARGS) {
    u8* h = fcur->host + (o[1].eip - fcur->eip);
    auto rd_ = [&](u32 at, u32 k) -> u32 {
        switch (k) { case 1: return h[at]; case 2: return (u32)(s32)(s8)h[at]; case 3: return fld_<u16>(h + at); case 4: return fld_<u32>(h + at); case 5: return h[at] & 31; case 6: return (u32)(u16)(s8)h[at]; }
        return 0;
    };
    if (o->x) o[1].imm = rd_(o->imm, o->x);
    if (o->y) o[1].disp = rd_(o->disp, o->y);
    if (o->x == 5 && !o[1].imm) { o++; FBAIL; }
    FNEXT;
}

// ---------------- ALU ----------------
template <int O, int B, bool FL> AI u32 falu(u32 a, u32 b, u32& fl) {
    constexpr u32 m = MASK<B>;
    u32 v, f;
    if constexpr (O == 1 || O == 4 || O == 6 || O == 8) {
        v = O == 1 ? a | b : O == 6 ? a ^ b : a & b;
        if (FL) fl = (fl & ~F_ARITH) | szp(v, B);
        return v;
    } else if constexpr (O == 0 || O == 2) {
        u32 cin = O == 2 ? fl & 1 : 0;
        u64 full = (u64)a + b + cin; v = (u32)full & m;
        if (FL) { f = szp(v, B) | ((a ^ b ^ v) & F_AF) | (u32)(full >> B); if ((a ^ v) & (b ^ v) & SIGN<B>) f |= F_OF; fl = (fl & ~F_ARITH) | f; }
        return v;
    } else {
        u32 cin = O == 3 ? fl & 1 : 0;
        v = (a - b - cin) & m;
        if (FL) { f = szp(v, B) | ((a ^ b ^ v) & F_AF); if ((u64)a < (u64)b + cin) f |= 1; if ((a ^ b) & (a ^ v) & SIGN<B>) f |= F_OF; fl = (fl & ~F_ARITH) | f; }
        return v;
    }
}
enum { K_RR, K_RM, K_MR, K_RI, K_MI };
template <int O, int B, int K, bool FL> FCC void f_alu(FARGS) {
    constexpr bool W = O < 7;
    if constexpr (K == K_RR) { u32 v = falu<O, B, FL>(fgr<B>(r, o->d), fgr<B>(r, o->s), fl); if (W) fsr<B>(r, o->d, v); }
    else if constexpr (K == K_RI) { u32 v = falu<O, B, FL>(fgr<B>(r, o->d), o->imm, fl); if (W) fsr<B>(r, o->d, v); }
    else if constexpr (K == K_RM) { FLD(p, B / 8, FEA); u32 v = falu<O, B, FL>(fgr<B>(r, o->d), fgm<B>(p), fl); if (W) fsr<B>(r, o->d, v); }
    else {
        u8* p = fptr<B / 8>(W ? tlbw : tlbr, FEA); if (__builtin_expect(!p, 0)) FBAIL;
        u32 v = falu<O, B, FL>(fgm<B>(p), K == K_MR ? fgr<B>(r, o->s) : o->imm, fl); if (W) fsm<B>(p, v);
    }
    FNEXT;
}
template <bool DEC, int B, bool M, bool FL> FCC void f_incdec(FARGS) {
    u8* p = nullptr; u32 a;
    if constexpr (M) { FST(q, B / 8, FEA); p = q; a = fgm<B>(p); } else a = fgr<B>(r, o->d);
    u32 cf = fl & 1;
    u32 v = falu<DEC ? 5 : 0, B, FL>(a, 1, fl);
    if (FL) fl = (fl & ~1u) | cf;
    if constexpr (M) fsm<B>(p, v); else fsr<B>(r, o->d, v);
    FNEXT;
}
template <int B, int K> FCC void f_mov(FARGS) {
    if constexpr (K == K_RR) fsr<B>(r, o->d, fgr<B>(r, o->s));
    else if constexpr (K == K_RI) fsr<B>(r, o->d, o->imm);
    else if constexpr (K == K_RM) { FLD(p, B / 8, FEA); fsr<B>(r, o->d, fgm<B>(p)); }
    else if constexpr (K == K_MR) { FST(p, B / 8, FEA); fsm<B>(p, fgr<B>(r, o->s)); }
    else { FST(p, B / 8, FEA); fsm<B>(p, o->imm); }
    FNEXT;
}
FCC void f_ld32(FARGS) { FLD(p, 4, FRG(o->b) + o->disp); FRG(o->d) = fld_<u32>(p); FNEXT; }
FCC void f_st32(FARGS) { FST(p, 4, FRG(o->b) + o->disp); fst_<u32>(p, FRG(o->s)); FNEXT; }
FCC void f_lea(FARGS) { FRG(o->d) = FEA; FNEXT; }
FCC void f_nop(FARGS) { FNEXT; }
template <int SB, bool SX, bool M, int DB> FCC void f_movx(FARGS) {
    u32 v;
    if constexpr (M) { FLD(p, SB / 8, FEA); v = fgm<SB>(p); } else v = fgr<SB>(r, o->s);
    if (SX) v = (u32)(s32)(typename Tr<SB>::S)v;
    fsr<DB>(r, o->d, v); FNEXT;
}
template <int B, bool M, bool NEG> FCC void f_un(FARGS) {
    u8* p = nullptr; u32 a;
    if constexpr (M) { FST(q, B / 8, FEA); p = q; a = fgm<B>(p); } else a = fgr<B>(r, o->d);
    u32 v = NEG ? falu<5, B, true>(0, a, fl) : ~a & MASK<B>;
    if constexpr (M) fsm<B>(p, v); else fsr<B>(r, o->d, v);
    FNEXT;
}
template <int O, int B, bool FL> AI u32 fshift(u32 v, u32 n, u32& fl) {
    u32 res, cf, of;
    if constexpr (O == 4) { res = (u32)((u64)v << n) & MASK<B>; if (FL) { cf = ((u64)v << n >> B) & 1; of = ((res >> (B - 1)) ^ cf) & 1; } }
    else if constexpr (O == 5) { res = (u32)((u64)v >> n); if (FL) { cf = ((u64)v >> (n - 1)) & 1; of = (v >> (B - 1)) & 1; } }
    else if constexpr (O == 7) { s64 s = (typename Tr<B>::S)v; res = (u32)(s >> n) & MASK<B>; if (FL) { cf = (s >> (n - 1)) & 1; of = 0; } }
    else {
        u32 k = n % B;
        if constexpr (O == 0) { res = k ? ((v << k) | (v >> (B - k))) & MASK<B> : v; if (FL) { cf = res & 1; of = ((res >> (B - 1)) ^ cf) & 1; } }
        else { res = k ? ((v >> k) | (v << (B - k))) & MASK<B> : v; if (FL) { cf = (res >> (B - 1)) & 1; of = (cf ^ (res >> (B - 2))) & 1; } }
        if (FL) fl = (fl & ~(F_CF | F_OF)) | cf | (of ? F_OF : 0);
        return res;
    }
    if (FL) fl = (fl & ~F_ARITH) | szp(res, B) | cf | (of ? F_OF : 0);
    return res;
}
template <int O, int B, bool M, bool CL, bool FL> FCC void f_sh(FARGS) {
    u32 n = CL ? (r[ECX] & 31) : o->imm;
    if (!CL || n) {
        if constexpr (M) { FST(p, B / 8, FEA); fsm<B>(p, fshift<O, B, FL>(fgm<B>(p), n, fl)); }
        else fsr<B>(r, o->d, fshift<O, B, FL>(fgr<B>(r, o->d), n, fl));
    }
    FNEXT;
}
template <int K, bool FL> FCC void f_imul(FARGS) {
    s32 a, b;
    if constexpr (K == K_RR) { a = FRG(o->d); b = FRG(o->s); }
    else if constexpr (K == K_RM) { FLD(p, 4, FEA); a = FRG(o->d); b = fld_<u32>(p); }
    else if constexpr (K == K_RI) { a = FRG(o->s); b = o->imm; }
    else { FLD(p, 4, FEA); a = fld_<u32>(p); b = o->imm; }
    s64 v = (s64)a * b;
    FRG(o->d) = (u32)v;
    if (FL) fl = (fl & ~F_ARITH) | szp((u32)v, 32) | (v != (s32)v ? (F_CF | F_OF) : 0);
    FNEXT;
}
template <int O, bool M> FCC void f_muldiv(FARGS) {
    u32 v;
    if constexpr (M) { FLD(p, 4, FEA); v = fld_<u32>(p); } else v = FRG(o->s);
    if constexpr (O == 4) {
        u64 x = (u64)r[0] * v; r[0] = (u32)x; r[2] = (u32)(x >> 32);
        fl = (fl & ~F_ARITH) | szp(r[0], 32) | (r[2] ? (F_CF | F_OF) : 0);
    } else if constexpr (O == 5) {
        s64 x = (s64)(s32)r[0] * (s32)v; r[0] = (u32)x; r[2] = (u32)((u64)x >> 32);
        fl = (fl & ~F_ARITH) | szp(r[0], 32) | (x != (s32)x ? (F_CF | F_OF) : 0);
    } else if constexpr (O == 6) {
        if (!v) FBAIL;
        u64 n = (u64)r[2] << 32 | r[0], q = n / v;
        if (q >> 32) FBAIL;
        r[2] = (u32)(n % v); r[0] = (u32)q; fl = (fl & ~F_ARITH) | szp(r[0], 32);
    } else {
        s64 d = (s32)v, n = (s64)((u64)r[2] << 32 | r[0]);
        if (!d || (n == INT64_MIN && d == -1)) FBAIL;
        s64 q = n / d;
        if (q != (s32)q) FBAIL;
        r[2] = (u32)(n % d); r[0] = (u32)q; fl = (fl & ~F_ARITH) | szp(r[0], 32);
    }
    FNEXT;
}
template <bool L, bool CL, bool M> FCC void f_shd(FARGS) {
    u32 n = CL ? (r[ECX] & 31) : o->imm;
    if (n) {
        u8* p = nullptr; u32 d, s = FRG(o->s), v, cf;
        if constexpr (M) { FST(q, 4, FEA); p = q; d = fld_<u32>(p); } else d = FRG(o->d);
        if (L) { u64 w = ((u64)d << 32) | s; v = (u32)((w << n) >> 32); cf = (d >> (32 - n)) & 1; }
        else { u64 w = ((u64)s << 32) | d; v = (u32)(w >> n); cf = (d >> (n - 1)) & 1; }
        if constexpr (M) fst_<u32>(p, v); else FRG(o->d) = v;
        fl = (fl & ~F_ARITH) | szp(v, 32) | cf | (((v ^ d) >> 31) ? F_OF : 0);
    }
    FNEXT;
}
FCC void f_cdq(FARGS) { r[2] = (u32)((s32)r[0] >> 31); FNEXT; }
FCC void f_cwde(FARGS) { r[0] = (u32)(s32)(s16)r[0]; FNEXT; }
FCC void f_xchg(FARGS) { std::swap(FRG(o->d), FRG(o->s)); FNEXT; }
FCC void f_bswap(FARGS) { FRG(o->d) = __builtin_bswap32(FRG(o->d)); FNEXT; }
FCC void f_sahf(FARGS) { fl = (fl & ~0xD5u) | ((r[0] >> 8) & 0xD5); FNEXT; }
FCC void f_lahf(FARGS) { fsr<8>(r, 1, (fl & 0xD5) | 2); FNEXT; }
template <int O> FCC void f_cf(FARGS) { fl = O == 0 ? fl & ~1u : O == 1 ? fl | 1 : fl ^ 1; FNEXT; }
template <int K, bool M> FCC void f_bt(FARGS) {
    u32 bit = o->imm, mk = 1u << bit, v; u8* p = nullptr;
    if constexpr (M) { p = fptr<4>(K ? tlbw : tlbr, FEA); if (!p) FBAIL; v = fld_<u32>(p); } else v = FRG(o->d);
    fl = (fl & ~1u) | ((v & mk) ? 1 : 0);
    if (K) {
        v = K == 1 ? v | mk : K == 2 ? v & ~mk : v ^ mk;
        if constexpr (M) fst_<u32>(p, v); else FRG(o->d) = v;
    }
    FNEXT;
}

// ---------------- stack and branches ----------------
FCC void f_push(FARGS) { u32 s = r[ESP] - 4; FST(p, 4, s); fst_<u32>(p, FRG(o->s)); r[ESP] = s; FNEXT; }
FCC void f_pushi(FARGS) { u32 s = r[ESP] - 4; FST(p, 4, s); fst_<u32>(p, o->imm); r[ESP] = s; FNEXT; }
FCC void f_pushm(FARGS) { FLD(q, 4, FEA); u32 s = r[ESP] - 4; FST(p, 4, s); fst_<u32>(p, fld_<u32>(q)); r[ESP] = s; FNEXT; }
FCC void f_pop(FARGS) { FLD(p, 4, r[ESP]); u32 v = fld_<u32>(p); r[ESP] += 4; FRG(o->d) = v; FNEXT; }
FCC void f_leave(FARGS) { u32 s = r[EBP]; FLD(p, 4, s); r[EBP] = fld_<u32>(p); r[ESP] = s + 4; FNEXT; }

template <int CC> AI bool fcc(u32 f) {
    switch (CC) {
    case 0: return f & F_OF; case 1: return !(f & F_OF);
    case 2: return f & 1; case 3: return !(f & 1);
    case 4: return f & F_ZF; case 5: return !(f & F_ZF);
    case 6: return f & (F_CF | F_ZF); case 7: return !(f & (F_CF | F_ZF));
    case 8: return f & F_SF; case 9: return !(f & F_SF);
    case 10: return f & F_PF; case 11: return !(f & F_PF);
    case 12: return !(f & F_SF) != !(f & F_OF); case 13: return !(f & F_SF) == !(f & F_OF);
    case 14: return (f & F_ZF) || (!(f & F_SF) != !(f & F_OF));
    default: return !((f & F_ZF) || (!(f & F_SF) != !(f & F_OF)));
    }
}
FCC void f_jmp(FARGS) { FGOTO(0); }
template <int CC> FCC void f_jcc(FARGS) { if (fcc<CC>(fl)) FGOTO(0); FGOTO(1); }
template <int CC, bool M> FCC void f_setcc(FARGS) {
    u32 v = fcc<CC>(fl);
    if constexpr (M) { FST(p, 1, FEA); *p = v; } else fsr<8>(r, o->d, v);
    FNEXT;
}
FCC void f_call(FARGS) { u32 s = r[ESP] - 4; FST(p, 4, s); fst_<u32>(p, o->nx); r[ESP] = s; FGOTO(0); }
template <bool M, bool CALL> FCC void f_ind(FARGS) {
    u32 t;
    if constexpr (M) { FLD(q, 4, FEA); t = fld_<u32>(q); } else t = FRG(o->s);
    if (__builtin_expect(t > fclim, 0)) FBAIL;
    if (CALL) { u32 s = r[ESP] - 4; FST(p, 4, s); fst_<u32>(p, o->nx); r[ESP] = s; }
    ip = t; FTAIL(f_disp);
}
FCC void f_ret(FARGS) {
    FLD(p, 4, r[ESP]); u32 t = fld_<u32>(p);
    if (__builtin_expect(t > fclim, 0)) FBAIL;
    r[ESP] += 4 + o->imm; ip = t; FTAIL(f_disp);
}

// ---------------- string ops ----------------
template <int K, int B> FCC void f_str1(FARGS) {
    constexpr u32 N = B / 8;
    u32 st = (fl & F_DF) ? (u32)-N : N;
    if constexpr (K == 0) { FLD(q, N, r[ESI]); FST(p, N, r[EDI]); fsm<B>(p, fgm<B>(q)); r[ESI] += st; r[EDI] += st; }
    else if constexpr (K == 1) { FST(p, N, r[EDI]); fsm<B>(p, r[0]); r[EDI] += st; }
    else { FLD(q, N, r[ESI]); fsr<B>(r, 0, fgm<B>(q)); r[ESI] += st; }
    FNEXT;
}

// ---------------- x87 ----------------
using x86::Priv;
#define FPG Priv* P_ = x86::P(C.fpu); if (__builtin_expect(P_->exact_mask || (C.cr0 & (CR0_EM | CR0_TS)), 0)) FBAIL
AI double& FS_(Priv* p, int i) { return p->st[(p->top + i) & 7]; }
AI void fpush_(Priv* p, double v) { p->top = (p->top - 1) & 7; p->st[p->top] = v; p->tags |= 1u << p->top; }
AI void fpop_(Priv* p) { p->tags &= ~(1u << p->top); p->top = (p->top + 1) & 7; }
template <int K> constexpr int FKS = K == 1 ? 8 : K == 3 ? 2 : 4;
template <int K> AI double fload(u8* p) {
    if constexpr (K == 0) return fld_<float>(p); else if constexpr (K == 1) return fld_<double>(p);
    else if constexpr (K == 2) return fld_<s32>(p); else return fld_<s16>(p);
}
template <int K> FCC void f_fld(FARGS) { FPG; FLD(p, FKS<K>, FEA); fpush_(P_, fload<K>(p)); FNEXT; }
FCC void f_fldr(FARGS) { FPG; fpush_(P_, FS_(P_, o->d)); FNEXT; }
template <int K> FCC void f_fldk(FARGS) { FPG; fpush_(P_, K ? 1.0 : 0.0); FNEXT; }
FCC void f_fxch(FARGS) { FPG; std::swap(FS_(P_, 0), FS_(P_, o->d)); P_->tags |= (1u << P_->top) | (1u << ((P_->top + o->d) & 7)); P_->fsw &= ~x86::C1; FNEXT; }
template <int K, bool POP> FCC void f_fst(FARGS) {
    FPG; FST(p, FKS<K>, FEA);
    if constexpr (K == 0) fst_<float>(p, (float)P_->st[P_->top]); else fst_<double>(p, P_->st[P_->top]);
    if (POP) fpop_(P_);
    FNEXT;
}
template <bool POP> FCC void f_fstr(FARGS) { FPG; FS_(P_, o->d) = FS_(P_, 0); P_->tags |= 1u << ((P_->top + o->d) & 7); if (POP) fpop_(P_); FNEXT; }
template <int O> AI double farith(double a, double b) {
    double v;
    if constexpr (O == 0) v = a + b; else if constexpr (O == 1) v = a * b; else if constexpr (O == 4) v = a - b;
    else if constexpr (O == 5) v = b - a; else if constexpr (O == 6) v = a / b; else v = b / a;
    if (__builtin_expect(v != v, 0) && a == a && b == b) v = x86::bitsd(0xFFF8000000000000ull);
    return v;
}
AI void fcom_(Priv* p, double a, double b) {
    u32 f = a > b ? 0 : a < b ? x86::C0 : a == b ? x86::C3 : (x86::C0 | x86::C2 | x86::C3);
    p->fsw = (p->fsw & ~x86::CALL_C) | f;
}
template <int O, int K> FCC void f_farm(FARGS) {
    FPG; FLD(p, FKS<K>, FEA);
    double b = fload<K>(p); double& a = P_->st[P_->top];
    if constexpr (O == 2 || O == 3) { fcom_(P_, a, b); if (O == 3) fpop_(P_); }
    else { a = farith<O>(a, b); P_->tags |= 1u << P_->top; }
    FNEXT;
}
template <int O, int MD> FCC void f_farr(FARGS) {
    FPG;
    if constexpr (O == 2 || O == 3) { fcom_(P_, FS_(P_, 0), FS_(P_, o->d)); if (O == 3) fpop_(P_); if (MD == 2) fpop_(P_); }
    else if constexpr (MD == 0) { double& a = FS_(P_, 0); a = farith<O>(a, FS_(P_, o->d)); P_->tags |= 1u << P_->top; }
    else { double& a = FS_(P_, o->d); a = farith<O>(a, FS_(P_, 0)); P_->tags |= 1u << ((P_->top + o->d) & 7); if (MD == 2) fpop_(P_); }
    FNEXT;
}
template <int O> FCC void f_fun(FARGS) {
    FPG; double& a = P_->st[P_->top];
    if constexpr (O == 0) { a = -a; P_->fsw &= ~x86::C1; }
    else if constexpr (O == 1) { a = fabs(a); P_->fsw &= ~x86::C1; }
    else { double v = sqrt(a); a = (v != v && a == a) ? x86::bitsd(0xFFF8000000000000ull) : v; P_->tags |= 1u << P_->top; }
    FNEXT;
}
FCC void f_fnstsw(FARGS) { if (C.cr0 & (CR0_EM | CR0_TS)) FBAIL; Priv* p = x86::P(C.fpu); fsr<16>(r, 0, (p->fsw & ~0x3800u) | (p->top << 11)); FNEXT; }
template <int K, bool POP> FCC void f_fist(FARGS) {
    FPG; FST(p, FKS<K>, FEA);
    double v = P_->st[P_->top];
    switch ((P_->fcw >> 10) & 3) { case 0: v = __builtin_roundeven(v); break; case 1: v = floor(v); break; case 2: v = ceil(v); break; default: v = trunc(v); }
    constexpr double lim = K == 2 ? 2147483648.0 : 32768.0;
    if (!(v >= -lim && v < lim)) FBAIL;
    if constexpr (K == 2) fst_<s32>(p, (s32)v); else fst_<s16>(p, (s16)v);
    if (POP) fpop_(P_);
    FNEXT;
}
// Generic x87 through the shared implementation, without redecoding.
FCC void f_fgen(FARGS) {
    if (C.cr0 & (CR0_EM | CR0_TS)) FBAIL;
    u8* p = nullptr; u32 n = o->z & 0x7F; bool w = o->z & 0x80;
    if (n) { p = fptr<8>(w ? tlbw : tlbr, FEA); if (!p) FBAIL; if (!w) memcpy(fbuf + 16, p, n); }
    Priv* P_ = x86::P(C.fpu);
    P_->flags = fl; C.fpu->r[EAX] = r[0];
    { FMem g; x86::fpu_exec(C.fpu, 0, o->x, o->y, 16, false); }
    fl = P_->flags; r[0] = C.fpu->r[EAX];
    if (w) memcpy(p, fbuf + 16, n);
    FNEXT;
}

// ---------------- tables ----------------
template <int O, int B, bool FL> struct FRow { static constexpr FFn t[5] = {f_alu<O, B, K_RR, FL>, f_alu<O, B, K_RM, FL>, f_alu<O, B, K_MR, FL>, f_alu<O, B, K_RI, FL>, f_alu<O, B, K_MI, FL>}; };
template <int B, bool FL> FFn falu_fn(int o, int k) {
    static constexpr const FFn* t[9] = {FRow<0, B, FL>::t, FRow<1, B, FL>::t, FRow<2, B, FL>::t, FRow<3, B, FL>::t, FRow<4, B, FL>::t,
                                        FRow<5, B, FL>::t, FRow<6, B, FL>::t, FRow<7, B, FL>::t, FRow<8, B, FL>::t};
    return t[o][k];
}
template <int B> FFn falu_b(int o, int k, bool f) { return f ? falu_fn<B, true>(o, k) : falu_fn<B, false>(o, k); }
template <int O, int B, bool M, bool CL> FFn fsh4(bool f) { return f ? f_sh<O, B, M, CL, true> : f_sh<O, B, M, CL, false>; }
template <int O, int B> FFn fsh3(bool m, bool cl, bool f) {
    if (m) return cl ? fsh4<O, B, true, true>(f) : fsh4<O, B, true, false>(f);
    return cl ? fsh4<O, B, false, true>(f) : fsh4<O, B, false, false>(f);
}
template <int B> FFn fsh_b(int o, bool m, bool cl, bool f) {
    switch (o) {
    case 0: return fsh3<0, B>(m, cl, f); case 1: return fsh3<1, B>(m, cl, f);
    case 4: case 6: return fsh3<4, B>(m, cl, f); case 5: return fsh3<5, B>(m, cl, f); case 7: return fsh3<7, B>(m, cl, f);
    }
    return nullptr;
}
template <int B> FFn fmov_b(int k) { static constexpr FFn t[5] = {f_mov<B, K_RR>, f_mov<B, K_RM>, f_mov<B, K_MR>, f_mov<B, K_RI>, f_mov<B, K_MI>}; return t[k]; }
template <int B> FFn finc_b(bool d, bool m, bool f) {
    static constexpr FFn t[8] = {f_incdec<0, B, 0, 0>, f_incdec<0, B, 0, 1>, f_incdec<0, B, 1, 0>, f_incdec<0, B, 1, 1>,
                                 f_incdec<1, B, 0, 0>, f_incdec<1, B, 0, 1>, f_incdec<1, B, 1, 0>, f_incdec<1, B, 1, 1>};
    return t[d * 4 + m * 2 + f];
}
template <int B> FFn fun_b(bool m, bool n) { static constexpr FFn t[4] = {f_un<B, 0, 0>, f_un<B, 0, 1>, f_un<B, 1, 0>, f_un<B, 1, 1>}; return t[m * 2 + n]; }
template <int B> FFn fstr_b(int k) { static constexpr FFn t[3] = {f_str1<0, B>, f_str1<1, B>, f_str1<2, B>}; return t[k]; }
#define FBS(b, fn, ...) ((b) == 32 ? fn<32>(__VA_ARGS__) : (b) == 16 ? fn<16>(__VA_ARGS__) : fn<8>(__VA_ARGS__))

template <template <int> class T, int... I> struct FT16 { static constexpr FFn t[16] = {T<I>::f...}; };
template <template <int> class T> const FFn* ft16() { return FT16<T, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15>::t; }
template <int X> struct FJ { static constexpr FFn f = f_jcc<X>; };
template <int X> struct FSr { static constexpr FFn f = f_setcc<X, false>; };
template <int X> struct FSm { static constexpr FFn f = f_setcc<X, true>; };
template <int K> FFn farm_s(int o) { static constexpr FFn t[8] = {f_farm<0, K>, f_farm<1, K>, f_farm<2, K>, f_farm<3, K>, f_farm<4, K>, f_farm<5, K>, f_farm<6, K>, f_farm<7, K>}; return t[o]; }
template <int K> FFn farr_s(int o) { static constexpr FFn t[8] = {f_farr<0, K>, f_farr<1, K>, f_farr<2, K>, f_farr<3, K>, f_farr<4, K>, f_farr<5, K>, f_farr<6, K>, f_farr<7, K>}; return t[o]; }

AI u8 fro(int r, int b) { return b == 8 ? (r < 4 ? r * 4 : (r - 4) * 4 + 1) : r * 4; }

FFn ffpu_sel(const x86::Insn& in, FOp& o) {
    o.x = (u8)in.op; o.y = in.modrm; o.d = in.rm;
    int g = in.reg;
    if (in.mem) {
        switch (in.op) {
        case 0xD8: return farm_s<0>(g);
        case 0xDC: return farm_s<1>(g);
        case 0xDA: return farm_s<2>(g);
        case 0xDE: return farm_s<3>(g);
        case 0xD9: switch (g) { case 0: return f_fld<0>; case 2: return f_fst<0, 0>; case 3: return f_fst<0, 1>; } break;
        case 0xDD: switch (g) { case 0: return f_fld<1>; case 2: return f_fst<1, 0>; case 3: return f_fst<1, 1>; } break;
        case 0xDB: switch (g) { case 0: return f_fld<2>; case 2: return f_fist<2, 0>; case 3: return f_fist<2, 1>; } break;
        case 0xDF: switch (g) { case 0: return f_fld<3>; case 2: return f_fist<3, 0>; case 3: return f_fist<3, 1>;
                                case 5: o.z = 8; return f_fgen; case 7: o.z = 0x88; return f_fgen; } break;
        }
        return nullptr;
    }
    switch (in.op) {
    case 0xD8: return farr_s<0>(g);
    case 0xDC: if (g == 2 || g == 3) break; return farr_s<1>(g < 4 ? g : g ^ 1);
    case 0xDE:
        if (in.modrm == 0xD9) return f_farr<3, 2>;
        if (g == 2 || g == 3) break;
        return farr_s<2>(g < 4 ? g : g ^ 1);
    case 0xD9:
        if (g == 0) return f_fldr;
        if (g == 1) return f_fxch;
        switch (in.modrm) { case 0xE0: return f_fun<0>; case 0xE1: return f_fun<1>; case 0xFA: return f_fun<2>; case 0xE8: return f_fldk<1>; case 0xEE: return f_fldk<0>; case 0xD0: return f_nop; }
        break;
    case 0xDD:
        if (g == 2) return f_fstr<0>;
        if (g == 3) return f_fstr<1>;
        if (g == 4) return f_farr<2, 0>;
        if (g == 5) return f_farr<3, 0>;
        break;
    case 0xDA: if (in.modrm == 0xE9) return f_farr<3, 2>; break;
    case 0xDF: if (in.modrm == 0xE0) return f_fnstsw; break;
    }
    return fpu_reg_ok(in.op, in.modrm) ? f_fgen : nullptr;
}

// Instructions safe to run through step() in the middle of a block.
bool f_inline_ok(const x86::Insn& in) {
    u32 op = in.op;
    if (x86::is_branch(in)) return false;
    if (op < 0x40) return (op & 7) < 6;
    switch (op) {
    case 0x40 ... 0x62: case 0x68 ... 0x6B: case 0x80 ... 0x8D: case 0x8F ... 0x99: case 0x9B: case 0x9C:
    case 0x9E ... 0xC1: case 0xC6 ... 0xC9: case 0xD0 ... 0xDF: case 0xF5 ... 0xF9: case 0xFC ... 0xFF: return true;
    case 0x140 ... 0x14F: case 0x190 ... 0x19F: case 0x1A3 ... 0x1A5: case 0x1AB ... 0x1B1: case 0x1B3: case 0x1B6 ... 0x1CF: return true;
    }
    return false;
}

FBlk* f_build(u32 eip, u8* host) {
    constexpr int MAXI = 48;
    x86::Insn ins[MAXI]; u32 live[MAXI];
    u32 phys = (u32)(host - RAM), room = 0x1000 - (phys & 0xFFF);
    int n = 0; u32 pos = 0;
    {
        static u8 win[0x1000 + 64];
        u32 avail = std::min<u32>(room, MAXI * 15);
        memcpy(win, host, avail); memset(win + avail, 0, 32);
        u8* save = MEM; MEM = win;  // decode() reads MEM[]
        while (n < MAXI && pos < avail) {
            x86::Insn& in = ins[n];
            if (!x86::decode(pos, in) || pos + in.len > avail) break;
            in.eip = eip + pos;
            n++; pos += in.len;
            if (x86::is_branch(in) || !f_inline_ok(in)) break;
        }
        MEM = save;
    }
    if (!n) return nullptr;
    u32 lv = F_ARITH;
    for (int i = n - 1; i >= 0; i--) {
        live[i] = lv; u32 w, rd_ = x86::flag_use(ins[i], &w);
        lv = (lv & ~w) | rd_;
    }
    FOp out[2 * MAXI + 1]; int k = 0; bool term = false;
    u8* vol = fpages[phys >> 12].vol; bool anyvol = false;
    for (int i = 0; i < n && !term; i++) {
        const x86::Insn& in = ins[i];
        FOp o{}; o.eip = in.eip; o.nx = in.eip + in.len; o.b = o.i = 32;
        u32 op = in.op; int vb_ = in.o16 ? 16 : 32, b = (op & 1) ? vb_ : 8;
        bool fl = live[i] != 0;
        u32 po = in.eip - eip, ao = (phys + po) & 0xFFF;
        bool patched = false;
        if (vol) for (u32 j = 0; j < in.len; j++) if (vol[ao + j]) { patched = true; break; }
        int ik = 0, dk = 0;  // live encodings for imm and disp
        auto fb = [&]() { bool e = !f_inline_ok(in); o.fn = e ? f_step<true> : f_step<false>; out[k++] = o; if (e) term = true; };
        auto emit = [&](FFn f) {
            if (patched) {
                static const int w[7] = {0, 1, 1, 2, 4, 1, 1};
                int iw = w[ik], dw = w[dk], ia = in.len - iw, da = ia - dw;
                bool ok = ik || dk;
                for (int j = 0; j < in.len; j++) if (vol[ao + j] && j < da) ok = false;
                if (!ok) { if (f_inline_ok(in) || x86::is_branch(in)) { o.fn = f_step<true>; out[k++] = o; term = true; } else { o.fn = f; out[k++] = o; } return; }
                FOp l{}; l.fn = f_live; l.x = ik; l.imm = ia; l.y = dk; l.disp = da;
                for (int j = da; j < in.len; j++) vol[ao + j] = 2;
                anyvol = true;
                out[k++] = l;
            }
            o.fn = f; out[k++] = o;
        };
        if (patched && in.mem) {
            if (op >= 0xA0 && op <= 0xA3) dk = 4;
            else if (in.mod == 2 || (in.mod == 0 && in.base < 0)) dk = 4;
            else if (in.mod == 1) dk = 2;
        }
        if (in.a16) { fb(); continue; }
        if (in.mem) {
            int sg = in.seg == 0x26 ? ES : in.seg == 0x2E ? CS : in.seg == 0x36 ? SS : in.seg == 0x3E ? DS : in.seg == 0x64 ? FS : in.seg == 0x65 ? GS : -1;
            if (op != 0x8D && (sg == CS || sg == FS || sg == GS)) { fb(); continue; }
            if (in.base >= 0) o.b = in.base * 4;
            if (in.index >= 0) { o.i = in.index * 4; o.sc = in.scale; }
            o.disp = in.disp;
        }
        int isz = b == 32 ? 4 : b == 16 ? 3 : 1;
        auto alu_ = [&](int a, int kk, int d, int s, u32 im) {
            o.d = fro(d, b); o.s = fro(s, b); o.imm = im & (b == 32 ? ~0u : (1u << b) - 1);
            if (kk == K_RI || kk == K_MI) ik = op == 0x83 ? (b == 16 ? 6 : 2) : isz;
            if (a >= 7 && !fl && !patched) emit(f_nop); else emit(FBS(b, falu_b, a, kk, fl));
        };
        if (op < 0x40) {
            if ((op & 7) >= 6) { fb(); continue; }
            int a = op >> 3, f = op & 7;
            if (f >= 4) alu_(a, K_RI, 0, 0, in.imm);
            else if (f < 2) alu_(a, in.mem ? K_MR : K_RR, in.rm, in.reg, 0);
            else alu_(a, in.mem ? K_RM : K_RR, in.reg, in.rm, 0);
            continue;
        }
        auto mov = [&](int kk) {
            if (b == 32 && in.index < 0 && kk == K_RM) return emit(f_ld32);
            if (b == 32 && in.index < 0 && kk == K_MR) return emit(f_st32);
            emit(FBS(b, fmov_b, kk));
        };
        auto tgt = [&](u32 rel) -> bool { o.imm = o.nx + rel; return o.imm <= fclim; };
        switch (op) {
        case 0x40 ... 0x4F: o.d = fro(op & 7, vb_); emit(FBS(vb_, finc_b, op >= 0x48, false, (live[i] & ~F_CF) != 0)); continue;
        case 0x50 ... 0x57: if (in.o16) break; o.s = (op & 7) * 4; emit(f_push); continue;
        case 0x58 ... 0x5F: if (in.o16) break; o.d = (op & 7) * 4; emit(f_pop); continue;
        case 0x68: case 0x6A: if (in.o16) break; ik = op == 0x6A ? 2 : 4; o.imm = op == 0x6A ? (u32)(s32)(s8)in.imm : in.imm; emit(f_pushi); continue;
        case 0x69: case 0x6B: {
            if (in.o16) break;
            ik = op == 0x6B ? 2 : 4; o.d = in.reg * 4; o.s = in.rm * 4; o.imm = op == 0x6B ? (u32)(s32)(s8)in.imm : in.imm;
            static constexpr FFn t[4] = {f_imul<K_RI, 0>, f_imul<K_RI, 1>, f_imul<K_MI, 0>, f_imul<K_MI, 1>};
            emit(t[in.mem * 2 + fl]); continue;
        }
        case 0x1AF: {
            if (in.o16) break;
            o.d = in.reg * 4; o.s = in.rm * 4;
            static constexpr FFn t[4] = {f_imul<K_RR, 0>, f_imul<K_RR, 1>, f_imul<K_RM, 0>, f_imul<K_RM, 1>};
            emit(t[in.mem * 2 + fl]); continue;
        }
        case 0x70 ... 0x7F: case 0x180 ... 0x18F:
            if (in.o16 || !tgt(op < 0x100 ? (u32)(s32)(s8)in.imm : in.imm)) break;
            emit(ft16<FJ>()[op & 15]); term = true; continue;
        case 0x80 ... 0x83: alu_(in.reg, in.mem ? K_MI : K_RI, in.rm, 0, op == 0x83 ? (u32)(s32)(s8)in.imm : in.imm); continue;
        case 0x84: case 0x85: alu_(8, in.mem ? K_MR : K_RR, in.rm, in.reg, 0); continue;
        case 0xA8: case 0xA9: alu_(8, K_RI, 0, 0, in.imm); continue;
        case 0x87: if (in.o16 || in.mem) break; o.d = in.rm * 4; o.s = in.reg * 4; emit(f_xchg); continue;
        case 0x88: case 0x89: o.s = fro(in.reg, b); o.d = fro(in.rm, b); mov(in.mem ? K_MR : K_RR); continue;
        case 0x8A: case 0x8B: o.d = fro(in.reg, b); o.s = fro(in.rm, b); mov(in.mem ? K_RM : K_RR); continue;
        case 0x8D: if (in.o16 || !in.mem) break; o.d = in.reg * 4; emit(f_lea); continue;
        case 0x90: emit(f_nop); continue;
        case 0x91 ... 0x97: if (in.o16) break; o.s = (op & 7) * 4; emit(f_xchg); continue;
        case 0x98: if (in.o16) break; emit(f_cwde); continue;
        case 0x99: if (in.o16) break; emit(f_cdq); continue;
        case 0x9E: emit(f_sahf); continue;
        case 0x9F: emit(f_lahf); continue;
        case 0xA0 ... 0xA3: mov(op < 0xA2 ? K_RM : K_MR); continue;
        case 0xA4: case 0xA5: case 0xAA ... 0xAD:
            if (in.rep || (in.seg && in.seg != 0x3E && in.seg != 0x26 && in.seg != 0x36)) break;
            emit(FBS(b, fstr_b, op < 0xA6 ? 0 : op < 0xAC ? 1 : 2)); continue;
        case 0xB0 ... 0xB7: ik = 1; o.d = fro(op & 7, 8); o.imm = in.imm; b = 8; mov(K_RI); continue;
        case 0xB8 ... 0xBF: ik = in.o16 ? 3 : 4; o.d = (op & 7) * 4; o.imm = in.imm; b = vb_; mov(K_RI); continue;
        case 0xC0: case 0xC1: case 0xD0 ... 0xD3: {
            bool cl = op >= 0xD2; u32 cnt = op >= 0xD0 ? 1 : (in.imm & 31);
            if (!cl && !cnt) break;
            if (op < 0xD0) ik = 5;
            FFn f = FBS(b, fsh_b, in.reg, in.mem, cl, fl);
            if (!f) break;
            o.d = fro(in.rm, b); o.imm = cnt; emit(f); continue;
        }
        case 0xC2: case 0xC3: if (in.o16) break; o.imm = op == 0xC2 ? in.imm : 0; emit(f_ret); term = true; continue;
        case 0xC6: case 0xC7: if (in.reg) break; ik = isz; o.d = fro(in.rm, b); o.imm = in.imm; mov(in.mem ? K_MI : K_RI); continue;
        case 0xC9: if (in.o16) break; emit(f_leave); continue;
        case 0xD8 ... 0xDF: { if (in.o16) break; FFn f = ffpu_sel(in, o); if (!f) break; emit(f); continue; }
        case 0xE8: if (in.o16 || !tgt(in.imm)) break; emit(f_call); term = true; continue;
        case 0xE9: case 0xEB: if (in.o16 || !tgt(op == 0xEB ? (u32)(s32)(s8)in.imm : in.imm)) break; emit(f_jmp); term = true; continue;
        case 0xF5: emit(f_cf<2>); continue;
        case 0xF8: emit(f_cf<0>); continue;
        case 0xF9: emit(f_cf<1>); continue;
        case 0xF6: case 0xF7: {
            if (in.reg < 2) { alu_(8, in.mem ? K_MI : K_RI, in.rm, 0, in.imm); continue; }
            o.d = o.s = fro(in.rm, b);
            if (in.reg < 4) { emit(FBS(b, fun_b, in.mem, in.reg == 3)); continue; }
            if (b != 32) break;
            static constexpr FFn t[8] = {f_muldiv<4, 0>, f_muldiv<4, 1>, f_muldiv<5, 0>, f_muldiv<5, 1>, f_muldiv<6, 0>, f_muldiv<6, 1>, f_muldiv<7, 0>, f_muldiv<7, 1>};
            emit(t[(in.reg - 4) * 2 + in.mem]); continue;
        }
        case 0xFE: case 0xFF:
            if (in.reg < 2) { o.d = fro(in.rm, b); emit(FBS(b, finc_b, in.reg == 1, in.mem, (live[i] & ~F_CF) != 0)); continue; }
            if (op == 0xFE || in.o16) break;
            o.s = in.rm * 4;
            if (in.reg == 2) { emit(in.mem ? f_ind<1, 1> : f_ind<0, 1>); term = true; continue; }
            if (in.reg == 4) { emit(in.mem ? f_ind<1, 0> : f_ind<0, 0>); term = true; continue; }
            if (in.reg == 6) { emit(in.mem ? f_pushm : f_push); continue; }
            break;
        case 0x190 ... 0x19F: o.d = fro(in.rm, 8); emit((in.mem ? ft16<FSm>() : ft16<FSr>())[op & 15]); continue;
        case 0x1A4: case 0x1A5: case 0x1AC: case 0x1AD: {
            if (in.o16) break;
            if (!(op & 1)) ik = 5; o.d = in.rm * 4; o.s = in.reg * 4; o.imm = in.imm & 31;
            static constexpr FFn t[8] = {f_shd<0, 0, 0>, f_shd<0, 0, 1>, f_shd<0, 1, 0>, f_shd<0, 1, 1>, f_shd<1, 0, 0>, f_shd<1, 0, 1>, f_shd<1, 1, 0>, f_shd<1, 1, 1>};
            emit(t[(op < 0x1AC) * 4 + (op & 1) * 2 + in.mem]); continue;
        }
        case 0x1BA: {
            if (in.o16 || in.reg < 4) break;
            o.d = in.rm * 4; o.imm = in.imm & 31;
            static constexpr FFn t[8] = {f_bt<0, 0>, f_bt<0, 1>, f_bt<1, 0>, f_bt<1, 1>, f_bt<2, 0>, f_bt<2, 1>, f_bt<3, 0>, f_bt<3, 1>};
            emit(t[(in.reg - 4) * 2 + in.mem]); continue;
        }
        case 0x1B6: case 0x1B7: case 0x1BE: case 0x1BF: {
#define FX4(S, X) f_movx<S, X, 0, 32>, f_movx<S, X, 1, 32>, f_movx<S, X, 0, 16>, f_movx<S, X, 1, 16>
            static constexpr FFn t[16] = {FX4(8, 0), FX4(8, 1), FX4(16, 0), FX4(16, 1)};
#undef FX4
            int sb = (op & 1) ? 16 : 8;
            o.d = in.reg * 4; o.s = fro(in.rm, sb);
            emit(t[(op & 1) * 8 + (op >= 0x1BE) * 4 + in.o16 * 2 + in.mem]); continue;
        }
        case 0x1C8 ... 0x1CF: if (in.o16) break; o.d = (op & 7) * 4; emit(f_bswap); continue;
        }
        fb();
    }
    if (!term) { FOp o{}; o.fn = f_jmp; o.eip = o.imm = eip + pos; out[k++] = o; }
    size_t sz = offsetof(FBlk, ops) + k * sizeof(FOp);
    FBlk* bk = (FBlk*)falloc(sz + pos);
    memset(bk, 0, offsetof(FBlk, ops));
    bk->vol = anyvol; bk->eip = eip; bk->len = pos; bk->n = n; bk->epoch = fepoch; bk->host = host; bk->phys = phys;
    bk->bytes = (u8*)bk + sz;
    memcpy(bk->ops, out, k * sizeof(FOp)); memcpy(bk->bytes, host, pos);
    FPage& pg = fpages[phys >> 12];
    if (!pg.on) { pg.on = 1; for (auto& e : tlbw) if (e.tag != 1 && (u8*)(e.add + e.tag) == RAM + (phys & ~0xFFFu)) e.tag = 1; }
    pg.mask |= fmask(phys & 0xFFF, pos);
    bk->pnext = pg.list; pg.list = bk;
    fst_blk++;
    return bk;
}

// Host address of code at eip without faulting.
u8* f_code(u32 eip) {
    u32 l = fcbase + eip;
    if ((l & ~0xFFFu) == code_tag) return (u8*)(code_add + l);
    u32 p = l & a20mask;
    if (C.cr0 & CR0_PG) {
        u32 pde = phys_rd((C.cr3 & ~0xFFFu) + ((l >> 22) << 2), 4);
        if (!(pde & 1)) return nullptr;
        u32 pte = pde;
        if ((C.cr4 & 0x10) && (pde & 0x80)) p = (pde & 0xFFC00000u) | (l & 0x3FFFFF);
        else {
            pte = phys_rd((pde & ~0xFFFu) + (((l >> 12) & 0x3FF) << 2), 4);
            if (!(pte & 1)) return nullptr;
            p = (pte & ~0xFFFu) | (l & 0xFFF);
        }
        if (C.cpl == 3 && !(pde & pte & 4)) return nullptr;
        if (!(pte & 0x20) || !(pde & 0x20)) return nullptr;  // let step() set the accessed bits
        p &= a20mask;
    }
    if (is_vga(p) || !is_ram(p | 0xFFF, 1)) return nullptr;
    code_tag = l & ~0xFFFu; code_add = (uintptr_t)(RAM + (p & ~0xFFFu)) - code_tag;
    return RAM + p;
}

FBlk* f_get(u32 eip) {
    FBlk*& h = fhash[fh(eip)];
    FBlk* b = h;
    if (b && b->eip == eip && b->epoch == fepoch) return b;
    if (eip > fclim) return nullptr;
    u8* host = f_code(eip);
    if (!host) return nullptr;
    FPage& pg = fpages[(host - RAM) >> 12];
    if (pg.heat > 400) return nullptr;
    if (!b || b->eip != eip) for (b = pg.list; b && !(b->eip == eip && b->host == host); b = b->pnext) {}
    if (b) {
        if (b->host == host) {
            bool same = !memcmp(host, b->bytes, b->len);
            if (!same && b->vol) {
                same = true;
                for (u32 j = 0; j < b->len; j++) if (host[j] != b->bytes[j] && pg.vol[(b->phys + j) & 0xFFF] != 2) { same = false; break; }
            }
            if (same) { b->epoch = fepoch; h = b; return b; }
        }
        f_kill(b);
    }
    if (ftotal > FMAX) return nullptr;
    b = f_build(eip, host);
    if (b) h = b;
    return b;
}

bool f_check() {
    if (!f_enabled || !pm() || !def32 || smask != ~0u || pfq_len) return false;
    u32 base = C.s[DS].base; u64 lim = ~0ull;
    for (int s : {DS, SS, ES}) {
        if (C.s[s].base != base || slo[s]) return false;
        lim = std::min(lim, std::min(srspan[s], swspan[s]));
    }
    if (lim < 0x100000 || C.s[CS].limit < 0x100000) return false;
    fbase = base; flim = (u32)(lim - 16);
    u32 cl = C.s[CS].limit > 0x1000 ? C.s[CS].limit - 0x1000 : 0;
    if (fcbase != C.s[CS].base || fclim != cl) f_reset();
    fcbase = C.s[CS].base; fclim = cl;
    return true;
}

// Runs predecoded blocks. Returns false if the caller should interpret one instruction.
bool f_run(s64 n) {
    if (f_dirty) { f_dirty = false; f_ok = f_check(); }
    if (!f_ok) return false;
    if (ftotal > FMAX) f_reset();
    FBlk* b = f_get(ip);
    if (!b) return false;
    f_in(); fbail = false;
    s64 bud = n - done_n;
    f_disp(b->ops, fx, C.fl, bud);
    s64 used = (n - done_n) - fbud;
    done_n += used; icount += used; fst_ins += used;
    f_dirty = true;
    return !fbail;
}
