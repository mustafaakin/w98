// VGA scan-out and 4:3 presentation.
#include "dvga.h"
#include <cstdlib>
#include <vector>

extern u64 g_frames;

namespace dos::vga {

static std::vector<u32> nat, out;
static std::vector<u32> lut16;
static int lut16bpp;
static u64 nib[4][256];  // plane byte -> eight pixel nibbles
static bool nib_ok;

static void init_nib() {
    for (int p = 0; p < 4; p++)
        for (int b = 0; b < 256; b++) {
            u64 v = 0;
            for (int x = 0; x < 8; x++) if (b & (0x80 >> x)) v |= u64(1 << p) << (x * 8);
            nib[p][b] = v;
        }
    nib_ok = true;
}

static inline u32 ma_index(u32 ma) { return ma & 0xffff; }

// Walks scan lines the way the CRTC does, calling fn(y, ma, rowscan, bottom) once per output line.
template <class F> static void scan(bool per_row, F fn) {
    u32 ma = V.shown + ((V.cr[8] >> 5) & 3);
    int rs = V.cr[8] & 0x1f, sub = 0, y = 0;
    bool bottom = false;
    for (int l = 0; l < V.vlines && y < V.h; l++) {
        if (l == V.split) { ma = 0; rs = 0; sub = 0; bottom = true; }
        if (sub == 0 && (per_row || rs == 0 || l == 0)) fn(y++, ma, rs, bottom);
        if (++sub >= V.dscan) {
            sub = 0;
            if (++rs >= V.maxscan) { rs = 0; ma += V.stride; }
        }
    }
    while (y < V.h) { std::fill_n(&nat[size_t(y) * V.w], V.w, 0xff000000u); y++; }
}

// CGA/Hercules interleave: row scan bits replace address bits. Odd/even data is packed at half the CPU offset.
static inline u32 cga_ma(u32 ma, int rs) {
    int b = V.wordmode ? 12 : 13;
    if (!(V.cr[0x17] & 1)) ma = (ma & ~(1u << b)) | ((rs & 1) << b);
    if (!(V.cr[0x17] & 2)) ma = (ma & ~(2u << b)) | ((rs & 2) << b);
    return ma;
}

static inline int pan_for(bool bottom) {
    if (bottom && (V.ac[0x10] & 0x20)) return 0;
    int p = V.pan & 15;
    if (V.rk == K_256) return (p & 7) >> 1;
    if (V.rk == K_TEXT && !(V.seq[1] & 1)) return p >= 8 ? 0 : p + 1 > 7 ? 7 : p + 1;
    return p & 7;
}

static void draw_planar() {
    bool cga = !(V.cr[0x17] & 1);
    alignas(16) u8 line[256 * 8 + 16];
    scan(cga, [&](int y, u32 ma, int rs, bool bottom) {
        ma = cga_ma(ma, rs);
        int n = V.chars + 1;
        for (int i = 0; i < n; i++) {
            u32 d = vram[ma_index(ma + i)];
            u64 px = nib[0][d & 255] | nib[1][(d >> 8) & 255] | nib[2][(d >> 16) & 255] | nib[3][d >> 24];
            memcpy(line + i * 8, &px, 8);
        }
        const u8* s = line + pan_for(bottom);
        u32* o = &nat[size_t(y) * V.w];
        for (int x = 0; x < V.w; x++) o[x] = V.pal16[s[x]];
    });
}

static void draw_cga4() {
    bool cga = !(V.cr[0x17] & 1);
    u8 line[256 * 8 + 16];
    scan(cga, [&](int y, u32 ma, int rs, bool bottom) {
        ma = cga_ma(ma, rs);
        u8* d = line;
        for (int i = 0; i <= V.chars; i++) {
            u32 v = vram[ma_index(ma + i)];
            for (int k = 0; k < 2; k++, v >>= 8) {
                d[0] = (v >> 6) & 3; d[1] = (v >> 4) & 3; d[2] = (v >> 2) & 3; d[3] = v & 3; d += 4;
            }
        }
        const u8* s = line + pan_for(bottom);
        u32* o = &nat[size_t(y) * V.w];
        for (int x = 0; x < V.w; x++) o[x] = V.pal16[s[x]];
    });
}

static void draw_256() {
    bool cga = !(V.cr[0x17] & 1);
    scan(cga, [&](int y, u32 ma, int rs, bool bottom) {
        ma = cga_ma(ma, rs);
        u32 a = (ma * 4 + pan_for(bottom)) & 0x3ffff;
        const u8* m = vb();
        u32* o = &nat[size_t(y) * V.w];
        int w = V.w;
        if (a + w <= 0x40000) for (int x = 0; x < w; x++) o[x] = V.pal[m[a + x]];
        else for (int x = 0; x < w; x++) o[x] = V.pal[m[(a + x) & 0x3ffff]];
    });
}

u32 font_block(int b) {
    static const u32 off[8] = {0x0000, 0x4000, 0x8000, 0xc000, 0x2000, 0x6000, 0xa000, 0xe000};
    return off[b & 7];
}

static bool blink_phase(int period) { return (now() / 1000000 / period) & 1; }

static void draw_text(const MouseCursor& mc) {
    u8 s3 = V.seq[3];
    u32 fa = font_block(((s3 >> 2) & 3) | ((s3 >> 3) & 4));  // attribute bit 3 set
    u32 fb = font_block((s3 & 3) | ((s3 >> 2) & 4));
    bool two = fa != fb;
    bool blink = V.ac[0x10] & 8, hide = blink && blink_phase(230);
    bool mono = V.ac[0x10] & 2;
    int ul = V.cr[0x14] & 0x1f;
    u32 cur = (V.cr[0x0e] << 8) | V.cr[0x0f];
    int cs = V.cr[0x0a] & 0x1f, ce = V.cr[0x0b] & 0x1f;
    bool curon = !(V.cr[0x0a] & 0x20) && !blink_phase(230);
    int mcell = -1;
    if (mc.visible && mc.text && mc.w > 0 && mc.h > 0) {
        int rows = std::max(1, V.h / V.maxscan);
        mcell = (mc.y * rows / mc.h) * V.chars + mc.x * V.chars / mc.w;
    }
    u8 line[256 * 8 + 16];
    int row = 0;
    scan(true, [&](int y, u32 ma, int rs, bool bottom) {
        int pan = pan_for(bottom);
        bool crow = curon && (cs <= ce ? (rs >= cs && rs <= ce) : (rs >= cs || rs <= ce));
        for (int i = 0; i <= V.chars; i++) {
            u32 a = ma + i;
            u32 d = vram[ma_index(a)];
            u8 ch = d, at = d >> 8;
            if (mcell >= 0 && row * V.chars + i == mcell && i < V.chars) {
                u16 c = ((ch | at << 8) & mc.tmask) ^ mc.tcur;
                ch = c; at = c >> 8;
            }
            u32 f = (at & 8) ? fa : fb;
            u8 bits = plane(2, f + ch * 32 + rs);
            u8 fg = at & (two ? 7 : 15), bg = (at >> 4) & (blink ? 7 : 15);
            if (mono && (at & 7) == 1 && rs == ul) bits = 0xff;
            if (hide && (at & 0x80)) bits = 0;
            if (crow && (a & 0xffff) == cur) bits = 0xff;
            u8* o = line + i * 8;
            for (int x = 0; x < 8; x++) o[x] = (bits & (0x80 >> x)) ? fg : bg;
        }
        u32* o = &nat[size_t(y) * V.w];
        for (int x = 0; x < V.w; x++) o[x] = V.pal16[line[x + pan]];
        if (rs == V.maxscan - 1) row++;
    });
}

static void build_lut16(int bpp) {
    if (lut16bpp == bpp) return;
    lut16.resize(65536);
    lut16bpp = bpp;
    for (u32 i = 0; i < 65536; i++) {
        u32 r, g, b = i & 31;
        b = (b << 3) | (b >> 2);
        if (bpp == 15) { r = (i >> 10) & 31; g = (i >> 5) & 31; g = (g << 3) | (g >> 2); }
        else { r = i >> 11; g = (i >> 5) & 63; g = (g << 2) | (g >> 4); }
        r = (r << 3) | (r >> 2);
        lut16[i] = 0xff000000u | r << 16 | g << 8 | b;
    }
}

static void draw_svga() {
    const Svga& s = V.sv;
    if (s.bpp == 15 || s.bpp == 16) build_lut16(s.bpp);
    u32 need = s.w * s.bytespp;
    for (int y = 0; y < s.h; y++) {
        u32* o = &nat[size_t(y) * s.w];
        u64 a = u64(s.start) + u64(y) * s.pitch;
        if (a + need > svsize) { std::fill_n(o, s.w, 0xff000000u); continue; }
        const u8* m = svmem + a;
        switch (s.bpp) {
        case 8: for (int x = 0; x < s.w; x++) o[x] = V.pal[m[x]]; break;
        case 15: case 16: {
            const u32* l = lut16.data();
            for (int x = 0; x < s.w; x++) { u16 v; memcpy(&v, m + x * 2, 2); o[x] = l[v]; }
            break;
        }
        case 24: for (int x = 0; x < s.w; x++, m += 3) o[x] = 0xff000000u | m[2] << 16 | m[1] << 8 | m[0]; break;
        default: for (int x = 0; x < s.w; x++) { u32 v; memcpy(&v, m + x * 4, 4); o[x] = v | 0xff000000u; } break;
        }
    }
}

static void draw_mouse(const MouseCursor& mc) {
    if (!mc.visible || mc.text || !mc.mask || mc.w <= 0 || mc.h <= 0 || V.rk == K_TEXT) return;
    int x0 = mc.x * V.w / mc.w - mc.hx, y0 = mc.y * V.h / mc.h - mc.hy;
    for (int j = 0; j < 16; j++) {
        int y = y0 + j;
        if (y < 0 || y >= V.h) continue;
        for (int i = 0; i < 16; i++) {
            int x = x0 + i;
            if (x < 0 || x >= V.w) continue;
            u16 b = 0x8000 >> i;
            bool sm = mc.mask[j] & b, cm = mc.mask[16 + j] & b;
            u32& p = nat[size_t(y) * V.w + x];
            if (!sm) p = cm ? 0xffffffffu : 0xff000000u;
            else if (cm) p ^= 0x00ffffffu;
        }
    }
}

// ------------------------------------------------------------------ 4:3 resampling
struct Tap { int i; u32 w; };  // weight of sample i+1, 0..256
static std::vector<Tap> tx, ty;
static std::vector<u32> rowbuf;
static int sw_, sh_, ow_, oh_;

static void taps(std::vector<Tap>& t, int src, int dst) {
    t.resize(dst);
    for (int d = 0; d < dst; d++) {
        // Area coverage: blend only where an output pixel straddles two source pixels.
        double a = double(d) * src / dst, b = double(d + 1) * src / dst;
        int i = int(a + 1e-9);
        double over = b - (i + 1);
        u32 w = 0;
        if (over > 1e-6 && i + 1 < src) {
            w = u32(std::min(1.0, over / (b - a)) * 256 + 0.5);
            if (w >= 256) { i++; w = 0; }
        }
        t[d] = {std::min(i, src - 1), w};
    }
}

static inline u32 mix(u32 a, u32 b, u32 w) {
    u32 iw = 256 - w;
    u32 rb = (((a & 0xff00ff) * iw + (b & 0xff00ff) * w) >> 8) & 0xff00ff;
    u32 g = (((a & 0x00ff00) * iw + (b & 0x00ff00) * w) >> 8) & 0x00ff00;
    return 0xff000000u | rb | g;
}

static void setup_scale(int w, int h) {
    sw_ = w; sh_ = h;
    if (w * 3 == h * 4) { ow_ = w; oh_ = h; return; }
    int ow = w < 640 ? w * 2 : w;
    if (ow < 640) ow = 640;
    if (ow * 3 < h * 4) ow = (h * 4 + 2) / 3;
    ow = (ow + 3) & ~3;
    ow_ = ow; oh_ = ow * 3 / 4;
    taps(tx, w, ow_); taps(ty, h, oh_);
    out.resize(size_t(ow_) * oh_);
    rowbuf.resize(size_t(ow_) * h);
}

static void hscale(const u32* s, u32* d) {
    if (ow_ == sw_) { memcpy(d, s, sw_ * 4); return; }
    if (ow_ == sw_ * 2) { for (int x = 0; x < sw_; x++) d[2 * x] = d[2 * x + 1] = s[x]; return; }
    for (int x = 0; x < ow_; x++) { Tap t = tx[x]; d[x] = t.w ? mix(s[t.i], s[t.i + 1], t.w) : s[t.i]; }
}

static void rescale() {
    const u32* src = nat.data();
    if (ow_ != sw_) {
        for (int y = 0; y < sh_; y++) hscale(&nat[size_t(y) * sw_], &rowbuf[size_t(y) * ow_]);
        src = rowbuf.data();
    }
    for (int y = 0; y < oh_; y++) {
        Tap t = ty[y];
        const u32* a = src + size_t(t.i) * ow_;
        u32* d = &out[size_t(y) * ow_];
        if (!t.w) memcpy(d, a, ow_ * 4);
        else { const u32* b = a + ow_; for (int x = 0; x < ow_; x++) d[x] = mix(a[x], b[x], t.w); }
    }
}

void announce() { if (V.w > 0 && V.h > 0 && (g_screen_w != V.w || g_screen_h != V.h)) set_screen(V.w, V.h); }

static u32 shown_start = ~0u;
static u8 shown_pan;
static MouseCursor shown_mc;
static u16 shown_mask[32];
static int shown_blink = -1;

static void render() {
    if (!nib_ok) init_nib();
    if (V.geodirty) update_geo();
    latch_sync();
    announce();
    MouseCursor mc = mouse_cursor();
    int blink = V.rk == K_TEXT ? blink_phase(230) : 0;
    bool redraw = V.dirty || V.paldirty || V.shown != shown_start || V.pan != shown_pan || blink != shown_blink ||
                  (V.rk == K_SVGA && svphys) || sw_ != V.w || sh_ != V.h || nat.empty();
    if (mc.visible != shown_mc.visible) redraw = true;
    else if (mc.visible && (mc.x != shown_mc.x || mc.y != shown_mc.y || mc.hx != shown_mc.hx || mc.hy != shown_mc.hy ||
                            mc.tcur != shown_mc.tcur || mc.tmask != shown_mc.tmask || mc.text != shown_mc.text ||
                            (mc.mask && memcmp(mc.mask, shown_mask, sizeof shown_mask))))
        redraw = true;
    if (!redraw) return;
    if (V.paldirty) update_pal();
    if (sw_ != V.w || sh_ != V.h || nat.empty()) {
        setup_scale(V.w, V.h);
        nat.assign(size_t(V.w) * V.h, 0xff000000u);
        if (trace_level()) logf("vga: display %dx%d -> %dx%d (%.1f Hz)", V.w, V.h, ow_, oh_, 1e9 / V.frame_ns);
    }
    shown_start = V.shown; shown_pan = V.pan; shown_mc = mc; shown_blink = blink;
    if (mc.visible && mc.mask) memcpy(shown_mask, mc.mask, sizeof shown_mask);
    V.dirty = false;
    bool blank = V.rk != K_SVGA && (V.seq[1] & 0x20);
    if (blank) std::fill(nat.begin(), nat.end(), 0xff000000u);
    else switch (V.rk) {
        case K_TEXT: draw_text(mc); break;
        case K_CGA4: draw_cga4(); break;
        case K_PLANAR: draw_planar(); break;
        case K_256: draw_256(); break;
        case K_SVGA: draw_svga(); break;
        }
    if (!blank) draw_mouse(mc);
    if (ow_ != sw_ || oh_ != sh_) rescale();
}

// The picture is sampled when the beam leaves the visible area, where games that draw straight into the
// front buffer are least likely to be caught halfway. vga_frame() then shows that sample.
static u64 sampled_at;
static bool sampled;

static void arm_sample();
static void sample() {
    render();
    sampled_at = now(); sampled = true;
    arm_sample();
}
static void arm_sample() {
    u64 ph = (now() - V.tbase) % V.frame_ns;
    u64 d = ph < V.vdisp_ns ? V.vdisp_ns - ph : V.frame_ns - ph + V.vdisp_ns;
    if (d < V.frame_ns / 4) d += V.frame_ns;
    sched(d, sample);
}
void draw_init() {
    sampled = false; shown_start = ~0u; shown_mc = {};
    sw_ = sh_ = 0; nat.clear();
    arm_sample();
}

const u32* native_frame() { return nat.data(); }

}  // namespace dos::vga

namespace dos {
using namespace vga;

void cpu_frame_stat(const u32* px, int n);
void vga_frame() {
    if (!V.frame_ns) return;
    if (V.geodirty) update_geo();
    if (!sampled || now() - sampled_at > V.frame_ns * 3 / 2 || sw_ != V.w || sh_ != V.h) render();
    host_present(ow_ != sw_ || oh_ != sh_ ? out.data() : nat.data(), ow_, oh_);
    cpu_frame_stat(nat.data(), int(nat.size()));
    g_frames++;
}

}  // namespace dos
