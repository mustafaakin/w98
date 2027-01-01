// Inline MMX operations shared by the interpreters.
#pragma once
#include "internal.h"
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace x86 {

#define MMX_OPS(X) \
    X(0x60) X(0x61) X(0x62) X(0x63) X(0x64) X(0x65) X(0x66) X(0x67) X(0x68) X(0x69) X(0x6A) X(0x6B) \
    X(0x74) X(0x75) X(0x76) \
    X(0xD1) X(0xD2) X(0xD3) X(0xD5) X(0xD8) X(0xD9) X(0xDB) X(0xDC) X(0xDD) X(0xDF) \
    X(0xE1) X(0xE2) X(0xE5) X(0xE8) X(0xE9) X(0xEB) X(0xEC) X(0xED) X(0xEF) \
    X(0xF1) X(0xF2) X(0xF3) X(0xF5) X(0xF8) X(0xF9) X(0xFA) X(0xFC) X(0xFD) X(0xFE)

#define MI_ __attribute__((always_inline)) static inline

MI_ void mmx_enter(Priv* p) { p->top = 0; p->tags = 0xFF; p->exact_mask = 0; }

#if defined(__aarch64__)
#define M_B(v) vreinterpret_u8_u64(vcreate_u64(v))
#define M_SB(v) vreinterpret_s8_u64(vcreate_u64(v))
#define M_W(v) vreinterpret_u16_u64(vcreate_u64(v))
#define M_SW(v) vreinterpret_s16_u64(vcreate_u64(v))
#define M_D(v) vreinterpret_u32_u64(vcreate_u64(v))
#define M_SD(v) vreinterpret_s32_u64(vcreate_u64(v))
#define M_Q(v) vget_lane_u64(vreinterpret_u64_u32(v), 0)
#define M_QB(v) vget_lane_u64(vreinterpret_u64_u8(v), 0)
#define M_QSB(v) vget_lane_u64(vreinterpret_s64_s8(v) , 0)
#define M_QW(v) vget_lane_u64(vreinterpret_u64_u16(v), 0)
#define M_QSW(v) vget_lane_u64(vreinterpret_u64_s16(v), 0)
#define M_QSD(v) vget_lane_u64(vreinterpret_u64_s32(v), 0)
#define M_CAT(a, b) vcombine_s16(M_SW(a), M_SW(b))

// kind 0 srl 1 sra 2 sll
template <int K, int W> MI_ u64 mmx_shift(u64 a, u64 n) {
    int s = n > 64 ? 64 : (int)n;
    if (K != 2) s = -s;
    if constexpr (W == 16) return K == 1 ? M_QSW(vshl_s16(M_SW(a), vdup_n_s16(s))) : M_QW(vshl_u16(M_W(a), vdup_n_s16(s)));
    else if constexpr (W == 32) return K == 1 ? M_QSD(vshl_s32(M_SD(a), vdup_n_s32(s))) : M_Q(vshl_u32(M_D(a), vdup_n_s32(s)));
    else return vget_lane_u64(vshl_u64(vcreate_u64(a), vdup_n_s64(s)), 0);
}

template <int OP> MI_ u64 mmx_op(u64 a, u64 b) {
    switch (OP) {
    case 0x60: return M_QB(vzip1_u8(M_B(a), M_B(b)));
    case 0x61: return M_QW(vzip1_u16(M_W(a), M_W(b)));
    case 0x62: return (u32)a | b << 32;
    case 0x63: return (u64)vget_lane_s64(vreinterpret_s64_s8(vqmovn_s16(M_CAT(a, b))), 0);
    case 0x64: return M_QB(vcgt_s8(M_SB(a), M_SB(b)));
    case 0x65: return M_QW(vcgt_s16(M_SW(a), M_SW(b)));
    case 0x66: return M_Q(vcgt_s32(M_SD(a), M_SD(b)));
    case 0x67: return M_QB(vqmovun_s16(M_CAT(a, b)));
    case 0x68: return M_QB(vzip2_u8(M_B(a), M_B(b)));
    case 0x69: return M_QW(vzip2_u16(M_W(a), M_W(b)));
    case 0x6A: return a >> 32 | (b & 0xFFFFFFFF00000000ull);
    case 0x6B: return M_QSW(vqmovn_s32(vcombine_s32(M_SD(a), M_SD(b))));
    case 0x74: return M_QB(vceq_u8(M_B(a), M_B(b)));
    case 0x75: return M_QW(vceq_u16(M_W(a), M_W(b)));
    case 0x76: return M_Q(vceq_u32(M_D(a), M_D(b)));
    case 0xD1: return mmx_shift<0, 16>(a, b);
    case 0xD2: return mmx_shift<0, 32>(a, b);
    case 0xD3: return mmx_shift<0, 64>(a, b);
    case 0xE1: return mmx_shift<1, 16>(a, b);
    case 0xE2: return mmx_shift<1, 32>(a, b);
    case 0xF1: return mmx_shift<2, 16>(a, b);
    case 0xF2: return mmx_shift<2, 32>(a, b);
    case 0xF3: return mmx_shift<2, 64>(a, b);
    case 0xD5: return M_QW(vmul_u16(M_W(a), M_W(b)));
    case 0xE5: return M_QSW(vshrn_n_s32(vmull_s16(M_SW(a), M_SW(b)), 16));
    case 0xF5: { int32x4_t m = vmull_s16(M_SW(a), M_SW(b)); return M_QSD(vpadd_s32(vget_low_s32(m), vget_high_s32(m))); }
    case 0xD8: return M_QB(vqsub_u8(M_B(a), M_B(b)));
    case 0xD9: return M_QW(vqsub_u16(M_W(a), M_W(b)));
    case 0xDC: return M_QB(vqadd_u8(M_B(a), M_B(b)));
    case 0xDD: return M_QW(vqadd_u16(M_W(a), M_W(b)));
    case 0xE8: return (u64)M_QSB(vqsub_s8(M_SB(a), M_SB(b)));
    case 0xE9: return M_QSW(vqsub_s16(M_SW(a), M_SW(b)));
    case 0xEC: return (u64)M_QSB(vqadd_s8(M_SB(a), M_SB(b)));
    case 0xED: return M_QSW(vqadd_s16(M_SW(a), M_SW(b)));
    case 0xDB: return a & b;
    case 0xDF: return ~a & b;
    case 0xEB: return a | b;
    case 0xEF: return a ^ b;
    case 0xF8: return M_QB(vsub_u8(M_B(a), M_B(b)));
    case 0xF9: return M_QW(vsub_u16(M_W(a), M_W(b)));
    case 0xFA: return M_Q(vsub_u32(M_D(a), M_D(b)));
    case 0xFC: return M_QB(vadd_u8(M_B(a), M_B(b)));
    case 0xFD: return M_QW(vadd_u16(M_W(a), M_W(b)));
    case 0xFE: return M_Q(vadd_u32(M_D(a), M_D(b)));
    }
    return 0;
}
#undef M_B
#undef M_SB
#undef M_W
#undef M_SW
#undef M_D
#undef M_SD
#undef M_Q
#undef M_QB
#undef M_QSB
#undef M_QW
#undef M_QSW
#undef M_QSD
#undef M_CAT
#endif
#undef MI_

}  // namespace x86
