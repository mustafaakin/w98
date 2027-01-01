// Win16 MMSYSTEM: wave, MIDI, aux, timers, joystick, mixer and tasks over the 32-bit winmm.
#include "mm16.h"
#include "audio/audio.h"

using namespace x16;
using namespace mm16;

FWD16(MMSYSTEM, 101, joyGetNumDevs, "", "winmm.dll", "joyGetNumDevs", "", 'w')
FWD16(MMSYSTEM, 105, joyReleaseCapture, "w", "winmm.dll", "joyReleaseCapture", "w", 'w')
FWD16(MMSYSTEM, 106, joySetCapture, "wwww", "winmm.dll", "joySetCapture", "hwww", 'w')
FWD16(MMSYSTEM, 107, joySetThreshold, "ww", "winmm.dll", "joySetThreshold", "ww", 'w')
FWD16(MMSYSTEM, 201, midiOutGetNumDevs, "", "winmm.dll", "midiOutGetNumDevs", "", 'w')
FWD16(MMSYSTEM, 203, midiOutGetErrorText, "wpw", "winmm.dll", "midiOutGetErrorTextA", "wpw", 'w')
FWD16(MMSYSTEM, 208, midiOutShortMsg, "wl", "winmm.dll", "midiOutShortMsg", "hl", 'w')
FWD16(MMSYSTEM, 211, midiOutGetVolume, "wp", "winmm.dll", "midiOutGetVolume", "dp", 'w')
FWD16(MMSYSTEM, 212, midiOutSetVolume, "wl", "winmm.dll", "midiOutSetVolume", "dl", 'w')
FWD16(MMSYSTEM, 213, midiOutCachePatches, "wwpw", "winmm.dll", "midiOutCachePatches", "hwpw", 'w')
FWD16(MMSYSTEM, 214, midiOutCacheDrumPatches, "wwpw", "winmm.dll", "midiOutCacheDrumPatches", "hwpw", 'w')
FWD16(MMSYSTEM, 216, midiOutMessage, "wwll", "winmm.dll", "midiOutMessage", "dwll", 'l')
FWD16(MMSYSTEM, 250, midiStreamProperty, "wpl", "winmm.dll", "midiStreamProperty", "hpl", 'w')
FWD16(MMSYSTEM, 301, midiInGetNumDevs, "", "winmm.dll", "midiInGetNumDevs", "", 'w')
FWD16(MMSYSTEM, 302, midiInGetDevCaps, "wpw", "winmm.dll", "midiInGetDevCapsA", "dpw", 'w')
FWD16(MMSYSTEM, 303, midiInGetErrorText, "wpw", "winmm.dll", "midiInGetErrorTextA", "wpw", 'w')
FWD16(MMSYSTEM, 305, midiInClose, "w", "winmm.dll", "midiInClose", "h", 'w')
FWD16(MMSYSTEM, 309, midiInStart, "w", "winmm.dll", "midiInStart", "h", 'w')
FWD16(MMSYSTEM, 310, midiInStop, "w", "winmm.dll", "midiInStop", "h", 'w')
FWD16(MMSYSTEM, 311, midiInReset, "w", "winmm.dll", "midiInReset", "h", 'w')
FWD16(MMSYSTEM, 313, midiInMessage, "wwll", "winmm.dll", "midiInMessage", "dwll", 'l')
FWD16(MMSYSTEM, 350, auxGetNumDevs, "", "winmm.dll", "auxGetNumDevs", "", 'w')
FWD16(MMSYSTEM, 352, auxGetVolume, "wp", "winmm.dll", "auxGetVolume", "dp", 'w')
FWD16(MMSYSTEM, 353, auxSetVolume, "wl", "winmm.dll", "auxSetVolume", "dl", 'w')
FWD16(MMSYSTEM, 354, auxOutMessage, "wwll", "winmm.dll", "auxOutMessage", "dwll", 'l')
FWD16(MMSYSTEM, 401, waveOutGetNumDevs, "", "winmm.dll", "waveOutGetNumDevs", "", 'w')
FWD16(MMSYSTEM, 403, waveOutGetErrorText, "wpw", "winmm.dll", "waveOutGetErrorTextA", "wpw", 'w')
FWD16(MMSYSTEM, 409, waveOutPause, "w", "winmm.dll", "waveOutPause", "h", 'w')
FWD16(MMSYSTEM, 410, waveOutRestart, "w", "winmm.dll", "waveOutRestart", "h", 'w')
FWD16(MMSYSTEM, 413, waveOutGetPitch, "wp", "winmm.dll", "waveOutGetPitch", "hp", 'w')
FWD16(MMSYSTEM, 414, waveOutSetPitch, "wl", "winmm.dll", "waveOutSetPitch", "hl", 'w')
FWD16(MMSYSTEM, 415, waveOutGetVolume, "wp", "winmm.dll", "waveOutGetVolume", "dp", 'w')
FWD16(MMSYSTEM, 416, waveOutSetVolume, "wl", "winmm.dll", "waveOutSetVolume", "dl", 'w')
FWD16(MMSYSTEM, 417, waveOutGetPlaybackRate, "wp", "winmm.dll", "waveOutGetPlaybackRate", "hp", 'w')
FWD16(MMSYSTEM, 418, waveOutSetPlaybackRate, "wl", "winmm.dll", "waveOutSetPlaybackRate", "hl", 'w')
FWD16(MMSYSTEM, 419, waveOutBreakLoop, "w", "winmm.dll", "waveOutBreakLoop", "h", 'w')
FWD16(MMSYSTEM, 421, waveOutMessage, "wwll", "winmm.dll", "waveOutMessage", "dwll", 'l')
FWD16(MMSYSTEM, 501, waveInGetNumDevs, "", "winmm.dll", "waveInGetNumDevs", "", 'w')
FWD16(MMSYSTEM, 502, waveInGetDevCaps, "wpw", "winmm.dll", "waveInGetDevCapsA", "dpw", 'w')
FWD16(MMSYSTEM, 503, waveInGetErrorText, "wpw", "winmm.dll", "waveInGetErrorTextA", "wpw", 'w')
FWD16(MMSYSTEM, 505, waveInClose, "w", "winmm.dll", "waveInClose", "h", 'w')
FWD16(MMSYSTEM, 509, waveInStart, "w", "winmm.dll", "waveInStart", "h", 'w')
FWD16(MMSYSTEM, 510, waveInStop, "w", "winmm.dll", "waveInStop", "h", 'w')
FWD16(MMSYSTEM, 511, waveInReset, "w", "winmm.dll", "waveInReset", "h", 'w')
FWD16(MMSYSTEM, 514, waveInMessage, "wwll", "winmm.dll", "waveInMessage", "dwll", 'l')
FWD16(MMSYSTEM, 605, timeBeginPeriod, "w", "winmm.dll", "timeBeginPeriod", "w", 'w')
FWD16(MMSYSTEM, 606, timeEndPeriod, "w", "winmm.dll", "timeEndPeriod", "w", 'w')
FWD16(MMSYSTEM, 607, timeGetTime, "", "winmm.dll", "timeGetTime", "", 'l')
FWD16(MMSYSTEM, 706, mciGetErrorString, "lpw", "winmm.dll", "mciGetErrorStringA", "lpw", 'w')
FWD16(MMSYSTEM, 707, mciSetDriverData, "wl", "winmm.dll", "mciSetDriverData", "wl", 'w')
FWD16(MMSYSTEM, 708, mciGetDriverData, "w", "winmm.dll", "mciGetDriverData", "w", 'l')
FWD16(MMSYSTEM, 710, mciDriverYield, "w", "winmm.dll", "mciDriverYield", "w", 'w')
FWD16(MMSYSTEM, 711, mciDriverNotify, "www", "winmm.dll", "mciDriverNotify", "hww", 'w')
FWD16(MMSYSTEM, 713, mciFreeCommandResource, "w", "winmm.dll", "mciFreeCommandResource", "w", 'w')
FWD16(MMSYSTEM, 715, mciGetDeviceIDFromElementID, "lp", "winmm.dll", "mciGetDeviceIDFromElementIDA", "lp", 'w')
FWD16(MMSYSTEM, 800, mixerGetNumDevs, "", "winmm.dll", "mixerGetNumDevs", "", 'w')
FWD16(MMSYSTEM, 804, mixerMessage, "wwll", "winmm.dll", "mixerMessage", "dwll", 'l')

