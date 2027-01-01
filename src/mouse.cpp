// Absolute pointing for games that only read relative mouse motion.
//
// Many games take deltas from DirectInput, from a recentred Windows cursor or from int 33h mickeys and
// keep their own cursor position. This module finds that position in guest memory by injecting a short
// pattern of motions and keeping the values that follow it. It then measures the cursor's range and
// checks on screen that a cursor really appears where the values say. After that, absolute input is
// turned into deltas in a closed loop, and clicks wait until the cursor has arrived.
//
// mouseauto=0 turns this off, =menu keeps it off during gameplay, =home falls back to
// homing in a corner when nothing is found, =1 also applies it to scripted `move`/`click`.
// W98_MOUSE=0|1|debug|force overrides (force ignores mouseabs=).
#include "core.h"
#include "games.h"
#include "mouse.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>
#include <unistd.h>

extern u64 g_frames;
extern bool g_mouse_abs_host;
bool user_ui_active();
namespace gdi { bool foreign_display(); }

MouseHooks* g_mouse_hooks;
MouseSource* g_dos_mouse;

namespace {

enum Src { NONE, DI, WARP, DOS };
enum State { IDLE, CALIB, LOCKED, FAILED, HOME };
enum Kind : u8 { I32, I16, F32, F64 };
const char* kname[] = {"i32", "i16", "f32", "f64"};

bool inited, enabled, homing, dbg, script_on, menu_only, no_eager;
Src src;
State st;
int ctx;  // 0 unknown, 1 menu, 2 play

#define DBG(...) do { if (dbg) logf("mouse: " __VA_ARGS__); } while (0)

// ---- observation of the game's input ----
u64 di_t, get_t, dos_t, warp_t;
u32 polls;            // times the game has read the mouse
u64 poll_t;
u32 di_buf, di_len;
int wx, wy, wmoved;
bool recentring;
u64 moved_t;

void polled() {
    u64 n = now_us();
    if (n - poll_t > 2000) { polls++; poll_t = n; }
}

// ---- values in guest memory ----
struct Val { u32 a = 0; Kind k = I32; };
inline double decode(const u8* p, Kind k) {
    switch (k) {
    case I32: { s32 v; memcpy(&v, p, 4); return v; }
    case I16: { s16 v; memcpy(&v, p, 2); return v; }
    case F32: { float v; memcpy(&v, p, 4); return v; }
    default: { double v; memcpy(&v, p, 8); return v; }
    }
}
inline bool mapped(u32 a) { u32 b, s; return a >= 0x10000 && vm_query(a, b, s) && u64(a) + 8 <= u64(b) + s; }
inline double get(Val v) { return decode(MEM + v.a, v.k); }
inline bool isf(Kind k) { return k >= F32; }
inline bool sane(double v, Kind k) { return isf(k) ? std::isfinite(v) && fabs(v) < 1e6 && (v == 0 || fabs(v) > 1e-6) : fabs(v) < 1e8; }

struct Axis {
    Val v;
    double gain = 1;        // game units per injected unit
    double gain2 = 1;       // the same for large steps
    double pw = 0;          // gain grows with (step / m0) ^ pw
    double m0 = 16;
    double lo = 0, hi = 0;  // observed range
    double org = 0, span = 1;  // game value = org + n * span
};
struct Model {
    Axis ax[2];
    bool accel = false;
    int sw = 0, sh = 0;
    bool guessed = false;   // bounds assumed, not measured
} M;

// ---- feeding motion ----
bool feeding;
int fed[2];
u64 fed_t, fed_f;
u32 fed_p;
bool inflight;
int net[2];
u64 taken_t, taken_f; u32 taken_p; bool taken;

void feed(int dx, int dy) {
    feeding = true;
    if (src == DI) dinput_mouse_feed(dx, dy);
    else if (src == DOS) g_dos_mouse->move(dx, dy);
    else if (src == WARP) {
        HostEvent e{HostEvent::MouseMove};
        int x = std::clamp(g_mx + dx, 0, g_screen_w - 1), y = std::clamp(g_my + dy, 0, g_screen_h - 1);
        dx = x - g_mx; dy = y - g_my;
        e.x = (x + .5f) / g_screen_w; e.y = (y + .5f) / g_screen_h; e.dx = dx; e.dy = dy;
        user_event(e);
    }
    feeding = false;
    fed[0] = dx; fed[1] = dy; net[0] += dx; net[1] += dy;
    fed_t = now_us(); fed_f = g_frames; fed_p = polls;
    inflight = true; taken = false;
}
bool src_pending() {
    if (src == DI) return dinput_mouse_pending();
    if (src == DOS) return g_dos_mouse->pending();
    if (src == WARP) return (g_mx != wx || g_my != wy) && (moved_t = now_us(), true);
    return false;
}
// True once the game has consumed the last motion and had time to apply it.
bool settled(u64 n) {
    if (!inflight) return true;
    if (!taken) {
        if (src_pending() && n - fed_t < 400000) return false;
        taken = true; taken_t = n; taken_f = g_frames; taken_p = polls;
    }
    u64 dt = n - taken_t;
    bool frame = g_frames > taken_f;
    bool again = polls > taken_p;
    if ((again && frame && dt > 4000) || (again && dt > 60000) || (frame && dt > 50000) || dt > 250000) { inflight = false; return true; }
    return false;
}

// ---- frames for the visual check ----
constexpr int GW = 160, GH = 120;
typedef std::vector<u8> Shot;
Shot grab() {
    std::vector<u32> px; int w, h;
    Shot s;
    if (!host_capture(px, w, h) || px.empty()) return s;
    s.resize(GW * GH * 3);
    for (int y = 0; y < GH; y++) for (int x = 0; x < GW; x++) {
        int r = 0, g = 0, b = 0;
        for (int j = 0; j < 2; j++) for (int i = 0; i < 2; i++) {
            u32 p = px[size_t((y * 4 + 1 + j * 2) * h / (GH * 4)) * w + (x * 4 + 1 + i * 2) * w / (GW * 4)];
            r += p >> 16 & 255; g += p >> 8 & 255; b += p & 255;
        }
        u8* o = &s[(y * GW + x) * 3]; o[0] = r / 4; o[1] = g / 4; o[2] = b / 4;
    }
    return s;
}
typedef std::vector<u8> Mask;
Mask diff(const Shot& a, const Shot& b) {
    Mask m(GW * GH, 0);
    if (a.size() != b.size() || a.empty()) return m;
    for (int i = 0; i < GW * GH; i++) {
        int d = abs(a[i * 3] - b[i * 3]) + abs(a[i * 3 + 1] - b[i * 3 + 1]) + abs(a[i * 3 + 2] - b[i * 3 + 2]);
        m[i] = d > 36;
    }
    return m;
}
double frac(const Mask& m) { int c = 0; for (u8 v : m) c += v; return double(c) / m.size(); }
// Changed cells around a normalized point.
int near_count(const Mask& m, double nx, double ny, int r = 9) {
    int cx = int(nx * GW), cy = int(ny * GH), c = 0;
    for (int y = std::max(0, cy - r); y < std::min(GH, cy + r); y++)
        for (int x = std::max(0, cx - r); x < std::min(GW, cx + r); x++) c += m[y * GW + x];
    return c;
}
// Centre of the densest cluster of change, ignoring the area around (ex, ey).
bool cluster(const Mask& m, double ex, double ey, double& ox, double& oy) {
    std::vector<int> S((GW + 1) * (GH + 1), 0);
    int ecx = int(ex * GW), ecy = int(ey * GH);
    for (int y = 0; y < GH; y++) for (int x = 0; x < GW; x++) {
        int v = m[y * GW + x] && (abs(x - ecx) > 10 || abs(y - ecy) > 10);
        S[(y + 1) * (GW + 1) + x + 1] = v + S[y * (GW + 1) + x + 1] + S[(y + 1) * (GW + 1) + x] - S[y * (GW + 1) + x];
    }
    const int R = 5; int best = 0, bx = 0, by = 0;
    for (int y = R; y < GH - R; y++) for (int x = R; x < GW - R; x++) {
        int c = S[(y + R) * (GW + 1) + x + R] - S[(y - R) * (GW + 1) + x + R] - S[(y + R) * (GW + 1) + x - R] + S[(y - R) * (GW + 1) + x - R];
        if (c > best) { best = c; bx = x; by = y; }
    }
    if (best < 3) return false;
    double sx = 0, sy = 0, n = 0;
    for (int y = std::max(0, by - 8); y < std::min(GH, by + 8); y++) for (int x = std::max(0, bx - 8); x < std::min(GW, bx + 8); x++)
        if (m[y * GW + x]) { sx += x; sy += y; n++; }
    ox = sx / n / GW; oy = sy / n / GH;
    return true;
}

// ---- calibration ----
struct Blk { u32 a; std::vector<u8> d; };
struct Cand {
    Val v; double last;
    double g[2] = {0, 0};   // gain seen on each axis
    int hits[2] = {0, 0}, ms[2] = {0, 0};
    double big[2] = {0, 0};
    bool live = true;
};
struct Step { int dx, dy; bool big; };
std::vector<Blk> snap;
std::vector<Cand> cands;
std::vector<Step> plan;
size_t si;
enum Phase { P_WAIT, P_SCAN, P_HI, P_LO, P_A, P_B, P_CHECK };
Phase ph;
u64 cal_t, ph_t, ph_f;
int tries, pushes, attempt;
bool fast, std_map, panel;
int amp() { return attempt ? 8 : 16; }
double prev[2];
Shot shot_a, shot_a2, shot_b;
double pa[2], pb[2];
int fails; bool quiet;
u64 retry_t;
double pre[2]; u64 pre_t;
bool eager_done; u64 eager_t, src_t; Shot eager_s;
std::vector<Model> known;

void snapshot() {
    snap.clear();
    std::vector<std::pair<u32, u32>> rs;
    if (src == DOS) g_dos_mouse->ranges(rs); else vm_ranges(rs);
    // Static data first: that is where most games keep the cursor.
    std::stable_sort(rs.begin(), rs.end(), [](auto& a, auto& b) { return bool(mod_at(a.first)) > bool(mod_at(b.first)); });
    size_t total = 0; const size_t cap = 128u << 20;
    u32 pg = getpagesize();
    std::vector<char> vec;
    for (auto [a, n] : rs) {
        bool stack = false;
        for (auto* t : threads) if (t->gstack && a >= t->gstack && a < t->gstack + t->gstack_size) stack = true;
        if (stack || n < 16) continue;
        vec.assign((n + pg - 1) / pg, 0);
        bool mc = mincore(MEM + a, n, vec.data()) == 0;
        // Untouched pages read as zero; skipping them keeps the snapshot small.
        for (u32 o = 0; o < n;) {
            auto used = [&](u32 off) { return !mc || (vec[off / pg] & (MINCORE_INCORE | MINCORE_PAGED_OUT)); };
            if (!used(o)) { o += pg; continue; }
            u32 e = o; while (e < n && used(e)) e += pg;
            e = std::min(e, n);
            if (total + (e - o) > cap) break;
            snap.push_back({a + o, std::vector<u8>(MEM + a + o, MEM + a + e)});
            total += e - o; o = e;
        }
    }
    DBG("snapshot %zu MB in %zu blocks", total >> 20, snap.size());
}
bool excluded(u32 a) { return di_buf && a + 8 > di_buf && a < di_buf + di_len; }

void add(u32 a, Kind k, double o, double v, int dx, int dy) {
    if (cands.size() > 400000 || excluded(a)) return;
    Cand c; c.v = {a, k}; c.last = v;
    double d = v - o;
    // Float coordinates may run upwards.
    if (dx && (d * dx > 0 || isf(k))) { c.g[0] = d / dx; c.hits[0] = 1; }
    if (dy && (d * dy > 0 || isf(k))) { c.g[1] = d / dy; c.hits[1] = 1; }
    if (c.hits[0] || c.hits[1]) cands.push_back(c);
}
void collect(int dx, int dy, bool refresh) {
    for (auto& b : snap) {
        if (!mapped(b.a)) continue;
        const u8* cur_ = MEM + b.a; u8* old = b.d.data(); size_t n = b.d.size();
        for (size_t o = 0; o + 8 <= n; o += 4) {
            if (!memcmp(cur_ + o, old + o, 4)) continue;
            u32 w0, w1; memcpy(&w0, old + o, 4); memcpy(&w1, cur_ + o, 4);
            s32 i0 = w0, i1 = w1; s64 d = s64(i1) - i0;
            bool i32ok = llabs(i0) < 100000000 && llabs(i1) < 100000000 && llabs(d) < 50000000;
            if (i32ok) add(b.a + o, I32, i0, i1, dx, dy);
            double f0 = decode(old + o, F32), f1 = decode(cur_ + o, F32);
            bool fl = !i32ok && sane(f0, F32) && sane(f1, F32) && fabs(f1 - f0) < 1e5 && (fabs(f1) > 1e-3 || fabs(f0) > 1e-3);
            for (int h = 0; h < 4 && !fl; h += 2) {
                s16 a0 = w0 >> (h * 8), a1 = w1 >> (h * 8);
                if (a0 == a1 || abs(a1 - a0) > 8000) continue;
                if (h == 0 && i32ok) continue;  // the same value read as 32 bits
                add(b.a + o + h, I16, a0, a1, dx, dy);
            }
            if (!i32ok || (w0 | w1) == 0 || llabs(i0) > 100000000) {
                if (sane(f0, F32) && sane(f1, F32) && f0 != f1 && fabs(f1 - f0) < 1e5) add(b.a + o, F32, f0, f1, dx, dy);
                if (!(o & 7)) {
                    double g0 = decode(old + o, F64), g1 = decode(cur_ + o, F64);
                    if (sane(g0, F64) && sane(g1, F64) && g0 != g1 && fabs(g1 - g0) < 1e5 && fabs(g1 - g0) > 1e-7) add(b.a + o, F64, g0, g1, dx, dy);
                }
            }
        }
        if (refresh) memcpy(old, cur_, n);
    }
}
// Tolerance for one observation.
bool close_to(const Cand& c, double d, double want) {
    double tol = std::max(fabs(want) * 0.3, isf(c.v.k) ? fabs(want) * 0.05 : 1.5);
    return fabs(d - want) <= tol;
}
void filter(const Step& s) {
    int in[2] = {s.dx, s.dy};
    for (auto& c : cands) {
        if (!c.live) continue;
        if (!mapped(c.v.a)) { c.live = false; continue; }
        double v = get(c.v), d = v - c.last; c.last = v;
        if (!sane(v, c.v.k)) { c.live = false; continue; }
        for (int k = 0; k < 2; k++) {
            if (!c.hits[k]) continue;
            if (!in[k]) {  // only the other axis moved
                if (fabs(d) > (isf(c.v.k) ? fabs(c.g[k]) * 0.5 : 0.5)) c.hits[k] = 0;
                continue;
            }
            double want = c.g[k] * in[k];
            if (d * want <= 0) { if (d != 0 || ++c.ms[k] > 2) c.hits[k] = 0; continue; }
            if (s.big) {
                double g = d / in[k], r = g / c.g[k];
                if (r > 60) { c.hits[k] = 0; continue; }
                if (r > c.big[k] / c.g[k]) c.big[k] = g;
                if (r >= 0.5) c.hits[k]++;
                continue;
            }
            if (!close_to(c, d, want)) {
                if (fabs(d) < fabs(want) && ++c.ms[k] <= 2) continue;  // ran into an edge
                if (c.hits[k] == 1 && fabs(d) > fabs(want) && fabs(d) < fabs(want) * 6) { c.g[k] = d / in[k]; c.hits[k]++; c.ms[k]++; continue; }
                c.hits[k] = 0; continue;
            }
            c.hits[k]++;
            c.g[k] = (c.g[k] + d / in[k]) / 2;
        }
        if (!c.hits[0] && !c.hits[1]) c.live = false;
    }
    std::erase_if(cands, [](const Cand& c) { return !c.live; });
}

void finish_cal() { std::vector<Blk>().swap(snap); std::vector<Cand>().swap(cands); }
void flush_queue(bool drop);
bool have_target, waiting_draw;
void phase(Phase p);
void resume();

void fail(const char* why) {
    finish_cal();
    // Put things back roughly where they were.
    if (src != NONE && src != WARP && (net[0] || net[1]) && abs(net[0]) < 4000 && abs(net[1]) < 4000) feed(-net[0], -net[1]);
    net[0] = net[1] = 0;
    fails++;
    quiet = !have_target;
    inflight = false;
    retry_t = now_us() + u64(std::min(fails, 5)) * 4000000;
    st = homing && ctx != 2 ? HOME : FAILED;
    logf("mouse: no cursor found (%s), %s", why, st == HOME ? "homing instead" : "using relative motion");
    if (st == HOME) { if (have_target) resume(); }
    else flush_queue(true);  // a click at an unknown spot could do anything
}

double score(const Cand& c, int k) {
    double s = c.hits[k] - c.ms[k] * 1.5;
    if (mod_at(c.v.a)) s += 1.5;
    if (c.v.k == I32) s += 0.6; else if (c.v.k == F32) s += 0.4; else if (c.v.k == I16 && src == DOS) s += 0.6;
    if (!isf(c.v.k) && fabs(c.g[k] - 1) < 0.05) s += 0.5;
    if (c.last >= 0 && c.last <= (k ? g_screen_h : g_screen_w)) s += 0.3;
    return s;
}
bool choose() {
    std::vector<Cand*> L[2];
    for (auto& c : cands) for (int k = 0; k < 2; k++) {
        if (c.hits[k] >= 5 && c.ms[k] <= 2 && c.hits[k ^ 1] < c.hits[k] && (isf(c.v.k) ? fabs(c.g[k]) > 1e-5 : c.g[k] >= 0.2)) L[k].push_back(&c);
    }
    for (int k = 0; k < 2; k++) {
        std::sort(L[k].begin(), L[k].end(), [k](Cand* a, Cand* b) { double x = score(*a, k), y = score(*b, k); return x != y ? x > y : a->v.a < b->v.a; });
        if (L[k].size() > 60) L[k].resize(60);
        if (dbg) for (size_t i = 0; i < std::min<size_t>(L[k].size(), 12); i++) {
            Cand* c = L[k][i]; DBG("  %c %08x %s = %g gain %.4g big %.4g hits %d miss %d", "xy"[k], c->v.a, kname[c->v.k], c->last, c->g[k], c->big[k], c->hits[k], c->ms[k]);
        }
    }
    if (L[0].empty() || L[1].empty()) return false;
    double best = -1e9; Cand *bx = nullptr, *by = nullptr;
    for (Cand* x : L[0]) for (Cand* y : L[1]) {
        if (x->v.k != y->v.k) continue;
        double s = score(*x, 0) + score(*y, 1);
        s64 dist = s64(y->v.a) - x->v.a;
        if (dist > 0 && dist <= 8) s += 3; else if (llabs(dist) <= 64) s += 1.5; else if (llabs(dist) <= 4096) s += 0.5;
        double r = fabs(x->g[0] / y->g[1]);
        if (r > 0.6 && r < 1.7) s += 1; else if (r < 0.2 || r > 5) continue;
        // Weak evidence only counts for a neighbouring pair.
        if ((x->hits[0] < 6 || y->hits[1] < 6) && llabs(dist) > 64) continue;
        if (s > best) { best = s; bx = x; by = y; }
    }
    if (!bx) return false;
    M = Model{};
    Cand* b[2] = {bx, by};
    for (int k = 0; k < 2; k++) {
        Axis& a = M.ax[k]; a.v = b[k]->v; a.gain = b[k]->g[k];
        a.gain2 = b[k]->big[k] > 0 ? b[k]->big[k] : a.gain;
        if (!isf(a.v.k)) for (double q : {0.25, 0.5, 1.0, 2.0, 3.0, 4.0}) if (fabs(a.gain - q) < q * 0.1) a.gain = q;
    }
    double r = std::max(M.ax[0].gain2 / M.ax[0].gain, M.ax[1].gain2 / M.ax[1].gain);
    double r2 = std::min(M.ax[0].gain2 / M.ax[0].gain, M.ax[1].gain2 / M.ax[1].gain);
    M.accel = r > 1.3 || r2 < 0.75;
    for (auto& a : M.ax) {
        a.m0 = amp();
        if (M.accel) {
            // One axis may have been clamped on the large step, so share the stronger response.
            a.pw = std::clamp(log(r > 1.3 ? r : r2) / log(4.0), -1.0, 2.0);
            if (fabs(a.pw - 1) < 0.12) a.pw = 1;
        }
    }
    DBG("picked x=%08x y=%08x %s gain %.4g/%.4g big %.4g/%.4g", M.ax[0].v.a, M.ax[1].v.a, kname[M.ax[0].v.k], M.ax[0].gain, M.ax[1].gain, M.ax[0].gain2, M.ax[1].gain2);
    return true;
}

void start_cal() {
    st = CALIB; ph = P_WAIT; cal_t = ph_t = now_us(); inflight = false;
    cands.clear(); si = 0; tries = 0; fast = false; panel = false;
    if (!attempt) net[0] = net[1] = 0;
    // Equal steps keep accelerated motion consistent. Net displacement is zero away from edges.
    int a = amp();
    plan = {{a, a, false}, {-a, -a, false}, {-a, -a, false}, {a, 0, false}, {0, a, false},
            {a, a, false}, {-a, -a, false}, {a * 4, a * 4, true}, {-a * 4, -a * 4, true}};
    DBG("calibrating (%s)", src == DI ? "dinput" : src == DOS ? "dos" : "setcursorpos");
}

// ---- steering ----
double tgt[2]; bool steering; u64 steer_t;
int iters, stuck[2], dead_n;
double before[2];

double norm_of(int k, double v) { return (v - M.ax[k].org) / M.ax[k].span; }
double val_of(int k, double n) { return M.ax[k].org + n * M.ax[k].span; }
int scr(int k) { return std::max(1, k ? g_screen_h : g_screen_w); }

// One closed-loop step towards game-space target t. Returns true when there is nothing left to do.
bool steer(const double t[2]) {
    int out[2] = {0, 0};
    for (int k = 0; k < 2; k++) {
        Axis& a = M.ax[k];
        double v = get(a.v), err = t[k] - v;
        before[k] = v;
        double px = fabs(a.span) / scr(k);
        if (fabs(err) < std::max(px * 0.75, fabs(a.gain) * 0.6)) continue;
        if (stuck[k] >= 2) continue;
        double want = err / a.gain;
        if (M.accel) {
            // err = gain * m0 * (m / m0) ^ (1 + pw)
            double q = fabs(err / a.gain) / a.m0;
            double m = a.m0 * pow(q, 1 / (1 + a.pw));
            if (m > a.m0 * 4) m *= 0.9;
            want = want < 0 ? -m : m;
        }
        double lim = 2000;
        if (src == WARP) lim = std::min<double>(lim, scr(k) / 2 - 4);
        int o = int(lround(std::clamp(want, -lim, lim)));
        if (!o) o = want > 0 ? 1 : -1;
        out[k] = o;
    }
    if (!out[0] && !out[1]) return true;
    feed(out[0], out[1]);
    iters++;
    return false;
}
// Learn from the step just applied.
void observe() {
    for (int k = 0; k < 2; k++) {
        if (!fed[k]) continue;
        Axis& a = M.ax[k];
        double d = get(a.v) - before[k];
        if (d == 0 || !std::isfinite(d)) { stuck[k]++; continue; }
        stuck[k] = 0;
        double g = d / fed[k];
        if (g * a.gain <= 0) continue;
        double m = abs(fed[k]);
        double pred = a.gain * (M.accel ? pow(m / a.m0, a.pw) : 1);
        double r = g / pred;
        if (r < 0.2 || r > 5) continue;
        if (M.accel) {
            if (m >= a.m0 * 2) a.pw = std::clamp(a.pw + 0.5 * log(r) / log(m / a.m0), -0.8, 2.5);
            else if (m >= a.m0 / 2) a.gain *= 0.7 + 0.3 * r;
        } else if (m >= 8 && fabs(r - 1) > 0.1) a.gain *= 0.7 + 0.3 * r;
    }
}

// ---- mapping game units to the screen ----
bool map_axes() {
    // lo/hi are in the order of travel, so hi < lo on an inverted axis.
    double ext[2], lo[2], mn[2], mx[2];
    for (int k = 0; k < 2; k++) {
        lo[k] = M.ax[k].lo; ext[k] = fabs(M.ax[k].hi - lo[k]); if (ext[k] <= 0) return false;
        mn[k] = std::min(lo[k], M.ax[k].hi); mx[k] = std::max(lo[k], M.ax[k].hi);
    }
    bool ints = !isf(M.ax[0].v.k);
    auto set = [&](double ox, double sx, double oy, double sy) {
        double o[2] = {ox, oy}, s[2] = {sx, sy};
        for (int k = 0; k < 2; k++) { bool inv = M.ax[k].gain < 0; M.ax[k].org = inv ? o[k] + s[k] : o[k]; M.ax[k].span = inv ? -s[k] : s[k]; }
    };
    double W = g_screen_w, H = g_screen_h;
    auto fits = [&](double w, double h) {
        double e = ints ? 1 : 0, z = ints ? 2 : w * 0.01;
        return mn[0] >= -z && mn[0] <= w * 0.05 && mn[1] >= -z && mn[1] <= h * 0.05 &&
               mx[0] >= w * 0.9 && mx[0] <= w * 1.01 + e && mx[1] >= h * 0.9 && mx[1] <= h * 1.01 + e;
    };
    std_map = true;
    if (fits(W, H)) { set(0, W, 0, H); return true; }
    static const int res[][2] = {{640, 480}, {800, 600}, {1024, 768}, {320, 200}, {320, 240}, {512, 384}, {1280, 960}, {1280, 1024}, {400, 300}, {640, 400}, {640, 350}, {1600, 1200}};
    if (ints) for (auto& r : res) if (fits(r[0], r[1])) { set(0, r[0], 0, r[1]); return true; }
    for (double u : {1.0, 100.0, 1000.0, 256.0, 1024.0, 4096.0, 65536.0}) if (fits(u, u)) { set(0, u, 0, u); return true; }
    for (double u : {1.0, 100.0, 1000.0}) if (fabs(mn[0] + u) < u * 0.05 && fabs(mx[0] - u) < u * 0.1 && fabs(mn[1] + u) < u * 0.05 && fabs(mx[1] - u) < u * 0.1) { set(-u, 2 * u, -u, 2 * u); return true; }
    // Otherwise trust the measured range if it has a screen-like shape.
    std_map = false;
    double aspect = (ext[0] / fabs(M.ax[0].gain)) / (ext[1] / fabs(M.ax[1].gain));
    if (aspect < 0.6 || aspect > 3) return false;
    for (int k = 0; k < 2; k++) {
        bool zero = fabs(mn[k]) < ext[k] * 0.1, centred = fabs(mn[k] + mx[k]) < ext[k] * 0.1;
        if (!zero && !centred) return false;
    }
    double px = ints ? 1 : 0;
    set(mn[0], ext[0] + px, mn[1], ext[1] + px);
    return true;
}

// Most games keep plain pixel coordinates. Try that before sweeping to the corners.
bool guess_axes() {
    for (int k = 0; k < 2; k++) {
        Axis& a = M.ax[k]; double v = get(a.v), g = a.gain;
        if (g < 0.25 || g > 8 || v < 0 || v > scr(k)) return false;
        if (fabs(g * 4 - round(g * 4)) > 0.02) return false;
    }
    for (int k = 0; k < 2; k++) { Axis& a = M.ax[k]; a.org = 0; a.span = scr(k); a.lo = 0; a.hi = scr(k); }
    std_map = true;
    return true;
}
void sweep() { fast = false; tries = 0; shot_a.clear(); waiting_draw = false; phase(P_HI); }

void lock() {
    finish_cal();
    st = LOCKED; fails = 0; dead_n = 0; M.guessed = fast; M.sw = g_screen_w; M.sh = g_screen_h;
    std::erase_if(known, [](const Model& m) { return m.ax[0].v.a == M.ax[0].v.a; });
    known.insert(known.begin(), M);
    if (known.size() > 4) known.pop_back();
    logf("mouse: cursor at %08x,%08x (%s) gain %.3g/%.3g%s range %g..%g x %g..%g in %.1fs", M.ax[0].v.a, M.ax[1].v.a, kname[M.ax[0].v.k],
         M.ax[0].gain, M.ax[1].gain, M.accel ? " accelerated" : "", M.ax[0].org, M.ax[0].org + M.ax[0].span, M.ax[1].org, M.ax[1].org + M.ax[1].span, (now_us() - cal_t) / 1e6);
    steering = false;
}
void begin_steer() { steering = true; steer_t = now_us(); iters = 0; stuck[0] = stuck[1] = 0; }

void phase(Phase p) { ph = p; ph_t = now_us(); ph_f = g_frames; pushes = 0; iters = 0; stuck[0] = stuck[1] = 0; }
bool drawn(u64 n) { return (g_frames >= ph_f + 2 && n - ph_t > 30000) || n - ph_t > 200000; }
double PA[2], PB[2];
void probes() {
    PA[0] = 0.35; PA[1] = 0.4; PB[0] = 0.65; PB[1] = 0.62;
    if (panel) for (int k = 0; k < 2; k++) {
        Axis& a = M.ax[k];
        PA[k] = norm_of(k, a.lo + (a.hi - a.lo) * 0.25); PB[k] = norm_of(k, a.lo + (a.hi - a.lo) * 0.75);
    }
}
// A cursor confined to part of the screen, in pixels relative to that part.
bool panel_axes() {
    for (int k = 0; k < 2; k++) {
        Axis& a = M.ax[k]; double ext = a.hi - a.lo;
        if (isf(a.v.k) || fabs(a.gain - 1) > 0.3 || ext < 60 || ext > scr(k)) return false;
    }
    for (int k = 0; k < 2; k++) { M.ax[k].org = 0; M.ax[k].span = scr(k); }
    panel = true; std_map = false;
    return true;
}
// Finds two spots of change d apart and returns the top-left of the first.
bool find_pair(const Mask& m, int dx, int dy, int& ox, int& oy) {
    std::vector<int> S((GW + 1) * (GH + 1), 0);
    for (int y = 0; y < GH; y++) for (int x = 0; x < GW; x++)
        S[(y + 1) * (GW + 1) + x + 1] = m[y * GW + x] + S[y * (GW + 1) + x + 1] + S[(y + 1) * (GW + 1) + x] - S[y * (GW + 1) + x];
    const int R = 8;
    auto box = [&](int x, int y) { return S[(y + R) * (GW + 1) + x + R] - S[y * (GW + 1) + x + R] - S[(y + R) * (GW + 1) + x] + S[y * (GW + 1) + x]; };
    int best = 0;
    for (int y = 0; y + dy + R <= GH; y++) for (int x = 0; x + dx + R <= GW; x++) {
        int a = box(x, y), b = box(x + dx, y + dy), s = std::min(a, b) * 2 - abs(a - b) / 2;
        if (s > best) { best = s; ox = x; oy = y; }
    }
    if (best < 8) return false;
    // Tighten onto the top-left corner of the sprite, where arrow hotspots usually are.
    int tx = ox + R, ty = oy + R;
    for (int y = std::max(0, oy - 3); y < std::min(GH, oy + R); y++) for (int x = std::max(0, ox - 3); x < std::min(GW, ox + R); x++)
        if (m[y * GW + x] && x + dx < GW && y + dy < GH && m[(y + dy) * GW + x + dx]) { tx = std::min(tx, x); ty = std::min(ty, y); }
    if (tx < ox + R) { ox = tx; oy = ty; }
    return true;
}

void cal_tick(u64 n) {
    if (n - cal_t > 8000000) return fail("timeout");
    if (!settled(n)) return;
    switch (ph) {
    case P_WAIT:
        if (n - ph_t < 30000) return;
        snapshot();
        ph = P_SCAN; si = 0;
        feed(plan[0].dx, plan[0].dy);
        return;
    case P_SCAN: {
        Step s = plan[si]; s.dx = fed[0]; s.dy = fed[1];
        if (si == 0) collect(s.dx, s.dy, true);
        else if (si <= 2) {
            filter(s);
            collect(s.dx, s.dy, false);
            // Drop duplicates gathered twice.
            std::stable_sort(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.v.a != b.v.a ? a.v.a < b.v.a : a.v.k < b.v.k; });
            cands.erase(std::unique(cands.begin(), cands.end(), [](const Cand& a, const Cand& b) { return a.v.a == b.v.a && a.v.k == b.v.k; }), cands.end());
            if (si == 2) std::vector<Blk>().swap(snap);
        } else filter(s);
        DBG("step %zu (%d,%d): %zu candidates", si, s.dx, s.dy, cands.size());
        if (si >= 2 && cands.empty()) return fail("nothing follows the mouse");
        if (++si < plan.size()) { feed(plan[si].dx, plan[si].dy); return; }
        if (!choose()) {
            if (!attempt) { attempt = 1; start_cal(); return; }
            attempt = 0; return fail("no consistent pair");
        }
        if (guess_axes()) { fast = true; probes(); phase(P_A); waiting_draw = false; return; }
        phase(P_HI);
        [[fallthrough]];
    }
    case P_HI: case P_LO: {
        int dir = ph == P_HI ? 1 : -1;
        double v[2] = {get(M.ax[0].v), get(M.ax[1].v)};
        if (pushes) {
            for (int k = 0; k < 2; k++) { if (v[k] == prev[k]) stuck[k]++; else stuck[k] = 0; }
        }
        bool done = stuck[0] >= 2 && stuck[1] >= 2;
        if (!done && pushes > 24) return fail("unbounded motion");
        if (!done) {
            int o[2];
            for (int k = 0; k < 2; k++) {
                prev[k] = v[k];
                double mag = std::min(2400.0, 150.0 * pow(1.6, pushes));
                if (src == WARP) mag = scr(k) / 2 - 4;
                o[k] = stuck[k] >= 2 ? 0 : int(dir * mag);
            }
            pushes++;
            feed(o[0], o[1]);
            return;
        }
        for (int k = 0; k < 2; k++) (dir > 0 ? M.ax[k].hi : M.ax[k].lo) = v[k];
        if (dir > 0) { phase(P_LO); return; }
        DBG("range %g..%g, %g..%g", M.ax[0].lo, M.ax[0].hi, M.ax[1].lo, M.ax[1].hi);
        bool sub = !isf(M.ax[0].v.k) && (M.ax[0].hi - M.ax[0].lo < g_screen_w * 0.45 || M.ax[1].hi - M.ax[1].lo < g_screen_h * 0.45);
        if (sub ? !panel_axes() && !map_axes() : !map_axes() && !panel_axes()) return fail("range is not screen-like");
        probes();
        phase(P_A); waiting_draw = false;
        return;
    }
    case P_A: case P_B: {
        const double* P = ph == P_A ? PA : PB;
        if (!waiting_draw) {
            if (iters) observe();
            double t[2] = {val_of(0, P[0]), val_of(1, P[1])};
            if (iters < 30 && !steer(t)) return;
            waiting_draw = true; ph_t = n; ph_f = g_frames;
            return;
        }
        if (!drawn(n)) return;
        waiting_draw = false;
        if (ph == P_A) {
            if (tries == 0 || tries == 2) {
                shot_a = grab(); tries++; waiting_draw = true; ph_t = n; ph_f = g_frames; return;
            }
            shot_a2 = grab();
            for (int k = 0; k < 2; k++) pa[k] = norm_of(k, get(M.ax[k].v));
            phase(P_B);
            return;
        }
        shot_b = grab();
        for (int k = 0; k < 2; k++) pb[k] = norm_of(k, get(M.ax[k].v));
        ph = P_CHECK;
        [[fallthrough]];
    }
    case P_CHECK: {
        Mask noise = diff(shot_a, shot_a2), d = diff(shot_a2, shot_b);
        for (size_t i = 0; i < d.size(); i++) if (noise[i]) d[i] = 0;
        double f = frac(d), nf = frac(noise);
        int na = near_count(d, pa[0], pa[1]), nb = near_count(d, pb[0], pb[1]);
        DBG("check: moved to %.2f,%.2f and %.2f,%.2f; change %.3f noise %.3f near %d/%d", pa[0], pa[1], pb[0], pb[1], f, nf, na, nb);
        bool off = fabs(pa[0] - PA[0]) > 0.05 || fabs(pa[1] - PA[1]) > 0.05 || fabs(pb[0] - PB[0]) > 0.05 || fabs(pb[1] - PB[1]) > 0.05;
        bool seen = na >= 3 && nb >= 3 && na + nb >= 8;
        // With a busy background the spots have to stand out.
        if (seen && (f > 0.05 || nf > 0.05)) {
            double base = std::max(f, 0.01) * 324;
            seen = na > base * 1.5 && nb > base * 1.5;
            if (!seen && std_map && !fast && nf > 0.05) seen = true;  // can't tell; the measured range vouches for it
        }
        if (fast && (off || !seen || f > 0.45)) { sweep(); return; }
        if (panel) {
            if (off) return fail("cursor does not steer");
            int dx = int(lround((pb[0] - pa[0]) * GW)), dy = int(lround((pb[1] - pa[1]) * GH)), x = 0, y = 0;
            if (dx < 6 || dy < 6 || !find_pair(d, dx, dy, x, y)) return fail("no visible cursor");
            double at[2] = {double(x) / GW, double(y) / GH};
            for (int k = 0; k < 2; k++) M.ax[k].org = val_of(k, pa[k]) - at[k] * scr(k);
            DBG("panel cursor at %.2f,%.2f", at[0], at[1]);
            lock();
            if (have_target) begin_steer();
            return;
        }
        if (fabs(pa[0] - PA[0]) > 0.05 || fabs(pa[1] - PA[1]) > 0.05 || fabs(pb[0] - PB[0]) > 0.05 || fabs(pb[1] - PB[1]) > 0.05) return fail("cursor does not steer");
        if (f > 0.45) return fail("the whole view moves");
        if (!seen && !std_map && f < 0.05 && nf < 0.02) {
            // A cursor drawn elsewhere means the mapping is off. Look for it near each guess.
            double ax_, ay_, bx_, by_;
            if (cluster(d, pb[0], pb[1], ax_, ay_) && cluster(d, ax_, ay_, bx_, by_)) {
                DBG("clusters at %.2f,%.2f and %.2f,%.2f", ax_, ay_, bx_, by_);
                if (ax_ > bx_) { std::swap(ax_, bx_); std::swap(ay_, by_); }
                double ca[2] = {ax_, ay_}, cb[2] = {bx_, by_};
                bool ok = true; double org[2], span[2];
                for (int k = 0; k < 2; k++) {
                    double r = (cb[k] - ca[k]) / (pb[k] - pa[k]);
                    if (r < 0.4 || r > 2.5) { ok = false; break; }
                    // Keep the hotspot offset out of it: scale about the origin.
                    double va = val_of(k, pa[k]), vb = val_of(k, pb[k]);
                    span[k] = (vb - va) / (cb[k] - ca[k]);
                    org[k] = va - ca[k] * span[k];
                }
                if (ok && tries < 2) {
                    for (int k = 0; k < 2; k++) { M.ax[k].org = org[k]; M.ax[k].span = span[k]; }
                    tries = 2; phase(P_A); waiting_draw = false;
                    return;
                }
            }
        }
        if (!seen) {
            // No visible cursor. Accept only pixel coordinates spanning a standard screen.
            bool plain = std_map && M.ax[0].span >= 320 && M.ax[1].span >= 200 && M.ax[0].span != M.ax[1].span;
            if (!plain || ctx == 2) return fail("no visible cursor");
        }
        lock();
        if (have_target) begin_steer();
        return;
    }
    }
}

