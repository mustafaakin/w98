// Standalone tests for src/dos/dsnd* against a stub machine with a virtual clock.
#include "dos/dsnd.h"
#include <cstdarg>
#include <unistd.h>

using namespace dos;

static int fails, checks;
#define CHECK(x) do { checks++; if (!(x)) { fails++; fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #x); } } while (0)
#define NEAR(a, b, tol) do { checks++; double a_ = (a), b_ = (b); if (!(fabs(a_ - b_) <= (tol))) { fails++; fprintf(stderr, "%s:%d: %s = %g, want %g\n", __FILE__, __LINE__, #a, a_, b_); } } while (0)

// ---------------- runtime stubs ----------------
u8* MEM; Config cfg; bool g_verbose;
static u64 T = 1000000;
u64 now_us() { return T / 1000; }
void logf(const char* f, ...) { va_list ap; va_start(ap, f); vfprintf(stderr, f, ap); fputc('\n', stderr); va_end(ap); }
u32 galloc(u32) { return 0; }
void event_set(u32) {}
void post_message(u32, u32, u32, u32) {}
u32 api_find(const char*, const char*) { return 0; }
u32 guest_call(u32, std::initializer_list<u32>) { return 0; }
void thread_create_host(std::function<void()>) {}
bool sched_wait(std::function<bool()>, u32) { return false; }
static std::vector<std::function<void()>> ticks;
void on_tick(std::function<void()> f) { ticks.push_back(f); }
bool vfs_load(const std::string&, std::vector<u8>&) { return false; }
static AudioCb acb;
void host_audio_start(AudioCb cb) { acb = cb; }
namespace aud {
void dsound_tick(u64) {} void wave_tick(u64) {} void mci_tick(u64) {} void joy_tick(u64) {} void midi_tick(u64) {}
}

// ---------------- machine stubs ----------------
struct Port { std::function<u32(u16, int)> in; std::function<void(u16, u32, int)> out; };
static std::map<u16, Port> io;
struct Ev { u64 at; std::function<void()> fn; };
static std::map<u32, Ev> evs;
static u32 evid;
static std::vector<std::pair<int, u64>> irqs;
static bool line[16];
static Dma dmas[8];
static std::function<void()> dmacb[8];
static double pitf = 1000;
static float cdg[2];

namespace dos {
u8* RAM; u32 RAM_SIZE = 1 << 20;
void io_reg(u16 p, u16 n, std::function<u32(u16, int)> in, std::function<void(u16, u32, int)> out) { for (int i = 0; i < n; i++) io[p + i] = {in, out}; }
u32 io_in(u16 p, int n) { auto i = io.find(p); return i == io.end() ? 0xff : i->second.in(p, n); }
void io_out(u16 p, u32 v, int n) { auto i = io.find(p); if (i != io.end()) i->second.out(p, v, n); }
void irq_raise(int n) { line[n] = true; irqs.push_back({n, T}); }
void irq_lower(int n) { line[n] = false; }
u64 emu_ns() { return T; }
u32 sched(u64 ns, std::function<void()> fn) { evs[++evid] = {T + ns, fn}; return evid; }
void sched_cancel(u32 id) { evs.erase(id); }
Dma& dma(int c) { return dmas[c]; }
static u32 xfer(int c, u8* rd, const u8* wr, u32 n) {
    Dma& d = dmas[c]; u32 k = 0;
    while (k < n && !d.masked) {
        u32 m = std::min(n - k, d.count);
        if (rd) memcpy(rd + k, RAM + d.addr, m); else memcpy(RAM + d.addr, wr + k, m);
        d.addr += m; d.count -= m; k += m;
        if (!d.count) {
            d.tc = true;
            if (d.mode & 0x10) { d.addr = d.base; d.count = d.basecount; } else d.masked = true;
        }
    }
    return k;
}
u32 dma_read(int c, u8* o, u32 n) { return xfer(c, o, nullptr, n); }
u32 dma_write(int c, const u8* i, u32 n) { return xfer(c, nullptr, i, n); }
void dma_on_change(int c, std::function<void()> f) { dmacb[c] = f; }
double pit_freq(int) { return pitf; }
void cd_audio_gain(float l, float r) { cdg[0] = l; cdg[1] = r; }
}

