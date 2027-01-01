// DirectInput 3-8: keyboard, mouse, gamepad and no-op force feedback.
#include "core.h"
#include "games.h"
#include <algorithm>
#include <cmath>
#include "mouse.h"
__attribute__((weak)) MouseHooks* g_mouse_hooks;

bool g_pad_as_joystick;
void padmap_init();
void padmap_joy_polled();

namespace {
constexpr u32 E_NOIFACE = 0x80004002, E_UNSUP = 0x80004001, NOTFOUND = 0x80070002, NOTACQ = 0x8007000c;
constexpr u32 E_PTR = 0x80004003, NOTREG = 0x80040154;
enum Kind { MOUSE = 2, KBD = 3, JOY = 4 };
constexpr u32 FFACT = 0x01000000, FFTRIG = 0x02000000;
struct Obj {
    u32 guid, type, ofs; int idx; std::string name; u32 dst = ~0u; s32 lo = 0, hi = 65535; u32 last = 0;
    u32 dead = 0, sat = 10000, app = 0;
};
struct Ev { u32 ofs, data, time, seq, app; };
struct Dev {
    Kind kind; u32 obj; int ref = 1; bool acq = false, dead = false, overflow = false, wide = false, di8 = false;
    u32 bufsize = 0, event = 0, size = 0, ver = 0x500;
    std::vector<Obj> objs; std::deque<Ev> q;
    int ax[3] = {}; u8 btn[4] = {};
    u32 ffgain = 10000, autocenter = 1, ffstate = 0x10;
    bool povs = true, mapped = false, excl = false;
    int reads = 0;  // 1 state, 2 data
};
std::vector<Dev*> devs{nullptr};
u32 vt_di, vt_di8, vt_dev, vt_dev8, vt_fx, di_obj, seq;
int di_ref = 1;
u32 di_ver = 0x500;
bool di_wide;

bool joy_on() { return g_pad.on && (g_pad_as_joystick || g_game.joystick); }
bool ff_on() { return g_game.num_opt("forcefeedback", 1) != 0; }
bool race() { return g_game.num_opt("joytriggers", g_game.controls == "race") != 0; }
const char* keynames[256];
void init_names() {
    static const char* n[] = {nullptr, "Esc", "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "-", "=", "Backspace", "Tab",
        "Q", "W", "E", "R", "T", "Y", "U", "I", "O", "P", "[", "]", "Enter", "Ctrl", "A", "S",
        "D", "F", "G", "H", "J", "K", "L", ";", "'", "`", "Shift", "\\", "Z", "X", "C", "V",
        "B", "N", "M", ",", ".", "/", "Right Shift", "Num *", "Alt", "Space", "Caps Lock", "F1", "F2", "F3", "F4", "F5",
        "F6", "F7", "F8", "F9", "F10", "Num Lock", "Scroll Lock", "Num 7", "Num 8", "Num 9", "Num -", "Num 4", "Num 5", "Num 6", "Num +", "Num 1",
        "Num 2", "Num 3", "Num 0", "Num ."};
    for (size_t i = 0; i < std::size(n); i++) keynames[i] = n[i];
    keynames[0x57] = "F11"; keynames[0x58] = "F12"; keynames[0x9c] = "Num Enter"; keynames[0x9d] = "Right Ctrl";
    keynames[0xb5] = "Num /"; keynames[0xb8] = "Right Alt"; keynames[0xc5] = "Pause"; keynames[0xc7] = "Home";
    keynames[0xc8] = "Up"; keynames[0xc9] = "Page Up"; keynames[0xcb] = "Left"; keynames[0xcd] = "Right";
    keynames[0xcf] = "End"; keynames[0xd0] = "Down"; keynames[0xd1] = "Page Down"; keynames[0xd2] = "Insert"; keynames[0xd3] = "Delete";
}
void guid(u8* o, u32 d1) {
    static const u8 tail[] = {0xbf, 0xc7, 0x44, 0x45, 0x53, 0x54, 0, 0};
    u16 d2 = 0xc9f3, d3 = 0x11cf;
    if ((d1 >> 8) == 0x6f1d2b) d2 = 0xd5a0;
    if (d1 == 0x55728220) d2 = 0xd33c;
    memcpy(o, &d1, 4); memcpy(o + 4, &d2, 2); memcpy(o + 6, &d3, 2); memcpy(o + 8, tail, 8);
}
void fxguid(u8* o, u32 d1) {
    static const u8 tail[] = {0x9a, 0xd0, 0x00, 0xa0, 0xc9, 0xa0, 0x6e, 0x35};
    u16 d2 = 0x8e33, d3 = 0x11d0;
    memcpy(o, &d1, 4); memcpy(o + 4, &d2, 2); memcpy(o + 6, &d3, 2); memcpy(o + 8, tail, 8);
}
void put32(u8* o, u32 v) { memcpy(o, &v, 4); }
void putstr(u8* o, const char* s, bool wide) {
    if (!wide) { strncpy((char*)o, s, 259); return; }
    for (int i = 0; i < 259 && s[i]; i++) o[2 * i] = s[i];
}
const char* devname(Kind k) { return k == MOUSE ? "Mouse" : k == KBD ? "Keyboard" : "Gamepad"; }
u32 devguid(Kind k) { return k == MOUSE ? 0x6F1D2B60 : k == KBD ? 0x6F1D2B61 : 0x6F1D2B70; }
u32 devtype(Kind k, bool di8 = false) {
    if (di8) return k == MOUSE ? 0x212 : k == KBD ? 0x413 : 0x10215;  // gamepad, standard, HID
    return k | (k == KBD ? 0x400 : k == JOY ? 0x400 : 0x200);
}
u32 inst_size(bool wide, u32 ver) { return wide ? (ver >= 0x500 ? 1100 : 1080) : (ver >= 0x500 ? 580 : 560); }
void put_inst(u32 p, Kind k, u32 sz, bool wide = false, bool di8 = false) {
    u8 b[1100] = {};
    if (wide) { if (sz != 1080) sz = 1100; } else if (sz != 560) sz = 580;
    u32 w = wide ? 520 : 260;
    put32(b, sz); guid(b + 4, devguid(k)); guid(b + 20, devguid(k));
    put32(b + 36, devtype(k, di8));
    putstr(b + 40, devname(k), wide); putstr(b + 40 + w, devname(k), wide);
    if (k == JOY && sz == inst_size(wide, 0x500)) {
        u8* t = b + 40 + 2 * w;
        if (ff_on()) fxguid(t, 0x13541C20);
        t[16] = 1; t[18] = 5;  // usage page generic desktop, gamepad
    }
    memcpy(gptr(p), b, sz);
}
void put_obj(u32 p, Dev* d, Obj& o, u32 sz) {
    u8 b[576] = {};
    if (d->wide) { if (sz != 552) sz = 576; } else if (sz != 292) sz = 316;
    u32 ofs = o.dst != ~0u ? o.dst : o.ofs, fl = o.type & 3 ? 0x100 : 0;
    if (o.type & FFACT) fl |= 1;
    if (o.type & FFTRIG) fl |= 2;
    put32(b, sz); guid(b + 4, o.guid); put32(b + 20, ofs); put32(b + 24, o.type); put32(b + 28, fl);
    putstr(b + 32, o.name.c_str(), d->wide);
    if (d->kind == JOY) {
        u8* t = b + 32 + (d->wide ? 520 : 260);
        if (o.type & FFACT) { put32(t, 10000); put32(t + 4, 256); }
        bool ax = o.type & 3, pov = o.type & 0x10;
        t[12] = ax || pov ? 1 : 9;
        t[14] = ax ? 0x30 + o.idx : pov ? 0x39 : o.idx - 2;
    }
    memcpy(gptr(p), b, sz);
}
Dev* D(const Args& a) { return devs[com_id(a[0])]; }

u32 value(Dev* d, Obj& o);

Dev* mk_dev(Kind k, bool wide = di_wide, bool di8 = false) {
    auto* d = new Dev; d->kind = k; d->ver = di8 ? 0x800 : di_ver; d->wide = wide; d->di8 = di8;
    d->obj = com_new(di8 ? vt_dev8 : vt_dev, devs.size()); devs.push_back(d);
    auto add = [&](u32 g, u32 t, u32 ofs, int idx, std::string n, int inst = -1) {
        Obj o{g, t | (u32)(inst < 0 ? idx : inst) << 8, ofs, idx, n}; d->objs.push_back(o);
    };
    if (k == KBD) { for (int i = 1; i < 256; i++) if (keynames[i]) add(0x55728220, 4, i, i, keynames[i]); d->size = 256; }
    else if (k == MOUSE) {
        const char* an[] = {"X-axis", "Y-axis", "Wheel"};
        for (int i = 0; i < 3; i++) add(0xA36D02E0 + i, 1, 4 * i, i, an[i]);
        for (int i = 0; i < 3; i++) add(0xA36D02F0, 4, 12 + i, i + 3, "Button " + std::to_string(i));
        d->size = 16;
    } else {
        u32 fa = ff_on() ? FFACT : 0, ft = ff_on() ? FFTRIG : 0;
        add(0xA36D02E0, 2 | fa, 0, 0, "X Axis"); add(0xA36D02E1, 2 | fa, 4, 1, "Y Axis");
        add(0xA36D02F2, 0x10, 32, 2, "Hat Switch", 0);
        for (int i = 0; i < 10; i++) add(0xA36D02F0, 4 | ft, 48 + i, i + 3, "Button " + std::to_string(i), i);
        d->size = 80;
        for (auto& o : d->objs) o.last = value(d, o);
    }
    for (auto& o : d->objs) o.dst = o.ofs;
    return d;
}
void push(Dev* d, Obj& o, u32 v) {
    if (!d->acq || o.dst == ~0u) return;
    if (d->bufsize) {
        if (d->q.size() >= d->bufsize) { d->q.pop_front(); d->overflow = true; }
        d->q.push_back({o.dst, v, now_ms(), ++seq, o.app});
    }
    if (d->event) event_set(d->event);
}
Obj* find(Dev* d, int idx) { for (auto& o : d->objs) if (o.idx == idx) return &o; return nullptr; }

u32 value(Dev* d, Obj& o) {
    switch (d->kind) {
    case KBD: return g_dik[o.idx] ? 0x80 : 0;
    case MOUSE: return o.idx < 3 ? (u32)d->ax[o.idx] : d->btn[o.idx - 3];
    default:
        u32 b = g_pad.buttons;
        if (o.idx < 2) {
            double f = o.idx ? g_pad.y : g_pad.x;
            if (!std::isfinite(f)) f = 0;
            f = std::clamp(f, -1.0, 1.0);
            // The d-pad steers when the game has no use for a hat; triggers drive the pedals in racing games.
            if (!d->povs) { int dp = o.idx ? !!(b & 512) - !!(b & 256) : !!(b & 2048) - !!(b & 1024); if (dp) f = dp; }
            if (o.idx && race()) { int tr = !!(b & 0x1000) - !!(b & 0x2000); if (tr) f = tr; }
            if (o.dead || o.sat < 10000) {
                double m = fabs(f) * 10000, lo = o.dead, hi = std::max<double>(o.sat, lo + 1);
                m = m <= lo ? 0 : m >= hi ? 1 : (m - lo) / (hi - lo);
                f = f < 0 ? -m : m;
            }
            return (u32)(s32)llround(o.lo + (f + 1) / 2 * ((double)o.hi - o.lo));
        }
        if (o.idx == 2) {
            int x = !!(b & 2048) - !!(b & 1024), y = !!(b & 512) - !!(b & 256);
            if (!x && !y) return ~0u;
            int a = (int)lround(atan2(x, -y) * 18000 / M_PI); return a < 0 ? a + 36000 : a;
        }
        u32 bits = (b & 0xff) | (b >> 4 & 0x300);
        return bits >> (o.idx - 3) & 1 ? 0x80 : 0;
    }
}
void poll_joy(Dev* d) {
    if (d->kind != JOY) return;
    for (auto& o : d->objs) { u32 v = value(d, o); if (v != o.last) { o.last = v; push(d, o, v); } }
}

u32 ok(const Args&) { return 0; }
u32 setfmt(const Args& a) {
    Dev* d = D(a); u32 f = a[1];
    if (!f) return E_PTR;
    u32 osz = r32(f + 4), n = r32(f + 16), arr = r32(f + 20);
    d->size = r32(f + 12); d->mapped = false;
    for (auto& o : d->objs) o.dst = ~0u;
    for (u32 i = 0; i < n; i++) {
        u32 e = arr + i * osz, g = r32(e) ? r32(r32(e)) : 0, ofs = r32(e + 4), t = r32(e + 8), inst = (t >> 8) & 0xffff;
        for (auto& o : d->objs) {
            if (o.dst != ~0u || !((o.type & t) & 0xff) || (g && g != o.guid)) continue;
            if (inst != 0xffff && inst != ((o.type >> 8) & 0xffff)) continue;
            if (d->kind == JOY && (t & FFACT) && !(o.type & FFACT)) continue;
            o.dst = ofs; break;
        }
    }
    if (d->kind == JOY) {
        d->povs = d->objs[2].dst != ~0u;
        for (auto& o : d->objs) o.last = value(d, o);
    }
    return 0;
}
Obj* byprop(Dev* d, u32 obj, u32 how) {
    for (auto& o : d->objs) if (how == 1 ? o.dst == obj : how == 2 ? (o.type & 0xffffff) == (obj & 0xffffff) : false) return &o;
    return nullptr;
}
template <class F> void each_axis(Dev* d, u32 p, F f) {
    u32 how = r32(p + 12); Obj* one = how ? byprop(d, r32(p + 8), how) : nullptr;
    for (auto& o : d->objs) if ((o.type & 3) && (how == 0 || &o == one)) f(o);
}
u32 setprop(const Args& a) {
    Dev* d = D(a); u32 p = a[2];
    if (!p) return E_PTR;
    switch (a[1]) {
    case 1: d->bufsize = std::min<u32>(r32(p + 16), 4096); d->q.clear(); break;
    case 4: each_axis(d, p, [&](Obj& o) { o.lo = r32(p + 16); o.hi = r32(p + 20); }); break;
    case 5: each_axis(d, p, [&](Obj& o) { o.dead = std::min<u32>(r32(p + 16), 10000); }); break;
    case 6: each_axis(d, p, [&](Obj& o) { o.sat = std::min<u32>(r32(p + 16), 10000); }); break;
    case 7: d->ffgain = r32(p + 16); break;
    case 9: d->autocenter = r32(p + 16); break;
    case 22: if (Obj* o = byprop(d, r32(p + 8), r32(p + 12))) o->app = r32(p + 16); break;
    }
    return 0;
}
void wstr(u32 p, const char* s) { for (; *s; s++, p += 2) w16(p, (u8)*s); w16(p, 0); }
u32 getprop(const Args& a) {
    Dev* d = D(a); u32 p = a[2];
    if (!p) return E_PTR;
    Obj* o = byprop(d, r32(p + 8), r32(p + 12));
    switch (a[1]) {
    case 1: w32(p + 16, d->bufsize); return 0;
    case 2: w32(p + 16, d->kind == MOUSE); return 0;
    case 3: w32(p + 16, 1); return 0;
    case 4: w32(p + 16, o ? o->lo : 0); w32(p + 20, o ? o->hi : 65535); return 0;
    case 5: w32(p + 16, o ? o->dead : 0); return 0;
    case 6: w32(p + 16, o ? o->sat : 10000); return 0;
    case 15: w32(p + 16, 0); return 0;
    }
    if (d->kind == JOY) switch (a[1]) {
    case 7: w32(p + 16, d->ffgain); return 0;
    case 8: w32(p + 16, 0); return 0;
    case 9: w32(p + 16, d->autocenter); return 0;
    case 10: w32(p + 16, 0); return 0;
    case 18: case 19: w32(p + 16, 0); w32(p + 20, 65535); return 0;
    case 24: w32(p + 16, 0x028e045e); return 0;
    }
    if (d->di8) switch (a[1]) {
    case 12: memset(gptr(p + 16), 0, 536); wstr(p + 32, "\\\\?\\w98#gamepad"); return 0;
    case 13: case 14: case 26: memset(gptr(p + 16), 0, 520); wstr(p + 16, devname(d->kind)); return 0;
    case 20: if (!o) return NOTFOUND; memset(gptr(p + 16), 0, 520); wstr(p + 16, o->name.c_str()); return 0;
    case 22: if (!o) return NOTFOUND; w32(p + 16, o->app); return 0;
    case 23: if (!o) return NOTFOUND; w32(p + 16, o->idx); return 0;
    }
    return E_UNSUP;
}
// mouseabs=<x addr>,<y addr>: where the game keeps its cursor. Motion is then generated so that
// the game's cursor lands under the host pointer.
u32 absx, absy; bool abs_on, abs_pending;
bool abs_mode() {
    static bool init;
    if (!init) {
        init = true; auto v = split_str(g_game.get("mouseabs"), ',');
        if (v.size() == 2) { absx = strtoul(v[0].c_str(), nullptr, 16); absy = strtoul(v[1].c_str(), nullptr, 16); }
    }
    return absx && absy;
}
void abs_sync(Dev* d) {
    if (d->kind != MOUSE || !abs_on || !abs_pending) return;
    abs_pending = false;
    int dx = g_mx - (s32)r32(absx), dy = g_my - (s32)r32(absy);
    d->ax[0] = dx; d->ax[1] = dy;
    std::deque<Ev> rest;
    for (auto& e : d->q) if (e.ofs != d->objs[0].dst && e.ofs != d->objs[1].dst) rest.push_back(e);
    d->q.clear();
    if (dx) push(d, d->objs[0], dx);
    if (dy) push(d, d->objs[1], dy);
    d->q.insert(d->q.end(), rest.begin(), rest.end());
}
u32 getstate(const Args& a) {
    Dev* d = D(a);
    if (!d->acq) return NOTACQ;
    if (d->kind == JOY) padmap_joy_polled();
    abs_sync(d);
    if (d->kind == MOUSE) { d->reads |= 1; if (g_mouse_hooks) g_mouse_hooks->di_poll(a[2], a[1]); }
    u32 n = a[1], p = a[2]; memset(gptr(p), 0, n);
    if (d->kind == JOY && n >= 48 && !d->mapped) for (int i = 0; i < 4; i++) w32(p + 32 + 4 * i, ~0u);
    for (auto& o : d->objs) {
        if (o.dst == ~0u) continue;
        if (o.type & 0xc) { if (o.dst < n) w8(p + o.dst, value(d, o)); }
        else if (o.dst + 4 <= n) w32(p + o.dst, value(d, o));
    }
    d->ax[0] = d->ax[1] = d->ax[2] = 0;
    return 0;
}
// mousecoalesce=1: one event per axis between button events, for games that re-apply running totals.
static void coalesce(Dev* d) {
    std::deque<Ev> out;
    for (size_t i = 0; i < d->q.size();) {
        auto axis = [&](const Ev& e) { return e.ofs == d->objs[0].dst || e.ofs == d->objs[1].dst; };
        if (!axis(d->q[i])) { out.push_back(d->q[i++]); continue; }
        Ev m[2] = {}; bool have[2] = {};
        for (; i < d->q.size() && axis(d->q[i]); i++) {
            int k = d->q[i].ofs == d->objs[1].dst;
            if (have[k]) m[k].data += d->q[i].data; else { m[k] = d->q[i]; have[k] = true; }
        }
        for (int k = 0; k < 2; k++) if (have[k]) out.push_back(m[k]);
    }
    d->q.swap(out);
}
u32 getdata(const Args& a) {
    Dev* d = D(a);
    if (!d->acq) return NOTACQ;
    static bool coal = g_game.num_opt("mousecoalesce", 0);
    abs_sync(d);
    if (d->kind == MOUSE && d->bufsize) { d->reads |= 2; if (g_mouse_hooks) g_mouse_hooks->di_poll(a[2], a[2] ? a[1] * std::min<u32>(r32(a[3]), 64) : 0); }
    if (coal && d->kind == MOUSE && d->q.size() > 1) coalesce(d);
    if (d->kind == JOY) padmap_joy_polled();
    poll_joy(d);
    u32 sz = a[1], out = a[2], n = std::min<u32>(r32(a[3]), d->q.size());
    for (u32 i = 0; i < n && out; i++) { memset(gptr(out + i * sz), 0, sz); memcpy(gptr(out + i * sz), &d->q[i], std::min<u32>(sz, 20)); }
    w32(a[3], n);
    if (!(a[4] & 1)) d->q.erase(d->q.begin(), d->q.begin() + n);
    u32 r = d->overflow; d->overflow = false; return r;
}

// ---- force feedback: accepted and tracked, never felt ----
struct FxDef { u32 type; const char* name; };
const FxDef fxdefs[] = {{1, "Constant Force"}, {2, "Ramp Force"}, {3, "Square Wave"}, {3, "Sine Wave"}, {3, "Triangle Wave"},
    {3, "Sawtooth Up"}, {3, "Sawtooth Down"}, {4, "Spring"}, {4, "Damper"}, {4, "Inertia"}, {4, "Friction"}};
constexpr u32 FX0 = 0x13541C20, NFX = std::size(fxdefs);
struct Fx {
    u32 obj, guid; Dev* dev; int ref = 1; bool playing = false, dead = false;
    u64 until = 0;
    u32 e[14] = {56, 0x12, ~0u, 0, 10000, ~0u, ~0u};
    std::vector<u32> axes, dirs; u32 env[5] = {}; bool has_env = false; std::vector<u8> tsp;
    bool active() { if (playing && until && now_us() >= until) playing = false; return playing; }
    void start(u32 it) {
        playing = true;
        until = e[2] == ~0u || it == ~0u ? 0 : now_us() + u64(e[2]) * std::max(it, 1u) + e[13];
    }
};
std::vector<Fx*> fxs{nullptr};
Fx* FX(const Args& a) { return fxs[com_id(a[0])]; }
bool has_ff(Dev* d) { return d->kind == JOY && ff_on(); }

void fx_info(u32 p, u32 i, bool wide) {
    u8 b[552] = {}; u32 sz = wide ? 552 : 292, t = fxdefs[i].type;
    put32(b, sz); fxguid(b + 4, FX0 + i);
    put32(b + 20, t | 0x8000 | (t == 4 ? 0x7800 : 0x600));
    put32(b + 24, 0x3ff); put32(b + 28, 0x3ff);
    putstr(b + 32, fxdefs[i].name, wide);
    memcpy(gptr(p), b, sz);
}
void fx_set(Fx* f, u32 p, u32 fl) {
    if (!p) return;
    u32 e[14] = {}; memcpy(e, gptr(p), r32(p) >= 56 ? 56 : 52);
    f->e[1] = e[1];
    for (int i = 0; i < 5; i++) if (fl >> i & 1) f->e[2 + i] = e[2 + i];
    u32 n = std::min<u32>(e[7], 32);
    if (fl & 0x20) { f->axes.assign(n, 0); if (e[8] && n) memcpy(f->axes.data(), gptr(e[8]), 4 * n); f->e[7] = n; }
    if (fl & 0x40) { f->dirs.assign(n, 0); if (e[9] && n) memcpy(f->dirs.data(), gptr(e[9]), 4 * n); }
    if (fl & 0x80) { f->has_env = e[10] != 0; if (e[10]) memcpy(f->env, gptr(e[10]), 20); }
    if (fl & 0x100) { u32 c = e[12] ? std::min<u32>(e[11], 4096) : 0; f->tsp.assign(MEM + e[12], MEM + e[12] + c); }
    if ((fl & 0x200) && e[0] >= 56) f->e[13] = e[13];
    if (fl & 0x20000000) f->start(1);
}
u32 fx_get(Fx* f, u32 p, u32 fl) {
    if (!p) return E_PTR;
    u32 r = 0;
    w32(p + 4, r32(p + 4) ? r32(p + 4) : f->e[1]);
    for (int i = 0; i < 5; i++) if (fl >> i & 1) w32(p + 8 + 4 * i, f->e[2 + i]);
    u32 cap = r32(p + 28);
    auto arr = [&](u32 at, std::vector<u32>& v) {
        if (v.size() > cap || (!r32(at) && !v.empty())) r = 0x80040202;
        else if (!v.empty()) memcpy(gptr(r32(at)), v.data(), 4 * v.size());
    };
    if (fl & 0x20) arr(p + 32, f->axes);
    if (fl & 0x40) arr(p + 36, f->dirs);
    if (fl & 0x60) w32(p + 28, f->e[7]);
    if ((fl & 0x80) && r32(p + 40)) { if (f->has_env) memcpy(gptr(r32(p + 40)), f->env, 20); else memset(gptr(r32(p + 40) + 4), 0, 16); }
    if (fl & 0x100) {
        if (f->tsp.size() > r32(p + 44) || (!r32(p + 48) && !f->tsp.empty())) r = 0x80040202;
        else if (!f->tsp.empty()) memcpy(gptr(r32(p + 48)), f->tsp.data(), f->tsp.size());
        w32(p + 44, f->tsp.size());
    }
    if ((fl & 0x200) && r32(p) >= 56) w32(p + 52, f->e[13]);
    return r;
}
void fx_stopall(Dev* d) { for (auto* f : fxs) if (f && f->dev == d) f->playing = false; }

// ---- action mapping (DirectInput 8) ----
Obj* map_action(Dev* d, u32 sem, std::vector<Obj*>& used) {
    u32 cls = sem >> 24, inst = sem & 0xff;
    auto take = [&](Obj* o) -> Obj* {
        if (!o || std::find(used.begin(), used.end(), o) != used.end()) return nullptr;
        used.push_back(o); return o;
    };
    if (cls == 0x81) return d->kind == KBD ? take(find(d, inst)) : nullptr;
    if (cls == 0x82) {
        if (d->kind != MOUSE) return nullptr;
        for (auto& o : d->objs) if (o.ofs == inst) return take(&o);
        return nullptr;
    }
    if (d->kind != JOY || (cls >= 0x80 && cls != 0x83 && cls != 0xff)) return nullptr;
    if (cls == 0x83) { for (auto& o : d->objs) if (o.ofs == inst) return take(&o); return nullptr; }
    u32 want = (sem & 0x400) ? ((sem & 0x600) == 0x600 ? 0x10 : 0xc) : 3;
    for (auto& o : d->objs) if (o.type & want) if (Obj* t = take(&o)) return t;
    return nullptr;
}
u32 build_map(const Args& a) {
    Dev* d = D(a); u32 f = a[1];
    if (!f) return E_PTR;
    u32 asz = r32(f + 4), n = r32(f + 12), arr = r32(f + 16); bool any = false;
    std::vector<Obj*> used;
    for (u32 i = 0; i < n; i++) {
        u32 e = arr + i * asz;
        if (r32(e + 36) && r32(e + 16) != devguid(d->kind)) continue;
        if (Obj* o = map_action(d, r32(e + 4), used)) {
            guid(MEM + e + 16, devguid(d->kind)); w32(e + 32, o->type); w32(e + 36, 0x20); any = true;
        } else { memset(gptr(e + 16), 0, 24); }
    }
    return any ? 0 : 1;
}
u32 set_map(const Args& a) {
    Dev* d = D(a); u32 f = a[1];
    if (!f) return E_PTR;
    u32 asz = r32(f + 4), n = r32(f + 12), arr = r32(f + 16);
    d->size = r32(f + 8); d->mapped = true; d->bufsize = std::min<u32>(r32(f + 40), 4096); d->q.clear();
    for (auto& o : d->objs) { o.dst = ~0u; o.app = 0; }
    for (u32 i = 0; i < n; i++) {
        u32 e = arr + i * asz;
        if (!r32(e + 36) || r32(e + 16) != devguid(d->kind)) continue;
        if (Obj* o = byprop(d, r32(e + 32), 2)) {
            o->dst = 4 * i; o->app = r32(e);
            if (o->type & 3) { o->lo = r32(f + 44); o->hi = r32(f + 48); }
        }
    }
    if (d->kind == JOY) { d->povs = d->objs[2].dst != ~0u; for (auto& o : d->objs) o.last = value(d, o); }
    return 0;
}

// ---- IDirectInput ----
bool kind_of(u32 g, Kind& k) {
    switch (g) {
    case 0x6F1D2B60: case 0x6F1D2B80: case 0x6F1D2B81: k = MOUSE; return true;
    case 0x6F1D2B61: case 0x6F1D2B82: case 0x6F1D2B83: k = KBD; return true;
    case 0x6F1D2B70: k = JOY; return g_pad.on;
    }
    return false;
}
bool is_di(u32 g) { return g == 0 || g == 0x89521360 || g == 0x89521361 || g == 0x5944E662 || g == 0x5944E663 || g == 0x9A4CB684 || g == 0x9A4CB685; }
bool is_dev(u32 g) { return g == 0 || (g >= 0x5944E680 && g <= 0x5944E683) || g == 0x57D7C6BC || g == 0x57D7C6BD; }
bool is_wide(u32 g) { return g == 0x89521361 || g == 0x5944E663 || g == 0x9A4CB685 || g == 0x5944E681 || g == 0x5944E683 || g == 0x57D7C6BD; }

u32 enum_common(u32 t, u32 cb, u32 ctx, u32 fl, bool wide, bool di8) {
    t &= 0xff;
    u32 sz = inst_size(wide, di8 ? 0x800 : di_ver), p = galloc(sz);
    for (Kind k : {MOUSE, KBD, JOY}) {
        if (k == JOY && !joy_on()) continue;
        if ((fl & 0x100) && (k != JOY || !ff_on())) continue;
        if (t && t != (u32)k && !(di8 && t == (devtype(k, true) & 0xff))) continue;
        put_inst(p, k, sz, wide, di8);
        if (!guest_call(cb, {p, ctx})) break;
    }
    gfree(p); return 0;
}
u32 enumdev(const Args& a) { return enum_common(a[1], a[2], a[3], a[4], di_wide, false); }
u32 create(u32 g, u32 out, bool wide, bool di8) {
    if (!g || !out) return E_PTR;
    Kind k;
    if (!kind_of(r32(g), k)) { w32(out, 0); return NOTREG; }
    w32(out, mk_dev(k, wide, di8)->obj); return 0;
}
u32 di_create(u32 ver, bool wide, u32 out) {
    if (!out) return E_PTR;
    di_ver = ver; di_ref = 1; di_wide = wide;
    if (!di_obj) di_obj = com_new(vt_di, 0);
    w32(out, di_obj); return 0;
}
// IDirectInput8 objects: id bit 0 = wide, refs kept per object.
std::vector<int> di8_refs;
u32 di8_create(u32 iid, u32 out) {
    if (!out) return E_PTR;
    u32 g = iid ? r32(iid) : 0;
    if (g && g != 0xBF798030 && g != 0xBF798031) { w32(out, 0); return E_NOIFACE; }
    w32(out, com_new(vt_di8, u32(di8_refs.size()) << 1 | (g & 1)));
    di8_refs.push_back(1); return 0;
}
int& di8_ref(const Args& a) { return di8_refs[com_id(a[0]) >> 1]; }

#define DEV_METHODS(QI) \
        {"QueryInterface", 2, QI}, \
        {"AddRef", 0, [](const Args& a) -> u32 { return ++D(a)->ref; }}, \
        {"Release", 0, dev_release}, \
        {"GetCapabilities", 1, [](const Args& a) -> u32 { \
            Dev* d = D(a); u32 c[11] = {r32(a[1]), 1u | (d->kind == JOY ? 2u : 0u), devtype(d->kind, d->di8)}; \
            for (auto& o : d->objs) c[o.type & 3 ? 3 : o.type & 0xc ? 4 : 5]++; \
            if (has_ff(d)) { c[1] |= 0xff00; c[6] = 1000; c[7] = 1000; c[8] = c[9] = c[10] = 1; } \
            memcpy(gptr(a[1]), c, std::min<u32>(c[0], 44)); return 0; }}, \
        {"EnumObjects", 3, enumobj}, \
        {"GetProperty", 2, getprop}, \
        {"SetProperty", 2, setprop}, \
        {"Acquire", 0, [](const Args& a) -> u32 { Dev* d = D(a); if (d->acq) return 1; d->acq = true; d->q.clear(); d->ax[0] = d->ax[1] = 0; return 0; }}, \
        {"Unacquire", 0, [](const Args& a) -> u32 { Dev* d = D(a); if (!d->acq) return 1; d->acq = false; return 0; }}, \
        {"GetDeviceState", 2, getstate}, \
        {"GetDeviceData", 4, getdata}, \
        {"SetDataFormat", 1, setfmt}, \
        {"SetEventNotification", 1, [](const Args& a) -> u32 { D(a)->event = a[1]; return 0; }}, \
        {"SetCooperativeLevel", 2, [](const Args& a) -> u32 { D(a)->excl = a[2] & 1; return 0; }}, \
        {"GetObjectInfo", 3, [](const Args& a) -> u32 { Obj* o = byprop(D(a), a[2], a[3]); if (!o) return NOTFOUND; put_obj(a[1], D(a), *o, r32(a[1])); return 0; }}, \
        {"GetDeviceInfo", 1, [](const Args& a) -> u32 { Dev* d = D(a); put_inst(a[1], d->kind, r32(a[1]), d->wide, d->di8); return 0; }}, \
        {"RunControlPanel", 2, ok}, \
        {"Initialize", 3, ok}, \
        {"CreateEffect", 4, createfx}, \
        {"EnumEffects", 3, enumfx}, \
        {"GetEffectInfo", 2, [](const Args& a) -> u32 { \
            u32 i = r32(a[2]) - FX0; if (!has_ff(D(a)) || i >= NFX) return NOTFOUND; \
            fx_info(a[1], i, D(a)->wide); return 0; }}, \
        {"GetForceFeedbackState", 1, fxstate}, \
        {"SendForceFeedbackCommand", 1, fxcmd}, \
        {"EnumCreatedEffectObjects", 3, [](const Args& a) -> u32 { \
            for (size_t i = 1; i < fxs.size(); i++) if (fxs[i]->dev == D(a) && !fxs[i]->dead && !guest_call(a[1], {fxs[i]->obj, a[2]})) break; \
            return 0; }}, \
        {"Escape", 1, [](const Args&) -> u32 { return E_UNSUP; }}, \
        {"Poll", 0, [](const Args& a) -> u32 { poll_joy(D(a)); return D(a)->kind == JOY ? 0 : 1; }}, \
        {"SendDeviceData", 4, [](const Args&) -> u32 { return E_UNSUP; }}, \
        {"EnumEffectsInFile", 4, [](const Args&) -> u32 { return NOTFOUND; }}, \
        {"WriteEffectToFile", 4, [](const Args&) -> u32 { return E_UNSUP; }}

u32 dev_release(const Args& a) { Dev* d = D(a); if (d->ref > 0 && !--d->ref) { d->dead = true; d->acq = false; fx_stopall(d); } return d->ref; }
u32 dev_qi(const Args& a) {
    u32 g = r32(a[1]);
    if (!is_dev(g)) { w32(a[2], 0); return E_NOIFACE; }
    D(a)->ref++; w32(a[2], a[0]); return 0;
}
u32 dev8_qi(const Args& a) {
    u32 g = r32(a[1]);
    if (g && g != 0x54D41080 && g != 0x54D41081) { w32(a[2], 0); return E_NOIFACE; }
    D(a)->ref++; w32(a[2], a[0]); return 0;
}
u32 enumobj(const Args& a) {
    Dev* d = D(a); u32 fl = a[3], sz = d->wide ? (d->ver >= 0x500 ? 576 : 552) : (d->ver >= 0x500 ? 316 : 292);
    if ((fl & 0x3000000) && !has_ff(d)) return 0;
    u32 p = galloc(sz);
    for (auto& o : d->objs) {
        if ((fl & 0xff) && !(fl & o.type & 0xff)) continue;
        if ((fl & 0x3000000) && !(fl & o.type & 0x3000000)) continue;
        put_obj(p, d, o, sz);
        if (!guest_call(a[1], {p, a[2]})) break;
    }
    gfree(p); return 0;
}
u32 createfx(const Args& a) {
    Dev* d = D(a);
    if (!a[3]) return E_PTR;
    w32(a[3], 0);
    if (d->kind != JOY) return E_UNSUP;
    if (!a[1]) return E_PTR;
    auto* f = new Fx; f->dev = d; f->guid = r32(a[1]);
    f->obj = com_new(vt_fx, fxs.size()); fxs.push_back(f);
    fx_set(f, a[2], 0x3ff);
    w32(a[3], f->obj); return 0;
}
u32 enumfx(const Args& a) {
    Dev* d = D(a);
    if (!has_ff(d)) return 0;
    u32 p = galloc(552), t = a[3] & 0xff;
    for (u32 i = 0; i < NFX; i++) {
        if (t && t != fxdefs[i].type) continue;
        fx_info(p, i, d->wide);
        if (!guest_call(a[1], {p, a[2]})) break;
    }
    gfree(p); return 0;
}
u32 fxstate(const Args& a) {
    Dev* d = D(a);
    if (d->kind != JOY) return E_UNSUP;
    bool any = false, play = false;
    for (auto* f : fxs) if (f && f->dev == d && !f->dead) { any = true; play |= f->active(); }
    if (a[1]) w32(a[1], d->ffstate | 0x640 | (!any ? 1 : !play ? 2 : 0));
    return 0;
}
u32 fxcmd(const Args& a) {
    Dev* d = D(a);
    if (d->kind != JOY) return E_UNSUP;
    switch (a[1]) {
    case 1: case 2: fx_stopall(d); d->ffstate &= ~4u; break;
    case 4: d->ffstate |= 4; break;
    case 8: d->ffstate &= ~4u; break;
    case 0x10: case 0x20: d->ffstate = (d->ffstate & 4) | a[1]; break;
    }
    return 0;
}
}  // namespace

