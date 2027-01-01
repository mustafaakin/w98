// Internal interface of the audio module.
#pragma once
#include "rt.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <map>
#include <memory>
#include <mutex>

namespace aud {

constexpr int RATE = 44100;

enum : u32 {
    MM_OK = 0, MM_ERROR = 1, MM_BADDEVICEID = 2, MM_ALLOCATED = 4, MM_INVALHANDLE = 5, MM_NODRIVER = 6,
    MM_NOMEM = 7, MM_NOTSUPPORTED = 8, MM_BADERRNUM = 9, MM_INVALFLAG = 10, MM_INVALPARAM = 11,
};

constexpr u32 fourcc(const char* s) { return u32(u8(s[0])) | u32(u8(s[1])) << 8 | u32(u8(s[2])) << 16 | u32(u8(s[3])) << 24; }
inline bool gok(u32 p) { return p >= 0x10000; }
inline void put32(u32 p, u32 v) { if (gok(p)) w32(p, v); }
inline void putf(u32 p, float v) { if (gok(p)) wr<float>(p, v); }
template <class T> inline T ld(const void* p) { T v; memcpy(&v, p, sizeof v); return v; }
std::string lc(std::string s);

struct Fmt {
    u32 rate = 22050;
    u16 ch = 2, bits = 16;
    bool flt = false;
    u32 align() const { return ch * (bits / 8); }
    u32 avg() const { return rate * align(); }
};
bool parse_fmt(const u8* p, u32 avail, Fmt& f);
inline bool parse_gfmt(u32 p, Fmt& f) { return gok(p) && parse_fmt(MEM + p, 40, f); }
void store_fmt(u8* p, const Fmt& f);  // 18 bytes

struct Wav { Fmt fmt; std::vector<u8> pcm; };
bool load_wav(const u8* d, size_t n, Wav& w);
// ADPCM (MS/IMA) -> 16-bit PCM. With d == nullptr only validates and fills out.
bool decode_adpcm(u16 tag, u16 ch, u32 rate, u16 align, const u8* d, size_t n, Fmt& out, std::vector<u8>* pcm);
bool load_wav_file(const std::string& path, Wav& w);
bool load_wav_guest(u32 p, u32 n, Wav& w);  // n == 0: take size from RIFF header

// One mixer voice. All fields are guarded by mix_mutex(); methods expect it held.
// Positions are absolute source frames (they keep growing across loops).
struct Voice {
    struct Seg { u64 start; u32 frames; std::vector<u8> data; };
    Fmt fmt;
    const u8* data = nullptr;  // fixed buffer
    u32 len = 0;               // frames in fixed buffer
    bool stream = false;       // otherwise a queue of segments ending at `end`
    std::deque<Seg> segs;
    u64 end = 0;
    bool playing = false, loop = false;
    double rate = 22050;
    double apos = 0;  // position at time atime
    u64 atime = 0;
    float gl = 1, gr = 1;
    int bus = 0;
    // mixer side
    double mpos = 0;
    bool mixing = false, fresh = false;

