// Wavetable General MIDI synthesizer. Uses the Windows GM.DLS sound bank when present,
// otherwise a small generated bank. Pure C++, so it behaves the same on macOS, iOS and headless.
#include "audio.h"

namespace aud {
namespace {

constexpr float INF_T = -1e9f;  // "zero time"

struct Art {
    float att = INF_T, dec = INF_T, rel = INF_T, sus = 1000, vel2att = 0, key2dec = 0;
    float att2 = INF_T, dec2 = INF_T, rel2 = INF_T, sus2 = 1000, vel2att2 = 0, key2dec2 = 0, eg2pitch = 0;
    float pan = 0, lfo_f = -851, lfo_d = INF_T, lfo_att = 0, lfo_pitch = 0, mod_pitch = 0;
};
struct Sample { std::vector<s16> d; u32 rate = 22050; };
struct Wsmp { int unity = 60; float tune = 0, gain = 1; u32 ls = 0, ll = 0; };
struct Region { int lo = 0, hi = 127, vlo = 0, vhi = 127, group = 0, wave = 0; bool exclusive = false, has_w = false, has_a = false; Wsmp w; Art a; };
struct Inst { std::vector<Region> r; Art a; };
struct Bank { std::vector<Sample> waves; std::map<u32, Inst> inst; bool dls = false; };

u32 key_of(bool drum, int bank, int prog) { return (drum ? 0x80000000u : 0) | u32(bank & 0x7f) << 8 | u32(prog & 0x7f); }

struct Ch { u32 id, type; const u8* p; u32 n; };
template <class F> void each(const u8* p, size_t n, F f) {
    for (size_t o = 0; o + 8 <= n;) {
        u32 id = ld<u32>(p + o), sz = ld<u32>(p + o + 4);
        u32 av = (u32)std::min<size_t>(sz, n - o - 8);
        Ch c{id, 0, p + o + 8, av};
        if ((id == fourcc("LIST") || id == fourcc("RIFF")) && av >= 4) { c.type = ld<u32>(c.p); c.p += 4; c.n -= 4; }
        f(c);
        o += 8 + (size_t)sz + (sz & 1);
    }
}
float tval(s32 v) { return v == (s32)0x80000000 ? INF_T : v / 65536.f; }
float secs(float tc) { return tc < -20000 ? 0.f : std::min(60.f, exp2f(tc / 1200.f)); }

void parse_wsmp(const Ch& c, Wsmp& w) {
    if (c.n < 20) return;
    u32 cb = ld<u32>(c.p);
    w.unity = ld<u16>(c.p + 4); w.tune = ld<s16>(c.p + 6);
    float att = ld<s32>(c.p + 8) / 65536.f / 10.f;  // dB
    w.gain = powf(10.f, std::clamp(att, -96.f, 12.f) / 20.f);
    w.ls = w.ll = 0;
    if (ld<u32>(c.p + 16) && cb + 16 <= c.n) { w.ls = ld<u32>(c.p + cb + 8); w.ll = ld<u32>(c.p + cb + 12); }
}
void parse_art(const Ch& l, Art& a) {
    each(l.p, l.n, [&](const Ch& c) {
        if ((c.id != fourcc("art1") && c.id != fourcc("art2")) || c.n < 8) return;
        u32 cb = ld<u32>(c.p), n = ld<u32>(c.p + 4);
        for (u32 i = 0; i < n && cb + 12 * (i + 1) <= c.n; i++) {
            const u8* e = c.p + cb + 12 * i;
            u16 s = ld<u16>(e), ctl = ld<u16>(e + 2), d = ld<u16>(e + 4);
            s32 raw = ld<s32>(e + 8); float v = raw / 65536.f;
            if (s == 0) switch (d) {
                case 0x4: a.pan = v; break;
                case 0x104: a.lfo_f = v; break;
                case 0x105: a.lfo_d = tval(raw); break;
                case 0x206: a.att = tval(raw); break;
                case 0x207: a.dec = tval(raw); break;
                case 0x209: a.rel = tval(raw); break;
                case 0x20a: a.sus = v; break;
                case 0x30a: a.att2 = tval(raw); break;
                case 0x30b: a.dec2 = tval(raw); break;
                case 0x30d: a.rel2 = tval(raw); break;
                case 0x30e: a.sus2 = v; break;
            }
            else if (s == 1 && d == 1) a.lfo_att = v;
            else if (s == 1 && d == 3) (ctl == 0x81 ? a.mod_pitch : a.lfo_pitch) = v;
            else if (s == 2 && d == 0x206) a.vel2att = v;
            else if (s == 2 && d == 0x30a) a.vel2att2 = v;
            else if (s == 3 && d == 0x207) a.key2dec = v;
            else if (s == 3 && d == 0x30b) a.key2dec2 = v;
            else if (s == 5 && d == 3) a.eg2pitch = v;
        }
    });
}

bool load_dls(const std::vector<u8>& f, Bank& b) {
    if (f.size() < 12 || ld<u32>(&f[0]) != fourcc("RIFF") || ld<u32>(&f[8]) != fourcc("DLS ")) return false;
    std::vector<u32> cues; const u8* pool = nullptr; u32 pooln = 0;
    std::vector<Wsmp> ws;
    Ch lins{};
    each(f.data() + 12, f.size() - 12, [&](const Ch& c) {
        if (c.id == fourcc("ptbl") && c.n >= 8) {
            u32 cb = ld<u32>(c.p), n = ld<u32>(c.p + 4);
            for (u32 i = 0; i < n && cb + 4 * (i + 1) <= c.n; i++) cues.push_back(ld<u32>(c.p + cb + 4 * i));
        }
        if (c.type == fourcc("wvpl")) { pool = c.p; pooln = c.n; }
        if (c.type == fourcc("lins")) lins = c;
    });
    if (!pool || !lins.p) return false;
    for (u32 o : cues) {
        Sample s; Wsmp w;
        if (u64(o) + 12 <= pooln) {
            u32 n = std::min(ld<u32>(pool + o + 4), pooln - o - 8);
            u16 tag = 0, bits = 0, ch = 1;
            if (n >= 4) each(pool + o + 12, n - 4, [&](const Ch& c) {
                if (c.id == fourcc("fmt ") && c.n >= 16) { tag = ld<u16>(c.p); ch = ld<u16>(c.p + 2); s.rate = ld<u32>(c.p + 4); bits = ld<u16>(c.p + 14); }
                else if (c.id == fourcc("wsmp")) parse_wsmp(c, w);
                else if (c.id == fourcc("data") && tag == 1 && ch >= 1 && (bits == 8 || bits == 16)) {
                    u32 st = ch * bits / 8;
                    s.d.resize(c.n / st);
                    for (size_t i = 0; i < s.d.size(); i++) s.d[i] = bits == 16 ? ld<s16>(c.p + i * st) : s16((c.p[i * st] - 128) << 8);
                }
            });
        }
        b.waves.push_back(std::move(s)); ws.push_back(w);
    }
    each(lins.p, lins.n, [&](const Ch& c) {
        if (c.type != fourcc("ins ")) return;
        Inst in; u32 key = 0; bool ok = false;
        each(c.p, c.n, [&](const Ch& k) {
            if (k.id == fourcc("insh") && k.n >= 12) {
                u32 bank = ld<u32>(k.p + 4);
                key = key_of(bank >> 31, (bank >> 8) & 0x7f, ld<u32>(k.p + 8)); ok = true;
            } else if (k.type == fourcc("lart") || k.type == fourcc("lar2")) parse_art(k, in.a);
            else if (k.type == fourcc("lrgn")) each(k.p, k.n, [&](const Ch& r) {
                if (r.type != fourcc("rgn ") && r.type != fourcc("rgn2")) return;
                Region g;
                each(r.p, r.n, [&](const Ch& e) {
                    if (e.id == fourcc("rgnh") && e.n >= 12) {
                        g.lo = ld<u16>(e.p); g.hi = ld<u16>(e.p + 2); g.vlo = ld<u16>(e.p + 4); g.vhi = ld<u16>(e.p + 6);
                        g.exclusive = ld<u16>(e.p + 8) & 1; g.group = ld<u16>(e.p + 10);
                    } else if (e.id == fourcc("wsmp")) { parse_wsmp(e, g.w); g.has_w = true; }
                    else if (e.id == fourcc("wlnk") && e.n >= 12) g.wave = ld<u32>(e.p + 8);
                    else if (e.type == fourcc("lart") || e.type == fourcc("lar2")) { parse_art(e, g.a); g.has_a = true; }
                });
                if (g.wave < 0 || g.wave >= (int)b.waves.size() || b.waves[g.wave].d.size() < 2) return;
                if (!g.has_w) g.w = ws[g.wave];
                in.r.push_back(g);
            });
        });
        if (ok && !in.r.empty()) b.inst[key] = std::move(in);
    });
    for (auto& [k, in] : b.inst) for (auto& g : in.r) {
        if (!g.has_a) g.a = in.a;
        u32 n = (u32)b.waves[g.wave].d.size();
        if (g.w.ls >= n) g.w.ll = 0; else if (u64(g.w.ls) + g.w.ll > n) g.w.ll = n - g.w.ls;
        if (g.w.ll < 2) g.w.ll = 0;
    }
    b.dls = !b.inst.empty();
    return b.dls;
}

float tc(float s) { return 1200.f * log2f(s); }

// Fallback bank: one additive single-cycle wave per GM family plus a few noise drums.
void make_fallback(Bank& b) {
    struct Fam { float h[8]; float att, dec, sus, rel; };
    static const Fam fam[16] = {
        {{1, .5f, .3f, .2f, .12f, .08f, .05f, .03f}, .003f, 4, 0, .3f},      // piano
        {{1, .1f, .05f, .4f, .02f, .02f, .1f, .05f}, .002f, 2, 0, .5f},      // chromatic
        {{1, .8f, .6f, .5f, 0, .3f, 0, .3f}, .01f, 1, 1000, .08f},           // organ
        {{1, .7f, .5f, .35f, .25f, .18f, .12f, .08f}, .003f, 3, 0, .2f},     // guitar
        {{1, .6f, .3f, .15f, .08f, .04f, .02f, .01f}, .005f, 3, 300, .1f},   // bass
        {{1, .6f, .45f, .35f, .28f, .22f, .18f, .14f}, .12f, 1, 1000, .4f},  // strings
        {{1, .55f, .4f, .3f, .22f, .16f, .12f, .1f}, .2f, 1, 1000, .5f},     // ensemble
        {{.7f, 1, .8f, .6f, .45f, .3f, .2f, .15f}, .04f, 1, 850, .15f},      // brass
        {{1, .15f, .6f, .1f, .35f, .08f, .2f, .05f}, .03f, 1, 900, .1f},     // reed
        {{1, .3f, .12f, .05f, .02f, 0, 0, 0}, .05f, 1, 950, .12f},           // pipe
        {{1, .5f, .33f, .25f, .2f, .17f, .14f, .12f}, .005f, 1, 900, .1f},   // lead
        {{1, .4f, .3f, .2f, .12f, .08f, .05f, .03f}, .4f, 2, 900, .8f},      // pad
        {{1, .2f, .5f, .1f, .3f, .1f, .2f, .1f}, .1f, 2, 600, .6f},          // fx
        {{1, .6f, .5f, .4f, .3f, .2f, .15f, .1f}, .003f, 2, 0, .2f},         // ethnic
        {{1, .1f, .3f, .1f, .05f, .2f, 0, 0}, .002f, 1, 0, .2f},             // percussive
        {{1, .3f, .2f, .5f, .1f, .3f, .2f, .2f}, .05f, 2, 500, .3f},         // sfx
    };
    const int N = 256;
    for (int i = 0; i < 16; i++) {
        Sample s; s.d.resize(N);
        float sum = 0; for (float h : fam[i].h) sum += h;
        for (int k = 0; k < N; k++) {
            float v = 0;
            for (int h = 0; h < 8; h++) v += fam[i].h[h] * sinf(6.2831853f * (h + 1) * k / N);
            s.d[k] = s16(v / sum * 30000);
        }
        s.rate = u32(N * 261.6256f);  // middle C
        b.waves.push_back(std::move(s));
        Region g; g.wave = i; g.w.ll = N;
        g.a.att = tc(fam[i].att); g.a.dec = tc(fam[i].dec); g.a.sus = fam[i].sus; g.a.rel = tc(fam[i].rel); g.a.mod_pitch = 50;
        for (int p = 0; p < 8; p++) b.inst[key_of(false, 0, i * 8 + p)].r = {g};
    }
    u32 rnd = 1;
    auto noise = [&] { rnd = rnd * 1664525 + 1013904223; return (rnd >> 8) / 8388608.f - 1; };
    Inst dr;
    for (int t = 0; t < 4; t++) {  // kick, snare, hat, cymbal
        Sample s; s.rate = 22050;
        int n = t == 3 ? 22050 : t == 2 ? 3000 : 7000;
        s.d.resize(n);
        float ph = 0, prev = 0;
        for (int k = 0; k < n; k++) {
            float x = k / 22050.f, v, nz = noise();
            if (t == 0) { ph += 6.2831853f * (50 + 120 * expf(-x * 30)) / 22050; v = sinf(ph) * expf(-x * 14); }
            else if (t == 1) { ph += 6.2831853f * 190 / 22050; v = (.5f * nz + .5f * sinf(ph)) * expf(-x * 18); }
            else { v = (nz - prev) * .5f * expf(-x * (t == 2 ? 50 : 5)); prev = nz; }
            s.d[k] = s16(std::clamp(v, -1.f, 1.f) * 28000);
        }
        b.waves.push_back(std::move(s));
    }
    for (int k = 27; k < 88; k++) {
        int t = k <= 36 ? 0 : (k == 42 || k == 44 || k == 46) ? 2 : (k == 49 || k == 51 || k == 52 || k == 55 || k == 57 || k == 59) ? 3 : k > 60 ? 2 : 1;
        Region g; g.lo = g.hi = k; g.wave = 16 + t; g.w.unity = k; g.a.rel = tc(2);
        dr.r.push_back(g);
    }
    b.inst[key_of(true, 0, 0)] = std::move(dr);
}

const Bank& bank() {
    static Bank* b = [] {
        auto* b = new Bank;
        std::vector<u8> f;
        for (const char* p : {"C:\\WINDOWS\\SYSTEM\\GM.DLS", "C:\\WINDOWS\\SYSTEM32\\drivers\\gm.dls"})
            if (vfs_load(p, f) && load_dls(f, *b)) return b;
        *b = Bank();
        make_fallback(*b);
        return b;
    }();
    return *b;
}

struct Env {
    enum { A, D, S, R, OFF } st = OFF;
    float lv = 0, ar = 1, dr = 1, rr = 1, sus = 1;
    void setup(float a, float d, float s, float r) {
        ar = a > 0 ? 1 / (a * RATE) : 1; dr = d > 0 ? 1 / (d * RATE) : 1; rr = 1 / (std::max(r, 0.005f) * RATE);
        sus = std::clamp(s, 0.f, 1.f); lv = 0; st = A;
    }
    void step(int n) {
        switch (st) {
            case A: lv += ar * n; if (lv >= 1) { lv = 1; st = D; } break;
            case D: lv -= dr * n; if (lv <= sus) { lv = sus; st = S; } break;
            case R: lv -= rr * n; if (lv <= 0) { lv = 0; st = OFF; } break;
            default: break;
        }
    }
};

struct Chan {
    int prog = 0, bank = 0, vol = 100, expr = 127, pan = 64, mod = 0, bend = 8192, rpn = 0x3fff, range = 2;
    bool sus = false;
    float gl = 1, gr = 1;
    const Inst* inst = nullptr;
};
struct SVoice {
    const Region* r = nullptr;
    const Sample* s = nullptr;
    int ch = 0, note = 0;
    bool held = false, sustained = false;
    double pos = 0;
    float cents = 0, amp = 0, pl = 1, pr = 1, g0l = 0, g0r = 0;
    Env e1, e2;
    float lfo = 0, lfo_inc = 0, t = 0, lfo_delay = 0;
    u32 age = 0;
};
constexpr int NVOICES = 64;

}  // namespace

struct Synth : Gen {
    const Bank& b;
    Chan ch[16];
    SVoice v[NVOICES];
    struct Ev { u64 at; u32 msg; };
    std::deque<Ev> q;
    u32 age = 0;
    float master = 1;
    bool live = false;

