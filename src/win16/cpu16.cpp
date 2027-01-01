// Segmented protected-mode x86 interpreter for Win16 code.
// Instructions are fetched straight from guest memory, so self-modifying code needs no care.
#include "w16.h"
#include "../cpu/internal.h"
#include <cstdio>
#include <cstdlib>

u16 trap16_sel = 0;
bool (*cpu16_int)(Cpu16* c, u8 n) = nullptr;

namespace {

using x86::F_CF; using x86::F_PF; using x86::F_AF; using x86::F_ZF; using x86::F_SF;
using x86::F_TF; using x86::F_IF; using x86::F_DF; using x86::F_OF; using x86::F_AC; using x86::F_ID;
using x86::F_ARITH; using x86::szp; using x86::cond;

#define AI inline __attribute__((always_inline))

template <int B> struct Tr;
template <> struct Tr<8> { using U = u8; using S = s8; };
template <> struct Tr<16> { using U = u16; using S = s16; };
template <> struct Tr<32> { using U = u32; using S = s32; };

static inline u32 getr8(Cpu16* c, int i) { return i < 4 ? (c->r[i] & 0xFF) : ((c->r[i - 4] >> 8) & 0xFF); }
static inline void setr8(Cpu16* c, int i, u32 v) {
    if (i < 4) c->r[i] = (c->r[i] & ~0xFFu) | (v & 0xFF);
    else c->r[i - 4] = (c->r[i - 4] & ~0xFF00u) | ((v & 0xFF) << 8);
}
template <int B> static inline u32 getr(Cpu16* c, int i) {
    if constexpr (B == 8) return getr8(c, i);
    else if constexpr (B == 16) return c->r[i] & 0xFFFF;
    else return c->r[i];
}
template <int B> static inline void setr(Cpu16* c, int i, u32 v) {
    if constexpr (B == 8) setr8(c, i, v);
    else if constexpr (B == 16) c->r[i] = (c->r[i] & 0xFFFF0000u) | (v & 0xFFFF);
    else c->r[i] = v;
}
template <int B> static inline u32 ldm(u32 a) { return rd<typename Tr<B>::U>(a); }
template <int B> static inline void stm(u32 a, u32 v) { wr<typename Tr<B>::U>(a, (typename Tr<B>::U)v); }

static inline u32 getrv(Cpu16* c, int i, int b) { return b == 32 ? c->r[i] : b == 16 ? getr<16>(c, i) : getr8(c, i); }
static inline void setrv(Cpu16* c, int i, int b, u32 v) {
    if (b == 32) c->r[i] = v; else if (b == 16) setr<16>(c, i, v); else setr8(c, i, v);
}
static inline u32 ldmv(u32 a, int b) { return b == 32 ? r32(a) : b == 16 ? r16(a) : r8(a); }
static inline void stmv(u32 a, int b, u32 v) {
    if (b == 32) wr<u32>(a, v); else if (b == 16) wr<u16>(a, (u16)v); else wr<u8>(a, (u8)v);
}

template <int B> static constexpr u32 MASK = B == 32 ? 0xFFFFFFFFu : ((1u << B) - 1);
template <int B> static constexpr u32 SIGN = 1u << (B - 1);

template <int B> static inline u32 f_add(Cpu16* p, u32 a, u32 b, u32 cin) {
    u64 full = (u64)a + b + cin;
    u32 r = (u32)full & MASK<B>;
    u32 f = szp(r, B) | ((a ^ b ^ r) & F_AF);
    if (full >> B) f |= F_CF;
    if ((a ^ r) & (b ^ r) & SIGN<B>) f |= F_OF;
    p->eflags = (p->eflags & ~F_ARITH) | f;
    return r;
}
template <int B> static inline u32 f_sub(Cpu16* p, u32 a, u32 b, u32 cin) {
    u64 full = (u64)a - b - cin;
    u32 r = (u32)full & MASK<B>;
    u32 f = szp(r, B) | ((a ^ b ^ r) & F_AF);
    if ((u64)a < (u64)b + cin) f |= F_CF;
    if ((a ^ b) & (a ^ r) & SIGN<B>) f |= F_OF;
    p->eflags = (p->eflags & ~F_ARITH) | f;
    return r;
}
template <int B> static inline u32 f_log(Cpu16* p, u32 r) {
    r &= MASK<B>;
    p->eflags = (p->eflags & ~F_ARITH) | szp(r, B);
    return r;
}
template <int B> static inline u32 alu(Cpu16* p, int op, u32 a, u32 b) {
    switch (op) {
    case 0: return f_add<B>(p, a, b, 0);
    case 1: return f_log<B>(p, a | b);
    case 2: return f_add<B>(p, a, b, p->eflags & 1);
    case 3: return f_sub<B>(p, a, b, p->eflags & 1);
    case 4: return f_log<B>(p, a & b);
    case 6: return f_log<B>(p, a ^ b);
    default: return f_sub<B>(p, a, b, 0);
    }
}
template <int B> static inline u32 f_inc(Cpu16* p, u32 a) {
    u32 cf = p->eflags & 1;
    u32 r = f_add<B>(p, a, 1, 0);
    p->eflags = (p->eflags & ~1u) | cf;
    return r;
}
template <int B> static inline u32 f_dec(Cpu16* p, u32 a) {
    u32 cf = p->eflags & 1;
    u32 r = f_sub<B>(p, a, 1, 0);
    p->eflags = (p->eflags & ~1u) | cf;
    return r;
}
static inline void set_cf_of(Cpu16* p, u32 cf, u32 of) {
    p->eflags = (p->eflags & ~(F_CF | F_OF)) | (cf ? F_CF : 0) | (of ? F_OF : 0);
}

template <int B> static u32 shift(Cpu16* p, int op, u32 v, u32 cnt) {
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
        u64 w = ((u64)(p->eflags & 1) << B) | v;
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
        u32 c0 = p->eflags & 1;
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
    p->eflags = (p->eflags & ~F_ARITH) | szp(r, B) | cf | (of ? F_OF : 0);
    return r;
}

template <int B> static u32 shiftd(Cpu16* p, bool left, u32 d, u32 s, u32 cnt) {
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
        if (left) {
            u64 w = ((u64)d << 32) | ((u64)s << 16) | d;
            w <<= cnt;
            r = (u32)(w >> 32) & 0xFFFF;
            cf = (w >> 48) & 1;
        } else {
            u64 w = ((u64)d << 32) | ((u64)s << 16) | d;
            cf = (w >> (cnt - 1)) & 1;
            r = (u32)(w >> cnt) & 0xFFFF;
        }
    }
    u32 of = ((r ^ d) >> (B - 1)) & 1;
    p->eflags = (p->eflags & ~F_ARITH) | szp(r, B) | cf | (of ? F_OF : 0);
    return r;
}