    double limit() const { return stream ? double(end) : loop ? INFINITY : double(len); }
    double pos(u64 t) const {
        if (!playing) return apos;
        double p = apos + (t > atime ? double(t - atime) : 0.0) * rate * 1e-6;
        return std::min(p, limit());
    }
    bool active(u64 t) const { return playing && pos(t) < limit(); }
    void anchor(u64 t) { apos = pos(t); atime = t; }
    void start(double p, u64 t) { apos = mpos = p; atime = t; playing = mixing = fresh = true; }
    void stop(u64 t) { anchor(t); playing = mixing = false; }
    void set_rate(double r, u64 t) { anchor(t); rate = r; }
    void append(const u8* d, u32 bytes, u64 t);
    void clear(u64 t) { segs.clear(); end = 0; apos = mpos = 0; atime = t; playing = mixing = false; }
    void trim(u64 t);
};

enum { BUS_DSOUND, BUS_WAVE, BUS_CD, BUS_MIDI, BUS_COUNT };

// Procedural source mixed on the audio thread. Guarded by mix_mutex().
struct Gen {
    int bus = BUS_MIDI;
    float gl = 1, gr = 1;
    virtual ~Gen() {}
    // Add n stereo frames (s16 scale) covering wall time [t0, t1] microseconds.
    virtual void render(float* out, int n, double t0, double t1) = 0;
};
void gen_add(Gen* g);
void gen_remove(Gen* g);
void mixer_gain(int bus, float l, float r);  // winmm mixer line gain, multiplied with bus_gain
std::mutex& mix_mutex();
typedef std::lock_guard<std::mutex> MixLock;
typedef std::shared_ptr<Voice> VoiceP;
VoiceP voice_new(const Fmt& f, int bus);
void voice_free(VoiceP& v);
void bus_gain(int bus, float l, float r);
bool mixing_on();
inline float mm_gain(u32 v) { return (v & 0xffff) / 65535.0f; }

// Run fn later on a guest fiber (on_tick has no fiber, so guest_call is illegal there).
void defer(std::function<void()> fn);
void flush_deferred();
u32 call_api(const char* dll, const char* name, std::initializer_list<u32> args, bool* found = nullptr);

void dsound_tick(u64 t);
void wave_tick(u64 t);
void mci_tick(u64 t);
void joy_tick(u64 t);
void midi_tick(u64 t);
void media_tick();

// winmm-style callback (CALLBACK_WINDOW/THREAD/FUNCTION/EVENT).
struct Cb {
    u32 type = 0, cb = 0, inst = 0, h = 0;
    void set(u32 fl, u32 c, u32 i, u32 handle) { type = (fl >> 16) & 7; cb = c; inst = i; h = handle; }
    void send(u32 msg, u32 p1, bool now = true) const;
};
std::string wstr(u32 p);                         // guest UTF-16 -> latin1
void putw(u32 p, const std::string& s, u32 cap);  // cap in characters
u32 gwstr(const std::string& s);
inline float db_gain(s32 v) { return v <= -10000 ? 0.f : v >= 0 ? 1.f : powf(10.f, v / 2000.f); }

// ---- MIDI ----
struct Synth;
Synth* synth_new();
void synth_free(Synth*& s);
void synth_msg(Synth* s, u32 msg, u64 at = 0);  // at: wall time, 0 = now
void synth_sysex(Synth* s, const u8* d, u32 n);
void synth_reset(Synth* s);
void synth_silence(Synth* s);  // drop queued events and release all notes
void synth_gain(Synth* s, float l, float r);

struct Song {
    struct Ev { double us; u32 tick; u32 msg; u32 tempo; };  // tempo != 0: tempo change
    std::vector<Ev> ev;
    double len = 0;  // microseconds
    u32 div = 96, tracks = 1, end_tick = 0;
    u32 tempo_at(double us) const;
    double tick_at(double us) const;
    double us_at(double tick) const;
};
bool song_load(const u8* d, size_t n, Song& s);
double tick_us(u32 div, u32 tempo);

// ---- playback abstraction shared by MCI, MCIWnd, DirectShow and amstream ----
// All times in seconds. Methods that may touch guest code must run on a fiber.
struct Rect { int x = 0, y = 0, w = 0, h = 0; };
struct Media {
    virtual ~Media() {}
    virtual double length() = 0;
    virtual double pos() = 0;
    virtual void play() = 0;
    virtual void pause() = 0;
    virtual void seek(double t) = 0;
    virtual void gain(float l, float r) = 0;
    virtual void speed(double) {}
    virtual bool has_audio() { return true; }
    virtual bool has_video() { return false; }
    virtual int width() { return 0; }
    virtual int height() { return 0; }
    virtual double fps() { return 0; }
    virtual Fmt audio_fmt() { return {}; }
    virtual void tick() {}  // called on a fiber while alive
    // video output
    virtual void target(u32 hwnd, const Rect* dst, bool fullscreen) {}
    virtual void show(bool) {}
    virtual void redraw(u32 dc = 0) {}
};
typedef std::shared_ptr<Media> MediaP;
MediaP media_wave(const std::string& path);
MediaP media_midi(const std::string& path, const Song** song);
MediaP media_pcm(Wav&& w, int bus = BUS_WAVE);

// Implemented in src/media and hooked in at startup so src/audio stays standalone.
struct VideoHooks {
    MediaP (*open)(const std::string& path) = nullptr;
    u32 (*make_window)(u32 parent, u32 style, int w, int h, const std::string& title) = nullptr;
    void (*kill_window)(u32 hwnd) = nullptr;
    bool (*client)(u32 hwnd, Rect& r) = nullptr;
    void (*window_cmd)(u32 hwnd, u32 show, const char* title) = nullptr;
    void (*move_window)(u32 hwnd, const Rect& r) = nullptr;
};
extern VideoHooks g_video;
// Registers a media object for fiber-side ticking (weakly held).
void media_watch(const MediaP& m);
// MCI file devices (mcifile.cpp). IDs start at MCI_FILE_BASE.
constexpr u32 MCI_FILE_BASE = 0x20;
bool mcif_owns(u32 id);
u32 mcif_find(const std::string& name);
u32 mcif_command(u32 id, u32 msg, u32 fl, u32 p);
bool mcif_open_cmd(u32 fl, u32 p, u32& r);  // false: not a file device
bool mcif_string(const std::vector<std::string>& tk, u32 cb, std::string& out, u32& r);
void mcif_all(u32 msg);
u32 mcif_count(u32 type);


}  // namespace aud
