// winmm mixer API: one destination (speakers) with wave, MIDI and CD sources.
#include "audio.h"

using namespace aud;

namespace {
enum : u32 { E_LINE = 1024, E_CTL = 1025, E_VAL = 1026 };
constexpr u32 CT_VOL = 0x50030001, CT_MUTE = 0x20010002;

struct Line { u32 comp, target; const char *sname, *name; u32 vol[2] = {65535, 65535}; bool mute = false; };
Line lines[] = {
    {4, 1, "Master", "Master Volume"},
    {0x1008, 1, "Wave", "Wave"},
    {0x1004, 3, "MIDI", "SW Synth"},
    {0x1005, 5, "CD Audio", "CD Audio"},
};
constexpr int NL = 4;
struct Handle { u32 type, cb; };
std::map<u32, Handle> handles;
u32 next_h = 0x5E00;

u32 line_id(int i) { return i ? u32(i - 1) : 0xFFFF0000; }
int line_of(u32 id) { return id == 0xFFFF0000 ? 0 : id < NL - 1 ? int(id) + 1 : -1; }
u32 ctl_id(int i, int k) { return 1 + i * 2 + k; }  // k: 0 volume, 1 mute
bool ctl_of(u32 id, int& i, int& k) { if (id < 1 || id > NL * 2) return false; i = (id - 1) / 2; k = (id - 1) % 2; return true; }

void apply() {
    auto g = [](int i, int c) { return lines[i].mute ? 0.f : lines[i].vol[c] / 65535.f; };
    const int map[BUS_COUNT] = {1, 1, 3, 2};
    for (int b = 0; b < BUS_COUNT; b++) mixer_gain(b, g(0, 0) * g(map[b], 0), g(0, 1) * g(map[b], 1));
}

u32 check(u32 obj, u32 fl) {
    u32 kind = (fl >> 28) & 7;
    if (kind == 2 || kind == 4) return (fl & 0x80000000) ? MM_INVALHANDLE : MM_BADDEVICEID;
    if (kind > 5) return MM_INVALFLAG;
    if (fl & 0x80000000) return kind == 0 && !handles.count(obj) ? MM_INVALHANDLE : 0;
    if (kind == 0) return obj == 0 || obj == 0xFFFFFFFF || handles.count(obj) ? 0 : MM_BADDEVICEID;
    return obj == 0 || obj == 0xFFFFFFFF || obj == 0xFFFF ? 0 : MM_BADDEVICEID;
}

void put_line(u32 p, int i) {
    Line& l = lines[i];
    u32 v[10] = {168, 0, i ? u32(i - 1) : 0, line_id(i), 1 | (i ? 0x80000000u : 0), r32(p + 20), l.comp, 2, i ? 0u : u32(NL - 1), 2};
    memset(MEM + p, 0, 168);
    memcpy(MEM + p, v, 40);
    gstrcpy(p + 40, l.sname, 16); gstrcpy(p + 56, l.name, 64);
    w32(p + 120, l.target); w16(p + 128, 1); w16(p + 130, 2); w32(p + 132, 0x400);
    gstrcpy(p + 136, l.target == 3 ? "W98 MIDI Synth" : l.target == 5 ? "CD Audio" : "W98 Audio", 32);
}
void put_ctl(u32 p, u32 cap, int i, int k) {
    u8 c[148] = {};
    u32 v[5] = {148, ctl_id(i, k), k ? CT_MUTE : CT_VOL, k ? 1u : 0u, 0};
    memcpy(c, v, 20);
    strcpy((char*)c + 20, k ? "Mute" : "Volume");
    snprintf((char*)c + 36, 64, "%s %s", lines[i].sname, k ? "Mute" : "Volume");
    u32 mx = k ? 1 : 65535, st = k ? 2 : 192;
    memcpy(c + 104, &mx, 4); memcpy(c + 124, &st, 4);
    memcpy(MEM + p, c, std::min<u32>(cap, 148));
}
}  // namespace