struct PreTab { bool t[256] = {}; constexpr PreTab() { for (int o : {0x26, 0x2E, 0x36, 0x3E, 0x64, 0x65, 0x66, 0x67, 0xF0, 0xF2, 0xF3}) t[o] = true; }
    constexpr bool operator[](int i) const { return t[i]; }
};
constexpr PreTab ispre;
struct Fault { u8 vec; const char* why; u32 info; };

struct SegC {
    u32 base;
    u32 lim;    // highest accessible offset
    u32 raw;    // limit as reported by lsl
    bool ok, big, code;
};

// Seg16::limit is the last valid offset; Seg16::big is the descriptor D/B bit.
static SegC lookup(u16 sel) {
    SegC s{};
    Seg16* g = (sel & ~3) ? seg_get(sel) : nullptr;
    if (!g) return s;
    s.ok = true; s.base = g->base; s.big = g->big; s.code = g->code;
    s.raw = s.lim = g->limit;
    // Win16 code is sloppy about overruns; tolerate accesses anywhere in the 64K window
    // as long as the segment is backed by memory.
    if (s.lim < 0xFFFF && s.base >= 0x10000) s.lim = 0xFFFF;
    return s;
}

struct X {
    Cpu16* c;
    u32* r;
    SegC sg[6];
    const u8* code;
    u32 ip, ip0, fall;
    u32 cmask, smask;   // 0xFFFF or ~0 for 16/32-bit code and stack segments
    bool def32;
    bool o32, a32;
    int ovr;
    u8 rep;
    u8 modrm;
    int mod, reg, rm;
    u32 off;
    int eseg;
    int cost;
    bool stop;

    [[noreturn]] __attribute__((noinline, cold)) void fault(u8 vec, const char* why, u32 info = 0) {
        throw Fault{vec, why, info};
    }
    [[noreturn]] void ud() { fault(6, "invalid or unimplemented instruction"); }

    // ---- fetch ----
    AI u8 f8() { return code[ip++]; }
    AI u32 f16() { u16 v; memcpy(&v, code + ip, 2); ip += 2; return v; }
    AI u32 f32() { u32 v; memcpy(&v, code + ip, 4); ip += 4; return v; }
    AI u32 fv() { return o32 ? f32() : f16(); }
    AI int vb() { return o32 ? 32 : 16; }
    AI u32 amask() { return a32 ? ~0u : 0xFFFFu; }

    // ---- segments ----
    void load_cs() {
        SegC& s = sg[S_CS];
        s = lookup(c->s[S_CS]);
        if (!s.ok) fault(13, "invalid code selector", c->s[S_CS]);
        code = MEM + s.base;
        def32 = s.big;
        cmask = s.big ? ~0u : 0xFFFFu;
    }
    void load_all() {
        for (int i = 0; i < 6; i++) if (i != S_CS) sg[i] = lookup(c->s[i]);
        smask = sg[S_SS].big ? ~0u : 0xFFFFu;
    }
    void setseg(int i, u32 v) {
        u16 sel = (u16)v;
        if (sel == c->s[i] && sg[i].ok) return;
        SegC s = lookup(sel);
        if (!s.ok && (sel & ~3)) fault(13, "invalid selector load", sel);
        if (!s.ok && i == S_SS) fault(13, "null stack selector", sel);
        c->s[i] = sel; sg[i] = s;
        if (i == S_SS) smask = s.big ? ~0u : 0xFFFFu;
    }
    AI u32 lin(int i, u32 o, u32 n = 1) {
        const SegC& s = sg[i];
        if (__builtin_expect(!s.ok || o > s.lim || s.lim - o < n - 1, 0)) seg_fault(i, o);
        return s.base + o;
    }
    [[noreturn]] __attribute__((noinline, cold)) void seg_fault(int i, u32 o) {
        fault(i == S_SS ? 12 : 13, sg[i].ok ? "segment limit exceeded" : "access through null selector", (u32)c->s[i] << 16 | (o & 0xFFFF));
    }