// ---------------- callbacks ----------------
namespace {
enum { CB_NONE, CB_WINDOW, CB_TASK, CB_FUNC, CB_EVENT = 5 };
enum Kind { K_WAVE, K_MIDI, K_STREAM };

struct Hdr { u32 seg, h32; };
struct Dev {
    u32 id, h = 0, out = 0;
    Kind kind;
    u32 type, cb, inst, tid;
    std::vector<Hdr> hdrs;
    u32 inq() const { return kind == K_WAVE ? 0x10 : 4; }
    u32 size() const { return kind == K_WAVE ? 32 : kind == K_STREAM ? 64 : 28; }
    Hdr* find(u32 seg) {
        u32 l = lin16(seg);
        for (auto& x : hdrs) if (x.seg == seg || (l && lin16(x.seg) == l)) return &x;
        return nullptr;
    }
    ~Dev() { for (auto& x : hdrs) gfree(x.h32); }
};
auto& devs = *new std::map<u32, std::shared_ptr<Dev>>;  // by callback id
u32 next_id = 1;

std::shared_ptr<Dev> dev_of(u32 h) {
    u32 v = H(h);
    for (auto& [id, d] : devs) if (d->h && d->h == v) return d;
    return nullptr;
}

void deliver(u32 type, u32 cb, u32 h, u32 msg, u32 inst, u32 p1, u32 p2, u32 tid) {
    if (!cb) return;
    switch (type) {
    case CB_WINDOW: post_message(H(cb), msg, h, p1); break;
    case CB_TASK: call("user32.dll", "PostThreadMessageA", tid, msg, h, p1); break;
    case CB_FUNC: cb16(cb, "wwlll", h, msg, inst, p1, p2); break;
    case CB_EVENT: event_set(H(cb)); break;
    }
}

void sync_down(Dev& d, Hdr& x) {
    u32 l = lin16(x.seg);
    if (!l) return;
    w32(l + 16, r32(x.h32 + 16));
    if (d.kind == K_STREAM) w32(l + 28, r32(x.h32 + 28));
}

u32 mm_thunk() {
    static u32 t;
    if (!t) t = thunk32("mm16Callback", 5, [](const Args& a) -> u32 {
        auto it = devs.find(a[2]);
        if (it == devs.end()) return 0;
        auto d = it->second;
        u32 msg = a[1], p1 = a[3];
        if (!d->h) { d->h = a[0]; if (d->out) w16(d->out, h16(d->h)); }
        if (msg == 0x3BD || msg == 0x3C9 || msg == 0x3CA) {
            u32 s = 0;
            for (auto& x : d->hdrs) if (x.h32 == p1) { sync_down(*d, x); s = x.seg; break; }
            if (!s) return 0;
            p1 = s;
        }
        deliver(d->type, d->cb, h16(d->h), msg, d->inst, p1, a[4], d->tid);
        return 0;
    });
    return t;
}

// Every device reports through our thunk so that WHDR_DONE reaches the 16-bit header even without a callback.
template <class F> u32 open_dev(Kind k, u32 out, u32 cb, u32 inst, u32 fl, F f) {
    auto d = std::make_shared<Dev>();
    d->id = next_id++; d->kind = k; d->out = out; d->type = (fl >> 16) & 7; d->cb = cb; d->inst = inst; d->tid = cur->id;
    devs[d->id] = d;
    Buf o(4);
    u32 r = f(o.p, mm_thunk(), d->id, (fl & ~0x70000u) | 0x30000);
    if (r) { devs.erase(d->id); return u16(r); }
    d->h = r32(o); d->out = 0;
    w16(out, h16(d->h));
    return 0;
}
u32 close_dev(const char* fn, u32 h) {
    auto d = dev_of(h);
    u32 v = H(h), r = M(fn, v);
    if (!r && d) { devs.erase(d->id); h16_drop(v); }
    return u16(r);
}

Hdr* hdr_for(Dev& d, u32 seg, u32 l) {
    if (Hdr* x = d.find(seg)) return x;
    d.hdrs.push_back({seg, galloc(64)});
    Hdr& x = d.hdrs.back();
    w32(x.h32 + 16, r32(l + 16) & ~d.inq());
    return &x;
}
void sync_up(Dev& d, Hdr& x, u32 l) {
    w32(x.h32, lin16(r32(l)));
    w32(x.h32 + 4, r32(l + 4)); w32(x.h32 + 8, r32(l + 8)); w32(x.h32 + 12, r32(l + 12));
    u32 keep = d.inq() | 2;
    w32(x.h32 + 16, (r32(l + 16) & ~keep) | (r32(x.h32 + 16) & keep) | (r32(l + 16) & 2));
    if (d.kind == K_WAVE) w32(x.h32 + 20, r32(l + 20));
}
const char* pre(Dev& d) { return d.kind == K_WAVE ? "waveOut" : "midiOut"; }
std::string fn_of(Dev& d, const char* s) { return std::string(pre(d)) + s; }

u32 prepare(const A16& a) {
    auto d = dev_of(a[0]);
    if (!d) return E_HANDLE;
    u32 l = lin16(a[1]);
    if (!l || a[2] < 28) return E_PARAM;
    Hdr* x = hdr_for(*d, a[1], l);
    if (r32(x->h32 + 16) & d->inq()) return 0;
    sync_up(*d, *x, l);
    u32 r = M(fn_of(*d, "PrepareHeader").c_str(), d->h, x->h32, d->size());
    sync_down(*d, *x);
    return u16(r);
}
u32 unprepare(const A16& a) {
    auto d = dev_of(a[0]);
    if (!d) return E_HANDLE;
    u32 l = lin16(a[1]);
    if (!l || a[2] < 28) return E_PARAM;
    Hdr* x = d->find(a[1]);
    if (!x) { w32(l + 16, r32(l + 16) & ~2u); return 0; }
    u32 r = M(fn_of(*d, "UnprepareHeader").c_str(), d->h, x->h32, d->size());
    aud::flush_deferred();
    x = d->find(a[1]);
    if (!x) return u16(r);
    sync_down(*d, *x);
    if (!r) {
        gfree(x->h32);
        d->hdrs.erase(d->hdrs.begin() + (x - d->hdrs.data()));
    }
    return u16(r);
}
u32 submit(const A16& a, const char* fn) {
    auto d = dev_of(a[0]);
    if (!d) return E_HANDLE;
    u32 l = lin16(a[1]);
    if (!l || a[2] < 28) return E_PARAM;
    Hdr* x = d->find(a[1]);
    if (!x) {
        if (!(r32(l + 16) & 2)) return d->kind == K_WAVE ? 34 : 64;
        x = hdr_for(*d, a[1], l);  // header copied after it was prepared
    }
    x->seg = a[1];
    if (r32(x->h32 + 16) & d->inq()) return d->kind == K_WAVE ? 33 : 65;
    sync_up(*d, *x, l);
    u32 n = r32(l + 4);
    if (n > (256u << 20)) return E_PARAM;
    Huge m(r32(l), n);
    w32(x->h32, m.p);
    u32 h32p = x->h32;
    // Publish the queued state first: the callback may run inside the call.
    u32 old = r32(l + 16);
    w32(l + 16, (old & ~1u) | d->inq());
    u32 r = M(fn, d->h, h32p, d->size());
    if (r) w32(l + 16, old);
    return u16(r);
}
u32 reset_dev(const char* fn, u32 h) {
    auto d = dev_of(h);
    u32 r = M(fn, H(h));
    if (d) for (auto& x : d->hdrs) if (u32 l = lin16(x.seg)) if (r32(l + 16) & d->inq()) sync_down(*d, x);
    return u16(r);
}

u32 get_id(const char* fn, const A16& a) {
    if (!a[1]) return E_PARAM;
    Buf b(4);
    u32 r = M(fn, H(a[0]), b.p);
    if (!r) w16(a[1], r32(b));
    return u16(r);
}
u32 get_pos(const char* fn, const A16& a) {
    if (!a[1]) return E_PARAM;
    Buf b(16);
    w32(b, r16(a[1]));
    u32 r = M(fn, H(a[0]), b.p, 12);
    if (!r) { w16(a[1], r32(b)); memcpy(MEM + a[1] + 2, MEM + b.p + 4, a[2] >= 8 ? 6 : 4); }
    return u16(r);
}

// Caps structs: mid, pid, version, name[32], then fields. `tail` lists (offset32, size) pairs.
u32 caps(const char* fn, const A16& a, std::initializer_list<std::pair<int, int>> tail) {
    if (!a[1]) return a[2] ? u32(E_PARAM) : 0;
    Buf b(64);
    u32 r = M(fn, dev(a[0]), b.p, 52);
    if (r) return u16(r);
    u8 c[64]; int o = 38;
    memcpy(c, MEM + b.p, 6); memcpy(c + 6, MEM + b.p + 8, 32);
    for (auto [off, n] : tail) { memcpy(c + o, MEM + b.p + off, n); o += n; }
    memcpy(MEM + a[1], c, std::min<int>(a[2], o));
    return 0;
}
}  // namespace