// ---- event queue ----
struct Q { HostEvent e; u64 t; };
std::deque<Q> queue;
u64 hold_until, hold_f; u32 hold_p;
bool held[3];

void pass(const HostEvent& e, bool absolute) {
    g_mouse_abs_host = absolute; user_event(e); g_mouse_abs_host = false;
}
void deliver(const HostEvent& e) {
    if (e.type == HostEvent::MouseButton) held[std::clamp(e.button, 0, 2)] = e.down;
    pass(e, false);
}
void flush_queue(bool drop) {
    while (!queue.empty()) {
        HostEvent e = queue.front().e; queue.pop_front();
        if (e.type == HostEvent::MouseMove) { if (st == LOCKED) { tgt[0] = e.x; tgt[1] = e.y; have_target = true; } continue; }
        if (drop && e.down) continue;
        if (!e.down && !held[std::clamp(e.button, 0, 2)]) continue;
        deliver(e);
    }
}

// ---- homing fallback ----
int home_ph; double home_at[2]; bool home_known;
void home_tick(u64 n) {
    if (!steering || !settled(n)) return;
    if (home_ph == 0) { feed(-3000, -3000); home_ph = 1; return; }
    if (home_ph == 1) { feed(-3000, -3000); home_ph = 2; home_at[0] = home_at[1] = 0; return; }
    int dx = int(lround(tgt[0] * g_screen_w - home_at[0])), dy = int(lround(tgt[1] * g_screen_h - home_at[1]));
    if (!dx && !dy) { steering = false; home_known = true; return; }
    if (src == WARP) { int l = g_screen_h / 2 - 4; dx = std::clamp(dx, -l, l); dy = std::clamp(dy, -l, l); }
    feed(dx, dy); home_at[0] += fed[0]; home_at[1] += fed[1];
}

