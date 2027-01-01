// winmm midiOut / midiStream, MIDI file parsing and the MCI sequencer backend.
#include "audio.h"

using namespace aud;

// ---------------- song parsing ----------------
namespace aud {

double tick_us(u32 div, u32 tempo) {
    if (div & 0x8000) {
        int fps = -s8(div >> 8);
        double f = fps == 29 ? 29.97 : fps > 0 ? fps : 30;
        return 1e6 / (f * std::max<u32>(1, div & 0xff));
    }
    return double(tempo) / std::max<u32>(1, div & 0x7fff);
}
u32 Song::tempo_at(double us) const {
    u32 t = 500000;
    for (auto& e : ev) { if (e.us > us) break; if (e.tempo) t = e.tempo; }
    return t;
}
double Song::tick_at(double us) const {
    double u0 = 0, k0 = 0; u32 t = 500000;
    for (auto& e : ev) { if (e.us > us) break; if (e.tempo) { u0 = e.us; k0 = e.tick; t = e.tempo; } }
    return k0 + (us - u0) / tick_us(div, t);
}
double Song::us_at(double tick) const {
    double u0 = 0, k0 = 0; u32 t = 500000;
    for (auto& e : ev) { if (e.tick > tick) break; if (e.tempo) { u0 = e.us; k0 = e.tick; t = e.tempo; } }
    return u0 + (tick - k0) * tick_us(div, t);
}

static u32 be32(const u8* p) { return u32(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static u32 be16(const u8* p) { return p[0] << 8 | p[1]; }

static void finish_song(Song& s) {
    std::stable_sort(s.ev.begin(), s.ev.end(), [](auto& a, auto& b) { return a.tick < b.tick; });
    double us = 0; u32 tick = 0, tempo = 500000;
    for (auto& e : s.ev) {
        us += (e.tick - tick) * tick_us(s.div, tempo); tick = e.tick; e.us = us;
        if (e.tempo) tempo = e.tempo;
    }
    s.end_tick = std::max(s.end_tick, tick);
    s.len = us + (s.end_tick - tick) * tick_us(s.div, tempo);
}

bool song_load(const u8* d, size_t n, Song& s) {
    s = Song();
    if (n >= 12 && ld<u32>(d) == fourcc("RIFF")) {
        u32 form = ld<u32>(d + 8);
        const u8 *fp = nullptr, *dp = nullptr; u32 fn = 0, dn = 0;
        for (size_t o = 12; o + 8 <= n;) {
            u32 id = ld<u32>(d + o), sz = ld<u32>(d + o + 4), av = (u32)std::min<size_t>(sz, n - o - 8);
            if (id == fourcc("fmt ")) { fp = d + o + 8; fn = av; }
            if (id == fourcc("data")) { dp = d + o + 8; dn = av; break; }
            o += 8 + (size_t)sz + (sz & 1);
        }
        if (!dp) return false;
        if (form == fourcc("RMID")) { d = dp; n = dn; }
        else if (form == fourcc("MIDS") && fn >= 12) {
            s.div = ld<u32>(fp);
            bool compact = ld<u32>(fp + 8) & 1;
            u32 blocks = dn >= 4 ? ld<u32>(dp) : 0, o = 4, tick = 0;
            for (u32 b = 0; b < blocks && o + 8 <= dn; b++) {
                u32 sz = std::min(ld<u32>(dp + o + 4), dn - o - 8);
                const u8* p = dp + o + 8;
                u32 es = compact ? 8 : 12;
                for (u32 i = 0; i + es <= sz;) {
                    tick += ld<u32>(p + i);
                    u32 e = ld<u32>(p + i + es - 4), ty = (e >> 24) & 0xBF, v = e & 0xFFFFFF;
                    i += es;
                    if (e & 0x80000000) { i += (v + 3) & ~3u; continue; }
                    if (ty == 0) s.ev.push_back({0, tick, v, 0});
                    else if (ty == 1 && v) s.ev.push_back({0, tick, 0, v});
                }
                o += 8 + sz;
            }
            s.end_tick = tick;
            finish_song(s);
            return true;
        } else return false;
    }
    if (n < 14 || memcmp(d, "MThd", 4)) return false;
    u32 hl = be32(d + 4), fmt = be16(d + 8), nt = be16(d + 10);
    s.div = be16(d + 12);
    if (!s.div || hl > n - 8) return false;
    s.tracks = 0;
    u32 base = 0;
    for (size_t o = 8 + hl; o + 8 <= n && s.tracks < nt;) {
        u32 sz = (u32)std::min<size_t>(be32(d + o + 4), n - o - 8);
        const u8* p = d + o + 8;
        bool trk = !memcmp(d + o, "MTrk", 4);
        o += 8 + (size_t)sz;
        if (!trk) continue;
        s.tracks++;
        u32 i = 0, tick = fmt == 2 ? base : 0;
        u8 run = 0;
        auto vlq = [&] { u32 v = 0; for (int k = 0; k < 4 && i < sz; k++) { u8 c = p[i++]; v = v << 7 | (c & 127); if (!(c & 128)) break; } return v; };
        while (i < sz) {
            tick += vlq();
            if (i >= sz) break;
            u8 st = p[i];
            if (st & 0x80) i++; else if (run) st = run; else break;
            if (st == 0xFF) {
                if (i >= sz) break;
                u8 ty = p[i++]; u32 l = vlq();
                if (l > sz - i) break;
                if (ty == 0x51 && l >= 3) { u32 t = p[i] << 16 | p[i + 1] << 8 | p[i + 2]; if (t) s.ev.push_back({0, tick, 0, t}); }
                if (ty == 0x2F) break;
                i += l;
            } else if (st == 0xF0 || st == 0xF7) {
                u32 l = vlq(); if (l > sz - i) break; i += l;
            } else if (st > 0xF0) break;
            else {
                run = st;
                u32 l = (st & 0xE0) == 0xC0 ? 1 : 2;
                if (l > sz - i) break;
                s.ev.push_back({0, tick, u32(st | (p[i] & 127) << 8 | (l == 2 ? (p[i + 1] & 127) << 16 : 0)), 0});
                i += l;
            }
        }
        base = tick;
        s.end_tick = std::max(s.end_tick, tick);
    }
    finish_song(s);
    return s.tracks > 0;
}

// ---------------- sequencer ----------------
static u32 midi_vol = 0xFFFFFFFF;

namespace {
struct Seq : Media {
    Song s;
    Synth* syn = synth_new();
    size_t next = 0;
    double at = 0, rate = 1;  // song microseconds at wall time t0
    u64 t0 = 0;
    bool on = false;
    ~Seq() override { synth_free(syn); }
    double now() const { return on ? std::min(s.len, at + (now_us() - t0) * rate) : at; }
    double length() override { return s.len / 1e6; }
    double pos() override { return now() / 1e6; }
    void play() override {
        if (on) return;
        on = true; t0 = now_us(); tick();
    }
    void pause() override { if (!on) return; at = now(); on = false; rewind_to(at); }
    void rewind_to(double us) {
        synth_reset(syn);
        at = us; t0 = now_us();
        for (next = 0; next < s.ev.size() && s.ev[next].us < us; next++) {
            u32 m = s.ev[next].msg;
            if (m && (m & 0xE0) != 0x80) synth_msg(syn, m);
        }
    }
    void seek(double t) override { rewind_to(std::clamp(t * 1e6, 0.0, s.len)); }
    void gain(float l, float r) override { synth_gain(syn, l, r); }
    void speed(double r) override { at = now(); t0 = now_us(); rate = std::clamp(r, 0.1, 8.0); }
    void tick() override {
        if (!on) return;
        double lim = now() + 30000 * rate;
        for (; next < s.ev.size() && s.ev[next].us <= lim; next++) {
            auto& e = s.ev[next];
            if (e.msg) synth_msg(syn, e.msg, t0 + u64(std::max(0.0, (e.us - at) / rate)));
        }
    }
};
}  // namespace

MediaP media_midi(const std::string& path, const Song** song) {
    std::vector<u8> d;
    if (!vfs_load(path, d)) return nullptr;
    auto q = std::make_shared<Seq>();
    if (!song_load(d.data(), d.size(), q->s)) return nullptr;
    if (song) *song = &q->s;
    return q;
}

}  // namespace aud

// ---------------- midiOut / midiStream ----------------
namespace {

enum : u32 { E_UNPREP = 64, E_PLAYING = 65, E_NODEV = 68, E_BADMODE = 70 };
enum : u32 { DONE = 1, PREPARED = 2, INQUEUE = 4, ISSTRM = 8 };
enum : u32 { MOM_OPEN = 0x3C7, MOM_CLOSE = 0x3C8, MOM_DONE = 0x3C9, MOM_POSCB = 0x3CA };

struct Buf { u32 hdr; std::vector<u8> d; u32 off = 0; };
struct Out {
    u32 h;
    Cb cb;
    Synth* syn = synth_new();
    bool stream = false, running = false, closed = false;
    u32 div = 24, tempo = 500000;
    std::deque<Buf> q;
    double wait = -1;   // ticks until the next event; <0 = not yet read
    double ticks = 0, us = 0;
    u64 last = 0;
    ~Out() { synth_free(syn); }
};
auto& outs = *new std::map<u32, std::shared_ptr<Out>>;
u32 next_h = 0x5C00;

std::shared_ptr<Out> get(u32 h) { auto it = outs.find(h); return it == outs.end() ? nullptr : it->second; }
bool valid_dev(u32 d) { return d == 0 || d == 0xFFFFFFFF || d == 0xFFFF; }

void done(Out& o, u32 hdr, bool now) {
    w32(hdr + 16, (r32(hdr + 16) & ~INQUEUE) | DONE);
    o.cb.send(MOM_DONE, hdr, now);
}

void advance(Out& o, u64 t) {
    if (!o.stream || !o.running) { o.last = t; return; }
    double avail = t > o.last ? double(t - o.last) : 0;
    double wall = double(o.last);
    o.last = t;
    for (;;) {
        if (o.q.empty()) return;
        Buf& b = o.q.front();
        if (b.off + 12 > b.d.size()) {
            u32 hdr = b.hdr; o.q.pop_front(); o.wait = -1;
            done(o, hdr, false);
            continue;
        }
        if (o.wait < 0) o.wait = ld<u32>(&b.d[b.off]);
        double per = tick_us(o.div, o.tempo);
        double need = o.wait * per;
        if (need > avail) {
            double k = avail / per;
            o.wait -= k; o.ticks += k; o.us += avail;
            return;
        }
        avail -= need; wall += need; o.ticks += o.wait; o.us += need; o.wait = -1;
        u32 e = ld<u32>(&b.d[b.off + 8]), ty = (e >> 24) & 0xBF, v = e & 0xFFFFFF, at = b.off;
        b.off += 12;
        if (e & 0x80000000) {
            u32 l = std::min<u32>(v, u32(b.d.size()) - b.off);
            if (ty == 0x80) synth_sysex(o.syn, b.d.data() + b.off, l);
            b.off += (v + 3) & ~3u;
        } else if (ty == 0) synth_msg(o.syn, v, u64(wall));
        else if (ty == 1 && v) o.tempo = v;
        if (e & 0x40000000) {
            w32(b.hdr + 28, at);
            Cb c = o.cb; u32 hdr = b.hdr;
            defer([c, hdr, at] { w32(hdr + 28, at); c.send(MOM_POSCB, hdr); });
        }
    }
}
void flush(Out& o) {
    while (!o.q.empty()) { u32 hdr = o.q.front().hdr; o.q.pop_front(); done(o, hdr, true); }
    o.wait = -1;
}

u32 open_out(u32 out, u32 dev, u32 cb, u32 inst, u32 fl, bool stream) {
    if (!valid_dev(dev)) return stream ? u32(E_NODEV) : u32(MM_BADDEVICEID);
    if (!gok(out)) return MM_INVALPARAM;
    auto o = std::make_shared<Out>();
    o->h = next_h += 4; o->stream = stream; o->last = now_us();
    o->cb.set(fl, cb, inst, o->h);
    outs[o->h] = o;
    w32(out, o->h);
    o->cb.send(MOM_OPEN, 0);
    return 0;
}
u32 close_out(u32 h) {
    auto o = get(h);
    if (!o) return MM_INVALHANDLE;
    flush_deferred();
    if (o->closed) return MM_INVALHANDLE;
    if (!o->q.empty()) return E_PLAYING;
    o->closed = true;
    outs.erase(h);
    o->cb.send(MOM_CLOSE, 0);
    return 0;
}
u32 err_text(u32 e, u32 p, u32 n) {
    if (!gok(p)) return MM_INVALPARAM;
    gstrcpy(p, e == 0 ? "No error" : e == E_UNPREP ? "MIDI header not prepared" : e == E_PLAYING ? "Cannot perform this operation while media data is still playing"
             : e == E_NODEV ? "No MIDI port was found" : "MIDI error", n);
    return 0;
}
}  // namespace

void aud::midi_tick(u64 t) {
    for (auto& [h, o] : outs) if (o->stream) advance(*o, t);
    media_tick();
}

#define W(n, c) API("winmm.dll", n, c)
#define OUT(o) auto o = get(a[0]); if (!o) return MM_INVALHANDLE;
#define STRM(o) OUT(o) if (!o->stream) return E_BADMODE;

W(midiOutGetNumDevs, 0) { return 1; }
W(midiOutGetDevCapsA, 3) {
    if (!valid_dev(a[0]) && !get(a[0])) return MM_BADDEVICEID;
    if (!gok(a[1])) return MM_INVALPARAM;
    bool map = a[0] == 0xFFFFFFFF || a[0] == 0xFFFF;
    u8 c[52] = {};
    auto p16 = [&](int o, u16 v) { memcpy(c + o, &v, 2); };
    auto p32 = [&](int o, u32 v) { memcpy(c + o, &v, 4); };
    p16(0, 1); p16(2, map ? 1 : 27); p32(4, 0x400);
    strcpy((char*)c + 8, map ? "Microsoft MIDI Mapper" : "W98 MIDI Synth");
    p16(40, map ? 5 : 6); p16(42, 64); p16(44, 64); p16(46, 0xFFFF); p32(48, 1 | 2 | 8);
    memcpy(MEM + a[1], c, std::min<u32>(a[2], 52));
    return 0;
}
W(midiOutOpen, 5) { return open_out(a[0], a[1], a[2], a[3], a[4], false); }
W(midiOutClose, 1) { return close_out(a[0]); }
W(midiOutShortMsg, 2) { OUT(o) synth_msg(o->syn, a[1]); return 0; }
W(midiOutPrepareHeader, 3) {
    OUT(o)
    if (!gok(a[1]) || a[2] < 28) return MM_INVALPARAM;
    w32(a[1] + 16, r32(a[1] + 16) | PREPARED);
    return 0;
}
W(midiOutUnprepareHeader, 3) {
    OUT(o)
    if (!gok(a[1]) || a[2] < 28) return MM_INVALPARAM;
    u32 fl = r32(a[1] + 16);
    if (fl & INQUEUE) return E_PLAYING;
    w32(a[1] + 16, fl & ~PREPARED);
    return 0;
}
W(midiOutLongMsg, 3) {
    OUT(o)
    u32 h = a[1];
    if (!gok(h) || a[2] < 28) return MM_INVALPARAM;
    u32 fl = r32(h + 16);
    if (!(fl & PREPARED)) return E_UNPREP;
    if (fl & INQUEUE) return E_PLAYING;
    if (gok(r32(h))) synth_sysex(o->syn, MEM + r32(h), r32(h + 4));
    done(*o, h, true);
    return 0;
}
W(midiOutReset, 1) {
    OUT(o)
    flush_deferred();
    o->running = false; o->ticks = o->us = 0;
    synth_reset(o->syn);
    flush(*o);
    return 0;
}
W(midiOutGetVolume, 2) {
    if (!valid_dev(a[0]) && !get(a[0])) return MM_INVALHANDLE;
    if (!gok(a[1])) return MM_INVALPARAM;
    w32(a[1], midi_vol);
    return 0;
}
W(midiOutSetVolume, 2) {
    if (!valid_dev(a[0]) && !get(a[0])) return MM_INVALHANDLE;
    midi_vol = a[1];
    bus_gain(BUS_MIDI, mm_gain(midi_vol), mm_gain(midi_vol >> 16));
    return 0;
}
W(midiOutGetID, 2) { OUT(o) if (!gok(a[1])) return MM_INVALPARAM; w32(a[1], 0); return 0; }
W(midiOutGetErrorTextA, 3) { return err_text(a[0], a[1], a[2]); }
W(midiOutCachePatches, 4) { OUT(o) return MM_NOTSUPPORTED; }
W(midiOutCacheDrumPatches, 4) { OUT(o) return MM_NOTSUPPORTED; }
W(midiOutMessage, 4) { return MM_NOTSUPPORTED; }
W(midiConnect, 3) { return MM_INVALHANDLE; }
W(midiDisconnect, 3) { return MM_INVALHANDLE; }

W(midiStreamOpen, 6) {
    if (a[2] != 1 || !gok(a[1])) return MM_INVALPARAM;
    u32 r = open_out(a[0], r32(a[1]), a[3], a[4], a[5], true);
    if (!r) w32(a[1], 0);
    return r;
}
W(midiStreamClose, 1) {
    STRM(o)
    o->running = false;
    flush(*o);
    return close_out(a[0]);
}
W(midiStreamOut, 3) {
    STRM(o)
    u32 h = a[1];
    if (!gok(h) || a[2] < 32) return MM_INVALPARAM;
    u32 fl = r32(h + 16), n = r32(h + 8), d = r32(h);
    if (!(fl & PREPARED)) return E_UNPREP;
    if (fl & INQUEUE) return E_PLAYING;
    if (n > r32(h + 4) || (n && !gok(d))) return MM_INVALPARAM;
    advance(*o, now_us());
    w32(h + 16, (fl & ~DONE) | INQUEUE | ISSTRM);
    w32(h + 28, 0);
    o->q.push_back({h, std::vector<u8>(MEM + d, MEM + d + n)});
    advance(*o, now_us());
    return 0;
}
W(midiStreamRestart, 1) {
    STRM(o)
    if (!o->running) { o->running = true; o->last = now_us(); advance(*o, o->last); }
    return 0;
}
W(midiStreamPause, 1) {
    STRM(o)
    advance(*o, now_us());
    o->running = false;
    synth_silence(o->syn);
    return 0;
}
W(midiStreamStop, 1) {
    STRM(o)
    flush_deferred();
    o->running = false; o->ticks = o->us = 0;
    synth_silence(o->syn);
    flush(*o);
    return 0;
}
W(midiStreamProperty, 3) {
    STRM(o)
    if (!gok(a[1]) || r32(a[1]) < 8) return MM_INVALPARAM;
    advance(*o, now_us());
    u32* p = (a[2] & 0xFF) == 1 ? &o->div : (a[2] & 0xFF) == 2 ? &o->tempo : nullptr;
    if (!p) return MM_INVALPARAM;
    if (a[2] & 0x80000000) { u32 v = r32(a[1] + 4); if (!v) return MM_INVALPARAM; *p = v; }
    else if (a[2] & 0x40000000) w32(a[1] + 4, *p);
    else return MM_INVALFLAG;
    return 0;
}
W(midiStreamPosition, 3) {
    STRM(o)
    if (!gok(a[1]) || a[2] < 8) return MM_INVALPARAM;
    advance(*o, now_us());
    switch (r32(a[1])) {
        case 0x20: w32(a[1] + 4, u32(o->ticks)); break;
        case 0x10: w32(a[1] + 4, u32(o->ticks * 4 / std::max<u32>(1, o->div & 0x7fff))); break;
        default: w32(a[1], 1); w32(a[1] + 4, u32(o->us / 1000));
    }
    return 0;
}

// No MIDI input.
W(midiInGetNumDevs, 0) { return 0; }
W(midiInGetDevCapsA, 3) { return MM_BADDEVICEID; }
W(midiInOpen, 5) { put32(a[0], 0); return MM_BADDEVICEID; }
W(midiInGetErrorTextA, 3) { return err_text(a[0], a[1], a[2]); }
W(midiInClose, 1) { return MM_INVALHANDLE; }
W(midiInAddBuffer, 3) { return MM_INVALHANDLE; }
W(midiInPrepareHeader, 3) { return MM_INVALHANDLE; }
W(midiInUnprepareHeader, 3) { return MM_INVALHANDLE; }
W(midiInReset, 1) { return MM_INVALHANDLE; }
W(midiInStart, 1) { return MM_INVALHANDLE; }
W(midiInStop, 1) { return MM_INVALHANDLE; }
W(midiInGetID, 2) { return MM_INVALHANDLE; }
W(midiInMessage, 4) { return MM_INVALHANDLE; }