static std::function<void()> on_ms;
static void adv(u64 ns) {
    u64 end = T + ns;
    for (;;) {
        auto best = evs.end();
        for (auto i = evs.begin(); i != evs.end(); ++i) if (best == evs.end() || i->second.at < best->second.at) best = i;
        if (best == evs.end() || best->second.at > end) break;
        T = std::max(T, best->second.at);
        auto fn = std::move(best->second.fn);
        evs.erase(best);
        fn();
    }
    T = end;
}
static void ms(double m) {
    for (double i = 0; i < m; i++) { adv(1000000); for (auto& t : ticks) t(); if (on_ms) on_ms(); }
}

static u8 in(u16 p) { return io_in(p, 1); }
static void out(u16 p, u8 v) { io_out(p, v, 1); }

static std::vector<float> cap;
static void tapf(const float* f, int n) { cap.insert(cap.end(), f, f + 2 * n); }
static void clear() { ms(5); cap.clear(); }

static double rms(int ch = 0, const std::vector<float>& v = cap) {
    double s = 0; size_t n = v.size() / 2;
    for (size_t i = 0; i < n; i++) s += double(v[2 * i + ch]) * v[2 * i + ch];
    return n ? sqrt(s / n) : 0;
}
static double mean(int ch = 0, const std::vector<float>& v = cap) {
    double s = 0; size_t n = v.size() / 2;
    for (size_t i = 0; i < n; i++) s += v[2 * i + ch];
    return n ? s / n : 0;
}
static double freq(const std::vector<float>& v, double rate = 44100, int ch = 0) {
    double m = mean(ch, v), first = -1, last = -1; int k = 0;
    for (size_t i = 1; i < v.size() / 2; i++) {
        double a = v[2 * i - 2 + ch] - m, b = v[2 * i + ch] - m;
        if (a < 0 && b >= 0) { double t = i - 1 + a / (a - b); if (first < 0) first = t; else k++; last = t; }
    }
    return k ? k * rate / (last - first) : 0;
}

// ---------------- OPL core ----------------
using snd::Opl;
static int slot(int c, int k) { int n = c % 9; return (c / 9) * 256 + (n / 3) * 8 + n % 3 + 3 * k; }
static int creg(int c) { return (c / 9) * 256 + c % 9; }
template <class W> static void voice(W w, int c, u8 adsr_a = 0xf0, u8 sr = 0x0f, u8 ch20 = 0x21) {
    for (int k = 0; k < 2; k++) {
        int s = slot(c, k);
        w(0x20 + s, ch20); w(0x40 + s, k ? 0 : 63); w(0x60 + s, adsr_a); w(0x80 + s, sr); w(0xe0 + s, 0);
    }
    w(0xc0 + creg(c), 0x30);
}
// 440 Hz: fnum 580, block 4
template <class W> static void key(W w, int c, bool on, int fnum = 580, int blk = 4) {
    w(0xa0 + creg(c), fnum & 255);
    w(0xb0 + creg(c), (on ? 0x20 : 0) | blk << 2 | fnum >> 8);
}
static std::vector<float> run(Opl& o, double sec) {
    int n = int(sec * Opl::CLOCK);
    std::vector<float> v(2 * n);
    for (int i = 0; i < n; i++) { int l, r; o.gen(l, r); v[2 * i] = l; v[2 * i + 1] = r; }
    return v;
}

