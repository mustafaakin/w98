// Win16 MSVIDEO over the 32-bit msvfw32.
#include "mm16.h"

using namespace x16;
using namespace mm16;

template <class... T> static inline u32 V(const char* fn, T... v) { return call("msvfw32.dll", fn, v...); }
#define V16(ord, name, sig) W16(MSVIDEO, ord, name, sig)

namespace {
enum : u32 { IC_UNSUP = u32(-1), IC_PARAM = u32(-6), IC_HANDLE = u32(-8) };
constexpr u32 VIDC = 0x63646976;

std::string fcc(u32 f) { char b[5] = {}; memcpy(b, &f, 4); return b; }
bool is_vidc(u32 f) { return (f | 0x20202020) == VIDC; }

// ICINFO: 568 bytes with wide strings on Win32, 296 with ANSI strings on Win16.
void info_down(u32 s, u32 d, u32 cap) {
    u8 o[296] = {};
    memcpy(o, MEM + s, 24);
    u32 sz = 296; memcpy(o, &sz, 4);
    auto str = [&](int so, int dof, int n) { for (int i = 0; i < n - 1; i++) { u16 c = r16(s + so + 2 * i); if (!c) break; o[dof + i] = c < 256 ? u8(c) : '?'; } };
    str(24, 24, 16); str(56, 40, 128); str(312, 168, 128);
    memcpy(MEM + d, o, std::min<u32>(cap, 296));
}
u32 get_info(u32 h, u32 d, u32 cap) {
    if (!d) return 296;
    Buf b(568); w32(b, 568);
    s32 r = V("ICGetInfo", h, b.p, 568);
    if (r <= 0) return r;
    info_down(b, d, cap);
    return std::min<u32>(cap, 296);
}

// Codecs that only exist as 16-bit drivers are hosted natively.
u16 open_native(u32 type, u32 handler, u32 mode) {
    std::string alias = lower(fcc(type) + "." + fcc(handler));
    Str s("drivers"), k(alias), e(""), f("system.ini"); Buf o(256);
    if (!call("kernel32.dll", "GetPrivateProfileStringA", s.p, k.p, e.p, o.p, 256, f.p)) return 0;
    Tmp16 t = tmp16(36);
    u32 v[5] = {36, type, handler, 0x104, mode};
    memcpy(MEM + t.lin, v, 20);
    return drv_open16(alias, "drivers", t.seg);
}
u32 ic_open(u32 type, u32 handler, u32 mode) {
    if (is_vidc(type)) if (u16 h = arbc_open(handler)) return h;
    if (u32 h = V("ICOpen", type, handler, mode)) return h16(h);
    return open_native(type, handler, mode);
}
u32 ic_close(u32 h) {
    if (arbc_is(h)) return arbc_close(h);
    if (drv_is16(h)) { drv_close16(h, 0, 0); return 0; }
    u32 v = H(h), r = V("ICClose", v);
    if (!r) h16_drop(v);
    return r;
}

void ptrs(u32 s, u32 d, int from, int n) { for (int i = from; i < from + n; i++) w32(d + 4 * i, lin16(r32(s + 4 * i))); }

u32 ic_send(u32 h, u32 msg, u32 a, u32 b) {
    if (arbc_is(h)) return arbc_send(h, msg, a, b);
    if (drv_is16(h)) return drv_send16(h, msg, a, b);
    u32 v = H(h), p = lin16(a);
    Buf t(80);
    switch (msg) {
    case 0x5002: return get_info(v, p, b);
    case 0x5000: case 0x5001: case 0x501e: case 0x501f: case 0x5020: case 0x4029: case 0x402a: case 0x4020:
        return V("ICSendMessage", v, msg, p, b);
    case 0x500a: case 0x500b: return V("ICSendMessage", v, msg, a == 0xffffffff ? a : H(a), b);
    case 0x5028: case 0x5029: return V("ICSendMessage", v, msg, a, lin16(b));
    case 0x4004: case 0x4005: case 0x4006: case 0x4007: case 0x400a: case 0x400b: case 0x400c:
    case 0x401d: case 0x401e: case 0x401f: case 0x4010: case 0x4033:
        return V("ICSendMessage", v, msg, p, lin16(b));
    case 0x4008:
        if (!p) return IC_PARAM;
        memcpy(MEM + t.p, MEM + p, 48); ptrs(p, t, 1, 6); ptrs(p, t, 10, 2);
        return V("ICSendMessage", v, msg, t.p, 48);
    case 0x400d:
        if (!p) return IC_PARAM;
        memcpy(MEM + t.p, MEM + p, 24); ptrs(p, t, 1, 4);
        return V("ICSendMessage", v, msg, t.p, 24);
    case 0x403c: case 0x403d: case 0x403e:
        if (!p) return IC_PARAM;
        w32(t, r32(p)); ptrs(p, t, 1, 4); up16(p + 20, t + 20, 8);
        return V("ICSendMessage", v, msg, t.p, 52);
    case 0x400f:
        if (!p) return IC_PARAM;
        w32(t, r32(p));
        for (int i = 0; i < 3; i++) w32(t + 4 + 4 * i, H(r16(p + 4 + 2 * i)));
        up16(p + 10, t + 16, 4); w32(t + 32, lin16(r32(p + 18))); up16(p + 22, t + 36, 4);
        memcpy(MEM + t.p + 52, MEM + p + 30, 8);
        return V("ICSendMessage", v, msg, t.p, 60);
    case 0x4021:
        if (!p) return IC_PARAM;
        memcpy(MEM + t.p, MEM + p, 20); ptrs(p, t, 1, 2);
        return V("ICSendMessage", v, msg, t.p, 20);
    case 0x4022:
        if (!p) return IC_PARAM;
        up16(p, t, 4);
        return V("ICSendMessage", v, msg, t.p, 16);
    case 0x4024: return V("ICSendMessage", v, msg, H(a), b);
    case 0x4032: {
        if (!p) return IC_PARAM;
        w32(t, r32(p)); ptrs(p, t, 1, 2); up16(p + 12, t + 12, 4); w32(t + 28, H(r16(p + 20)));
        return V("ICSendMessage", v, msg, t.p, 32);
    }
    case 0x4046: case 0x4048: return IC_UNSUP;
    }
    if (msg >= 0x4000 && msg < 0x5000 && msg != 0x4009 && msg != 0x400e && msg != 0x4012 && msg != 0x4013 && msg != 0x4015 &&
        msg != 0x4023 && (msg < 0x4025 || msg > 0x4028) && msg != 0x403f) {
        // Private codec messages: translate what looks like a pointer.
        return V("ICSendMessage", v, msg, p ? p : a, lin16(b) ? lin16(b) : b);
    }
    return V("ICSendMessage", v, msg, a, b);
}
std::map<u32, std::pair<u32, u16>> ddbuf;
}  // namespace