// ---------------- wave ----------------
MM16(402, waveOutGetDevCaps, "wpw") { return caps("waveOutGetDevCapsA", a, {{40, 4}, {44, 2}, {48, 4}}); }
MM16(404, waveOutOpen, "pwplll") {
    if (!a[2]) return E_PARAM;
    Buf f(320);
    u16 tag = r16(a[2]);
    u32 n = tag == 1 ? 16 : 18 + std::min<u32>(r16(a[2] + 16), 256);
    memcpy(MEM + f.p, MEM + a[2], n);
    if (a[5] & 1) return u16(M("waveOutOpen", 0, dev(a[1]), f.p, 0, 0, a[5] & 0xffff));
    if (!a[0]) return E_PARAM;
    return open_dev(K_WAVE, a[0], a[3], a[4], a[5], [&](u32 o, u32 t, u32 id, u32 fl) { return M("waveOutOpen", o, dev(a[1]), f.p, t, id, fl); });
}
MM16(405, waveOutClose, "w") { return close_dev("waveOutClose", a[0]); }
MM16(406, waveOutPrepareHeader, "wSw") { return prepare(a); }
MM16(407, waveOutUnprepareHeader, "wSw") { return unprepare(a); }
MM16(408, waveOutWrite, "wSw") { return submit(a, "waveOutWrite"); }
MM16(411, waveOutReset, "w") { return reset_dev("waveOutReset", a[0]); }
MM16(412, waveOutGetPosition, "wpw") { spin_check(20000); return get_pos("waveOutGetPosition", a); }
MM16(420, waveOutGetID, "wp") { return get_id("waveOutGetID", a); }