    Synth(const Bank& bk) : b(bk) { reset(); }

    void program(int c) {
        Chan& k = ch[c];
        bool dr = c == 9;
        auto it = b.inst.find(key_of(dr, dr ? 0 : k.bank, k.prog));
        if (it == b.inst.end()) it = b.inst.find(key_of(dr, 0, k.prog));
        if (it == b.inst.end()) it = b.inst.find(key_of(dr, 0, 0));
        if (it == b.inst.end()) it = b.inst.begin();
        k.inst = &it->second;
    }
    static void panmix(float p, float& l, float& r) {  // p in -1..1
        float a = (std::clamp(p, -1.f, 1.f) + 1) * 0.785398f;
        l = cosf(a); r = sinf(a);
    }
    void upd(int c) {
        Chan& k = ch[c];
        float g = (k.vol / 127.f) * (k.expr / 127.f);
        g = g * g * master;
        panmix((k.pan - 64) / 63.f, k.gl, k.gr);
        k.gl *= g; k.gr *= g;
    }
    void reset_ctl(int c) {
        Chan& k = ch[c];
        k.expr = 127; k.mod = 0; k.bend = 8192; k.rpn = 0x3fff; k.sus = false;
        upd(c);
    }
    void reset() {
        for (auto& x : v) x.r = nullptr;
        master = 1;
        for (int c = 0; c < 16; c++) { ch[c] = Chan(); program(c); upd(c); }
    }
    void release(SVoice& x) { x.held = x.sustained = false; x.e1.st = x.e2.st = Env::R; }
    void kill(SVoice& x) { release(x); x.e1.rr = 1 / (0.01f * RATE); }
    void all_off(int c, bool hard) { for (auto& x : v) if (x.r && (c < 0 || x.ch == c)) hard ? kill(x) : release(x); }