    // ---- modrm ----
    AI void mrm() {
        modrm = f8();
        mod = modrm >> 6; reg = (modrm >> 3) & 7; rm = modrm & 7;
        if (mod == 3) return;
        u32 a; int ds = S_DS;
        if (!a32) {
            switch (rm) {
            case 0: a = r[EBX] + r[ESI]; break;
            case 1: a = r[EBX] + r[EDI]; break;
            case 2: a = r[EBP] + r[ESI]; ds = S_SS; break;
            case 3: a = r[EBP] + r[EDI]; ds = S_SS; break;
            case 4: a = r[ESI]; break;
            case 5: a = r[EDI]; break;
            case 6: if (mod == 0) a = f16(); else { a = r[EBP]; ds = S_SS; } break;
            default: a = r[EBX]; break;
            }
            if (mod == 1) a += (s8)f8();
            else if (mod == 2) a += f16();
            a &= 0xFFFF;
        } else {
            int b = rm;
            if (rm == 4) {
                u8 sib = f8();
                int idx = (sib >> 3) & 7; b = sib & 7;
                a = idx == 4 ? 0 : r[idx] << (sib >> 6);
            } else a = 0;
            if (b == 5 && mod == 0) a += f32();
            else { a += r[b]; if (b == ESP || b == EBP) ds = S_SS; }
            if (mod == 1) a += (s8)f8();
            else if (mod == 2) a += f32();
        }
        off = a;
        eseg = ovr >= 0 ? ovr : ds;
    }
    AI u32 M(u32 n) { return lin(eseg, off, n); }
    template <int B> AI u32 getE() { return mod == 3 ? getr<B>(c, rm) : ldm<B>(M(B / 8)); }
    template <int B> AI void setE(u32 v) { if (mod == 3) setr<B>(c, rm, v); else stm<B>(M(B / 8), v); }
    template <int B> AI u32 getG() { return getr<B>(c, reg); }
    template <int B> AI void setG(u32 v) { setr<B>(c, reg, v); }
    template <int B> AI u32 imm() {
        if constexpr (B == 8) return f8();
        else if constexpr (B == 16) return f16();
        else return f32();
    }
    u32 getEv(int b) { return mod == 3 ? getrv(c, rm, b) : ldmv(M(b / 8), b); }
    void setEv(int b, u32 v) { if (mod == 3) setrv(c, rm, b, v); else stmv(M(b / 8), b, v); }

    // ---- stack ----
    AI u32 sp() { return r[ESP] & smask; }
    AI void setsp(u32 v) { r[ESP] = (r[ESP] & ~smask) | (v & smask); }
    void push(u32 v) {
        u32 n = o32 ? 4 : 2, s = (sp() - n) & smask;
        stmv(lin(S_SS, s, n), n * 8, v);
        setsp(s);
    }
    u32 peek(u32 k = 0) { u32 n = o32 ? 4 : 2; return ldmv(lin(S_SS, (sp() + k) & smask, n), n * 8); }
    u32 pop() { u32 v = peek(); setsp(sp() + (o32 ? 4 : 2)); return v; }

    // ---- control flow ----
    AI void jump(u32 t) {
        fall = ip; ip = t & cmask;
        if (__builtin_expect(ip > sg[S_CS].lim, 0)) { ip = ip0; fault(13, "jump beyond code segment", t); }
    }
    void far_jump(u16 sel, u32 t) {
        fall = ip;
        if (trap16_sel && sel == trap16_sel) { c->s[S_CS] = sel; ip = t; stop = true; return; }
        SegC s = lookup(sel);
        if (!s.ok) fault(13, "far transfer to invalid selector", sel);
        c->s[S_CS] = sel; sg[S_CS] = s;
        code = MEM + s.base; def32 = s.big; cmask = s.big ? ~0u : 0xFFFFu;
        ip = t & cmask;
        if (ip > s.lim) fault(13, "far transfer beyond code segment", t);
    }
    void far_call(u16 sel, u32 t) {
        if (!(trap16_sel && sel == trap16_sel) && !lookup(sel).ok) fault(13, "far call to invalid selector", sel);
        push(c->s[S_CS]); push(ip & cmask);
        far_jump(sel, t);
    }
    void set_flags(u32 v) {
        u32 m = x86::F_USER | F_IF | F_TF;
        if (!o32) m &= 0xFFFF;
        c->eflags = (c->eflags & ~m) | (v & m) | 2;
    }
    // Software interrupt or trap. ip is the resume address.
    bool softint(u8 n) {
        if (!cpu16_int) return false;
        fall = ip;
        c->eip = ip & cmask;
        if (!cpu16_int(c, n)) return false;
        resync();
        return true;
    }
    void resync() {
        ip = c->eip;
        load_all();
        if (trap16_sel && c->s[S_CS] == trap16_sel) stop = true;
        else { load_cs(); if (ip > sg[S_CS].lim) fault(13, "ip beyond code segment", ip); }
    }

