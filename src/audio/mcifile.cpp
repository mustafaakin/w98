// MCI compound devices: sequencer, waveaudio, avivideo and mpegvideo.
#include "audio.h"
#include <cctype>

namespace aud {

VideoHooks g_video;

namespace {
auto& watched = *new std::vector<std::weak_ptr<Media>>;
bool watching;

struct Pcm : Media {
    Wav w;
    VoiceP v;
    u32 frames;
    double rest = 0, rate = 1;
    bool on = false;
    Pcm(Wav&& x, int bus) : w(std::move(x)) {
        frames = u32(w.pcm.size() / w.fmt.align());
        v = voice_new(w.fmt, bus);
        MixLock g(mix_mutex());
        v->data = w.pcm.data(); v->len = frames;
    }
    ~Pcm() override { voice_free(v); }
    double length() override { return double(frames) / w.fmt.rate; }
    double pos() override {
        if (!on) return rest / w.fmt.rate;
        MixLock g(mix_mutex());
        return v->pos(now_us()) / w.fmt.rate;
    }
    void play() override {
        if (on) return;
        on = true;
        MixLock g(mix_mutex());
        v->rate = w.fmt.rate * rate;
        v->start(rest, now_us());
    }
    void pause() override {
        if (!on) return;
        on = false;
        MixLock g(mix_mutex());
        v->stop(now_us()); rest = v->apos;
    }
    void seek(double t) override {
        rest = std::clamp(t * w.fmt.rate, 0.0, double(frames));
        MixLock g(mix_mutex());
        if (on) v->start(rest, now_us()); else v->mixing = false;
    }
    void gain(float l, float r) override { MixLock g(mix_mutex()); v->gl = l; v->gr = r; }
    void speed(double r) override {
        rate = std::clamp(r, 0.1, 8.0);
        MixLock g(mix_mutex());
        v->set_rate(w.fmt.rate * rate, now_us());
    }
    Fmt audio_fmt() override { return w.fmt; }
};
}  // namespace

MediaP media_pcm(Wav&& w, int bus) { return std::make_shared<Pcm>(std::move(w), bus); }
MediaP media_wave(const std::string& path) {
    Wav w;
    return load_wav_file(path, w) ? media_pcm(std::move(w)) : nullptr;
}
void media_watch(const MediaP& m) {
    watched.push_back(m);
    if (watching) return;
    watching = true;
    thread_create_host([] {
        for (;;) {
            sched_wait([] { return !watched.empty(); }, 0xFFFFFFFF);
            auto list = watched;
            for (auto& w : list) if (auto m = w.lock()) m->tick();
            std::erase_if(watched, [](auto& w) { return w.expired(); });
            sched_sleep(5);
        }
    });
}

namespace {
enum : u32 {
    E_DEVID = 257, E_KEYWORD = 259, E_COMMAND = 261, E_DEVNAME = 263, E_BADINT = 270, E_MISSING = 273, E_UNSUPPORTED = 274,
    E_NOFILE = 275, E_EXT = 281, E_RANGE = 282, E_BADFMT = 293, E_BADFILE = 296, E_NULLPARM = 297, E_NEEDFILE = 304,
};
enum : u32 { NOTIFY = 1, WAIT = 2, FROM = 4, TO = 8, TRACK = 0x10 };
enum : u32 { M_STOP = 525, M_PLAY = 526, M_PAUSE = 529 };
enum Kind { K_NONE, K_SEQ, K_WAVE, K_AVI, K_MPEG };

struct Dev {
    u32 id = 0;
    Kind kind = K_NONE;
    std::string name, file;
    MediaP m;
    const Song* song = nullptr;
    u32 fmt = 0, mode = M_STOP;
    double from = 0, to = 0, scale = 1;
    bool repeat = false, full = false, pending = false, closed = false;
    u32 ncb = 0, gen = 0;
    float vol[2] = {1, 1};
    bool aud[2] = {true, true}, vid = true;
    u32 speed = 1000, brk = 0;
    u32 hwnd = 0, own = 0, parent = 0, style = 0;
    bool has_dst = false;
    Rect dst;
    bool video() const { return kind == K_AVI || kind == K_MPEG; }
};
using DevP = std::shared_ptr<Dev>;
auto& devs = *new std::map<u32, DevP>;
u32 next_id = MCI_FILE_BASE;

u32 type_id(Kind k) { return k == K_SEQ ? 523 : k == K_WAVE ? 522 : 520; }
const char* type_name(Kind k) { return k == K_SEQ ? "sequencer" : k == K_WAVE ? "waveaudio" : k == K_AVI ? "avivideo" : "mpegvideo"; }
const char* product(Kind k) {
    return k == K_SEQ ? "MIDI Sequencer" : k == K_WAVE ? "Sound" : k == K_AVI ? "Video for Windows" : "ActiveMovie";
}
Kind kind_of(const std::string& n) {
    if (n == "sequencer" || n == "mciseq.drv" || n == "midi") return K_SEQ;
    if (n == "waveaudio" || n == "mciwave.drv") return K_WAVE;
    if (n == "avivideo" || n == "mciavi.drv" || n == "digitalvideo" || n == "animation") return K_AVI;
    if (n == "mpegvideo" || n == "mpegvideo2" || n == "mciqtz.drv" || n == "activemovie") return K_MPEG;
    return K_NONE;
}
Kind kind_of_file(const std::string& f) {
    auto d = f.rfind('.');
    if (d == std::string::npos) return K_NONE;
    std::string e = lc(f.substr(d + 1));
    if (e == "mid" || e == "midi" || e == "rmi") return K_SEQ;
    if (e == "wav") return K_WAVE;
    if (e == "avi") return K_AVI;
    if (e == "mpg" || e == "mpeg" || e == "mpe" || e == "m1v" || e == "mpv" || e == "mov" || e == "qt" || e == "mpa" || e == "mp2" || e == "mp3") return K_MPEG;
    return K_NONE;
}
DevP get(u32 id) { auto it = devs.find(id); return it == devs.end() ? nullptr : it->second; }

void notify(Dev& d, u32 st) { if (d.pending) { d.pending = false; post_message(d.ncb, 0x3B9, st, d.id); } }
void apply_gain(Dev& d) { if (d.m) d.m->gain(d.aud[0] ? d.vol[0] : 0, d.aud[1] ? d.vol[1] : 0); }
void apply_target(Dev& d) {
    if (d.m && d.video()) d.m->target(d.hwnd, d.has_dst ? &d.dst : nullptr, d.full || !d.hwnd);
}

u32 load(Dev& d, const std::string& f) {
    VFile* h = vfs_open(f);
    if (!h) return E_NOFILE;
    vfs_close(h);
    if (d.m) { d.m->pause(); d.m.reset(); d.song = nullptr; }
    switch (d.kind) {
        case K_SEQ: d.m = media_midi(f, &d.song); break;
        case K_WAVE: d.m = media_wave(f); break;
        default:
            if (g_video.open) d.m = g_video.open(f);
            if (!d.m) d.m = media_wave(f);
            if (!d.m) d.m = media_midi(f, nullptr);
    }
    if (!d.m) { logf("mci: cannot play '%s'", f.c_str()); return E_BADFILE; }
    d.file = f; d.mode = M_STOP;
    media_watch(d.m);
    apply_gain(d);
    apply_target(d);
    return 0;
}

u32 open_dev(Kind k, const std::string& file, const std::string& alias, u32 style, u32 parent, u32& id) {
    if (k == K_NONE) return E_DEVNAME;
    if (!alias.empty() && mcif_find(alias)) return 289;  // duplicate alias
    auto d = std::make_shared<Dev>();
    d->kind = k; d->style = style; d->parent = parent;
    d->fmt = k == K_AVI ? 3 : 0;
    d->name = !alias.empty() ? alias : !file.empty() ? lc(file) : type_name(k);
    if (!file.empty()) if (u32 r = load(*d, file)) return r;
    if (d->video() && d->m && d->m->has_video() && g_video.make_window) {
        d->own = d->hwnd = g_video.make_window(parent, style, d->m->width(), d->m->height(), file);
        apply_target(*d);
    }
    d->id = id = next_id++;
    devs[id] = d;
    return 0;
}

// ---- time ----
double fps_of(Dev& d) { double f = d.m ? d.m->fps() : 0; return f > 0 ? f : 25; }
u32 to_units(Dev& d, double t) {
    switch (d.fmt) {
        case 3: return u32(t * fps_of(d) + 0.5);
        case 8: return u32(t * d.m->audio_fmt().avg());
        case 9: return u32(t * d.m->audio_fmt().rate + 0.5);
        case 0x4001: return d.song ? u32(d.song->tick_at(t * 1e6) * 4 / std::max<u32>(1, d.song->div & 0x7fff) + 0.5) : 0;
        case 4: case 5: case 6: case 7: {
            u32 f = d.fmt == 4 ? 24 : d.fmt == 5 ? 25 : 30, n = u32(t * f + 0.5), s = n / f;
            return (s / 3600) | (s / 60 % 60) << 8 | (s % 60) << 16 | (n % f) << 24;
        }
        case 1: { u32 s = u32(t); return (s / 3600) | (s / 60 % 60) << 8 | (s % 60) << 16; }
    }
    return u32(t * 1000 + 0.5);
}
double from_units(Dev& d, u32 v) {
    switch (d.fmt) {
        case 3: return v / fps_of(d);
        case 8: return double(v) / std::max<u32>(1, d.m->audio_fmt().avg());
        case 9: return double(v) / d.m->audio_fmt().rate;
        case 0x4001: return d.song ? d.song->us_at(v / 4.0 * (d.song->div & 0x7fff)) / 1e6 : 0;
        case 4: case 5: case 6: case 7: {
            double f = d.fmt == 4 ? 24 : d.fmt == 5 ? 25 : 30;
            return (v & 255) * 3600 + ((v >> 8) & 255) * 60 + ((v >> 16) & 255) + (v >> 24) / f;
        }
        case 1: return (v & 255) * 3600 + ((v >> 8) & 255) * 60 + ((v >> 16) & 255);
    }
    return v / 1000.0;
}
bool fmt_ok(Dev& d, u32 f) {
    if (f == 0) return true;
    switch (d.kind) {
        case K_SEQ: return f == 0x4001 || (f >= 4 && f <= 7);
        case K_WAVE: return f == 8 || f == 9;
        default: return f == 3 || f == 1 || (f >= 4 && f <= 7);
    }
}

void halt(Dev& d) {
    if (d.m) d.m->pause();
    d.mode = M_STOP; d.gen++;
    notify(d, 4);
}
void poll(Dev& d) {
    if (d.mode != M_PLAY || !d.m) return;
    if (d.m->pos() + 1e-4 < d.to) return;
    if (d.repeat) { d.m->seek(d.from); d.m->play(); return; }
    d.m->pause();
    if (d.to < d.m->length()) d.m->seek(d.to);
    d.mode = M_STOP;
    if (d.full) { d.full = false; apply_target(d); d.m->show(false); }
    notify(d, 1);
}
void close_dev(DevP d) {
    halt(*d);
    d->closed = true;
    d->m.reset();
    devs.erase(d->id);
    if (d->own && g_video.kill_window) g_video.kill_window(d->own);
}

struct Cmd {
    u32 fl = 0, cb = 0, a = 0, b = 0, c = 0, ret = 0;
    Rect rc;
    std::string str;
    bool full = false;
};

u32 do_play(DevP d, Cmd& c) {
    if (!d->m) return E_NEEDFILE;
    double len = d->m->length();
    double from = (c.fl & FROM) ? from_units(*d, c.a) : d->m->pos();
    double to = (c.fl & TO) ? from_units(*d, c.b) : len;
    double slack = std::max(0.1, 1.5 / fps_of(*d));
    if (from > len + slack || to > len + slack || to < from) return E_RANGE;
    from = std::min(from, len); to = std::min(to, len);
    notify(*d, 2);
    d->gen++;
    if (c.fl & FROM) d->m->seek(from);
    d->from = (c.fl & FROM) ? from : 0; d->to = to;
    d->repeat = d->video() && (c.fl & 0x10000);
    d->full = d->video() && (c.full || (d->kind == K_AVI && (c.fl & 0x02000000)));
    if (d->video() && (c.fl & 0x01000000)) d->full = false;
    if (c.fl & NOTIFY) { d->pending = true; d->ncb = c.cb; }
    if (from >= to) { d->m->pause(); d->mode = M_STOP; notify(*d, 1); return 0; }
    apply_target(*d);
    if (d->video()) {
        if (d->own && d->hwnd == d->own && !d->full && g_video.window_cmd) g_video.window_cmd(d->own, 8, nullptr);
        d->m->show(d->vid);
    }
    d->mode = M_PLAY;
    d->m->play();
    if (c.fl & WAIT) {
        u32 gen = d->gen;
        sched_wait([d, gen] { poll(*d); return d->gen != gen || d->mode != M_PLAY || (d->brk && g_keys[d->brk & 255]); }, 0xFFFFFFFF);
        if (d->gen == gen && d->mode == M_PLAY) halt(*d);
    }
    return 0;
}

u32 do_status(Dev& d, Cmd& c) {
    if (!(c.fl & 0x100)) return E_MISSING;
    if ((c.fl & TRACK) && c.b != 1) return E_RANGE;
    switch (c.a) {
        case 4: c.ret = d.mode; return 0;
        case 5: c.ret = d.m != nullptr; return 0;
        case 6: c.ret = d.fmt; return 0;
        case 7: c.ret = 1; return 0;
    }
    if (d.video()) switch (c.a) {
        case 0x4001: c.ret = d.hwnd ? d.hwnd : main_hwnd(); return 0;
        case 0x4003: c.ret = d.speed; return 0;
        case 0x4004: c.ret = 0; return 0;
    }
    if (d.kind == K_SEQ && c.a == 0x4003) { c.ret = 0xFFFFFFFF; return 0; }
    if (!d.m) return E_NEEDFILE;
    switch (c.a) {
        case 1: c.ret = to_units(d, d.m->length()); return 0;
        case 2: c.ret = to_units(d, (c.fl & 0x200) || (c.fl & TRACK) ? 0 : d.m->pos()); return 0;
        case 3: case 8: c.ret = 1; return 0;
    }
    Fmt f = d.m->audio_fmt();
    if (d.kind == K_WAVE) switch (c.a) {
        case 0x4001: c.ret = 1; return 0;
        case 0x4002: c.ret = f.ch; return 0;
        case 0x4003: c.ret = f.rate; return 0;
        case 0x4004: c.ret = f.avg(); return 0;
        case 0x4005: c.ret = f.align(); return 0;
        case 0x4006: c.ret = f.bits; return 0;
        case 0x4007: c.ret = 0; return 0;
    }
    if (d.kind == K_SEQ) switch (c.a) {
        case 0x4002: c.ret = u32(60e6 / d.song->tempo_at(d.m->pos() * 1e6) * d.scale + 0.5); return 0;
        case 0x4007: c.ret = 0x4002; return 0;
        case 0x4008: c.ret = 0x4003; return 0;
        case 0x4009: c.ret = 0; return 0;
        case 0x400A: {
            int fps = -s8(d.song->div >> 8);
            c.ret = !(d.song->div & 0x8000) ? 1216 : fps == 24 ? 1217 : fps == 25 ? 1218 : fps == 29 ? 1219 : 1220;
            return 0;
        }
    }
    if (d.video()) switch (c.a) {
        case 0x4000: c.ret = 0; return 0;
        case 0x4002: c.ret = 1; return 0;
        case 0x4008: c.ret = d.kind == K_AVI ? 0x4001 : 0x4007; return 0;
        case 0x400E: c.ret = u32(fps_of(d) * 1000 + 0.5); return 0;
        case 0x4011: case 0x402C: c.ret = 1; return 0;
        case 0x4014: c.ret = (d.aud[0] || d.aud[1]) ? 0x8000 : 0x8001; return 0;
        case 0x4018: c.ret = d.vid ? 0x8000 : 0x8001; return 0;
        case 0x4019: c.ret = u32(d.vol[(c.fl & 0x100000) ? 1 : 0] * 1000 + 0.5); return 0;
        case 0x401F: c.ret = 4; return 0;
        case 0x4020: c.ret = 100; return 0;
        case 0x4021: c.ret = d.mode == M_PLAY; return 0;
        case 0x4026: c.ret = d.mode; return 0;
        case 0x4027: c.ret = f.rate; return 0;
        case 0x4028: c.ret = f.avg(); return 0;
        case 0x4029: c.ret = f.align(); return 0;
        case 0x402A: c.ret = f.bits; return 0;
        case 0x402B: c.ret = 24; return 0;
        case 0x402D: case 0x402E: c.ret = 1; return 0;
        default: if (c.a >= 0x4000 && c.a < 0x4030) { c.ret = 0; return 0; }
    }
    return E_UNSUPPORTED;
}

u32 do_caps(Dev& d, Cmd& c) {
    if (!(c.fl & 0x100)) return E_MISSING;
    switch (c.a) {
        case 1: case 7: case 9: c.ret = 0; return 0;
        case 2: c.ret = !d.m || d.m->has_audio(); return 0;
        case 3: c.ret = d.video() && (!d.m || d.m->has_video()); return 0;
        case 4: c.ret = type_id(d.kind); return 0;
        case 5: case 6: case 8: c.ret = 1; return 0;
    }
    if (d.kind == K_WAVE && (c.a == 0x4001 || c.a == 0x4002)) { c.ret = c.a == 0x4002; return 0; }
    if (d.video() && c.a >= 0x4000 && c.a <= 0x400b) {
        c.ret = c.a == 0x4001 || c.a == 0x4003 || c.a == 0x4007 || c.a == 0x4009 ? 1 : c.a == 0x400a ? 4000 : 0;
        return 0;
    }
    return E_UNSUPPORTED;
}

u32 do_set(Dev& d, Cmd& c) {
    if (c.fl & 0x400) {
        if (!fmt_ok(d, c.a)) return E_BADFMT;
        d.fmt = c.a;
    }
    bool on = !(c.fl & 0x4000);
    if (c.fl & 0x800) {
        if (c.b != 2) d.aud[0] = on;
        if (c.b != 1) d.aud[1] = on;
        apply_gain(d);
    }
    if ((c.fl & 0x1000) && d.video()) { d.vid = on; if (d.m) d.m->show(on); }
    if (d.video() && (c.fl & 0x20000) && c.c) { d.speed = c.c; if (d.m) d.m->speed(c.c / 1000.0); }
    if (d.kind == K_SEQ && (c.fl & 0x10000) && c.c && d.song) {
        d.scale = c.c / (60e6 / d.song->tempo_at(d.m->pos() * 1e6));
        d.m->speed(d.scale);
    }
    return 0;
}

Rect src_rect(Dev& d) { return d.m ? Rect{0, 0, d.m->width(), d.m->height()} : Rect{}; }
Rect dst_rect(Dev& d) {
    if (d.has_dst) return d.dst;
    Rect r;
    if (d.hwnd && g_video.client && g_video.client(d.hwnd, r) && r.w > 0 && r.h > 0) return {0, 0, r.w, r.h};
    return src_rect(d);
}

u32 command(DevP dp, u32 msg, Cmd& c) {
    Dev& d = *dp;
    poll(d);
    u32 r = 0;
    bool video_cmd = msg >= 0x840 && msg != 0x850 && msg != 0x855;
    if (video_cmd && !d.video()) return E_UNSUPPORTED;
    switch (msg) {
        case 0x804: close_dev(dp); break;
        case 0x806: return do_play(dp, c);
        case 0x807: {
            if (!d.m) return E_NEEDFILE;
            u32 w = c.fl & (TO | 0x300);
            if (!w) return E_MISSING;
            double t = w & 0x100 ? 0 : w & 0x200 ? d.m->length() : from_units(d, c.a);
            if (t > d.m->length() + 0.1) return E_RANGE;
            halt(d);
            d.m->seek(std::min(t, d.m->length()));
            if (d.video()) d.m->redraw();
            break;
        }
        case 0x808: halt(d); break;
        case 0x809:
            notify(d, 4);
            if (d.mode == M_PLAY) { d.m->pause(); d.mode = M_PAUSE; }
            break;
        case 0x855:
            if (d.mode == M_PAUSE) { d.mode = M_PLAY; d.m->play(); }
            break;
        case 0x80A:
            if (c.fl & 0x100) c.str = product(d.kind);
            else if (c.fl & 0x200) c.str = d.file;
            else if (c.fl & 0x400) c.str = "1.1";
            else if (c.fl & 0x13000) c.str = d.file;
            else if (c.fl & 0x20000) c.str = "";
            else return E_MISSING;
            break;
        case 0x80B: r = do_caps(d, c); break;
        case 0x80D: r = do_set(d, c); break;
        case 0x80E: {
            if (!d.m || !d.video()) return E_UNSUPPORTED;
            halt(d);
            double n = (c.fl & 0x20000) ? c.a : 1;
            if (c.fl & 0x10000) n = -n;
            d.m->seek(std::clamp(d.m->pos() + n / fps_of(d), 0.0, d.m->length()));
            d.m->redraw();
            break;
        }
        case 0x811: d.brk = (c.fl & 0x400) ? 0 : (c.fl & 0x100) ? c.a : d.brk; break;
        case 0x814: r = do_status(d, c); break;
        case 0x830:
            if (!d.m) return E_NEEDFILE;
            halt(d);
            if (c.fl & TO) d.m->seek(std::min(from_units(d, c.a), d.m->length()));
            d.mode = M_PAUSE; d.from = 0; d.to = d.m->length();
            if (d.video()) { apply_target(d); d.m->show(d.vid); d.m->redraw(); }
            break;
        case 0x850: halt(d); r = load(d, c.str); break;
        case 0x841:
            if (c.fl & 0x10000) { d.hwnd = c.a ? c.a : d.own; d.has_dst = false; apply_target(d); }
            if (d.hwnd && g_video.window_cmd) g_video.window_cmd(d.hwnd, (c.fl & 0x40000) ? c.b : 0xFFFFFFFF, (c.fl & 0x80000) ? c.str.c_str() : nullptr);
            if ((c.fl & 0x40000) && d.m) { d.m->show(c.b != 0 && d.vid); if (c.b) d.m->redraw(); }
            break;
        case 0x842:
            if (c.fl & 0x200000) { if ((c.fl & 0x10000) && d.own && g_video.move_window) g_video.move_window(d.own, c.rc); }
            else if (c.fl & 0x440000) {
                d.has_dst = (c.fl & 0x10000) && c.rc.w > 0 && c.rc.h > 0;
                d.dst = c.rc;
                apply_target(d);
                if (d.m) d.m->redraw();
            }
            break;
        case 0x843:
            if (c.fl & 0x200000) { c.rc = src_rect(d); if (d.hwnd && g_video.client) g_video.client(d.hwnd, c.rc); }
            else c.rc = (c.fl & 0x40000) ? dst_rect(d) : src_rect(d);
            break;
        case 0x854: if (d.m) d.m->redraw((c.fl & 0x20000) ? c.a : 0); break;
        case 0x873:
            if (c.fl & 0x6000) {
                bool on = !(c.fl & 0x4000);
                if (!(c.fl & 0x400000)) d.aud[0] = on;
                if (!(c.fl & 0x200000)) d.aud[1] = on;
            }
            if ((c.fl & 0x800000) && (c.fl & 0x1000000) && c.a == 0x4002) {
                float v = std::min<u32>(c.b, 1000) / 1000.f;
                if (!(c.fl & 0x400000)) d.vol[0] = v;
                if (!(c.fl & 0x200000)) d.vol[1] = v;
            }
            apply_gain(d);
            break;
        case 0x876:
            if (c.fl & 0x6000) { d.vid = !(c.fl & 0x4000); if (d.m) d.m->show(d.vid); }
            break;
        case 0x840: case 0x844: case 0x845: case 0x875: case 0x87A: break;
        default: TRACE("mci(%s): unsupported command 0x%x", type_name(d.kind), msg); return E_UNSUPPORTED;
    }
    if (!r && (c.fl & NOTIFY)) { notify(d, 2); post_message(c.cb, 0x3B9, 1, d.id); }
    return r;
}
}  // namespace

void media_tick() { for (auto& [id, d] : devs) poll(*d); }
bool mcif_owns(u32 id) { return devs.count(id) != 0; }
u32 mcif_find(const std::string& n) {
    if (n.empty()) return 0;
    for (auto& [id, d] : devs) if (d->name == n) return id;
    return 0;
}
u32 mcif_count(u32 type) { u32 n = 0; for (auto& [id, d] : devs) if (!type || type_id(d->kind) == type) n++; return n; }
void mcif_all(u32 msg) {
    std::vector<DevP> l;
    for (auto& [id, d] : devs) l.push_back(d);
    for (auto& d : l) { Cmd c; if (!d->closed) command(d, msg, c); }
}

static std::string gs(u32 p) { return gok(p) ? gstr(p) : ""; }

bool mcif_open_cmd(u32 fl, u32 p, u32& r) {
    std::string file = (fl & 0x200) && !(fl & 0x800) ? gs(r32(p + 12)) : "";
    Kind k = K_NONE;
    if (fl & 0x2000) {
        u32 ty = r32(p + 8);
        if ((fl & 0x1000) || !gok(ty)) {
            switch (ty & 0xFFFF) { case 523: k = K_SEQ; break; case 522: k = K_WAVE; break; case 520: case 519: k = K_AVI; break; }
        } else {
            std::string t = lc(gstr(ty));
            auto bang = t.find('!');
            if (bang != std::string::npos) { file = std::string(gstr(ty)).substr(bang + 1); t.resize(bang); }
            k = kind_of(t);
        }
    } else k = kind_of_file(file);
    if (k == K_NONE) return false;
    bool v = k == K_AVI || k == K_MPEG;
    u32 id = 0;
    r = open_dev(k, file, (fl & 0x400) ? lc(gs(r32(p + 16))) : "", v && (fl & 0x10000) ? r32(p + 20) : 0, v && (fl & 0x20000) ? r32(p + 24) : 0, id);
    if (!r) {
        w32(p + 4, id);
        if (fl & NOTIFY) post_message(r32(p), 0x3B9, 1, id);
    }
    return true;
}

u32 mcif_command(u32 id, u32 msg, u32 fl, u32 p) {
    DevP d = get(id);
    if (!d) return E_DEVID;
    Cmd c; c.fl = fl;
    auto F = [&](int i) { return p ? r32(p + 4 * i) : 0; };
    c.cb = F(0);
    switch (msg) {
        case 0x804: case 0x808: case 0x809: case 0x855: case 0x840: case 0x844: case 0x845: case 0x875: case 0x87A: case 0x876: break;
        case 0x806: case 0x807: case 0x80D: case 0x80E: case 0x811: case 0x830:
            if (!p && (fl & ~(NOTIFY | WAIT)) && msg != 0x806 && msg != 0x80E && msg != 0x830 && msg != 0x80D) return E_NULLPARM;
            c.a = F(1); c.b = F(2); c.c = F(3);
            break;
        case 0x80B: case 0x814:
            if (!p) return E_NULLPARM;
            c.a = F(2); c.b = msg == 0x814 ? F(3) : 0;
            { u32 r = command(d, msg, c); if (!r) w32(p + 4, c.ret); return r; }
        case 0x80A: {
            if (!p || !gok(F(1))) return E_NULLPARM;
            u32 r = command(d, msg, c);
            if (!r) gstrcpy(F(1), c.str, F(2));
            return r;
        }
        case 0x850: c.str = gs(F(1)); break;
        case 0x841: if (!p) return E_NULLPARM; c.a = F(1); c.b = F(2); if (fl & 0x80000) c.str = gs(F(3)); break;
        case 0x842: case 0x854:
            c.rc = {s32(F(1)), s32(F(2)), s32(F(3)), s32(F(4))};  // right/bottom hold width/height
            if (msg == 0x854 && (fl & 0x20000)) c.a = F(5);
            break;
        case 0x843: {
            if (!p) return E_NULLPARM;
            u32 r = command(d, msg, c);
            if (!r) wr<Rect>(p + 4, c.rc);
            return r;
        }
        case 0x873: c.a = F(1); c.b = F(2); break;
        default: TRACE("mci(%s): unsupported command 0x%x flags %x", type_name(d->kind), msg, fl); return E_UNSUPPORTED;
    }
    return command(d, msg, c);
}

// ---------------- string interface ----------------
namespace {
const std::pair<const char*, u32> fmts[] = {{"milliseconds", 0}, {"ms", 0}, {"hms", 1}, {"frames", 3}, {"smpte 24", 4}, {"smpte 25", 5},
    {"smpte 30", 6}, {"smpte 30 drop", 7}, {"bytes", 8}, {"samples", 9}, {"song pointer", 0x4001}};
const std::pair<const char*, u32> items[] = {{"length", 1}, {"position", 2}, {"number of tracks", 3}, {"mode", 4}, {"media present", 5},
    {"time format", 6}, {"ready", 7}, {"current track", 8}};
const std::pair<const char*, u32> vitems[] = {{"window handle", 0x4001}, {"speed", 0x4003}, {"palette handle", 0x4004}, {"frame rate", 0x400E},
    {"nominal frame rate", 0x400E}, {"seek exactly", 0x4011}, {"audio", 0x4014}, {"video", 0x4018}, {"volume", 0x4019},
    {"window visible", 0x4021}, {"pause mode", 0x4026}, {"samplespersec", 0x4027}, {"bitspersample", 0x402A}, {"bitsperpel", 0x402B},
    {"forward", 0x402C}, {"file format", 0x4008}, {"file completion", 0x4020}};
const std::pair<const char*, u32> witems[] = {{"format tag", 0x4001}, {"channels", 0x4002}, {"samplespersec", 0x4003}, {"bytespersec", 0x4004},
    {"alignment", 0x4005}, {"bitspersample", 0x4006}, {"level", 0x4007}};
const std::pair<const char*, u32> sitems[] = {{"tempo", 0x4002}, {"port", 0x4003}, {"slave", 0x4007}, {"master", 0x4008}, {"offset", 0x4009}, {"division type", 0x400A}};
const std::pair<const char*, u32> caps[] = {{"can record", 1}, {"has audio", 2}, {"has video", 3}, {"device type", 4}, {"uses files", 5},
    {"compound device", 6}, {"can eject", 7}, {"can play", 8}, {"can save", 9}, {"can stretch", 0x4001}, {"can reverse", 0x4004},
    {"windows", 0x4003}, {"can test", 0x4009}, {"can lock", 0x4000}, {"can freeze", 0x4002}, {"has still", 0x4005}, {"uses palettes", 0x4006}};

template <size_t N> bool lookup(const std::pair<const char*, u32> (&t)[N], const std::string& s, u32& v) {
    for (auto& [k, x] : t) if (s == k) { v = x; return true; }
    return false;
}
bool num(const std::string& s, u32& v) {
    if (s.empty() || !(isdigit((u8)s[0]) || s[0] == '-')) return false;
    v = u32(strtol(s.c_str(), nullptr, 10));
    return true;
}
bool ptime(Dev& d, const std::string& s, u32& v) {
    if (s.find(':') == std::string::npos || d.fmt == 0 || d.fmt == 3) return num(s, v);
    u32 f[4] = {};
    sscanf(s.c_str(), "%u:%u:%u:%u", &f[0], &f[1], &f[2], &f[3]);
    v = (f[0] & 255) | (f[1] & 255) << 8 | (f[2] & 255) << 16 | (f[3] & 255) << 24;
    return true;
}
std::string ftime(Dev& d, u32 v) {
    if (d.fmt == 1 || (d.fmt >= 4 && d.fmt <= 7)) {
        char b[32];
        snprintf(b, sizeof b, d.fmt == 1 ? "%02u:%02u:%02u" : "%02u:%02u:%02u:%02u", v & 255, (v >> 8) & 255, (v >> 16) & 255, v >> 24);
        return b;
    }
    return std::to_string(v);
}
const char* tf(u32 v) { return v ? "true" : "false"; }
const char* mname(u32 m) { return m == M_PLAY ? "playing" : m == M_PAUSE ? "paused" : "stopped"; }
}  // namespace

// tk[1] keeps its original case; everything else is lowercase.
bool mcif_string(const std::vector<std::string>& tk, u32 cb, std::string& out, u32& r) {
    const std::string& verb = tk[0];
    std::string name = lc(tk[1]);
    Cmd c; c.cb = cb;
    std::vector<std::string> w;
    for (size_t i = 2; i < tk.size(); i++) {
        if (tk[i] == "notify") c.fl |= NOTIFY;
        else if (tk[i] == "wait") c.fl |= WAIT;
        else w.push_back(tk[i]);
    }
    auto at = [&](size_t i) -> std::string { return i < w.size() ? w[i] : ""; };
    auto join = [&](size_t i, size_t n = 99) { std::string s; for (size_t k = i; k < w.size() && k < i + n; k++) s += (s.empty() ? "" : " ") + w[k]; return s; };
    r = 0;

    std::string file = tk[1];
    Kind k = kind_of(name);
    if (k) file.clear();
    else if (auto bang = name.find('!'); bang != std::string::npos && (k = kind_of(name.substr(0, bang)))) file = file.substr(bang + 1);
    else k = kind_of_file(name);

    if (verb == "open") {
        std::string alias; u32 style = 0, parent = 0;
        for (size_t i = 0; i < w.size(); i++) {
            if (w[i] == "type") { k = kind_of(at(++i)); if (k && file.empty() && !kind_of(name)) file = tk[1]; }
            else if (w[i] == "alias") alias = at(++i);
            else if (w[i] == "parent") num(at(++i), parent);
            else if (w[i] == "style") {
                std::string s = at(++i);
                style = s == "child" ? 0x40000000 : s == "popup" ? 0x80000000 : s == "overlapped" ? 0xCF0000 : strtoul(s.c_str(), nullptr, 10);
            }
        }
        if (!k) return false;
        u32 id = 0;
        r = open_dev(k, file, alias, style, parent, id);
        if (!r) { out = std::to_string(id); if (c.fl & NOTIFY) post_message(cb, 0x3B9, 1, id); }
        return true;
    }
    if (verb == "sysinfo") {
        if (!k) return false;
        out = at(0) == "quantity" ? (at(1) == "open" ? std::to_string(mcif_count(type_id(k))) : "1") : type_name(k);
        return true;
    }
    DevP d = get(mcif_find(name));
    bool autoopen = false;
    if (!d) {
        if (!k || verb == "close") return false;
        u32 id = 0;
        if ((r = open_dev(k, file, "", 0, 0, id))) return true;
        d = get(id); autoopen = true;
    }
    Dev& D = *d;
    u32 msg = 0;
    auto rect_at = [&](size_t i) {
        for (size_t j = i; j < w.size(); j++) if (w[j] == "at") {
            u32 v[4] = {};
            for (int q = 0; q < 4; q++) if (!num(at(j + 1 + q), v[q])) { r = E_BADINT; return; }
            c.rc = {s32(v[0]), s32(v[1]), s32(v[2]), s32(v[3])}; c.fl |= 0x10000;
        }
    };
    auto which = [&] {
        for (auto& s : w) c.fl |= s == "source" ? 0x20000 : s == "destination" ? 0x40000 : s == "frame" ? 0x80000 : s == "video" ? 0x100000 : s == "window" ? 0x200000 : s == "client" ? 0x400000 : 0;
    };
    if (verb == "close") msg = 0x804;
    else if (verb == "stop") msg = 0x808;
    else if (verb == "pause") msg = 0x809;
    else if (verb == "resume") msg = 0x855;
    else if (verb == "realize") msg = 0x840;
    else if (verb == "configure") msg = 0x87A;
    else if (verb == "freeze") msg = 0x844;
    else if (verb == "unfreeze") msg = 0x845;
    else if (verb == "signal") msg = 0x875;
    else if (verb == "break") { msg = 0x811; if (at(0) == "off") c.fl |= 0x400; else if (num(at(1), c.a)) c.fl |= 0x100; }
    else if (verb == "play") {
        msg = 0x806;
        for (size_t i = 0; i < w.size() && !r; i++) {
            if (w[i] == "from") { c.fl |= FROM; if (!ptime(D, at(++i), c.a)) r = E_BADINT; }
            else if (w[i] == "to") { c.fl |= TO; if (!ptime(D, at(++i), c.b)) r = E_BADINT; }
            else if (w[i] == "repeat") { if (D.video()) c.fl |= 0x10000; }
            else if (w[i] == "fullscreen" || w[i] == "full") c.full = true;
            else if (w[i] == "window" || w[i] == "by" || w[i] == "reverse" || w[i] == "fast" || w[i] == "slow" || w[i] == "scan") {}
            else if (w[i] == "speed" || w[i] == "at") i += w[i] == "at" ? 4 : 1;
            else r = E_KEYWORD;
        }
    } else if (verb == "seek" || verb == "cue") {
        msg = verb == "seek" ? 0x807 : 0x830;
        for (size_t i = 0; i < w.size(); i++) if (w[i] == "to") {
            std::string s = at(i + 1);
            if (s == "start") c.fl |= 0x100; else if (s == "end") c.fl |= 0x200;
            else if (ptime(D, s, c.a)) c.fl |= TO; else r = E_BADINT;
        }
    } else if (verb == "step") {
        msg = 0x80E;
        for (size_t i = 0; i < w.size(); i++) {
            if (w[i] == "reverse") c.fl |= 0x10000;
            else if (w[i] == "by" && num(at(++i), c.a)) c.fl |= 0x20000;
        }
    } else if (verb == "set") {
        msg = 0x80D;
        for (size_t i = 0; i < w.size() && !r; i++) {
            const std::string& s = w[i];
            if (s == "time" && at(i + 1) == "format") {
                i += 2; c.fl |= 0x400;
                size_t n = 3;
                while (n && !lookup(fmts, join(i, n), c.a)) n--;
                if (!n) r = E_BADFMT; else i += std::min(n, w.size() - i) - 1;
            } else if (s == "audio") {
                c.fl |= 0x800;
                std::string ch = at(++i);
                if (ch == "all") ch = at(++i);
                else if (ch == "left") { c.b = 1; ch = at(++i); }
                else if (ch == "right") { c.b = 2; ch = at(++i); }
                c.fl |= ch == "off" ? 0x4000 : 0x2000;
            } else if (s == "video") { c.fl |= 0x1000 | (at(++i) == "off" ? 0x4000 : 0x2000); }
            else if (s == "speed") { c.fl |= 0x20000; num(at(++i), c.c); }
            else if (s == "tempo") { c.fl |= 0x10000; num(at(++i), c.c); }
            else if (s == "seek") { i += 2; }
            else if (s == "door" || s == "port" || s == "master" || s == "slave" || s == "offset" || s == "file" || s == "still") break;
            else r = E_KEYWORD;
        }
    } else if (verb == "setaudio" || verb == "setvideo") {
        bool au = verb == "setaudio";
        msg = au ? 0x873 : 0x876;
        for (size_t i = 0; i < w.size(); i++) {
            if (w[i] == "on") c.fl |= 0x2000;
            else if (w[i] == "off") c.fl |= 0x4000;
            else if (au && w[i] == "left") c.fl |= 0x200000;
            else if (au && w[i] == "right") c.fl |= 0x400000;
            else if (au && w[i] == "volume" && at(i + 1) == "to" && num(at(i + 2), c.b)) { c.fl |= 0x1800000; c.a = 0x4002; i += 2; }
        }
    } else if (verb == "put") { msg = 0x842; which(); rect_at(0); }
    else if (verb == "where") { msg = 0x843; which(); }
    else if (verb == "update") {
        msg = 0x854;
        for (size_t i = 0; i < w.size(); i++) if (w[i] == "hdc" && num(at(i + 1), c.a)) c.fl |= 0x20000;
    } else if (verb == "window") {
        msg = 0x841;
        for (size_t i = 0; i < w.size(); i++) {
            if (w[i] == "handle") { c.fl |= 0x10000; std::string s = at(++i); if (s != "default" && !num(s, c.a)) r = E_BADINT; }
            else if (w[i] == "text") { c.fl |= 0x80000; c.str = at(++i); }
            else if (w[i] == "state") {
                std::string s = at(++i);
                c.fl |= 0x40000;
                c.b = s == "hide" ? 0 : s == "minimize" || s == "minimized" || s == "iconic" ? 6 : s == "maximize" || s == "maximized" ? 3
                    : s == "no" ? 4 : s == "restore" ? 9 : 5;
            }
        }
    } else if (verb == "load") { msg = 0x850; c.str = at(0); }
    else if (verb == "info") {
        msg = 0x80A;
        std::string q = join(0);
        c.fl |= q == "product" ? 0x100 : q == "file" ? 0x200 : q == "version" ? 0x400 : q == "window text" ? 0x10000 : 0x20000;
    } else if (verb == "capability") {
        msg = 0x80B; c.fl |= 0x100;
        std::string q = join(0);
        if (D.kind == K_WAVE && q == "inputs") c.a = 0x4001;
        else if (D.kind == K_WAVE && q == "outputs") c.a = 0x4002;
        else if (!lookup(caps, q, c.a)) r = E_KEYWORD;
    } else if (verb == "status") {
        msg = 0x814; c.fl |= 0x100;
        std::string item;
        for (size_t i = 0; i < w.size(); i++) {
            if (w[i] == "track" && num(at(i + 1), c.b)) { c.fl |= TRACK; i++; }
            else if (w[i] == "start") c.fl |= 0x200;
            else if (w[i] == "left") c.fl |= 0x80000;
            else if (w[i] == "right") c.fl |= 0x100000;
            else item += (item.empty() ? "" : " ") + w[i];
        }
        bool ok = lookup(items, item, c.a) || (D.video() ? lookup(vitems, item, c.a) : D.kind == K_WAVE ? lookup(witems, item, c.a) : lookup(sitems, item, c.a));
        if (!ok) r = item.empty() ? E_MISSING : E_KEYWORD;
    } else r = E_COMMAND;

    if (!r) r = command(d, msg, c);
    if (!r) switch (msg) {
        case 0x80A: out = c.str; break;
        case 0x843: out = std::to_string(c.rc.x) + " " + std::to_string(c.rc.y) + " " + std::to_string(c.rc.w) + " " + std::to_string(c.rc.h); break;
        case 0x80B:
            if (c.a == 4) out = D.video() ? "digitalvideo" : type_name(D.kind);
            else if (c.a == 0x4003 || (D.kind == K_WAVE && c.a > 9)) out = std::to_string(c.ret);
            else out = tf(c.ret);
            break;
        case 0x814:
            switch (c.a) {
                case 1: case 2: out = ftime(D, c.ret); break;
                case 4: out = mname(c.ret); break;
                case 5: case 7: out = tf(c.ret); break;
                case 6: for (auto& [n, v] : fmts) if (v == c.ret) { out = n; break; } break;
                default:
                    if (D.video() && (c.a == 0x4014 || c.a == 0x4018 || c.a == 0x4011)) out = c.ret == 0x8000 || c.ret == 1 ? "on" : "off";
                    else if (D.video() && (c.a == 0x4021 || c.a == 0x402C)) out = tf(c.ret);
                    else if (D.video() && c.a == 0x4026) out = mname(c.ret);
                    else if (D.kind == K_WAVE && c.a == 0x4001) out = "pcm";
                    else if (D.kind == K_SEQ && c.a == 0x4003) out = "mapper";
                    else if (D.kind == K_SEQ && c.a == 0x400A) out = c.ret == 1216 ? "PPQN" : "SMPTE";
                    else out = std::to_string(c.ret);
            }
    }
    if (autoopen && (r || verb != "play")) close_dev(d);
    return true;
}

}  // namespace aud