MM16(504, waveInOpen, "pwplll") { Buf o(4); return u16(M("waveInOpen", o.p, dev(a[1]), a[2], 0, 0, a[5] & 0xffff)); }
MM16(506, waveInPrepareHeader, "wSw") { return E_HANDLE; }
MM16(507, waveInUnprepareHeader, "wSw") { return E_HANDLE; }
MM16(508, waveInAddBuffer, "wSw") { return E_HANDLE; }
MM16(512, waveInGetPosition, "wpw") { return E_HANDLE; }
MM16(513, waveInGetID, "wp") { return E_HANDLE; }

// ---------------- MIDI ----------------
MM16(202, midiOutGetDevCaps, "wpw") { return caps("midiOutGetDevCapsA", a, {{40, 12}}); }
MM16(204, midiOutOpen, "pwlll") {
    if (!a[0]) return E_PARAM;
    return open_dev(K_MIDI, a[0], a[2], a[3], a[4], [&](u32 o, u32 t, u32 id, u32 fl) { return M("midiOutOpen", o, dev(a[1]), t, id, fl); });
}
MM16(205, midiOutClose, "w") { return close_dev("midiOutClose", a[0]); }
MM16(206, midiOutPrepareHeader, "wSw") { return prepare(a); }
MM16(207, midiOutUnprepareHeader, "wSw") { return unprepare(a); }
MM16(209, midiOutLongMsg, "wSw") { return submit(a, "midiOutLongMsg"); }
MM16(210, midiOutReset, "w") { return reset_dev("midiOutReset", a[0]); }
MM16(215, midiOutGetID, "wp") { return get_id("midiOutGetID", a); }