static void test_opl_core() {
    Opl o; o.reset(true);
    auto w = [&](int r, int v) { o.write(r, v); };
    voice(w, 0); key(w, 0, true);
    auto v = run(o, 0.5);
    NEAR(freq(v, Opl::CLOCK), 440, 1);
    NEAR(rms(0, v), 4084 / sqrt(2), 60);
    CHECK(rms(0, v) == rms(1, v));
    // total level: 0.75 dB per step
    w(0x43, 8); NEAR(rms(0, run(o, 0.2)) / rms(0, v), 0.5, 0.02); w(0x43, 0);
    // multiplier
    w(0x23, 0x22); NEAR(freq(run(o, 0.2), Opl::CLOCK), 880, 2);
    w(0x23, 0x20); NEAR(freq(run(o, 0.2), Opl::CLOCK), 220, 2);
    w(0x23, 0x21);
    // FM changes the timbre
    w(0x40, 16); auto fm = run(o, 0.2);
    double d = 0; for (int i = 0; i < 2000; i++) d += fabs(fm[2 * i] - v[2 * i]);
    CHECK(d / 2000 > 300);
    w(0xc0, 0x0e); CHECK(rms(0, run(o, 0.1)) > 500);  // feedback
    w(0xc0, 0); w(0x40, 63);
    // release
    key(w, 0, false); run(o, 0.05);
    CHECK(rms(0, run(o, 0.05)) == 0);
    CHECK(!o.any);

    // waveforms
    auto W = [&](int k, int p) { return o.wave_at(k, p, 0); };
    CHECK(W(0, 256) > 4000 && W(0, 768) < -4000);
    CHECK(W(1, 256) > 4000 && W(1, 768) == 0);
    CHECK(W(2, 256) > 4000 && W(2, 768) > 4000);
    CHECK(W(3, 255) > 4000 && W(3, 300) == 0 && W(3, 767) > 4000 && W(3, 800) == 0);
    CHECK(W(4, 128) > 4000 && W(4, 384) < -4000 && W(4, 700) == 0);
    CHECK(W(5, 128) > 4000 && W(5, 384) > 4000 && W(5, 700) == 0);
    CHECK(W(6, 10) > 4000 && W(6, 600) < -4000);
    CHECK(W(7, 0) > 4000 && W(7, 32) > 1900 && W(7, 32) < 2200 && W(7, 1023) < -4000);
    w(0xe3, 6); CHECK(o.op[1].wave == 2);  // OPL2 compatibility masks to 4 shapes
    w(0x105, 1); w(0xe3, 6); CHECK(o.op[1].wave == 6);
    Opl o2; o2.reset(false);
    o2.write(0xe3, 2); CHECK(o2.op[1].wave == 0);
    o2.write(1, 0x20); CHECK(o2.op[1].wave == 2);

    // envelopes: decay rate 4 ~ 4.9 s for 96 dB at ksr 0, block 0
    o.reset(true);
    voice(w, 0, 0xf4, 0xf4, 0x01); key(w, 0, true, 100, 0);
    run(o, 1.0);
    NEAR(o.op[1].env, 512 / (39280.64 / 8000), 8);
    // attack rate 4: ~97 events/s, each removing 1/16 of the attenuation
    o.reset(true);
    voice(w, 0, 0x40, 0x0f); key(w, 0, true, 100, 0);
    int n = 0; while (o.op[1].st == Opl::ATTACK && n < 200000) { int l, r; o.gen(l, r); n++; }
    int ev = 0; for (int e = 511; e > 0; ev++) e -= (e >> 4) + 1;
    NEAR(n * 1000.0 / Opl::CLOCK, ev / (Opl::CLOCK * 0.5 / 256) * 1000, 20);
    // sustain holds with EGT, decays without
    o.reset(true);
    voice(w, 0, 0xff, 0x4f); key(w, 0, true); run(o, 0.2);
    CHECK(o.op[1].st == Opl::SUSTAIN); NEAR(o.op[1].env, 64, 8);
    voice(w, 1, 0xff, 0x4f, 0x01); key(w, 1, true); run(o, 0.2);
    CHECK(o.op[3].env == 511);
    // retrigger without a gap
    o.reset(true);
    voice(w, 0, 0xff, 0xf8, 0x01); key(w, 0, true); run(o, 0.1);
    CHECK(o.op[1].env > 100);
    key(w, 0, false); key(w, 0, true); CHECK(o.op[1].env == 0);
    // KSL
    o.reset(true);
    voice(w, 0); w(0x43, 0xc0); key(w, 0, true, 512, 7);
    NEAR(o.op[1].att, 192, 2);
    // tremolo and vibrato
    o.reset(true);
    voice(w, 0, 0xf0, 0x0f, 0xe1); w(0xbd, 0xc0); key(w, 0, true);
    double lo = 1e9, hi = 0, flo = 1e9, fhi = 0;
    for (int i = 0; i < 20; i++) { auto s = run(o, 0.03); double a = rms(0, s), f = freq(s, Opl::CLOCK); lo = std::min(lo, a); hi = std::max(hi, a); flo = std::min(flo, f); fhi = std::max(fhi, f); }
    CHECK(hi / lo > 1.4); CHECK(fhi - flo > 3);

    // rhythm
    for (int b = 0; b < 5; b++) {
        o.reset(true);
        for (int c = 6; c < 9; c++) { voice(w, c, 0xf8, 0xf8, 0x01); w(0x40 + slot(c, 0), 0); key(w, c, false, 0x157 + c * 40, 2); }
        w(0xbd, 0x20);
        CHECK(rms(0, run(o, 0.02)) == 0);
        w(0xbd, 0x20 | 1 << b);
        auto s = run(o, 0.05);
        CHECK(rms(0, s) > 300);
        run(o, 1.0);
        CHECK(rms(0, run(o, 0.02)) == 0);
    }

    // OPL3: second bank, panning
    o.reset(true); w(0x105, 1);
    voice(w, 12); w(0xc0 + creg(12), 0x10); key(w, 12, true);
    v = run(o, 0.1);
    CHECK(rms(0, v) > 2000 && rms(1, v) == 0);
    w(0xc0 + creg(12), 0x20); v = run(o, 0.1);
    CHECK(rms(1, v) > 2000 && rms(0, v) == 0);

    // 4-op: which operators reach the output in each algorithm
    const int carriers[4] = {0b1000, 0b1010, 0b1001, 0b1101};  // index con1<<1|con2
    for (int base : {0, 10}) for (int alg = 0; alg < 4; alg++) for (int k = 0; k < 4; k++) {
        o.reset(true); w(0x105, 1);
        w(0x104, 1 << (base < 9 ? base : base - 6));
        int sl[4] = {slot(base, 0), slot(base, 1), slot(base + 3, 0), slot(base + 3, 1)};
        for (int i = 0; i < 4; i++) { w(0x20 + sl[i], 0x21); w(0x40 + sl[i], i == k ? 0 : 63); w(0x60 + sl[i], 0xf0); w(0x80 + sl[i], 0x0f); }
        w(0xc0 + creg(base), 0x30 | alg >> 1); w(0xc0 + creg(base + 3), 0x30 | (alg & 1));
        key(w, base + 3, true, 300, 2);  // ignored for the second half
        CHECK(rms(0, run(o, 0.02)) == 0);
        key(w, base, true);
        v = run(o, 0.1);
        bool heard = rms(0, v) > 1000;
        CHECK(heard == bool(carriers[alg] >> k & 1));
        if (heard) NEAR(freq(v, Opl::CLOCK), 440, 3);
    }
}

