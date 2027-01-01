// Yamaha YM3812 (OPL2) / YMF262 (OPL3) FM synthesizer.
// Operators work in the log domain like the chip: a log-sine table plus envelope attenuation,
// converted back to linear through an exponent table. Runs at the native 49716 Hz.
#include "dsnd.h"

namespace dos {
namespace snd {

namespace {

constexpr u16 MUTE = 0x2000, NEG = 0x8000;
struct Tables {
    u16 wave[8][1024];
    u16 expo[256];
    u32 rate[64];  // envelope increments per sample, 16.16
    u8 ksl[16];
    Tables() {
        u16 ls[256];
        for (int i = 0; i < 256; i++) {
            ls[i] = u16(lround(-log2(sin((i + 0.5) * M_PI / 512)) * 256));
            expo[i] = u16(lround(exp2(-i / 256.0) * 4096) - 2) & ~1;
            if (expo[i] > 4094) expo[i] = 4094;
        }
        auto half = [&](int p) { return ls[(p & 256) ? 255 - (p & 255) : (p & 255)]; };  // p in 0..511
        for (int p = 0; p < 1024; p++) {
            int h = p & 511, q = p & 255;
            u16 sgn = p & 512 ? NEG : 0;
            int d = (p * 2) & 511;
            wave[0][p] = half(h) | sgn;
            wave[1][p] = p < 512 ? half(h) : MUTE;
            wave[2][p] = half(h);
            wave[3][p] = h < 256 ? ls[q] : MUTE;
            wave[4][p] = p < 512 ? u16(half(d) | (p >= 256 ? NEG : 0)) : MUTE;
            wave[5][p] = p < 512 ? half(d) : MUTE;
            wave[6][p] = sgn;
            wave[7][p] = u16((p < 512 ? h : 511 - h) * 8) | sgn;
        }
        for (int r = 0; r < 64; r++) {
            // Rate 48 moves half a step per sample; every 4 doubles the speed.
            double s = 0.5 * exp2((r >> 2) - 12) * (1 + (r & 3) * 0.25);
            if (r >= 60) s = 4;
            rate[r] = u32(s * 65536 + 0.5);
        }
        // Key scale level at 6 dB/octave in the top octave, 0.75 dB units.
        ksl[0] = 0;
        for (int i = 1; i < 16; i++) ksl[i] = u8(lround(64 + 8 * log2(i / 16.0)));
    }
};
const Tables& T() { static const Tables* t = new Tables; return *t; }

const u8 MULT2[16] = {1, 2, 4, 6, 8, 10, 12, 14, 16, 18, 20, 20, 24, 24, 30, 30};

inline int lin(u16 w, int att) {
    int a = (w & 0x3fff) + att * 8;
    int v = a >= 13 * 256 ? 0 : T().expo[a & 255] >> (a >> 8);
    return w & NEG ? -v : v;
}

}  // namespace

int Opl::wave_at(int w, int phase, int att) { return lin(T().wave[w & 7][phase & 1023], att); }

void Opl::reset(bool is_opl3) {
    *this = Opl();
    opl3 = is_opl3;
    T();
    for (int c = 0; c < 18; c++) tune(c);
}

void Opl::rates(int c, Op& o) {
    const Ch& k = src(c);
    int kcode = k.block * 2 + ((k.fnum >> (nts ? 8 : 9)) & 1);
    int ks = o.ksr ? kcode : kcode >> 2;
    auto R = [&](int r) { return r ? std::min(63, r * 4 + ks) : 0; };
    const u32* tab = T().rate;
    int a = R(o.ar);
    o.instant = a >= 60;
    o.rate[ATTACK] = a ? tab[a] : 0;
    o.rate[DECAY] = o.dr ? tab[R(o.dr)] : 0;
    o.rate[RELEASE] = o.rr ? tab[R(o.rr)] : 0;
    o.rate[SUSTAIN] = o.egt ? 0 : o.rate[RELEASE];
    int kl = std::max(0, (T().ksl[k.fnum >> 6] - 8 * (8 - k.block)) * 4);
    static const int sh[4] = {8, 1, 2, 0};  // off, 3, 1.5, 6 dB/oct
    o.att = o.tl * 4 + (kl >> sh[o.ksl]);
}

void Opl::tune(int c) {
    const Ch& k = src(c);
    for (int i = 0; i < 2; i++) {
        Op& o = op[opi(c, i)];
        int f = k.fnum;
        if (o.vib) {
            int d = f >> 7;
            switch (vibpos & 3) { case 0: d = 0; break; case 2: break; default: d >>= 1; }
            if (!(bd & 0x40)) d >>= 1;
            f += vibpos & 4 ? -d : d;
        }
        o.inc = u32(((f << k.block) >> 1) * MULT2[o.mult]) >> 1;
        rates(c, o);
    }
    if (ch[c].pair == 1) tune(c + 3);
}

void Opl::setkey(Op& o, int bit, bool on) {
    u8 was = o.key;
    o.key = on ? o.key | bit : o.key & ~bit;
    if (!was && o.key) {
        o.phase = 0; o.acc = 0;
        o.st = ATTACK;
        if (o.instant) { o.env = 0; o.st = DECAY; }
        any = true; stats.fm_notes++;
    } else if (was && !o.key) {
        o.st = RELEASE;
    }
}

void Opl::apply_key(int c) {
    if (ch[c].pair == 2) return;
    bool on = ch[c].keyon;
    for (int i = 0; i < 2; i++) {
        setkey(op[opi(c, i)], 1, on);
        if (ch[c].pair == 1) setkey(op[opi(c + 3, i)], 1, on);
    }
}

void Opl::set_four(u8 v) {
    four = v & 0x3f;
    for (int b = 0; b < 6; b++) {
        int c = b < 3 ? b : b + 6;
        bool on = four >> b & 1;
        if (on == (ch[c].pair == 1)) continue;
        ch[c].pair = on ? 1 : 0;
        ch[c + 3].pair = on ? 2 : 0;
        tune(c); tune(c + 3);
        apply_key(c); apply_key(c + 3);
    }
}

void Opl::rhythm(u8 v) {
    bd = v;
    u8 d = v & 0x20 ? v : 0;
    setkey(op[opi(6, 0)], 2, d & 0x10); setkey(op[opi(6, 1)], 2, d & 0x10);
    setkey(op[opi(7, 1)], 2, d & 0x08);
    setkey(op[opi(8, 0)], 2, d & 0x04);
    setkey(op[opi(8, 1)], 2, d & 0x02);
    setkey(op[opi(7, 0)], 2, d & 0x01);
    for (int c = 0; c < 18; c++) if (ch[c].pair != 2) tune(c);
}

void Opl::waves() {
    for (Op& o : op) o.wave = !opl3 ? (wse ? o.wsel & 3 : 0) : newm ? o.wsel & 7 : o.wsel & 3;
}

void Opl::write(int reg, u8 v) {
    int bank = (reg >> 8) & 1, r = reg & 0xff;
    if (bank && !opl3) bank = 0;
    if (r < 0x20) {
        if (bank) {
            if (r == 4) set_four(v);
            else if (r == 5) {
                newm = v & 1;
                if (!newm) for (Ch& c : ch) c.pan = 3;
                waves();
            }
        } else if (r == 1) { wse = v & 0x20; waves(); }
        else if (r == 8) { nts = v & 0x40; for (int c = 0; c < 18; c++) if (ch[c].pair != 2) tune(c); }
        return;
    }
    if (r == 0xbd && !bank) { rhythm(v); return; }
    if (r >= 0xa0 && r < 0xe0) {
        int n = r & 15;
        if (n > 8 || r >= 0xd0) return;
        int c = bank * 9 + n;
        Ch& k = ch[c];
        switch (r & 0xf0) {
            case 0xa0: k.fnum = (k.fnum & 0x300) | v; if (k.pair != 2) tune(c); break;
            case 0xb0:
                k.fnum = (k.fnum & 0xff) | (v & 3) << 8;
                k.block = (v >> 2) & 7;
                k.keyon = v & 0x20;
                if (k.pair != 2) { tune(c); apply_key(c); }
                break;
            case 0xc0:
                k.con = v & 1; k.fb = (v >> 1) & 7;
                k.pan = newm ? (v >> 4) & 3 : 3;
                break;
        }
        return;
    }
    int n = r & 31;
    if (n > 0x15 || (n & 7) > 5) return;
    int c = bank * 9 + (n >> 3) * 3 + (n & 7) % 3;
    Op& o = op[opi(c, (n & 7) / 3)];
    switch (r & 0xe0) {
        case 0x20: o.am = v >> 7; o.vib = (v >> 6) & 1; o.egt = (v >> 5) & 1; o.ksr = (v >> 4) & 1; o.mult = v & 15; break;
        case 0x40: o.ksl = v >> 6; o.tl = v & 63; break;
        case 0x60: o.ar = v >> 4; o.dr = v & 15; break;
        case 0x80: o.sl = v >> 4; o.rr = v & 15; break;
        case 0xe0: o.wsel = v & 7; o.wave = !opl3 ? (wse ? o.wsel & 3 : 0) : newm ? o.wsel : o.wsel & 3; return;
    }
    tune(c);
}

void Opl::step(Op& o) {
    if (o.st == DECAY && o.env >= (o.sl == 15 ? 496 : o.sl * 16)) { o.st = SUSTAIN; }
    if (o.st == ATTACK && o.instant) { o.env = 0; o.st = DECAY; return; }
    u32 r = o.rate[o.st];
    if (!r) return;
    o.acc += r;
    int n = o.acc >> 16;
    if (!n) return;
    o.acc &= 0xffff;
    if (o.st == ATTACK) {
        // Exponential approach: each event removes a sixteenth of the remaining attenuation.
        if (r > 0x8000) {
            // Fast attacks take bigger strides on every other sample.
            o.acc += n << 16;
            int stride = r >= 0x20000 ? 4 : r >= 0x10000 ? 2 : 1;
            if ((o.acc >> 16) >= u32(stride)) {
                o.acc -= stride << 16;
                o.env -= (o.env * stride >> 4) + 1;
            }
        } else {
            o.env -= (o.env >> 4) + 1;
        }
        if (o.env <= 0) { o.env = 0; o.st = DECAY; o.acc = 0; }
    } else {
        o.env += n;
        if (o.env >= 0x1f8) o.env = 511;
    }
}

int Opl::run(Op& o, int mod, int ph) {
    o.prev = o.out;
    if (o.silent()) { o.out = 0; o.phase += o.inc; return 0; }
    step(o);
    int a = o.env + o.att + (o.am ? trem : 0);
    int p = ph >= 0 ? ph : int(o.phase >> 9) + mod;
    o.phase += o.inc;
    o.out = a >= 511 ? 0 : lin(T().wave[o.wave][p & 1023], a);
    return o.out;
}

void Opl::gen(int& l, int& r) {
    l = r = 0;
    clock++;
    if ((clock & 63) == 0) {
        int t = (clock >> 6) % 210;
        if (t > 105) t = 210 - t;
        trem = t >> (bd & 0x80 ? 2 : 4);
    }
    if ((clock & 1023) == 0) {
        vibpos = (vibpos + 1) & 7;
        for (int c = 0; c < 18; c++)
            if (ch[c].pair != 2 && (op[c * 2].vib | op[c * 2 + 1].vib | (ch[c].pair ? op[c * 2 + 6].vib | op[c * 2 + 7].vib : 0))) tune(c);
    }
    if (!any) return;
    bool active = false;
    bool drums = bd & 0x20;
    int nch = opl3 ? 18 : 9;
    for (int c = 0; c < nch; c++) {
        Ch& k = ch[c];
        if (k.pair == 2 || (drums && c >= 6 && c <= 8)) continue;
        Op &a = op[c * 2], &b = op[c * 2 + 1];
        if (k.pair == 1) {
            Op &d = op[c * 2 + 6], &e = op[c * 2 + 7];
            if (a.silent() && b.silent() && d.silent() && e.silent()) { a.out = a.prev = b.out = d.out = e.out = 0; continue; }
            active = true;
            Ch& k2 = ch[c + 3];
            int v1 = run(a, fbmod(a, k.fb)), v2, v3, v4, s;
            switch (k.con << 1 | k2.con) {
                case 0: v2 = run(b, v1); v3 = run(d, v2); s = run(e, v3); break;              // 1>2>3>4
                case 1: v2 = run(b, v1); v3 = run(d, 0); s = v2 + run(e, v3); break;          // 1>2 + 3>4
                case 2: v2 = run(b, 0); v3 = run(d, v2); s = v1 + run(e, v3); break;          // 1 + 2>3>4
                default: v2 = run(b, 0); v3 = run(d, v2); v4 = run(e, 0); s = v1 + v3 + v4;   // 1 + 2>3 + 4
            }
            out(k2.pan ? k2 : k, s, l, r);
            continue;
        }
        if (a.silent() && b.silent()) { a.out = a.prev = b.out = 0; continue; }
        active = true;
        int v1 = run(a, fbmod(a, k.fb));
        out(k, k.con ? v1 + run(b, 0) : run(b, v1), l, r);
    }
    if (drums) {
        Op *o = &op[12];  // 0,1 bass; 2 hat; 3 snare; 4 tom; 5 cymbal
        bool quiet = true;
        for (int i = 0; i < 6; i++) if (!o[i].silent()) quiet = false;
        if (quiet) {
            for (int i = 0; i < 6; i++) { o[i].out = o[i].prev = 0; o[i].phase += o[i].inc; }
        } else {
            active = true;
            int m = run(o[0], fbmod(o[0], ch[6].fb));
            out(ch[6], 2 * run(o[1], ch[6].con ? 0 : m), l, r);
            auto nz = [&] { u32 b = (noise ^ (noise >> 14)) & 1; noise = (noise >> 1) | b << 22; return int(noise & 1); };
            int n1 = nz(); nz(); nz(); int n2 = nz();
            int hp = (o[2].phase >> 9) & 1023, cp = (o[5].phase >> 9) & 1023;
            auto bit = [](int v, int i) { return (v >> i) & 1; };
            int x = (bit(hp, 2) ^ bit(hp, 7)) | (bit(hp, 3) ^ bit(cp, 5)) | (bit(cp, 3) ^ bit(cp, 5));
            int hat = (x << 9) | ((x ^ n1) ? 0xd0 : 0x34);
            int sn = (bit(hp, 8) << 9) | ((bit(hp, 8) ^ n2) << 8);
            int cym = (x << 9) | 0x80;
            int h = run(o[2], 0, hat), s = run(o[3], 0, sn);
            int t = run(o[4], 0), y = run(o[5], 0, cym);
            out(ch[7], 2 * (h + s), l, r);
            out(ch[8], 2 * (t + y), l, r);
        }
    }
    any = active;
    l = std::clamp(l, -32768, 32767);
    r = std::clamp(r, -32768, 32767);
}

// ---------------- device wrapper: ports, timers, resampling ----------------
namespace {

// Timer time is emulated time, except that every status poll since the start counts for at least
// 1 us: detection loops delay by reading the port, which costs next to nothing on a fast CPU.
struct OplTimer {
    u64 tick;
    u8 preset = 0;
    bool run = false;
    u64 t0 = 0, polls = 0, due = 0;
    u64 now() const { return std::max(emu_ns() - t0, polls * 1000); }
    u64 period() const { return (256 - preset) * tick; }
};

constexpr int TAPS = 8, PHASES = 64;
struct Dev {
    Opl chip;
    int index = 0;
    OplTimer t[2] = {{80000}, {320000}};
    u8 flags = 0, mask = 0;
    float hist[2][TAPS * 2] = {};
    int hpos = 0;
    double frac = 0;
    float fir[PHASES][TAPS];
    int idle = 0;
};
Dev* D;

void poll_timers() {
    for (int i = 0; i < 2; i++) {
        OplTimer& t = D->t[i];
        if (!t.run) continue;
        u64 n = t.now();
        if (n < t.due) continue;
        t.due += ((n - t.due) / t.period() + 1) * t.period();
        u8 f = i ? 0x20 : 0x40;
        if (!(D->mask & f)) D->flags |= f;
    }
}

}  // namespace

void opl_init() {
    delete D;
    D = new Dev;
    const char* e = getenv("W98_OPL");
    D->chip.reset(!(e && atoi(e) == 2));
    // Windowed-sinc interpolator for 49716 -> 44100.
    for (int p = 0; p < PHASES; p++) {
        double sum = 0, w[TAPS];
        for (int i = 0; i < TAPS; i++) {
            double x = (i - (TAPS / 2 - 1)) - double(p) / PHASES;
            double fc = 0.86, s = fabs(x) < 1e-9 ? fc : sin(M_PI * fc * x) / (M_PI * x);
            double win = 0.5 + 0.5 * cos(M_PI * x / (TAPS / 2));
            w[i] = s * std::max(win, 0.0); sum += w[i];
        }
        for (int i = 0; i < TAPS; i++) D->fir[p][i] = float(w[i] / sum);
    }
}

u8 opl_in(int port) {
    if (port & 1) return 0xff;
    for (auto& t : D->t) if (t.run) t.polls++;
    poll_timers();
    u8 s = D->flags ? D->flags | 0x80 : 0;
    return D->chip.opl3 ? s : s | 0x06;
}

void opl_out(int port, u8 v) {
    if (!(port & 1)) {
        D->index = v | ((port & 2) && D->chip.opl3 ? 0x100 : 0);
        return;
    }
    int reg = D->index;
    if (reg >= 0x100 && !D->chip.newm && reg != 0x105) reg &= 0xff;
    if (trace > 2 || (trace > 1 && reg < 0x20) || (trace > 1 && reg == 0x104) || (trace > 1 && reg == 0x105)) logf("opl %03x=%02x", reg, v);
    switch (reg) {
        case 2: case 3: poll_timers(); D->t[reg - 2].preset = v; return;
        case 4:
            poll_timers();
            if (v & 0x80) { D->flags = 0; return; }
            D->mask = v & 0x60;
            D->flags &= ~D->mask;
            for (int i = 0; i < 2; i++) {
                OplTimer& t = D->t[i];
                bool on = v >> i & 1;
                if (on && !t.run) {
                    t.t0 = emu_ns(); t.polls = 0;
                    // The prescaler free-runs, so the first tick may land at once. Keen 4 counts on that:
                    // it waits only the 35 status reads that follow any register write.
                    t.due = t.preset == 0xff ? 0 : t.period() - t.tick / 2;
                }
                t.run = on;
            }
            return;
    }
    sync();
    D->chip.write(reg, v);
}

void opl_render(u64 from, u64 to) {
    if (!D) return;
    if (D->chip.any) D->idle = 0;
    else if (D->idle > 64) return;
    const double ratio = double(Opl::CLOCK) / RATE;
    float gl = gain[SRC_FM][0], gr = gain[SRC_FM][1];
    for (u64 f = from; f < to; f++) {
        D->frac += ratio;
        while (D->frac >= 1) {
            D->frac -= 1;
            int l, r;
            D->chip.gen(l, r);
            D->hpos = (D->hpos + 1) & (TAPS - 1);
            D->hist[0][D->hpos] = D->hist[0][D->hpos + TAPS] = float(l);
            D->hist[1][D->hpos] = D->hist[1][D->hpos + TAPS] = float(r);
        }
        if (!D->chip.any) D->idle++;
        float* o = frame(f);
        if (!o) continue;
        const float* w = D->fir[int(D->frac * PHASES) & (PHASES - 1)];
        const float *a = &D->hist[0][D->hpos + 1], *b = &D->hist[1][D->hpos + 1];
        float l = 0, r = 0;
        for (int i = 0; i < TAPS; i++) { l += a[i] * w[i]; r += b[i] * w[i]; }
        o[0] += l * gl; o[1] += r * gr;
    }
}

}  // namespace snd
}  // namespace dos