    // ---- groups ----
    template <int B> void alu_rm(int op, int form) {
        mrm();
        if (form == 0) { u32 v = alu<B>(c, op, getE<B>(), getG<B>()); if (op != 7) setE<B>(v); }
        else { u32 v = alu<B>(c, op, getG<B>(), getE<B>()); if (op != 7) setG<B>(v); }
    }
    template <int B> void alu_acc(int op) { u32 v = alu<B>(c, op, getr<B>(c, 0), imm<B>()); if (op != 7) setr<B>(c, 0, v); }
    template <int B> void grp1(bool sx) {
        mrm();
        u32 i = sx ? ((u32)(s32)(s8)f8() & MASK<B>) : imm<B>();
        u32 v = alu<B>(c, reg, getE<B>(), i);
        if (reg != 7) setE<B>(v);
    }
    template <int B> void grp2(int kind) {
        mrm();
        u32 cnt = kind == 0 ? f8() : kind == 1 ? 1 : (r[ECX] & 0xFF);
        u32 v = getE<B>();
        if (cnt & 31) setE<B>(shift<B>(c, reg, v, cnt));
    }
    template <int B> void grp3() {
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
            c->eflags = (c->eflags & ~F_ARITH) | szp(lo, B) | (hi ? (F_CF | F_OF) : 0);
            break;
        }
        case 5: {
            s64 v = (s64)(S)getr<B>(c, EAX) * (s64)(S)getE<B>();
            u32 lo = (u32)v & MASK<B>, hi = (u32)(v >> B) & MASK<B>;
            if (B == 8) setr<16>(c, EAX, (u32)v); else { setr<B>(c, EAX, lo); setr<B>(c, EDX, hi); }
            c->eflags = (c->eflags & ~F_ARITH) | szp(lo, B) | (v != (s64)(S)lo ? (F_CF | F_OF) : 0);
            break;
        }
        case 6: {
            u32 v = getE<B>();
            if (!v) fault(0, "divide by zero");
            u64 n = B == 8 ? getr<16>(c, EAX) : (((u64)getr<B>(c, EDX) << B) | getr<B>(c, EAX));
            u64 q = n / v, rem = n % v;
            if (q > MASK<B>) fault(0, "divide overflow");
            if (B == 8) setr<16>(c, EAX, (u32)(q | (rem << 8)));
            else { setr<B>(c, EAX, (u32)q); setr<B>(c, EDX, (u32)rem); }
            c->eflags = (c->eflags & ~F_ARITH) | szp((u32)q, B);
            break;
        }
        default: {
            s64 v = (S)getE<B>();
            if (!v) fault(0, "divide by zero");
            s64 n;
            if (B == 8) n = (s16)getr<16>(c, EAX);
            else if (B == 16) n = (s32)((getr<16>(c, EDX) << 16) | getr<16>(c, EAX));
            else n = (s64)(((u64)r[EDX] << 32) | r[EAX]);
            if (n == INT64_MIN && v == -1) fault(0, "divide overflow");
            s64 q = n / v, rem = n % v;
            if (q != (s64)(S)q) fault(0, "divide overflow");
            if (B == 8) setr<16>(c, EAX, ((u32)q & 0xFF) | (((u32)rem & 0xFF) << 8));
            else { setr<B>(c, EAX, (u32)q); setr<B>(c, EDX, (u32)rem); }
            c->eflags = (c->eflags & ~F_ARITH) | szp((u32)q & MASK<B>, B);
            break;
        }
        }
    }
    template <int B> u32 imul2(u32 a, u32 b) {
        using S = typename Tr<B>::S;
        s64 v = (s64)(S)a * (s64)(S)b;
        u32 lo = (u32)v & MASK<B>;
        c->eflags = (c->eflags & ~F_ARITH) | szp(lo, B) | (v != (s64)(S)lo ? (F_CF | F_OF) : 0);
        return lo;
    }

    template <int B> void strop(u8 op) {
        constexpr u32 N = B / 8;
        const u32 step = (c->eflags & F_DF) ? (u32)-N : N, m = amask();
        int kind = (op >> 1) & 7;  // 2 movs 3 cmps 5 stos 6 lods 7 scas; 0x6C.. -> 6,7 handled below
        bool io = op < 0x70;
        if (io) kind = (op & 2) ? 9 : 8;
        int ss = ovr >= 0 ? ovr : S_DS;
        u32 count = rep ? (r[ECX] & m) : 1;
        if (!count) return;
        const u32 LIMIT = 0x4000;
        u32 n = count > LIMIT ? LIMIT : count, done = 0;
        auto adv = [&](int i) { r[i] = (r[i] & ~m) | ((r[i] + step) & m); };
        auto src = [&]() { return lin(ss, r[ESI] & m, N); };
        auto dst = [&]() { return lin(S_ES, r[EDI] & m, N); };
        bool fin = false;
        if (rep && n > 8 && !(c->eflags & F_DF) && (kind == 2 || kind == 5)) {
            u32 bytes = n * N, d = r[EDI] & m, s = r[ESI] & m;
            auto fits = [&](int g, u32 o) { return sg[g].ok && (u64)o + bytes - 1 <= sg[g].lim && (u64)o + bytes <= (u64)m + 1; };
            if (fits(S_ES, d) && (kind == 5 || fits(ss, s))) {
                u32 dl = sg[S_ES].base + d, sl = sg[ss].base + s;
                if (kind == 5) {
                    u32 v = getr<B>(c, 0);
                    if (B == 8) memset(MEM + dl, v, bytes);
                    else for (u32 i = 0; i < n; i++) stm<B>(dl + i * N, v);
                    done = n;
                } else if (dl <= sl || dl >= sl + bytes) {
                    memmove(MEM + dl, MEM + sl, bytes);
                    r[ESI] = (r[ESI] & ~m) | ((s + bytes) & m);
                    done = n;
                }
                if (done) r[EDI] = (r[EDI] & ~m) | ((d + bytes) & m);
            }
        }
        while (done < n) {
            switch (kind) {
            case 2: stm<B>(dst(), ldm<B>(src())); adv(ESI); adv(EDI); break;
            case 3: f_sub<B>(c, ldm<B>(src()), ldm<B>(dst()), 0); adv(ESI); adv(EDI); break;
            case 5: stm<B>(dst(), getr<B>(c, EAX)); adv(EDI); break;
            case 6: setr<B>(c, EAX, ldm<B>(src())); adv(ESI); break;
            case 7: f_sub<B>(c, getr<B>(c, EAX), ldm<B>(dst()), 0); adv(EDI); break;
            case 8: stm<B>(dst(), x86::port_in(r[EDX] & 0xFFFF, N)); adv(EDI); break;
            default: x86::port_out(r[EDX] & 0xFFFF, N, ldm<B>(src())); adv(ESI); break;
            }
            done++;
            if (rep) {
                r[ECX] = (r[ECX] & ~m) | ((count - done) & m);
                if ((kind == 3 || kind == 7) && ((rep == 0xF3) != !!(c->eflags & F_ZF))) { fin = true; break; }
            }
        }
        cost = 1 + done / 4;
        if (rep) {
            r[ECX] = (r[ECX] & ~m) | ((count - done) & m);
            if (!fin && count > done) { fall = ip; ip = ip0; }
        }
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
        c->eflags = (c->eflags & ~1u) | ((v & mk) ? 1 : 0);
        switch (kind) {
        case 1: setE<B>(v | mk); break;
        case 2: setE<B>(v & ~mk); break;
        case 3: setE<B>(v ^ mk); break;
        }
    }
    template <int B> void bscan(bool rev) {
        mrm();
        u32 v = getE<B>();
        if (!v) { c->eflags |= F_ZF; return; }
        c->eflags &= ~F_ZF;
        setG<B>(rev ? 31 - __builtin_clz(v) : __builtin_ctz(v));
    }
    template <int B> void xadd() { mrm(); u32 a = getE<B>(), v = f_add<B>(c, a, getG<B>(), 0); setG<B>(a); setE<B>(v); }
    template <int B> void cmpxchg() {
        mrm();
        u32 acc = getr<B>(c, EAX), v = getE<B>();
        f_sub<B>(c, acc, v, 0);
        if (acc == v) setE<B>(getG<B>()); else setr<B>(c, EAX, v);
    }
    template <int B> void xchg() { mrm(); u32 a = getE<B>(), b = getG<B>(); setG<B>(a); setE<B>(b); }
    template <int B> void shd(bool left, bool cl) {
        mrm();
        u32 cnt = cl ? (r[ECX] & 0xFF) : f8(), v = getE<B>();
        if (cnt & 31) setE<B>(shiftd<B>(c, left, v, getG<B>(), cnt));
    }
    void load_far(int s) {
        mrm();
        if (mod == 3) ud();
        u32 a = M(vb() / 8 + 2), v = ldmv(a, vb());
        setseg(s, r16(a + vb() / 8));
        setrv(c, reg, vb(), v);
    }
    void zf(bool z) { c->eflags = (c->eflags & ~F_ZF) | (z ? F_ZF : 0); }

    void need_fpu() { if (!c->fpu) { static Cpu* spare; if (!spare) { spare = new Cpu; cpu_init(spare); } c->fpu = spare; } }
    void fpu(u8 op) {
        mrm();
        need_fpu();
        u32 a = 0;
        if (mod != 3) {
            static const u8 sz[8][8] = {
                {4,4,4,4,4,4,4,4}, {4,0,4,4,14,2,14,2}, {4,4,4,4,4,4,4,4}, {4,0,4,4,0,10,0,10},
                {8,8,8,8,8,8,8,8}, {8,0,8,8,94,0,94,2}, {2,2,2,2,2,2,2,2}, {2,0,2,2,10,8,10,8}};
            u32 n = sz[op - 0xD8][reg];
            if (!n) ud();
            if (o32 && (op == 0xD9 || op == 0xDD) && (reg == 4 || reg == 6)) n += 14;
            a = M(n);
        } else if (!fpu_reg_ok(op, modrm)) ud();
        x86::Priv* p = x86::P(c->fpu);
        p->flags = c->eflags;
        c->fpu->r[EAX] = r[EAX];
        x86::fpu_exec(c->fpu, sg[S_CS].base + ip0, op, modrm, a, !o32);
        c->eflags = p->flags;
        r[EAX] = c->fpu->r[EAX];
    }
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