void lose(const char* why) {
    logf("mouse: lost the cursor (%s)", why);
    st = IDLE; steering = false; inflight = false; dead_n = 2; eager_done = false;
}

void lock_tick(u64 n) {
    if (!steering) return;
    if (!mapped(M.ax[0].v.a) || !mapped(M.ax[1].v.a)) return lose("memory freed");
    if (inflight) {
        if (!settled(n)) {
            // React as soon as the value changes.
            bool ch = (fed[0] && get(M.ax[0].v) != before[0]) || (fed[1] && get(M.ax[1].v) != before[1]);
            bool all = (!fed[0] || get(M.ax[0].v) != before[0]) && (!fed[1] || get(M.ax[1].v) != before[1]);
            if (!(ch && all) || src_pending()) return;
            inflight = false;
        }
        observe();
    }
    double t[2];
    for (int k = 0; k < 2; k++) {
        Axis& a = M.ax[k];
        t[k] = val_of(k, std::clamp(tgt[k], 0.0, 1.0 - 1.0 / scr(k)));
        double v = get(a.v), m = fabs(a.span) * 0.25;
        double lo = std::min(a.org, a.org + a.span), hi = std::max(a.org, a.org + a.span);
        if (!(v > lo - m && v < hi + m)) return lose("value out of range");
        t[k] = std::clamp(t[k], std::min(a.lo, a.hi), std::max(a.lo, a.hi));
    }
    if (iters > 40 || n - steer_t > 1500000) { steering = false; return; }
    if (steer(t)) {
        steering = false;
        if (stuck[0] >= 2 || stuck[1] >= 2) {
            bool mid = false;
            for (int k = 0; k < 2; k++) if (stuck[k] >= 2) {
                Axis& a = M.ax[k]; double v = get(a.v), q = norm_of(k, v);
                if (q > 0.12 && q < 0.88) mid = true;
                else if (M.guessed) { if (q > 0.5) a.hi = v; else a.lo = v; }  // found the real edge
            }
            // Ignoring us in mid-screen twice means this is no longer the cursor.
            if (mid && ++dead_n >= 2) lose("not responding");
            else if (mid) DBG("cursor did not respond");
        } else if (iters) dead_n = 0;
    }
}