#define W(n, c) API("winmm.dll", n, c)
W(mixerGetNumDevs, 0) { return 1; }
W(mixerOpen, 5) {
    if (u32 r = check(a[1], a[4])) return r;
    u32 h = next_h += 4;
    handles[h] = {(a[4] >> 16) & 7, a[2]};
    put32(a[0], h);
    return 0;
}
W(mixerClose, 1) { return handles.erase(a[0]) ? 0 : MM_INVALHANDLE; }
W(mixerGetDevCapsA, 3) {
    if (u32 r = check(a[0], 0)) return r;
    if (!gok(a[1])) return MM_INVALPARAM;
    u8 c[48] = {1, 0, 0x68, 0, 0, 4};
    strcpy((char*)c + 8, "W98 Audio Mixer");
    c[44] = 1;
    memcpy(MEM + a[1], c, std::min<u32>(a[2], 48));
    return 0;
}
W(mixerGetID, 3) {
    if (u32 r = check(a[0], a[2])) return r;
    if (!gok(a[1])) return MM_INVALPARAM;
    w32(a[1], 0);
    return 0;
}
W(mixerGetLineInfoA, 3) {
    if (u32 r = check(a[0], a[2])) return r;
    u32 p = a[1];
    if (!gok(p) || r32(p) < 168) return MM_INVALPARAM;
    int i = -1;
    switch (a[2] & 15) {
        case 0: if (!r32(p + 4)) i = 0; break;
        case 1: if (!r32(p + 4) && r32(p + 8) < NL - 1) i = r32(p + 8) + 1; break;
        case 2: i = line_of(r32(p + 12)); break;
        case 3:
            for (int k = 0; k < NL; k++) if (lines[k].comp == r32(p + 24)) i = k;
            if (r32(p + 24) == 0x1009) i = 3;  // auxiliary -> CD
            break;
        case 4:
            for (int k = NL - 1; k >= 0; k--) if (lines[k].target == r32(p + 120)) i = k;
            break;
        default: return MM_INVALFLAG;
    }
    if (i < 0) return E_LINE;
    put_line(p, i);
    return 0;
}
W(mixerGetLineControlsA, 3) {
    if (u32 r = check(a[0], a[2])) return r;
    u32 p = a[1];
    if (!gok(p) || r32(p) < 24) return MM_INVALPARAM;
    u32 n = r32(p + 12), cb = r32(p + 16), out = r32(p + 20), v = r32(p + 8);
    if (!gok(out) || cb < 148) return MM_INVALPARAM;
    int i = line_of(r32(p + 4)), k = 0;
    switch (a[2] & 15) {
        case 0:
            if (i < 0) return E_LINE;
            if (n != 2) return MM_INVALPARAM;
            put_ctl(out, cb, i, 0); put_ctl(out + cb, cb, i, 1);
            return 0;
        case 1:
            if (!ctl_of(v, i, k)) return E_CTL;
            w32(p + 4, line_id(i));
            break;
        case 2:
            if (i < 0) return E_LINE;
            if (v != CT_VOL && v != CT_MUTE) return E_CTL;
            k = v == CT_MUTE;
            break;
        default: return MM_INVALFLAG;
    }
    put_ctl(out, cb, i, k);
    return 0;
}
static u32 details(u32 obj, u32 p, u32 fl, bool set) {
    if (u32 r = check(obj, fl)) return r;
    if (!gok(p) || r32(p) < 24) return MM_INVALPARAM;
    int i, k;
    if (!ctl_of(r32(p + 4), i, k)) return E_CTL;
    u32 n = r32(p + 8), cb = r32(p + 16), d = r32(p + 20);
    if ((fl & 15) != 0) return MM_INVALFLAG;
    if (n < 1 || n > 2 || cb < 4 || !gok(d)) return MM_INVALPARAM;
    Line& l = lines[i];
    if (!set) {
        for (u32 c = 0; c < n; c++) w32(d + c * cb, k ? l.mute : l.vol[c]);
        return 0;
    }
    if (k) l.mute = r32(d) != 0;
    else {
        for (u32 c = 0; c < n; c++) if (r32(d + c * cb) > 65535) return E_VAL;
        l.vol[0] = r32(d); l.vol[1] = r32(d + (n > 1 ? cb : 0));
    }
    apply();
    for (auto& [h, x] : handles) if (x.type == 1 && x.cb) post_message(x.cb, 0x3D1, h, r32(p + 4));
    return 0;
}
W(mixerGetControlDetailsA, 3) { return details(a[0], a[1], a[2], false); }
W(mixerSetControlDetails, 3) { return details(a[0], a[1], a[2], true); }
W(mixerMessage, 4) { return handles.count(a[0]) ? MM_NOTSUPPORTED : MM_INVALHANDLE; }
