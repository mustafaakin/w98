#include "audio.h"

using namespace aud;

namespace {

enum : u32 { WAVERR_BADFORMAT = 32, WAVERR_STILLPLAYING = 33, WAVERR_UNPREPARED = 34 };
enum : u32 { DONE = 1, PREPARED = 2, BEGINLOOP = 4, ENDLOOP = 8, INQUEUE = 0x10 };
enum : u32 { WOM_OPEN = 0x3BB, WOM_CLOSE = 0x3BC, WOM_DONE = 0x3BD };
enum : u32 { CB_WINDOW = 1, CB_THREAD = 2, CB_FUNC = 3, CB_EVENT = 5 };

struct Item { u32 hdr; std::vector<u8> pcm; u32 flags, loops; u64 end; };

struct WaveOut {
    u32 h, cbtype, cb, inst;
    Fmt fmt;
    u16 tag = 1, align = 0;  // guest-side format
    VoiceP v;
    bool paused = false, closed = false;
    std::deque<Item> q;        // fed to the voice
    std::deque<Item> waiting;  // held back behind an active loop
    std::vector<std::vector<u8>> loopbuf;
    u32 loops = 0;             // remaining extra passes
    bool collecting = false, looping = false;
    ~WaveOut() { voice_free(v); }
};
std::map<u32, std::shared_ptr<WaveOut>>& outs = *new std::map<u32, std::shared_ptr<WaveOut>>;
u32 next_h = 0x5A00;
u32 volume = 0xFFFFFFFF;

std::shared_ptr<WaveOut> get(u32 h) { auto it = outs.find(h); return it == outs.end() ? nullptr : it->second; }

void deliver(u32 type, u32 cb, u32 h, u32 msg, u32 inst, u32 p1) {
    if (!cb) return;
    switch (type) {
        case CB_WINDOW: post_message(cb, msg, h, p1); break;
        case CB_THREAD: call_api("user32.dll", "PostThreadMessageA", {cb, msg, h, p1}); break;
        case CB_FUNC: guest_call(cb, {h, msg, inst, p1, 0}); break;
        case CB_EVENT: event_set(cb); break;
    }
}
void notify(WaveOut& w, u32 msg, u32 p1, bool now) {
    if (now || (w.cbtype != CB_FUNC && w.cbtype != CB_THREAD)) { deliver(w.cbtype, w.cb, w.h, msg, w.inst, p1); return; }
    defer([t = w.cbtype, cb = w.cb, h = w.h, i = w.inst, msg, p1] { deliver(t, cb, h, msg, i, p1); });
}

void feed(WaveOut& w, const std::vector<u8>& pcm, u64 t) {
    MixLock g(mix_mutex());
    w.v->append(pcm.data(), (u32)pcm.size(), t);
    if (w.paused) w.v->stop(t);
}

void pump(WaveOut& w, u64 t) {
    for (;;) {
        if (w.looping) {
            u64 ahead;
            { MixLock g(mix_mutex()); ahead = w.v->end - u64(w.v->pos(t)); }
            if (w.loops && ahead < w.fmt.rate / 2) {
                w.loops--;
                for (auto& b : w.loopbuf) feed(w, b, t);
                if (!w.q.empty()) w.q.back().end = w.v->end;
                continue;
            }
            if (w.loops) return;
            w.looping = false;
            w.loopbuf.clear();
        }
        if (w.waiting.empty()) return;
        Item it = std::move(w.waiting.front());
        w.waiting.pop_front();
        feed(w, it.pcm, t);
        it.end = w.v->end;
        if ((it.flags & BEGINLOOP) && it.loops > 1 && !w.collecting) {
            w.collecting = true; w.loops = it.loops - 1; w.loopbuf.clear();
        }
        if (w.collecting) {
            w.loopbuf.push_back(std::move(it.pcm));
            if (it.flags & ENDLOOP) {
                w.collecting = false;
                size_t total = 0;
                for (auto& b : w.loopbuf) total += b.size();
                if (total) w.looping = true; else w.loopbuf.clear();
            }
        }
        std::vector<u8>().swap(it.pcm);
        w.q.push_back(std::move(it));
    }
}

void finish(WaveOut& w, u32 hdr, bool now) {
    w32(hdr + 16, (r32(hdr + 16) & ~INQUEUE) | DONE);
    notify(w, WOM_DONE, hdr, now);
}

void poll(WaveOut& w, u64 t, bool now) {
    pump(w, t);
    u64 p;
    { MixLock g(mix_mutex()); p = u64(w.v->pos(t)); w.v->trim(t); }
    while (!w.q.empty() && w.q.front().end <= p) {
        if (w.looping && w.q.size() == 1) break;
        u32 hdr = w.q.front().hdr;
        w.q.pop_front();
        finish(w, hdr, now);
    }
}

// ---- PlaySound ----
struct Snd { Wav w; VoiceP v; u32 gen = 0; } & snd = *new Snd;

void snd_stop() { voice_free(snd.v); snd.w.pcm.clear(); snd.gen++; }
bool snd_playing() {
    if (!snd.v) return false;
    MixLock g(mix_mutex());
    return snd.v->active(now_us());
}

bool load_res(u32 mod, u32 name) {
    static u32 type = gstrdup("WAVE");
    u32 r = call_api("kernel32.dll", "FindResourceA", {mod, name, type});
    if (!r) return false;
    u32 n = call_api("kernel32.dll", "SizeofResource", {mod, r});
    u32 p = call_api("kernel32.dll", "LockResource", {call_api("kernel32.dll", "LoadResource", {mod, r})});
    return load_wav_guest(p, n, snd.w);
}
bool load_file(const std::string& n) {
    if (load_wav_file(n, snd.w)) return true;
    if (n.find('.') == std::string::npos && load_wav_file(n + ".wav", snd.w)) return true;
    return false;
}

u32 play_sound(u32 name, u32 mod, u32 fl) {
    if (!name || (fl & 0x40)) { snd_stop(); return 1; }
    if ((fl & 0x10) && snd_playing()) return 0;
    snd_stop();
    bool ok;
    if ((fl & 0x40004) == 0x40004) ok = load_res(mod, name);
    else if (fl & 4) ok = load_wav_guest(name, 0, snd.w);
    else if ((fl & 0x110000) == 0x110000) return 1;  // system sound alias: silently succeed
    else if (!gok(name)) return 0;
    else {
        std::string n = gstr(name);
        if (n.empty()) return 1;
        ok = load_file(n);
        if (!ok && (fl & 0x30000) != 0x20000) {
            ok = load_res(mod, name);
            if (!ok && ((fl & 0x10000) || n.find_first_of(".\\/:") == std::string::npos)) return 1;
        }
    }
    if (!ok) { TRACE("PlaySound: cannot load sound %08x (flags %x)", name, fl); return 0; }
    snd.v = voice_new(snd.w.fmt, BUS_WAVE);
    {
        MixLock g(mix_mutex());
        snd.v->data = snd.w.pcm.data();
        snd.v->len = u32(snd.w.pcm.size() / snd.w.fmt.align());
        snd.v->loop = (fl & 8) && (fl & 1);
        snd.v->start(0, now_us());
    }
    if (!(fl & 1)) {
        u32 gen = snd.gen;
        sched_wait([gen] { return snd.gen != gen || !snd_playing(); }, 0xFFFFFFFF);
        if (snd.gen == gen) snd_stop();
    }
    return 1;
}

}  // namespace