void dinput_key(int dik, bool down) {
    for (auto* d : devs) if (d && !d->dead && d->kind == KBD) if (Obj* o = find(d, dik)) push(d, *o, down ? 0x80 : 0);
}
// True while the guest holds an acquired DirectInput mouse; the Mac host then captures the pointer.
bool g_mouse_abs_host;  // set while the host delivers absolute pointer positions
bool dinput_mouse_abs() { return abs_mode(); }
bool g_dos_grab;  // src/dos
bool dinput_mouse_exclusive() {
    if (g_dos_grab) return true;
    if (abs_mode()) return false;
    for (auto* d : devs) if (d && !d->dead && d->kind == MOUSE && d->acq && d->excl) return true;
    return false;
}
bool dinput_mouse_active() {
    if (abs_mode()) return false;
    for (auto* d : devs) if (d && !d->dead && d->kind == MOUSE && d->acq && !d->objs.empty() && d->objs[0].dst != ~0u) return true;
    return false;
}
static bool di_live(Dev* d) { return d && !d->dead && d->kind == MOUSE && d->acq && d->reads && d->objs[0].dst != ~0u; }
bool dinput_mouse_polled(bool* exclusive) {
    bool any = false;
    for (auto* d : devs) if (di_live(d)) { any = true; if (exclusive) *exclusive |= d->excl; }
    return any;
}
void dinput_mouse_feed(int dx, int dy) {
    for (auto* d : devs) if (di_live(d)) {
        if (dx) { d->ax[0] += dx; push(d, d->objs[0], dx); }
        if (dy) { d->ax[1] += dy; push(d, d->objs[1], dy); }
    }
}
bool dinput_mouse_pending() {
    for (auto* d : devs) if (di_live(d)) {
        if (d->reads & 2) { for (auto& e : d->q) if (e.ofs == d->objs[0].dst || e.ofs == d->objs[1].dst) return true; }
        else if (d->ax[0] || d->ax[1]) return true;
    }
    return false;
}
void dinput_mouse(int dx, int dy, int b, bool down) {
    for (auto* d : devs) if (d && !d->dead && d->kind == MOUSE && d->acq) {
        if (b < 0 && g_mouse_abs_host && abs_mode()) { abs_on = abs_pending = true; if (d->event) event_set(d->event); continue; }
        if (b < 0) {
            abs_on = false;
            if (dx) { d->ax[0] += dx; push(d, d->objs[0], dx); }
            if (dy) { d->ax[1] += dy; push(d, d->objs[1], dy); }
        } else if (b < 3) { d->btn[b] = down ? 0x80 : 0; push(d, d->objs[3 + b], d->btn[b]); }
    }
}

