// Internal interface of the DOS sound devices (dsnd*).
#pragma once
#include "dos/dos.h"
#include "audio/audio.h"

namespace dos {
namespace snd {

constexpr int RATE = aud::RATE;

extern bool live;   // audio output is on; synthesis is skipped otherwise
extern int trace;   // W98_DSND=1: summary and first commands, 2: all commands, 3: every OPL/MIDI event
#define STRACE(...) do { if (::dos::snd::trace) logf(__VA_ARGS__); } while (0)

// One-shot timer on emulated time.
struct Timer {
    u32 id = 0, gen = 0;
    bool on = false;
    void start(u64 ns, std::function<void()> fn) {
        cancel();
        on = true;
        u32 g = ++gen;
        id = sched(ns, [this, g, fn = std::move(fn)] {
            if (!on || g != gen) return;
            on = false;
            fn();
        });
    }
    void cancel() {
        if (on) { on = false; gen++; sched_cancel(id); }
    }
};

// Register byte-wide ports; wider accesses are split into consecutive bytes.
void ports(u16 base, u16 count, u8 (*in)(u16), void (*out)(u16, u8));

// Output timeline. Frame f covers emulated time [t0 + f/RATE, t0 + (f+1)/RATE).
double frame_at(u64 ns);          // fractional frame index
u64 rendered();                   // frames already handed to the output
float* frame(u64 f);              // accumulation slot for frame f (f >= rendered()), or null when too far ahead
void sync();                      // bring every device up to emu_ns()

enum Src { SRC_DAC, SRC_FM, SRC_SPK, SRC_MIDI, SRC_COUNT };
void set_gain(Src s, float l, float r);
extern float gain[SRC_COUNT][2];
struct Stats { u32 fm_notes, sb_blocks, sb_irqs, dac_writes, midi_notes, spk_changes, underruns; };
extern Stats stats;

// ---- OPL2/OPL3 ----
struct Opl {
    static constexpr int CLOCK = 49716;
    enum Stage : u8 { ATTACK, DECAY, SUSTAIN, RELEASE };
    struct Op {
        u8 am = 0, vib = 0, egt = 0, ksr = 0, mult = 0, ksl = 0, tl = 0;
        u8 ar = 0, dr = 0, sl = 0, rr = 0, wave = 0, wsel = 0;
        u8 key = 0;  // bit0 melodic, bit1 rhythm
        Stage st = RELEASE;
        int env = 511;
        u32 acc = 0;
        u32 rate[4] = {};  // envelope steps per sample, 16.16
        bool instant = false;
        u32 phase = 0, inc = 0;
        int att = 0;
        int out = 0, prev = 0;
        bool silent() const { return st == RELEASE && env >= 0x1f8; }
    };
    struct Ch {
        u16 fnum = 0; u8 block = 0;
        u8 fb = 0, con = 0, pan = 3;
        bool keyon = false;
        u8 pair = 0;  // 1 = first half of a 4-op pair, 2 = second half
    };
    Op op[36];
    Ch ch[18];
    bool opl3 = true;   // chip type
    bool newm = false, wse = false, nts = false;
    u8 bd = 0, four = 0;
    u32 clock = 0, noise = 1;
    int trem = 0, vibpos = 0;
    bool any = false;

    void reset(bool is_opl3);
    void write(int reg, u8 v);
    void gen(int& l, int& r);
    int wave_at(int w, int phase, int att);

private:
    static int opi(int c, int k) { return c * 2 + k; }
    const Ch& src(int c) const { return ch[c].pair == 2 ? ch[c - 3] : ch[c]; }
    void tune(int c);
    void rates(int c, Op& o);
    void setkey(Op& o, int bit, bool on);
    void apply_key(int c);
    void rhythm(u8 v);
    void set_four(u8 v);
    void waves();
    void step(Op& o);
    int run(Op& o, int mod, int ph = -1);
    int fbmod(const Op& o, int fb) const { return fb ? (o.out + o.prev) >> (9 - fb) : 0; }
    void out(const Ch& c, int v, int& l, int& r) { if (c.pan & 1) l += v; if (c.pan & 2) r += v; }
};

void opl_init();
u8 opl_in(int port);            // port 0..3
void opl_out(int port, u8 v);
void opl_render(u64 from, u64 to);

// ---- Sound Blaster 16 ----
void sb_init();
void sb_sync(u64 now);
void sb_render(u64 from, u64 to);

// Creative ADPCM decoder. bits: 4, 3 (2.6) or 2.
struct Adpcm {
    int bits = 4, ref = 128, level = 0;
    void start(u8 r) { ref = r; level = 0; }
    int per_byte() const { return bits == 4 ? 2 : bits == 3 ? 3 : 4; }
    int decode(u8 b, u8* out);
    u8 code(bool neg, int m, bool can_rise);
};

// ---- MIDI ----
void mpu_init();
void midi_byte(u8 b);
void midi_reset();
void midi_gain(float l, float r);

// ---- test hooks ----
// When set, rendered frames go here instead of the mixer.
extern void (*tap)(const float* frames, int n);

}  // namespace snd
}  // namespace dos
