// x86-32 instruction decoder used by the JIT.
#include "internal.h"

namespace x86 {

enum : u8 { M = 1, I8 = 2, IV = 4, I16 = 8, MO = 16, X = 32, G3 = 64, FAR = 128 };

static u8 t1[256], t2[256];
static bool v1[256], v2[256];

static void init_tables() {
    auto s1 = [](int a, int b, u8 f) { for (int i = a; i <= b; i++) { t1[i] = f; v1[i] = true; } };
    auto s2 = [](int a, int b, u8 f) { for (int i = a; i <= b; i++) { t2[i] = f; v2[i] = true; } };
    for (int i = 0; i < 0x40; i += 8) { s1(i, i + 3, M); s1(i + 4, i + 4, I8); s1(i + 5, i + 5, IV); s1(i + 6, i + 7, 0); }
    v1[0x0F] = false;
    s1(0x40, 0x61, 0);
    s1(0x62, 0x62, M); s1(0x6C, 0x6F, 0);
    s1(0x68, 0x68, IV); s1(0x69, 0x69, M | IV); s1(0x6A, 0x6A, I8); s1(0x6B, 0x6B, M | I8);
    s1(0x70, 0x7F, I8);
    s1(0x80, 0x80, M | I8); s1(0x81, 0x81, M | IV); s1(0x82, 0x83, M | I8);
    s1(0x84, 0x8F, M);
    s1(0x90, 0x99, 0); s1(0x9A, 0x9A, FAR); s1(0x9B, 0x9F, 0);
    s1(0xA0, 0xA3, MO); s1(0xA4, 0xA7, 0); s1(0xA8, 0xA8, I8); s1(0xA9, 0xA9, IV); s1(0xAA, 0xAF, 0);
    s1(0xB0, 0xB7, I8); s1(0xB8, 0xBF, IV);
    s1(0xC0, 0xC1, M | I8); s1(0xC2, 0xC2, I16); s1(0xC3, 0xC3, 0); s1(0xC4, 0xC5, M);
    s1(0xC6, 0xC6, M | I8); s1(0xC7, 0xC7, M | IV); s1(0xC8, 0xC8, I16 | I8); s1(0xC9, 0xC9, 0);
    s1(0xCA, 0xCA, I16); s1(0xCB, 0xCC, 0); s1(0xCD, 0xCD, I8); s1(0xCE, 0xCF, 0);
    s1(0xD0, 0xD3, M); s1(0xD4, 0xD5, I8); s1(0xD6, 0xD7, 0); s1(0xD8, 0xDF, M);
    s1(0xE0, 0xE7, I8); s1(0xEC, 0xEF, 0); s1(0xE8, 0xE9, IV); s1(0xEA, 0xEA, FAR); s1(0xEB, 0xEB, I8);
    s1(0xF5, 0xF5, 0); s1(0xF6, 0xF6, M | G3 | I8); s1(0xF7, 0xF7, M | G3 | IV);
    s1(0xF8, 0xFD, 0); s1(0xFE, 0xFF, M);

    s2(0x0B, 0x0B, 0); s2(0x0D, 0x0D, M); s2(0x18, 0x1F, M); s2(0x31, 0x31, 0);
    s2(0x40, 0x4F, M); s2(0x77, 0x77, 0); s2(0x80, 0x8F, IV); s2(0x90, 0x9F, M);
    s2(0xA0, 0xA2, 0); s2(0xA3, 0xA3, M); s2(0xA4, 0xA4, M | I8); s2(0xA5, 0xA5, M);
    s2(0xA8, 0xA9, 0); s2(0xAB, 0xAB, M); s2(0xAC, 0xAC, M | I8); s2(0xAD, 0xAD, M); s2(0xAF, 0xB7, M);
    s2(0xBA, 0xBA, M | I8); s2(0xBB, 0xC1, M); s2(0xC7, 0xC7, M); s2(0xC8, 0xCF, 0);
    for (int i = 0; i < 256; i++) if (mmx_is(i)) s2(i, i, (i >= 0x71 && i <= 0x73) ? (M | I8) : M);
}

bool decode(u32 eip, Insn& in) {
    static bool inited = (init_tables(), true);
    (void)inited;
    memset(&in, 0, sizeof in);
    in.eip = eip;
    in.base = in.index = -1;
    u32 ip = eip;
    auto f8 = [&]() -> u8 { return MEM[ip++]; };
    auto f16 = [&]() -> u32 { u32 v = r16(ip); ip += 2; return v; };
    auto f32 = [&]() -> u32 { u32 v = r32(ip); ip += 4; return v; };
    u8 op;
    for (;;) {
        if (ip - eip > 14) return false;
        op = f8();
        switch (op) {
        case 0x26: case 0x2E: case 0x36: case 0x3E: case 0x64: case 0x65: in.seg = op; continue;
        case 0x66: in.o16 = true; continue;
        case 0x67: in.a16 = true; continue;
        case 0xF0: in.lock = true; continue;
        case 0xF2: case 0xF3: in.rep = op; continue;
        }
        break;
    }
    u8 f;
    if (op == 0x0F) {
        op = f8();
        in.op = 0x100 | op;
        if (!v2[op]) return false;
        if (mmx_is(op) && (in.o16 || in.rep)) return false;
        f = t2[op];
    } else {
        in.op = op;
        if (!v1[op]) return false;
        f = t1[op];
    }
    if (f & M) {
        in.has_modrm = true;
        u8 m = in.modrm = f8();
        in.mod = m >> 6; in.reg = (m >> 3) & 7; in.rm = m & 7;
        if (in.mod != 3) {
            in.mem = true;
            if (in.a16) {
                if (in.mod == 0 && in.rm == 6) in.disp = f16();
                else if (in.mod == 1) in.disp = (s8)f8();
                else if (in.mod == 2) in.disp = f16();
            } else {
                if (in.rm == 4) {
                    u8 sib = f8();
                    int idx = (sib >> 3) & 7, b = sib & 7;
                    if (idx != 4) { in.index = idx; in.scale = sib >> 6; }
                    if (b == 5 && in.mod == 0) in.disp = f32(); else in.base = b;
                } else if (in.rm == 5 && in.mod == 0) in.disp = f32();
                else in.base = in.rm;
                if (in.mod == 1) in.disp = (s8)f8();
                else if (in.mod == 2) in.disp = f32();
            }
        }
    }
    if (f & G3) { if (in.reg > 1) f &= ~(I8 | IV); }
    if (f & MO) { in.mem = true; in.disp = in.a16 ? f16() : f32(); }
    if (f & FAR) { in.imm = in.o16 ? f16() : f32(); in.imm2 = f16(); }
    if (f & I16) in.imm = f16();
    if (f & I8) { u32 v = f8(); if (f & I16) in.imm2 = v; else in.imm = v; }
    if (f & IV) in.imm = in.o16 ? f16() : f32();
    in.len = ip - eip;
    in.ok = true;
    return true;
}

u32 cc_flags(int cc) {
    static const u32 t[8] = {F_OF, F_CF, F_ZF, F_CF | F_ZF, F_SF, F_PF, F_SF | F_OF, F_SF | F_OF | F_ZF};
    return t[(cc >> 1) & 7];
}

bool is_branch(const Insn& in) {
    u32 o = in.op;
    if ((o >= 0x70 && o <= 0x7F) || (o >= 0x180 && o <= 0x18F) || (o >= 0xE0 && o <= 0xE3)) return true;
    switch (o) {
    case 0x9A: case 0xC2: case 0xC3: case 0xCA: case 0xCB: case 0xCC: case 0xCD: case 0xCE: case 0xCF:
    case 0xE8: case 0xE9: case 0xEA: case 0xEB: case 0x10B: return true;
    case 0xFF: return in.reg >= 2 && in.reg <= 5;
    }
    return false;
}

u32 flag_use(const Insn& in, u32* wr) {
    u32 o = in.op;
    *wr = 0;
    auto alu = [&](int k) -> u32 { *wr = F_ARITH; return (k == 2 || k == 3) ? F_CF : 0; };
    if (o < 0x40) {
        if ((o & 7) < 6) return alu(o >> 3);
        if (o >= 0x27) { *wr = F_ARITH; return F_ARITH; }
        return 0;
    }
    switch (o) {
    case 0x40 ... 0x4F: *wr = F_ARITH & ~F_CF; return 0;
    case 0x50 ... 0x61: case 0x68: case 0x6A: case 0x6C ... 0x6F: return 0;
    case 0x62: return F_ARITH;  // may raise
    case 0x69: case 0x6B: case 0x1AF: *wr = F_ARITH; return 0;
    case 0x70 ... 0x7F: case 0x140 ... 0x14F: case 0x180 ... 0x19F: return cc_flags(o & 15);
    case 0x80 ... 0x83: return alu(in.reg);
    case 0x84: case 0x85: case 0xA8: case 0xA9: *wr = F_ARITH; return 0;
    case 0x86 ... 0x9B: case 0xA0 ... 0xA5: case 0xAA ... 0xAD: case 0xB0 ... 0xBF: return 0;
    case 0x9C: case 0x9F: return F_ARITH;
    case 0x9D: *wr = F_ARITH; return 0;
    case 0x9E: *wr = F_ARITH & ~F_OF; return 0;
    case 0xA6: case 0xA7: case 0xAE: case 0xAF: if (!in.rep) *wr = F_ARITH; return 0;
    case 0xC0: case 0xC1: case 0xD0 ... 0xD3: {
        u32 cnt = o >= 0xD2 ? 0 : o >= 0xD0 ? 1 : (in.imm & 31);
        if (o >= 0xD2) return F_ARITH;  // may be a no-op
        if (!cnt) return 0;
        if (in.reg < 4) { *wr = F_CF | F_OF; return in.reg >= 2 ? F_CF : 0; }
        *wr = F_ARITH; return 0;
    }
    case 0x1A4: case 0x1AC: if (in.imm & 31) *wr = F_ARITH; return 0;
    case 0x1A5: case 0x1AD: return F_ARITH;
    case 0xC2 ... 0xCB: case 0xD7: return 0;
    case 0xCC: case 0xCD: case 0x10B: return F_ARITH;
    case 0xCE: return F_OF;
    case 0xCF: return 0;
    case 0xD4: *wr = F_ARITH; return in.imm ? 0 : F_ARITH;
    case 0xD5: *wr = F_ARITH; return 0;
    case 0xD6: return F_CF;
    case 0xD8 ... 0xDF:
        if (!in.mem) {
            if ((o == 0xDA || o == 0xDB) && in.reg < 4) { static const int cc[4] = {2, 4, 6, 10}; return cc_flags(cc[in.reg]); }
            if ((o == 0xDB || o == 0xDF) && (in.reg == 5 || in.reg == 6)) *wr = F_ARITH;
        }
        return 0;
    case 0xE0: case 0xE1: return F_ZF;
    case 0xE2 ... 0xEF: return 0;
    case 0xF5: return F_CF;
    case 0xF8: case 0xF9: *wr = F_CF; return 0;
    case 0xFA ... 0xFD: return 0;
    case 0xF6: case 0xF7: if (in.reg != 2) *wr = F_ARITH; return in.reg >= 6 ? F_ARITH : 0;
    case 0xFE: case 0xFF: if (in.reg < 2) *wr = F_ARITH & ~F_CF; return 0;
    case 0x1A3: case 0x1AB: case 0x1B3: case 0x1BB: case 0x1BA: *wr = F_CF; return 0;
    case 0x1B0: case 0x1B1: case 0x1C0: case 0x1C1: *wr = F_ARITH; return 0;
    case 0x1BC: case 0x1BD: case 0x1C7: *wr = F_ZF; return 0;
    }
    if (o >= 0x100) return 0;
    return F_ARITH;
}

}  // namespace x86