    void note_on(int c, int n, int vel) {
        Chan& k = ch[c];
        if (!k.inst) return;
        for (auto& x : v) if (x.r && x.ch == c && x.note == n && (c != 9 || x.r->exclusive)) kill(x);
        for (auto& r : k.inst->r) {
            if (n < r.lo || n > r.hi || vel < r.vlo || vel > r.vhi) continue;
            if (r.group) for (auto& x : v) if (x.r && x.ch == c && x.r->group == r.group) kill(x);
            SVoice* x = nullptr;
            for (auto& y : v) if (!y.r) { x = &y; break; }
            if (!x) for (auto& y : v) if (!x || (y.held < x->held) || (y.held == x->held && y.age < x->age)) x = &y;
            const Art& a = r.a;
            *x = SVoice();
            x->r = &r; x->s = &b.waves[r.wave]; x->ch = c; x->note = n; x->held = true; x->age = ++age;
            x->cents = (n - r.w.unity) * 100 + r.w.tune;
            float vf = vel / 127.f, kf = n / 128.f;
            x->amp = vf * vf * r.w.gain * 0.55f;
            panmix(a.pan / 500.f, x->pl, x->pr);
            auto adj = [](float t, float m) { return t < -20000 ? 0.f : secs(t + m); };
            x->e1.setup(adj(a.att, a.vel2att * vf), adj(a.dec, a.key2dec * kf), a.sus / 1000, secs(a.rel));
            x->e2.setup(adj(a.att2, a.vel2att2 * vf), adj(a.dec2, a.key2dec2 * kf), a.sus2 / 1000, secs(a.rel2));
            x->lfo_inc = 440.f * exp2f((a.lfo_f - 6900) / 1200.f) / RATE;
            x->lfo_delay = secs(a.lfo_d);
            live = true;
        }
    }
    void note_off(int c, int n) {
        for (auto& x : v) if (x.r && x.ch == c && x.note == n && x.held) {
            if (ch[c].sus) { x.held = false; x.sustained = true; } else release(x);
        }
    }
    void control(int c, int cc, int val) {
        Chan& k = ch[c];
        switch (cc) {
            case 0: k.bank = val; break;
            case 1: k.mod = val; break;
            case 6: if (k.rpn == 0) k.range = std::min(val, 24); break;
            case 7: k.vol = val; upd(c); break;
            case 10: k.pan = val; upd(c); break;
            case 11: k.expr = val; upd(c); break;
            case 64:
                k.sus = val >= 64;
                if (!k.sus) for (auto& x : v) if (x.r && x.ch == c && x.sustained) release(x);
                break;
            case 98: case 99: k.rpn = 0x3fff; break;
            case 100: k.rpn = (k.rpn & 0x3f80) | val; break;
            case 101: k.rpn = (k.rpn & 0x7f) | val << 7; break;
            case 120: all_off(c, true); break;
            case 121: reset_ctl(c); for (auto& x : v) if (x.r && x.ch == c && x.sustained) release(x); break;
            default: if (cc >= 123) all_off(c, false);
        }
    }
    void msg(u32 m) {
        int c = m & 15, d1 = (m >> 8) & 127, d2 = (m >> 16) & 127;
        switch (m & 0xf0) {
            case 0x80: note_off(c, d1); break;
            case 0x90: d2 ? note_on(c, d1, d2) : note_off(c, d1); break;
            case 0xb0: control(c, d1, d2); break;
            case 0xc0: ch[c].prog = d1; program(c); break;
            case 0xe0: ch[c].bend = d1 | d2 << 7; break;
            case 0xf0: if ((m & 0xff) == 0xff) reset(); break;
        }
    }

