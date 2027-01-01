// Frame recorder for headless captures. Off unless W98_REC or the `rec` script command turns it on.
// Presented frames go to ffmpeg at a constant 60 fps. FILE.csv lists, for every output frame, its time in the
// video, when its source frame was presented, and its offset in the W98_WAV recording.
// The guest clock stops while a frame is read back and written, so encoding never slows the game.
#include "core.h"
#include <TargetConditionals.h>
#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern void (*g_present_hook)(const u32* px, int w, int h);  // src/host/mtlcore.mm
extern u64 g_wav_t0;                                         // src/audio/mixer.cpp
void rec_stop();

#if TARGET_OS_IPHONE
void rec_init(const std::string&, bool) {}
void rec_start(const std::string&) { logf("rec: only available on macOS"); }
void rec_stop() {}
#else
static const double PERIOD = 1e6 / 60;
static struct {
    bool on = false, have = false;
    std::string path, fallback, dir;
    FILE *pipe = nullptr, *csv = nullptr;
    int w = 0, h = 0;
    u64 t0 = 0, src = 0, out = 0, presented = 0;
    std::vector<u32> cur, in;
} R;

static std::string quote(const std::string& s) {
    std::string o = "'";
    for (char c : s) o += c == '\'' ? std::string("'\\''") : std::string(1, c);
    return o + "'";
}

static bool open_out(int w, int h) {
    R.w = w & ~1; R.h = h & ~1;
    if (R.w < 2 || R.h < 2) return false;
    // Small 2D frames keep full chroma so pixel art stays crisp.
    std::string fmt = R.w <= 800 ? "yuv444p" : "yuv420p";
    std::string cmd = "exec ffmpeg -loglevel error -y -f rawvideo -pix_fmt bgra -s " + std::to_string(R.w) + "x" + std::to_string(R.h) +
        " -r 60 -i - -vf scale=out_color_matrix=bt709 -c:v libx264 -preset veryfast -crf 12 -pix_fmt " + fmt +
        " -colorspace bt709 -color_primaries bt709 -color_trc bt709 " + quote(R.path);
    signal(SIGPIPE, SIG_IGN);
    R.pipe = popen(cmd.c_str(), "w");
    if (!R.pipe) return false;
    R.csv = fopen((R.path + ".csv").c_str(), "w");
    if (R.csv) fprintf(R.csv, "frame,pts,source,wav\n");
    R.cur.assign(size_t(R.w) * R.h, 0xff000000);
    logf("rec: %s %dx%d, wav offset %.3fs", R.path.c_str(), R.w, R.h, g_wav_t0 ? (double(R.t0) - double(g_wav_t0)) / 1e6 : 0.);
    return true;
}

static void emit_until(u64 n) {
    for (; R.pipe && R.out < n; R.out++) {
        if (fwrite(R.cur.data(), 4, R.cur.size(), R.pipe) != R.cur.size()) { logf("rec: ffmpeg stopped"); rec_stop(); return; }
        if (R.csv) fprintf(R.csv, "%llu,%.6f,%.6f,%.6f\n", (unsigned long long)R.out, R.out / 60., (R.src - R.t0) / 1e6,
                           g_wav_t0 ? (double(R.t0) - double(g_wav_t0)) / 1e6 + R.out / 60. : 0.);
    }
}

static void take(const u32* px, int w, int h) {
    u64 t = now_us();
    clock_pause(true);
    if (!px) {
        if (host_capture(R.in, w, h)) px = R.in.data();
    }
    if (px && !R.have) {
        R.t0 = t;
        R.have = open_out(w, h);
        if (!R.have) { logf("rec: cannot start ffmpeg"); R.on = false; g_present_hook = nullptr; }
    } else if (px) {
        // Give each frame the nearest slot. A game running near 60 fps advances exactly one slot per frame
        // while it stays within a slot of the clock, which hides presentation jitter.
        double pos = (t - R.t0) / PERIOD, gap = (t - R.src) / PERIOD;
        u64 slot = u64(std::llround(pos));
        if (gap > 0.5 && gap < 1.5 && fabs(pos - double(R.out + 1)) < 1.0) slot = R.out + 1;
        else if (gap > 1.6 && gap < 2.4 && fabs(pos - double(R.out + 2)) < 0.75) slot = R.out + 2;
        emit_until(slot);
    }
    if (px && R.on) {
        if ((w & ~1) == R.w && (h & ~1) == R.h) {
            for (int y = 0; y < R.h; y++) memcpy(&R.cur[size_t(y) * R.w], px + size_t(y) * w, size_t(R.w) * 4);
        } else {  // a later mode change is fitted into the first size
            double s = std::min(double(R.w) / w, double(R.h) / h);
            int fw = std::max(1, int(w * s)), fh = std::max(1, int(h * s)), ox = (R.w - fw) / 2, oy = (R.h - fh) / 2;
            std::fill(R.cur.begin(), R.cur.end(), 0xff000000u);
            for (int y = 0; y < fh; y++) for (int x = 0; x < fw; x++)
                R.cur[size_t(oy + y) * R.w + ox + x] = px[size_t(y * h / fh) * w + x * w / fw];
        }
        R.src = t; R.presented++;
    }
    clock_pause(false);
}

static void hook(const u32* px, int w, int h) { take(px, w, h); }

void rec_start(const std::string& name) {
    if (R.on) rec_stop();
    std::string p = name.empty() ? R.fallback : name;
    if (p.empty()) p = cfg.id + ".mp4";
    if (!name.empty() || R.fallback.empty()) {
        if (p.find('/') == p.npos) p = R.dir + "/" + p;
        if (p.find('.', p.rfind('/') + 1) == p.npos) p += ".mp4";
    }
    R.path = p; R.on = true; R.have = false; R.out = R.presented = 0;
    g_present_hook = hook;
    take(nullptr, 0, 0);  // begin with whatever is on screen
}

void rec_stop() {
    if (!R.on) return;
    R.on = false; g_present_hook = nullptr;
    if (!R.have) { logf("rec: no frames"); return; }
    u64 n = std::max<u64>(R.out + 1, u64(std::llround((now_us() - R.t0) / PERIOD)));
    emit_until(n);
    int st = pclose(R.pipe); R.pipe = nullptr;
    if (R.csv) { fclose(R.csv); R.csv = nullptr; }
    logf("rec: wrote %llu frames (%.1fs, %.1f presented fps) to %s%s", (unsigned long long)R.out, R.out / 60.,
         R.presented * 60. / std::max<u64>(R.out, 1), R.path.c_str(), st ? " (ffmpeg failed)" : "");
}

void rec_init(const std::string& dir, bool deferred) {
    R.dir = dir;
    const char* e = getenv("W98_REC");
    if (!e || !*e) return;
    R.fallback = e;
    if (!deferred) rec_start("");
}
#endif
