// Sound Blaster 16: DSP 4.05, DMA playback engine and CT1745 mixer.
// DMA consumption and interrupts are paced by emulated time whether or not audio is audible.
#include "dsnd.h"

namespace dos {

namespace snd {

// ---------------- Creative ADPCM ----------------
u8 Adpcm::code(bool neg, int m, bool can_rise) {
    int top = bits == 4 ? 3 : bits == 3 ? 4 : 5;
    int rise = bits == 4 ? 5 : bits == 3 ? 3 : 1;
    int d = ((2 * m + 1) << level) >> 1;
    ref = std::clamp(ref + (neg ? -d : d), 0, 255);
    if (m == 0) { if (level > 0) level--; }
    else if (can_rise && m >= rise && level < top) level++;
    return u8(ref);
}
int Adpcm::decode(u8 b, u8* o) {
    switch (bits) {
        case 4: o[0] = code(b & 0x80, (b >> 4) & 7, true); o[1] = code(b & 8, b & 7, true); return 2;
        case 3:
            o[0] = code(b & 0x80, (b >> 5) & 3, true);
            o[1] = code(b & 0x10, (b >> 2) & 3, true);
            o[2] = code(b & 2, b & 1, false);
            return 3;
        default:
            for (int i = 0; i < 4; i++) { int c = (b >> (6 - 2 * i)) & 3; o[i] = code(c & 2, c & 1, true); }
            return 4;
    }
}

namespace {

enum Fmt : u8 { PCM8, PCM16, ADPCM, SILENCE };

struct Xfer {
    Fmt fmt = PCM8;
    int bits = 0;  // ADPCM width
    bool stereo = false, sign = false, loop = false, rec = false, legacy = true, high = false, ref = false;
    u32 len = 0;   // units: samples, or bytes for ADPCM
    bool same(const Xfer& o) const { return fmt == o.fmt && bits == o.bits && stereo == o.stereo && sign == o.sign && rec == o.rec; }
};

// DAC output stage on the shared timeline.
struct Dac {
    double pos = 0;        // written up to here
    float l = 0, r = 0;    // current level
    float part[2] = {};    // partial coverage of the frame at `pos`
    bool hold = false;     // direct mode
    double idle_since = 0;

    // Constant segment.
    void flat(double to, float a, float b) {
        while (pos < to) {
            u64 f = u64(pos);
            double e = std::min(to, double(f + 1));
            float w = float(e - pos);
            part[0] += a * w; part[1] += b * w;
            pos = e;
            if (e >= double(f + 1)) flush(f);
        }
    }
    void flush(u64 f) {
        if (float* o = frame(f)) { o[0] += part[0] * gain[SRC_DAC][0]; o[1] += part[1] * gain[SRC_DAC][1]; }
        part[0] = part[1] = 0;
    }
    void catchup() {
        double d = double(rendered());
        if (pos < d) { pos = d; part[0] = part[1] = 0; }
    }
    // Ramp from the current level to (a, b) at `to`.
    void ramp(double to, float a, float b) {
        catchup();
        if (to <= pos) { l = a; r = b; return; }
        double span = to - pos;
        if (span > 64) { flat(to - 32, l, r); span = to - pos; }
        double start = pos;
        while (pos < to) {
            u64 f = u64(pos);
            double e = std::min(to, double(f + 1));
            float w = float(e - pos), m = float(((pos + e) * 0.5 - start) / span);
            part[0] += (l + (a - l) * m) * w; part[1] += (r + (b - r) * m) * w;
            pos = e;
            if (e >= double(f + 1)) flush(f);
        }
        l = a; r = b;
    }
    // Hold the level, easing back to zero once the source has been idle for a while.
    void idle(double to) {
        catchup();
        while (pos < to) {
            double e = std::min(to, floor(pos) + 1);
            double dt = e - pos;
            flat(e, l, r);
            if (pos - idle_since > (hold ? 2000 : 400)) {
                float k = 1 - float(dt) * 0.004f;
                l *= k; r *= k;
                if (fabsf(l) < 1 && fabsf(r) < 1) l = r = 0;
            }
            if (l == 0 && r == 0 && pos == floor(pos)) { pos = std::max(pos, floor(to)); break; }
        }
    }
};

struct SB {
    // DSP interface
    bool in_reset = false;
    u8 cmd = 0, arg[4] = {};
    int need = 0, got = 0;
    std::deque<u8> fifo;
    u8 last = 0xaa, test = 0xaa;
    bool speaker = true, uart = false;
    u32 logged = 0;
    u8 asp[256] = {};
    bool asp_init = false;
    int e2 = 0xaa, e2n = 0;
    bool e2_wait = false;