V16(2, VideoForWindowsVersion, "") { return V("VideoForWindowsVersion"); }
V16(3, DllEntryPoint, "lwwwlw") { return 1; }
V16(22, VideoCapDriverDescAndVer, "wpwpw") { return 0; }

V16(102, DrawDibOpen, "") { return h16(V("DrawDibOpen")); }
V16(103, DrawDibClose, "w") {
    u32 v = H(a[0]), r = V("DrawDibClose", v);
    if (auto it = ddbuf.find(v); it != ddbuf.end()) { seg_free(it->second.second); ddbuf.erase(it); }
    if (r) h16_drop(v);
    return u16(r);
}
V16(104, DrawDibBegin, "wwsspssw") { return u16(V("DrawDibBegin", H(a[0]), H(a[1]), a[2], a[3], a[4], a[5], a[6], a[7])); }
V16(105, DrawDibEnd, "w") { return u16(V("DrawDibEnd", H(a[0]))); }
V16(106, DrawDibDraw, "wwssssppssssw") {
    return u16(V("DrawDibDraw", H(a[0]), H(a[1]), a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10], a[11], a[12]));
}
V16(108, DrawDibGetPalette, "w") { return h16(V("DrawDibGetPalette", H(a[0]))); }
V16(110, DrawDibSetPalette, "ww") { return u16(V("DrawDibSetPalette", H(a[0]), H(a[1]))); }
V16(111, DrawDibChangePalette, "wssp") { return u16(V("DrawDibChangePalette", H(a[0]), a[1], a[2], a[3])); }
V16(112, DrawDibRealize, "www") {
    u32 pal = V("DrawDibGetPalette", H(a[0])), dc = H(a[1]);
    if (!pal || !dc) return 0;
    u32 old = call("gdi32.dll", "SelectPalette", dc, pal, a[2]);
    if (!old) return 0;
    u32 r = call("gdi32.dll", "RealizePalette", dc);
    call("gdi32.dll", "SelectPalette", dc, old, 1);
    return u16(r);
}
V16(113, DrawDibTime, "wp") { return u16(V("DrawDibTime", H(a[0]), a[1])); }
V16(114, DrawDibProfileDisplay, "p") { return u16(V("DrawDibProfileDisplay", a[0])); }
V16(118, DrawDibStart, "wl") { return u16(V("DrawDibStart", H(a[0]), a[1])); }
V16(119, DrawDibStop, "w") { return u16(V("DrawDibStop", H(a[0]))); }
V16(120, DrawDibGetBuffer, "wplw") {
    Buf b(64); u32 v = H(a[0]), bits = V("DrawDibGetBuffer", v, b.p, 40, a[3]);
    if (!bits) return 0;
    if (a[1]) memcpy(MEM + a[1], MEM + b.p, std::min<u32>(a[2], 40));
    auto& e = ddbuf[v];
    if (e.second) seg_free(e.second);
    e = {bits, seg_alloc(bits, std::max<u32>(r32(b + 20), 4))};
    return mkseg(e.second, 0);
}

