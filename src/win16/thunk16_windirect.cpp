// Native replacement for SciTech WinDirect 6.2 (wdir62f.dll) and PM/Pro 6.2 (pmpro62f.dll), plus wing32.dll.
// The original 32-bit DLLs thunk through QT_Thunk into 16-bit DLLs that suspend GDI and drive the VGA
// through DPMI. Only a handful of entry points matter to 32-bit games, so they are served directly:
// a mode 13h framebuffer with DAC and retrace ports, presented through DirectDraw.
#include "core.h"
#include "ui.h"
#include "games.h"
#include "d3d/dd.h"
#include "cpu/internal.h"
#include <unordered_map>

BUILTIN_DLL(wdir, "wdir62f.dll")
BUILTIN_DLL(pmpro, "pmpro62f.dll")
BUILTIN_DLL(wing, "wing32.dll")

namespace {

u32 call(const char* dll, const char* fn, std::initializer_list<u32> args) {
    u32 f = api_find(dll, fn);
    if (!f) { logf("windirect: missing %s!%s", dll, fn); return 0; }
    return guest_call(f, args);
}
u32 com(u32 o, int i, std::initializer_list<u32> args) { return guest_call(r32(r32(o) + 4 * i), args); }
u32 gdi(const char* fn, std::initializer_list<u32> args) { return call("gdi32.dll", fn, args); }
u32 usr(const char* fn, std::initializer_list<u32> args) { return call("user32.dll", fn, args); }

// ---------------- VGA ----------------
constexpr int VW = 320, VH = 200, OW = 640, OH = 480;
constexpr u64 FRAME_US = 16667;
u32 lowmem;  // emulated first megabyte
u8 dac[768];
int dac_w, dac_r;
bool pal_dirty = true;
u8 vga_mode = 3;

u32 ddraw, prim, dpal, scratch;
dd::Surf* surf;
u32 owner;
bool full;
int save_w, save_h, save_bpp, save_r[4];
u64 last_frame, last_show;
u8 shown[VW * VH];
u32 timer_tick;
bool ticking;

u32 low() {
    if (!lowmem) {
        lowmem = galloc(0x110000);
        w8(lowmem + 0x449, 3); w16(lowmem + 0x44A, 80); w16(lowmem + 0x463, 0x3D4); w16(lowmem + 0x413, 640);
        w8(lowmem + 0x410, 0x21);
    }
    return lowmem;
}

void show() {
    if (!surf) return;
    const u8* src = MEM + low() + 0xA0000;
    last_show = now_us();
    if (!pal_dirty && !memcmp(shown, src, sizeof shown)) return;
    memcpy(shown, src, sizeof shown);
    if (pal_dirty && surf->pal) {
        pal_dirty = false;
        auto x = [](u8 v) -> u32 { v &= 63; return v << 2 | v >> 4; };
        for (int i = 0; i < 256; i++) surf->pal->e[i] = x(dac[3 * i]) << 16 | x(dac[3 * i + 1]) << 8 | x(dac[3 * i + 2]);
        surf->pal->gen++;
    }
    // Mode 13h pixels are not square; scale to 4:3.
    for (int y = 0; y < OH; y++) {
        const u8* s = shown + (y * VH / OH) * VW;
        u8* d = MEM + surf->mem + y * surf->pitch;
        for (int x = 0; x < VW; x++) d[2 * x] = d[2 * x + 1] = s[x];
    }
    dd::surf_touch(surf);
}

bool waiting;  // a retrace wait is in progress
u64 wait_until;

bool vga_port(u32 port, bool out, u8& v) {
    switch (port) {
    case 0x3C7: if (out) dac_r = v * 3; else v = 3; return true;
    case 0x3C8: if (out) dac_w = v * 3; else v = dac_w / 3; return true;
    case 0x3C9:
        if (out) { if (dac[dac_w] != (v & 63)) { dac[dac_w] = v & 63; pal_dirty = true; } dac_w = (dac_w + 1) % 768; }
        else { v = dac[dac_r]; dac_r = (dac_r + 1) % 768; }
        return true;
    case 0x3C6: if (!out) v = 0xFF; return true;
    case 0x3DA: {
        if (out) return true;
        // Games poll for the end of retrace and then for the start of the next one.
        u64 n = now_us();
        if (!waiting) {
            if (n - last_frame < 2000) { v = 9; return true; }
            waiting = true; wait_until = last_frame + FRAME_US;
            show();
            v = 0; return true;
        }
        if (n < wait_until) {
            u32 ms = (wait_until - n) / 1000;
            if (ms) sched_sleep(ms); else sched_yield();
            v = 0; return true;
        }
        waiting = false; last_frame = n;
        v = 9; return true;
    }
    }
    return false;
}

void tick() {
    w32(low() + 0x46C, (u32)(now_us() * 182 / 10000000));
    if (surf && now_us() - last_show > 50000) show();
}
void start_tick() { if (!ticking) { ticking = true; on_tick(tick); } }

void open_display() {
    if (surf) return;
    if (!scratch) scratch = galloc(256);
    save_w = g_screen_w; save_h = g_screen_h; save_bpp = g_bpp;
    if (!user_window_rect(owner, save_r[0], save_r[1], save_r[2], save_r[3])) save_r[2] = 0;
    if (call("ddraw.dll", "DirectDrawCreate", {0, scratch, 0})) return;
    ddraw = r32(scratch);
    com(ddraw, 20, {ddraw, owner, 0x11});
    com(ddraw, 21, {ddraw, OW, OH, 8});
    u32 d = scratch + 16; memset(gptr(d), 0, 108);
    w32(d, 108); w32(d + 4, 1); w32(d + 104, 0x200);
    if (com(ddraw, 6, {ddraw, d, scratch, 0})) return;
    prim = r32(scratch);
    com(ddraw, 5, {ddraw, 0x44, 0, scratch, 0});
    dpal = r32(scratch);
    com(prim, 31, {prim, dpal});
    surf = dd::surf_of(prim);
    pal_dirty = true;
    show();
}
void close_display() {
    if (!surf) return;
    surf = nullptr;
    com(prim, 2, {prim}); com(dpal, 2, {dpal}); com(ddraw, 2, {ddraw});
    prim = dpal = ddraw = 0;
    g_screen_w = save_w; g_screen_h = save_h; g_bpp = save_bpp;
    sched_sleep(5);  // let user32 notice that the display was released
    if (save_r[2]) usr("MoveWindow", {owner, (u32)save_r[0], (u32)save_r[1], (u32)save_r[2], (u32)save_r[3], 1});
    usr("InvalidateRect", {owner, 0, 1});
}

// ---------------- WinDirect ----------------
u32 wd_start(const Args& a) {
    if (full) return owner;
    owner = a[0] ? a[0] : main_hwnd();
    full = true;
    x86::port_hook = vga_port; start_tick();
    open_display();
    return owner;
}
u32 wd_restore(const Args&) {
    if (full) { full = false; waiting = false; close_display(); }
    return 0;
}
u32 wd_get(const Args& a) { if (a[0]) memset(gptr(a[0]), 0, 36); return 0; }
u32 wd_flush(const Args&) { if (surf && !waiting) show(); return 0; }
u32 wd_halt(const Args& a) { sched_sleep(20); if (a[0]) { memset(gptr(a[0]), 0, 36); w32(a[0] + 4, a[1]); } return 0; }
u32 wd_tick(const Args& a) { u32 o = timer_tick; timer_tick = a[0]; return o; }
u32 wd_mpos(const Args& a) { if (a[0]) w32(a[0], g_mx * VW / OW); if (a[1]) w32(a[1], g_my * VH / OH); return 0; }
u32 wd_full(const Args&) { return full; }
u32 wd_msg(const Args& a) { return usr("MessageBoxA", {owner, a[0], a[1], a[2]}); }
u32 zero(const Args&) { return 0; }

// ---------------- PM/Pro ----------------
u32 pm_map(const Args& a) {
    if (a[0] >= 0x100000) return 0;
    x86::port_hook = vga_port; start_tick();
    static bool posted;
    std::string cmd = g_game.get("startcmd");
    if (!posted && !cmd.empty()) { posted = true; post_message(main_hwnd(), 0x111, strtoul(cmd.c_str(), nullptr, 0), 0); }
    return low() + a[0];
}
// REGS: ax bx cx dx si di cflag flags, 16 bits each.
u32 pm_int86(const Args& a) {
    u32 in = a[1], out = a[2];
    u16 r[8]; memcpy(r, gptr(in), 16);
    r[6] = r[7] = 0;
    u8 ah = r[0] >> 8, al = r[0];
    if (a[0] == 0x10) {
        switch (ah) {
        case 0x00:
            vga_mode = al & 0x7F; w8(low() + 0x449, vga_mode);
            if (!(al & 0x80)) memset(gptr(low() + 0xA0000), 0, 0x10000);
            if (vga_mode != 0x13 && vga_mode != 3) logf("pmpro: unsupported video mode %02x", al);
            break;
        case 0x0F: r[0] = (vga_mode == 0x13 ? 40 : 80) << 8 | vga_mode; r[1] &= 0xFF; break;
        case 0x12: if ((r[1] & 0xFF) == 0x10) { r[1] = 3; r[2] = 9; } break;
        case 0x1A: r[0] = (r[0] & 0xFF00) | 0x1A; r[1] = 8; break;
        case 0x4F: r[0] = 0x0100; break;  // no VESA
        default: logf("pmpro: int 10h ax=%04x ignored", r[0]);
        }
    } else {
        logf("pmpro: int %02xh ax=%04x ignored", a[0], r[0]);
        r[6] = r[7] = 1;
    }
    if (out) memcpy(gptr(out), r, 16);
    return r[0];
}
u32 pm_mode(const Args&) { return 1; }
u32 pm_avail(const Args&) { return 32 << 20; }
u32 pm_real(const Args& a) { return low() + ((a[0] >> 16) << 4) + (a[0] & 0xFFFF); }

struct Ent { int ord; const char* name; ApiFn fn; };
const Ent wd[] = {
    {2, "_WD_startFullScreen", wd_start}, {3, "_WD_restoreGDI", wd_restore}, {4, "_WD_getEvent", wd_get},
    {5, "_WD_peekEvent", wd_get}, {6, "_WD_postEvent", zero}, {7, "_WD_flushEvent", wd_flush},
    {8, "_WD_haltEvent", wd_halt}, {9, "_WD_setTimerTick", wd_tick}, {10, "_WD_getMousePos", wd_mpos},
    {11, "_WD_setMousePos", zero}, {12, "_WD_setMouseCallback", zero}, {13, "_WD_setSuspendAppCallback", zero},
    {18, "_WD_inFullScreen", wd_full}, {19, "_WD_messageBox", wd_msg}, {20, "_WD_isSafeMode", zero},
    {21, "__WD_doSuspendApp", zero}, {22, "_WD_registerEventProc", zero},
};
const Ent pm[] = {
    {2, "_PM_getModeType", pm_mode}, {16, "_PM_mapPhysicalAddr", pm_map}, {19, "_PM_mapRealPointer", pm_real},
    {26, "_PM_int86", pm_int86}, {27, "_PM_int86x", pm_int86}, {31, "_PM_availableMemory", pm_avail},
    {32, "_VF_available", zero},
};
struct Reg {
    Reg() {
        static std::deque<std::string> keep;
        auto add = [](const char* dll, const Ent& e) {
            api_def(dll, e.name, -1, e.fn);
            keep.push_back("#" + std::to_string(e.ord));
            api_def(dll, keep.back().c_str(), -1, e.fn);
        };
        for (auto& e : wd) add("wdir62f.dll", e);
        for (auto& e : pm) add("pmpro62f.dll", e);
    }
} reg;

// ---------------- WinG ----------------
struct WBmp { u32 bits; u8 hdr[40]; };
std::unordered_map<u32, WBmp> bmps;

}  // namespace