// ---------------- devices ----------------
static void opl(int r, int v) { out(r >> 8 ? 0x38a : 0x388, r); out(r >> 8 ? 0x38b : 0x389, v); }
static void dsp(std::initializer_list<int> b) { for (int x : b) out(0x22c, x); }
static int rd() { return in(0x22e) & 0x80 ? in(0x22a) : -1; }
static void reset() { out(0x226, 1); adv(3000); out(0x226, 0); adv(100000); }
static void mix(int r, int v) { out(0x224, r); out(0x225, v); }
static int mixr(int r) { out(0x224, r); return in(0x225); }
static void setdma(int c, u32 a, u32 n, bool loop) {
    dmas[c] = Dma{a, n, a, n, u8(loop ? 0x58 : 0x48), false, false};
    if (dmacb[c]) dmacb[c]();
}
static double since(u64 t0, size_t i = 0) { return i < irqs.size() ? (irqs[i].second - t0) / 1e6 : -1; }

static void test_opl_dev(bool audio) {
    // Classic AdLib detection.
    opl(4, 0x60); opl(4, 0x80);
    CHECK((in(0x388) & 0xe0) == 0);
    CHECK((in(0x388) & 6) == 0);  // OPL3
    opl(2, 0xff); opl(4, 0x21);
    adv(100000);
    CHECK((in(0x388) & 0xe0) == 0xc0);
    CHECK((in(0x228) & 0xe0) == 0xc0);
    opl(4, 0x60); opl(4, 0x80);
    CHECK((in(0x388) & 0xe0) == 0);
    // Detection that delays only by polling.
    opl(2, 0xfe); opl(4, 0x21);
    CHECK(in(0x388) == 0);
    for (int i = 0; i < 200; i++) in(0x388);
    CHECK((in(0x388) & 0xe0) == 0xc0);
    opl(4, 0x60); opl(4, 0x80);
    // Timer 2: 10 * 320 us, the first tick shortened by half
    opl(3, 246); opl(4, 0x02);
    adv(2900000); CHECK(in(0x388) == 0);
    adv(200000); CHECK(in(0x388) == 0xa0);
    opl(4, 0x80); adv(3000000); CHECK(in(0x388) == 0);
    adv(200000); CHECK(in(0x388) == 0xa0);
    opl(4, 0x60); opl(4, 0x80); CHECK(in(0x388) == 0);
    // masked timer stays quiet
    opl(2, 0xff); opl(4, 0x41); adv(500000); CHECK(in(0x388) == 0);
    opl(4, 0x60);
    // 16-bit port write
    io_out(0x388, 0xff02, 2); io_out(0x388, 0x2104, 2); adv(100000); CHECK(in(0x220) == 0xc0);
    opl(4, 0x60); opl(4, 0x80);
    if (!audio) return;
    voice(opl, 0); key(opl, 0, true);
    clear(); ms(300);
    NEAR(freq(cap), 440, 1.5);
    double full = rms();
    CHECK(full > 2000);
    mix(0x34, 28 << 3); mix(0x35, 0);  // -6 dB left, mute right
    clear(); ms(100);
    NEAR(rms(0) / full, 0.5, 0.03); CHECK(rms(1) == 0);
    mix(0, 0);
    key(opl, 0, false); ms(50); clear(); ms(50);
    CHECK(rms() == 0);
}