    // resources
    int irq = 7, dma8 = 1, dma16 = 5;
    u8 pend = 0;  // bit0 8-bit, bit1 16-bit
    Timer irq_t;

    // transfer
    double rate = 22050;
    u32 block = 0x800;
    Xfer x, queued;
    bool active = false, paused = false, has_q = false, stalled = false;
    u32 left = 0;
    double next = 0;  // emu ns of the next unit
    Adpcm ad;
    float half = 0; bool odd = false;
    Timer t;
    bool inside = false;
    Dac dac;

    // mixer
    u8 idx = 0;
    u8 vol[5][2];  // master, dac, fm, cd, line
    bool pro[5];   // last set through an SB Pro register
    u8 mic = 0;
    u8 mreg[256] = {};
    bool pro_stereo = false;
};
SB* S;

enum { V_MASTER, V_DAC, V_FM, V_CD, V_LINE };

// ---------------- IRQ ----------------
void raise(u8 bit) {
    S->pend |= bit; stats.sb_irqs++;
    if (S->irq >= 0) irq_raise(S->irq);
}
void ack(u8 bit) {
    if (!(S->pend & bit)) return;
    S->pend &= ~bit;
    if (!S->pend && S->irq >= 0) irq_lower(S->irq);
}
void ack_all() { S->pend = 0; if (S->irq >= 0) irq_lower(S->irq); }

// ---------------- engine ----------------
int chan() { return S->x.fmt == PCM16 && S->dma16 >= 0 ? S->dma16 : S->dma8; }

double frame_rate() {
    const Xfer& x = S->x;
    double r = S->rate;
    if (x.legacy && x.stereo) r /= 2;  // legacy time constants count bytes
    return std::clamp(r, 1000.0, 48000.0);
}
double unit_ns() {
    const Xfer& x = S->x;
    double per = 1e9 / frame_rate();
    if (x.fmt == ADPCM) return per * S->ad.per_byte();
    if (x.fmt == SILENCE) return 1e9 / std::clamp(S->rate, 1000.0, 96000.0);
    return x.stereo ? per / 2 : per;
}
bool dma_ready() {
    if (S->x.fmt == SILENCE) return true;
    int c = chan();
    return c >= 0 && !dma(c).masked;
}

void arm();

void begin(const Xfer& x, double at) {
    S->x = x;
    S->left = x.len;
    S->active = true; S->paused = false; S->stalled = false;
    S->next = at;
    if (x.fmt == ADPCM) S->ad.bits = x.bits;
    S->dac.hold = false;
}

void finish_block(double at) {
    Xfer& x = S->x;
    raise(x.fmt == PCM16 ? 2 : 1);
    if (S->has_q) {
        S->has_q = false;
        Xfer q = S->queued;
        begin(q, at);
    } else if (x.loop) {
        if (x.legacy) x.len = S->block;
        x.ref = false;
        S->left = x.len;
    } else {
        S->active = false;
        S->dac.idle_since = frame_at(u64(at));
    }
}

inline float s8f(u8 b, bool sign) { return float(sign ? s8(b) : int(b) - 128) * 256.f; }

void emit(double at, float v) {
    if (S->x.stereo) {
        if (!S->odd) { S->half = v; S->odd = true; return; }
        S->odd = false;
        if (live) S->dac.ramp(frame_at(u64(at)), S->half, v);
    } else if (live) S->dac.ramp(frame_at(u64(at)), v, v);
}

void run(double now) {
    if (!S->active || S->paused || S->inside) return;
    S->inside = true;
    u8 buf[4096];
    int guard = 0;
    while (S->active && !S->paused && S->next <= now && guard++ < 4096) {
        Xfer& x = S->x;
        double per = unit_ns();
        if (!dma_ready()) { S->stalled = true; break; }
        if (S->stalled) { S->stalled = false; S->next = now; }
        u32 n = u32(std::min((now - S->next) / per + 1, 1e6));
        n = std::min(n, S->left);
        if (x.fmt == SILENCE) {
            S->next += n * per; S->left -= n;
            if (live) S->dac.ramp(frame_at(u64(S->next - per)), 0, 0);
        } else {
            int w = x.fmt == PCM16 ? 2 : 1;
            n = std::min<u32>(n, sizeof buf / w);
            int c = chan();
            u32 got;
            if (x.rec) {
                for (u32 i = 0; i < n; i++) {
                    if (w == 2) { buf[2 * i] = 0; buf[2 * i + 1] = x.sign ? 0 : 0x80; }
                    else buf[i] = x.sign ? 0 : 0x80;
                }
                got = dma_write(c, buf, n * w) / w;
            } else {
                got = dma_read(c, buf, n * w) / w;
            }
            got = std::min(got, n);
            dma(c).tc = false;
            if (!got) { S->stalled = true; break; }
            for (u32 i = 0; i < got; i++) {
                double at = S->next;
                S->next += per;
                if (x.rec) continue;
                switch (x.fmt) {
                    case PCM8: emit(at, s8f(buf[i], x.sign)); break;
                    case PCM16: {
                        u16 v = buf[2 * i] | buf[2 * i + 1] << 8;
                        emit(at, float(x.sign ? s16(v) : int(v) - 32768));
                        break;
                    }
                    case ADPCM: {
                        if (x.ref) { x.ref = false; S->ad.start(buf[i]); emit(at, s8f(buf[i], false)); break; }
                        u8 o[4];
                        int k = S->ad.decode(buf[i], o);
                        if (live) for (int j = 0; j < k; j++) emit(at + j * per / k, s8f(o[j], false));
                        break;
                    }
                    default: break;
                }
            }
            S->left -= got;
        }
        if (!S->left) finish_block(S->next);
    }
    S->inside = false;
}

void on_timer() {
    sync();
    run(double(emu_ns()));
    arm();
}

void arm() {
    S->t.cancel();
    if (!S->active || S->paused) return;
    double now = double(emu_ns());
    if (S->stalled || !dma_ready()) { S->t.start(250000, on_timer); return; }
    double end = S->next + (S->left - 1) * unit_ns();
    double d = std::clamp(end - now, 0.0, 2e6);
    S->t.start(u64(d) + 1, on_timer);
}

void e2_try() {
    if (!S->e2_wait || S->dma8 < 0 || dma(S->dma8).masked) return;
    u8 v = u8(S->e2);
    S->inside = true;
    if (dma_write(S->dma8, &v, 1)) S->e2_wait = false;
    S->inside = false;
}
Timer e2_t;
void e2_poll(int tries) {
    e2_try();
    if (S->e2_wait && tries > 0) e2_t.start(200000, [tries] { e2_poll(tries - 1); });
}

void dma_changed(int c) {
    if (!S || S->inside) return;
    if (c == S->dma8 && S->e2_wait) e2_try();
    if (S->active && !S->paused && S->x.fmt != SILENCE && c == chan()) {
        if (S->stalled && dma_ready()) { S->stalled = false; S->next = double(emu_ns()); }
        else if (!dma_ready()) S->stalled = true;
        arm();
    }
}

void start(Xfer x) {
    stats.sb_blocks++;
    double now = double(emu_ns());
    if (trace > 1 || (trace && stats.sb_blocks < 20)) logf("sb: start fmt=%d %s %s %s %.0fHz len=%u dma=%d%s%s", x.fmt, x.stereo ? "st" : "mono", x.sign ? "s" : "u",
                    x.loop ? "auto" : "single", S->rate, x.len, x.fmt == PCM16 && S->dma16 >= 0 ? S->dma16 : S->dma8,
                    x.high ? " high" : "", x.rec ? " rec" : "");
    ack_all();
    // A single-cycle block issued during auto-init playback follows the current block seamlessly.
    if (S->active && !S->paused && !S->stalled && S->x.loop && !x.loop && S->x.same(x) && x.fmt != SILENCE && S->x.legacy == x.legacy) {
        S->queued = x; S->has_q = true;
        S->x.loop = false;
        return;
    }
    S->has_q = false;
    S->odd = false;
    if (live) S->dac.idle(frame_at(u64(now)));
    begin(x, now);
    S->next = now + unit_ns();
    if (!dma_ready()) S->stalled = true;
    arm();
}

void set_rate(double r) {
    if (r <= 0) return;
    S->rate = r;
    if (S->active) arm();
}

// ---------------- DSP ----------------
void put(u8 v) { if (S->fifo.size() < 128) S->fifo.push_back(v); }
void reply(std::initializer_list<u8> v) { S->fifo.clear(); for (u8 b : v) put(b); }

void dsp_reset() {
    STRACE("sb: reset");
    S->t.cancel(); S->irq_t.cancel(); e2_t.cancel();
    ack_all();
    S->active = S->paused = S->has_q = S->stalled = false;
    S->need = S->got = 0;
    S->fifo.clear();
    S->uart = false;
    S->e2 = 0xaa; S->e2n = 0; S->e2_wait = false;
    S->odd = false;
    S->dac.idle_since = frame_at(emu_ns());
}

int nargs(u8 c) {
    switch (c) {
        case 0x04: case 0x08: case 0x0f: case 0x10: case 0x38: case 0x40: case 0xe0: case 0xe2: case 0xe4: case 0xf9: return 1;
        case 0x05: case 0x0e: case 0x14: case 0x15: case 0x16: case 0x17: case 0x24:
        case 0x41: case 0x42: case 0x48: case 0x74: case 0x75: case 0x76: case 0x77: case 0x80: return 2;
    }
    return c >= 0xb0 && c <= 0xcf ? 3 : 0;
}

void legacy(Fmt f, bool loop, u32 len, int bits = 0, bool ref = false, bool high = false, bool rec = false) {
    Xfer x;
    x.fmt = f; x.loop = loop; x.len = loop ? S->block : len; x.bits = bits; x.ref = ref; x.high = high; x.rec = rec;
    x.stereo = f == PCM8 && S->pro_stereo && !rec;
    start(x);
}

void command() {
    u8 c = S->cmd; const u8* a = S->arg;
    u32 len = (a[0] | a[1] << 8) + 1;
    if (trace && c != 0x10 && c != 0x38 && (trace > 1 || ++S->logged < 200)) logf("sb: cmd %02x %02x %02x %02x", c, a[0], a[1], a[2]);
    if (c >= 0xb0 && c <= 0xcf) {
        Xfer x;
        x.fmt = c < 0xc0 ? PCM16 : PCM8;
        x.rec = c & 8; x.loop = c & 4;
        x.stereo = a[0] & 0x20; x.sign = a[0] & 0x10;
        x.len = (a[1] | a[2] << 8) + 1;
        x.legacy = false;
        start(x);
        return;
    }
    switch (c) {
        case 0x04: S->asp_init = (a[0] & 0xf1) == 0xf1; break;
        case 0x05: break;
        case 0x08: if (a[0] == 3) reply({0x18}); break;
        case 0x0e: S->asp[a[0]] = a[1]; break;
        case 0x0f:
            if (S->asp_init && a[0] == 0x83) S->asp[0x83] ^= 0xff;
            reply({S->asp[a[0]]});
            break;
        case 0x10:
            stats.dac_writes++;
            if (live && !(S->active && !S->paused)) {
                double p = frame_at(emu_ns());
                Dac& d = S->dac;
                d.idle(p);
                d.l = d.r = s8f(a[0], false);
                d.hold = true; d.idle_since = p;
            }
            break;
        case 0x14: case 0x15: legacy(PCM8, false, len); break;
        case 0x16: case 0x17: legacy(ADPCM, false, len, 2, c & 1); break;
        case 0x1c: legacy(PCM8, true, 0); break;
        case 0x1f: legacy(ADPCM, true, 0, 2, true); break;
        case 0x20: reply({0x80}); break;
        case 0x24: legacy(PCM8, false, len, 0, false, false, true); break;
        case 0x2c: legacy(PCM8, true, 0, 0, false, false, true); break;
        case 0x30: case 0x31: break;
        case 0x34: case 0x35: case 0x36: case 0x37: S->uart = true; break;
        case 0x38: midi_byte(a[0]); break;
        case 0x40: set_rate(1000000.0 / (256 - a[0])); break;
        case 0x41: case 0x42: set_rate(a[0] << 8 | a[1]); break;
        case 0x48: S->block = len; break;
        case 0x74: case 0x75: legacy(ADPCM, false, len, 4, c & 1); break;
        case 0x76: case 0x77: legacy(ADPCM, false, len, 3, c & 1); break;
        case 0x7d: legacy(ADPCM, true, 0, 4, true); break;
        case 0x7f: legacy(ADPCM, true, 0, 3, true); break;
        case 0x80: legacy(SILENCE, false, len); break;
        case 0x90: legacy(PCM8, true, 0, 0, false, true); break;
        case 0x91: legacy(PCM8, false, S->block, 0, false, true); break;
        case 0x98: legacy(PCM8, true, 0, 0, false, true, true); break;
        case 0x99: legacy(PCM8, false, S->block, 0, false, true, true); break;
        case 0xa0: case 0xa8: break;
        case 0xd0: case 0xd5:
            if (S->active && !S->paused) { S->paused = true; S->t.cancel(); S->dac.idle_since = frame_at(emu_ns()); }
            break;
        case 0xd4: case 0xd6:
            if (S->active && S->paused) {
                S->paused = false;
                S->next = double(emu_ns()) + unit_ns();
                if (live) S->dac.idle(frame_at(emu_ns()));
                arm();
            }
            break;
        case 0xd1: S->speaker = true; break;
        case 0xd3: S->speaker = false; break;
        case 0xd8: reply({u8(S->speaker ? 0xff : 0)}); break;
        case 0xd9: case 0xda: S->x.loop = false; break;
        case 0xe0: reply({u8(~a[0])}); break;
        case 0xe1: reply({4, 5}); break;
        case 0xe2: {
            // DMA identification: each set input bit adds or subtracts its weight, by a pattern that rotates per call.
            static const u8 negm[4] = {0x96, 0xa5, 0x69, 0x5a};
                    int k = S->e2n++ & 3;
            for (int i = 0; i < 8; i++) if (a[0] >> i & 1) S->e2 += (negm[k] >> i & 1) ? -(1 << i) : (1 << i);
            S->e2 = (S->e2 + negm[k]) & 0xff;
            S->e2_wait = true;
            e2_poll(5000);
            break;
        }
        case 0xe3:
            S->fifo.clear();
            for (char ch : "COPYRIGHT (C) CREATIVE TECHNOLOGY LTD, 1992.") put(u8(ch));
            break;
        case 0xe4: S->test = a[0]; break;
        case 0xe8: reply({S->test}); break;
        case 0xf2: S->irq_t.start(10000, [] { raise(1); }); break;
        case 0xf3: S->irq_t.start(10000, [] { raise(2); }); break;
        case 0xf8: reply({0}); break;
        case 0xf9:
            switch (a[0]) {
                case 0x0e: reply({0xff}); break;
                case 0x0f: reply({0x07}); break;
                case 0x37: reply({0x38}); break;
                default: reply({0});
            }
            break;
        case 0xfb: reply({u8((S->active && !S->paused ? (S->x.fmt == PCM16 ? 4 : 1) : 0))}); break;
        default: STRACE("sb: unknown DSP command %02x", c);
    }
}

void dsp_write(u8 v) {
    if (S->uart) { midi_byte(v); return; }
    if (!S->need) {
        S->cmd = v; S->need = nargs(v); S->got = 0;
        memset(S->arg, 0, sizeof S->arg);
        if (S->need) return;
    } else {
        S->arg[S->got++] = v;
        if (S->got < S->need) return;
        S->need = 0;
    }
    if (S->cmd != 0x10 && S->cmd != 0x38) sync();
    command();
}

// ---------------- mixer ----------------
// The CT1745 steps 2 dB. Programs written for the SB Pro expect its gentler ~1 dB steps
// (Wolf3D pans with them), so levels set through the old registers follow that curve.
float level(int v, bool pro = false) {
    if (v <= 0) return 0.f;
    return powf(10.f, (v - 31) * (pro ? 1.f : 2.f) / 20.f);
}

void apply_mix() {
    auto m = [](int s, int i) { return level(S->vol[s][i], S->pro[s]); };
    auto g = [&](int s, int i) { return m(V_MASTER, i) * m(s, i); };
    auto og = [](int i) { return float(1 << ((S->mreg[0x41 + i] >> 6) & 3)); };
    float o0 = std::min(og(0), 2.f), o1 = std::min(og(1), 2.f);  // capped: the real +18 dB only clips
    set_gain(SRC_DAC, g(V_DAC, 0) * o0, g(V_DAC, 1) * o1);
    set_gain(SRC_FM, g(V_FM, 0) * o0, g(V_FM, 1) * o1);
    set_gain(SRC_MIDI, g(V_FM, 0), g(V_FM, 1));
    static const float spk[4] = {0.5f, 0.7f, 1.0f, 1.4f};
    float sp = spk[S->mreg[0x3b] >> 6];
    set_gain(SRC_SPK, sp * m(V_MASTER, 0), sp * m(V_MASTER, 1));
    cd_audio_gain(g(V_CD, 0), g(V_CD, 1));
}

void mix_reset() {
    memset(S->mreg, 0, sizeof S->mreg);
    for (int i = 0; i < 5; i++) S->vol[i][0] = S->vol[i][1] = i == V_LINE ? 0 : 31;
    memset(S->pro, 0, sizeof S->pro);
    S->mic = 0;
    S->mreg[0x3b] = 0x80;
    S->mreg[0x3c] = 0x1f; S->mreg[0x3d] = 0x15; S->mreg[0x3e] = 0x0b;
    for (int i = 0x44; i <= 0x47; i++) S->mreg[i] = 0x80;
    S->pro_stereo = false;
    apply_mix();
}

int pro_reg(u8 r) {
    switch (r) { case 0x22: return V_MASTER; case 0x04: return V_DAC; case 0x26: return V_FM; case 0x28: return V_CD; case 0x2e: return V_LINE; }
    return -1;
}
int old_reg(u8 r) { return r == 2 ? V_MASTER : r == 6 ? V_FM : r == 8 ? V_CD : -1; }
u8 from4(int n) { return n ? u8(n * 2 + 1) : 0; }

void mix_write(u8 v) {
    u8 r = S->idx;
    if (trace > 1 || (trace && ++S->logged < 200)) logf("sb: mix %02x=%02x", r, v);
    sync();
    if (r == 0) { mix_reset(); return; }
    if (int s = pro_reg(r); s >= 0) { S->vol[s][0] = from4(v >> 4); S->vol[s][1] = from4(v & 15); S->pro[s] = true; }
    else if (int s = old_reg(r); s >= 0) { S->vol[s][0] = S->vol[s][1] = from4(v & 15); S->pro[s] = true; }
    else if (r == 0x0a) S->mic = (v & 7) << 2;
    else if (r == 0x0e) {
        S->pro_stereo = v & 2;
        S->mreg[r] = v;
        if (S->active && S->x.legacy && S->x.fmt == PCM8 && !S->x.rec && S->x.stereo != S->pro_stereo) {
            S->x.stereo = S->pro_stereo; S->odd = false;
            arm();
        }
        return;
    }
    else if (r >= 0x30 && r <= 0x39) { S->vol[(r - 0x30) / 2][r & 1] = v >> 3; S->pro[(r - 0x30) / 2] = false; }
    else if (r == 0x3a) S->mic = v >> 3;
    else if (r == 0x80) {
        ack_all();
        S->irq = v & 1 ? 9 : v & 2 ? 5 : v & 4 ? 7 : v & 8 ? 10 : -1;
        return;
    } else if (r == 0x81) {
        S->dma8 = v & 1 ? 0 : v & 2 ? 1 : v & 8 ? 3 : -1;
        S->dma16 = v & 0x20 ? 5 : v & 0x40 ? 6 : v & 0x80 ? 7 : -1;
        return;
    } else S->mreg[r] = v;
    apply_mix();
}

u8 mix_read() {
    u8 r = S->idx;
    if (int s = pro_reg(r); s >= 0) return (S->vol[s][0] >> 1) << 4 | S->vol[s][1] >> 1;
    if (int s = old_reg(r); s >= 0) return (S->vol[s][0] >> 1) & 0x0e;
    if (r >= 0x30 && r <= 0x39) return S->vol[(r - 0x30) / 2][r & 1] << 3;
    switch (r) {
        case 0x00: return 0;
        case 0x0a: return S->mic >> 2;
        case 0x0c: return S->mreg[r];
        case 0x0e: return 0x11 | (S->pro_stereo ? 2 : 0) | (S->mreg[r] & 0x20);
        case 0x3a: return S->mic << 3;
        case 0x80: return S->irq == 9 ? 1 : S->irq == 5 ? 2 : S->irq == 7 ? 4 : S->irq == 10 ? 8 : 0;
        case 0x81: return (S->dma8 >= 0 ? 1 << S->dma8 : 0) | (S->dma16 >= 0 ? 1 << S->dma16 : 0);
        case 0x82: sync(); return 0x20 | S->pend;
    }
    if (r >= 0x3b && r <= 0x47) return S->mreg[r];
    return 0x0a;
}

u8 sb_in(u16 p) {
    switch (p & 15) {
        case 0x0: case 0x1: case 0x2: case 0x3: return opl_in(p & 3);
        case 0x8: case 0x9: return opl_in(p & 1);
        case 0x4: return S->idx;
        case 0x5: return mix_read();
        case 0xa:
            if (!S->fifo.empty()) { S->last = S->fifo.front(); S->fifo.pop_front(); }
            return S->last;
        case 0xc:
            if (S->in_reset) return 0xff;
            return 0x7f;
        case 0xe:
            if (S->active) sync();
            ack(1);
            return S->fifo.empty() ? 0x7f : 0xff;
        case 0xf:
            if (S->active) sync();
            ack(2);
            return 0xff;
    }
    return 0xff;
}

void sb_out(u16 p, u8 v) {
    switch (p & 15) {
        case 0x0: case 0x1: case 0x2: case 0x3: opl_out(p & 3, v); break;
        case 0x8: case 0x9: opl_out(p & 1, v); break;
        case 0x4: S->idx = v; break;
        case 0x5: mix_write(v); break;
        case 0x6:
            if (v & 1) {
                if (!S->in_reset) { sync(); dsp_reset(); S->in_reset = true; }
            } else if (S->in_reset) {
                S->in_reset = false;
                reply({0xaa});
            }
            break;
        case 0xc: dsp_write(v); break;
    }
}

}  // namespace

void sb_sync(u64 now) {
    if (S && S->active) run(double(now));
}

void sb_render(u64 from, u64 to) {
    if (!S) return;
    Dac& d = S->dac;
    bool playing = S->active && !S->paused && !S->stalled && !S->x.rec;
    if (!playing) d.idle(double(to));
    else if (double(to) - d.pos > 100) { d.catchup(); d.flat(double(to) - 64, d.l, d.r); }
}

void sb_init() {
    if (S) { S->t.cancel(); S->irq_t.cancel(); e2_t.cancel(); delete S; }
    S = new SB;
    mix_reset();
    ports(0x220, 16, sb_in, sb_out);
    ports(0x388, 4, [](u16 p) { return opl_in(p & 3); }, [](u16 p, u8 v) { opl_out(p & 3, v); });
    for (int c : {0, 1, 3, 5, 6, 7}) dma_on_change(c, [c] { dma_changed(c); });
}

}  // namespace snd
}  // namespace dos
