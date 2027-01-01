#include "audio.h"
#include "host.h"
#include <cctype>

// Output level meter for play tests (W98_METER=1 or --meter): loudest quarter second and peak.
bool g_audio_meter;
double g_audio_rms; int g_audio_peak;
u64 g_wav_t0;  // clock time at the start of the W98_WAV file, for src/rec.cpp

namespace aud {

std::string lc(std::string s) { for (auto& c : s) c = tolower((u8)c); return s; }

bool parse_fmt(const u8* p, u32 avail, Fmt& f) {
    if (avail < 14) return false;
    u16 tag = ld<u16>(p), ch = ld<u16>(p + 2);
    u32 rate = ld<u32>(p + 4);
    u16 align = ld<u16>(p + 12), bits = avail >= 16 ? ld<u16>(p + 14) : 0;
    if (tag == 0xFFFE && avail >= 40) tag = ld<u16>(p + 24);
    if (ch < 1 || ch > 8 || rate < 100 || rate > 200000) return false;
    if (!bits && align) bits = align * 8 / ch;
    if (tag == 1) { if (bits != 8 && bits != 16 && bits != 24 && bits != 32) return false; }
    else if (tag == 3) { if (bits != 32) return false; }
    else return false;
    f.rate = rate; f.ch = ch; f.bits = bits; f.flt = tag == 3;
    return true;
}

void store_fmt(u8* p, const Fmt& f) {
    auto s16_ = [&](int o, u16 v) { memcpy(p + o, &v, 2); };
    auto s32_ = [&](int o, u32 v) { memcpy(p + o, &v, 4); };
    s16_(0, f.flt ? 3 : 1); s16_(2, f.ch); s32_(4, f.rate); s32_(8, f.avg());
    s16_(12, f.align()); s16_(14, f.bits); s16_(16, 0);
}

// ---- WAV loading (PCM, MS ADPCM, IMA ADPCM) ----
static s16 clip16(int v) { return (s16)std::clamp(v, -32768, 32767); }

static void decode_ima(const u8* d, size_t n, int ch, int align, std::vector<s16>& out) {
    static const s16 steps[89] = {7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767};
    static const s8 idx[8] = {-1,-1,-1,-1,2,4,6,8};
    if (align < 4 * ch) return;
    for (size_t o = 0; o + 4 * ch <= n; o += align) {
        const u8* b = d + o;
        int sz = (int)std::min<size_t>(align, n - o);
        int groups = (sz - 4 * ch) / (4 * ch);
        size_t base = out.size();
        out.resize(base + (1 + groups * 8) * ch);
        for (int c = 0; c < ch; c++) {
            int pred = ld<s16>(b + 4 * c), ix = std::min<int>(b[4 * c + 2], 88);
            out[base + c] = pred;
            for (int g = 0; g < groups; g++)
                for (int k = 0; k < 8; k++) {
                    int nib = (b[4 * ch + (g * ch + c) * 4 + k / 2] >> ((k & 1) * 4)) & 15;
                    int st = steps[ix], diff = st >> 3;
                    if (nib & 1) diff += st >> 2;
                    if (nib & 2) diff += st >> 1;
                    if (nib & 4) diff += st;
                    pred = clip16(pred + ((nib & 8) ? -diff : diff));
                    ix = std::clamp(ix + idx[nib & 7], 0, 88);
                    out[base + (1 + g * 8 + k) * ch + c] = pred;
                }
        }
    }
}

static void decode_ms(const u8* d, size_t n, int ch, int align, std::vector<s16>& out) {
    static const int adapt[16] = {230,230,230,230,307,409,512,614,768,614,512,409,307,230,230,230};
    static const int c1[7] = {256,512,0,192,240,460,392}, c2[7] = {0,-256,0,64,0,-208,-232};
    if (align < 7 * ch) return;
    for (size_t o = 0; o + 7 * ch <= n; o += align) {
        const u8* b = d + o;
        int sz = (int)std::min<size_t>(align, n - o);
        int pr[2], dl[2], s1[2], s2[2];
        for (int c = 0; c < ch; c++) {
            pr[c] = std::min<int>(b[c], 6);
            dl[c] = ld<s16>(b + ch + 2 * c);
            s1[c] = ld<s16>(b + 3 * ch + 2 * c);
            s2[c] = ld<s16>(b + 5 * ch + 2 * c);
        }
        for (int c = 0; c < ch; c++) out.push_back(s2[c]);
        for (int c = 0; c < ch; c++) out.push_back(s1[c]);
        int cnt = (sz - 7 * ch) * 2;
        for (int i = 0; i < cnt; i++) {
            int c = i % ch, nib = (b[7 * ch + i / 2] >> ((i & 1) ? 0 : 4)) & 15;
            int pred = (s1[c] * c1[pr[c]] + s2[c] * c2[pr[c]]) / 256 + (nib & 8 ? nib - 16 : nib) * dl[c];
            s2[c] = s1[c]; s1[c] = clip16(pred);
            dl[c] = std::clamp(adapt[nib] * dl[c] / 256, 16, 1 << 20);
            out.push_back(s1[c]);
        }
    }
}

bool decode_adpcm(u16 tag, u16 ch, u32 rate, u16 align, const u8* d, size_t n, Fmt& out, std::vector<u8>* pcm) {
    if (ch < 1 || ch > 2 || rate < 100 || rate > 200000) return false;
    if (!((tag == 0x11 && align >= 4 * ch) || (tag == 2 && align >= 7 * ch))) return false;
    out = Fmt{rate, ch, 16, false};
    if (!d || !pcm) return true;
    std::vector<s16> s;
    if (tag == 0x11) decode_ima(d, n, ch, align, s); else decode_ms(d, n, ch, align, s);
    pcm->assign((u8*)s.data(), (u8*)(s.data() + s.size()));
    return true;
}

bool load_wav(const u8* d, size_t n, Wav& w) {
    if (n < 12 || ld<u32>(d) != fourcc("RIFF") || ld<u32>(d + 8) != fourcc("WAVE")) return false;
    const u8 *fp = nullptr, *dp = nullptr;
    u32 fn = 0, dn = 0;
    for (size_t o = 12; o + 8 <= n;) {
        u32 id = ld<u32>(d + o), sz = ld<u32>(d + o + 4);
        u32 av = (u32)std::min<size_t>(sz, n - o - 8);
        if (id == fourcc("fmt ")) { fp = d + o + 8; fn = av; }
        if (id == fourcc("data")) { dp = d + o + 8; dn = av; }
        if (fp && dp) break;
        o += 8 + (size_t)sz + (sz & 1);
    }
    if (!fp || !dp || fn < 14) return false;
    if (parse_fmt(fp, fn, w.fmt)) {
        w.pcm.assign(dp, dp + dn - dn % w.fmt.align());
        return !w.pcm.empty();
    }
    u16 tag = ld<u16>(fp);
    w.pcm.clear();
    decode_adpcm(tag, ld<u16>(fp + 2), ld<u32>(fp + 4), ld<u16>(fp + 12), dp, dn, w.fmt, &w.pcm);
    if (w.pcm.empty()) { logf("audio: unsupported wav format 0x%x", tag); return false; }
    return true;
}
bool load_wav_file(const std::string& path, Wav& w) {
    std::vector<u8> d;
    return vfs_load(path, d) && load_wav(d.data(), d.size(), w);
}
bool load_wav_guest(u32 p, u32 n, Wav& w) {
    if (!gok(p) || r32(p) != fourcc("RIFF")) return false;
    if (!n) n = r32(p + 4) + 8;
    if (n > (256u << 20)) return false;
    return load_wav(MEM + p, n, w);
}

// ---- mixer ----
struct Mixer {
    std::mutex mu;
    std::vector<Voice*> voices;
    std::vector<Gen*> gens;
    float bus[BUS_COUNT][2] = {{1, 1}, {1, 1}, {1, 1}, {1, 1}};
    float line[BUS_COUNT][2] = {{1, 1}, {1, 1}, {1, 1}, {1, 1}};
    std::vector<float> tmp;
    std::vector<float> acc;
    bool on = false;
    double clk = 0;  // wall time (us) corresponding to the end of the last rendered chunk
    bool clk_valid = false;
};
static Mixer& mx() { static Mixer* m = new Mixer; return *m; }
std::mutex& mix_mutex() { return mx().mu; }
bool mixing_on() { return mx().on; }

VoiceP voice_new(const Fmt& f, int bus) {
    auto v = std::make_shared<Voice>();
    v->fmt = f; v->rate = f.rate; v->bus = bus;
    MixLock l(mx().mu);
    mx().voices.push_back(v.get());
    return v;
}
void voice_free(VoiceP& v) {
    if (!v) return;
    {
        MixLock l(mx().mu);
        auto& vs = mx().voices;
        vs.erase(std::remove(vs.begin(), vs.end(), v.get()), vs.end());
    }
    v.reset();
}
void bus_gain(int bus, float l, float r) { MixLock g(mx().mu); mx().bus[bus][0] = l; mx().bus[bus][1] = r; }
void mixer_gain(int bus, float l, float r) { MixLock g(mx().mu); mx().line[bus][0] = l; mx().line[bus][1] = r; }
void gen_add(Gen* g) { MixLock l(mx().mu); mx().gens.push_back(g); }
void gen_remove(Gen* g) { MixLock l(mx().mu); std::erase(mx().gens, g); }

void Voice::append(const u8* d, u32 bytes, u64 t) {
    u32 n = bytes / fmt.align();
    if (!n) return;
    if (!active(t)) {
        // (Re)start after idle or underrun. Keep the mixer tail if it is still draining.
        bool draining = mixing && !fresh && mpos < double(end) && double(end) - mpos < rate * 0.25;
        double keep = mpos;
        start(double(end), t);
        if (draining) { mpos = keep; fresh = false; }
    }
    segs.push_back({end, n, std::vector<u8>(d, d + (size_t)n * fmt.align())});
    end += n;
}
void Voice::trim(u64 t) {
    double p = pos(t);
    if (mixing && mx().on) p = std::min(p, mpos);
    while (!segs.empty() && double(segs.front().start + segs.front().frames) <= p) segs.pop_front();
}

static inline float sample(const u8* p, const Fmt& f) {
    switch (f.bits) {
        case 8: return (int(*p) - 128) * 256.0f;
        case 16: return ld<s16>(p);
        case 24: return ld<s16>(p + 1);
        default:
            if (f.flt) { float v = ld<float>(p); return std::isfinite(v) ? std::clamp(v, -4.f, 4.f) * 32767.f : 0.f; }
            return ld<s16>(p + 2);
    }
}
static inline void frame(const u8* p, const Fmt& f, float& l, float& r) {
    l = sample(p, f);
    r = f.ch > 1 ? sample(p + f.bits / 8, f) : l;
}

static const Voice::Seg* find_seg(const Voice& v, u64 i) {
    for (auto& s : v.segs) if (i >= s.start && i < s.start + s.frames) return &s;
    return nullptr;
}

// Render n frames covering wall time [t0, t1].
static void mix_voice(Voice& v, float* out, int n, double t0, double t1, bool resync) {
    if (!v.mixing) return;
    if (!v.stream && (!v.data || !v.len)) { v.mixing = false; return; }
    double step = v.rate / RATE;
    double lim = v.limit();
    // Unclamped ideal position at t0.
    double ideal = v.apos + (t0 - double(v.atime)) * v.rate * 1e-6;
    if (!v.playing && !v.fresh) ideal = v.mpos;  // draining the tail
    int i = 0;
    if (v.fresh || resync) {
        if (ideal < v.mpos && v.fresh) {
            double skip = (v.mpos - ideal) / step;
            if (skip >= n) return;  // starts in a later chunk
            i = int(skip);
        } else if (ideal - v.mpos > v.rate * 0.05 || (!v.fresh && fabs(ideal - v.mpos) > 1)) {
            v.mpos = std::max(ideal, 0.0);
        }
        v.fresh = false;
    } else {
        double err = (ideal - v.mpos) / v.rate;  // seconds the mixer lags
        if (fabs(err) > 0.1) {
            if (ideal >= 0) v.mpos = ideal;
        } else if (fabs(err) > 0.004) {
            step *= 1.0 + std::clamp(err * 0.2, -0.004, 0.004);
        }
    }
    (void)t1;
    float gl = v.gl * mx().bus[v.bus][0] * mx().line[v.bus][0], gr = v.gr * mx().bus[v.bus][1] * mx().line[v.bus][1];
    u32 al = v.fmt.align();
    const Voice::Seg* sg = nullptr;
    double p = v.mpos;
    for (; i < n; i++, p += step) {
        if (p >= lim) { v.mixing = false; break; }
        u64 k = (u64)p;
        float fr = float(p - double(k));
        const u8 *a, *b;
        if (v.stream) {
            if (!sg || k >= sg->start + sg->frames) sg = find_seg(v, k);
            if (!sg) continue;
            a = sg->data.data() + (k - sg->start) * al;
            b = a;
            if (k + 1 < sg->start + sg->frames) b = a + al;
            else if (auto* s2 = find_seg(v, k + 1)) b = s2->data.data();
        } else {
            u32 j = u32(k % v.len), j2 = j + 1;
            if (j2 == v.len) j2 = v.loop ? 0 : j;
            a = v.data + (size_t)j * al; b = v.data + (size_t)j2 * al;
        }
        float l, r;
        frame(a, v.fmt, l, r);
        if (fr > 0) {
            float l2, r2;
            frame(b, v.fmt, l2, r2);
            l += (l2 - l) * fr; r += (r2 - r) * fr;
        }
        out[2 * i] += l * gl; out[2 * i + 1] += r * gr;
    }
    v.mpos = std::min(p, lim);
}

static void render(s16* out, int n, double t0, double t1, bool resync) {
    Mixer& m = mx();
    if (m.acc.size() < size_t(2 * n)) m.acc.resize(2 * n);
    std::fill(m.acc.begin(), m.acc.begin() + 2 * n, 0.f);
    for (Voice* v : m.voices) mix_voice(*v, m.acc.data(), n, t0, t1, resync);
    for (Gen* g : m.gens) {
        if (m.tmp.size() < size_t(2 * n)) m.tmp.resize(2 * n);
        std::fill(m.tmp.begin(), m.tmp.begin() + 2 * n, 0.f);
        g->render(m.tmp.data(), n, t0, t1);
        float gl = g->gl * m.bus[g->bus][0] * m.line[g->bus][0], gr = g->gr * m.bus[g->bus][1] * m.line[g->bus][1];
        for (int i = 0; i < n; i++) { m.acc[2 * i] += m.tmp[2 * i] * gl; m.acc[2 * i + 1] += m.tmp[2 * i + 1] * gr; }
    }
    for (int i = 0; i < 2 * n; i++) out[i] = clip16((int)lrintf(m.acc[i]));
    if (g_audio_meter) {
        static double sum; static int cnt;
        for (int i = 0; i < 2 * n; i++) {
            int v = out[i]; sum += double(v) * v;
            if (abs(v) > g_audio_peak) g_audio_peak = abs(v);
            if (++cnt == RATE / 2) { g_audio_rms = std::max(g_audio_rms, sqrt(sum / cnt)); sum = 0; cnt = 0; }
        }
    }
}

// Audio thread. Renders the interval that ends "now", so the mixer never reads ahead of the
// wall-clock play cursor the guest sees.
static void audio_cb(s16* out, int n) {
    if (n <= 0) return;
    Mixer& m = mx();
    double now = double(now_us());
    double dur = n * 1e6 / RATE;
    MixLock l(m.mu);
    bool resync = false;
    double err = now - (m.clk + dur);
    if (!m.clk_valid || fabs(err) > std::max(80000.0, 3 * dur)) { resync = m.clk_valid; m.clk = now - dur; m.clk_valid = true; }
    else m.clk += err * 0.01;
    double t0 = m.clk;
    m.clk += dur;
    render(out, n, t0, m.clk, resync);
}

// ---- headless WAV capture ----
static FILE* wavf;
static u64 wav_t0, wav_frames;

static void wav_header() {
    u8 h[44];
    auto p32 = [&](int o, u32 v) { memcpy(h + o, &v, 4); };
    u32 bytes = u32(wav_frames * 4);
    p32(0, fourcc("RIFF")); p32(4, 36 + bytes); p32(8, fourcc("WAVE"));
    p32(12, fourcc("fmt ")); p32(16, 16);
    store_fmt(h + 20, Fmt{RATE, 2, 16, false});
    p32(36, fourcc("data")); p32(40, bytes);
    fseek(wavf, 0, SEEK_SET); fwrite(h, 1, 44, wavf); fseek(wavf, 0, SEEK_END);
    fflush(wavf);
}
static void wav_pump(u64 t) {
    u64 want = (t - wav_t0) * RATE / 1000000;
    if (want <= wav_frames) return;
    static s16 buf[2 * 1024];
    while (wav_frames < want) {
        int n = (int)std::min<u64>(1024, want - wav_frames);
        double t0 = wav_t0 + wav_frames * 1e6 / RATE, t1 = wav_t0 + (wav_frames + n) * 1e6 / RATE;
        { MixLock l(mx().mu); render(buf, n, t0, t1, false); }
        if (wavf) fwrite(buf, 4, n, wavf);
        wav_frames += n;
    }
    if (wavf) wav_header();
}

// ---- deferred guest calls ----
static std::deque<std::function<void()>>& dq() { static std::deque<std::function<void()>>* q = new std::deque<std::function<void()>>; return *q; }
void flush_deferred() {
    while (!dq().empty()) {
        auto fn = std::move(dq().front());
        dq().pop_front();
        fn();
    }
}
void defer(std::function<void()> fn) {
    static bool started;
    dq().push_back(std::move(fn));
    if (!started) {
        started = true;
        thread_create_host([] {
            for (;;) { sched_wait([] { return !dq().empty(); }, 0xFFFFFFFF); flush_deferred(); }
        });
    }
}
u32 call_api(const char* dll, const char* name, std::initializer_list<u32> args, bool* found) {
    u32 f = api_find(dll, name);
    if (found) *found = f != 0;
    return f ? guest_call(f, args) : 0;
}

void Cb::send(u32 msg, u32 p1, bool now) const {
    if (!cb || !type) return;
    if (!now && (type == 2 || type == 3)) { defer([c = *this, msg, p1] { c.send(msg, p1, true); }); return; }
    switch (type) {
        case 1: post_message(cb, msg, h, p1); break;
        case 2: call_api("user32.dll", "PostThreadMessageA", {cb, msg, h, p1}); break;
        case 3: guest_call(cb, {h, msg, inst, p1, 0}); break;
        case 5: event_set(cb); break;
    }
}
std::string wstr(u32 p) {
    std::string s;
    if (gok(p)) for (u16 c; (c = r16(p)) && s.size() < 4096; p += 2) s += c < 256 ? char(c) : '?';
    return s;
}
void putw(u32 p, const std::string& s, u32 cap) {
    if (!gok(p) || !cap) return;
    u32 n = std::min<u32>((u32)s.size(), cap - 1);
    for (u32 i = 0; i < n; i++) w16(p + 2 * i, u8(s[i]));
    w16(p + 2 * n, 0);
}
u32 gwstr(const std::string& s) { u32 p = galloc(2 * u32(s.size()) + 2); putw(p, s, u32(s.size()) + 1); return p; }

}  // namespace aud

void init_audio() {
    using namespace aud;
    static bool done;
    if (done) return;
    done = true;
    now_us();
    mx().acc.resize(2 * 8192);
    if (cfg.headless) {
        const char* path = getenv("W98_WAV");
        if (path && *path) {
            wavf = fopen(path, "wb");
            if (wavf) { wav_t0 = g_wav_t0 = now_us(); wav_header(); mx().on = true; }
            else logf("audio: cannot create %s", path);
        } else if (g_audio_meter) { wav_t0 = now_us(); mx().on = true; }
    } else {
        mx().on = true;
        host_audio_start(audio_cb);
    }
    on_tick([] {
        u64 t = now_us();
        if (wavf || (g_audio_meter && cfg.headless)) wav_pump(t);
        dsound_tick(t);
        wave_tick(t);
        mci_tick(t);
        joy_tick(t);
        midi_tick(t);
    });
}