#define WG(n, c) API("wing32.dll", n, c)
WG(WinGCreateDC, 0) { return gdi("CreateCompatibleDC", {0}); }
WG(WinGRecommendDIBFormat, 1) {
    u32 p = a[0]; if (!p) return 0;
    memset(gptr(p), 0, 40);
    w32(p, 40); w32(p + 4, 1); w32(p + 8, 0xFFFFFFFF); w16(p + 12, 1); w16(p + 14, 8);
    return 1;
}
WG(WinGCreateBitmap, 3) {
    static u32 out = galloc(4);
    u32 h = gdi("CreateDIBSection", {a[0], a[1], 0, out, 0, 0});
    if (!h) return 0;
    WBmp& b = bmps[h]; b.bits = r32(out); memcpy(b.hdr, gptr(a[1]), 40);
    if (a[2]) w32(a[2], b.bits);
    return h;
}
WG(WinGGetDIBPointer, 2) {
    auto it = bmps.find(a[0]);
    if (it == bmps.end()) return 0;
    if (a[1]) memcpy(gptr(a[1]), it->second.hdr, 40);
    return it->second.bits;
}
WG(WinGGetDIBColorTable, 4) { return gdi("GetDIBColorTable", {a[0], a[1], a[2], a[3]}); }
WG(WinGSetDIBColorTable, 4) { return gdi("SetDIBColorTable", {a[0], a[1], a[2], a[3]}); }
WG(WinGCreateHalfTonePalette, 0) { return gdi("CreateHalftonePalette", {0}); }
WG(WinGCreateHalfToneBrush, 3) { return gdi("CreateSolidBrush", {a[1]}); }
WG(WinGStretchBlt, 10) { return gdi("StretchBlt", {a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], 0xCC0020}); }
WG(WinGBitBlt, 8) { return gdi("BitBlt", {a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7], 0xCC0020}); }
