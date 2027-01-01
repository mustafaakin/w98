// DOS sound: mixes the PC speaker, OPL and Sound Blaster on emulated time and feeds the
// result to the w98 mixer through an aud::Gen. All synthesis runs on the emulation thread.
#include "dsnd.h"

namespace dos {
namespace snd {

bool live;
int trace;
float gain[SRC_COUNT][2] = {{1, 1}, {1, 1}, {1, 1}, {1, 1}};
void (*tap)(const float*, int);
Stats stats;
static int solo = -1;

// Base levels before the Sound Blaster mixer.
static const float BASE[SRC_COUNT] = {0.6f, 2.0f, 1.0f, 1.0f};

void set_gain(Src s, float l, float r) {
    float b = solo < 0 || solo == s ? BASE[s] : 0;
    gain[s][0] = l * b; gain[s][1] = r * b;
    if (s == SRC_MIDI) midi_gain(gain[s][0], gain[s][1]);
}

void ports(u16 base, u16 count, u8 (*in)(u16), void (*out)(u16, u8)) {
    io_reg(base, count,
        [in](u16 p, int n) -> u32 {
            u32 v = 0;
            for (int i = 0; i < n; i++) v |= u32(in(p + i)) << (8 * i);
            return v;
        },
        [out](u16 p, u32 v, int n) {
            for (int i = 0; i < n; i++) out(p + i, u8(v >> (8 * i)));
        });
}

// ---------------- bridge to the mixer ----------------
constexpr int LATENCY = RATE * 45 / 1000;  // frames kept in reserve

struct Bridge : aud::Gen {
    static constexpr u32 N = 1 << 15;
    std::vector<float> buf = std::vector<float>(N * 2);
    u64 wr = 0;
    double rd = 0, fill = LATENCY;
    bool running = false;
    float last[2] = {};

    void push(const float* f, int n) {
        aud::MixLock g(aud::mix_mutex());
        for (int i = 0; i < n; i++, wr++) {
            u32 k = u32(wr & (N - 1)) * 2;
            buf[k] = f[2 * i]; buf[k + 1] = f[2 * i + 1];
        }
        if (double(wr) - rd > N - 4096) rd = double(wr) - target;
    }
    int target = LATENCY;  // grows after underruns: the machine may trail the wall clock by up to 100 ms

    void render(float* out, int n, double, double) override {
        double avail = double(wr) - rd;
        if (!running) {
            if (avail < target) { fade(out, n, 0); return; }
            running = true; fill = target;
            if (avail > target * 2 + n) rd = double(wr) - (target + n);
            avail = double(wr) - rd;
        }
        if (avail > target * 4 + LATENCY * 2 + n) { rd = double(wr) - (target + n); avail = target + n; fill = target; }
        // Drift correction: steer the reserve left after this chunk toward the target.
        fill += (avail - n - fill) * std::min(1.0, n / 8000.0);
        double err = (fill - target) / target;
        double step = 1 + std::clamp(err * 0.01, -0.01, 0.01);
        if (fabs(err) < 0.15) step = 1;
        for (int i = 0; i < n; i++) {
            u64 k = u64(rd);
            if (k + 1 >= wr) {
                running = false; stats.underruns++;
                target = std::min(target + LATENCY / 2, RATE * 110 / 1000);
                fade(out, n, i); return;
            }
            float fr = float(rd - double(k));
            u32 a = u32(k & (N - 1)) * 2, b = u32((k + 1) & (N - 1)) * 2;
            last[0] = buf[a] + (buf[b] - buf[a]) * fr;
            last[1] = buf[a + 1] + (buf[b + 1] - buf[a + 1]) * fr;
            out[2 * i] += last[0]; out[2 * i + 1] += last[1];
            rd += step;
        }
    }
    void fade(float* out, int n, int i) {
        if (fabsf(last[0]) < 1 && fabsf(last[1]) < 1) { last[0] = last[1] = 0; return; }
        for (; i < n; i++) {
            last[0] *= 0.98f; last[1] *= 0.98f;
            out[2 * i] += last[0]; out[2 * i + 1] += last[1];
        }
    }
};

// ---------------- PC speaker ----------------
// The cone is driven by (port 0x61 bit 1) AND the PIT 2 output. Each output frame integrates
// the time the drive was high, so both square waves and bit-banged PWM come out clean.
struct Speaker {
    u8 bits = 0;
    double freq = 0, phase = 0;  // phase in cycles; high during the first half
    double t = 0;                // frame position integrated up to
    double acc = 0;              // high time within the current frame
    float hp_x = 0, hp_y = 0, lp1 = 0, lp2 = 0;
    int quiet = 100000;