// ---- source selection ----
Src detect(u64 n) {
    if (g_dos_mouse) return g_dos_mouse->active() && n - dos_t < 1500000 ? DOS : NONE;
    if (user_ui_active() && !gdi::foreign_display()) return NONE;
    bool ex = false;
    if (di_t && n - di_t < 1500000 && dinput_mouse_polled(&ex)) {
        // A shared DirectInput mouse next to a polled system cursor is usually just for buttons.
        if (ex || !(get_t && n - get_t < 1000000) || recentring) return DI;
    }
    if (recentring) {
        if (moved_t > warp_t + 300000 && n - moved_t > 600000 && (g_mx != wx || g_my != wy)) { recentring = false; wmoved = 0; }
        else return WARP;
    }
    return NONE;
}

void on_di(u32 buf, u32 len) {
    u64 n = now_us();
    di_t = n;
    if (buf && len) { di_buf = buf; di_len = len; }
    if (src == DI || src == NONE) polled();
}
void on_get() { get_t = now_us(); }
void on_set(int x, int y) {
    u64 n = now_us();
    bool moved = g_mx != x || g_my != y;
    if (x == wx && y == wy && n - warp_t < 10000000) { if (moved) wmoved++; }
    else { wx = x; wy = y; wmoved = moved; }
    warp_t = n;
    if (src == WARP) polled();
    // Recentring: the game keeps pulling the cursor back to one spot after it was moved.
    if (!recentring && wmoved >= 2 && x > 8 && y > 8 && x < g_screen_w - 8 && y < g_screen_h - 8) {
        recentring = true; logf("mouse: the game recentres the cursor at %d,%d", x, y);
    }
}
void on_dos(int) {
    dos_t = now_us();
    polled();
}
void on_rel() {
    if (feeding) return;
    if (st == CALIB) { finish_cal(); st = IDLE; inflight = false; flush_queue(false); }
    steering = false; have_target = false; home_known = false;
}
MouseHooks hooks{on_di, on_get, on_set, on_dos, on_rel};

