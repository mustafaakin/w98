#include "audio.h"

using namespace aud;

namespace {
enum : u32 { J_PARMS = 165, J_NOCANDO = 166, J_UNPLUGGED = 167 };
constexpr u32 NUMDEVS = 16, NUMBTN = 10;

u32 check(u32 id) { return id >= NUMDEVS ? u32(MM_BADDEVICEID) : id || !g_pad.on ? u32(J_UNPLUGGED) : 0; }

int dpx() { return !!(g_pad.buttons & 0x800) - !!(g_pad.buttons & 0x400); }
int dpy() { return !!(g_pad.buttons & 0x200) - !!(g_pad.buttons & 0x100); }
u32 axis(float f, int dp) {
    if (dp) f = dp;
    if (!std::isfinite(f)) f = 0;
    return u32(lroundf((std::clamp(f, -1.f, 1.f) + 1) * 32767.5f));
}
u32 buttons() { return (g_pad.buttons & 0xFF) | (g_pad.buttons >> 4 & 0x300); }
u32 pov() {
    int x = dpx(), y = dpy();
    if (!x && !y) return 0xFFFF;
    int a = (int)lround(atan2(x, -y) * 18000 / M_PI);
    return a < 0 ? a + 36000 : a;
}

struct { bool on, changed; u32 hwnd, thresh, lx, ly, lb; u64 period, next; } cap;
}  // namespace

void aud::joy_tick(u64 t) {
    if (!cap.on || !g_pad.on || t < cap.next) return;
    cap.next = t + cap.period;
    u32 x = axis(g_pad.x, dpx()), y = axis(g_pad.y, dpy()), b = buttons() & 15, lp = x | y << 16;
    if (!cap.changed || u32(abs(int(x) - int(cap.lx))) > cap.thresh || u32(abs(int(y) - int(cap.ly))) > cap.thresh) {
        post_message(cap.hwnd, 0x3A0, b, lp);
        cap.lx = x; cap.ly = y;
    }
    u32 diff = b ^ cap.lb;
    if (diff & b) post_message(cap.hwnd, 0x3B5, b | (diff & b) << 8, lp);
    if (diff & ~b) post_message(cap.hwnd, 0x3B7, b | (diff & ~b) << 8, lp);
    cap.lb = b;
}

API("winmm.dll", joyGetNumDevs, 0) { return NUMDEVS; }

API("winmm.dll", joyGetDevCapsA, 3) {
    if (u32 e = check(a[0])) return e;
    if (!gok(a[1])) return J_PARMS;
    u8 c[404] = {};
    auto p32 = [&](int o, u32 v) { memcpy(c + o, &v, 4); };
    c[0] = 0x5E; c[1] = 0x04; c[2] = 0x8E; c[3] = 0x02;
    strcpy((char*)c + 4, "Microsoft PC-joystick driver");
    for (int i = 0; i < 3; i++) p32(40 + 8 * i, 65535);
    p32(60, NUMBTN); p32(64, 10); p32(68, 1000);
    for (int i = 0; i < 3; i++) p32(76 + 8 * i, 65535);
    p32(96, 0x10); p32(100, 6); p32(104, 2); p32(108, 32);
    memcpy(MEM + a[1], c, std::min<u32>(a[2], sizeof c));
    return 0;
}

API("winmm.dll", joyGetPos, 2) {
    if (u32 e = check(a[0])) return e;
    u32 p = a[1];
    if (!gok(p)) return J_PARMS;
    w32(p, axis(g_pad.x, dpx())); w32(p + 4, axis(g_pad.y, dpy())); w32(p + 8, 32768); w32(p + 12, buttons());
    return 0;
}

API("winmm.dll", joyGetPosEx, 2) {
    if (u32 e = check(a[0])) return e;
    u32 p = a[1];
    if (!gok(p) || r32(p) < 52) return J_PARMS;
    u32 b = buttons();
    u32 v[11] = {axis(g_pad.x, dpx()), axis(g_pad.y, dpy()), 32768, 32768, 32768, 32768, b, u32(__builtin_popcount(b)), pov(), 0, 0};
    memcpy(MEM + p + 8, v, sizeof v);
    return 0;
}

API("winmm.dll", joySetCapture, 4) {
    if (u32 e = check(a[1])) return e;
    if (cap.on && cap.hwnd != a[0]) return J_NOCANDO;
    cap.on = true; cap.hwnd = a[0]; cap.changed = a[3];
    cap.period = std::clamp<u32>(a[2], 10, 1000) * 1000ull;
    cap.next = 0; cap.lx = ~0u; cap.ly = ~0u; cap.lb = buttons() & 15;
    return 0;
}
API("winmm.dll", joyReleaseCapture, 1) {
    if (a[0] >= NUMDEVS) return MM_BADDEVICEID;
    if (a[0] == 0) cap.on = false;
    return 0;
}
API("winmm.dll", joyGetThreshold, 2) {
    if (u32 e = check(a[0])) return e;
    put32(a[1], cap.thresh);
    return 0;
}
API("winmm.dll", joySetThreshold, 2) {
    if (u32 e = check(a[0])) return e;
    cap.thresh = a[1];
    return 0;
}
API("winmm.dll", joyConfigChanged, 1) { return 0; }