MM16(251, midiStreamOpen, "ppllll") {
    if (!a[0] || !a[1]) return E_PARAM;
    Buf id(4); w32(id, dev(r16(a[1])));
    u32 r = open_dev(K_STREAM, a[0], a[3], a[4], a[5], [&](u32 o, u32 t, u32 i, u32 fl) { return M("midiStreamOpen", o, id.p, a[2], t, i, fl); });
    if (!r) w16(a[1], r32(id));
    return r;
}
MM16(252, midiStreamClose, "w") { return close_dev("midiStreamClose", a[0]); }
MM16(253, midiStreamPosition, "wpw") { return get_pos("midiStreamPosition", a); }
MM16(254, midiStreamOut, "wSw") { return submit(a, "midiStreamOut"); }
MM16(255, midiStreamPause, "w") { return u16(M("midiStreamPause", H(a[0]))); }
MM16(256, midiStreamRestart, "w") { return u16(M("midiStreamRestart", H(a[0]))); }
MM16(257, midiStreamStop, "w") { return reset_dev("midiStreamStop", a[0]); }

MM16(304, midiInOpen, "pwlll") { Buf o(4); return u16(M("midiInOpen", o.p, dev(a[1]), 0, 0, 0)); }
MM16(306, midiInPrepareHeader, "wSw") { return E_HANDLE; }
MM16(307, midiInUnprepareHeader, "wSw") { return E_HANDLE; }
MM16(308, midiInAddBuffer, "wSw") { return E_HANDLE; }
MM16(312, midiInGetID, "wp") { return E_HANDLE; }