void init() {
    inited = true;
    std::string o = g_game.get("mouseauto", "auto");
    const char* e = getenv("W98_MOUSE");
    bool force = false;
    if (e) {
        std::string v = e;
        if (v == "debug" || v == "force") { dbg = script_on = true; force = v == "force"; }
        else if (v == "1") script_on = true;
        else o = v;
    }
    if (g_verbose) dbg = true;
    enabled = o != "0";
    homing = o == "home";
    menu_only = o == "menu";
    if (o == "1") script_on = true;
    // An explicit mouseabs= keeps its own path in dinput.cpp.
    if (g_game.get("mouseabs").find(',') != std::string::npos) { if (force) g_game.opt.erase("mouseabs"); else enabled = false; }
    if (enabled) g_mouse_hooks = &hooks;
}

bool allowed() { return ctx == 1 || (ctx == 0 && !menu_only); }

void target(double x, double y) {
    tgt[0] = std::clamp(x, 0.0, 1.0); tgt[1] = std::clamp(y, 0.0, 1.0); have_target = true;
    if (st == LOCKED) begin_steer();
    else if (st == HOME) { if (!steering) { steering = true; home_ph = home_known ? 2 : 0; } }
}

void want(u64 n);
void resume() { target(tgt[0], tgt[1]); }