void aud::wave_tick(u64 t) {
    for (auto& [h, w] : outs) if (!w->q.empty() || !w->waiting.empty()) poll(*w, t, false);
}

API("winmm.dll", waveOutGetNumDevs, 0) { return 1; }

API("winmm.dll", waveOutGetDevCapsA, 3) {
    if (a[0] != 0 && a[0] != 0xFFFFFFFF && !get(a[0])) return MM_BADDEVICEID;
    if (!a[2]) return 0;
    if (!gok(a[1])) return MM_INVALPARAM;
    u8 c[52] = {};
    auto p16 = [&](int o, u16 v) { memcpy(c + o, &v, 2); };
    auto p32 = [&](int o, u32 v) { memcpy(c + o, &v, 4); };
    p16(0, 1); p16(2, 2); p32(4, 0x400);
    strcpy((char*)c + 8, a[0] == 0xFFFFFFFF ? "Microsoft Sound Mapper" : "W98 Audio");
    p32(40, 0xFFF); p16(44, 2);
    p32(48, 0x4 | 0x8 | 0x20);  // volume, LR volume, sample accurate
    memcpy(MEM + a[1], c, std::min<u32>(a[2], 52));
    return 0;
}

API("winmm.dll", waveOutOpen, 6) {
    u32 out = a[0], dev = a[1], wf = a[2], fl = a[5];
    if (dev != 0 && dev != 0xFFFFFFFF) return MM_BADDEVICEID;
    if (!gok(wf)) return MM_INVALPARAM;
    Fmt f;
    u16 tag = r16(wf), align = r16(wf + 12);
    if (parse_gfmt(wf, f)) { tag = 1; align = f.align(); }
    else if (!decode_adpcm(tag, r16(wf + 2), r32(wf + 4), align, nullptr, 0, f, nullptr)) {
        TRACE("waveOutOpen: unsupported format 0x%x", tag);
        return WAVERR_BADFORMAT;
    }
    if (fl & 1) return 0;  // WAVE_FORMAT_QUERY
    if (!gok(out)) return MM_INVALPARAM;
    auto w = std::make_shared<WaveOut>();
    w->h = next_h += 4;
    w->cbtype = (fl >> 16) & 7; w->cb = a[3]; w->inst = a[4];
    w->fmt = f; w->tag = tag; w->align = align;
    w->v = voice_new(f, BUS_WAVE);
    { MixLock g(mix_mutex()); w->v->stream = true; }
    outs[w->h] = w;
    w32(out, w->h);
    notify(*w, WOM_OPEN, 0, true);
    return 0;
}