#define SZ(fn, ...) (o32 ? fn<32>(__VA_ARGS__) : fn<16>(__VA_ARGS__))
#define SZB(op, fn, ...) ((op) & 1 ? SZ(fn, __VA_ARGS__) : fn<8>(__VA_ARGS__))

    AI void step() {
        ip0 = ip;
        o32 = a32 = def32; ovr = -1; rep = 0; cost = 1;
        u8 op = f8();
        while (__builtin_expect(ispre[op], 0)) {
            if (ip - ip0 > 15) ud();
            switch (op) {
            case 0x26: ovr = S_ES; break;
            case 0x2E: ovr = S_CS; break;
            case 0x36: ovr = S_SS; break;
            case 0x3E: ovr = S_DS; break;
            case 0x64: ovr = S_FS; break;
            case 0x65: ovr = S_GS; break;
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
        case 0x06: case 0x0E: case 0x16: case 0x1E: push(c->s[op >> 3]); break;
        case 0x07: case 0x17: case 0x1F: { u32 v = peek(); setseg(op >> 3, v); pop(); break; }
        case 0x27: case 0x2F: {
            u32 al = r[0] & 0xFF, old = al, f = 0;
            bool ocf = c->eflags & F_CF, sub = op == 0x2F;
            if ((al & 0xF) > 9 || (c->eflags & F_AF)) {
                if (sub) { if (ocf || al < 6) f |= F_CF; al = (al - 6) & 0xFF; }
                else { if (ocf || al > 0xF9) f |= F_CF; al = (al + 6) & 0xFF; }
                f |= F_AF;
            }
            if (old > 0x99 || ocf) { al = (sub ? al - 0x60 : al + 0x60) & 0xFF; f |= F_CF; }
            setr8(c, 0, al);
            c->eflags = (c->eflags & ~F_ARITH) | f | szp(al, 8);
            break;
        }
        case 0x37: case 0x3F: {
            u32 ax = r[0] & 0xFFFF, f = 0;
            if ((ax & 0xF) > 9 || (c->eflags & F_AF)) { ax = (op == 0x37 ? ax + 0x106 : ax - 0x106) & 0xFFFF; f = F_AF | F_CF; }
            setr<16>(c, 0, ax & 0xFF0F);
            c->eflags = (c->eflags & ~F_ARITH) | f | szp(ax & 0xF, 8);
            break;
        }
        case 0x40 ... 0x47:
            if (o32) r[op & 7] = f_inc<32>(c, r[op & 7]); else setr<16>(c, op & 7, f_inc<16>(c, getr<16>(c, op & 7)));
            break;
        case 0x48 ... 0x4F:
            if (o32) r[op & 7] = f_dec<32>(c, r[op & 7]); else setr<16>(c, op & 7, f_dec<16>(c, getr<16>(c, op & 7)));
            break;
        case 0x50 ... 0x57: push(r[op & 7]); break;
        case 0x58 ... 0x5F: { u32 v = pop(); setrv(c, op & 7, vb(), v); break; }
        case 0x60: { u32 s = r[ESP]; for (int i = 0; i < 8; i++) push(i == ESP ? s : r[i]); break; }
        case 0x61: for (int i = 7; i >= 0; i--) { u32 v = pop(); if (i != ESP) setrv(c, i, vb(), v); } break;
        case 0x62: {
            mrm(); if (mod == 3) ud();
            u32 a = M(vb() / 4); s32 v, lo, hi;
            if (o32) { v = r[reg]; lo = r32(a); hi = r32(a + 4); }
            else { v = (s16)r[reg]; lo = (s16)r16(a); hi = (s16)r16(a + 2); }
            if (v < lo || v > hi) fault(5, "bound range exceeded");
            break;
        }
        case 0x63: {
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
        case 0x70 ... 0x7F: { s32 rel = (s8)f8(); if (cond(c->eflags, op & 15)) jump(ip + rel); break; }
        case 0x80: case 0x82: grp1<8>(false); break;
        case 0x81: SZ(grp1, false); break;
        case 0x83: SZ(grp1, true); break;
        case 0x84: mrm(); f_log<8>(c, getE<8>() & getG<8>()); break;
        case 0x85: mrm(); if (o32) f_log<32>(c, getE<32>() & getG<32>()); else f_log<16>(c, getE<16>() & getG<16>()); break;
        case 0x86: case 0x87: SZB(op, xchg); break;
        case 0x88: mrm(); setE<8>(getG<8>()); break;
        case 0x89: mrm(); setEv(vb(), r[reg]); break;
        case 0x8A: mrm(); setG<8>(getE<8>()); break;
        case 0x8B: mrm(); setrv(c, reg, vb(), getEv(vb())); break;
        case 0x8C:
            mrm(); if (reg > 5) ud();
            if (mod == 3) setrv(c, rm, vb(), c->s[reg]); else setE<16>(c->s[reg]);
            break;
        case 0x8D: mrm(); if (mod == 3) ud(); setrv(c, reg, vb(), off); break;
        case 0x8E: mrm(); if (reg > 5 || reg == S_CS) ud(); setseg(reg, getE<16>()); break;
        case 0x8F: {
            if ((code[ip] >> 3) & 7) ud();
            u32 v = pop();
            mrm(); setEv(vb(), v);
            break;
        }
        case 0x90: case 0x9B: break;
        case 0x91 ... 0x97: { u32 a = getrv(c, 0, vb()), b = getrv(c, op & 7, vb()); setrv(c, 0, vb(), b); setrv(c, op & 7, vb(), a); break; }
        case 0x98: if (o32) r[0] = (u32)(s32)(s16)r[0]; else setr<16>(c, 0, (u32)(s32)(s8)r[0]); break;
        case 0x99: if (o32) r[EDX] = (u32)((s32)r[0] >> 31); else setr<16>(c, EDX, (r[0] & 0x8000) ? 0xFFFF : 0); break;
        case 0x9A: { u32 t = fv(); u16 s = f16(); far_call(s, t); break; }
        case 0x9C: push(c->eflags | 2); break;
        case 0x9D: set_flags(pop()); break;
        case 0x9E: c->eflags = (c->eflags & ~0xD5u) | ((r[0] >> 8) & 0xD5); break;
        case 0x9F: setr8(c, 4, (c->eflags & 0xD5) | 2); break;
        case 0xA0 ... 0xA3: {
            int b = (op & 1) ? vb() : 8;
            u32 a = lin(ovr >= 0 ? ovr : S_DS, a32 ? f32() : f16(), b / 8);
            if (op & 2) stmv(a, b, getrv(c, 0, b)); else setrv(c, 0, b, ldmv(a, b));
            break;
        }
        case 0xA4 ... 0xA7: case 0xAA ... 0xAF: SZB(op, strop, op); break;
        case 0xA8: f_log<8>(c, r[0] & f8()); break;
        case 0xA9: if (o32) f_log<32>(c, r[0] & f32()); else f_log<16>(c, r[0] & f16()); break;
        case 0xB0 ... 0xB7: setr8(c, op & 7, f8()); break;
        case 0xB8 ... 0xBF: setrv(c, op & 7, vb(), fv()); break;
        case 0xC0: case 0xC1: SZB(op, grp2, 0); break;
        case 0xD0 ... 0xD3: SZB(op, grp2, (op & 2) ? 2 : 1); break;
        case 0xC2: { u32 n = f16(), t = pop(); setsp(sp() + n); jump(t); break; }
        case 0xC3: jump(pop()); break;
        case 0xC4: load_far(S_ES); break;
        case 0xC5: load_far(S_DS); break;
        case 0xC6: mrm(); if (reg) ud(); setE<8>(f8()); break;
        case 0xC7: mrm(); if (reg) ud(); setEv(vb(), fv()); break;
        case 0xC8: {
            u32 sz = f16(), n = vb() / 8; int lvl = f8() & 31;
            push(r[EBP]);
            u32 frame = sp();
            if (lvl) {
                u32 bp = r[EBP];
                for (int i = 1; i < lvl; i++) { bp = (bp - n) & smask; push(ldmv(lin(S_SS, bp, n), vb())); }
                push(frame);
            }
            setrv(c, EBP, vb(), frame);
            setsp(sp() - sz);
            break;
        }
        case 0xC9: setsp(r[EBP]); { u32 v = pop(); setrv(c, EBP, vb(), v); } break;
        case 0xCA: case 0xCB: {
            u32 n = op == 0xCA ? f16() : 0, w = vb() / 8;
            u32 t = peek(), s = peek(w);
            far_jump((u16)s, t);
            setsp(sp() + 2 * w + n);
            break;
        }
        case 0xCC: if (!softint(3)) fault(3, "int3 breakpoint", 0); break;
        case 0xCD: { u8 n = f8(); if (!softint(n)) fault(n, "unhandled software interrupt", n); break; }
        case 0xCE: if ((c->eflags & F_OF) && !softint(4)) fault(4, "into overflow", 4); break;
        case 0xCF: {
            u32 w = vb() / 8, t = peek(), s = peek(w), f = peek(2 * w);
            far_jump((u16)s, t);
            setsp(sp() + 3 * w);
            set_flags(f);
            break;
        }
        case 0xD4: {
            u32 b = f8(); if (!b) fault(0, "divide by zero (aam)");
            u32 al = r[0] & 0xFF;
            setr<16>(c, 0, ((al / b) << 8) | (al % b));
            c->eflags = (c->eflags & ~F_ARITH) | szp(al % b, 8);
            break;
        }
        case 0xD5: {
            u32 b = f8(), al = ((r[0] & 0xFF) + ((r[0] >> 8) & 0xFF) * b) & 0xFF;
            setr<16>(c, 0, al);
            c->eflags = (c->eflags & ~F_ARITH) | szp(al, 8);
            break;
        }
        case 0xD6: setr8(c, 0, (c->eflags & 1) ? 0xFF : 0); break;
        case 0xD7: setr8(c, 0, r8(lin(ovr >= 0 ? ovr : S_DS, (r[EBX] + (r[0] & 0xFF)) & amask()))); break;
        case 0xD8 ... 0xDF: fpu(op); break;
        case 0xE0 ... 0xE3: {
            s32 rel = (s8)f8();
            u32 m = amask(), cnt = r[ECX] & m;
            bool t;
            if (op == 0xE3) t = cnt == 0;
            else {
                cnt = (cnt - 1) & m;
                r[ECX] = (r[ECX] & ~m) | cnt;
                t = cnt != 0;
                if (op == 0xE0) t = t && !(c->eflags & F_ZF);
                if (op == 0xE1) t = t && (c->eflags & F_ZF);
            }
            if (t) jump(ip + rel);
            break;
        }
        case 0xE4: case 0xE5: case 0xEC: case 0xED: {
            u32 port = op < 0xEC ? f8() : r[EDX] & 0xFFFF; int b = (op & 1) ? vb() : 8;
            setrv(c, 0, b, x86::port_in(port, b / 8));
            break;
        }
        case 0xE6: case 0xE7: case 0xEE: case 0xEF: {
            u32 port = op < 0xEC ? f8() : r[EDX] & 0xFFFF; int b = (op & 1) ? vb() : 8;
            x86::port_out(port, b / 8, getrv(c, 0, b));
            break;
        }
        case 0xE8: { u32 rel = fv(); push(ip & cmask); jump(ip + rel); break; }
        case 0xE9: { u32 rel = fv(); jump(ip + rel); break; }
        case 0xEA: { u32 t = fv(); u16 s = f16(); far_jump(s, t); break; }
        case 0xEB: { s32 rel = (s8)f8(); jump(ip + rel); break; }
        case 0xF5: c->eflags ^= F_CF; break;
        case 0xF6: case 0xF7: SZB(op, grp3); break;
        case 0xF8: c->eflags &= ~F_CF; break;
        case 0xF9: c->eflags |= F_CF; break;
        case 0xFA: c->eflags &= ~F_IF; break;
        case 0xFB: c->eflags |= F_IF; break;
        case 0xFC: c->eflags &= ~F_DF; break;
        case 0xFD: c->eflags |= F_DF; break;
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
                u32 a = M(vb() / 8 + 2), t = ldmv(a, vb()); u16 s = r16(a + vb() / 8);
                if (reg == 3) far_call(s, t); else far_jump(s, t);
                break;
            }
            if (reg == 7) ud();
            u32 v = getEv(vb());
            switch (reg) {
            case 0: setEv(vb(), o32 ? f_inc<32>(c, v) : f_inc<16>(c, v)); break;
            case 1: setEv(vb(), o32 ? f_dec<32>(c, v) : f_dec<16>(c, v)); break;
            case 2: push(ip & cmask); jump(v); break;
            case 4: jump(v); break;
            default: push(v); break;
            }
            break;
        }
        case 0x0F: two(); break;
        default: ud();
        }
    }

    __attribute__((noinline)) void two() {
        u8 o2 = f8();
        switch (o2) {
        case 0x00:
            mrm();
            switch (reg) {
            case 0: case 1: { u32 v = reg ? 0x28 : 0x88; if (mod == 3) setrv(c, rm, vb(), v); else setE<16>(v); break; }
            case 4: zf(lookup(getE<16>()).ok); break;
            case 5: { SegC s = lookup(getE<16>()); zf(s.ok && !s.code); break; }
            default: ud();
            }
            break;
        case 0x01:
            mrm();
            if (reg < 2 && mod != 3) { u32 a = M(6); w16(a, reg ? 0x7FF : 0xFFF); w32(a + 2, reg ? 0x8003F400 : 0x8003F000); }
            else if (reg == 4) { if (mod == 3) setrv(c, rm, vb(), 0x8005003B); else setE<16>(0x3B); }
            else ud();
            break;
        case 0x02: case 0x03: {
            mrm();
            u16 sel = getE<16>();
            SegC s = lookup(sel);
            zf(s.ok);
            if (!s.ok) break;
            u32 v = s.raw;
            if (o2 == 2) {
                v = s.code ? 0xFB00 : 0xF300;
                if (s.big) v |= 0x400000;
                if (s.raw > 0xFFFFF) v |= 0x800000;
            }
            setrv(c, reg, vb(), v);
            break;
        }
        case 0x06: break;  // clts
        case 0x31: { u64 t = x86::tsc_now(); r[EAX] = (u32)t; r[EDX] = (u32)(t >> 32); break; }
        case 0x40 ... 0x4F: { mrm(); u32 v = getEv(vb()); if (cond(c->eflags, o2 & 15)) setrv(c, reg, vb(), v); break; }
        case 0x80 ... 0x8F: { u32 rel = fv(); if (cond(c->eflags, o2 & 15)) jump(ip + rel); break; }
        case 0x90 ... 0x9F: mrm(); setE<8>(cond(c->eflags, o2 & 15)); break;
        case 0xA0: push(c->s[S_FS]); break;
        case 0xA1: { u32 v = peek(); setseg(S_FS, v); pop(); break; }
        case 0xA8: push(c->s[S_GS]); break;
        case 0xA9: { u32 v = peek(); setseg(S_GS, v); pop(); break; }
        case 0xA2:
            if (r[EAX] == 0) { r[EAX] = 1; memcpy(&r[EBX], "Genu", 4); memcpy(&r[EDX], "ineI", 4); memcpy(&r[ECX], "ntel", 4); }
            else if (r[EAX] == 1) { r[EAX] = 0x480; r[EBX] = r[ECX] = 0; r[EDX] = 0x11; }
            else r[EAX] = r[EBX] = r[ECX] = r[EDX] = 0;
            break;
        case 0xA3: SZ(bitop, 0, false); break;
        case 0xAB: SZ(bitop, 1, false); break;
        case 0xB3: SZ(bitop, 2, false); break;
        case 0xBB: SZ(bitop, 3, false); break;
        case 0xBA: { int k = (code[ip] >> 3) & 7; if (k < 4) ud(); SZ(bitop, k - 4, true); break; }
        case 0xA4: case 0xA5: case 0xAC: case 0xAD: SZ(shd, o2 < 0xAC, o2 & 1); break;
        case 0xAF: mrm(); setrv(c, reg, vb(), SZ(imul2, getrv(c, reg, vb()), getEv(vb()))); break;
        case 0xB0: case 0xB1: SZB(o2, cmpxchg); break;
        case 0xB2: load_far(S_SS); break;
        case 0xB4: load_far(S_FS); break;
        case 0xB5: load_far(S_GS); break;
        case 0xB6: mrm(); setrv(c, reg, vb(), getE<8>()); break;
        case 0xB7: mrm(); setrv(c, reg, vb(), getE<16>()); break;
        case 0xBE: mrm(); setrv(c, reg, vb(), (u32)(s32)(s8)getE<8>()); break;
        case 0xBF: mrm(); setrv(c, reg, vb(), (u32)(s32)(s16)getE<16>()); break;
        case 0xBC: case 0xBD: SZ(bscan, o2 & 1); break;
        case 0xC0: case 0xC1: SZB(o2, xadd); break;
        case 0xC8 ... 0xCF:
            if (o32) r[o2 & 7] = __builtin_bswap32(r[o2 & 7]); else setr<16>(c, o2 & 7, 0);
            break;
        case 0x77: { need_fpu(); auto* p = x86::P(c->fpu); p->tags = p->top = p->exact_mask = 0; break; }
        default:
            if (o32 == def32 && !rep && x86::mmx_is(o2)) {
                need_fpu(); mrm();
                u8 im = 0; u32 a = 0;
                if (o2 >= 0x71 && o2 <= 0x73) { if (mod != 3) ud(); im = f8(); }
                if (mod != 3) a = M(o2 <= 0x62 || o2 == 0x6E || o2 == 0x7E ? 4 : 8);
                memcpy(c->fpu->r, r, 32);
                if (!x86::mmx_exec(c->fpu, o2, modrm, a, im)) ud();
                memcpy(r, c->fpu->r, 32);
                break;
            }
            ud();
        }
    }
};