void update_src(u64 n) {
    Src s = detect(n);
    if (s == src) return;
    if (st == CALIB) finish_cal();
    Src old = src;
    src = s; src_t = n;
    DBG("source %d -> %d", old, s);
    if (st != IDLE || !queue.empty()) { st = IDLE; flush_queue(false); }
    st = IDLE; steering = false; inflight = false; fails = 0; retry_t = 0; eager_done = false; have_target = false;
    // The move that exposed the recentring still wants to arrive.
    if (s == WARP && pre_t && n - pre_t < 500000) { want(n); if (st == CALIB || st == LOCKED) target(pre[0], pre[1]); }
}

// Reuse a cursor found earlier in this session.
bool recall() {
    for (auto& m : known) {
        if (m.sw != g_screen_w || m.sh != g_screen_h) continue;
        bool ok = true;
        for (int k = 0; k < 2; k++) { if (!mapped(m.ax[k].v.a)) { ok = false; break; } double v = get(m.ax[k].v); if (!(v >= std::min(m.ax[k].lo, m.ax[k].hi) && v <= std::max(m.ax[k].lo, m.ax[k].hi))) ok = false; }
        if (ok && dead_n < 2) { M = m; st = LOCKED; dead_n = 0; return true; }
    }
    return false;
}

void want(u64 n) {
    // During gameplay only a cursor found earlier is used; searching would disturb mouse-look.
    if (ctx == 2 && st == IDLE && !menu_only) { recall(); return; }
    if (st == IDLE || (st == FAILED && (n > retry_t || quiet) && fails < (ctx == 1 ? 4 : 2))) {
        if (!allowed()) return;
        if (st == IDLE && recall()) return;
        if (st == IDLE && n < retry_t) return;
        shot_a.clear(); attempt = 0;
        start_cal();
    }
}

}  // namespace