MM16(351, auxGetDevCaps, "wpw") { return caps("auxGetDevCapsA", a, {{40, 2}, {44, 4}}); }

// ---------------- timers ----------------
namespace {
struct Tmr { u32 proc, user; bool periodic; };
std::map<u32, Tmr> timers;
u32 timer_thunk() {
    static u32 t;
    if (!t) t = thunk32("timeSetEvent16", 5, [](const Args& a) -> u32 {
        auto it = timers.find(a[0]);
        if (it == timers.end()) return 0;
        Tmr m = it->second;
        if (!m.periodic) timers.erase(it);
        cb16(m.proc, "wwlll", a[0], a[1], m.user, 0, 0);
        return 0;
    });
    return t;
}
}  // namespace
MM16(602, timeSetEvent, "wwSlw") {
    if (!lin16(a[2])) return 0;
    u32 id = M("timeSetEvent", a[0], a[1], timer_thunk(), 0, a[4] & 1);
    if (id) timers[id] = {a[2], a[3], bool(a[4] & 1)};
    return u16(id);
}
MM16(603, timeKillEvent, "w") { timers.erase(a[0]); return u16(M("timeKillEvent", a[0])); }
MM16(601, timeGetSystemTime, "pw") {
    Buf b(16);
    u32 r = M("timeGetSystemTime", b.p, 12);
    if (!r && a[0] && a[1] >= 6) { w16(a[0], r32(b)); w32(a[0] + 2, r32(b + 4)); }
    return u16(r);
}
MM16(604, timeGetDevCaps, "pw") {
    if (!a[0]) return E_PARAM;
    Buf b(8);
    u32 r = M("timeGetDevCaps", b.p, 8);
    if (r) return u16(r);
    u16 c[2] = {u16(r32(b)), u16(std::min<u32>(r32(b + 4), 65535))};
    memcpy(MEM + a[0], c, std::min<u32>(a[1], 4));
    return 0;
}

// ---------------- joystick ----------------
MM16(102, joyGetDevCaps, "wpw") {
    if (!a[1]) return E_PARAM;
    Buf b(404);
    u32 r = M("joyGetDevCapsA", a[0], b.p, 404);
    if (r) return u16(r);
    Buf c(400);
    memcpy(MEM + c.p, MEM + b.p, 36);
    dn16(b + 36, c + 36, 19);
    w16(c + 48, std::min<u32>(r32(b + 60), 4));  // Win16 joysticks have at most four buttons
    memcpy(MEM + c.p + 74, MEM + b.p + 112, 292);
    memcpy(MEM + a[1], MEM + c.p, std::min<u32>(a[2], 366));
    return 0;
}
MM16(103, joyGetPos, "wp") {
    if (!a[1]) return 165;
    Buf b(16);
    u32 r = M("joyGetPos", a[0], b.p);
    if (!r) dn16(b, a[1], 4);
    return u16(r);
}
MM16(110, joyGetPosEx, "wp") { return u16(M("joyGetPosEx", a[0], a[1])); }
MM16(104, joyGetThreshold, "wp") {
    Buf b(4);
    u32 r = M("joyGetThreshold", a[0], b.p);
    if (!r && a[1]) w16(a[1], r32(b));
    return u16(r);
}
MM16(109, joySetCalibration, "w") { return 0; }
MM16(111, joyConfigChanged, "l") { return u16(M("joyConfigChanged", a[0])); }

