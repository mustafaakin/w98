// 486-class x86 interpreter for the DOS machine: real, protected and V86 modes with paging.
// Instructions are fetched from guest memory on every execution, so self-modifying code just works.
#include "dos.h"
#include "../cpu/internal.h"
#include <algorithm>
#include <csetjmp>
#include <initializer_list>
#include <cstdio>
#include <cstdlib>

namespace dos {
u32 cpu_ram_extra;

DCpu C;

namespace {

using x86::F_CF; using x86::F_PF; using x86::F_AF; using x86::F_ZF; using x86::F_SF;
using x86::F_TF; using x86::F_IF; using x86::F_DF; using x86::F_OF; using x86::F_AC; using x86::F_ID;
using x86::F_ARITH; using x86::szp; using x86::cond;
constexpr u32 IOPL = 0x3000, NT = 0x4000, RF = 0x10000, VM = 0x20000, VIF = 0x80000, VIP = 0x100000;
constexpr u32 CR0_PE = 1, CR0_MP = 2, CR0_EM = 4, CR0_TS = 8, CR0_WP = 0x10000, CR0_PG = 0x80000000u;

#define AI static inline __attribute__((always_inline))
#define NOINL __attribute__((noinline))
#define COLD __attribute__((noinline, cold))

template <int B> struct Tr;
template <> struct Tr<8> { using U = u8; using S = s8; };
template <> struct Tr<16> { using U = u16; using S = s16; };
template <> struct Tr<32> { using U = u32; using S = s32; };

static inline u32 getr8(DCpu* c, int i) { return i < 4 ? (c->r[i] & 0xFF) : ((c->r[i - 4] >> 8) & 0xFF); }
static inline void setr8(DCpu* c, int i, u32 v) {
    if (i < 4) c->r[i] = (c->r[i] & ~0xFFu) | (v & 0xFF);
    else c->r[i - 4] = (c->r[i - 4] & ~0xFF00u) | ((v & 0xFF) << 8);
}
template <int B> static inline u32 getr(DCpu* c, int i) {
    if constexpr (B == 8) return getr8(c, i);
    else if constexpr (B == 16) return c->r[i] & 0xFFFF;
    else return c->r[i];
}
template <int B> static inline void setr(DCpu* c, int i, u32 v) {
    if constexpr (B == 8) setr8(c, i, v);
    else if constexpr (B == 16) c->r[i] = (c->r[i] & 0xFFFF0000u) | (v & 0xFFFF);
    else c->r[i] = v;
}

static inline u32 getrv(DCpu* c, int i, int b) { return b == 32 ? c->r[i] : b == 16 ? getr<16>(c, i) : getr8(c, i); }
static inline void setrv(DCpu* c, int i, int b, u32 v) {
    if (b == 32) c->r[i] = v; else if (b == 16) setr<16>(c, i, v); else setr8(c, i, v);
}

template <int B> static constexpr u32 MASK = B == 32 ? 0xFFFFFFFFu : ((1u << B) - 1);
template <int B> static constexpr u32 SIGN = 1u << (B - 1);

template <int B> static inline u32 f_add(DCpu* p, u32 a, u32 b, u32 cin) {
    u64 full = (u64)a + b + cin;
    u32 r = (u32)full & MASK<B>;
    u32 f = szp(r, B) | ((a ^ b ^ r) & F_AF);
    if (full >> B) f |= F_CF;
    if ((a ^ r) & (b ^ r) & SIGN<B>) f |= F_OF;
    p->fl = (p->fl & ~F_ARITH) | f;
    return r;
}
template <int B> static inline u32 f_sub(DCpu* p, u32 a, u32 b, u32 cin) {
    u64 full = (u64)a - b - cin;
    u32 r = (u32)full & MASK<B>;
    u32 f = szp(r, B) | ((a ^ b ^ r) & F_AF);
    if ((u64)a < (u64)b + cin) f |= F_CF;
    if ((a ^ b) & (a ^ r) & SIGN<B>) f |= F_OF;
    p->fl = (p->fl & ~F_ARITH) | f;
    return r;
}
template <int B> static inline u32 f_log(DCpu* p, u32 r) {
    r &= MASK<B>;
    p->fl = (p->fl & ~F_ARITH) | szp(r, B);
    return r;
}
template <int B> static inline u32 alu(DCpu* p, int op, u32 a, u32 b) {
    switch (op) {
    case 0: return f_add<B>(p, a, b, 0);
    case 1: return f_log<B>(p, a | b);
    case 2: return f_add<B>(p, a, b, p->fl & 1);
    case 3: return f_sub<B>(p, a, b, p->fl & 1);
    case 4: return f_log<B>(p, a & b);
    case 6: return f_log<B>(p, a ^ b);
    default: return f_sub<B>(p, a, b, 0);
    }
}
template <int B> static inline u32 f_inc(DCpu* p, u32 a) {
    u32 cf = p->fl & 1;
    u32 r = f_add<B>(p, a, 1, 0);
    p->fl = (p->fl & ~1u) | cf;
    return r;
}
template <int B> static inline u32 f_dec(DCpu* p, u32 a) {
    u32 cf = p->fl & 1;
    u32 r = f_sub<B>(p, a, 1, 0);
    p->fl = (p->fl & ~1u) | cf;
    return r;
}
static inline void set_cf_of(DCpu* p, u32 cf, u32 of) {
    p->fl = (p->fl & ~(F_CF | F_OF)) | (cf ? F_CF : 0) | (of ? F_OF : 0);
}

template <int B> static u32 shift(DCpu* p, int op, u32 v, u32 cnt) {
    cnt &= 31;
    if (!cnt) return v;
    u32 r, cf, of;
    switch (op) {
    case 0: {  // rol
        u32 n = cnt % B;
        r = n ? ((v << n) | (v >> (B - n))) & MASK<B> : v;
        cf = r & 1;
        of = ((r >> (B - 1)) ^ cf) & 1;
        set_cf_of(p, cf, of);
        return r;
    }
    case 1: {  // ror
        u32 n = cnt % B;
        r = n ? ((v >> n) | (v << (B - n))) & MASK<B> : v;
        cf = (r >> (B - 1)) & 1;
        of = (cf ^ (r >> (B - 2))) & 1;
        set_cf_of(p, cf, of);
        return r;
    }
    case 2: {  // rcl
        u32 n = B == 32 ? cnt : cnt % (B + 1);
        u64 w = ((u64)(p->fl & 1) << B) | v;
        const u64 m = (1ull << (B + 1)) - 1;
        if (n) w = ((w << n) | (w >> (B + 1 - n))) & m;
        r = (u32)w & MASK<B>;
        cf = (w >> B) & 1;
        of = ((r >> (B - 1)) ^ cf) & 1;
        set_cf_of(p, cf, of);
        return r;
    }
    case 3: {  // rcr
        u32 n = B == 32 ? cnt : cnt % (B + 1);
        u32 c0 = p->fl & 1;
        of = ((v >> (B - 1)) ^ c0) & 1;
        u64 w = ((u64)c0 << B) | v;
        const u64 m = (1ull << (B + 1)) - 1;
        if (n) w = ((w >> n) | (w << (B + 1 - n))) & m;
        r = (u32)w & MASK<B>;
        cf = (w >> B) & 1;
        set_cf_of(p, cf, of);
        return r;
    }
    case 4: case 6: {  // shl
        u64 w = (u64)v << cnt;
        r = (u32)w & MASK<B>;
        cf = (w >> B) & 1;
        of = ((r >> (B - 1)) ^ cf) & 1;
        break;
    }
    case 5: {  // shr
        u64 w = (u64)v << 1 >> cnt;
        cf = w & 1;
        r = (u32)(w >> 1);
        of = (v >> (B - 1)) & 1;
        break;
    }
    default: {  // sar
        s64 s = (typename Tr<B>::S)v;
        s64 w = (s * 2) >> cnt;
        cf = w & 1;
        r = (u32)(w >> 1) & MASK<B>;
        of = 0;
        break;
    }
    }
    p->fl = (p->fl & ~F_ARITH) | szp(r, B) | cf | (of ? F_OF : 0);
    return r;
}

template <int B> static u32 shiftd(DCpu* p, bool left, u32 d, u32 s, u32 cnt) {
    cnt &= 31;
    if (!cnt) return d;
    u32 r, cf;
    if constexpr (B == 32) {
        if (left) {
            u64 w = ((u64)d << 32) | s;
            w <<= cnt;
            r = (u32)(w >> 32);
            cf = (d >> (32 - cnt)) & 1;
        } else {
            u64 w = ((u64)s << 32) | d;
            cf = (w >> (cnt - 1)) & 1;
            r = (u32)(w >> cnt);
        }
    } else {
        // Counts above 16 are architecturally undefined; Borland's runtime expects the source shifted on.
        if (left) {
            u64 w = ((u64)d << 32) | ((u64)s << 16);
            w <<= cnt;
            r = (u32)(w >> 32) & 0xFFFF;
            cf = (w >> 48) & 1;
        } else {
            u64 w = ((u64)s << 16) | d;
            cf = (w >> (cnt - 1)) & 1;
            r = (u32)(w >> cnt) & 0xFFFF;
        }
    }
    u32 of = ((r ^ d) >> (B - 1)) & 1;
    p->fl = (p->fl & ~F_ARITH) | szp(r, B) | cf | (of ? F_OF : 0);
    return r;
}



// ---------------- state ----------------
u32 a20mask = ~0u;
jmp_buf* jb;
struct Flt { u8 vec; u32 err; bool has; } flt;
bool stopreq, inhibit;
u64 icount;

// Derived execution state.
bool pmode, v86, def32;
u32 smask;
// Accessible window per segment: offsets [slo, slo+sspan). sspan may be 2^32.
u32 slo[6]; u64 srspan[6], swspan[6];

// ---------------- faults ----------------
[[noreturn]] COLD void fault(u8 vec, u32 err = 0, bool has = false) {
    flt = {vec, err, has};
    _longjmp(*jb, 1);
}
[[noreturn]] void gp(u32 e = 0) { fault(13, e, true); }
[[noreturn]] void np(u32 e) { fault(11, e, true); }
[[noreturn]] void ssf(u32 e = 0) { fault(12, e, true); }
[[noreturn]] void ts(u32 e) { fault(10, e, true); }
[[noreturn]] void ud() { fault(6); }

// ---------------- physical memory ----------------
AI bool is_vga(u32 a) { return a - 0xA0000u < 0x20000u; }
AI bool is_ram(u32 a, u32 n) { return (u64)a + n <= (u64)RAM_SIZE + cpu_ram_extra; }
u32 phys_rd(u32 a, int n) {
    a &= a20mask;
    if (is_vga(a)) return vga_rd(a, n);
    if (!is_ram(a, n)) return n == 4 ? ~0u : (1u << (n * 8)) - 1;
    return n == 1 ? m8(a) : n == 2 ? m16(a) : m32(a);
}
void phys_wr(u32 a, u32 v, int n) {
    a &= a20mask;
    if (is_vga(a)) { vga_wr(a, v, n); return; }
    if (!is_ram(a, n)) return;
    if (n == 1) s8w(a, v); else if (n == 2) s16w(a, v); else s32w(a, v);
}

// ---------------- paging ----------------
constexpr int TLBN = 1024;
struct TlbE { u32 tag; uintptr_t add; };  // host = add + lin
TlbE tlbr[TLBN], tlbw[TLBN];
u32 code_tag = 1; uintptr_t code_add;
// Optional prefetch queue: bytes already fetched ahead survive later writes until the next branch.
u32 pfq_len, pfq_lo, pfq_hi; u8 pfq[64]; extern u32 pfq_tag;
bool ext_access;  // host-initiated access: supervisor, never faults

u32 fepoch = 1;
s64 fbud; bool fbail;
bool f_codepage(u32 p);
bool f_written(u32 p, u32 n);
void tlb_flush() {
    fepoch++;
    for (int i = 0; i < TLBN; i++) { tlbr[i].tag = 1; tlbw[i].tag = 1; }
    code_tag = 1; pfq_tag = 1;
}
[[noreturn]] COLD void pf(u32 lin, u32 err) {
    if (ext_access) _longjmp(*jb, 2);
    C.cr2 = lin; fault(14, err, true);
}
// Translate a linear address. user: check U/S.
u32 translate(u32 lin, bool wr, bool user) {
    if (!(C.cr0 & CR0_PG)) return lin & a20mask;
    u32 err = (wr ? 2 : 0) | (user ? 4 : 0);
    u32 pa = (C.cr3 & ~0xFFFu) + ((lin >> 22) << 2);
    u32 pde = phys_rd(pa, 4);
    if (!(pde & 1)) pf(lin, err);
    u32 pte, ta = 0, phys;
    bool big = (C.cr4 & 0x10) && (pde & 0x80);
    if (big) { pte = pde; phys = (pde & 0xFFC00000u) | (lin & 0x3FFFFF); }
    else {
        ta = (pde & ~0xFFFu) + (((lin >> 12) & 0x3FF) << 2);
        pte = phys_rd(ta, 4);
        if (!(pte & 1)) pf(lin, err);
        phys = (pte & ~0xFFFu) | (lin & 0xFFF);
    }
    u32 perm = pde & pte;
    if (user && !(perm & 4)) pf(lin, err | 1);
    if (wr && !(perm & 2) && (user || ((C.cr0 & CR0_WP) && !ext_access))) pf(lin, err | 1);
    if (!(pde & 0x20) || (big && wr && !(pde & 0x40))) phys_wr(pa, pde | 0x20 | (big && wr ? 0x40 : 0), 4);
    if (!big && (!(pte & 0x20) || (wr && !(pte & 0x40)))) phys_wr(ta, pte | 0x20 | (wr ? 0x40 : 0), 4);
    return phys & a20mask;
}
bool sys_access;  // implicit supervisor access (descriptor tables, TSS)
AI bool user_acc() { return C.cpl == 3 && !sys_access && !ext_access; }

NOINL u32 slow_rd(u32 lin, int n) {
    if ((lin & 0xFFF) + n > 0x1000) {
        u32 v = 0;
        for (int i = 0; i < n; i++) v |= slow_rd(lin + i, 1) << (8 * i);
        return v;
    }
    u32 p = translate(lin, false, user_acc());
    if (!is_vga(p) && is_ram(p, n)) {
        if (!sys_access && !ext_access) {
            TlbE& e = tlbr[(lin >> 12) & (TLBN - 1)];
            e.tag = lin & ~0xFFFu; e.add = (uintptr_t)(RAM + (p & ~0xFFFu)) - e.tag;
        }
        u32 v = 0; memcpy(&v, RAM + p, n); return v;
    }
    return phys_rd(p, n);
}
NOINL void slow_wr(u32 lin, u32 v, int n) {
    if ((lin & 0xFFF) + n > 0x1000) {
        translate(lin, true, user_acc()); translate(lin + n - 1, true, user_acc());
        for (int i = 0; i < n; i++) slow_wr(lin + i, (v >> (8 * i)) & 0xFF, 1);
        return;
    }
    u32 p = translate(lin, true, user_acc());
    if (!is_vga(p) && is_ram(p, n)) {
        if (f_codepage(p) && f_written(p, n)) {}
        else if (!sys_access && !ext_access) {
            TlbE& e = tlbw[(lin >> 12) & (TLBN - 1)];
            e.tag = lin & ~0xFFFu; e.add = (uintptr_t)(RAM + (p & ~0xFFFu)) - e.tag;
        }
        memcpy(RAM + p, &v, n); return;
    }
    phys_wr(p, v, n);
}
template <class T> AI u32 lrd(u32 lin) {
    TlbE& e = tlbr[(lin >> 12) & (TLBN - 1)];
    if (__builtin_expect(e.tag == (lin & ~0xFFFu) && (sizeof(T) == 1 || (lin & 0xFFF) <= 0x1000 - sizeof(T)), 1)) {
        T v; memcpy(&v, (void*)(e.add + lin), sizeof v); return v;
    }
    return slow_rd(lin, sizeof(T));
}
template <class T> AI void lwr(u32 lin, u32 val) {
    TlbE& e = tlbw[(lin >> 12) & (TLBN - 1)];
    if (__builtin_expect(e.tag == (lin & ~0xFFFu) && (sizeof(T) == 1 || (lin & 0xFFF) <= 0x1000 - sizeof(T)), 1)) {
        T v = (T)val; memcpy((void*)(e.add + lin), &v, sizeof v); return;
    }
    slow_wr(lin, val, sizeof(T));
}
AI u32 lrdv(u32 a, int b) { return b == 32 ? lrd<u32>(a) : b == 16 ? lrd<u16>(a) : lrd<u8>(a); }
AI void lwrv(u32 a, int b, u32 v) { if (b == 32) lwr<u32>(a, v); else if (b == 16) lwr<u16>(a, v); else lwr<u8>(a, v); }
// Ensure a range is accessible before side effects.
void probe(u32 lin, u32 n, bool wr) {
    if (!(C.cr0 & CR0_PG) || !n) return;
    translate(lin, wr, user_acc());
    translate(lin + n - 1, wr, user_acc());
}
// Host pointer for a run of plain RAM, or null.
u8* hostp(u32 lin, u32 n, bool wr) {
    if ((lin & 0xFFF) + n > 0x1000) return nullptr;
    TlbE& e = (wr ? tlbw : tlbr)[(lin >> 12) & (TLBN - 1)];
    return e.tag == (lin & ~0xFFFu) ? (u8*)(e.add + lin) : nullptr;
}

u32 srd(u32 a, int n = 4) { bool o = sys_access; sys_access = true; u32 v = slow_rd(a, n); sys_access = o; return v; }
void swr(u32 a, u32 v, int n = 4) { bool o = sys_access; sys_access = true; slow_wr(a, v, n); sys_access = o; }

// ---------------- descriptors ----------------
struct Desc {
    u32 lo, hi;
    u32 base() const { return (lo >> 16) | ((hi & 0xFF) << 16) | (hi & 0xFF000000u); }
    u32 limit() const { u32 l = (lo & 0xFFFF) | (hi & 0xF0000); return (hi & 0x800000) ? (l << 12) | 0xFFF : l; }
    int type() const { return (hi >> 8) & 0x1F; }
    int dpl() const { return (hi >> 13) & 3; }
    bool p() const { return hi & 0x8000; }
    bool seg() const { return hi & 0x1000; }
    bool code() const { return (hi & 0x1800) == 0x1800; }
    bool big() const { return hi & 0x400000; }
    u16 attr() const { return ((hi >> 8) & 0xFF) | ((hi >> 12) & 0xF00); }
    u16 gsel() const { return lo >> 16; }
    u32 goff() const { return (lo & 0xFFFF) | (hi & 0xFFFF0000u); }
};
bool desc_addr(u16 sel, u32& a) {
    u32 i = sel & 0xFFF8;
    if (sel & 4) { if (!(C.ldt & ~3) || i + 7 > C.ldtl) return false; a = C.ldtb + i; }
    else { if (i + 7 > C.gdtl) return false; a = C.gdt + i; }
    return true;
}
bool get_desc(u16 sel, Desc& d) {
    u32 a; if (!desc_addr(sel, a)) return false;
    d.lo = srd(a); d.hi = srd(a + 4); return true;
}
Desc need_desc(u16 sel, u32 ext = 0) { Desc d; if (!get_desc(sel, d)) gp((sel & 0xFFFC) | ext); return d; }

void cache_seg(int i) {
    DSeg& s = C.s[i];
    u32 lo = 0; u64 span = (u64)s.limit + 1; bool ok = true, w = true;
    if (pmode && !v86) {
        int t = s.attr & 0x1F;
        if (!s.attr && (s.sel & ~3)) {}  // filled in by the host without attributes
        else if (!(s.attr & 0x80)) ok = false;
        else if (t & 8) { if (!(t & 2)) ok = false; w = false; }
        else {
            if (!(t & 2)) w = false;
            if (t & 4) {  // expand down
                u64 top = s.big ? 0x100000000ull : 0x10000;
                if (s.limit + 1ull >= top) ok = false; else { lo = s.limit + 1; span = top - lo; }
            }
        }
    }
    slo[i] = lo; srspan[i] = ok ? span : 0; swspan[i] = ok && w ? span : 0;
}

// ---------------- modes and segments ----------------
void set_cpl(int n) { if ((n == 3) != (C.cpl == 3)) tlb_flush(); C.cpl = n; }
void mode_sync() {
    pmode = C.cr0 & CR0_PE; v86 = pmode && (C.fl & VM);
    def32 = C.s[CS].big;
    smask = C.s[SS].big ? ~0u : 0xFFFFu;
    for (int i = 0; i < 6; i++) cache_seg(i);
}
AI int iopl() { return (C.fl >> 12) & 3; }
AI bool pm() { return pmode && !v86; }

void real_seg(int i, u16 sel) {
    DSeg& s = C.s[i];
    s.sel = sel; s.base = (u32)sel << 4;
    if (v86) { s.limit = 0xFFFF; s.attr = 0xF3; s.big = false; }
    else if (i == CS) { s.attr = 0x9B; }
    cache_seg(i);
    if (i == CS) def32 = s.big;
    if (i == SS) smask = s.big ? ~0u : 0xFFFFu;
}
void put_seg(int i, u16 sel, const Desc& d) {
    DSeg& s = C.s[i];
    s.sel = sel; s.base = d.base(); s.limit = d.limit(); s.attr = d.attr(); s.big = d.big();
    if (d.seg() && !(d.hi & 0x100)) { u32 a; if (desc_addr(sel, a)) swr(a + 5, ((d.hi >> 8) & 0xFF) | 1, 1); s.attr |= 1; }
    cache_seg(i);
    if (i == CS) def32 = s.big;
    if (i == SS) smask = s.big ? ~0u : 0xFFFFu;
}
void null_seg(int i) { DSeg& s = C.s[i]; s.sel = 0; s.base = 0; s.limit = 0; s.attr = 0; s.big = false; cache_seg(i); }

void load_seg(int i, u16 sel) {
    if (!pm()) { real_seg(i, sel); return; }
    if (!(sel & ~3)) { if (i == SS) gp(0); null_seg(i); C.s[i].sel = sel; return; }
    u32 e = sel & 0xFFFC;
    Desc d = need_desc(sel);
    int t = d.type();
    if (i == SS) {
        if ((sel & 3) != C.cpl || (t & 0x1A) != 0x12 || d.dpl() != C.cpl) gp(e);
        if (!d.p()) ssf(e);
    } else {
        if (!(t & 0x10) || (t & 0x0A) == 0x08) gp(e);
        if ((t & 0x0C) != 0x0C && ((sel & 3) > d.dpl() || C.cpl > d.dpl())) gp(e);
        if (!d.p()) np(e);
    }
    put_seg(i, sel, d);
}

[[noreturn]] COLD void segf(int i) { if (i == SS) ssf(0); gp(0); }
AI u32 linr(int i, u32 o, u32 n) {
    if (__builtin_expect((u64)(u32)(o - slo[i]) + n > srspan[i], 0)) segf(i);
    return C.s[i].base + o;
}
AI u32 linw(int i, u32 o, u32 n) {
    if (__builtin_expect((u64)(u32)(o - slo[i]) + n > swspan[i], 0)) segf(i);
    return C.s[i].base + o;
}

// ---------------- execution state ----------------
u32 ip, ip0;
bool o32, a32;
int ovr; u8 rep;
u8 modrm; int mod, reg, rm, eseg;
u32 off;
int cost;
u32* const R = C.r;

// ---------------- stack ----------------
AI u32 sp() { return R[ESP] & smask; }
AI void setsp(u32 v) { R[ESP] = (R[ESP] & ~smask) | (v & smask); }
AI void pushn(u32 v, int n) { u32 s = (sp() - n) & smask; lwrv(linw(SS, s, n), n * 8, v); setsp(s); }
AI u32 peekn(u32 k, int n) { return lrdv(linr(SS, (sp() + k) & smask, n), n * 8); }
AI u32 popn(int n) { u32 v = peekn(0, n); setsp(sp() + n); return v; }
AI void push(u32 v) { pushn(v, o32 ? 4 : 2); }
AI u32 pop() { return popn(o32 ? 4 : 2); }
AI u32 peek(u32 k) { return peekn(k, o32 ? 4 : 2); }
void probe_push(u32 bytes) { if (C.cr0 & CR0_PG) probe(linw(SS, (sp() - bytes) & smask, bytes > 0 ? 1 : 1), 1, true), probe(linw(SS, (sp() - 1) & smask, 1), 1, true); }

// ---------------- task switching ----------------
u8 tr_type = 0xB;

void check_cs_target(u16 sel, const Desc& d, u32 ext, bool task) {
    u32 e = (sel & 0xFFFC) | ext;
    if (!d.code()) { if (task) ts(e); gp(e); }
}

void task_switch(u16 sel, int how, bool haserr = false, u32 err = 0) {
    // how: 0 jmp, 1 call, 2 int, 3 iret
    u32 e = sel & 0xFFFC;
    Desc d;
    if ((sel & 4) || !get_desc(sel, d)) { if (how == 3) ts(e); gp(e); }
    int t = d.type();
    bool is32 = t & 8;
    if (how == 3 ? (t != 3 && t != 0xB) : (t != 1 && t != 9)) { if (how == 3) ts(e); gp(e); }
    if (!d.p()) np(e);
    if (d.limit() < (is32 ? 0x67u : 0x2Bu)) ts(e);
    u32 nb = d.base(), ob = C.trb;
    bool o32t = tr_type & 8;
    // Save outgoing state.
    u32 ofl = C.fl;
    if (how == 3) ofl &= ~NT;
    if (C.tr & ~3) {
        if (o32t) {
            swr(ob + 0x20, ip); swr(ob + 0x24, ofl);
            for (int i = 0; i < 8; i++) swr(ob + 0x28 + 4 * i, R[i]);
            for (int i = 0; i < 6; i++) swr(ob + 0x48 + 4 * i, C.s[i].sel, 2);
        } else {
            swr(ob + 0x0E, ip, 2); swr(ob + 0x10, ofl, 2);
            for (int i = 0; i < 8; i++) swr(ob + 0x12 + 2 * i, R[i], 2);
            for (int i = 0; i < 4; i++) swr(ob + 0x22 + 2 * i, C.s[i].sel, 2);
        }
        if (how == 0 || how == 3) { u32 a; if (desc_addr(C.tr, a)) swr(a + 5, srd(a + 5, 1) & ~2u, 1); }
    }
    u32 nip, nfl, nr[8], ncr3 = C.cr3; u16 ns[6] = {}, nldt;
    if (is32) {
        ncr3 = srd(nb + 0x1C); nip = srd(nb + 0x20); nfl = srd(nb + 0x24);
        for (int i = 0; i < 8; i++) nr[i] = srd(nb + 0x28 + 4 * i);
        for (int i = 0; i < 6; i++) ns[i] = srd(nb + 0x48 + 4 * i, 2);
        nldt = srd(nb + 0x60, 2);
    } else {
        nip = srd(nb + 0x0E, 2); nfl = srd(nb + 0x10, 2);
        for (int i = 0; i < 8; i++) nr[i] = (R[i] & 0xFFFF0000u) | srd(nb + 0x12 + 2 * i, 2);
        for (int i = 0; i < 4; i++) ns[i] = srd(nb + 0x22 + 2 * i, 2);
        nldt = srd(nb + 0x2A, 2);
    }
    if (how == 1 || how == 2) { swr(nb, C.tr, 2); nfl |= NT; }
    u32 a; desc_addr(sel, a); swr(a + 5, ((d.hi >> 8) & 0xFF) | 2, 1);
    C.tr = sel; C.trb = nb; C.trl = d.limit(); tr_type = t | 2;
    C.cr0 |= CR0_TS;
    if (C.cr0 & CR0_PG) { C.cr3 = ncr3; tlb_flush(); }
    memcpy(R, nr, 32); C.fl = nfl | 2; ip = nip; ip0 = nip;
    C.ldt = nldt; C.ldtb = C.ldtl = 0;
    if (nldt & ~3) {
        Desc l; if ((nldt & 4) || !get_desc(nldt, l) || l.type() != 2 || !l.p()) ts(nldt & 0xFFFC);
        C.ldtb = l.base(); C.ldtl = l.limit();
    }
    if (C.fl & VM) {
        set_cpl(3); v86 = true;
        for (int i = 0; i < 6; i++) real_seg(i, ns[i]);
        mode_sync();
    } else {
        v86 = false;
        set_cpl(ns[CS] & 3);
        for (int i = 0; i < 6; i++) null_seg(i);
        mode_sync();
        Desc x;
        if (!(ns[CS] & ~3) || !get_desc(ns[CS], x)) ts(ns[CS] & 0xFFFC);
        check_cs_target(ns[CS], x, 0, true);
        if (!x.p()) np(ns[CS] & 0xFFFC);
        put_seg(CS, ns[CS], x);
        for (int i = 0; i < 6; i++) if (i != CS) {
            if (i != SS && !(ns[i] & ~3)) { C.s[i].sel = ns[i]; continue; }
            if (!(ns[i] & ~3) || !get_desc(ns[i], x)) ts(ns[i] & 0xFFFC);
            load_seg(i, ns[i]);
        }
    }
    if (haserr) pushn(err, is32 ? 4 : 2);
}

// ---------------- far transfers ----------------
void tss_stack(int lvl, u16& ss, u32& esp) {
    if (tr_type & 8) {
        u32 o = 4 + 8 * lvl; if (o + 5 > C.trl) ts(C.tr & 0xFFFC);
        esp = srd(C.trb + o); ss = srd(C.trb + o + 4, 2);
    } else {
        u32 o = 2 + 4 * lvl; if (o + 3 > C.trl) ts(C.tr & 0xFFFC);
        esp = srd(C.trb + o, 2); ss = srd(C.trb + o + 2, 2);
    }
}
Desc inner_ss(u16 ss, int lvl, u32 ext) {
    u32 e = (ss & 0xFFFC) | ext; Desc d;
    if (!(ss & ~3) || (ss & 3) != lvl || !get_desc(ss, d) || d.dpl() != lvl || (d.type() & 0x1A) != 0x12) ts(e);
    if (!d.p()) ssf(e);
    return d;
}
void switch_stack(u16 ss, const Desc& d, u32 esp, int lvl) {
    if (C.cr0 & CR0_PG) {  // fault before anything changes
        u32 e = d.big() ? esp : esp & 0xFFFF;
        translate(d.base() + e - 1, true, lvl == 3); translate(d.base() + e - 48, true, lvl == 3);
    }
    set_cpl(lvl); put_seg(SS, ss, d);
    if (d.big()) R[ESP] = esp; else setsp(esp);
}
void set_cs(u16 sel, const Desc& d, u32 t) {
    if (t > d.limit()) gp(0);
    put_seg(CS, (sel & ~3) | C.cpl, d); ip = t; pfq_lo = pfq_hi = 0;
}
void drop_segs() {
    for (int i : {ES, DS, FS, GS}) {
        DSeg& s = C.s[i];
        if ((s.attr & 0x80) && (s.attr & 0x0C) != 0x0C && ((s.attr >> 5) & 3) < C.cpl) null_seg(i);
    }
}
void real_far(u16 sel, u32 t) { real_seg(CS, sel); ip = t; pfq_lo = pfq_hi = 0; }

void far_xfer(u16 sel, u32 t, bool call) {
    int n = o32 ? 4 : 2;
    if (!pm()) {
        if (t > C.s[CS].limit) gp(0);
        if (call) { pushn(C.s[CS].sel, n); pushn(ip, n); }
        real_far(sel, t); return;
    }
    u32 e = sel & 0xFFFC;
    if (!e) gp(0);
    Desc d = need_desc(sel);
    int ty = d.type(), rpl = sel & 3;
    if (ty & 0x10) {
        if (!(ty & 8)) gp(e);
        if (ty & 4) { if (d.dpl() > C.cpl) gp(e); }
        else if (rpl > C.cpl || d.dpl() != C.cpl) gp(e);
        if (!d.p()) np(e);
        if (t > d.limit()) gp(0);
        if (call) { probe_push(2 * n); pushn(C.s[CS].sel, n); pushn(ip, n); }
        set_cs(sel, d, t); return;
    }
    switch (ty) {
    case 4: case 0xC: {
        if (d.dpl() < C.cpl || d.dpl() < rpl) gp(e);
        if (!d.p()) np(e);
        int gn = ty == 0xC ? 4 : 2;
        u16 cs = d.gsel(); u32 ce = cs & 0xFFFC, to = gn == 4 ? d.goff() : d.lo & 0xFFFF;
        if (!ce) gp(0);
        Desc c = need_desc(cs);
        if (!c.code() || c.dpl() > C.cpl) gp(ce);
        bool conf = c.type() & 4;
        if (!call && !conf && c.dpl() != C.cpl) gp(ce);
        if (!c.p()) np(ce);
        if (!call) { set_cs(cs, c, to); return; }
        if (!conf && c.dpl() < C.cpl) {
            u16 nss; u32 nsp; tss_stack(c.dpl(), nss, nsp);
            Desc sd = inner_ss(nss, c.dpl(), 0);
            int cnt = d.hi & 0x1F; u32 args[32];
            for (int i = 0; i < cnt; i++) args[i] = peekn(i * gn, gn);
            if (to > c.limit()) gp(0);
            u16 oss = C.s[SS].sel; u32 osp = R[ESP];
            switch_stack(nss, sd, nsp, c.dpl());
            pushn(oss, gn); pushn(osp, gn);
            for (int i = cnt - 1; i >= 0; i--) pushn(args[i], gn);
        } else probe_push(2 * gn);
        pushn(C.s[CS].sel, gn); pushn(ip, gn);
        set_cs(cs, c, to); return;
    }
    case 5: {
        if (d.dpl() < C.cpl || d.dpl() < rpl) gp(e);
        if (!d.p()) np(e);
        task_switch(d.gsel(), call ? 1 : 0); return;
    }
    case 1: case 9:
        if (d.dpl() < C.cpl || d.dpl() < rpl) gp(e);
        task_switch(sel, call ? 1 : 0); return;
    }
    gp(e);
}

void set_flags(u32 v, bool full) {
    u32 m = F_ARITH | F_TF | F_DF | F_IF | IOPL | NT | F_AC | F_ID;
    if (!full) m &= 0xFFFF;
    if (v86) { if (iopl() < 3) m &= ~F_IF; m &= ~IOPL; }
    else if (pmode) {
        if (C.cpl > iopl()) m &= ~F_IF;
        if (C.cpl) m &= ~IOPL;
    }
    bool was = C.fl & F_IF;
    C.fl = (C.fl & ~m) | (v & m) | 2;
    if (!was && (C.fl & F_IF)) stopreq = true;
}

// ---------------- interrupts ----------------
enum { I_SOFT, I_HW, I_EXC };
void interrupt(u8 vec, int kind, u32 ret, bool haserr = false, u32 err = 0) {
    C.halted = false;
    if (cpu_int_hook && pmode) {  // DPMI host
        u32 o = ip; ip = ret; C.eip = ret;
        if (cpu_int_hook(vec, kind, err, haserr)) { ip = C.eip; mode_sync(); code_tag = 1; pfq_lo = pfq_hi = 0; return; }
        ip = o;
    }
    if (!pmode) {
        u32 a = vec * 4;
        if (a + 3 > C.idtl) gp(a + 2);
        u32 v = lrd<u32>(C.idt + a);
        pushn(C.fl, 2); pushn(C.s[CS].sel, 2); pushn(ret, 2);
        C.fl &= ~(F_IF | F_TF | F_AC | RF);
        real_far(v >> 16, v & 0xFFFF);
        return;
    }
    u32 ext = kind != I_SOFT, ie = vec * 8 + 2 + ext;
    if (vec * 8u + 7 > C.idtl) gp(ie);
    Desc g{srd(C.idt + vec * 8), srd(C.idt + vec * 8 + 4)};
    int ty = g.type();
    if (ty != 5 && ty != 6 && ty != 7 && ty != 0xE && ty != 0xF) gp(ie);
    if (kind == I_SOFT && g.dpl() < C.cpl) gp(ie);
    if (!g.p()) np(ie);
    if (ty == 5) { ip = ret; task_switch(g.gsel(), 2, haserr, err); return; }
    int n = ty & 8 ? 4 : 2;
    u16 cs = g.gsel(); u32 ce = (cs & 0xFFFC) | ext, to = n == 4 ? g.goff() : g.lo & 0xFFFF;
    if (!(cs & ~3)) gp(ext);
    Desc c = need_desc(cs, ext);
    if (!c.code() || c.dpl() > C.cpl) gp(ce);
    if (!c.p()) np(ce);
    bool inner = !(c.type() & 4) && c.dpl() < C.cpl;
    if (v86 && !inner) gp(ce);
    if (to > c.limit()) gp(0);
    u32 ofl = C.fl; u16 ocs = C.s[CS].sel, oss = C.s[SS].sel; u32 osp = R[ESP];
    if (inner) {
        u16 nss; u32 nsp; tss_stack(c.dpl(), nss, nsp);
        Desc sd = inner_ss(nss, c.dpl(), ext);
        bool was86 = v86;
        v86 = false;
        switch_stack(nss, sd, nsp, c.dpl());
        if (was86) {
            pushn(C.s[GS].sel, n); pushn(C.s[FS].sel, n); pushn(C.s[DS].sel, n); pushn(C.s[ES].sel, n);
            for (int i : {ES, DS, FS, GS}) null_seg(i);
        }
        pushn(oss, n); pushn(osp, n);
    } else probe_push(4 * n);
    pushn(ofl, n); pushn(ocs, n); pushn(ret, n);
    if (haserr) pushn(err, n);
    C.fl &= ~(F_TF | NT | RF | VM);
    if (!(ty & 1)) C.fl &= ~F_IF;
    set_cs(cs, c, to);
}

void far_ret(u32 adj, bool iret) {
    int n = o32 ? 4 : 2;
    if (pm() && iret && (C.fl & NT)) { task_switch(srd(C.trb, 2), 3); return; }
    if (!pm()) {
        u32 t = peekn(0, n), s = peekn(n, n), f = iret ? peekn(2 * n, n) : 0;
        if (t > C.s[CS].limit) gp(0);
        setsp(sp() + (iret ? 3 : 2) * n + adj);
        if (iret) set_flags(f, o32);
        real_far(s, t); return;
    }
    u32 t = peekn(0, n); u16 s = peekn(n, n); u32 f = iret ? peekn(2 * n, n) : 0;
    u32 k = (iret ? 3 : 2) * n;
    if (iret && o32 && (f & VM) && C.cpl == 0) {
        u32 nsp = peekn(12, 4); u16 sg[5];
        for (int i = 0; i < 5; i++) sg[i] = peekn(16 + 4 * i, 4);
        C.fl = (f & 0x3F7FD7) | 2;
        set_cpl(3); v86 = true;
        real_seg(CS, s); real_seg(SS, sg[0]); real_seg(ES, sg[1]); real_seg(DS, sg[2]); real_seg(FS, sg[3]); real_seg(GS, sg[4]);
        R[ESP] = nsp; ip = t & 0xFFFF;
        mode_sync();
        if (C.fl & F_IF) stopreq = true;
        return;
    }
    u32 e = s & 0xFFFC;
    if (!e) gp(0);
    Desc d = need_desc(s);
    int rpl = s & 3;
    if (!d.code() || rpl < C.cpl) gp(e);
    if (d.type() & 4) { if (d.dpl() > rpl) gp(e); } else if (d.dpl() != rpl) gp(e);
    if (!d.p()) np(e);
    if (t > d.limit()) gp(0);
    if (rpl == C.cpl) {
        setsp(sp() + k + adj);
        if (iret) set_flags(f, o32);
        set_cs(s, d, t); return;
    }
    u32 nsp = peekn(k + adj, n); u16 nss = peekn(k + adj + n, n);
    u32 se = nss & 0xFFFC;
    if (!se || (nss & 3) != rpl) gp(se);
    Desc sd = need_desc(nss);
    if ((sd.type() & 0x1A) != 0x12 || sd.dpl() != rpl) gp(se);
    if (!sd.p()) ssf(se);
    if (iret) set_flags(f, o32);
    switch_stack(nss, sd, nsp, rpl);
    setsp(sp() + adj);
    set_cs(s, d, t);
    drop_segs();
}

void io_check(u32 port, int n) {
    if (!pmode || (!v86 && C.cpl <= iopl())) return;
    if (!(tr_type & 8) || C.trl < 0x67) gp(0);
    u32 o = srd(C.trb + 0x66, 2) + port / 8;
    if (o + 1 > C.trl) gp(0);
    if ((srd(C.trb + o, 2) >> (port & 7)) & ((1u << n) - 1)) gp(0);
}

void set_cr0(u32 v) {
    v |= 0x10;
    if ((v & CR0_PG) && !(v & CR0_PE)) gp(0);
    u32 old = C.cr0;
    C.cr0 = v;
    if ((old ^ v) & (CR0_PG | CR0_WP)) tlb_flush();
    if ((old ^ v) & CR0_PE) {
        if (!(v & CR0_PE)) { set_cpl(0); C.fl &= ~VM; }
        mode_sync();
    }
}

// ---------------- fetch ----------------
u32 pfq_tag = 1; const u8* pfq_page;
AI u8 pfq_rd(u32 a, bool& ok) {
    if ((a & ~0xFFFu) == pfq_tag) return pfq_page[a & 0xFFF];
    if (C.cr0 & CR0_PG) {
        u32 pde = phys_rd((C.cr3 & ~0xFFFu) + ((a >> 22) << 2), 4);
        if (!(pde & 1)) { ok = false; return 0; }
        if (!(pde & 0x80) && !(phys_rd((pde & ~0xFFFu) + (((a >> 12) & 0x3FF) << 2), 4) & 1)) { ok = false; return 0; }
    }
    u32 p = translate(a, false, C.cpl == 3);
    if (is_vga(p) || !is_ram(p | 0xFFF, 1)) return slow_rd(a, 1);
    pfq_tag = a & ~0xFFFu; pfq_page = RAM + (p & ~0xFFFu);
    return pfq_page[a & 0xFFF];
}
NOINL void pfq_fill(u32 l) {
    if (l < pfq_lo || l > pfq_hi) pfq_lo = pfq_hi = l;
    pfq_lo = l;
    u32 end = (l + pfq_len + 3) & ~3u;
    bool ok = true;
    while (pfq_hi < end) { u8 b = pfq_rd(pfq_hi, ok); if (!ok) break; pfq[pfq_hi++ & 63] = b; }
}
u32 pfq_fetch(int n) {
    u32 l = C.s[CS].base + ip, v = 0;
    if (l < pfq_lo || l > pfq_hi) pfq_lo = pfq_hi = l;
    while (pfq_hi < l + n) { pfq[pfq_hi & 63] = slow_rd(pfq_hi, 1); pfq_hi++; }
    for (int i = 0; i < n; i++) v |= u32(pfq[(l + i) & 63]) << (8 * i);
    ip += n; return v;
}
NOINL u32 fetch_slow(int n) {
    if (pfq_len) return pfq_fetch(n);
    u32 v = 0;
    for (int i = 0; i < n; i++) {
        u32 l = C.s[CS].base + ip + i;
        if ((l & 0xFFF) == 0 || i == 0) {
            u32 p = translate(l, false, C.cpl == 3);
            if (!is_vga(p) && is_ram(p | 0xFFF, 1)) { code_tag = l & ~0xFFFu; code_add = (uintptr_t)(RAM + (p & ~0xFFFu)) - code_tag; }
        }
        v |= slow_rd(l, 1) << (8 * i);
    }
    ip += n; return v;
}
template <class T> AI u32 fetch() {
    u32 l = C.s[CS].base + ip;
    if (__builtin_expect((l & ~0xFFFu) == code_tag && (sizeof(T) == 1 || (l & 0xFFF) <= 0x1000 - sizeof(T)), 1)) {
        T v; memcpy(&v, (void*)(code_add + l), sizeof v); ip += sizeof v; return v;
    }
    return fetch_slow(sizeof(T));
}
AI u8 f8() { return fetch<u8>(); }
AI u32 f16() { return fetch<u16>(); }
AI u32 f32() { return fetch<u32>(); }
AI u32 fv() { return o32 ? f32() : f16(); }
AI int vb() { return o32 ? 32 : 16; }
AI u32 amask() { return a32 ? ~0u : 0xFFFFu; }
AI u8 peek8() { u8 v = f8(); ip--; return v; }

// ---------------- operands ----------------
DCpu* const c = &C;
template <int B> using UT = typename Tr<B>::U;

AI void mrm() {
    modrm = f8();
    mod = modrm >> 6; reg = (modrm >> 3) & 7; rm = modrm & 7;
    if (mod == 3) return;
    u32 a; int ds = DS;
    if (!a32) {
        switch (rm) {
        case 0: a = R[EBX] + R[ESI]; break;
        case 1: a = R[EBX] + R[EDI]; break;
        case 2: a = R[EBP] + R[ESI]; ds = SS; break;
        case 3: a = R[EBP] + R[EDI]; ds = SS; break;
        case 4: a = R[ESI]; break;
        case 5: a = R[EDI]; break;
        case 6: if (mod == 0) a = f16(); else { a = R[EBP]; ds = SS; } break;
        default: a = R[EBX]; break;
        }
        if (mod == 1) a += (s8)f8();
        else if (mod == 2) a += f16();
        a &= 0xFFFF;
    } else {
        int b = rm;
        if (rm == 4) {
            u8 sib = f8();
            int idx = (sib >> 3) & 7; b = sib & 7;
            a = idx == 4 ? 0 : R[idx] << (sib >> 6);
        } else a = 0;
        if (b == 5 && mod == 0) a += f32();
        else { a += R[b]; if (b == ESP || b == EBP) ds = SS; }
        if (mod == 1) a += (s8)f8();
        else if (mod == 2) a += f32();
    }
    off = a;
    eseg = ovr >= 0 ? ovr : ds;
}
AI u32 MR(u32 n) { return linr(eseg, off, n); }
AI u32 MW(u32 n) { return linw(eseg, off, n); }
template <int B> AI u32 getE() { return mod == 3 ? getr<B>(c, rm) : lrd<UT<B>>(MR(B / 8)); }
template <int B> AI void setE(u32 v) { if (mod == 3) setr<B>(c, rm, v); else lwr<UT<B>>(MW(B / 8), v); }
template <int B> AI u32 getG() { return getr<B>(c, reg); }
template <int B> AI void setG(u32 v) { setr<B>(c, reg, v); }
template <int B> AI u32 imm() { return fetch<UT<B>>(); }
u32 getEv(int b) { return mod == 3 ? getrv(c, rm, b) : lrdv(MR(b / 8), b); }
void setEv(int b, u32 v) { if (mod == 3) setrv(c, rm, b, v); else lwrv(MW(b / 8), b, v); }

AI void jump(u32 t) {
    if (!o32) t &= 0xFFFF;
    if (__builtin_expect(t > C.s[CS].limit, 0)) gp(0);
    ip = t; pfq_lo = pfq_hi = 0;
}
    // ---- groups ----
    template <int B> static void alu_rm(int op, int form) {
        mrm();
        if (form == 0) { u32 v = alu<B>(c, op, getE<B>(), getG<B>()); if (op != 7) setE<B>(v); }
        else { u32 v = alu<B>(c, op, getG<B>(), getE<B>()); if (op != 7) setG<B>(v); }
    }
    template <int B> static void alu_acc(int op) { u32 v = alu<B>(c, op, getr<B>(c, 0), imm<B>()); if (op != 7) setr<B>(c, 0, v); }
    template <int B> static void grp1(bool sx) {
        mrm();
        u32 i = sx ? ((u32)(s32)(s8)f8() & MASK<B>) : imm<B>();
        u32 v = alu<B>(c, reg, getE<B>(), i);
        if (reg != 7) setE<B>(v);
    }
    template <int B> static void grp2(int kind) {
        mrm();
        u32 cnt = kind == 0 ? f8() : kind == 1 ? 1 : (R[ECX] & 0xFF);
        u32 v = getE<B>();
        if (cnt & 31) setE<B>(shift<B>(c, reg, v, cnt));
    }
    template <int B> static void grp3() {
        using S = typename Tr<B>::S;
        mrm();
        switch (reg) {
        case 0: case 1: { u32 i = imm<B>(); f_log<B>(c, getE<B>() & i); break; }
        case 2: setE<B>(~getE<B>()); break;
        case 3: setE<B>(f_sub<B>(c, 0, getE<B>(), 0)); break;
        case 4: {
            u64 v = (u64)getr<B>(c, EAX) * getE<B>();
            u32 lo = (u32)v & MASK<B>, hi = (u32)(v >> B) & MASK<B>;
            if (B == 8) setr<16>(c, EAX, (u32)v); else { setr<B>(c, EAX, lo); setr<B>(c, EDX, hi); }
            C.fl = (C.fl & ~F_ARITH) | szp(lo, B) | (hi ? (F_CF | F_OF) : 0);
            break;
        }
        case 5: {
            s64 v = (s64)(S)getr<B>(c, EAX) * (s64)(S)getE<B>();
            u32 lo = (u32)v & MASK<B>, hi = (u32)(v >> B) & MASK<B>;
            if (B == 8) setr<16>(c, EAX, (u32)v); else { setr<B>(c, EAX, lo); setr<B>(c, EDX, hi); }
            C.fl = (C.fl & ~F_ARITH) | szp(lo, B) | (v != (s64)(S)lo ? (F_CF | F_OF) : 0);
            break;
        }
        case 6: {
            u32 v = getE<B>();
            if (!v) fault(0);
            u64 n = B == 8 ? getr<16>(c, EAX) : (((u64)getr<B>(c, EDX) << B) | getr<B>(c, EAX));
            u64 q = n / v, rem = n % v;
            if (q > MASK<B>) fault(0);
            if (B == 8) setr<16>(c, EAX, (u32)(q | (rem << 8)));
            else { setr<B>(c, EAX, (u32)q); setr<B>(c, EDX, (u32)rem); }
            C.fl = (C.fl & ~F_ARITH) | szp((u32)q, B);
            break;
        }
        default: {
            s64 v = (S)getE<B>();
            if (!v) fault(0);
            s64 n;
            if (B == 8) n = (s16)getr<16>(c, EAX);
            else if (B == 16) n = (s32)((getr<16>(c, EDX) << 16) | getr<16>(c, EAX));
            else n = (s64)(((u64)R[EDX] << 32) | R[EAX]);
            if (n == INT64_MIN && v == -1) fault(0);
            s64 q = n / v, rem = n % v;
            if (q != (s64)(S)q) fault(0);
            if (B == 8) setr<16>(c, EAX, ((u32)q & 0xFF) | (((u32)rem & 0xFF) << 8));
            else { setr<B>(c, EAX, (u32)q); setr<B>(c, EDX, (u32)rem); }
            C.fl = (C.fl & ~F_ARITH) | szp((u32)q & MASK<B>, B);
            break;
        }
        }
    }
    template <int B> u32 imul2(u32 a, u32 b) {
        using S = typename Tr<B>::S;
        s64 v = (s64)(S)a * (s64)(S)b;
        u32 lo = (u32)v & MASK<B>;
        C.fl = (C.fl & ~F_ARITH) | szp(lo, B) | (v != (s64)(S)lo ? (F_CF | F_OF) : 0);
        return lo;
    }


template <int B> void strop(u8 op) {
    constexpr u32 N = B / 8;
    const u32 step = (C.fl & F_DF) ? (u32)-N : N, m = amask();
    int kind = (op >> 1) & 7;
    if (op < 0x70) { kind = (op & 2) ? 9 : 8; io_check(R[EDX] & 0xFFFF, N); }
    int ss = ovr >= 0 ? ovr : DS;
    u32 count = rep ? (R[ECX] & m) : 1;
    if (!count) return;
    const u32 LIMIT = 0x1000;
    u32 n = count > LIMIT ? LIMIT : count, done = 0;
    auto adv = [&](int i, u32 k) { R[i] = (R[i] & ~m) | ((R[i] + k) & m); };
    auto src = [&]() { return lrd<UT<B>>(linr(ss, R[ESI] & m, N)); };
    auto dst = [&]() { return lrd<UT<B>>(linr(ES, R[EDI] & m, N)); };
    auto put = [&](u32 v) { lwr<UT<B>>(linw(ES, R[EDI] & m, N), v); };
    auto setcnt = [&](u32 k) { R[ECX] = (R[ECX] & ~m) | (k & m); };
    bool fin = false;
    bool bulk = rep && !(C.fl & F_DF) && (kind == 2 || kind == 5);
    while (done < n) {
        if (bulk && n - done > 4) {
            u32 d = R[EDI] & m, s = R[ESI] & m;
            u32 dl = linw(ES, d, N), sl = kind == 2 ? linr(ss, s, N) : 0;
            u32 room = 0x1000 - (dl & 0xFFF);
            if (kind == 2) room = std::min(room, 0x1000 - (sl & 0xFFF));
            u32 k = std::min(n - done, room / N);
            u64 lim = std::min<u64>(swspan[ES] - (u32)(d - slo[ES]), (u64)m + 1 - d);
            if (kind == 2) lim = std::min<u64>(lim, std::min<u64>(srspan[ss] - (u32)(s - slo[ss]), (u64)m + 1 - s));
            k = (u32)std::min<u64>(k, lim / N);
            if (k > 4) {
                u8* hd = hostp(dl, k * N, true); u8* hs = kind == 2 ? hostp(sl, k * N, false) : nullptr;
                if (hd && kind == 5) {
                    u32 v = getr<B>(c, 0);
                    if (B == 8) memset(hd, v, k);
                    else for (u32 i = 0; i < k; i++) memcpy(hd + i * N, &v, N);
                } else if (hd && hs && (hd <= hs || hd >= hs + k * N)) { memmove(hd, hs, k * N); adv(ESI, k * N); }
                else k = 0;
                if (k) { adv(EDI, k * N); done += k; setcnt(count - done); continue; }
            }
        }
        switch (kind) {
        case 2: put(src()); adv(ESI, step); adv(EDI, step); break;
        case 3: { u32 x = src(), y = dst(); f_sub<B>(c, x, y, 0); adv(ESI, step); adv(EDI, step); break; }
        case 5: put(getr<B>(c, EAX)); adv(EDI, step); break;
        case 6: setr<B>(c, EAX, src()); adv(ESI, step); break;
        case 7: f_sub<B>(c, getr<B>(c, EAX), dst(), 0); adv(EDI, step); break;
        case 8: { u32 l = linw(ES, R[EDI] & m, N); probe(l, N, true); lwr<UT<B>>(l, io_in(R[EDX] & 0xFFFF, N)); adv(EDI, step); break; }
        default: io_out(R[EDX] & 0xFFFF, src(), N); adv(ESI, step); break;
        }
        done++;
        if (rep) {
            setcnt(count - done);
            if ((kind == 3 || kind == 7) && ((rep == 0xF3) != !!(C.fl & F_ZF))) { fin = true; break; }
        }
    }
    cost = 1 + done / 4;
    if (rep && !fin && count > done) ip = ip0;
}

template <int B> void bitop(int kind, bool immf) {
    mrm();
    u32 bit;
    if (immf) bit = f8() & (B - 1);
    else {
        u32 g = getG<B>();
        bit = g & (B - 1);
        if (mod != 3) { s32 s = (typename Tr<B>::S)g; off = (off + (u32)((s >> (B == 32 ? 5 : 4)) * (B / 8))) & amask(); }
    }
    u32 v = getE<B>(), mk = 1u << bit;
    switch (kind) {
    case 1: setE<B>(v | mk); break;
    case 2: setE<B>(v & ~mk); break;
    case 3: setE<B>(v ^ mk); break;
    }
    C.fl = (C.fl & ~1u) | ((v & mk) ? 1 : 0);
}
template <int B> void bscan(bool rev) {
    mrm();
    u32 v = getE<B>();
    if (!v) { C.fl |= F_ZF; return; }
    C.fl &= ~F_ZF;
    setG<B>(rev ? 31 - __builtin_clz(v) : __builtin_ctz(v));
}
template <int B> void xadd() { mrm(); u32 a = getE<B>(), v = f_add<B>(c, a, getG<B>(), 0); if (mod != 3) setE<B>(v); setG<B>(a); if (mod == 3) setE<B>(v); }
template <int B> void cmpxchg() {
    mrm();
    u32 acc = getr<B>(c, EAX), v = getE<B>();
    f_sub<B>(c, acc, v, 0);
    if (acc == v) setE<B>(getG<B>()); else setr<B>(c, EAX, v);
}
template <int B> void xchg() { mrm(); u32 a = getE<B>(), b = getG<B>(); setE<B>(b); setG<B>(a); }
template <int B> void shd(bool left, bool cl) {
    mrm();
    u32 cnt = cl ? (R[ECX] & 0xFF) : f8(), v = getE<B>();
    if (cnt & 31) setE<B>(shiftd<B>(c, left, v, getG<B>(), cnt));
}
void load_far(int s) {
    mrm();
    if (mod == 3) ud();
    u32 a = MR(vb() / 8 + 2), v = lrdv(a, vb());
    load_seg(s, lrd<u16>(a + vb() / 8));
    setrv(c, reg, vb(), v);
}
void pop_seg(int s) { u32 v = peek(0); load_seg(s, v); setsp(sp() + vb() / 8); if (s == SS) inhibit = true; }
void zf(bool z) { C.fl = (C.fl & ~F_ZF) | (z ? F_ZF : 0); }

// ---------------- x87 ----------------
void need_fpu() { if (!C.fpu) { static Cpu* f; if (!f) { f = new Cpu; cpu_init(f); x86::fpu_reset(x86::P(f)); } C.fpu = f; } }
    static bool fpu_reg_ok(u8 op, u8 m) {
        int r = (m >> 3) & 7;
        switch (op) {
        case 0xD9:
            if (r < 2 || r == 3 || m >= 0xF0) return true;
            return m == 0xD0 || m == 0xE0 || m == 0xE1 || m == 0xE4 || m == 0xE5 || (m >= 0xE8 && m <= 0xEE);
        case 0xDA: return r < 4 || m == 0xE9;
        case 0xDB: return r == 4 ? m <= 0xE4 : r < 7;
        case 0xDD: return r < 6;
        case 0xDE: return r != 3 || m == 0xD9;
        case 0xDF: return r < 4 || m == 0xE0 || r == 5 || r == 6;
        }
        return true;
    }


alignas(16) u8 fbuf[256];
struct FMem { u8* o; FMem() : o(MEM) { MEM = fbuf; } ~FMem() { MEM = o; } };

void fpu(u8 op) {
    if (C.cr0 & (CR0_EM | CR0_TS)) fault(7);
    mrm();
    need_fpu();
    u32 a = 0, n = 0; bool wr = false;
    if (mod != 3) {
        static const u8 sz[8][8] = {
            {4,4,4,4,4,4,4,4}, {4,0,4,4,14,2,14,2}, {4,4,4,4,4,4,4,4}, {4,0,4,4,0,10,0,10},
            {8,8,8,8,8,8,8,8}, {8,0,8,8,94,0,94,2}, {2,2,2,2,2,2,2,2}, {2,0,2,2,10,8,10,8}};
        static const u8 st[8] = {0, 0xCC, 0, 0x8C, 0, 0xCC, 0, 0xCC};
        n = sz[op - 0xD8][reg];
        if (!n) ud();
        if (o32 && (op == 0xD9 || op == 0xDD) && (reg == 4 || reg == 6)) n += 14;
        wr = (st[op - 0xD8] >> reg) & 1;
        if (wr) { a = MW(n); probe(a, n, true); }
        else { a = MR(n); for (u32 i = 0; i < n; i++) fbuf[16 + i] = lrd<u8>(a + i); }
    } else if (!fpu_reg_ok(op, modrm)) ud();
    x86::Priv* p = x86::P(C.fpu);
    p->flags = C.fl;
    C.fpu->r[EAX] = R[EAX];
    { FMem g; x86::fpu_exec(C.fpu, 0, op, modrm, 16, !o32); }
    C.fl = p->flags;
    R[EAX] = C.fpu->r[EAX];
    if (wr) for (u32 i = 0; i < n; i++) lwr<u8>(a + i, fbuf[16 + i]);
}

// ---------------- system instructions ----------------
void priv0() { if (C.cpl) gp(0); }
void v86chk() { if (v86 && iopl() < 3) gp(0); }

void grp6() {
    if (!pm()) ud();
    mrm();
    switch (reg) {
    case 0: case 1: { u32 v = reg ? C.tr : C.ldt; if (mod == 3) setrv(c, rm, vb(), v); else setE<16>(v); return; }
    case 2: {
        priv0(); u16 s = getE<16>();
        if (!(s & ~3)) { C.ldt = s; C.ldtb = C.ldtl = 0; return; }
        if (s & 4) gp(s & 0xFFFC);
        Desc d = need_desc(s);
        if (d.type() != 2) gp(s & 0xFFFC);
        if (!d.p()) np(s & 0xFFFC);
        C.ldt = s; C.ldtb = d.base(); C.ldtl = d.limit(); return;
    }
    case 3: {
        priv0(); u16 s = getE<16>();
        if (!(s & ~3) || (s & 4)) gp(s & 0xFFFC);
        Desc d = need_desc(s);
        if (d.type() != 1 && d.type() != 9) gp(s & 0xFFFC);
        if (!d.p()) np(s & 0xFFFC);
        u32 a; desc_addr(s, a); swr(a + 5, ((d.hi >> 8) & 0xFF) | 2, 1);
        C.tr = s; C.trb = d.base(); C.trl = d.limit(); tr_type = d.type() | 2; return;
    }
    case 4: case 5: {
        u16 s = getE<16>(); Desc d; bool ok = false;
        if ((s & ~3) && get_desc(s, d) && d.seg()) {
            int t = d.type();
            ok = reg == 4 ? (t & 0xA) != 8 : (t & 0xA) == 2;
            if ((t & 0xC) != 0xC && (d.dpl() < C.cpl || d.dpl() < (s & 3))) ok = false;
        }
        zf(ok); return;
    }
    }
    ud();
}
void grp7() {
    mrm();
    switch (reg) {
    case 0: case 1: {
        if (mod == 3) ud();
        u32 a = MW(6);
        lwr<u16>(a, reg ? C.idtl : C.gdtl); lwr<u32>(a + 2, reg ? C.idt : C.gdt); return;
    }
    case 2: case 3: {
        if (mod == 3) ud();
        priv0();
        u32 a = MR(6), l = lrd<u16>(a), b = lrd<u32>(a + 2);
        if (!o32) b &= 0xFFFFFF;
        if (reg == 2) { C.gdtl = l; C.gdt = b; } else { C.idtl = l; C.idt = b; }
        return;
    }
    case 4: if (mod == 3) setrv(c, rm, vb(), C.cr0 | cpu_msw_or); else setE<16>(C.cr0 | cpu_msw_or); return;
    case 6: { priv0(); u32 v = getE<16>(); set_cr0((C.cr0 & ~0xEu) | (v & 0xF)); return; }
    case 7: if (mod == 3) ud(); priv0(); tlb_flush(); return;
    }
    ud();
}
void mov_cr(u8 o) {
    priv0();
    u8 m = f8(); int cr = (m >> 3) & 7, g = m & 7;
    switch (o) {
    case 0x20:
        switch (cr) { case 0: R[g] = C.cr0; return; case 2: R[g] = C.cr2; return; case 3: R[g] = C.cr3; return; case 4: R[g] = C.cr4; return; }
        ud();
    case 0x22:
        switch (cr) {
        case 0: set_cr0(R[g]); return;
        case 2: C.cr2 = R[g]; return;
        case 3: C.cr3 = R[g]; tlb_flush(); return;
        case 4: C.cr4 = R[g] & 0x7FF; tlb_flush(); return;
        }
        ud();
    case 0x21: if (cr == 4 || cr == 5) cr += 2; R[g] = C.dr[cr]; return;
    case 0x23: if (cr == 4 || cr == 5) cr += 2; C.dr[cr] = R[g]; return;
    case 0x24: R[g] = 0; return;
    default: return;
    }
}
void lar_lsl(bool lsl) {
    if (!pm()) ud();
    mrm();
    u16 s = getE<16>(); Desc d;
    if (!(s & ~3) || !get_desc(s, d)) { zf(false); return; }
    int t = d.type();
    bool ok;
    if (t & 0x10) ok = (t & 0xC) == 0xC || (d.dpl() >= C.cpl && d.dpl() >= (s & 3));
    else {
        ok = (lsl ? 0x0A0E : 0x1A3E) >> t & 1;
        if (d.dpl() < C.cpl || d.dpl() < (s & 3)) ok = false;
    }
    zf(ok);
    if (ok) setrv(c, reg, vb(), lsl ? d.limit() : d.hi & 0x00F0FF00);
}
void cpuid() {
    u32 l = R[EAX];
    R[EAX] = R[EBX] = R[ECX] = R[EDX] = 0;
    if (l == 0) { R[EAX] = 1; memcpy(&R[EBX], "Genu", 4); memcpy(&R[EDX], "ineI", 4); memcpy(&R[ECX], "ntel", 4); }
    else if (l == 1) { R[EAX] = 0x480; R[EDX] = 0x11; }
}

void sync_out() { C.eip = ip; }
u16 seen_tr;
u32 seen_cr0, seen_cr3; int seen_cpl = -1;
void sync_in() {
    ip = C.eip; mode_sync(); code_tag = 1;
    if (C.tr != seen_tr) {
        seen_tr = C.tr; Desc d;
        if (pmode && (C.tr & ~3) && !(C.tr & 4) && (C.tr & 0xFFF8u) + 7 <= C.gdtl) {
            u32 a = C.gdt + (C.tr & 0xFFF8u);
            bool pg = C.cr0 & CR0_PG;
            if (!pg || (a < RAM_SIZE)) { d.hi = pg ? 0x0B00 : phys_rd(a + 4, 4); if ((d.type() & 5) == 1) tr_type = d.type() | 2; }
        }
    }
    if (seen_cr0 != C.cr0 || seen_cr3 != C.cr3 || seen_cpl != C.cpl) { tlb_flush(); seen_cr0 = C.cr0; seen_cr3 = C.cr3; seen_cpl = C.cpl; }
}

#define SZ(fn, ...) (o32 ? fn<32>(__VA_ARGS__) : fn<16>(__VA_ARGS__))
#define SZB(op, fn, ...) ((op) & 1 ? SZ(fn, __VA_ARGS__) : fn<8>(__VA_ARGS__))

NOINL void two() {
    u8 o2 = f8();
    switch (o2) {
    case 0x00: grp6(); break;
    case 0x01: grp7(); break;
    case 0x02: case 0x03: lar_lsl(o2 & 1); break;
    case 0x06: priv0(); C.cr0 &= ~CR0_TS; break;
    case 0x08: case 0x09: priv0(); break;
    case 0x20 ... 0x24: case 0x26: mov_cr(o2); break;
    case 0x30: priv0(); break;
    case 0x31: R[EAX] = (u32)icount; R[EDX] = (u32)(icount >> 32); break;
    case 0x32: priv0(); R[EAX] = R[EDX] = 0; break;
    case 0x40 ... 0x4F: { mrm(); u32 v = getEv(vb()); if (cond(C.fl, o2 & 15)) setrv(c, reg, vb(), v); break; }
    case 0x77: { need_fpu(); auto* p = x86::P(C.fpu); p->tags = p->top = p->exact_mask = 0; break; }
    case 0x80 ... 0x8F: { u32 rel = fv(); if (cond(C.fl, o2 & 15)) jump(ip + rel); break; }
    case 0x90 ... 0x9F: mrm(); setE<8>(cond(C.fl, o2 & 15)); break;
    case 0xA0: push(C.s[FS].sel); break;
    case 0xA1: pop_seg(FS); break;
    case 0xA8: push(C.s[GS].sel); break;
    case 0xA9: pop_seg(GS); break;
    case 0xA2: cpuid(); break;
    case 0xA3: SZ(bitop, 0, false); break;
    case 0xAB: SZ(bitop, 1, false); break;
    case 0xB3: SZ(bitop, 2, false); break;
    case 0xBB: SZ(bitop, 3, false); break;
    case 0xBA: { int k = (peek8() >> 3) & 7; if (k < 4) ud(); SZ(bitop, k - 4, true); break; }
    case 0xA4: case 0xA5: case 0xAC: case 0xAD: SZ(shd, o2 < 0xAC, o2 & 1); break;
    case 0xAF: mrm(); setrv(c, reg, vb(), SZ(imul2, getrv(c, reg, vb()), getEv(vb()))); break;
    case 0xB0: case 0xB1: SZB(o2, cmpxchg); break;
    case 0xB2: load_far(SS); break;
    case 0xB4: load_far(FS); break;
    case 0xB5: load_far(GS); break;
    case 0xB6: mrm(); setrv(c, reg, vb(), getE<8>()); break;
    case 0xB7: mrm(); setrv(c, reg, vb(), getE<16>()); break;
    case 0xBE: mrm(); setrv(c, reg, vb(), (u32)(s32)(s8)getE<8>()); break;
    case 0xBF: mrm(); setrv(c, reg, vb(), (u32)(s32)(s16)getE<16>()); break;
    case 0xBC: case 0xBD: SZ(bscan, o2 & 1); break;
    case 0xC0: case 0xC1: SZB(o2, xadd); break;
    case 0xC7: {
        mrm(); if (reg != 1 || mod == 3) ud();
        u32 a = MW(8), lo = lrd<u32>(a), hi = lrd<u32>(a + 4);
        if (lo == R[EAX] && hi == R[EDX]) { probe(a, 8, true); lwr<u32>(a, R[EBX]); lwr<u32>(a + 4, R[ECX]); zf(true); }
        else { R[EAX] = lo; R[EDX] = hi; zf(false); }
        break;
    }
    case 0xC8 ... 0xCF:
        if (o32) R[o2 & 7] = __builtin_bswap32(R[o2 & 7]); else setr<16>(c, o2 & 7, 0);
        break;
    case 0xFF: {
        u16 id = f16();
        sync_out();
        host_cb(id);
        sync_in();
        break;
    }
    case 0x18 ... 0x1F: mrm(); break;
    default:
        if (o32 == def32 && !rep && x86::mmx_is(o2)) {
            need_fpu(); mrm();
            u8 im = 0;
            if (o2 >= 0x71 && o2 <= 0x73) { if (mod != 3) ud(); im = f8(); }
            bool wr = o2 == 0x7E || o2 == 0x7F; u32 n = o2 <= 0x62 || o2 == 0x6E || o2 == 0x7E ? 4 : 8, a = 0;
            if (mod != 3) {
                if (wr) { a = MW(n); probe(a, n, true); }
                else { a = MR(n); for (u32 i = 0; i < n; i++) fbuf[16 + i] = lrd<u8>(a + i); }
            }
            memcpy(C.fpu->r, R, 32);
            bool ok; { FMem g; ok = x86::mmx_exec(C.fpu, o2, modrm, 16, im); }
            if (!ok) ud();
            memcpy(R, C.fpu->r, 32);
            if (mod != 3 && wr) for (u32 i = 0; i < n; i++) lwr<u8>(a + i, fbuf[16 + i]);
            break;
        }
        ud();
    }
}

struct PreTab {
    bool t[256] = {};
    constexpr PreTab() { for (int o : {0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65, 0x66, 0x67, 0xF0, 0xF2, 0xF3}) t[o] = true; }
};
constexpr PreTab ispre;

void step() {
    ip0 = ip;
    if (__builtin_expect(pfq_len != 0, 0)) pfq_fill(C.s[CS].base + ip);
    o32 = a32 = def32; ovr = -1; rep = 0; cost = 1;
    u8 op = f8();
    while (__builtin_expect(ispre.t[op], 0)) {
        if (ip - ip0 > 15) gp(0);
        switch (op) {
        case 0x26: ovr = ES; break;
        case 0x2E: ovr = CS; break;
        case 0x36: ovr = SS; break;
        case 0x3E: ovr = DS; break;
        case 0x64: ovr = FS; break;
        case 0x65: ovr = GS; break;
        case 0x66: o32 = !def32; break;
        case 0x67: a32 = !def32; break;
        case 0xF2: case 0xF3: rep = op; break;
        }
        op = f8();
    }
    if (op < 0x40 && (op & 7) < 6) {
        int a = op >> 3, f = op & 7;
        if (f < 4) SZB(f, alu_rm, a, f >> 1); else SZB(f, alu_acc, a);
        return;
    }
    switch (op) {
    case 0x06: case 0x0E: case 0x16: case 0x1E: push(C.s[op >> 3].sel); break;
    case 0x07: case 0x17: case 0x1F: pop_seg(op >> 3); break;
    case 0x27: case 0x2F: {
        u32 al = R[0] & 0xFF, old = al, f = 0;
        bool ocf = C.fl & F_CF, sub = op == 0x2F;
        if ((al & 0xF) > 9 || (C.fl & F_AF)) {
            if (sub) { if (ocf || al < 6) f |= F_CF; al = (al - 6) & 0xFF; }
            else { if (ocf || al > 0xF9) f |= F_CF; al = (al + 6) & 0xFF; }
            f |= F_AF;
        }
        if (old > 0x99 || ocf) { al = (sub ? al - 0x60 : al + 0x60) & 0xFF; f |= F_CF; }
        setr8(c, 0, al);
        C.fl = (C.fl & ~F_ARITH) | f | szp(al, 8);
        break;
    }
    case 0x37: case 0x3F: {
        u32 ax = R[0] & 0xFFFF, f = 0;
        if ((ax & 0xF) > 9 || (C.fl & F_AF)) { ax = (op == 0x37 ? ax + 0x106 : ax - 0x106) & 0xFFFF; f = F_AF | F_CF; }
        setr<16>(c, 0, ax & 0xFF0F);
        C.fl = (C.fl & ~F_ARITH) | f | szp(ax & 0xF, 8);
        break;
    }
    case 0x40 ... 0x47:
        if (o32) R[op & 7] = f_inc<32>(c, R[op & 7]); else setr<16>(c, op & 7, f_inc<16>(c, getr<16>(c, op & 7)));
        break;
    case 0x48 ... 0x4F:
        if (o32) R[op & 7] = f_dec<32>(c, R[op & 7]); else setr<16>(c, op & 7, f_dec<16>(c, getr<16>(c, op & 7)));
        break;
    case 0x50 ... 0x57: push(R[op & 7]); break;
    case 0x58 ... 0x5F: { u32 v = pop(); setrv(c, op & 7, vb(), v); break; }
    case 0x60: { u32 s = R[ESP]; probe_push(8 * vb() / 8); for (int i = 0; i < 8; i++) push(i == ESP ? s : R[i]); break; }
    case 0x61: {
        u32 n = vb() / 8, v[8];
        for (int i = 0; i < 8; i++) v[7 - i] = peekn(i * n, n);
        setsp(sp() + 8 * n);
        for (int i = 0; i < 8; i++) if (i != ESP) setrv(c, i, vb(), v[i]);
        break;
    }
    case 0x62: {
        mrm(); if (mod == 3) ud();
        u32 a = MR(vb() / 4); s32 v, lo, hi;
        if (o32) { v = R[reg]; lo = lrd<u32>(a); hi = lrd<u32>(a + 4); }
        else { v = (s16)R[reg]; lo = (s16)lrd<u16>(a); hi = (s16)lrd<u16>(a + 2); }
        if (v < lo || v > hi) fault(5);
        break;
    }
    case 0x63: {
        if (!pm()) ud();
        mrm();
        u32 v = getE<16>(), s = getG<16>() & 3;
        if ((v & 3) < s) { setE<16>((v & ~3u) | s); zf(true); } else zf(false);
        break;
    }
    case 0x68: push(fv()); break;
    case 0x6A: push((u32)(s32)(s8)f8()); break;
    case 0x69: case 0x6B: {
        mrm();
        u32 s = getEv(vb()), i = op == 0x6B ? (u32)(s32)(s8)f8() : fv();
        setrv(c, reg, vb(), SZ(imul2, s, i));
        break;
    }
    case 0x6C ... 0x6F: SZB(op, strop, op); break;
    case 0x70 ... 0x7F: { s32 rel = (s8)f8(); if (cond(C.fl, op & 15)) jump(ip + rel); break; }
    case 0x80: case 0x82: grp1<8>(false); break;
    case 0x81: SZ(grp1, false); break;
    case 0x83: SZ(grp1, true); break;
    case 0x84: mrm(); f_log<8>(c, getE<8>() & getG<8>()); break;
    case 0x85: mrm(); if (o32) f_log<32>(c, getE<32>() & getG<32>()); else f_log<16>(c, getE<16>() & getG<16>()); break;
    case 0x86: case 0x87: SZB(op, xchg); break;
    case 0x88: mrm(); setE<8>(getG<8>()); break;
    case 0x89: mrm(); setEv(vb(), R[reg]); break;
    case 0x8A: mrm(); setG<8>(getE<8>()); break;
    case 0x8B: mrm(); setrv(c, reg, vb(), getEv(vb())); break;
    case 0x8C:
        mrm(); if (reg > 5) ud();
        if (mod == 3) setrv(c, rm, vb(), C.s[reg].sel); else setE<16>(C.s[reg].sel);
        break;
    case 0x8D: mrm(); if (mod == 3) ud(); setrv(c, reg, vb(), off); break;
    case 0x8E: mrm(); if (reg > 5 || reg == CS) ud(); load_seg(reg, getE<16>()); if (reg == SS) inhibit = true; break;
    case 0x8F: {
        if ((peek8() >> 3) & 7) ud();
        u32 v = peek(0), s0 = R[ESP];
        setsp(sp() + vb() / 8);
        mrm();
        if (mod != 3 && (C.cr0 & CR0_PG)) { u32 l = MW(vb() / 8); R[ESP] = s0; probe(l, vb() / 8, true); setsp(sp() + vb() / 8); }
        setEv(vb(), v);
        break;
    }
    case 0x90: break;
    case 0x9B: if ((C.cr0 & (CR0_MP | CR0_TS)) == (CR0_MP | CR0_TS)) fault(7); break;
    case 0x91 ... 0x97: { u32 a = getrv(c, 0, vb()), b = getrv(c, op & 7, vb()); setrv(c, 0, vb(), b); setrv(c, op & 7, vb(), a); break; }
    case 0x98: if (o32) R[0] = (u32)(s32)(s16)R[0]; else setr<16>(c, 0, (u32)(s32)(s8)R[0]); break;
    case 0x99: if (o32) R[EDX] = (u32)((s32)R[0] >> 31); else setr<16>(c, EDX, (R[0] & 0x8000) ? 0xFFFF : 0); break;
    case 0x9A: { u32 t = fv(); u16 s = f16(); far_xfer(s, t, true); break; }
    case 0x9C: v86chk(); push(C.fl & ~(VM | RF)); break;
    case 0x9D: v86chk(); set_flags(pop(), o32); break;
    case 0x9E: C.fl = (C.fl & ~0xD5u) | ((R[0] >> 8) & 0xD5); break;
    case 0x9F: setr8(c, 4, (C.fl & 0xD5) | 2); break;
    case 0xA0 ... 0xA3: {
        int b = (op & 1) ? vb() : 8, s = ovr >= 0 ? ovr : DS;
        u32 o = a32 ? f32() : f16();
        if (op & 2) lwrv(linw(s, o, b / 8), b, getrv(c, 0, b)); else setrv(c, 0, b, lrdv(linr(s, o, b / 8), b));
        break;
    }
    case 0xA4 ... 0xA7: case 0xAA ... 0xAF: SZB(op, strop, op); break;
    case 0xA8: f_log<8>(c, R[0] & f8()); break;
    case 0xA9: if (o32) f_log<32>(c, R[0] & f32()); else f_log<16>(c, R[0] & f16()); break;
    case 0xB0 ... 0xB7: setr8(c, op & 7, f8()); break;
    case 0xB8 ... 0xBF: setrv(c, op & 7, vb(), fv()); break;
    case 0xC0: case 0xC1: SZB(op, grp2, 0); break;
    case 0xD0 ... 0xD3: SZB(op, grp2, (op & 2) ? 2 : 1); break;
    case 0xC2: { u32 n = f16(), t = peek(0); jump(t); setsp(sp() + vb() / 8 + n); break; }
    case 0xC3: { u32 t = peek(0); jump(t); setsp(sp() + vb() / 8); break; }
    case 0xC4: load_far(ES); break;
    case 0xC5: load_far(DS); break;
    case 0xC6: mrm(); if (reg) ud(); setE<8>(f8()); break;
    case 0xC7: mrm(); if (reg) ud(); setEv(vb(), fv()); break;
    case 0xC8: {
        u32 sz = f16(), n = vb() / 8; int lvl = f8() & 31;
        push(R[EBP]);
        u32 frame = sp();
        if (lvl) {
            u32 bp = R[EBP];
            for (int i = 1; i < lvl; i++) { bp = (bp - n) & smask; push(lrdv(linr(SS, bp, n), vb())); }
            push(frame);
        }
        setrv(c, EBP, vb(), frame);
        setsp(sp() - sz);
        break;
    }
    case 0xC9: { u32 s0 = R[ESP]; setsp(R[EBP]); if (C.cr0 & CR0_PG) { u32 l = linr(SS, sp(), vb() / 8), s1 = R[ESP]; R[ESP] = s0; probe(l, vb() / 8, false); R[ESP] = s1; } u32 v = pop(); setrv(c, EBP, vb(), v); break; }
    case 0xCA: far_ret(f16(), false); break;
    case 0xCB: far_ret(0, false); break;
    case 0xCC: interrupt(3, I_HW, ip); break;
    case 0xCD: { u8 n = f8(); v86chk(); interrupt(n, I_SOFT, ip); break; }
    case 0xCE: if (C.fl & F_OF) interrupt(4, I_HW, ip); break;
    case 0xCF: v86chk(); far_ret(0, true); break;
    case 0xD4: {
        u32 b = f8(); if (!b) fault(0);
        u32 al = R[0] & 0xFF;
        setr<16>(c, 0, ((al / b) << 8) | (al % b));
        C.fl = (C.fl & ~F_ARITH) | szp(al % b, 8);
        break;
    }
    case 0xD5: {
        u32 b = f8(), al = ((R[0] & 0xFF) + ((R[0] >> 8) & 0xFF) * b) & 0xFF;
        setr<16>(c, 0, al);
        C.fl = (C.fl & ~F_ARITH) | szp(al, 8);
        break;
    }
    case 0xD6: setr8(c, 0, (C.fl & 1) ? 0xFF : 0); break;
    case 0xD7: setr8(c, 0, lrd<u8>(linr(ovr >= 0 ? ovr : DS, (R[EBX] + (R[0] & 0xFF)) & amask(), 1))); break;
    case 0xD8 ... 0xDF: fpu(op); break;
    case 0xE0 ... 0xE3: {
        s32 rel = (s8)f8();
        u32 m = amask(), cnt = R[ECX] & m;
        bool t;
        if (op == 0xE3) t = cnt == 0;
        else {
            cnt = (cnt - 1) & m;
            R[ECX] = (R[ECX] & ~m) | cnt;
            t = cnt != 0;
            if (op == 0xE0) t = t && !(C.fl & F_ZF);
            if (op == 0xE1) t = t && (C.fl & F_ZF);
        }
        if (t) jump(ip + rel);
        break;
    }
    case 0xE4: case 0xE5: case 0xEC: case 0xED: {
        u32 port = op < 0xEC ? f8() : R[EDX] & 0xFFFF; int b = (op & 1) ? vb() : 8;
        io_check(port, b / 8);
        setrv(c, 0, b, io_in(port, b / 8));
        break;
    }
    case 0xE6: case 0xE7: case 0xEE: case 0xEF: {
        u32 port = op < 0xEC ? f8() : R[EDX] & 0xFFFF; int b = (op & 1) ? vb() : 8;
        io_check(port, b / 8);
        C.eip = ip;
        io_out(port, getrv(c, 0, b), b / 8);
        break;
    }
    case 0xE8: { u32 rel = fv(), r = ip; jump(ip + rel); u32 t = ip; ip = r; push(r); ip = t; break; }
    case 0xE9: { u32 rel = fv(); jump(ip + rel); break; }
    case 0xEA: { u32 t = fv(); u16 s = f16(); far_xfer(s, t, false); break; }
    case 0xEB: { s32 rel = (s8)f8(); jump(ip + rel); break; }
    case 0xF1: interrupt(1, I_HW, ip); break;
    case 0xF4: priv0(); C.halted = true; stopreq = true; break;
    case 0xF5: C.fl ^= F_CF; break;
    case 0xF6: case 0xF7: SZB(op, grp3); break;
    case 0xF8: C.fl &= ~F_CF; break;
    case 0xF9: C.fl |= F_CF; break;
    case 0xFA: if (pmode && C.cpl > iopl()) gp(0); C.fl &= ~F_IF; break;
    case 0xFB:
        if (pmode && C.cpl > iopl()) gp(0);
        if (!(C.fl & F_IF)) { C.fl |= F_IF; inhibit = true; }
        break;
    case 0xFC: C.fl &= ~F_DF; break;
    case 0xFD: C.fl |= F_DF; break;
    case 0xFE:
        mrm();
        if (reg == 0) setE<8>(f_inc<8>(c, getE<8>()));
        else if (reg == 1) setE<8>(f_dec<8>(c, getE<8>()));
        else ud();
        break;
    case 0xFF: {
        mrm();
        if (reg == 3 || reg == 5) {
            if (mod == 3) ud();
            u32 a = MR(vb() / 8 + 2), t = lrdv(a, vb()); u16 s = lrd<u16>(a + vb() / 8);
            far_xfer(s, t, reg == 3);
            break;
        }
        if (reg == 7) ud();
        u32 v = getEv(vb());
        switch (reg) {
        case 0: setEv(vb(), o32 ? f_inc<32>(c, v) : f_inc<16>(c, v)); break;
        case 1: setEv(vb(), o32 ? f_dec<32>(c, v) : f_dec<16>(c, v)); break;
        case 2: { u32 r = ip; jump(v); u32 t = ip; ip = r; push(r); ip = t; break; }
        case 4: jump(v); break;
        default: push(v); break;
        }
        break;
    }
    case 0x0F: two(); break;
    default: ud();
    }
}

// ---------------- delivery ----------------
DCpu saved; u8 saved_tr; u32 saved_ip;
void snap() { saved = C; saved_tr = tr_type; saved_ip = ip; }
void unsnap() { u32 cr2 = C.cr2; C = saved; C.cr2 = cr2; tr_type = saved_tr; ip = saved_ip; tlb_flush(); mode_sync(); }

// Deliver with rollback. Returns false if delivery itself faulted.
bool deliver(u8 vec, int kind, u32 ret, bool has, u32 err) {
    jmp_buf b; jmp_buf* outer = jb;
    snap();
    jb = &b;
    bool ok = true;
    if (!_setjmp(b)) interrupt(vec, kind, ret, has, err);
    else { sys_access = false; unsnap(); ok = false; }
    jb = outer;
    return ok;
}
bool contrib(u8 v) { return v == 0 || (v >= 10 && v <= 13); }
[[noreturn]] void triple(const Flt& f) {
    C.eip = ip0;
    fatal("dcpu: triple fault (vec %d err %x) at %04x:%08x cr0=%x cr2=%x cr3=%x idt=%x/%x", f.vec, f.err, C.s[CS].sel, ip0, C.cr0, C.cr2, C.cr3, C.idt, C.idtl);
}
void raise(Flt f, u32 ret) {
    ip = ret;
    if (deliver(f.vec, I_EXC, ret, f.has, f.err)) return;
    Flt g = flt;
    bool df = f.vec == 8 || (contrib(f.vec) && contrib(g.vec)) || (f.vec == 14 && (contrib(g.vec) || g.vec == 14));
    if (f.vec == 8) triple(g);
    if (!df) { if (deliver(g.vec, I_EXC, ret, g.has, g.err)) return; }
    if (!deliver(8, I_EXC, ret, true, 0)) triple(flt);
}

s64 done_n;
#include "dcpu_fast.inc"

NOINL void run_loop(s64 n) {
    fepoch++; f_dirty = true;
    while (done_n < n && !stopreq) {
        if (def32 && !inhibit && !(C.fl & F_TF)) { if (f_run(n)) continue; f_dirty = true; }
        bool tf = C.fl & F_TF, inh = inhibit;
        inhibit = false;
        step();
        done_n += cost; icount += cost;
        if (__builtin_expect(inh, 0) && (C.fl & F_IF)) stopreq = true;
        if (__builtin_expect(tf, 0) && (C.fl & F_TF) && !inh) { ip0 = ip; C.dr[6] |= 0x4000; raise({1, 0, false}, ip); }
    }
}

template <class F> u32 ext(F f, u32 dflt) {
    jmp_buf b; jmp_buf* outer = jb;
    jb = &b; ext_access = true;
    u32 v = dflt;
    if (!_setjmp(b)) v = f();
    ext_access = false; jb = outer;
    return v;
}
u32 xrd(u32 a, int n) { return (C.cr0 & CR0_PG) ? ext([&] { return slow_rd(a, n); }, n == 4 ? ~0u : (1u << (8 * n)) - 1) : phys_rd(a, n); }
void xwr(u32 a, u32 v, int n) { if (C.cr0 & CR0_PG) ext([&] { slow_wr(a, v, n); return 0u; }, 0); else phys_wr(a, v, n); }

}  // namespace

void cpu_reset() {
    Cpu* f = C.fpu;
    C = DCpu{};
    C.fpu = f; need_fpu(); x86::fpu_reset(x86::P(C.fpu));
    C.s[CS].attr = 0x9B;
    C.dr[6] = 0xFFFF0FF0; C.dr[7] = 0x400;
    tr_type = 0xB; stopreq = inhibit = sys_access = ext_access = false;
    a20mask = ~0u;
    f_enabled = !getenv("W98_DCPU_SLOW");
    f_reset();
    tlb_flush(); mode_sync();
}
void cpu_a20(bool on) { u32 m = on ? ~0u : ~(1u << 20); if (m != a20mask) { a20mask = m; tlb_flush(); } }
void cpu_fast_stats() { logf("dcpu fast: %llu blocks, %llu bails, %llu killed, %llu of %llu insns", (unsigned long long)fst_blk, (unsigned long long)fst_bail, (unsigned long long)fst_kill, (unsigned long long)fst_ins, (unsigned long long)icount); }
bool cpu_a20_on() { return a20mask == ~0u; }
void cpu_tlb_flush() { tlb_flush(); }
u32 cpu_msw_or;
void cpu_prefetch(int n) { pfq_len = std::clamp(n, 0, 48); pfq_lo = pfq_hi = 0; code_tag = 1; }
bool (*cpu_int_hook)(u8 vec, int kind, u32 err, bool haserr);

void cpu_set_real_seg(int seg, u16 sel) {
    DSeg& s = C.s[seg];
    s.sel = sel; s.base = (u32)sel << 4; s.limit = 0xFFFF; s.big = false;
    s.attr = (C.cr0 & CR0_PE) && (C.fl & VM) ? 0xF3 : seg == CS ? 0x9B : 0x93;
    mode_sync();
}
void cpu_set_seg(int seg, u16 sel) {
    mode_sync();
    if (!pm()) { real_seg(seg, sel); return; }
    if (!(sel & ~3)) { null_seg(seg); C.s[seg].sel = sel; return; }
    Desc d;
    bool ok = ext([&] { return get_desc(sel, d) ? 1u : 0u; }, 0);
    if (!ok) { logf("dcpu: cpu_set_seg(%d, %04x): bad selector", seg, sel); return; }
    if (seg == CS) set_cpl(sel & 3);
    DSeg& s = C.s[seg];
    s.sel = sel; s.base = d.base(); s.limit = d.limit(); s.attr = d.attr(); s.big = d.big();
    mode_sync();
}

void cpu_stop() { stopreq = true; }

s64 cpu_exec(s64 n) {
    if (C.halted || n <= 0) return 0;
    jmp_buf b; jmp_buf* outer = jb; s64 od = done_n; bool os = stopreq; u32 oip0 = ip0;
    jb = &b; done_n = 0; stopreq = false;
    sync_in();
    for (;;) {
        if (!_setjmp(b)) { run_loop(n); break; }
        sys_access = false;
        done_n++; icount++;
        raise(flt, ip0);
        jb = &b;
    }
    C.eip = ip;
    s64 r = done_n;
    jb = outer; done_n = od; stopreq = os; ip0 = oip0;
    return r;
}

static void ext_int(u8 vec, int kind) {
    u32 oip0 = ip0;
    sync_in(); ip0 = ip;
    if (!deliver(vec, kind, ip, false, 0)) raise(flt, ip0);
    C.eip = ip;
    ip0 = oip0;
}
bool (*cpu_irq_hold)();
bool cpu_irq(u8 vec) {
    if (!(C.fl & F_IF) || (inhibit && !C.halted)) return false;  // honor the shadow after MOV SS / STI
    if (cpu_irq_hold && cpu_irq_hold()) return false;
    ext_int(vec, I_HW);
    return true;
}
void cpu_int(u8 vec) { ext_int(vec, I_SOFT); }

u8 cpu_rd8(u32 a) { return xrd(a, 1); }
u16 cpu_rd16(u32 a) { return xrd(a, 2); }
u32 cpu_rd32(u32 a) { return xrd(a, 4); }
void cpu_wr8(u32 a, u8 v) { xwr(a, v, 1); }
void cpu_wr16(u32 a, u16 v) { xwr(a, v, 2); }
void cpu_wr32(u32 a, u32 v) { xwr(a, v, 4); }

}  // namespace dos