void mouse_host_event(const HostEvent& e, bool absolute) {
    if (!inited) init();
    if (!enabled) return pass(e, absolute);
    if (e.type == HostEvent::Focus && !e.down) { queue.clear(); held[0] = held[1] = held[2] = false; return pass(e, absolute); }
    if (e.type != HostEvent::MouseMove && e.type != HostEvent::MouseButton) return pass(e, absolute);
    u64 n = now_us();
    update_src(n);
    if (e.type == HostEvent::MouseMove) {
        moved_t = n;
        if (!absolute) { on_rel(); return pass(e, false); }
        if (src == NONE) { pre[0] = e.x; pre[1] = e.y; pre_t = n; return pass(e, true); }
        if (!queue.empty()) {
            if (queue.back().e.type == HostEvent::MouseMove) queue.back().e = e; else queue.push_back({e, n});
            return;
        }
        want(n);
        if (st == CALIB || st == LOCKED || st == HOME) { target(e.x, e.y); return; }
        return pass(e, true);
    }
    // Buttons.
    if (src != NONE && (st == CALIB || steering || !queue.empty() || n < hold_until)) {
        queue.push_back({e, n});
        return;
    }
    deliver(e);
}

bool mouse_busy() { return st == CALIB || steering || !queue.empty(); }