// ---------------- sounds ----------------
namespace {
u32 play_mem(u32 seg, u32 fl) {
    u32 l = lin16(seg);
    if (!l || r32(l) != 0x46464952) return 0;
    Huge m(seg, std::min<u32>(r32(l + 4) + 8, 64u << 20));
    return M("PlaySoundA", m.p, 0, (fl & 0x1b) | 4);
}
u32 play_res(u16 mod, u32 name, u32 fl) {
    static u32 type = gstrdup("WAVE");
    u32 sz = 0, p = res16(mod ? mod : w16_hinst(), type, name, &sz);
    return p ? M("PlaySoundA", p, 0, (fl & 0x1b) | 4) : 0;
}
u32 play_name(u32 name, u32 fl) {
    std::string n = gstr(name); VEntry e;
    bool file = !n.empty() && ((vfs_stat(n, e) && !e.dir) || (n.find('.') == std::string::npos && vfs_stat(n + ".wav", e) && !e.dir));
    if (!file && !n.empty()) {
        static u32 type = gstrdup("WAVE");
        u32 sz = 0;
        if (u32 p = res16(w16_hinst(), type, name, &sz)) return M("PlaySoundA", p, 0, (fl & 0x1b) | 4);
    }
    return M("sndPlaySoundA", name, fl);
}
}  // namespace
MM16(2, sndPlaySound, "Sw") {
    u32 l = lin16(a[0]), fl = a[1] & 0x1f;
    if (!l) return u16(M("sndPlaySoundA", 0, fl));
    return u16(fl & 4 ? play_mem(a[0], fl) : play_name(l, fl));
}
MM16(3, PlaySound, "Swl") {
    u32 fl = a[2], l = lin16(a[0]);
    if (!a[0] || (fl & 0x40)) return u16(M("PlaySoundA", 0, 0, fl));
    if ((fl & 0x40004) == 0x40004) return u16(play_res(a[1], l ? l : a[0] & 0xffff, fl));
    if (!l) return u16(M("PlaySoundA", a[0] & 0xffff, 0, fl));
    if (fl & 4) return u16(play_mem(a[0], fl));
    return u16(M("PlaySoundA", l, 0, fl));
}

// ---------------- mixer ----------------
MM16(801, mixerGetDevCaps, "wpw") { return caps("mixerGetDevCapsA", a, {{40, 8}}); }
MM16(802, mixerOpen, "pwlll") {
    Buf o(4);
    u32 fl = a[4], cb = 0;
    if (((fl >> 16) & 7) == CB_WINDOW) cb = H(a[2]); else fl &= ~0x70000u;
    u32 r = M("mixerOpen", o.p, dev(a[1]), cb, a[3], fl);
    if (!r && a[0]) w16(a[0], h16(r32(o)));
    return u16(r);
}
MM16(803, mixerClose, "w") { u32 v = H(a[0]), r = M("mixerClose", v); if (!r) h16_drop(v); return u16(r); }
MM16(806, mixerGetID, "wpl") {
    Buf b(4);
    u32 r = M("mixerGetID", dev(a[0]), b.p, a[2]);
    if (!r && a[1]) w16(a[1], r32(b));
    return u16(r);
}
MM16(805, mixerGetLineInfo, "wpl") {
    u32 p = a[1];
    if (!p || r32(p) < 166) return E_PARAM;
    Buf b(168);
    memcpy(MEM + b.p, MEM + p, 134); memcpy(MEM + b.p + 136, MEM + p + 134, 32); w32(b, 168);
    u32 r = M("mixerGetLineInfoA", dev(a[0]), b.p, a[2]);
    if (!r) { memcpy(MEM + p + 4, MEM + b.p + 4, 130); memcpy(MEM + p + 134, MEM + b.p + 136, 32); }
    return u16(r);
}
static u32 mixer_ptr(const char* fn, const A16& a) {
    if (!a[1]) return E_PARAM;
    Buf b(24);
    memcpy(MEM + b.p, MEM + a[1], 24); w32(b + 20, lin16(r32(a[1] + 20)));
    u32 r = M(fn, dev(a[0]), b.p, a[2]);
    if (!r) memcpy(MEM + a[1], MEM + b.p, 20);
    return u16(r);
}
MM16(807, mixerGetLineControls, "wpl") { return mixer_ptr("mixerGetLineControlsA", a); }
MM16(808, mixerGetControlDetails, "wpl") { return mixer_ptr("mixerGetControlDetailsA", a); }
MM16(809, mixerSetControlDetails, "wpl") { return mixer_ptr("mixerSetControlDetails", a); }

