// Helpers shared by the Win16 GDI and MMSYSTEM translation layers.
#pragma once
#include "w16.h"
#include <algorithm>
#include <cstdlib>

namespace x16 {

// Calls a Win32 API with any mix of integer argument types.
template <class... T> inline u32 call(const char* dll, const char* fn, T... v) { return w32api(dll, fn, {u32(v)...}); }
template <class... T> inline u32 cb16(u32 fn, const char* sig, T... v) { return call16(fn, sig, {u32(v)...}); }

inline u32 H(u32 v) { return h32(u16(v)); }   // 16 -> 32 handle
inline u32 H16(u32 v) { return h16(v); }      // 32 -> 16 handle
inline s32 S(u32 p) { return s16(r16(p)); }
inline s32 I(u32 p) { return s32(r32(p)); }
inline u32 pack(s32 x, s32 y) { return u16(x) | u32(u16(y)) << 16; }
inline u32 pack_at(u32 p) { return pack(I(p), I(p + 4)); }

// Zeroed 32-bit-only scratch memory.
struct Buf {
    u32 p;
    explicit Buf(u32 n) : p(galloc(std::max<u32>(n, 16))) {}
    ~Buf() { if (p) gfree(p); }
    Buf(const Buf&) = delete;
    Buf& operator=(const Buf&) = delete;
    operator u32() const { return p; }
};
struct Str : Buf {
    explicit Str(const std::string& s) : Buf(u32(s.size()) + 1) { memcpy(MEM + p, s.c_str(), s.size() + 1); }
};

// Arrays of 16-bit signed integers <-> 32-bit.
inline void up16(u32 src, u32 dst, int n) { for (int i = 0; i < n; i++) w32(dst + 4 * i, u32(S(src + 2 * i))); }
inline void dn16(u32 src, u32 dst, int n) { for (int i = 0; i < n; i++) w16(dst + 2 * i, u16(r32(src + 4 * i))); }

// Linear address of a global memory handle.
inline u32 gmem_lin(u16 hm) { return hm ? lin16(mkseg(hm, 0)) : 0; }

// A huge pointer that may cross 64K tiles. Tiled selectors normally cover contiguous memory; when they
// do not, the bytes are gathered into a temporary block.
struct Huge {
    u32 p = 0, tmp = 0, seg = 0, n = 0;
    bool back = false;
    Huge() {}
    Huge(u32 s, u32 len, bool writeback = false) { open(s, len, writeback); }
    Huge(const Huge&) = delete;
    ~Huge() { close(); }
    u32 open(u32 s, u32 len, bool writeback) {
        close();
        seg = s; n = len; back = writeback; p = s ? lin16(s) : 0;
        if (!p || !len) return p;
        u32 off = s & 0xffff;
        if (u64(off) + len <= 0x10000) return p;
        Seg16* g0 = seg_get(s >> 16);
        if (!g0 || g0->limit > 0xffff || g0->limit < 0xfff0) return p;  // one long segment, or an overrun
        u32 tiles = u32((u64(off) + len - 1) >> 16);
        bool flat = true;
        for (u32 i = 1; i <= tiles; i++) {
            u32 sel = (s >> 16) + 8 * i;
            Seg16* g = sel <= 0xffff ? seg_get(u16(sel)) : nullptr;
            if (!g || g->code) return p;
            if (g->base != p - off + (i << 16)) flat = false;
        }
        if (flat) return p;
        tmp = galloc(len + 16);
        if (!tmp) return p = 0;
        walk([&](u32 lin, u32 o, u32 k) { memcpy(MEM + tmp + o, MEM + lin, k); });
        return p = tmp;
    }
    template <class F> void walk(F f) {
        u32 o = 0, off = seg & 0xffff, sel = seg >> 16;
        while (o < n) {
            u32 k = std::min(n - o, 0x10000 - off), lin = lin16(mkseg(u16(sel), u16(off)));
            if (lin) f(lin, o, k);
            o += k; off = 0; sel += 8;
        }
    }
    void close() {
        if (tmp) {
            if (back) walk([&](u32 lin, u32 o, u32 k) { memcpy(MEM + lin, MEM + tmp + o, k); });
            gfree(tmp); tmp = 0;
        }
        p = 0;
    }
};

// segptr `off` bytes past `s`, stepping through tiles.
inline u32 huge_add(u32 s, u32 off) {
    u32 o = (s & 0xffff) + off;
    return mkseg(u16((s >> 16) + 8 * (o >> 16)), u16(o));
}

// Table-driven forwarding. Map chars: h handle, d device id or handle (0xffff = -1), anything else passes through.
// ret: 'h' handle, 'w' 16-bit value, 'l' 32-bit value.
struct Fwd { const char* dll; const char* fn; const char* map; char ret; };
inline u32 fwd_arg(char c, u32 v) {
    switch (c) {
    case 'h': return H(v);
    case 'd': return u16(v) == 0xffff ? 0xffffffffu : H(v);
    case 's': return u32(s32(s16(v)));
    }
    return v;
}
inline u32 fwd(const Fwd& f, const A16& a) {
    u32 v[16]; int n = 0;
    for (; f.map[n]; n++) v[n] = fwd_arg(f.map[n], a[n]);
    u32 r;
    switch (n) {
    case 0: r = w32api(f.dll, f.fn, {}); break;
    case 1: r = w32api(f.dll, f.fn, {v[0]}); break;
    case 2: r = w32api(f.dll, f.fn, {v[0], v[1]}); break;
    case 3: r = w32api(f.dll, f.fn, {v[0], v[1], v[2]}); break;
    case 4: r = w32api(f.dll, f.fn, {v[0], v[1], v[2], v[3]}); break;
    case 5: r = w32api(f.dll, f.fn, {v[0], v[1], v[2], v[3], v[4]}); break;
    case 6: r = w32api(f.dll, f.fn, {v[0], v[1], v[2], v[3], v[4], v[5]}); break;
    case 7: r = w32api(f.dll, f.fn, {v[0], v[1], v[2], v[3], v[4], v[5], v[6]}); break;
    case 8: r = w32api(f.dll, f.fn, {v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]}); break;
    case 9: r = w32api(f.dll, f.fn, {v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]}); break;
    case 10: r = w32api(f.dll, f.fn, {v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9]}); break;
    case 11: r = w32api(f.dll, f.fn, {v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10]}); break;
    case 12: r = w32api(f.dll, f.fn, {v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11]}); break;
    case 13: r = w32api(f.dll, f.fn, {v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11], v[12]}); break;
    default: r = w32api(f.dll, f.fn, {v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11], v[12], v[13]}); break;
    }
    return f.ret == 'h' ? H16(r) : f.ret == 'w' ? u16(r) : r;
}
}  // namespace x16

// FWD(mod, ord, name, sig, dll, fn32, map, ret)
#define FWD16(mod, ord, name, sig, dll, fn, map, ret) \
    W16(mod, ord, name, sig) { static const x16::Fwd f{dll, fn, map, ret}; return x16::fwd(f, a); }