[[noreturn]] void die(X& x, const Fault& f) {
    Cpu16* c = x.c;
    char buf[64] = "";
    if (x.sg[S_CS].ok) for (int i = 0, n = 0; i < 10; i++) n += snprintf(buf + n, sizeof buf - n, "%02x ", x.code[x.ip0 + i]);
    c->eip = x.ip0;
    fatal("cpu16: %s (vec %02x info %x) at %04x:%04x bytes: %s\n ax=%08x cx=%08x dx=%08x bx=%08x sp=%08x bp=%08x si=%08x di=%08x\n es=%04x cs=%04x ss=%04x ds=%04x fs=%04x gs=%04x fl=%x",
          f.why, f.vec, f.info, c->s[S_CS], x.ip0, buf, c->r[0], c->r[1], c->r[2], c->r[3], c->r[4], c->r[5], c->r[6], c->r[7],
          c->s[0], c->s[1], c->s[2], c->s[3], c->s[4], c->s[5], c->eflags);
}

}  // namespace

int cpu16_run(Cpu16* c, s64 budget) {
    if (trap16_sel && c->s[S_CS] == trap16_sel) return c->eip / 4;
    X x;
    x.c = c; x.r = c->r; x.ip = x.ip0 = c->eip; x.stop = false; x.code = nullptr;
    s64 left = budget;
    try {
        x.resync();
        while (!x.stop && left > 0) {
            x.step();
            left -= x.cost;
        }
    } catch (const Fault& f) { die(x, f); }
    c->eip = x.stop ? x.ip : x.ip & x.cmask;
    x86::g_icount += budget - left;
    return x.stop ? (int)(x.ip / 4) : CPU_BUDGET;
}

// Test hook: executes one instruction and returns its length, or -1 - vector on a fault.
// `partial` receives the length decoded so far when a fault follows a complete instruction.
int cpu16_probe(Cpu16* c, int* partial) {
    X x;
    x.c = c; x.r = c->r; x.ip = x.ip0 = c->eip; x.stop = false; x.code = nullptr; x.fall = ~0u;
    try { x.resync(); x.step(); } catch (const Fault& f) { if (partial) *partial = x.ip - x.ip0; return -1 - f.vec; }
    c->eip = x.stop ? x.ip : x.ip & x.cmask;
    return (x.fall != ~0u ? x.fall : x.ip) - x.ip0;
}