void init_dinput() {
    padmap_init();
    init_names();
    on_tick([] { for (auto* d : devs) if (d && d->acq && d->kind == JOY) poll_joy(d); });
    vt_di = com_vtable("IDirectInput", {
        {"QueryInterface", 2, [](const Args& a) -> u32 {
            u32 g = r32(a[1]);
            if (!is_di(g)) { w32(a[2], 0); return E_NOIFACE; }
            if (is_wide(g)) di_wide = true;
            di_ref++; w32(a[2], a[0]); return 0; }},
        {"AddRef", 0, [](const Args&) -> u32 { return ++di_ref; }},
        {"Release", 0, [](const Args&) -> u32 { return di_ref > 0 ? --di_ref : 0; }},
        {"CreateDevice", 3, [](const Args& a) -> u32 { return create(a[1], a[2], di_wide, false); }},
        {"EnumDevices", 4, enumdev},
        {"GetDeviceStatus", 1, ok},
        {"RunControlPanel", 2, ok},
        {"Initialize", 2, [](const Args& a) -> u32 { if (a[2]) di_ver = a[2]; return 0; }},
        {"FindDevice", 3, [](const Args&) -> u32 { return NOTFOUND; }},
        {"CreateDeviceEx", 4, [](const Args& a) -> u32 {
            u32 g = a[2] ? r32(a[2]) : 0;
            if (!is_dev(g)) { if (a[3]) w32(a[3], 0); return E_NOIFACE; }
            return create(a[1], a[3], g ? is_wide(g) : di_wide, false); }},
    });
    vt_di8 = com_vtable("IDirectInput8", {
        {"QueryInterface", 2, [](const Args& a) -> u32 {
            u32 g = r32(a[1]);
            if (g && g != 0xBF798030 && g != 0xBF798031) { w32(a[2], 0); return E_NOIFACE; }
            di8_ref(a)++; w32(a[2], a[0]); return 0; }},
        {"AddRef", 0, [](const Args& a) -> u32 { return ++di8_ref(a); }},
        {"Release", 0, [](const Args& a) -> u32 { int& r = di8_ref(a); return r > 0 ? --r : 0; }},
        {"CreateDevice", 3, [](const Args& a) -> u32 { return create(a[1], a[2], com_id(a[0]) & 1, true); }},
        {"EnumDevices", 4, [](const Args& a) -> u32 { return enum_common(a[1], a[2], a[3], a[4], com_id(a[0]) & 1, true); }},
        {"GetDeviceStatus", 1, [](const Args& a) -> u32 { Kind k; return a[1] && kind_of(r32(a[1]), k) ? 0 : 1; }},
        {"RunControlPanel", 2, ok},
        {"Initialize", 2, ok},
        {"FindDevice", 3, [](const Args&) -> u32 { return NOTFOUND; }},
        {"EnumDevicesBySemantics", 5, [](const Args& a) -> u32 {
            bool wide = com_id(a[0]) & 1;
            std::vector<Kind> ks;
            if (joy_on() && (!(a[5] & 0x100) || ff_on())) ks.push_back(JOY);
            if ((a[5] & 0x4000) && !(a[5] & 0x100)) { ks.push_back(KBD); ks.push_back(MOUSE); }
            u32 p = galloc(1100);
            for (size_t i = 0; i < ks.size(); i++) {
                put_inst(p, ks[i], inst_size(wide, 0x800), wide, true);
                Dev* d = mk_dev(ks[i], wide, true);
                u32 r = guest_call(a[3], {p, d->obj, 1, u32(ks.size() - i - 1), a[4]});
                if (d->ref > 0 && !--d->ref) { d->dead = true; d->acq = false; }
                if (!r) break;
            }
            gfree(p); return 0; }},
        {"ConfigureDevices", 4, ok},
    });
    vt_dev = com_vtable("IDirectInputDevice", {DEV_METHODS(dev_qi)});
    vt_dev8 = com_vtable("IDirectInputDevice8", {DEV_METHODS(dev8_qi),
        {"BuildActionMap", 3, build_map},
        {"SetActionMap", 3, set_map},
        {"GetImageInfo", 1, [](const Args&) -> u32 { return 0x8004020B; }},
    });
    vt_fx = com_vtable("IDirectInputEffect", {
        {"QueryInterface", 2, [](const Args& a) -> u32 {
            u32 g = r32(a[1]);
            if (g && g != 0xE7E1F7C0) { w32(a[2], 0); return E_NOIFACE; }
            FX(a)->ref++; w32(a[2], a[0]); return 0; }},
        {"AddRef", 0, [](const Args& a) -> u32 { return ++FX(a)->ref; }},
        {"Release", 0, [](const Args& a) -> u32 { Fx* f = FX(a); if (f->ref > 0 && !--f->ref) { f->dead = true; f->playing = false; } return f->ref; }},
        {"Initialize", 3, [](const Args& a) -> u32 { if (a[3]) FX(a)->guid = r32(a[3]); return 0; }},
        {"GetEffectGuid", 1, [](const Args& a) -> u32 { fxguid(MEM + a[1], FX(a)->guid); return 0; }},
        {"GetParameters", 2, [](const Args& a) -> u32 { return fx_get(FX(a), a[1], a[2]); }},
        {"SetParameters", 2, [](const Args& a) -> u32 { fx_set(FX(a), a[1], a[2]); return 0; }},
        {"Start", 2, [](const Args& a) -> u32 { Fx* f = FX(a); if (a[2] & 1) fx_stopall(f->dev); f->start(a[1]); return 0; }},
        {"Stop", 0, [](const Args& a) -> u32 { FX(a)->playing = false; return 0; }},
        {"GetEffectStatus", 1, [](const Args& a) -> u32 { if (a[1]) w32(a[1], FX(a)->active()); return 0; }},
        {"Download", 0, ok},
        {"Unload", 0, [](const Args& a) -> u32 { FX(a)->playing = false; return 0; }},
        {"Escape", 1, [](const Args&) -> u32 { return E_UNSUP; }},
    });
    com_register("25e609e0-b259-11cf-bfc7-444553540000", [](u32 iid, u32 out) -> u32 {
        u32 g = r32(iid);
        if (!is_di(g)) { w32(out, 0); return E_NOIFACE; }
        return di_create(0x500, is_wide(g), out);
    });
    com_register("25e609e4-b259-11cf-bfc7-444553540000", di8_create);
}
API("dinput.dll", DirectInputCreateA, 4) { return di_create(a[1], false, a[2]); }
API("dinput.dll", DirectInputCreateW, 4) { return di_create(a[1], true, a[2]); }
API("dinput.dll", DirectInputCreateEx, 5) {
    u32 g = a[2] ? r32(a[2]) : 0;
    if (!is_di(g)) { if (a[3]) w32(a[3], 0); return E_NOIFACE; }
    return di_create(a[1], is_wide(g), a[3]);
}
API("dinput8.dll", DirectInput8Create, 5) { return di8_create(a[2], a[3]); }