static void test_speaker() {
    pitf = 1000; snd_speaker(3);
    ms(50); clear(); ms(200);
    NEAR(freq(cap), 1000, 2); CHECK(rms() > 1000);
    pitf = 500; snd_speaker(3); ms(10); clear(); ms(200);
    NEAR(freq(cap), 500, 2);
    snd_speaker(0); ms(100); clear(); ms(50);
    CHECK(rms() < 2);
    // bit-banged 800 Hz
    for (int i = 0; i < 320; i++) { snd_speaker(i & 1 ? 0 : 2); adv(625000); if (i == 40) cap.clear(); }
    NEAR(freq(cap), 800, 3); CHECK(rms() > 1000);
    snd_speaker(0); ms(100);
}

static void fill8(u32 a, int n, double f, double rate) { for (int i = 0; i < n; i++) RAM[a + i] = u8(128 + 100 * sin(2 * M_PI * f * i / rate)); }
static void fill16(u32 a, int n, double f1, double f2, double rate, bool st, bool sign = true) {
    for (int i = 0; i < n; i++) for (int c = 0; c < (st ? 2 : 1); c++) {
        int v = int(20000 * sin(2 * M_PI * (c ? f2 : f1) * i / rate));
        u16 u = sign ? u16(v) : u16(v + 32768);
        memcpy(RAM + a + 2 * (i * (st ? 2 : 1) + c), &u, 2);
    }
}

