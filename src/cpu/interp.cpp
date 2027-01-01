// x86-32 interpreter.
#include "internal.h"
#include <cstdio>
#include <cstdlib>

namespace x86 {

u8 parity_tab[256];

namespace {
struct ParityInit {
    ParityInit() {
        for (int i = 0; i < 256; i++) parity_tab[i] = (__builtin_popcount(i) & 1) ? 0 : F_PF;
    }
} parity_init;
}

[[noreturn]] void bad_insn(Cpu* c, u32 eip, const char* why) {
    char buf[64];
    int n = 0;
    if (eip >= 0x10000 && eip < 0xFFFFFFF0u)
        for (int i = 0; i < 12; i++) n += snprintf(buf + n, sizeof buf - n, "%02x ", MEM[eip + i]);
    else buf[0] = 0;
    fatal("cpu: %s at eip=%08x bytes: %s\n eax=%08x ecx=%08x edx=%08x ebx=%08x esp=%08x ebp=%08x esi=%08x edi=%08x",
          why, eip, buf, c->r[0], c->r[1], c->r[2], c->r[3], c->r[4], c->r[5], c->r[6], c->r[7]);
}

template <int B> struct Tr;
template <> struct Tr<8> { using U = u8; using S = s8; };
template <> struct Tr<16> { using U = u16; using S = s16; };
template <> struct Tr<32> { using U = u32; using S = s32; };

static inline u32 getr8(Cpu* c, int i) { return i < 4 ? (c->r[i] & 0xFF) : ((c->r[i - 4] >> 8) & 0xFF); }
static inline void setr8(Cpu* c, int i, u32 v) {
    if (i < 4) c->r[i] = (c->r[i] & ~0xFFu) | (v & 0xFF);
    else c->r[i - 4] = (c->r[i - 4] & ~0xFF00u) | ((v & 0xFF) << 8);
}
template <int B> static inline u32 getr(Cpu* c, int i) {
    if constexpr (B == 8) return getr8(c, i);
    else if constexpr (B == 16) return c->r[i] & 0xFFFF;
    else return c->r[i];
}
template <int B> static inline void setr(Cpu* c, int i, u32 v) {
    if constexpr (B == 8) setr8(c, i, v);
    else if constexpr (B == 16) c->r[i] = (c->r[i] & 0xFFFF0000u) | (v & 0xFFFF);
    else c->r[i] = v;
}
template <int B> static inline u32 ldm(u32 a) { return rd<typename Tr<B>::U>(a); }
template <int B> static inline void stm(u32 a, u32 v) { W<typename Tr<B>::U>(a, (typename Tr<B>::U)v); }

static inline u32 getrv(Cpu* c, int i, int b) { return b == 32 ? c->r[i] : b == 16 ? getr<16>(c, i) : getr8(c, i); }
static inline void setrv(Cpu* c, int i, int b, u32 v) {
    if (b == 32) c->r[i] = v; else if (b == 16) setr<16>(c, i, v); else setr8(c, i, v);
}
static inline u32 ldmv(u32 a, int b) { return b == 32 ? r32(a) : b == 16 ? r16(a) : r8(a); }
static inline void stmv(u32 a, int b, u32 v) {
    if (b == 32) W<u32>(a, v); else if (b == 16) W<u16>(a, (u16)v); else W<u8>(a, (u8)v);
}

template <int B> static constexpr u32 MASK = B == 32 ? 0xFFFFFFFFu : ((1u << B) - 1);
template <int B> static constexpr u32 SIGN = 1u << (B - 1);

template <int B> static inline u32 f_add(Priv* p, u32 a, u32 b, u32 cin) {
    u64 full = (u64)a + b + cin;
    u32 r = (u32)full & MASK<B>;
    u32 f = szp(r, B) | ((a ^ b ^ r) & F_AF);
    if (full >> B) f |= F_CF;
    if ((a ^ r) & (b ^ r) & SIGN<B>) f |= F_OF;
    p->flags = (p->flags & ~F_ARITH) | f;
    return r;
}
template <int B> static inline u32 f_sub(Priv* p, u32 a, u32 b, u32 cin) {
    u64 full = (u64)a - b - cin;
    u32 r = (u32)full & MASK<B>;
    u32 f = szp(r, B) | ((a ^ b ^ r) & F_AF);
    if ((u64)a < (u64)b + cin) f |= F_CF;
    if ((a ^ b) & (a ^ r) & SIGN<B>) f |= F_OF;
    p->flags = (p->flags & ~F_ARITH) | f;
    return r;
}
template <int B> static inline u32 f_log(Priv* p, u32 r) {
    r &= MASK<B>;
    p->flags = (p->flags & ~F_ARITH) | szp(r, B);
    return r;
}
template <int B> static inline u32 alu(Priv* p, int op, u32 a, u32 b) {
    switch (op) {
    case 0: return f_add<B>(p, a, b, 0);
    case 1: return f_log<B>(p, a | b);
    case 2: return f_add<B>(p, a, b, p->flags & 1);
    case 3: return f_sub<B>(p, a, b, p->flags & 1);
    case 4: return f_log<B>(p, a & b);
    case 6: return f_log<B>(p, a ^ b);
    default: return f_sub<B>(p, a, b, 0);
    }
}
template <int B> static inline u32 f_inc(Priv* p, u32 a) {
    u32 cf = p->flags & 1;
    u32 r = f_add<B>(p, a, 1, 0);
    p->flags = (p->flags & ~1u) | cf;
    return r;
}
template <int B> static inline u32 f_dec(Priv* p, u32 a) {
    u32 cf = p->flags & 1;
    u32 r = f_sub<B>(p, a, 1, 0);
    p->flags = (p->flags & ~1u) | cf;
    return r;
}
static inline void set_cf_of(Priv* p, u32 cf, u32 of) {
    p->flags = (p->flags & ~(F_CF | F_OF)) | (cf ? F_CF : 0) | (of ? F_OF : 0);
}

template <int B> static u32 shift(Priv* p, int op, u32 v, u32 cnt) {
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
        u64 w = ((u64)(p->flags & 1) << B) | v;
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
        u32 c0 = p->flags & 1;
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
    p->flags = (p->flags & ~F_ARITH) | szp(r, B) | cf | (of ? F_OF : 0);
    return r;
}

template <int B> static u32 shiftd(Priv* p, bool left, u32 d, u32 s, u32 cnt) {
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
    p->flags = (p->flags & ~F_ARITH) | szp(r, B) | cf | (of ? F_OF : 0);
    return r;
}

struct Dec {
    Cpu* c;
    u32 ip;
    u32 segb;
    bool a16;
    u8 modrm;
    int mod, reg, rm;
    u32 ea;
    u32 off;
    inline u8 f8() { return MEM[ip++]; }
    inline u16 f16() { u16 v = r16(ip); ip += 2; return v; }
    inline u32 f32() { u32 v = r32(ip); ip += 4; return v; }
    void mrm() {
        modrm = f8();
        mod = modrm >> 6; reg = (modrm >> 3) & 7; rm = modrm & 7;
        if (mod == 3) return;
        u32* r = c->r;
        u32 a;
        if (__builtin_expect(a16, 0)) {
            switch (rm) {
            case 0: a = r[EBX] + r[ESI]; break;
            case 1: a = r[EBX] + r[EDI]; break;
            case 2: a = r[EBP] + r[ESI]; break;
            case 3: a = r[EBP] + r[EDI]; break;
            case 4: a = r[ESI]; break;
            case 5: a = r[EDI]; break;
            case 6: a = mod == 0 ? f16() : r[EBP]; break;
            default: a = r[EBX]; break;
            }
            if (mod == 1) a += (s8)f8();
            else if (mod == 2) a += f16();
            a &= 0xFFFF;
        } else {
            if (rm == 4) {
                u8 sib = f8();
                int idx = (sib >> 3) & 7, b = sib & 7;
                a = idx == 4 ? 0 : r[idx] << (sib >> 6);
                if (b == 5 && mod == 0) a += f32();
                else a += r[b];
            } else if (rm == 5 && mod == 0) a = f32();
            else a = r[rm];
            if (mod == 1) a += (s8)f8();
            else if (mod == 2) a += f32();
        }
        off = a;
        ea = a + segb;
    }
    template <int B> inline u32 getE() { return mod == 3 ? getr<B>(c, rm) : ldm<B>(ea); }
    template <int B> inline void setE(u32 v) { if (mod == 3) setr<B>(c, rm, v); else stm<B>(ea, v); }
    template <int B> inline u32 getG() { return getr<B>(c, reg); }
    template <int B> inline void setG(u32 v) { setr<B>(c, reg, v); }
    template <int B> inline u32 imm() {
        if constexpr (B == 8) return f8();
        else if constexpr (B == 16) return f16();
        else return f32();
    }
};

static inline void push32(Cpu* c, u32 v) { c->r[ESP] -= 4; W<u32>(c->r[ESP], v); }
static inline u32 pop32(Cpu* c) { u32 v = r32(c->r[ESP]); c->r[ESP] += 4; return v; }
static inline void pushv(Cpu* c, u32 v, bool o16) {
    if (o16) { c->r[ESP] -= 2; W<u16>(c->r[ESP], (u16)v); } else push32(c, v);
}
static inline u32 popv(Cpu* c, bool o16) {
    if (o16) { u32 v = r16(c->r[ESP]); c->r[ESP] += 2; return v; }
    return pop32(c);
}

template <int B> static void op_alu_rm(Dec& d, Priv* p, int op, int form) {
    d.mrm();
    if (form == 0) {
        u32 r = alu<B>(p, op, d.getE<B>(), d.getG<B>());
        if (op != 7) d.setE<B>(r);
    } else {
        u32 r = alu<B>(p, op, d.getG<B>(), d.getE<B>());
        if (op != 7) d.setG<B>(r);
    }
}

template <int B> static void grp1(Dec& d, Priv* p, bool sx) {
    d.mrm();
    u32 imm = sx ? ((u32)(s32)(s8)d.f8() & MASK<B>) : d.imm<B>();
    u32 r = alu<B>(p, d.reg, d.getE<B>(), imm);
    if (d.reg != 7) d.setE<B>(r);
}

template <int B> static void grp2(Dec& d, Priv* p, int kind) {
    d.mrm();
    u32 cnt = kind == 0 ? d.f8() : kind == 1 ? 1 : (d.c->r[ECX] & 0xFF);
    u32 v = d.getE<B>();
    if (cnt & 31) d.setE<B>(shift<B>(p, d.reg, v, cnt));
}

template <int B> static bool grp3(Dec& d, Priv* p, u32 eip) {
    using S = typename Tr<B>::S;
    Cpu* c = d.c;
    d.mrm();
    switch (d.reg) {
    case 0: case 1: { u32 imm = d.imm<B>(); f_log<B>(p, d.getE<B>() & imm); break; }
    case 2: d.setE<B>(~d.getE<B>()); break;
    case 3: d.setE<B>(f_sub<B>(p, 0, d.getE<B>(), 0)); break;
    case 4: {
        u64 r = (u64)getr<B>(c, EAX) * d.getE<B>();
        u32 lo = (u32)r & MASK<B>, hi = (u32)(r >> B) & MASK<B>;
        if (B == 8) setr<16>(c, EAX, (u32)r);
        else { setr<B>(c, EAX, lo); setr<B>(c, EDX, hi); }
        p->flags = (p->flags & ~F_ARITH) | szp(lo, B) | (hi ? (F_CF | F_OF) : 0);
        break;
    }
    case 5: {
        s64 r = (s64)(S)getr<B>(c, EAX) * (s64)(S)d.getE<B>();
        u32 lo = (u32)r & MASK<B>, hi = (u32)(r >> B) & MASK<B>;
        if (B == 8) setr<16>(c, EAX, (u32)r);
        else { setr<B>(c, EAX, lo); setr<B>(c, EDX, hi); }
        bool ov = r != (s64)(S)lo;
        p->flags = (p->flags & ~F_ARITH) | szp(lo, B) | (ov ? (F_CF | F_OF) : 0);
        break;
    }
    case 6: {
        u32 v = d.getE<B>();
        if (!v) { raise_exc(c, eip, CPU_EXC_INT_DIVIDE_BY_ZERO, "divide by zero"); return true; }
        u64 n = B == 8 ? getr<16>(c, EAX) : (((u64)getr<B>(c, EDX) << B) | getr<B>(c, EAX));
        u64 q = n / v, rem = n % v;
        if (q > MASK<B>) { raise_exc(c, eip, CPU_EXC_INT_DIVIDE_BY_ZERO, "divide overflow"); return true; }
        if (B == 8) setr<16>(c, EAX, (u32)(q | (rem << 8)));
        else { setr<B>(c, EAX, (u32)q); setr<B>(c, EDX, (u32)rem); }
        p->flags = (p->flags & ~F_ARITH) | szp((u32)q, B);
        break;
    }
    default: {
        s64 v = (S)d.getE<B>();
        if (!v) { raise_exc(c, eip, CPU_EXC_INT_DIVIDE_BY_ZERO, "divide by zero"); return true; }
        s64 n;
        if (B == 8) n = (s16)getr<16>(c, EAX);
        else if (B == 16) n = (s32)((getr<16>(c, EDX) << 16) | getr<16>(c, EAX));
        else n = (s64)(((u64)c->r[EDX] << 32) | c->r[EAX]);
        if (n == INT64_MIN && v == -1) { raise_exc(c, eip, CPU_EXC_INT_DIVIDE_BY_ZERO, "divide overflow"); return true; }
        s64 q = n / v, rem = n % v;
        if (q != (s64)(S)q) { raise_exc(c, eip, CPU_EXC_INT_DIVIDE_BY_ZERO, "divide overflow"); return true; }
        if (B == 8) setr<16>(c, EAX, ((u32)q & 0xFF) | (((u32)rem & 0xFF) << 8));
        else { setr<B>(c, EAX, (u32)q); setr<B>(c, EDX, (u32)rem); }
        p->flags = (p->flags & ~F_ARITH) | szp((u32)q & MASK<B>, B);
        break;
    }
    }
    return false;
}

template <int B> static u32 imul2(Priv* p, u32 a, u32 b) {
    using S = typename Tr<B>::S;
    s64 r = (s64)(S)a * (s64)(S)b;
    u32 lo = (u32)r & MASK<B>;
    bool ov = r != (s64)(S)lo;
    p->flags = (p->flags & ~F_ARITH) | szp(lo, B) | (ov ? (F_CF | F_OF) : 0);
    return lo;
}

template <int B> static int string_op(Dec& d, Priv* p, u8 op, u8 rep) {
    Cpu* c = d.c;
    constexpr int N = B / 8;
    const u32 step = (p->flags & F_DF) ? (u32)-N : (u32)N;
    const u32 amask = d.a16 ? 0xFFFF : 0xFFFFFFFFu;
    auto adv = [&](int r) { c->r[r] = d.a16 ? ((c->r[r] & 0xFFFF0000u) | ((c->r[r] + step) & 0xFFFF)) : c->r[r] + step; };
    int kind = (op >> 1) & 7;  // 2 movs 3 cmps 5 stos 6 lods 7 scas
    u32 count = rep ? (c->r[ECX] & amask) : 1;
    if (!count) return 1;
    const u32 LIMIT = 0x10000;
    u32 n = count > LIMIT ? LIMIT : count;
    u32 done = 0;
    if (rep && !d.a16 && !(p->flags & F_DF) && (kind == 2 || kind == 5) && n > 4) {
        u32 bytes = n * N;
        u32 dst = c->r[EDI];
        if (kind == 2) {
            u32 src = c->r[ESI] + d.segb;
            if (dst + bytes > dst && src + bytes > src && (dst <= src || dst >= src + bytes)) {
                memmove(MEM + dst, MEM + src, bytes);
                smc_note(dst, bytes);
                c->r[ESI] += bytes; c->r[EDI] += bytes; c->r[ECX] -= n;
                return 1 + n / 8 + (count > n ? -0x100000 : 0);
            }
        } else if (dst + bytes > dst) {
            u32 v = getr<B>(c, EAX);
            if (B == 8) memset(MEM + dst, v, bytes);
            else for (u32 i = 0; i < n; i++) wr<typename Tr<B>::U>(dst + i * N, (typename Tr<B>::U)v);
            smc_note(dst, bytes);
            c->r[EDI] += bytes; c->r[ECX] -= n;
            return 1 + n / 8 + (count > n ? -0x100000 : 0);
        }
    }
    bool stop = false;
    while (done < n) {
        u32 si = (c->r[ESI] & amask) + d.segb, di = c->r[EDI] & amask;
        switch (kind) {
        case 2: stm<B>(di, ldm<B>(si)); adv(ESI); adv(EDI); break;
        case 3: f_sub<B>(p, ldm<B>(si), ldm<B>(di), 0); adv(ESI); adv(EDI); break;
        case 5: stm<B>(di, getr<B>(c, EAX)); adv(EDI); break;
        case 6: setr<B>(c, EAX, ldm<B>(si)); adv(ESI); break;
        default: f_sub<B>(p, getr<B>(c, EAX), ldm<B>(di), 0); adv(EDI); break;
        }
        done++;
        if (rep && (kind == 3 || kind == 7)) {
            bool z = p->flags & F_ZF;
            if ((rep == 0xF3) != z) { stop = true; break; }
        }
    }
    if (rep) {
        if (d.a16) setr<16>(c, ECX, count - done);
        else c->r[ECX] = count - done;
        if (!stop && count > done) return (int)done - 0x100000;
    }
    return done;
}

static void do_cpuid(Cpu* c) {
    u32 leaf = c->r[EAX];
    u32 a = 0, b = 0, cc = 0, dd = 0;
    switch (leaf) {
    case 0:
        a = 2;
        memcpy(&b, "Genu", 4); memcpy(&dd, "ineI", 4); memcpy(&cc, "ntel", 4);
        break;
    case 1:
        a = 0x652;  // Pentium II (Deschutes)
        dd = (1u << 0) | (1u << 4) | (1u << 8) | (1u << 15) | (1u << 23);
        break;
    case 2:
        a = 0x03020101; b = 0; cc = 0; dd = 0x0c040843;
        break;
    default: break;
    }
    c->r[EAX] = a; c->r[EBX] = b; c->r[ECX] = cc; c->r[EDX] = dd;
}

static void set_flags_user(Priv* p, u32 v, bool o16) {
    u32 m = o16 ? (F_USER & 0xFFFF) : F_USER;
    p->flags = (p->flags & ~m) | (v & m) | 0x202;
}

template <int B> static void bitop(Dec& d, Priv* p, int kind, bool immf) {
    d.mrm();
    u32 bit;
    if (immf) bit = d.f8() & (B - 1);
    else {
        u32 g = d.getG<B>();
        bit = g & (B - 1);
        if (d.mod != 3) {
            s32 s = (typename Tr<B>::S)g;
            d.ea += (u32)((s >> (B == 32 ? 5 : 4)) * (B / 8));
        }
    }
    u32 v = d.getE<B>();
    u32 m = 1u << bit;
    p->flags = (p->flags & ~1u) | ((v & m) ? 1 : 0);
    switch (kind) {
    case 1: d.setE<B>(v | m); break;
    case 2: d.setE<B>(v & ~m); break;
    case 3: d.setE<B>(v ^ m); break;
    }
}

template <int B> static void bscan(Dec& d, Priv* p, bool rev) {
    d.mrm();
    u32 v = d.getE<B>();
    if (!v) { p->flags |= F_ZF; return; }
    p->flags &= ~F_ZF;
    d.setG<B>(rev ? 31 - __builtin_clz(v) : __builtin_ctz(v));
}

template <int B> static void op_xadd(Dec& d, Priv* p) {
    d.mrm();
    u32 a = d.getE<B>(), b = d.getG<B>();
    u32 r = f_add<B>(p, a, b, 0);
    d.setG<B>(a);
    d.setE<B>(r);
}
template <int B> static void op_cmpxchg(Dec& d, Priv* p) {
    d.mrm();
    u32 acc = getr<B>(d.c, EAX), v = d.getE<B>();
    f_sub<B>(p, acc, v, 0);
    if (acc == v) d.setE<B>(d.getG<B>());
    else { setr<B>(d.c, EAX, v); }
}
template <int B> static void op_xchg(Dec& d) {
    d.mrm();
    u32 a = d.getE<B>(), b = d.getG<B>();
    d.setG<B>(a);
    d.setE<B>(b);
}
template <int B> static void op_shd(Dec& d, Priv* p, bool left, bool cl) {
    d.mrm();
    u32 cnt = cl ? (d.c->r[ECX] & 0xFF) : d.f8();
    u32 v = d.getE<B>();
    if (cnt & 31) d.setE<B>(shiftd<B>(p, left, v, d.getG<B>(), cnt));
}

#define SZ(fn, ...) (o16 ? fn<16>(__VA_ARGS__) : fn<32>(__VA_ARGS__))

static void load_far(Dec& d, Priv* p, int sreg, bool o16, u32 eip) {
    d.mrm();
    if (d.mod == 3) bad_insn(d.c, eip);
    int b = o16 ? 16 : 32;
    u32 v = ldmv(d.ea, b);
    p->seg[sreg] = r16(d.ea + b / 8);
    setrv(d.c, d.reg, b, v);
}

// Returns cost. If a rep string op was interrupted, eip stays on it.
int interp_step(Cpu* c) {
    Priv* p = P(c);
    const u32 eip = c->eip;
    Dec d;
    d.c = c; d.ip = eip; d.segb = 0; d.a16 = false;
    bool o16 = false;
    u8 rep = 0;
    u8 op;
    for (;;) {
        op = d.f8();
        switch (op) {
        case 0x26: case 0x2E: case 0x36: case 0x3E: case 0x65: d.segb = 0; continue;
        case 0x64: d.segb = c->fsbase; continue;
        case 0x66: o16 = true; continue;
        case 0x67: d.a16 = true; continue;
        case 0xF0: continue;
        case 0xF2: case 0xF3: rep = op; continue;
        default: break;
        }
        break;
    }
    const int vb = o16 ? 16 : 32;
    int cost = 1;
    u32* r = c->r;

    if (op < 0x40 && (op & 7) < 6) {
        int a = op >> 3;
        switch (op & 7) {
        case 0: op_alu_rm<8>(d, p, a, 0); break;
        case 1: SZ(op_alu_rm, d, p, a, 0); break;
        case 2: op_alu_rm<8>(d, p, a, 1); break;
        case 3: SZ(op_alu_rm, d, p, a, 1); break;
        case 4: { u32 v = alu<8>(p, a, getr8(c, 0), d.f8()); if (a != 7) setr8(c, 0, v); break; }
        default:
            if (o16) { u32 v = alu<16>(p, a, getr<16>(c, 0), d.f16()); if (a != 7) setr<16>(c, 0, v); }
            else { u32 v = alu<32>(p, a, r[0], d.f32()); if (a != 7) r[0] = v; }
        }
        c->eip = d.ip;
        return 1;
    }

    switch (op) {
    case 0x06: case 0x0E: case 0x16: case 0x1E: pushv(c, p->seg[op >> 3], o16); break;
    case 0x07: case 0x17: case 0x1F: p->seg[op >> 3] = (u16)popv(c, o16); break;
    case 0x27: case 0x2F: {  // daa das
        u32 al = r[0] & 0xFF, old = al;
        bool ocf = p->flags & F_CF;
        u32 f = 0;
        bool sub = op == 0x2F;
        if ((al & 0xF) > 9 || (p->flags & F_AF)) {
            if (sub) { if (ocf || al < 6) f |= F_CF; al = (al - 6) & 0xFF; }
            else { if (ocf || al > 0xF9) f |= F_CF; al = (al + 6) & 0xFF; }
            f |= F_AF;
        }
        if (old > 0x99 || ocf) { al = (sub ? al - 0x60 : al + 0x60) & 0xFF; f |= F_CF; }
        setr8(c, 0, al);
        p->flags = (p->flags & ~F_ARITH) | f | szp(al, 8);
        break;
    }
    case 0x37: case 0x3F: {  // aaa aas
        u32 ax = r[0] & 0xFFFF;
        u32 f = 0;
        if ((ax & 0xF) > 9 || (p->flags & F_AF)) {
            ax = (op == 0x37 ? ax + 0x106 : ax - 0x106) & 0xFFFF;
            f = F_AF | F_CF;
        }
        setr<16>(c, 0, ax & 0xFF0F);
        p->flags = (p->flags & ~F_ARITH) | f | szp(ax & 0xF, 8);
        break;
    }
    case 0x40 ... 0x47:
        if (o16) setr<16>(c, op & 7, f_inc<16>(p, getr<16>(c, op & 7)));
        else r[op & 7] = f_inc<32>(p, r[op & 7]);
        break;
    case 0x48 ... 0x4F:
        if (o16) setr<16>(c, op & 7, f_dec<16>(p, getr<16>(c, op & 7)));
        else r[op & 7] = f_dec<32>(p, r[op & 7]);
        break;
    case 0x50 ... 0x57: pushv(c, r[op & 7], o16); break;
    case 0x58 ... 0x5F: setrv(c, op & 7, vb, popv(c, o16)); break;
    case 0x60: {
        u32 sp = r[ESP];
        for (int i = 0; i < 8; i++) pushv(c, i == ESP ? sp : r[i], o16);
        break;
    }
    case 0x61:
        for (int i = 7; i >= 0; i--) { u32 v = popv(c, o16); if (i != ESP) setrv(c, i, vb, v); }
        break;
    case 0x62: {  // bound
        d.mrm();
        if (d.mod == 3) bad_insn(c, eip);
        s32 v, lo, hi;
        if (o16) { v = (s16)r[d.reg]; lo = (s16)r16(d.ea); hi = (s16)r16(d.ea + 2); }
        else { v = r[d.reg]; lo = r32(d.ea); hi = r32(d.ea + 4); }
        if (v < lo || v > hi) { raise_exc(c, eip, CPU_EXC_ARRAY_BOUNDS, "bound range exceeded"); return 1; }
        break;
    }
    case 0x6C ... 0x6F: {  // ins / outs
        int n = (op & 1) ? vb / 8 : 1;
        u32 step = (p->flags & F_DF) ? (u32)-n : (u32)n, m = d.a16 ? 0xFFFF : ~0u;
        u32 cnt = rep ? (r[ECX] & m) : 1;
        if (cnt > 0x10000) { cnt = 0x10000; cost = 0x10000 - 0x100000; }
        int ix = (op & 2) ? ESI : EDI;
        for (u32 i = 0; i < cnt; i++) {
            if (op & 2) port_out(r[EDX] & 0xFFFF, n, ldmv((r[ESI] & m) + d.segb, n * 8));
            else stmv(r[EDI] & m, n * 8, port_in(r[EDX] & 0xFFFF, n));
            r[ix] = (r[ix] & ~m) | ((r[ix] + step) & m);
        }
        if (rep) r[ECX] = (r[ECX] & ~m) | ((r[ECX] - cnt) & m);
        break;
    }
    case 0x68: pushv(c, o16 ? d.f16() : d.f32(), o16); break;
    case 0x6A: pushv(c, (u32)(s32)(s8)d.f8(), o16); break;
    case 0x69: case 0x6B: {
        d.mrm();
        u32 s = o16 ? d.getE<16>() : d.getE<32>();
        u32 imm = op == 0x6B ? (u32)(s32)(s8)d.f8() : (o16 ? d.f16() : d.f32());
        setrv(c, d.reg, vb, SZ(imul2, p, s, imm));
        break;
    }
    case 0x70 ... 0x7F: {
        s32 rel = (s8)d.f8();
        if (cond(p->flags, op & 15)) { d.ip += rel; if (o16) d.ip &= 0xFFFF; }
        break;
    }
    case 0x80: case 0x82: grp1<8>(d, p, false); break;
    case 0x81: SZ(grp1, d, p, false); break;
    case 0x83: SZ(grp1, d, p, true); break;
    case 0x84: d.mrm(); f_log<8>(p, d.getE<8>() & d.getG<8>()); break;
    case 0x85: d.mrm(); if (o16) f_log<16>(p, d.getE<16>() & d.getG<16>()); else f_log<32>(p, d.getE<32>() & d.getG<32>()); break;
    case 0x86: op_xchg<8>(d); break;
    case 0x87: SZ(op_xchg, d); break;
    case 0x88: d.mrm(); d.setE<8>(d.getG<8>()); break;
    case 0x89: d.mrm(); if (o16) d.setE<16>(d.getG<16>()); else d.setE<32>(d.getG<32>()); break;
    case 0x8A: d.mrm(); d.setG<8>(d.getE<8>()); break;
    case 0x8B: d.mrm(); if (o16) d.setG<16>(d.getE<16>()); else r[d.reg] = d.getE<32>(); break;
    case 0x8C:
        d.mrm();
        if (d.reg > 5) bad_insn(c, eip);
        if (d.mod == 3) setrv(c, d.rm, vb, p->seg[d.reg]); else W<u16>(d.ea, p->seg[d.reg]);
        break;
    case 0x8D:
        d.mrm();
        if (d.mod == 3) bad_insn(c, eip);
        setrv(c, d.reg, vb, d.off);
        break;
    case 0x8E:
        d.mrm();
        if (d.reg > 5 || d.reg == 1) bad_insn(c, eip);
        p->seg[d.reg] = (u16)d.getE<16>();
        break;
    case 0x8F: {
        u32 v = popv(c, o16);
        d.mrm();
        if (d.reg != 0) bad_insn(c, eip);
        if (o16) d.setE<16>(v); else d.setE<32>(v);
        break;
    }
    case 0x90: break;
    case 0x91 ... 0x97: {
        u32 a = getrv(c, 0, vb), b = getrv(c, op & 7, vb);
        setrv(c, 0, vb, b); setrv(c, op & 7, vb, a);
        break;
    }
    case 0x98: if (o16) setr<16>(c, 0, (u32)(s32)(s8)r[0]); else r[0] = (u32)(s32)(s16)r[0]; break;
    case 0x99: if (o16) setr<16>(c, EDX, (r[0] & 0x8000) ? 0xFFFF : 0); else r[EDX] = (u32)((s32)r[0] >> 31); break;
    case 0x9A: {  // far call
        u32 t = o16 ? d.f16() : d.f32();
        u16 s = d.f16();
        pushv(c, p->seg[1], o16); pushv(c, d.ip, o16);
        p->seg[1] = s; d.ip = t;
        break;
    }
    case 0x9B: break;
    case 0x9C: pushv(c, p->flags | 2, o16); break;
    case 0x9D: set_flags_user(p, popv(c, o16), o16); break;
    case 0x9E: p->flags = (p->flags & ~0xD5u) | ((r[0] >> 8) & 0xD5); break;
    case 0x9F: setr8(c, 4, (p->flags & 0xD5) | 2); break;
    case 0xA0 ... 0xA3: {
        u32 a = (d.a16 ? d.f16() : d.f32()) + d.segb;
        int b = (op & 1) ? vb : 8;
        if (op & 2) stmv(a, b, getrv(c, 0, b)); else setrv(c, 0, b, ldmv(a, b));
        break;
    }
    case 0xA4: case 0xA6: case 0xAA: case 0xAC: case 0xAE: cost = string_op<8>(d, p, op, rep); break;
    case 0xA5: case 0xA7: case 0xAB: case 0xAD: case 0xAF: cost = SZ(string_op, d, p, op, rep); break;
    case 0xA8: f_log<8>(p, (r[0] & d.f8())); break;
    case 0xA9: if (o16) f_log<16>(p, r[0] & d.f16()); else f_log<32>(p, r[0] & d.f32()); break;
    case 0xB0 ... 0xB7: setr8(c, op & 7, d.f8()); break;
    case 0xB8 ... 0xBF: if (o16) setr<16>(c, op & 7, d.f16()); else r[op & 7] = d.f32(); break;
    case 0xC0: grp2<8>(d, p, 0); break;
    case 0xC1: SZ(grp2, d, p, 0); break;
    case 0xD0: grp2<8>(d, p, 1); break;
    case 0xD1: SZ(grp2, d, p, 1); break;
    case 0xD2: grp2<8>(d, p, 2); break;
    case 0xD3: SZ(grp2, d, p, 2); break;
    case 0xC2: { u32 n = d.f16(); d.ip = popv(c, o16); r[ESP] += n; break; }
    case 0xC3: d.ip = popv(c, o16); break;
    case 0xC4: load_far(d, p, 0, o16, eip); break;
    case 0xC5: load_far(d, p, 3, o16, eip); break;
    case 0xC6: d.mrm(); if (d.reg) bad_insn(c, eip); d.setE<8>(d.f8()); break;
    case 0xC7:
        d.mrm(); if (d.reg) bad_insn(c, eip);
        if (o16) d.setE<16>(d.f16()); else d.setE<32>(d.f32());
        break;
    case 0xC8: {
        u32 sz = d.f16(); int lvl = d.f8() & 31;
        pushv(c, r[EBP], o16);
        u32 frame = r[ESP];
        if (lvl) {
            for (int i = 1; i < lvl; i++) {
                if (o16) { setr<16>(c, EBP, r[EBP] - 2); pushv(c, r16(r[EBP]), true); }
                else { r[EBP] -= 4; push32(c, r32(r[EBP])); }
            }
            pushv(c, frame, o16);
        }
        setrv(c, EBP, vb, frame);
        r[ESP] -= sz;
        break;
    }
    case 0xC9: r[ESP] = r[EBP]; setrv(c, EBP, vb, popv(c, o16)); break;
    case 0xCA: case 0xCB: {
        u32 n = op == 0xCA ? d.f16() : 0;
        d.ip = popv(c, o16); p->seg[1] = (u16)popv(c, o16); r[ESP] += n;
        break;
    }
    case 0xCC: raise_exc(c, eip, CPU_EXC_BREAKPOINT, "int3 breakpoint", 3); return 1;
    case 0xCD: {
        u32 n = d.f8();
        if (n == 3) raise_exc(c, eip, CPU_EXC_BREAKPOINT, "software interrupt", 3);
        else if (n == 4) raise_exc(c, eip, CPU_EXC_INT_OVERFLOW, "software interrupt", 4, d.ip);
        else raise_exc(c, eip, CPU_EXC_ACCESS_VIOLATION, "software interrupt", n);
        return 1;
    }
    case 0xCE: if (p->flags & F_OF) { raise_exc(c, eip, CPU_EXC_INT_OVERFLOW, "into overflow", 4, d.ip); return 1; } break;
    case 0xCF: d.ip = popv(c, o16); p->seg[1] = (u16)popv(c, o16); set_flags_user(p, popv(c, o16), o16); break;
    case 0xD4: {
        u32 b = d.f8(); if (!b) { raise_exc(c, eip, CPU_EXC_INT_DIVIDE_BY_ZERO, "divide by zero (aam)"); return 1; }
        u32 al = r[0] & 0xFF;
        setr<16>(c, 0, ((al / b) << 8) | (al % b));
        p->flags = (p->flags & ~F_ARITH) | szp(al % b, 8);
        break;
    }
    case 0xD5: {
        u32 b = d.f8();
        u32 al = ((r[0] & 0xFF) + ((r[0] >> 8) & 0xFF) * b) & 0xFF;
        setr<16>(c, 0, al);
        p->flags = (p->flags & ~F_ARITH) | szp(al, 8);
        break;
    }
    case 0xD6: setr8(c, 0, (p->flags & 1) ? 0xFF : 0); break;
    case 0xD7: {
        u32 a = r[EBX] + (r[0] & 0xFF);
        if (d.a16) a &= 0xFFFF;
        setr8(c, 0, r8(a + d.segb));
        break;
    }
    case 0xD8 ... 0xDF: d.mrm(); fpu_exec(c, eip, op, d.modrm, d.mod == 3 ? 0 : d.ea, o16); break;
    case 0xE0 ... 0xE3: {
        s32 rel = (s8)d.f8();
        u32 m = d.a16 ? 0xFFFF : 0xFFFFFFFFu;
        u32 cnt = r[ECX] & m;
        bool t;
        if (op == 0xE3) t = cnt == 0;
        else {
            cnt = (cnt - 1) & m;
            r[ECX] = (r[ECX] & ~m) | cnt;
            t = cnt != 0;
            if (op == 0xE0) t = t && !(p->flags & F_ZF);
            if (op == 0xE1) t = t && (p->flags & F_ZF);
        }
        if (t) { d.ip += rel; if (o16) d.ip &= 0xFFFF; }
        break;
    }
    case 0xE4: case 0xE5: case 0xEC: case 0xED: {
        u32 port = op < 0xEC ? d.f8() : r[EDX] & 0xFFFF;
        int b = (op & 1) ? vb : 8;
        setrv(c, 0, b, port_in(port, b / 8));
        break;
    }
    case 0xE6: case 0xE7: case 0xEE: case 0xEF: {
        u32 port = op < 0xEC ? d.f8() : r[EDX] & 0xFFFF;
        int b = (op & 1) ? vb : 8;
        port_out(port, b / 8, getrv(c, 0, b));
        break;
    }
    case 0xE8: {
        u32 rel = o16 ? d.f16() : d.f32();
        pushv(c, d.ip, o16);
        d.ip += rel; if (o16) d.ip &= 0xFFFF;
        break;
    }
    case 0xE9: { u32 rel = o16 ? d.f16() : d.f32(); d.ip += rel; if (o16) d.ip &= 0xFFFF; break; }
    case 0xEA: { u32 t = o16 ? d.f16() : d.f32(); p->seg[1] = d.f16(); d.ip = t; break; }
    case 0xEB: { s32 rel = (s8)d.f8(); d.ip += rel; if (o16) d.ip &= 0xFFFF; break; }
    case 0xF5: p->flags ^= F_CF; break;
    case 0xF6: if (grp3<8>(d, p, eip)) return 1; break;
    case 0xF7: if (SZ(grp3, d, p, eip)) return 1; break;
    case 0xF8: p->flags &= ~F_CF; break;
    case 0xF9: p->flags |= F_CF; break;
    case 0xFA: p->flags &= ~F_IF; break;  // Win9x runs apps at IOPL 3
    case 0xFB: p->flags |= F_IF; break;
    case 0xFC: p->flags &= ~F_DF; break;
    case 0xFD: p->flags |= F_DF; break;
    case 0xFE:
        d.mrm();
        if (d.reg == 0) d.setE<8>(f_inc<8>(p, d.getE<8>()));
        else if (d.reg == 1) d.setE<8>(f_dec<8>(p, d.getE<8>()));
        else bad_insn(c, eip);
        break;
    case 0xFF: {
        d.mrm();
        u32 v = o16 ? d.getE<16>() : d.getE<32>();
        switch (d.reg) {
        case 0: if (o16) d.setE<16>(f_inc<16>(p, v)); else d.setE<32>(f_inc<32>(p, v)); break;
        case 1: if (o16) d.setE<16>(f_dec<16>(p, v)); else d.setE<32>(f_dec<32>(p, v)); break;
        case 2: pushv(c, d.ip, o16); d.ip = v; break;
        case 3: {
            if (d.mod == 3) bad_insn(c, eip);
            u16 s = r16(d.ea + vb / 8);
            pushv(c, p->seg[1], o16); pushv(c, d.ip, o16); p->seg[1] = s; d.ip = v;
            break;
        }
        case 4: d.ip = v; break;
        case 5:
            if (d.mod == 3) bad_insn(c, eip);
            p->seg[1] = r16(d.ea + vb / 8); d.ip = v;
            break;
        case 6: pushv(c, v, o16); break;
        default: bad_insn(c, eip);
        }
        break;
    }
    case 0x0F: {
        u8 o2 = d.f8();
        switch (o2) {
        case 0x0B: raise_exc(c, eip, CPU_EXC_ILLEGAL_INSN, "ud2"); return 1;
        case 0x0D: case 0x18 ... 0x1F: d.mrm(); break;  // prefetch / nop
        case 0x31: { u64 t = tsc_now(); r[EAX] = (u32)t; r[EDX] = (u32)(t >> 32); break; }
        case 0x40 ... 0x4F: {
            d.mrm();
            u32 v = o16 ? d.getE<16>() : d.getE<32>();
            if (cond(p->flags, o2 & 15)) setrv(c, d.reg, vb, v);
            break;
        }
        case 0x77: p->tags = 0; p->top = 0; p->exact_mask = 0; break;
        case 0x80 ... 0x8F: {
            u32 rel = o16 ? d.f16() : d.f32();
            if (cond(p->flags, o2 & 15)) { d.ip += rel; if (o16) d.ip &= 0xFFFF; }
            break;
        }
        case 0x90 ... 0x9F: d.mrm(); d.setE<8>(cond(p->flags, o2 & 15)); break;
        case 0xA0: pushv(c, p->seg[4], o16); break;
        case 0xA1: p->seg[4] = (u16)popv(c, o16); break;
        case 0xA8: pushv(c, p->seg[5], o16); break;
        case 0xA9: p->seg[5] = (u16)popv(c, o16); break;
        case 0xA2: do_cpuid(c); break;
        case 0xA3: SZ(bitop, d, p, 0, false); break;
        case 0xAB: SZ(bitop, d, p, 1, false); break;
        case 0xB3: SZ(bitop, d, p, 2, false); break;
        case 0xBB: SZ(bitop, d, p, 3, false); break;
        case 0xBA: {
            int k = (MEM[d.ip] >> 3) & 7;
            if (k < 4) bad_insn(c, eip);
            SZ(bitop, d, p, k - 4, true);
            break;
        }
        case 0xA4: SZ(op_shd, d, p, true, false); break;
        case 0xA5: SZ(op_shd, d, p, true, true); break;
        case 0xAC: SZ(op_shd, d, p, false, false); break;
        case 0xAD: SZ(op_shd, d, p, false, true); break;
        case 0xAF: d.mrm();
            if (o16) d.setG<16>(imul2<16>(p, d.getG<16>(), d.getE<16>()));
            else r[d.reg] = imul2<32>(p, r[d.reg], d.getE<32>());
            break;
        case 0xB0: op_cmpxchg<8>(d, p); break;
        case 0xB1: SZ(op_cmpxchg, d, p); break;
        case 0xB2: load_far(d, p, 2, o16, eip); break;
        case 0xB4: load_far(d, p, 4, o16, eip); break;
        case 0xB5: load_far(d, p, 5, o16, eip); break;
        case 0xB6: d.mrm(); setrv(c, d.reg, vb, d.getE<8>()); break;
        case 0xB7: d.mrm(); setrv(c, d.reg, vb, d.getE<16>()); break;
        case 0xBE: d.mrm(); setrv(c, d.reg, vb, (u32)(s32)(s8)d.getE<8>()); break;
        case 0xBF: d.mrm(); setrv(c, d.reg, vb, (u32)(s32)(s16)d.getE<16>()); break;
        case 0xBC: SZ(bscan, d, p, false); break;
        case 0xBD: SZ(bscan, d, p, true); break;
        case 0xC0: op_xadd<8>(d, p); break;
        case 0xC1: SZ(op_xadd, d, p); break;
        case 0xC7: {
            d.mrm();
            if (d.reg != 1 || d.mod == 3) bad_insn(c, eip);
            u64 m = rd<u64>(d.ea);
            u64 a = ((u64)r[EDX] << 32) | r[EAX];
            if (m == a) { W<u64>(d.ea, ((u64)r[ECX] << 32) | r[EBX]); p->flags |= F_ZF; }
            else { r[EAX] = (u32)m; r[EDX] = (u32)(m >> 32); p->flags &= ~F_ZF; }
            break;
        }
        case 0xC8 ... 0xCF:
            if (o16) setr<16>(c, o2 & 7, 0);
            else r[o2 & 7] = __builtin_bswap32(r[o2 & 7]);
            break;
        default:
            if (!o16 && !rep && mmx_is(o2)) {
                d.mrm();
                u8 imm = 0;
                if (o2 >= 0x71 && o2 <= 0x73) { if (d.mod != 3) bad_insn(c, eip); imm = d.f8(); }
                if (!mmx_exec(c, o2, d.modrm, d.mod == 3 ? 0 : d.ea, imm)) bad_insn(c, eip);
                break;
            }
            // SSE / 3DNow! probes wrapped in SEH expect an illegal-instruction exception.
            if ((o2 >= 0x0E && o2 <= 0x17) || (o2 >= 0x28 && o2 <= 0x2F) || (o2 >= 0x50 && o2 <= 0x7F) ||
                (o2 >= 0xC2 && o2 <= 0xC6) || o2 >= 0xD0 || o2 == 0xAE) {
                raise_exc(c, eip, CPU_EXC_ILLEGAL_INSN, "unimplemented or invalid instruction");
                return 1;
            }
            bad_insn(c, eip);
        }
        break;
    }
    default: bad_insn(c, eip);
    }
    if (cost < 0) return cost + 0x100000;  // interrupted rep: stay
    c->eip = d.ip;
    return cost;
}

int interp_run(Cpu* c, s64 budget) {
    s64 left = budget;
    for (;;) {
        u32 t = c->eip - TRAP_BASE;
        if (t < 4 * TRAP_COUNT) { g_icount += budget - left; return (int)(t >> 2); }
        if (left <= 0) { g_icount += budget - left; return CPU_BUDGET; }
        left -= interp_step(c);
    }
}

}  // namespace x86