API("winmm.dll", waveOutClose, 1) {
    auto w = get(a[0]);
    if (!w) return MM_INVALHANDLE;
    poll(*w, now_us(), false);
    flush_deferred();
    if (w->closed) return MM_INVALHANDLE;
    if (!w->q.empty() || !w->waiting.empty()) return WAVERR_STILLPLAYING;
    w->closed = true;
    outs.erase(w->h);
    notify(*w, WOM_CLOSE, 0, true);
    return 0;
}

API("winmm.dll", waveOutPrepareHeader, 3) {
    if (!get(a[0])) return MM_INVALHANDLE;
    if (!gok(a[1]) || a[2] < 32) return MM_INVALPARAM;
    w32(a[1] + 16, r32(a[1] + 16) | PREPARED);
    return 0;
}
API("winmm.dll", waveOutUnprepareHeader, 3) {
    auto w = get(a[0]);
    if (!w) return MM_INVALHANDLE;
    if (!gok(a[1]) || a[2] < 32) return MM_INVALPARAM;
    if (r32(a[1] + 16) & INQUEUE) poll(*w, now_us(), false);
    u32 fl = r32(a[1] + 16);
    if (fl & INQUEUE) return WAVERR_STILLPLAYING;
    w32(a[1] + 16, fl & ~PREPARED);
    return 0;
}

API("winmm.dll", waveOutWrite, 3) {
    auto w = get(a[0]);
    if (!w) return MM_INVALHANDLE;
    u32 hdr = a[1];
    if (!gok(hdr) || a[2] < 32) return MM_INVALPARAM;
    u32 fl = r32(hdr + 16), data = r32(hdr), n = r32(hdr + 4);
    if (!(fl & PREPARED)) return WAVERR_UNPREPARED;
    if (fl & INQUEUE) return WAVERR_STILLPLAYING;
    if (n && !gok(data)) return MM_INVALPARAM;
    Item it{hdr, {}, fl, r32(hdr + 20), 0};
    if (n) {
        if (w->tag == 1) it.pcm.assign(MEM + data, MEM + data + n);
        else decode_adpcm(w->tag, w->fmt.ch, w->fmt.rate, w->align, MEM + data, n, w->fmt, &it.pcm);
    }
    w32(hdr + 16, (fl & ~DONE) | INQUEUE);
    w->waiting.push_back(std::move(it));
    pump(*w, now_us());
    return 0;
}

