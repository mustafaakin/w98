// MMX interpreter.
#include "internal.h"
#include "mmx.h"
#include <algorithm>

namespace x86 {

bool mmx_is(u8 op) {
    switch (op) {
    case 0x60 ... 0x6B: case 0x6E: case 0x6F: case 0x71 ... 0x76: case 0x7E: case 0x7F:
    case 0xD1 ... 0xD3: case 0xD5: case 0xD8: case 0xD9: case 0xDB ... 0xDD: case 0xDF:
    case 0xE1: case 0xE2: case 0xE5: case 0xE8: case 0xE9: case 0xEB ... 0xED: case 0xEF:
    case 0xF1 ... 0xF3: case 0xF5: case 0xF8 ... 0xFA: case 0xFC ... 0xFE:
        return true;
    }
    return false;
}

#if defined(__aarch64__)
bool mmx_exec(Cpu* c, u8 op, u8 modrm, u32 ea, u8 imm) {
    Priv* p = P(c);
    bool isreg = (modrm >> 6) == 3;
    int g = (modrm >> 3) & 7, m = modrm & 7;
    mmx_enter(p);
    if (op == 0x6E) { p->mm[g] = isreg ? c->r[m] : r32(ea); return true; }
    if (op == 0x7E) { if (isreg) c->r[m] = (u32)p->mm[g]; else W<u32>(ea, (u32)p->mm[g]); return true; }
    if (op == 0x7F) { if (isreg) p->mm[m] = p->mm[g]; else W<u64>(ea, p->mm[g]); return true; }
    if (op == 0x6F) { p->mm[g] = isreg ? p->mm[m] : rd<u64>(ea); return true; }
    if (op >= 0x71 && op <= 0x73) {
        u64 v = p->mm[m];
        switch ((op - 0x71) << 4 | g) {
        case 0x02: v = mmx_shift<0, 16>(v, imm); break;
        case 0x04: v = mmx_shift<1, 16>(v, imm); break;
        case 0x06: v = mmx_shift<2, 16>(v, imm); break;
        case 0x12: v = mmx_shift<0, 32>(v, imm); break;
        case 0x14: v = mmx_shift<1, 32>(v, imm); break;
        case 0x16: v = mmx_shift<2, 32>(v, imm); break;
        case 0x22: v = mmx_shift<0, 64>(v, imm); break;
        case 0x26: v = mmx_shift<2, 64>(v, imm); break;
        default: return false;
        }
        p->mm[m] = v;
        return true;
    }
    u64 a = p->mm[g], b = (op <= 0x62 && !isreg) ? (u64)r32(ea) : isreg ? p->mm[m] : rd<u64>(ea);
    switch (op) {
#define X(o) case o: p->mm[g] = mmx_op<o>(a, b); return true;
    MMX_OPS(X)
#undef X
    }
    return false;
}
#else
union V { u64 q; u32 d[2]; s32 sd[2]; u16 w[4]; s16 sw[4]; u8 b[8]; s8 sb[8]; };

template <class T> static T sat(s64 v) {
    s64 lo, hi;
    if constexpr (sizeof(T) == 1) { lo = (T)-1 < 0 ? -128 : 0; hi = (T)-1 < 0 ? 127 : 255; }
    else { lo = (T)-1 < 0 ? -32768 : 0; hi = (T)-1 < 0 ? 32767 : 65535; }
    return (T)std::clamp(v, lo, hi);
}

static u64 mshift(int kind, int w, u64 a, u64 n) {  // kind 0 srl 1 sra 2 sll
    V x{a};
    if (w == 64) {
        if (n > 63) return 0;
        return kind == 0 ? a >> n : a << n;
    }
    if (w == 16) for (int i = 0; i < 4; i++) {
        if (kind == 0) x.w[i] = n > 15 ? 0 : x.w[i] >> n;
        else if (kind == 1) x.sw[i] = x.sw[i] >> (n > 15 ? 15 : n);
        else x.w[i] = n > 15 ? 0 : (u16)(x.w[i] << n);
    } else for (int i = 0; i < 2; i++) {
        if (kind == 0) x.d[i] = n > 31 ? 0 : x.d[i] >> n;
        else if (kind == 1) x.sd[i] = x.sd[i] >> (n > 31 ? 31 : n);
        else x.d[i] = n > 31 ? 0 : x.d[i] << n;
    }
    return x.q;
}

bool mmx_exec(Cpu* c, u8 op, u8 modrm, u32 ea, u8 imm) {
    Priv* p = P(c);
    bool isreg = (modrm >> 6) == 3;
    int g = (modrm >> 3) & 7, m = modrm & 7;
    p->top = 0; p->tags = 0xFF; p->exact_mask = 0;
    if (op == 0x6E) { p->mm[g] = isreg ? c->r[m] : r32(ea); return true; }
    if (op == 0x7E) { if (isreg) c->r[m] = (u32)p->mm[g]; else W<u32>(ea, (u32)p->mm[g]); return true; }
    if (op == 0x7F) { if (isreg) p->mm[m] = p->mm[g]; else W<u64>(ea, p->mm[g]); return true; }
    if (op >= 0x71 && op <= 0x73) {
        int w = 16 << (op - 0x71);
        int kind = g == 2 ? 0 : g == 4 ? 1 : g == 6 ? 2 : -1;
        if (kind < 0 || (kind == 1 && w == 64)) return false;
        p->mm[m] = mshift(kind, w, p->mm[m], imm);
        return true;
    }
    V a{p->mm[g]}, b{(op <= 0x62 && !isreg) ? (u64)r32(ea) : isreg ? p->mm[m] : rd<u64>(ea)}, r{0};
#define L(n, f, e) for (int i = 0; i < n; i++) r.f[i] = (e)
    switch (op) {
    case 0x60: for (int i = 0; i < 4; i++) { r.b[2*i] = a.b[i]; r.b[2*i+1] = b.b[i]; } break;
    case 0x61: for (int i = 0; i < 2; i++) { r.w[2*i] = a.w[i]; r.w[2*i+1] = b.w[i]; } break;
    case 0x62: r.d[0] = a.d[0]; r.d[1] = b.d[0]; break;
    case 0x63: for (int i = 0; i < 4; i++) { r.sb[i] = sat<s8>(a.sw[i]); r.sb[i+4] = sat<s8>(b.sw[i]); } break;
    case 0x64: L(8, b, a.sb[i] > b.sb[i] ? 0xFF : 0); break;
    case 0x65: L(4, w, a.sw[i] > b.sw[i] ? 0xFFFF : 0); break;
    case 0x66: L(2, d, a.sd[i] > b.sd[i] ? ~0u : 0); break;
    case 0x67: for (int i = 0; i < 4; i++) { r.b[i] = sat<u8>(a.sw[i]); r.b[i+4] = sat<u8>(b.sw[i]); } break;
    case 0x68: for (int i = 0; i < 4; i++) { r.b[2*i] = a.b[i+4]; r.b[2*i+1] = b.b[i+4]; } break;
    case 0x69: for (int i = 0; i < 2; i++) { r.w[2*i] = a.w[i+2]; r.w[2*i+1] = b.w[i+2]; } break;
    case 0x6A: r.d[0] = a.d[1]; r.d[1] = b.d[1]; break;
    case 0x6B: r.sw[0] = sat<s16>(a.sd[0]); r.sw[1] = sat<s16>(a.sd[1]); r.sw[2] = sat<s16>(b.sd[0]); r.sw[3] = sat<s16>(b.sd[1]); break;
    case 0x6F: r = b; break;
    case 0x74: L(8, b, a.b[i] == b.b[i] ? 0xFF : 0); break;
    case 0x75: L(4, w, a.w[i] == b.w[i] ? 0xFFFF : 0); break;
    case 0x76: L(2, d, a.d[i] == b.d[i] ? ~0u : 0); break;
    case 0xD1: r.q = mshift(0, 16, a.q, b.q); break;
    case 0xD2: r.q = mshift(0, 32, a.q, b.q); break;
    case 0xD3: r.q = mshift(0, 64, a.q, b.q); break;
    case 0xE1: r.q = mshift(1, 16, a.q, b.q); break;
    case 0xE2: r.q = mshift(1, 32, a.q, b.q); break;
    case 0xF1: r.q = mshift(2, 16, a.q, b.q); break;
    case 0xF2: r.q = mshift(2, 32, a.q, b.q); break;
    case 0xF3: r.q = mshift(2, 64, a.q, b.q); break;
    case 0xD5: L(4, w, (u16)(a.w[i] * b.w[i])); break;
    case 0xE5: L(4, sw, (s16)((a.sw[i] * b.sw[i]) >> 16)); break;
    case 0xF5: for (int i = 0; i < 2; i++) r.d[i] = (u32)(a.sw[2*i] * b.sw[2*i]) + (u32)(a.sw[2*i+1] * b.sw[2*i+1]); break;
    case 0xD8: L(8, b, sat<u8>(a.b[i] - b.b[i])); break;
    case 0xD9: L(4, w, sat<u16>(a.w[i] - b.w[i])); break;
    case 0xDC: L(8, b, sat<u8>(a.b[i] + b.b[i])); break;
    case 0xDD: L(4, w, sat<u16>(a.w[i] + b.w[i])); break;
    case 0xE8: L(8, sb, sat<s8>(a.sb[i] - b.sb[i])); break;
    case 0xE9: L(4, sw, sat<s16>(a.sw[i] - b.sw[i])); break;
    case 0xEC: L(8, sb, sat<s8>(a.sb[i] + b.sb[i])); break;
    case 0xED: L(4, sw, sat<s16>(a.sw[i] + b.sw[i])); break;
    case 0xDB: r.q = a.q & b.q; break;
    case 0xDF: r.q = ~a.q & b.q; break;
    case 0xEB: r.q = a.q | b.q; break;
    case 0xEF: r.q = a.q ^ b.q; break;
    case 0xF8: L(8, b, (u8)(a.b[i] - b.b[i])); break;
    case 0xF9: L(4, w, (u16)(a.w[i] - b.w[i])); break;
    case 0xFA: L(2, d, a.d[i] - b.d[i]); break;
    case 0xFC: L(8, b, (u8)(a.b[i] + b.b[i])); break;
    case 0xFD: L(4, w, (u16)(a.w[i] + b.w[i])); break;
    case 0xFE: L(2, d, a.d[i] + b.d[i]); break;
    default: return false;
    }
#undef L
    p->mm[g] = r.q;
    return true;
}

#endif

}  // namespace x86