    double high(double frames) {  // high time over `frames`, advancing the phase
        if (!(bits & 2)) return 0;
        if (!(bits & 1) || freq <= 0) return frames;
        double cyc = frames * freq / RATE;
        auto cum = [](double p) { double w = floor(p); return w * 0.5 + std::min(p - w, 0.5); };
        double h = cum(phase + cyc) - cum(phase);
        phase += cyc; phase -= floor(phase);
        return h * RATE / freq;
    }
    void emit(u64 f) {
        float x = float(acc) * 5000.f;
        acc = 0;
        hp_y = x - hp_x + 0.996f * hp_y; hp_x = x;
        lp1 += 0.55f * (hp_y - lp1);
        lp2 += 0.55f * (lp1 - lp2);
        if (float* o = frame(f)) { o[0] += lp2 * gain[SRC_SPK][0]; o[1] += lp2 * gain[SRC_SPK][1]; }
    }
    void advance(double to) {
        if (to <= t) return;
        if (quiet > 20000 && !(bits & 2)) { t = to; acc = 0; return; }
        while (t < to) {
            u64 f = u64(t);
            double e = std::min(to, double(f + 1));
            acc += high(e - t);
            t = e;
            if (e >= double(f + 1)) {
                emit(f);
                quiet = (bits & 2) || fabsf(lp2) > 0.5f ? 0 : quiet + 1;
            }
        }
    }
    void set(u8 b, double to) {
        advance(to);
        double f = pit_freq(2);
        if (!std::isfinite(f) || f < 0) f = 0;
        if ((b & 1) && !(bits & 1)) phase = 0;
        bits = b & 3; freq = f;
        if (bits & 2) quiet = 0;
    }
};

// ---------------- timeline ----------------
namespace {
constexpr u32 ACC = 1 << 14;
constexpr u64 LAG = 128;  // frames the output trails so interpolated DAC samples can land
struct Core {
    u64 t0 = 0;
    u64 gen = 0;    // frames generated by the continuous sources
    u64 done = 0;   // frames delivered
    std::vector<float> acc = std::vector<float>(ACC * 2);
    std::vector<float> tmp;
    Speaker spk;
    Bridge* out = nullptr;
    Timer tick;
    bool busy = false;
    u32 ticks = 0;
};
Core* K;
}

double frame_at(u64 ns) { return ns <= K->t0 ? 0.0 : double(ns - K->t0) * (RATE / 1e9); }
u64 rendered() { return K->done; }
float* frame(u64 f) {
    if (f < K->done || f >= K->done + ACC) return nullptr;
    return &K->acc[(f & (ACC - 1)) * 2];
}

static inline float soft(float v) {
    const float knee = 24000, room = 32767 - knee;
    float a = fabsf(v);
    if (a <= knee) return v;
    a = knee + room * tanhf((a - knee) / room);
    return v < 0 ? -a : a;
}

static void deliver(u64 to) {
    if (to <= K->done) return;
    int n = int(to - K->done);
    K->tmp.resize(n * 2);
    for (int i = 0; i < n; i++) {
        float* s = &K->acc[((K->done + i) & (ACC - 1)) * 2];
        K->tmp[2 * i] = soft(s[0]); K->tmp[2 * i + 1] = soft(s[1]);
        s[0] = s[1] = 0;
    }
    K->done = to;
    if (tap) tap(K->tmp.data(), n);
    else if (K->out) K->out->push(K->tmp.data(), n);
}

static u64 time_of(u64 f) { return K->t0 + u64(double(f) * (1e9 / RATE)); }

void sync() {
    if (!K || K->busy) return;
    K->busy = true;
    u64 now = emu_ns();
    if (!live) { sb_sync(now); K->busy = false; return; }
    double target = frame_at(now);
    u64 to = u64(target);
    if (to > K->gen + RATE / 2) {  // long stall: skip ahead
        sb_sync(now);
        std::fill(K->acc.begin(), K->acc.end(), 0.f);
        K->gen = K->done = to;
        K->spk.t = double(to); K->spk.acc = 0;
    }
    while (K->gen < to) {
        u64 e = std::min<u64>(to, K->gen + 1024);
        sb_sync(e == to ? now : time_of(e));
        opl_render(K->gen, e);
        sb_render(K->gen, e);
        K->spk.advance(double(e));
        K->gen = e;
        if (e > LAG) deliver(e - LAG);
    }
    sb_sync(now);
    K->busy = false;
}

static void tick() {
    sync();
    if (trace && ++K->ticks % 5000 == 0)
        logf("dsnd: fm=%u sb=%u irq=%u dac=%u midi=%u spk=%u underrun=%u", stats.fm_notes, stats.sb_blocks, stats.sb_irqs,
             stats.dac_writes, stats.midi_notes, stats.spk_changes, stats.underruns);
    K->tick.start(1000000, tick);
}

}  // namespace snd

void snd_speaker(u8 v) {
    using namespace snd;
    if (!K) return;
    stats.spk_changes++;
    if (!live) { K->spk.bits = v & 3; return; }
    sync();
    K->spk.set(v, frame_at(emu_ns()));
}

void snd_init() {
    using namespace snd;
    if (K) {
        K->tick.cancel();
        if (K->out) { aud::gen_remove(K->out); delete K->out; }
        delete K;
    }
    K = new Core;
    K->t0 = emu_ns();
    const char* e = getenv("W98_DSND");
    trace = e ? std::max(1, atoi(e)) : 0;
    stats = {};
    // W98_DSND_SOLO=dac|fm|spk|midi isolates one source.
    solo = -1;
    if (const char* s = getenv("W98_DSND_SOLO")) {
        static const char* names[SRC_COUNT] = {"dac", "fm", "spk", "midi"};
        for (int i = 0; i < SRC_COUNT; i++) if (!strcmp(s, names[i])) solo = i;
    }
    live = tap || aud::mixing_on();
    if (live && !tap) {
        K->out = new Bridge;
        K->out->bus = aud::BUS_WAVE;
        aud::gen_add(K->out);
    }
    for (int i = 0; i < SRC_COUNT; i++) set_gain(Src(i), 1, 1);
    opl_init();
    mpu_init();
    sb_init();
    K->tick.start(1000000, tick);
}

}  // namespace dos
