// int 33h mouse driver and the gameport joystick.
#include "dmach.h"
#include "mouse.h"

extern bool g_mouse_abs_host;
extern bool g_pad_as_joystick;
void padmap_joy_polled();
extern bool g_dos_grab;  // read by dinput_mouse_exclusive so the host captures the pointer

namespace dos {

static const u16 ARROW[32] = {
    0x3fff, 0x1fff, 0x0fff, 0x07ff, 0x03ff, 0x01ff, 0x00ff, 0x007f, 0x003f, 0x001f, 0x01ff, 0x10ff, 0x30ff, 0xf87f, 0xf87f, 0xfc3f,
    0x0000, 0x4000, 0x6000, 0x7000, 0x7800, 0x7c00, 0x7e00, 0x7f00, 0x7f80, 0x7c00, 0x6c00, 0x4600, 0x0600, 0x0300, 0x0300, 0x0000};

struct Btn { int n[2], x[2], y[2]; };
struct MState {
    float x, y; int x0, x1, y0, y1, vw, vh, gx, gy;
    int hidden; bool text;
    float mx, my; int rx, ry;
    u16 mask; u32 handler;
    int hx, hy; u16 shape[32]; u16 tmask, tcur;
    Btn b[3];
    int sens[3]; int dbl;
    bool active;
};
static MState M;
static int buttons;
static u16 pending;
static u32 mev;
static bool in_handler, relative, enabled = true;
static int warps; static u64 warp_t;
static int mode_seen = -1;
static u32 sig_at;
static bool fed_m, fed_h;

static void geometry() {
    int mode = m8(0x449) & 0x7f;
    M.vw = 640; M.vh = 200; M.gx = 1; M.gy = 1; M.text = false;
    switch (mode) {
    case 0: case 1: M.gx = 16; M.gy = 8; M.text = true; break;
    case 2: case 3: case 7: M.gx = 8; M.gy = 8; M.text = true; M.vw = std::max(1, int(m16(0x44a))) * 8; M.vh = (m8(0x484) + 1) * 8; break;
    case 4: case 5: case 0x0d: case 0x13: M.gx = 2; break;
    case 0x0f: case 0x10: M.vh = 350; break;
    case 0x11: case 0x12: M.vh = 480; break;
    default: if (mode > 0x13 && g_screen_w >= 320) { M.vw = g_screen_w; M.vh = g_screen_h; }
    }
    // mousew=320: the game reads int 33h x as 0..319 in a 320-pixel mode.
    if (int w = g_game.num_opt("mousew", 0); w > 0 && !M.text) { M.vw = w; M.gx = 1; }
    mode_seen = mode;
}
static void clampm() {
    M.x = std::clamp(M.x, float(M.x0), float(std::max(M.x0, M.x1)));
    M.y = std::clamp(M.y, float(M.y0), float(std::max(M.y0, M.y1)));
}
static int X() { return int(M.x) / M.gx * M.gx; }
static int Y() { return int(M.y) / M.gy * M.gy; }
static void reset(bool soft) {
    auto h = M.handler; auto mk = M.mask;
    M = MState{};
    geometry();
    M.x1 = M.vw - 1; M.y1 = M.vh - 1; M.x = M.vw / 2; M.y = M.vh / 2;
    M.hidden = 1; M.rx = 8; M.ry = 16; M.dbl = 64;
    memcpy(M.shape, ARROW, sizeof ARROW);
    M.tmask = 0x77ff; M.tcur = 0x7700;
    M.sens[0] = M.sens[1] = M.sens[2] = 50;
    M.active = true;
    (void)h; (void)mk;
    pending = 0;
}

static void deliver() {
    mev = 0; fed_h = false;
    u16 ev = pending & M.mask;
    pending = 0;
    if (!ev || !M.handler || in_handler) return;
    if (!(C.fl & IF) || ((C.cr0 & 1) && !dpmi_active())) { pending |= ev; mev = sched(2000000, deliver); return; }
    in_handler = true;
    DCpu s = C;
    AX(ev); BX(buttons); CX(X()); DX(Y()); SI(s16(M.mx)); DI(s16(M.my));
    C.fl &= ~(IF | DF | TF);
    if (!(C.cr0 & 1)) call_far(M.handler >> 16, M.handler & 0xffff);
    else if (!dpmi_rm_farcall(M.handler)) { pending |= ev; mev = sched(2000000, deliver); }
    C = s;
    in_handler = false;
    if (g_mouse_hooks) g_mouse_hooks->dos_poll(3);
}
static void notify(u16 ev) {
    pending |= ev;
    if ((pending & M.mask) && M.handler && !mev) mev = sched(1000000, deliver);
}

static void button(int b, bool down) {
    int bit = 1 << b;
    if (bool(buttons & bit) == down) return;
    buttons ^= bit;
    int k = down ? 0 : 1;
    M.b[b].n[k]++; M.b[b].x[k] = X(); M.b[b].y[k] = Y();
    notify(1 << (1 + b * 2 + k));
}
void mouse_release_all() { for (int i = 0; i < 3; i++) button(i, false); }

static void sync_mode();
void mouse_event(const HostEvent& e) {
    if (e.type == HostEvent::MouseButton) {
        static const int vk[] = {1, 2, 4};
        int b = std::clamp(e.button, 0, 2);
        g_keys[vk[b]] = e.down ? 0x80 : 0;
        button(b, e.down);
        return;
    }
    if (e.type != HostEvent::MouseMove) return;
    g_mx = std::clamp(int(e.x * g_screen_w), 0, std::max(0, g_screen_w - 1));
    g_my = std::clamp(int(e.y * g_screen_h), 0, std::max(0, g_screen_h - 1));
    sync_mode();
    // Virtual units per host pixel.
    float sx = float(M.vw) / std::max(1, g_screen_w), sy = float(M.vh) / std::max(1, g_screen_h);
    float dx = e.dx * sx, dy = e.dy * sy;
    bool abs_ = g_mouse_abs_host || (!e.dx && !e.dy && (e.x || e.y));
    if (abs_ && !relative) {
        float nx = std::clamp(e.x, 0.f, 1.f) * M.vw, ny = std::clamp(e.y, 0.f, 1.f) * M.vh;
        dx = nx - M.x; dy = ny - M.y;
        M.x = nx; M.y = ny;
    } else { M.x += dx; M.y += dy; }
    clampm();
    M.mx += dx * M.rx / 8; M.my += dy * M.ry / 8;
    if (dx || dy) notify(1);
}

MouseCursor mouse_cursor() {
    sync_mode();
    return {M.active && M.hidden <= 0, X(), Y(), M.vw, M.vh, M.hx, M.hy, M.text, M.tmask, M.tcur, M.shape};
}

static void range(int& a, int& b) { a = s16(C.cx()); b = s16(C.dx()); if (a > b) std::swap(a, b); }

static void sync_mode() {
    if ((m8(0x449) & 0x7f) == mode_seen) return;
    geometry();
    M.x0 = M.y0 = 0; M.x1 = M.vw - 1; M.y1 = M.vh - 1; M.x = M.vw / 2; M.y = M.vh / 2; M.hidden = 1;
}
static void int33() {
    u16 fn = C.ax();
    if (!enabled) return;
    sync_mode();
    if (fn && fn != 0x21 && !M.active) { M.active = true; }
    switch (fn) {
    case 0x00: reset(false); AX(0xffff); BX(2); return;
    case 0x21: reset(true); AX(0xffff); BX(2); return;
    case 0x01: if (M.hidden > 0) M.hidden--; if (!M.hidden) host_show_cursor(false); return;
    case 0x02: M.hidden++; return;
    case 0x03: if (g_mouse_hooks) g_mouse_hooks->dos_poll(0); BX(buttons); CX(X()); DX(Y()); return;
    case 0x04: {
        if (g_mouse_hooks) g_mouse_hooks->dos_poll(2);
        M.x = s16(C.cx()); M.y = s16(C.dx()); clampm();
        // Games that keep recentering the pointer want relative motion.
        u64 t = emu_ns();
        if (t - warp_t > 1000000000ull) warps = 0;
        warp_t = t;
        if (++warps > 8 && !relative && g_game.get("mouseabs") != "1") { relative = true; g_dos_grab = true; logf("dos: relative mouse"); }
        return;
    }
    case 0x05: case 0x06: {
        int b = std::min<int>(C.bx(), 2), k = fn - 5;
        AX(buttons); BX(M.b[b].n[k]); CX(M.b[b].x[k]); DX(M.b[b].y[k]);
        M.b[b].n[k] = 0; return;
    }
    case 0x07: range(M.x0, M.x1);
        // A 320-pixel mode limited to x < 320: the game counts in real pixels.
        if (M.gx == 2 && M.x0 == 0 && M.x1 >= 280 && M.x1 <= 320 && !g_game.num_opt("mousew", 0)) { M.vw = 320; M.gx = 1; }
        if (M.x1 >= M.vw && M.x1 < 4096 && M.x0 == 0 && M.x1 > 640) M.vw = M.x1 + 1; clampm(); return;
    case 0x08: range(M.y0, M.y1); if (M.y1 >= M.vh && M.y1 < 4096 && M.y0 == 0 && !M.text) M.vh = M.y1 + 1; clampm(); return;
    case 0x09: M.hx = s16(C.bx()); M.hy = s16(C.cx()); gread(C.at(ES, C.dx()), M.shape, 64); return;
    case 0x0a: if (!C.bx()) { M.tmask = C.cx(); M.tcur = C.dx(); } return;
    case 0x0b: {
        if (g_mouse_hooks) g_mouse_hooks->dos_poll(1);
        fed_m = false;
        int a = int(M.mx), b = int(M.my);
        CX(a); DX(b); M.mx -= a; M.my -= b; return;
    }
    case 0x0c: M.mask = C.cx(); M.handler = mkfar(C.s[ES].sel, C.dx()); pending = 0; return;
    case 0x0d: case 0x0e: case 0x10: case 0x1d: return;
    case 0x0f: M.rx = std::max(1, int(s16(C.cx()))); M.ry = std::max(1, int(s16(C.dx()))); return;
    case 0x13: M.dbl = C.dx(); return;
    case 0x14: { u16 m = M.mask; u32 h = M.handler; M.mask = C.cx(); M.handler = mkfar(C.s[ES].sel, C.dx()); CX(m); setseg(ES, h >> 16); DX(h); return; }
    case 0x15: BX(sizeof M); return;
    case 0x16: gwrite(C.at(ES, C.dx()), &M, sizeof M); return;
    case 0x17: gread(C.at(ES, C.dx()), &M, sizeof M); M.gx = std::max(M.gx, 1); M.gy = std::max(M.gy, 1); return;
    case 0x18: AX(0xffff); return;
    case 0x19: CX(0); return;
    case 0x1a: M.sens[0] = C.bx(); M.sens[1] = C.cx(); M.sens[2] = C.dx(); return;
    case 0x1b: BX(M.sens[0]); CX(M.sens[1]); DX(M.sens[2]); return;
    case 0x1c: return;
    case 0x1e: BX(0); return;
    case 0x1f: setseg(ES, int_default(0x33) >> 16); BX(int_default(0x33)); return;
    case 0x20: return;
    case 0x22: case 0x23: BX(0); return;
    case 0x24: BX(0x0805); CX(0x0400); return;
    case 0x26: BX(M.hidden > 0); CX(M.x1); DX(M.y1); return;
    case 0x27: AX(M.tmask); BX(M.tcur); CX(0); DX(0); return;
    case 0x31: AX(M.x0); BX(M.y0); CX(M.x1); DX(M.y1); return;
    case 0x32: AX(0xfffe); BX(0); CX(0); DX(0); return;
    case 0x4d: setseg(ES, 0xf000); DI(sig_at); return;
    case 0x6d: setseg(ES, 0xf000); DI(sig_at + 0x40); return;
    }
    KTRACE("int33: unhandled %04x", fn);
}

static bool handler_on() { return M.handler && (M.mask & 1); }
static MouseSource source{
    [](int dx, int dy) {
        sync_mode();
        float sx = float(M.vw) / std::max(1, g_screen_w), sy = float(M.vh) / std::max(1, g_screen_h);
        M.x += dx * sx; M.y += dy * sy; clampm();
        M.mx += dx; M.my += dy;
        fed_m = true; fed_h = handler_on();
        notify(1);
    },
    [] { return fed_m && (fed_h || !handler_on()); },
    [] { return enabled && relative; },
    [](std::vector<std::pair<u32, u32>>& out) {
        u32 b = u32(RAM - MEM);
        out.push_back({b + 0x1000, 0xA0000 - 0x1000});
        if (RAM_SIZE > 0x100000) out.push_back({b + 0x100000, RAM_SIZE - 0x100000});
    },
};

void mouse_init() {
    g_dos_mouse = &source;
    enabled = g_game.get("mouse") != "0";
    reset(false); M.active = false;
    if (g_game.get("mouserel") == "1") { relative = true; g_dos_grab = true; }
    if (!enabled) return;
    u32 a = rom_alloc(0x100);
    sig_at = (a + 0x40) & 0xffff;
    memcpy(RAM + a + 0x40, "Copyright 1983 Microsoft *** This is Copyright 1983 Microsoft", 62);
    memcpy(RAM + a + 0x80, "\x08\x05\0\0", 4);
    int_hook_at(0x33, "int33", a, int33);
}

// ---------------- joystick ----------------
static u64 jfire; static bool jfired;
static bool joy_on() { return g_pad.on && (g_pad_as_joystick || g_game.joystick); }
static float axis(int i) {
    float v = i ? g_pad.y : g_pad.x;
    u32 b = g_pad.buttons;
    if (i == 0) { if (b & 1 << 10) v = -1; if (b & 1 << 11) v = 1; }
    else { if (b & 1 << 8) v = -1; if (b & 1 << 9) v = 1; }
    return std::clamp(v, -1.f, 1.f);
}
static u8 jbtn() { u32 b = g_pad.buttons; return (b & 15) | (b & 0x10 ? 4 : 0) | (b & 0x20 ? 8 : 0); }
static u8 joy_in(u16) {
    padmap_joy_polled();
    if (!joy_on()) return 0xff;
    u8 v = (~jbtn() & 15) << 4 | 0x0c;
    if (jfired) {
        u64 e = emu_ns() - jfire;
        for (int i = 0; i < 2; i++) if (e < u64(24200 + (axis(i) + 1) * 0.5 * 1100000)) v |= 1 << i;
    }
    return v;
}
void joy_bios() {
    padmap_joy_polled();
    if (C.dx() > 1) { AH(0x86); carry(true); return; }
    if (!joy_on()) { carry(true); if (C.dx()) { AX(0); BX(0); CX(0); DX(0); } else AL(0xf0); return; }
    carry(false);
    if (C.dx() == 0) { AL((~jbtn() & 15) << 4); return; }
    AX(int(128 + axis(0) * 127)); BX(int(128 + axis(1) * 127)); CX(0); DX(0);
}
void joy_init() { io_reg8(0x201, 1, joy_in, [](u16, u8) { jfire = emu_ns(); jfired = true; }); }

}  // namespace dos
