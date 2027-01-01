// MCIWnd: a thin window wrapper over the MCI command interface.
#include "media.h"

using namespace med;

namespace {
struct MW {
    u32 hwnd = 0, owner = 0, style = 0, id = 0, err = 0;
    u32 vol = 1000, speed = 1000, zoom = 100, repeat = 0, active = 500, inactive = 2000;
    std::string file, alias, ret;
    Rect src, dst;
};
std::map<u32, MW> wins;
u32 cls, counter;

u32 cmd(MW& w, u32 msg, u32 fl, std::initializer_list<u32> v = {}) {
    if (!w.id) return w.err = 275;
    GTmp p(64);
    w32(p, w.hwnd);
    u32 i = 4; for (u32 x : v) { w32(p + i, x); i += 4; }
    return w.err = call_api("winmm.dll", "mciSendCommandA", {w.id, msg, fl, p});
}
u32 status(MW& w, u32 item) {
    if (!w.id) return 0;
    GTmp p(32); w32(p + 8, item);
    return call_api("winmm.dll", "mciSendCommandA", {w.id, 0x814, 0x100, p}) ? 0 : r32(p + 4);
}
std::string str(MW& w, const std::string& s) {
    GTmp c(u32(s.size()) + 1), o(256);
    gstrcpy(c, s, u32(s.size()) + 1);
    w.err = call_api("winmm.dll", "mciSendStringA", {c, o, 256, w.hwnd});
    return gstr(o);
}
void note(MW& w, u32 flag, u32 msg, u32 lp) { if ((w.style & flag) && w.owner) post_message(w.owner, msg, w.hwnd, lp); }
void mode(MW& w) { note(w, 0x100, 0x400 + 200, status(w, 4)); }
void close_(MW& w) { if (w.id) { cmd(w, 0x804, 0); w.id = 0; w.file.clear(); } }
u32 open_(MW& w, const std::string& f) {
    close_(w);
    w.alias = "mciwnd" + std::to_string(++counter);
    std::string r = str(w, "open \"" + f + "\" alias " + w.alias);
    if (w.err) { note(w, 0x1000, 0x400 + 205, w.err); return w.err; }
    w.id = atoi(r.c_str()); w.file = f;
    GTmp p(32);
    if (!call_api("winmm.dll", "mciSendCommandA", {w.id, 0x843, 0x20000, p})) {
        w.src = w.dst = rd<Rect>(p + 4);
        cmd(w, 0x841, 0x10000, {w.hwnd});
        if (!(w.style & 1) && w.src.w) call_api("user32.dll", "SetWindowPos", {w.hwnd, 0, 0, 0, u32(w.src.w), u32(w.src.h), 0x16});
    }
    mode(w);
    return 0;
}
u32 play(MW& w, u32 fl = 0, u32 from = 0, u32 to = 0) {
    if (!(fl & 4) && w.id && status(w, 2) >= status(w, 1)) { fl |= 4; from = 0; }
    if (w.repeat) fl |= 0x10000;
    u32 r = cmd(w, 0x806, fl | 1, {from, to});
    mode(w);
    return r;
}
u32 put(u32 p, u32 cap, const std::string& s, bool wide) {
    if (gok(p) && cap) { if (wide) putw(p, s, cap); else gstrcpy(p, s, cap); }
    return 0;
}

u32 proc(const Args& a) {
    u32 h = a[0], m = a[1], wp = a[2], lp = a[3];
    auto it = wins.find(h);
    if (it == wins.end()) return call_api("user32.dll", "DefWindowProcA", {h, m, wp, lp});
    MW& w = it->second;
    bool wide = false;
    if (m > 0x400 + 200 && m <= 0x400 + 252) { wide = true; m = m == 0x400 + 252 ? 0x400 + 153 : m - 100; }
    switch (m) {
        case 0x2: close_(w); wins.erase(h); return 0;
        case 0x5: if (w.id && !(w.style & 4)) { w.dst = {0, 0, int(lp & 0xFFFF), int(lp >> 16)}; cmd(w, 0x842, 0x50000, {0, 0, u32(w.dst.w), u32(w.dst.h)}); } return 0;
        case 0xF: if (w.id) cmd(w, 0x854, 0); break;
        case 0x3B9: if (lp == w.id) { mode(w); note(w, 0x200, 0x400 + 201, status(w, 2)); } return 0;
        case 0x804: close_(w); return 0;
        case 0x806: return play(w);
        case 0x807: {
            u32 r = s32(lp) == -1 ? cmd(w, 0x807, 0x100) : s32(lp) == -2 ? cmd(w, 0x807, 0x200) : cmd(w, 0x807, 8, {lp});
            note(w, 0x200, 0x400 + 201, status(w, 2));
            return r;
        }
        case 0x808: case 0x809: case 0x855: { u32 r = cmd(w, m, 0); mode(w); return r; }
        case 0x80E: return cmd(w, 0x80E, 0x20000 | (s32(lp) < 0 ? 0x10000 : 0), {u32(abs(s32(lp)))});
    }
    if (m < 0x400 + 100 || m > 0x400 + 153) return call_api("user32.dll", "DefWindowProcA", {h, m, wp, lp});
    auto in = [&] { return wide ? wstr(lp) : std::string(gok(lp) ? gstr(lp) : ""); };
    switch (m - 0x400) {
        case 100: return w.id;
        case 101: {
            std::string s = in(); auto sp = s.find(' ');
            w.ret = str(w, sp == std::string::npos ? s + " " + w.alias : s.substr(0, sp) + " " + w.alias + s.substr(sp));
            return w.err;
        }
        case 102: { u32 v = status(w, 2); put(lp, wp, std::to_string(v), wide); return v; }
        case 103: return 0;
        case 104: case 105: return status(w, 1);
        case 106: { u32 v = status(w, 4); put(lp, wp, v == 526 ? "playing" : v == 529 ? "paused" : v ? "stopped" : "", wide); return v; }
        case 108: w.zoom = lp; if (w.src.w) call_api("user32.dll", "SetWindowPos", {h, 0, 0, 0, w.src.w * lp / 100, w.src.h * lp / 100, 0x16}); return 0;
        case 109: return w.zoom;
        case 110: w.vol = lp; return cmd(w, 0x873, 0x1800000, {0x4002, lp});
        case 111: return w.vol;
        case 112: w.speed = lp; return cmd(w, 0x80D, 0x20000, {0, 0, lp});
        case 113: return w.speed;
        case 114: w.repeat = lp; return 0;
        case 115: return w.repeat;
        case 119: str(w, "set " + w.alias + " time format " + in()); return w.err;
        case 120: return put(lp, wp, str(w, "status " + w.alias + " time format"), wide);
        case 122: return play(w, 4, lp, 0);
        case 123: return play(w, 8, 0, lp);
        case 124: return put(lp, wp, w.file, wide);
        case 125: return put(lp, wp, str(w, "capability " + w.alias + " device type"), wide);
        case 128: {
            GTmp o(256);
            if (w.err) call_api("winmm.dll", "mciGetErrorStringA", {w.err, o, 256});
            put(lp, wp, gstr(o), wide);
            return w.err;
        }
        case 129: w.active = wp; w.inactive = lp; return 0;
        case 130: w.active = wp; return 0;
        case 131: w.inactive = wp; return 0;
        case 132: return w.active;
        case 133: return w.inactive;
        case 135: w.style = (w.style & ~wp) | (lp & wp); return 0;
        case 136: return w.style;
        case 137: return w.id;
        case 138: return put(lp, wp, w.ret, wide);
        case 139: return 274;
        case 140: if (gok(lp)) { u32 r[4] = {0, 0, u32(w.src.w), u32(w.src.h)}; memcpy(MEM + lp, r, 16); } return 0;
        case 141: return 0;
        case 142: if (gok(lp)) { u32 r[4] = {u32(w.dst.x), u32(w.dst.y), u32(w.dst.x + w.dst.w), u32(w.dst.y + w.dst.h)}; memcpy(MEM + lp, r, 16); } return 0;
        case 143:
            if (gok(lp)) { w.dst = {s32(r32(lp)), s32(r32(lp + 4)), s32(r32(lp + 8) - r32(lp)), s32(r32(lp + 12) - r32(lp + 4))}; cmd(w, 0x842, 0x50000, {u32(w.dst.x), u32(w.dst.y), u32(w.dst.w), u32(w.dst.h)}); }
            return 0;
        case 144: return w.id != 0;
        case 145: return w.src.w > 0;
        case 152: w.owner = wp; return 0;
        case 153: return gok(lp) ? open_(w, in()) : 275;
    }
    return 0;
}
u32 reg() {
    if (cls) return 1;
    cls = gstrdup("MCIWndClass");
    u32 wc = galloc(40);
    w32(wc + 4, api_thunk("MCIWndProc", 4, proc));
    w32(wc + 36, cls);
    return call_api("user32.dll", "RegisterClassA", {wc}) != 0;
}
u32 create(u32 parent, u32 inst, u32 style, const std::string& file) {
    reg();
    u32 ws = style & 0xFFFF0000;
    if (!ws) ws = parent ? 0x50000000 : 0x10CF0000;
    u32 h = call_api("user32.dll", "CreateWindowExA", {0, cls, 0, ws, 0, 0, 320, 240, parent, 0, inst, 0});
    if (!h) return 0;
    MW& w = wins[h];
    w.hwnd = h; w.owner = parent; w.style = style & 0xFFFF;
    if (!file.empty()) open_(w, file);
    return h;
}
}  // namespace

API("msvfw32.dll", MCIWndRegisterClass, -1) { return reg(); }
API("msvfw32.dll", MCIWndCreateA, -1) { return create(a[0], a[1], a[2], gok(a[3]) ? gstr(a[3]) : ""); }
API("msvfw32.dll", MCIWndCreate, -1) { return create(a[0], a[1], a[2], gok(a[3]) ? gstr(a[3]) : ""); }
API("msvfw32.dll", MCIWndCreateW, -1) { return create(a[0], a[1], a[2], wstr(a[3])); }