V16(200, ICInfo, "llp") {
    if (!a[2]) return 0;
    Buf b(568); w32(b, 568);
    if (!V("ICInfo", a[0], a[1], b.p)) return 0;
    u32 cap = r32(a[2]);
    info_down(b, a[2], cap && cap < 296 ? cap : 296);
    return 1;
}
V16(203, ICOpen, "llw") { return ic_open(a[0], a[1], a[2]); }
V16(204, ICClose, "w") { return ic_close(a[0]); }
V16(205, ICSendMessage, "wwll") { return ic_send(a[0], a[1], a[2], a[3]); }
V16(206, ICOpenFunction, "llwS") {
    Tmp16 t = tmp16(36);
    u32 v[5] = {36, a[0], a[1], 0x104, a[2]};
    memcpy(MEM + t.lin, v, 20);
    return drv_open_fn16(a[3], t.seg);
}
V16(207, _ICMessage, "www") {
    u32 n = a[2];
    Tmp16 t = tmp16(n + 4);
    memcpy(MEM + t.lin, MEM + a.sp + 6, n);
    return ic_send(a[0], a[1], t.seg, n);
}
V16(212, ICGetInfo, "wpl") {
    if (arbc_is(a[0]) || drv_is16(a[0])) return ic_send(a[0], 0x5002, arg16(a, 1), a[2]);
    return get_info(H(a[0]), a[1], a[2]);
}
V16(213, ICLocate, "llppw") {
    if (is_vidc(a[0]) && a[2]) if (u16 h = arbc_open(a[1] ? a[1] : r32(a[2] + 16))) {
        if (!arbc_send(h, 0x400b, arg16(a, 2), arg16(a, 3))) return h;
        arbc_close(h);
    }
    return h16(V("ICLocate", a[0], a[1], a[2], a[3], a[4]));
}
V16(224, _ICCompress, "wllllllllllll") {
    Tmp16 t = tmp16(48);
    for (int i = 0; i < 12; i++) w32(t.lin + 4 * i, a[1 + i]);
    return ic_send(a[0], 0x4008, t.seg, 48);
}
V16(230, _ICDecompress, "wlllll") {
    Tmp16 t = tmp16(24);
    for (int i = 0; i < 5; i++) w32(t.lin + 4 * i, a[1 + i]);
    return ic_send(a[0], 0x400d, t.seg, 24);
}
V16(232, _ICDrawBegin, "wlwwwsssslssss") {
    Tmp16 t = tmp16(40);
    memcpy(MEM + t.lin, MEM + a.sp + 2, 38);  // the cdecl arguments already have the ICDRAWBEGIN16 layout
    return ic_send(a[0], 0x400f, t.seg, 38);
}
V16(234, _ICDraw, "wlllll") {
    Tmp16 t = tmp16(20);
    for (int i = 0; i < 5; i++) w32(t.lin + 4 * i, a[1 + i]);
    return ic_send(a[0], 0x4021, t.seg, 20);
}
V16(239, ICGetDisplayFormat, "wppsss") {
    if (arbc_is(a[0])) return arbc_send(a[0], 0x400a, arg16(a, 1), arg16(a, 2)) ? 0 : a[0];
    return h16(V("ICGetDisplayFormat", H(a[0]), a[1], a[2], a[3], a[4], a[5]));
}
V16(250, _MCIWndCreate, "wwlp") { return h16(V("MCIWndCreateA", H(a[0]), 0, a[2], a[3])); }
V16(251, _MCIWndRegisterClass, "") { return u16(V("MCIWndRegisterClass")); }
