// x87 FPU interpreter (double precision, with exact int64 shadowing).
#include "internal.h"
#include <cstdlib>
#include <algorithm>

namespace x86 {

void fpu_reset(Priv* p) {
    p->fcw = 0x37F;
    p->fsw = 0;
    p->top = 0;
    p->tags = 0;
    p->exact_mask = 0;
}

static inline int ph(Priv* p, int i) { return (p->top + i) & 7; }
static inline double& ST(Priv* p, int i) { return p->st[ph(p, i)]; }
static inline bool isx(Priv* p, int i) { return (p->exact_mask >> ph(p, i)) & 1; }
static inline void clrx(Priv* p, int i) { p->exact_mask &= ~(1u << ph(p, i)); }
static inline void setst(Priv* p, int i, double v) {
    int k = ph(p, i);
    p->st[k] = v;
    p->exact_mask &= ~(1u << k);
    p->tags |= 1u << k;
}
static inline void fpush(Priv* p, double v) {
    p->top = (p->top - 1) & 7;
    setst(p, 0, v);
}
static inline void fpop(Priv* p) {
    u32 m = ~(1u << p->top);
    p->tags &= m;
    p->exact_mask &= m;
    p->top = (p->top + 1) & 7;
}
static inline bool fits_double(s64 v) {
    double d = (double)v;
    return d < 9223372036854775808.0 && (s64)d == v;
}
static void fpush_i64(Priv* p, s64 v) {
    fpush(p, (double)v);
    if (!fits_double(v)) {
        p->exact[p->top] = v;
        p->exact_mask |= 1u << p->top;
    }
}
static void fcopy(Priv* p, int dst, int src) {
    int a = ph(p, dst), b = ph(p, src);
    p->st[a] = p->st[b];
    p->exact[a] = p->exact[b];
    p->exact_mask = (p->exact_mask & ~(1u << a)) | (((p->exact_mask >> b) & 1) << a);
    p->tags |= 1u << a;
}
static void fxch(Priv* p, int i) {
    int a = ph(p, 0), b = ph(p, i);
    std::swap(p->st[a], p->st[b]);
    std::swap(p->exact[a], p->exact[b]);
    u32 xa = (p->exact_mask >> a) & 1, xb = (p->exact_mask >> b) & 1;
    p->exact_mask = (p->exact_mask & ~((1u << a) | (1u << b))) | (xa << b) | (xb << a);
    p->tags |= (1u << a) | (1u << b);
}

static const double INDEF = bitsd(0xFFF8000000000000ull);

static double rnd(Priv* p, double v) {
    switch ((p->fcw >> 10) & 3) {
    case 0: return __builtin_roundeven(v);
    case 1: return floor(v);
    case 2: return ceil(v);
    default: return trunc(v);
    }
}

static s64 to_int(Priv* p, int bits) {
    if (isx(p, 0)) {
        if (bits == 64) return p->exact[p->top];
        return bits == 32 ? (s64)INT32_MIN : (s64)INT16_MIN;
    }
    double v = rnd(p, ST(p, 0));
    double lim = bits == 64 ? 9223372036854775808.0 : bits == 32 ? 2147483648.0 : 32768.0;
    if (!(v >= -lim && v < lim)) {
        p->fsw |= 1;
        return bits == 64 ? INT64_MIN : bits == 32 ? (s64)INT32_MIN : (s64)INT16_MIN;
    }
    return (s64)v;
}

// ---- 80-bit conversion ----
static void i64_to_f80(s64 v, u8* out) {
    u16 se = v < 0 ? 0x8000 : 0;
    u64 m = v < 0 ? (u64)0 - (u64)v : (u64)v;
    if (m) {
        int lz = __builtin_clzll(m);
        m <<= lz;
        se |= (u16)(16383 + 63 - lz);
    }
    memcpy(out, &m, 8); memcpy(out + 8, &se, 2);
}
static void d_to_f80(double d, u8* out) {
    u64 b = dbits(d);
    u16 se = (b >> 63) ? 0x8000 : 0;
    int e = (b >> 52) & 0x7FF;
    u64 f = b & 0xFFFFFFFFFFFFFull, m;
    if (e == 0x7FF) { se |= 0x7FFF; m = (1ull << 63) | (f << 11); }
    else if (e == 0) {
        if (!f) m = 0;
        else {
            int lz = __builtin_clzll(f);
            m = f << lz;
            se |= (u16)(16383 - 1074 + 63 - lz);
        }
    } else { se |= (u16)(e - 1023 + 16383); m = (1ull << 63) | (f << 11); }
    memcpy(out, &m, 8); memcpy(out + 8, &se, 2);
}
static void st_to_f80(Priv* p, int k, u8* out) {
    if ((p->exact_mask >> k) & 1) i64_to_f80(p->exact[k], out);
    else d_to_f80(p->st[k], out);
}
static void f80_to_st(Priv* p, int k, const u8* in) {
    u64 m; u16 se;
    memcpy(&m, in, 8); memcpy(&se, in + 8, 2);
    bool neg = se & 0x8000;
    int e = se & 0x7FFF;
    double d;
    p->exact_mask &= ~(1u << k);
    if (e == 0x7FF) {
        u64 f = (m << 1) >> 12;
        if ((m << 1) && !f) f = 1ull << 51;
        if (f) f |= 1ull << 51;
        d = bitsd(((u64)neg << 63) | (0x7FFull << 52) | f);
    } else if (!m) d = neg ? -0.0 : 0.0;
    else {
        d = ldexp((double)m, (e ? e : 1) - 16383 - 63);
        if (neg) d = -d;
        int ue = e - 16383;
        if (ue >= 53 && ue <= 63 && (m >> 63)) {
            int sh = 63 - ue;
            if (sh == 0 ? (neg && m == (1ull << 63)) : !(m & ((1ull << sh) - 1))) {
                u64 mag = m >> sh;
                s64 v = neg ? (s64)(0 - mag) : (s64)mag;
                if (!fits_double(v)) { p->exact[k] = v; p->exact_mask |= 1u << k; d = (double)v; }
            }
        }
    }
    p->st[k] = d;
}

static u16 get_fsw(Priv* p) { return (u16)((p->fsw & ~0x3800u) | (p->top << 11)); }
static void set_fsw(Priv* p, u32 v) { p->top = (v >> 11) & 7; p->fsw = v & ~0x3800u & 0xFFFF; }

static u16 get_ftw(Priv* p) {
    u32 t = 0;
    for (int i = 0; i < 8; i++) {
        u32 tag;
        if (!((p->tags >> i) & 1)) tag = 3;
        else {
            double v = p->st[i];
            int cl = std::fpclassify(v);
            tag = cl == FP_ZERO ? 1 : cl == FP_NORMAL ? 0 : 2;
        }
        t |= tag << (2 * i);
    }
    return (u16)t;
}
static void set_ftw(Priv* p, u32 t) {
    p->tags = 0;
    for (int i = 0; i < 8; i++) if (((t >> (2 * i)) & 3) != 3) p->tags |= 1u << i;
    p->exact_mask &= p->tags;
}

static u32 stenv(Priv* p, u32 a, bool o16) {
    if (o16) {
        u16 e[7] = {(u16)p->fcw, get_fsw(p), get_ftw(p), 0, 0, 0, 0};
        Wbytes(a, e, 14);
        return 14;
    }
    u32 e[7] = {0xFFFF0000u | p->fcw, 0xFFFF0000u | get_fsw(p), 0xFFFF0000u | get_ftw(p), 0, 0, 0, 0xFFFF0000u};
    Wbytes(a, e, 28);
    return 28;
}
static u32 ldenv(Priv* p, u32 a, bool o16) {
    u32 s = o16 ? 2 : 4;
    p->fcw = r16(a);
    set_fsw(p, r16(a + s));
    set_ftw(p, r16(a + 2 * s));
    return 7 * s;
}

static void fcom(Priv* p, double a, double b) {
    u32 f = 0;
    if (a != a || b != b) f = C0 | C2 | C3;
    else if (a < b) f = C0;
    else if (a == b) f = C3;
    p->fsw = (p->fsw & ~CALL_C) | f;
}
static void fcomi(Priv* p, double a, double b) {
    u32 f = 0;
    if (a != a || b != b) f = F_ZF | F_PF | F_CF;
    else if (a < b) f = F_CF;
    else if (a == b) f = F_ZF;
    p->flags = (p->flags & ~F_ARITH) | f;
    p->fsw &= ~C1;
}

static double fixnan(double r, double a, double b) {
    if (r != r && a == a && b == b) return INDEF;
    return r;
}

static double arith(int op, double a, double b) {
    double r;
    switch (op) {
    case 0: r = a + b; break;
    case 1: r = a * b; break;
    case 4: r = a - b; break;
    case 5: r = b - a; break;
    case 6: r = a / b; break;
    default: r = b / a; break;
    }
    return fixnan(r, a, b);
}

static void fprem(Priv* p, bool ieee) {
    double a = ST(p, 0), b = ST(p, 1);
    p->fsw &= ~CALL_C;
    if (a != a || b != b || std::isinf(a) || b == 0) {
        ST(p, 0) = a != a ? a : b != b ? b : INDEF;
        clrx(p, 0);
        return;
    }
    if (std::isinf(b) || a == 0) return;
    int q;
    double r = remquo(a, b, &q);
    int qi = q < 0 ? -q : q;
    if (!ieee) {
        double t = fmod(a, b);
        if (t != r) qi -= 1;
        r = t;
    }
    qi &= 7;
    setst(p, 0, r);
    if (qi & 1) p->fsw |= C1;
    if (qi & 2) p->fsw |= C3;
    if (qi & 4) p->fsw |= C0;
}

static inline double ldf(u32 a) { return (double)rd<float>(a); }
static inline double ldd(u32 a) { return rd<double>(a); }

void fpu_exec(Cpu* c, u32 eip, u8 op, u8 modrm, u32 ea, bool o16) {
    Priv* p = P(c);
    int mod = modrm >> 6, reg = (modrm >> 3) & 7, i = modrm & 7;
    if (mod != 3) {
        switch (op) {
        case 0xD8: case 0xDC: case 0xDA: case 0xDE: {
            double b = op == 0xD8 ? ldf(ea) : op == 0xDC ? ldd(ea) : op == 0xDA ? (double)(s32)r32(ea) : (double)(s16)r16(ea);
            if (reg == 2 || reg == 3) { fcom(p, ST(p, 0), b); if (reg == 3) fpop(p); }
            else setst(p, 0, arith(reg, ST(p, 0), b));
            return;
        }
        case 0xD9:
            switch (reg) {
            case 0: fpush(p, ldf(ea)); return;
            case 2: W<float>(ea, (float)ST(p, 0)); return;
            case 3: W<float>(ea, (float)ST(p, 0)); fpop(p); return;
            case 4: ldenv(p, ea, o16); return;
            case 5: p->fcw = r16(ea); return;
            case 6: stenv(p, ea, o16); p->fcw |= 0x3F; return;
            case 7: W<u16>(ea, (u16)p->fcw); return;
            }
            break;
        case 0xDB:
            switch (reg) {
            case 0: fpush(p, (double)(s32)r32(ea)); return;
            case 2: W<u32>(ea, (u32)to_int(p, 32)); return;
            case 3: W<u32>(ea, (u32)to_int(p, 32)); fpop(p); return;
            case 5: p->top = (p->top - 1) & 7; f80_to_st(p, p->top, MEM + ea); p->tags |= 1u << p->top; return;
            case 7: { u8 t[10]; st_to_f80(p, p->top, t); Wbytes(ea, t, 10); fpop(p); return; }
            }
            break;
        case 0xDD:
            switch (reg) {
            case 0: fpush(p, ldd(ea)); return;
            case 2: W<double>(ea, ST(p, 0)); return;
            case 3: W<double>(ea, ST(p, 0)); fpop(p); return;
            case 4: {
                u32 n = ldenv(p, ea, o16);
                for (int k = 0; k < 8; k++) f80_to_st(p, ph(p, k), MEM + ea + n + 10 * k);
                p->exact_mask &= p->tags;
                return;
            }
            case 6: {
                u32 n = stenv(p, ea, o16);
                u8 t[80];
                for (int k = 0; k < 8; k++) st_to_f80(p, ph(p, k), t + 10 * k);
                Wbytes(ea + n, t, 80);
                fpu_reset(p);
                return;
            }
            case 7: W<u16>(ea, get_fsw(p)); return;
            }
            break;
        case 0xDF:
            switch (reg) {
            case 0: fpush(p, (double)(s16)r16(ea)); return;
            case 2: W<u16>(ea, (u16)to_int(p, 16)); return;
            case 3: W<u16>(ea, (u16)to_int(p, 16)); fpop(p); return;
            case 4: {
                s64 v = 0;
                for (int k = 8; k >= 0; k--) { u8 b = r8(ea + k); v = v * 100 + (b >> 4) * 10 + (b & 15); }
                if (r8(ea + 9) & 0x80) { if (v) fpush_i64(p, -v); else fpush(p, -0.0); }
                else fpush_i64(p, v);
                return;
            }
            case 5: fpush_i64(p, rd<s64>(ea)); return;
            case 6: {
                u8 t[10] = {0};
                s64 v = to_int(p, 64);
                if (v > 999999999999999999ll || v < -999999999999999999ll) {
                    t[9] = 0xFF; t[8] = 0xFF; t[7] = 0xC0;
                } else {
                    if (std::signbit(ST(p, 0))) t[9] = 0x80;
                    u64 m = v < 0 ? -(u64)v : (u64)v;
                    for (int k = 0; k < 9; k++) { u32 lo = m % 10; m /= 10; u32 hi = m % 10; m /= 10; t[k] = (u8)(hi << 4 | lo); }
                }
                Wbytes(ea, t, 10);
                fpop(p);
                return;
            }
            case 7: W<s64>(ea, to_int(p, 64)); fpop(p); return;
            }
            break;
        }
        bad_insn(c, eip);
    }

    switch (op) {
    case 0xD8:
        if (reg == 2 || reg == 3) { fcom(p, ST(p, 0), ST(p, i)); if (reg == 3) fpop(p); }
        else setst(p, 0, arith(reg, ST(p, 0), ST(p, i)));
        return;
    case 0xD9:
        if (reg == 0) { p->top = (p->top - 1) & 7; fcopy(p, 0, (i + 1) & 7); return; }
        if (reg == 1) { fxch(p, i); p->fsw &= ~C1; return; }
        if (reg == 3) { fcopy(p, i, 0); fpop(p); return; }
        switch (modrm) {
        case 0xD0: return;
        case 0xE0: case 0xE1: {
            int k = p->top;
            double v = p->st[k];
            bool neg = std::signbit(v);
            bool flip = modrm == 0xE0 || neg;
            if (flip) {
                p->st[k] = -v;
                if ((p->exact_mask >> k) & 1) {
                    if (p->exact[k] == INT64_MIN) clrx(p, 0);
                    else p->exact[k] = -p->exact[k];
                }
            }
            p->fsw &= ~C1;
            return;
        }
        case 0xE4: fcom(p, ST(p, 0), 0.0); return;
        case 0xE5: {
            double v = ST(p, 0);
            u32 f = std::signbit(v) ? C1 : 0;
            if (!((p->tags >> p->top) & 1)) f |= C3 | C0;
            else switch (std::fpclassify(v)) {
                case FP_NAN: f |= C0; break;
                case FP_INFINITE: f |= C2 | C0; break;
                case FP_ZERO: f |= C3; break;
                default: f |= C2; break;
            }
            p->fsw = (p->fsw & ~CALL_C) | f;
            return;
        }
        case 0xE8: fpush(p, 1.0); return;
        case 0xE9: fpush(p, 3.32192809488736234787); return;
        case 0xEA: fpush(p, M_LOG2E); return;
        case 0xEB: fpush(p, M_PI); return;
        case 0xEC: fpush(p, 0.30102999566398119521); return;
        case 0xED: fpush(p, M_LN2); return;
        case 0xEE: fpush(p, 0.0); return;
        case 0xF0: { double v = ST(p, 0); setst(p, 0, fixnan(expm1(v * M_LN2), v, 0)); return; }
        case 0xF1: { double x = ST(p, 0), y = ST(p, 1); setst(p, 1, fixnan(y * log2(x), x, y)); fpop(p); return; }
        case 0xF2: {
            double v = ST(p, 0);
            if (std::isinf(v)) { setst(p, 0, INDEF); fpush(p, INDEF); p->fsw &= ~C2; return; }
            if (fabs(v) >= 9223372036854775808.0) { p->fsw |= C2; return; }
            p->fsw &= ~C2;
            setst(p, 0, tan(v)); fpush(p, v != v ? v : 1.0);
            return;
        }
        case 0xF3: setst(p, 1, atan2(ST(p, 1), ST(p, 0))); fpop(p); return;
        case 0xF4: {
            double v = ST(p, 0);
            if (v == 0) { setst(p, 0, -INFINITY); fpush(p, v); p->fsw |= 4; }
            else if (std::isinf(v)) { setst(p, 0, INFINITY); fpush(p, v); }
            else if (v != v) fpush(p, v);
            else { int e; double m = frexp(v, &e); setst(p, 0, (double)(e - 1)); fpush(p, m * 2); }
            return;
        }
        case 0xF5: fprem(p, true); return;
        case 0xF6: p->top = (p->top - 1) & 7; p->fsw &= ~C1; return;
        case 0xF7: p->top = (p->top + 1) & 7; p->fsw &= ~C1; return;
        case 0xF8: fprem(p, false); return;
        case 0xF9: { double x = ST(p, 0), y = ST(p, 1); setst(p, 1, fixnan(y * (log1p(x) * M_LOG2E), x, y)); fpop(p); return; }
        case 0xFA: { double v = ST(p, 0); setst(p, 0, fixnan(sqrt(v), v, 0)); return; }
        case 0xFB: case 0xFE: case 0xFF: {
            double v = ST(p, 0);
            if (std::isinf(v)) {
                setst(p, 0, INDEF); if (modrm == 0xFB) fpush(p, INDEF);
                p->fsw &= ~C2; return;
            }
            if (fabs(v) >= 9223372036854775808.0) { p->fsw |= C2; return; }
            p->fsw &= ~C2;
            if (modrm == 0xFE) setst(p, 0, sin(v));
            else if (modrm == 0xFF) setst(p, 0, cos(v));
            else { setst(p, 0, sin(v)); fpush(p, cos(v)); }
            return;
        }
        case 0xFC: if (!isx(p, 0)) setst(p, 0, rnd(p, ST(p, 0))); return;
        case 0xFD: {
            double a = ST(p, 0), b = ST(p, 1);
            double r;
            if (a != a || b != b) r = a + b;
            else if (std::isinf(b)) {
                if (b > 0) r = a == 0 ? INDEF : copysign(INFINITY, a);
                else r = std::isinf(a) ? INDEF : copysign(0.0, a);
            } else {
                double t = trunc(b);
                if (t > 100000) t = 100000;
                if (t < -100000) t = -100000;
                r = ldexp(a, (int)t);
            }
            setst(p, 0, r);
            return;
        }
        }
        break;
    case 0xDA:
        if (reg < 4) {
            static const int cc[4] = {2, 4, 6, 10};
            if (cond(p->flags, cc[reg])) fcopy(p, 0, i);
            return;
        }
        if (modrm == 0xE9) { fcom(p, ST(p, 0), ST(p, 1)); fpop(p); fpop(p); return; }
        break;
    case 0xDB:
        if (reg < 4) {
            static const int cc[4] = {3, 5, 7, 11};
            if (cond(p->flags, cc[reg])) fcopy(p, 0, i);
            return;
        }
        if (reg == 5 || reg == 6) { fcomi(p, ST(p, 0), ST(p, i)); return; }
        switch (modrm) {
        case 0xE0: case 0xE1: case 0xE4: return;
        case 0xE2: p->fsw &= 0x7F00; return;
        case 0xE3: fpu_reset(p); return;
        }
        break;
    case 0xDC:
        if (reg == 2 || reg == 3) { fcom(p, ST(p, 0), ST(p, i)); if (reg == 3) fpop(p); }
        else setst(p, i, arith(reg < 4 ? reg : reg ^ 1, ST(p, i), ST(p, 0)));
        return;
    case 0xDD:
        switch (reg) {
        case 0: p->tags &= ~(1u << ph(p, i)); clrx(p, i); return;
        case 1: fxch(p, i); return;
        case 2: fcopy(p, i, 0); return;
        case 3: fcopy(p, i, 0); fpop(p); return;
        case 4: fcom(p, ST(p, 0), ST(p, i)); return;
        case 5: fcom(p, ST(p, 0), ST(p, i)); fpop(p); return;
        }
        break;
    case 0xDE:
        if (reg == 2 || reg == 3) {
            if (reg == 3 && i != 1) break;
            fcom(p, ST(p, 0), ST(p, i)); fpop(p); if (reg == 3) fpop(p);
            return;
        }
        setst(p, i, arith(reg < 4 ? reg : reg ^ 1, ST(p, i), ST(p, 0)));
        fpop(p);
        return;
    case 0xDF:
        switch (reg) {
        case 0: p->tags &= ~(1u << ph(p, i)); clrx(p, i); fpop(p); return;
        case 1: fxch(p, i); return;
        case 2: case 3: fcopy(p, i, 0); fpop(p); return;
        case 4: if (i == 0) { c->r[EAX] = (c->r[EAX] & 0xFFFF0000u) | get_fsw(p); return; } break;
        case 5: case 6: fcomi(p, ST(p, 0), ST(p, i)); fpop(p); return;
        }
        break;
    }
    bad_insn(c, eip);
}

}  // namespace x86