static void test_sb(bool audio) {
    reset();
    CHECK(rd() == 0xaa); CHECK(rd() == -1);
    CHECK(!(in(0x22c) & 0x80));
    dsp({0xe1}); CHECK(rd() == 4); CHECK(rd() == 5);
    dsp({0xe0, 0x5a}); CHECK(rd() == 0xa5);
    dsp({0xe4, 0x77, 0xe8}); CHECK(rd() == 0x77);
    dsp({0xe3}); std::string cr; for (int c; (c = rd()) > 0;) cr += char(c);
    CHECK(cr == "COPYRIGHT (C) CREATIVE TECHNOLOGY LTD, 1992.");
    dsp({0xd3, 0xd8}); CHECK(rd() == 0); dsp({0xd1, 0xd8}); CHECK(rd() == 0xff);
    dsp({0xf8}); CHECK(rd() == 0);
    irqs.clear(); dsp({0xf2}); ms(1);
    CHECK(irqs.size() == 1 && irqs[0].first == 7); CHECK(mixr(0x82) & 1);
    in(0x22e); CHECK(!line[7]); CHECK(!(mixr(0x82) & 1));
    irqs.clear(); dsp({0xf3}); ms(1);
    CHECK(irqs.size() == 1); CHECK(mixr(0x82) & 2);
    in(0x22e); CHECK(line[7]); in(0x22f); CHECK(!line[7]);
    // DMA identification
    reset(); rd();
    setdma(1, 0x30000, 4, false); RAM[0x30000] = 0;
    dsp({0xe2, 0x00}); CHECK(RAM[0x30000] == u8(0xaa - 106));
    dsp({0xe2, 0x03}); CHECK(RAM[0x30001] == u8(0xaa - 106 - 1 + 2 + 165));

    // mixer
    CHECK(mixr(0x80) == 4); CHECK(mixr(0x81) == 0x22);
    mix(0x22, 0x5a); CHECK(mixr(0x22) == 0x5a); CHECK(mixr(0x30) == 11 << 3);
    mix(0x36, 0x80); NEAR(cdg[0], pow(10, -30 / 20.0) * pow(10, -20 / 20.0), 1e-4);
    mix(0, 0); CHECK(mixr(0x30) == 0xf8); NEAR(cdg[0], 1, 1e-6);
    mix(0x80, 2); irqs.clear(); dsp({0xf2}); ms(1); CHECK(irqs.size() == 1 && irqs[0].first == 5); in(0x22e); mix(0x80, 4);

    // 8-bit single cycle, 10000 Hz, 2000 samples = 200 ms
    fill8(0x10000, 4000, 500, 10000);
    setdma(1, 0x10000, 2000, false);
    dsp({0x40, 156});
    irqs.clear(); u64 t0 = T; cap.clear();
    dsp({0x14, (2000 - 1) & 255, (2000 - 1) >> 8});
    ms(100);
    NEAR(2000 - dmas[1].count, 1000, 25);
    CHECK(irqs.empty());
    if (audio) { NEAR(freq(cap), 500, 3); NEAR(rms(), 100 * 256 / sqrt(2) * 0.6, 600); }
    ms(150);
    CHECK(irqs.size() == 1); NEAR(since(t0), 200, 0.5);
    in(0x22e);

    // auto-init 8-bit, pause, continue, exit
    setdma(1, 0x10000, 2000, true);
    dsp({0x48, 999 & 255, 999 >> 8});
    irqs.clear(); t0 = T; dsp({0x1c});
    ms(350);
    CHECK(irqs.size() == 3); NEAR(since(t0, 2), 300, 0.5);
    dsp({0xd0}); u32 cnt = dmas[1].count; ms(200);
    CHECK(dmas[1].count == cnt && irqs.size() == 3);
    dsp({0xd4}); ms(60); CHECK(irqs.size() == 4);
    dsp({0xda}); ms(400); CHECK(irqs.size() == 5);
    in(0x22e);

    // high speed
    setdma(1, 0x10000, 4000, true);
    dsp({0x40, 211, 0x48, 0xff, 0x03});  // 22222 Hz, 1024
    irqs.clear(); t0 = T; dsp({0x90}); ms(100);
    CHECK(irqs.size() == 2); NEAR(since(t0), 1024 * 0.045, 0.3);
    reset(); CHECK(rd() == 0xaa); irqs.clear(); ms(100); CHECK(irqs.empty());
    dsp({0x91}); ms(60); CHECK(irqs.size() == 1); in(0x22e);

    // SB Pro stereo through the mixer
    for (int i = 0; i < 4000; i++) RAM[0x10000 + i] = i & 1 ? 128 : u8(128 + 100 * sin(2 * M_PI * 400 * (i / 2) / 10000));
    mix(0x0e, 2);
    setdma(1, 0x10000, 4000, true);
    dsp({0x40, 206, 0x48, 0xff, 0x0f});
    irqs.clear(); t0 = T; dsp({0x90}); ms(20); cap.clear(); ms(200);
    NEAR(since(t0), 4096 * 0.05, 0.3);
    if (audio) { NEAR(freq(cap), 400, 3); CHECK(rms(1) < 50); }
    reset(); rd(); mix(0x0e, 0);

    // 16-bit stereo auto-init at 22050
    fill16(0x20000, 4410, 441, 882, 22050, true);
    setdma(5, 0x20000, 4410 * 4, true);
    dsp({0x41, 22050 >> 8, 22050 & 255});
    irqs.clear(); t0 = T;
    dsp({0xb6, 0x30, (4410 - 1) & 255, (4410 - 1) >> 8});
    ms(20); cap.clear(); ms(230);
    CHECK(irqs.size() == 2); NEAR(since(t0), 100, 0.3);
    CHECK(mixr(0x82) & 2); in(0x22f);
    if (audio) { NEAR(freq(cap, 44100, 0), 441, 2); NEAR(freq(cap, 44100, 1), 882, 3); NEAR(rms(), 20000 / sqrt(2) * 0.6, 500); }
    dsp({0xd5}); cnt = dmas[5].count; ms(50); CHECK(dmas[5].count == cnt);
    dsp({0xd6, 0xd9}); irqs.clear(); ms(300); CHECK(irqs.size() == 1); in(0x22f);

    // 16-bit unsigned mono single cycle
    fill16(0x20000, 4410, 441, 0, 22050, false, false);
    setdma(5, 0x20000, 8820, false);
    irqs.clear(); t0 = T;
    dsp({0xb0, 0x00, (4410 - 1) & 255, (4410 - 1) >> 8});
    ms(20); cap.clear(); ms(150);
    if (audio) { NEAR(freq(cap), 441, 2); NEAR(mean(), 0, 200); }
    ms(50); NEAR(since(t0), 200, 0.3); in(0x22f);

    // 8-bit signed stereo via 0xC0
    for (int i = 0; i < 2205; i++) { RAM[0x10000 + 2 * i] = u8(s8(100 * sin(2 * M_PI * 441 * i / 22050))); RAM[0x10001 + 2 * i] = u8(s8(100 * sin(2 * M_PI * 220.5 * i / 22050))); }
    setdma(1, 0x10000, 4410, false);
    irqs.clear(); t0 = T;
    dsp({0xc0, 0x30, (4410 - 1) & 255, (4410 - 1) >> 8});
    ms(10); cap.clear(); ms(80);
    if (audio) { NEAR(freq(cap, 44100, 0), 441, 4); NEAR(freq(cap, 44100, 1), 220.5, 4); }
    ms(20); NEAR(since(t0), 100, 0.3); in(0x22e);

    // very short transfer, as used for IRQ probing
    setdma(1, 0x10000, 1, false);
    irqs.clear(); dsp({0x14, 0, 0}); adv(200000); CHECK(irqs.size() == 1); in(0x22e);

    // DMA unmasked after the DSP command
    dmas[1].masked = true;
    irqs.clear(); dsp({0x14, 99, 0}); ms(20); CHECK(irqs.empty());
    t0 = T; setdma(1, 0x10000, 100, false); ms(20);
    NEAR(since(t0), 100 / 22.05, 0.5); in(0x22e);

    // single-cycle block queued behind auto-init
    setdma(1, 0x10000, 4410, true);
    dsp({0x48, (2205 - 1) & 255, (2205 - 1) >> 8});
    irqs.clear(); t0 = T;
    dsp({0x1c}); ms(50);
    dsp({0x14, (2205 - 1) & 255, (2205 - 1) >> 8}); ms(400);
    CHECK(irqs.size() == 2); NEAR(since(t0, 1), 200, 0.5); in(0x22e);

    // silence
    irqs.clear(); t0 = T; dsp({0x80, (2205 - 1) & 255, (2205 - 1) >> 8}); ms(120);
    NEAR(since(t0), 100, 0.5); in(0x22e);

    // recording yields silence and an interrupt
    memset(RAM + 0x30000, 0, 100); setdma(1, 0x30000, 100, false);
    irqs.clear(); dsp({0x24, 99, 0}); ms(20);
    CHECK(irqs.size() == 1 && RAM[0x30050] == 0x80); in(0x22e);

    // ADPCM
    snd::Adpcm a; u8 o[4];
    a.bits = 4; a.start(140); a.decode(0x9a, o); CHECK(o[0] == 139 && o[1] == 137);
    a.start(100); a.decode(0x77, o); CHECK(o[0] == 107 && o[1] == 122 && a.level == 2);
    a.bits = 2; a.start(100); CHECK(a.decode(0x55, o) == 4); CHECK(o[0] == 101 && o[1] == 104 && o[2] == 110 && o[3] == 122);
    a.bits = 3; a.start(100); CHECK(a.decode(0b011'111'01, o) == 3); CHECK(o[0] == 103 && o[1] == 96 && o[2] == 102);
    struct { int cmd, per; } modes[] = {{0x75, 2}, {0x77, 3}, {0x17, 4}};
    for (auto m : modes) {
        RAM[0x10000] = 128;
        for (int i = 1; i < 501; i++) RAM[0x10000 + i] = (i / 10) & 1 ? (m.per == 2 ? 0x33 : m.per == 3 ? 0x49 : 0x55) : (m.per == 2 ? 0xbb : m.per == 3 ? 0xdb : 0xff);
        setdma(1, 0x10000, 501, false);
        dsp({0x40, 156});
        irqs.clear(); t0 = T; cap.clear();
        dsp({m.cmd, 500 & 255, 500 >> 8});
        ms(501 * m.per / 10 + 10);
        NEAR(since(t0), 501.0 * m.per / 10, 0.6); in(0x22e);
        if (audio) CHECK(rms() > 300);
    }

    // direct DAC
    if (audio) {
        ms(100); cap.clear();
        for (int i = 0; i < 2000; i++) { dsp({0x10, int(128 + 100 * sin(2 * M_PI * 500 * i / 10000))}); adv(100000); }
        NEAR(freq(cap), 500, 3); CHECK(rms() > 5000);
    }
    ms(300);
}