// ---------------- misc ----------------
MM16(5, mmsystemGetVersion, "") { return u16(M("mmsystemGetVersion")); }
MM16(1, WEP, "wwwp") { return 1; }
MM16(4, DllEntryPoint, "lwwwlw") { return 1; }
MM16(8, WMMMidiRunOnce, "") { return 0; }
MM16(30, OutputDebugStr, "p") { if (a[0]) call("kernel32.dll", "OutputDebugStringA", a[0]); return 0; }
MM16(31, DriverCallback, "lwwwlll") {
    u32 t = a[1] & 7;
    if (!a[0] || !t) return 0;
    deliver(t, a[0], a[2], a[3], a[4], a[5], a[6], cur->id);
    return 1;
}
MM16(32, StackEnter, "") { a.c->eflags |= 1; return 0; }
MM16(33, StackLeave, "") { a.c->eflags |= 1; return 0; }
MM16(1150, mmShowMMCPLPropertySheet, "wppp") { return 0; }

// ---------------- background tasks ----------------
namespace {
struct MTask { u16 id; Thread* t = nullptr; int sig = 0; bool done = false; };
std::map<u16, std::shared_ptr<MTask>> tasks;
std::shared_ptr<MTask> task_cur() {
    for (auto& [id, t] : tasks) if (t->t == cur && !t->done) return t;
    return nullptr;
}
std::shared_ptr<MTask> task_new(u32 proc, u32 inst) {
    auto t = std::make_shared<MTask>();
    t->id = gmem_alloc(64);
    if (!t->id) return nullptr;
    tasks[t->id] = t;
    t->t = thread_new([t, proc, inst] { t->t = cur; cb16(proc, "l", inst); t->done = true; });
    return t;
}
std::shared_ptr<MTask> task_get(u32 id) { auto it = tasks.find(u16(id)); return it == tasks.end() ? nullptr : it->second; }
int main_sig;
void task_block(u32 id) {
    auto t = task_get(id);
    if (!t) t = task_cur();
    if (t) { sched_wait([t] { return t->sig > 0; }, 0xffffffff); t->sig--; }
    else { sched_wait([] { return main_sig > 0; }, 0xffffffff); main_sig--; }
}
u32 task_signal(u32 id) {
    if (auto t = task_get(id)) { t->sig++; return 1; }
    if (u16(id) == w16_task()) { main_sig++; return 1; }
    return 0;
}
}  // namespace
MM16(900, mmTaskCreate, "Spl") {
    auto t = lin16(a[0]) ? task_new(a[0], a[2]) : nullptr;
    if (!t) return 1;
    if (a[1]) w16(a[1], t->id);
    sched_yield();
    return 0;
}
MM16(902, mmTaskBlock, "w") { task_block(a[0]); return 0; }
MM16(903, mmTaskSignal, "w") { return task_signal(a[0]); }
MM16(904, mmGetCurrentTask, "") { auto t = task_cur(); return t ? t->id : w16_task(); }
MM16(905, mmTaskYield, "") { sched_yield(); return 0; }
MM16(1120, mmThreadCreate, "Spll") {
    auto t = lin16(a[0]) ? task_new(a[0], a[2]) : nullptr;
    if (!t) return 1;
    if (a[1]) w16(a[1], t->id);
    sched_yield();
    return 0;
}
MM16(1121, mmThreadSignal, "w") { return task_signal(a[0]); }
MM16(1122, mmThreadBlock, "w") { task_block(a[0]); return 0; }
MM16(1123, mmThreadIsCurrent, "w") { auto t = task_cur(); return t && t->id == a[0]; }
MM16(1124, mmThreadIsValid, "w") { auto t = task_get(a[0]); return t && !t->done; }
MM16(1125, mmThreadGetTask, "w") { return task_get(a[0]) ? a[0] : 0; }