API("winmm.dll", waveOutReset, 1) {
    auto w = get(a[0]);
    if (!w) return MM_INVALHANDLE;
    flush_deferred();
    std::vector<u32> hdrs;
    for (auto& i : w->q) hdrs.push_back(i.hdr);
    for (auto& i : w->waiting) hdrs.push_back(i.hdr);
    w->q.clear(); w->waiting.clear(); w->loopbuf.clear();
    w->looping = w->collecting = w->paused = false;
    w->loops = 0;
    { MixLock g(mix_mutex()); w->v->clear(now_us()); }
    for (u32 h : hdrs) finish(*w, h, true);
    return 0;
}
API("winmm.dll", waveOutBreakLoop, 1) {
    auto w = get(a[0]);
    if (!w) return MM_INVALHANDLE;
    w->loops = 0; w->collecting = false;
    pump(*w, now_us());
    return 0;
}
API("winmm.dll", waveOutPause, 1) {
    auto w = get(a[0]);
    if (!w) return MM_INVALHANDLE;
    w->paused = true;
    MixLock g(mix_mutex());
    w->v->stop(now_us());
    return 0;
}
API("winmm.dll", waveOutRestart, 1) {
    auto w = get(a[0]);
    if (!w) return MM_INVALHANDLE;
    if (w->paused) {
        w->paused = false;
        MixLock g(mix_mutex());
        if (w->v->apos < double(w->v->end)) w->v->start(w->v->apos, now_us());
    }
    return 0;
}
API("winmm.dll", waveOutGetPosition, 3) {
    auto w = get(a[0]);
    if (!w) return MM_INVALHANDLE;
    u32 p = a[1];
    if (!gok(p) || a[2] < 8) return MM_INVALPARAM;
    u64 f;
    { MixLock g(mix_mutex()); f = u64(w->v->pos(now_us())); }
    switch (r32(p)) {
        case 1: w32(p + 4, u32(f * 1000 / w->fmt.rate)); break;
        case 2: w32(p + 4, u32(f)); break;
        default: w32(p, 4); w32(p + 4, u32(f * w->fmt.align())); break;
    }
    return 0;
}
API("winmm.dll", waveOutGetVolume, 2) {
    if (a[0] != 0 && a[0] != 0xFFFFFFFF && !get(a[0])) return MM_INVALHANDLE;
    if (!gok(a[1])) return MM_INVALPARAM;
    w32(a[1], volume);
    return 0;
}
API("winmm.dll", waveOutSetVolume, 2) {
    if (a[0] != 0 && a[0] != 0xFFFFFFFF && !get(a[0])) return MM_INVALHANDLE;
    volume = a[1];
    bus_gain(BUS_WAVE, mm_gain(volume), mm_gain(volume >> 16));
    return 0;
}
API("winmm.dll", waveOutGetID, 2) {
    if (!get(a[0])) return MM_INVALHANDLE;
    if (!gok(a[1])) return MM_INVALPARAM;
    w32(a[1], 0);
    return 0;
}
API("winmm.dll", waveOutGetErrorTextA, 3) {
    if (!gok(a[1])) return MM_INVALPARAM;
    const char* s = a[0] == 0 ? "No error" : a[0] == 32 ? "Unsupported wave format" : a[0] == 33 ? "Device is still playing"
                  : a[0] == 34 ? "Wave header not prepared" : "Multimedia error";
    gstrcpy(a[1], s, a[2]);
    return 0;
}
API("winmm.dll", waveOutMessage, 4) { return MM_NOTSUPPORTED; }

API("winmm.dll", PlaySoundA, 3) { return play_sound(a[0], a[1], a[2]); }
API_AS("winmm.dll", "#2", PlaySoundA_2, 3) { return play_sound(a[0], a[1], a[2]); }
API("winmm.dll", sndPlaySoundA, 2) { return play_sound(a[0], 0, a[1] & 0x1F); }
API("winmm.dll", PlaySound, 3) { return play_sound(a[0], a[1], a[2]); }
API("winmm.dll", waveOutGetPitch, 2) { return get(a[0]) ? MM_NOTSUPPORTED : MM_INVALHANDLE; }
API("winmm.dll", waveOutSetPitch, 2) { return get(a[0]) ? MM_NOTSUPPORTED : MM_INVALHANDLE; }
API("winmm.dll", waveOutGetPlaybackRate, 2) { return get(a[0]) ? MM_NOTSUPPORTED : MM_INVALHANDLE; }
API("winmm.dll", waveOutSetPlaybackRate, 2) { return get(a[0]) ? MM_NOTSUPPORTED : MM_INVALHANDLE; }