// ---------------- through the real mixer ----------------
static std::vector<float> mixed;
static void pull() {
    static double owed;
    owed += 44.1;
    if (owed < 441) return;
    int n = int(owed); owed -= n;
    std::vector<s16> b(2 * n);
    acb(b.data(), n);
    for (s16 s : b) mixed.push_back(s);
}

static void test_mixer() {
    on_ms = pull;
    ms(200);
    voice(opl, 0); key(opl, 0, true);
    ms(200); mixed.clear(); ms(500);
    NEAR(freq(mixed), 440, 5); CHECK(rms(0, mixed) > 2000);
    key(opl, 0, false); ms(200); mixed.clear(); ms(100);
    CHECK(rms(0, mixed) < 5);

    CHECK(in(0x331) & 0x80);
    out(0x331, 0xff); CHECK(!(in(0x331) & 0xc0)); CHECK(in(0x330) == 0xfe); CHECK(in(0x331) & 0x80);
    out(0x331, 0x3f); CHECK(in(0x330) == 0xfe);
    for (int b : {0xf0, 0x7e, 0x7f, 0x09, 0x01, 0xf7, 0xc0, 73, 0xb0, 7, 127, 0x90, 69, 0xf8, 120}) out(0x330, b);
    ms(200); mixed.clear(); ms(300);
    double one = rms(0, mixed);
    CHECK(one > 200);
    NEAR(freq(mixed), 440, 15);
    out(0x330, 76); out(0x330, 120);  // running status
    ms(150); mixed.clear(); ms(200);
    CHECK(rms(0, mixed) > one * 1.1);
    for (int b : {69, 0, 76, 0}) out(0x330, b);
    ms(600); mixed.clear(); ms(100);
    CHECK(rms(0, mixed) < 5);
    // SB MIDI port
    for (int b : {0x91, 60, 120}) dsp({0x38, b});
    ms(100); mixed.clear(); ms(100);
    CHECK(rms(0, mixed) > 100);
    out(0x331, 0xff); in(0x330);
    ms(200); mixed.clear(); ms(100);
    CHECK(rms(0, mixed) < 5);
    // intelligent-mode direct send
    out(0x331, 0xd0); CHECK(in(0x330) == 0xfe);
    for (int b : {0x90, 64, 100}) out(0x330, b);
    ms(100); mixed.clear(); ms(100);
    CHECK(rms(0, mixed) > 100);
    on_ms = nullptr;
}

int main(int argc, char** argv) {
    std::string mode = argc > 1 ? argv[1] : "tap";
    RAM = (u8*)calloc(1, RAM_SIZE);
    for (auto& d : dmas) d.masked = true;
    if (mode == "tap") {
        test_opl_core();
        snd::tap = tapf;
        snd_init();
        test_opl_dev(true); test_speaker(); test_sb(true);
    } else if (mode == "off") {
        cfg.headless = true; init_audio();
        snd_init();
        CHECK(!snd::live);
        snd_speaker(3);
        test_opl_dev(false); test_sb(false);
        out(0x331, 0x3f); out(0x330, 0x90); out(0x330, 60); out(0x330, 100);
        ms(10);
    } else {
        init_audio();
        snd_init();
        CHECK(snd::live && acb);
        test_mixer();
    }
    printf("dsnd %s: %d checks, %d failed\n", mode.c_str(), checks, fails);
    return fails ? 1 : 0;
}