void mouse_tick() {
    if (!inited) init();
    if (!enabled) return;
    u64 n = now_us();
    update_src(n);
    if (src == NONE) return;
    if (st == LOCKED && (M.sw != g_screen_w || M.sh != g_screen_h)) { lose("mode change"); dead_n = 0; }
    // In a known menu, look for the cursor before the first touch, once the picture has settled.
    if (st == IDLE && ctx == 1 && !eager_done && !no_eager && n - src_t > 1000000 && n - eager_t > 500000) {
        eager_t = n;
        Shot s = grab();
        int lit = 0; for (size_t i = 0; i < s.size(); i += 3) lit += s[i] + s[i + 1] + s[i + 2] > 90;
        if (lit > GW * GH / 5 && !eager_s.empty() && frac(diff(eager_s, s)) < 0.35) { eager_done = true; eager_s.clear(); want(n); }
        else eager_s.swap(s);
    }
    n = now_us();
    if (st == CALIB) cal_tick(n);
    else if (st == LOCKED) lock_tick(n);
    else if (st == HOME) home_tick(n);
    if (st == IDLE && !queue.empty()) {
        if (have_target) { want(n); if (st == LOCKED) begin_steer(); }
        if (st == IDLE) flush_queue(true);
    }
    if (st == FAILED && !queue.empty()) flush_queue(false);
    while (!queue.empty() && st != CALIB && !steering) {
        if (n < hold_until && !(g_frames > hold_f + 1 && polls > hold_p)) break;
        HostEvent e = queue.front().e; queue.pop_front();
        if (e.type == HostEvent::MouseMove) { target(e.x, e.y); continue; }
        deliver(e);
        // Let the game see each button change before the next one.
        hold_until = n + 120000; hold_f = g_frames; hold_p = polls;
    }
}

int mouse_mode() {
    if (!enabled) return MOUSE_NATIVE;
    if (src == NONE) return MOUSE_NATIVE;
    switch (st) {
    case LOCKED: case HOME: return MOUSE_LOCKED;
    case FAILED: return ctx == 1 && fails < 2 && quiet ? MOUSE_PENDING : MOUSE_RELATIVE;
    case CALIB: return MOUSE_PENDING;
    default: return allowed() ? MOUSE_PENDING : MOUSE_RELATIVE;
    }
}

// 1: a menu, search right away. 2: gameplay, only reuse a known cursor. 0: search on demand.
void mouse_context(int c) {
    if (c == ctx) return;
    ctx = c;
    DBG("context %d", c);
    if (c == 2) {
        if (st == CALIB) { finish_cal(); st = IDLE; inflight = false; }
        if (st == HOME || (st == LOCKED && menu_only)) { st = IDLE; steering = false; dead_n = 0; }
        flush_queue(true);
    } else {
        if (st == FAILED) st = IDLE;
        fails = 0; retry_t = 0; eager_done = false; dead_n = 0;
    }
}

bool mouse_script() { if (!inited) init(); return enabled && script_on; }

void mouse_command(const std::string& a) {
    if (!inited) init();
    if (a == "menu") return mouse_context(1);
    if (a == "play") return mouse_context(2);
    if (a == "auto") return mouse_context(0);
    if (a == "debug") { dbg = true; return; }
    if (a == "lazy") { no_eager = true; return; }
    if (a == "eager") { no_eager = false; return; }
    if (a == "reset") { finish_cal(); known.clear(); st = IDLE; fails = 0; retry_t = 0; dead_n = 0; return; }
    static const char* sn[] = {"idle", "calibrating", "locked", "failed", "homing"};
    if (st == LOCKED) {
        double x = get(M.ax[0].v), y = get(M.ax[1].v);
        logf("mouse: locked at %.0f,%.0f (target %.0f,%.0f) raw %g,%g", norm_of(0, x) * g_screen_w, norm_of(1, y) * g_screen_h, tgt[0] * g_screen_w, tgt[1] * g_screen_h, x, y);
    } else logf("mouse: %s (source %d, screen %dx%d, at %d,%d)", sn[st], src, g_screen_w, g_screen_h, g_mx, g_my);
}