    void block(float* out, int n) {
        bool any = false;
        for (auto& x : v) {
            if (!x.r) continue;
            any = true;
            const Chan& k = ch[x.ch]; const Art& a = x.r->a; const Wsmp& w = x.r->w;
            x.e1.step(n); x.e2.step(n);
            if (x.e1.st == Env::OFF || (x.e1.st == Env::S && x.e1.lv <= 0.001f)) { x.r = nullptr; continue; }
            float cents = x.cents + (k.bend - 8192) / 8192.f * k.range * 100 + a.eg2pitch * x.e2.lv;
            float g = x.e1.st == Env::A ? x.e1.lv : x.e1.lv >= 1 ? 1.f : powf(10.f, (x.e1.lv - 1) * 4.8f);
            x.t += n / float(RATE);
            if (x.t > x.lfo_delay) {
                x.lfo += x.lfo_inc * n; x.lfo -= floorf(x.lfo);
                float l = x.lfo < .5f ? 4 * x.lfo - 1 : 3 - 4 * x.lfo;
                cents += l * (a.lfo_pitch + a.mod_pitch * k.mod / 127.f);
                if (a.lfo_att != 0) g *= powf(10.f, l * a.lfo_att / 200.f);
            }
            g *= x.amp * 32767.f * 1.6f;
            double step = x.s->rate / double(RATE) * exp2(cents / 1200.0);
            step = std::min(step, 32.0);
            float tl = g * x.pl * k.gl, tr = g * x.pr * k.gr;
            float gl_ = x.g0l, gr_ = x.g0r, dl = (tl - gl_) / n, dr = (tr - gr_) / n;
            const s16* d = x.s->d.data();
            u32 len = (u32)x.s->d.size(), le = w.ls + w.ll;
            double p = x.pos;
            for (int i = 0; i < n; i++) {
                u32 j = (u32)p, j2;
                if (w.ll) {
                    if (j >= le) { p = w.ls + fmod(p - w.ls, double(w.ll)); j = (u32)p; }
                    j2 = j + 1 >= le ? w.ls : j + 1;
                } else {
                    if (j + 1 >= len) { x.r = nullptr; break; }
                    j2 = j + 1;
                }
                float fr = float(p - j), s = (d[j] + (d[j2] - d[j]) * fr) * (1 / 32768.f);
                out[2 * i] += s * gl_; out[2 * i + 1] += s * gr_;
                gl_ += dl; gr_ += dr; p += step;
            }
            x.pos = p; x.g0l = tl; x.g0r = tr;
        }
        live = any;
    }
    void render(float* out, int n, double t0, double t1) override {
        int i = 0;
        while (i < n) {
            double now = t0 + (t1 - t0) * i / n;
            while (!q.empty() && double(q.front().at) <= now) { msg(q.front().msg); q.pop_front(); }
            int k = std::min(32, n - i);
            if (live) block(out + 2 * i, k);
            i += k;
        }
    }
};

Synth* synth_new() { auto* s = new Synth(bank()); gen_add(s); return s; }
void synth_free(Synth*& s) { if (!s) return; gen_remove(s); delete s; s = nullptr; }
void synth_msg(Synth* s, u32 m, u64 at) {
    if (!s || !mixing_on()) return;
    MixLock g(mix_mutex());
    if (!at && s->q.empty()) { s->msg(m); return; }
    if (s->q.size() > 20000) { s->msg(s->q.front().msg); s->q.pop_front(); }
    s->q.push_back({at, m});
}
void synth_sysex(Synth* s, const u8* d, u32 n) {
    if (!s || n < 6 || d[0] != 0xF0) return;
    MixLock g(mix_mutex());
    if (d[1] == 0x7E && d[3] == 0x09) s->reset();                                    // GM on
    else if (d[1] == 0x7F && d[3] == 0x04 && d[4] == 0x01 && n >= 8) {               // master volume
        float v = d[6] / 127.f; s->master = v * v;
        for (int c = 0; c < 16; c++) s->upd(c);
    } else if (d[1] == 0x41 && n >= 10 && d[3] == 0x42 && d[5] == 0x40 && d[6] == 0 && d[7] == 0x7f) s->reset();  // GS reset
    else if (d[1] == 0x43 && n >= 8 && d[3] == 0x4c && d[4] == 0 && d[5] == 0 && d[6] == 0x7e) s->reset();       // XG reset
}
void synth_reset(Synth* s) { if (!s) return; MixLock g(mix_mutex()); s->q.clear(); s->reset(); }
void synth_silence(Synth* s) {
    if (!s) return;
    MixLock g(mix_mutex());
    for (auto& e : s->q) if ((e.msg & 0xf0) != 0x90) s->msg(e.msg);  // keep controller state
    s->q.clear();
    s->all_off(-1, false);
}
void synth_gain(Synth* s, float l, float r) { if (!s) return; MixLock g(mix_mutex()); s->gl = l; s->gr = r; }

}  // namespace aud
