// VGA core: registers, memory access, DAC and retrace timing.
#include "dvga.h"
#include <cstdlib>

namespace dos {

// Fallback for builds without dmem.
u32 ext_alloc_top(u32);
__attribute__((weak)) u32 ext_alloc_top(u32 n) { return ext_alloc(n); }

namespace vga {

State V;
u32 vram[0x10000 + 512];
u8* svmem;
u32 svsize, svphys;

static u32 expand[16];   // 4-bit plane mask -> 0xff per selected byte
static u32 spread[256];  // byte replicated in all four lanes
static int trace_env = -1;

int trace_level() {
    if (trace_env < 0) { const char* e = getenv("W98_VGATRACE"); trace_env = e ? atoi(e) : 0; }
    return trace_env;
}

static void init_tables() {
    for (int i = 0; i < 16; i++) {
        u32 v = 0;
        for (int p = 0; p < 4; p++) if (i >> p & 1) v |= 0xffu << (p * 8);
        expand[i] = v;
    }
    for (u32 i = 0; i < 256; i++) spread[i] = i * 0x01010101u;
}

// ------------------------------------------------------------------ access decoding
void update_access() {
    State& v = V;
    switch ((v.gc[6] >> 2) & 3) {
    case 0: v.winbase = 0xA0000; v.winsize = 0x20000; break;
    case 1: v.winbase = 0xA0000; v.winsize = 0x10000; break;
    case 2: v.winbase = 0xB0000; v.winsize = 0x8000; break;
    default: v.winbase = 0xB8000; v.winsize = 0x8000; break;
    }
    v.wmask = expand[v.seq[2] & 15];
    v.setres = expand[v.gc[0] & 15];
    v.setmask = expand[v.gc[1] & 15];
    v.bitmask = spread[v.gc[8]];
    v.rot = v.gc[3] & 7;
    v.op = (v.gc[3] >> 3) & 3;
    v.wmode = v.gc[5] & 3;
    v.rmode1 = v.gc[5] & 8;
    v.rshift = (v.gc[4] & 3) * 8;
    v.cmpmask = expand[v.gc[7] & 15];
    v.cmpval = expand[v.gc[2] & 15];

    if (v.sv.on) { v.acc = A_SVGA; v.winbase = 0xA0000; v.winsize = 0x10000; return; }
    if (!(v.misc & 2)) { v.acc = A_NONE; return; }
    if (v.seq[4] & 8) v.acc = A_CHAIN4;
    // Addressing follows the sequencer; Jazz Jackrabbit sets the graphics controller's odd/even bit in Mode X.
    else if (!(v.seq[4] & 4)) v.acc = A_ODDEVEN;
    else if (v.wmode == 1) v.acc = A_LATCH;
    else if (v.wmode == 0 && !v.op && !v.rot && !v.setmask && v.gc[8] == 0xff) v.acc = A_FAST;
    else v.acc = A_PLANAR;
}

static inline u32 alu(u32 d) {
    switch (V.op) {
    case 1: d &= V.latch; break;
    case 2: d |= V.latch; break;
    case 3: d ^= V.latch; break;
    }
    return d;
}

static inline u32 gc_write(u8 b) {
    u32 d, m = V.bitmask;
    switch (V.wmode) {
    case 0:
        b = u8((b >> V.rot) | (b << (8 - V.rot)));
        d = alu((spread[b] & ~V.setmask) | (V.setres & V.setmask));
        break;
    case 1: return V.latch;
    case 2: d = alu(expand[b & 15]); break;
    default:
        b = u8((b >> V.rot) | (b << (8 - V.rot)));
        m &= spread[b];
        d = alu(V.setres);
        break;
    }
    return (d & m) | (V.latch & ~m);
}

static inline u8 gc_read(u32 l) {
    if (!V.rmode1) return u8(l >> V.rshift);
    u32 x = (l ^ V.cmpval) & V.cmpmask;
    x |= x >> 16; x |= x >> 8;
    return u8(~x);
}

static inline u8 rd8(u32 a) {
    u32 o = a - V.winbase;
    if (o >= V.winsize) return 0xff;
    switch (V.acc) {
    case A_CHAIN4: V.latch = vram[o >> 2]; return vb()[o];
    case A_ODDEVEN: {
        u32 l = V.latch = vram[o >> 1];
        return V.rmode1 ? gc_read(l) : u8(l >> ((V.rshift & 16) | ((o & 1) << 3)));
    }
    case A_FAST: case A_LATCH: case A_PLANAR: {
        u32 l = V.latch = vram[o & 0xffff];
        return gc_read(l);
    }
    case A_SVGA: { u32 s = V.sv.bank + o; return s < svsize ? svmem[s] : 0xff; }
    default: return 0xff;
    }
}

static inline void wr8(u32 a, u8 b) {
    u32 o = a - V.winbase;
    if (o >= V.winsize) return;
    switch (V.acc) {
    case A_CHAIN4: vb()[o] = b; break;
    case A_FAST: { u32& d = vram[o & 0xffff]; d = (d & ~V.wmask) | (spread[b] & V.wmask); break; }
    case A_LATCH: { u32& d = vram[o & 0xffff]; d = (d & ~V.wmask) | (V.latch & V.wmask); break; }
    case A_PLANAR: { u32& d = vram[o & 0xffff]; d = (d & ~V.wmask) | (gc_write(b) & V.wmask); break; }
    case A_ODDEVEN: {
        u32& d = vram[o >> 1];
        u32 m = V.wmask & (0x00ff00ffu << ((o & 1) << 3));
        u32 s = (V.wmode || V.op || V.rot || V.setmask || V.gc[8] != 0xff) ? gc_write(b) : spread[b];
        d = (d & ~m) | (s & m);
        break;
    }
    case A_SVGA: { u32 s = V.sv.bank + o; if (s < svsize) svmem[s] = b; break; }
    default: break;
    }
}

// ------------------------------------------------------------------ timing
u64 now() { return emu_ns(); }

int vdisp_lines() { return (V.cr[0x12] | ((V.cr[7] & 2) << 7) | ((V.cr[7] & 0x40) << 3)) + 1; }

static inline u32 start_reg() { return (V.cr[0x0c] << 8) | V.cr[0x0d]; }

// The CRTC samples the start address when vertical retrace begins.
static u64 frame_index(u64 t) {
    u64 r = t - V.tbase + V.frame_ns - V.vrs_ns;
    return r / V.frame_ns;
}
void latch_sync() {
    u64 t = now();
    u64 f = frame_index(t);
    if (f != V.latch_frame) { V.latch_frame = f; V.latched = start_reg(); }
    // Panning is sampled with the first visible line, so a start/pan pair written around retrace stays together.
    u64 g = (t - V.tbase) / V.frame_ns;
    if (g != V.pan_frame) { V.pan_frame = g; V.pan = V.ac[0x13]; V.shown = V.latched; }
}
void set_start(u32 a) {
    V.cr[0x0c] = a >> 8; V.cr[0x0d] = a;
    V.latched = a & 0xffff;
    u64 t = now();
    V.latch_frame = frame_index(t);
    V.pan_frame = (t - V.tbase) / V.frame_ns;
    V.pan = V.ac[0x13];
    V.shown = V.latched;
    V.dirty = true;
}

void wait_vretrace() {
    u64 t = now() - V.tbase;
    u64 ph = t % V.frame_ns;
    u64 d = ph < V.vrs_ns ? V.vrs_ns - ph : V.frame_ns - ph + V.vrs_ns;
    emu_idle(d + 1000);
    latch_sync();
}

static u8 status1() {
    V.acflip = false;
    u64 t = now() - V.tbase;
    u64 ph = t % V.frame_ns;
    u8 s = 0;
    if (ph >= V.vdisp_ns) {
        s = 1;
        if (ph >= V.vrs_ns && ph < V.vre_ns) s |= 8;
    } else if (ph % V.line_ns >= V.hdisp_ns) s = 1;
    if (!s) s |= ((t >> 9) & 3) << 4;  // diagnostic bits wiggle while pixels are drawn
    return s;
}

// ------------------------------------------------------------------ geometry
void update_geo() {
    State& v = V;
    v.geodirty = false;
    v.dirty = true;
    v.paldirty = true;
    int htotal, vtotal, vrs, vre, hdisp;
    double clk = (v.misc & 0x0c) == 4 ? 28322000.0 : 25175000.0;
    int dots = (v.seq[1] & 1) ? 8 : 9;
    if (v.seq[1] & 8) clk /= 2;

    if (v.sv.on) {
        v.rk = K_SVGA; v.w = v.sv.w; v.h = v.sv.h;
        v.vlines = v.h;
        vtotal = v.h + v.h / 10 + 20; vrs = v.h + 8; vre = vrs + 4;
        v.frame_ns = 16666667; v.line_ns = v.frame_ns / vtotal;
        v.hdisp_ns = v.line_ns * 8 / 10;
        v.vdisp_ns = v.line_ns * v.h; v.vrs_ns = v.line_ns * vrs; v.vre_ns = v.line_ns * vre;
        return;
    }

    if (v.gc[5] & 0x40 || v.ac[0x10] & 0x40) v.rk = K_256;
    else if (!(v.gc[6] & 1)) v.rk = K_TEXT;
    else if (v.gc[5] & 0x20) v.rk = K_CGA4;
    else v.rk = K_PLANAR;

    v.chars = v.cr[1] + 1;
    v.vlines = vdisp_lines();
    v.maxscan = (v.cr[9] & 0x1f) + 1;
    v.dscan = (v.cr[9] & 0x80) ? 2 : 1;
    v.stride = v.cr[0x13] * 2;
    // Every addressing mode is stored so that one CRTC address is one group of four plane bytes.
    v.wordmode = !(v.cr[0x14] & 0x40) && !(v.cr[0x17] & 0x40);
    int lc = v.cr[0x18] | ((v.cr[7] & 0x10) << 4) | ((v.cr[9] & 0x40) << 3);
    v.split = lc + 1 < v.vlines ? lc + 1 : v.vlines;

    v.w = v.chars * (v.rk == K_256 ? 4 : 8);
    bool cga = !(v.cr[0x17] & 1) && v.rk != K_TEXT;
    if (v.rk == K_TEXT || cga) v.h = v.vlines / v.dscan;
    else v.h = v.vlines / (v.maxscan * v.dscan);
    if (v.h < 1) v.h = 1;

    htotal = v.cr[0] + 5;
    hdisp = v.chars;
    vtotal = (v.cr[6] | ((v.cr[7] & 1) << 8) | ((v.cr[7] & 0x20) << 4)) + 2;
    vrs = v.cr[0x10] | ((v.cr[7] & 4) << 6) | ((v.cr[7] & 0x80) << 2);
    int len = ((v.cr[0x11] & 15) - (vrs & 15)) & 15;
    if (!len) len = 16;
    double lns = htotal * dots * 1e9 / clk;
    int vd = v.vlines;
    if (vtotal <= vd || htotal <= hdisp || lns * vtotal < 5e6 || lns * vtotal > 40e6) {
        // Half-programmed CRTC: fall back to a sane 70 Hz frame.
        vd = 400; vtotal = 449; vrs = 412; len = 2; lns = 31778; htotal = 100; hdisp = 80;
    }
    if (vrs < vd || vrs >= vtotal) vrs = std::min(vd + 1, vtotal - 2);
    vre = std::min(vrs + std::max(len, 2), vtotal);
    u64 old = v.frame_ns;
    v.line_ns = u64(lns);
    v.frame_ns = v.line_ns * vtotal;
    v.hdisp_ns = v.line_ns * hdisp / htotal;
    v.vdisp_ns = v.line_ns * vd;
    v.vrs_ns = v.line_ns * vrs;
    v.vre_ns = v.line_ns * vre;
    if (old != v.frame_ns) { u64 t = now(); v.latch_frame = frame_index(t); v.latched = start_reg(); v.pan_frame = (t - v.tbase) / v.frame_ns; v.pan = v.ac[0x13]; v.shown = v.latched; }
}

// ------------------------------------------------------------------ palette
static inline u32 dac_rgb(int i) {
    const u8* c = V.dac[i & V.dacmask];
    if (V.dacbits == 8) return 0xff000000u | c[0] << 16 | c[1] << 8 | c[2];
    u32 r = (c[0] << 2) | (c[0] >> 4), g = (c[1] << 2) | (c[1] >> 4), b = (c[2] << 2) | (c[2] >> 4);
    return 0xff000000u | r << 16 | g << 8 | b;
}
void update_pal() {
    V.paldirty = false;
    for (int i = 0; i < 256; i++) V.pal[i] = dac_rgb(i);
    for (int i = 0; i < 16; i++) {
        int p = V.ac[i & V.ac[0x12] & 15] & 0x3f;
        if (V.ac[0x10] & 0x80) p = (p & 15) | ((V.ac[0x14] & 15) << 4);
        else p |= (V.ac[0x14] & 0x0c) << 4;
        V.pal16[i] = V.pal[p];
    }
}
void dac_set(int i, u8 r, u8 g, u8 b) {
    u8 m = V.dacbits == 8 ? 0xff : 0x3f;
    u8* c = V.dac[i & 255];
    c[0] = r & m; c[1] = g & m; c[2] = b & m;
    V.paldirty = V.dirty = true;
}

// ------------------------------------------------------------------ registers
void seq_w(u8 i, u8 v) {
    if (i > 4) return;
    V.seq[i] = v;
    if (i == 1 || i == 3) V.geodirty = true;
    if (i == 2 || i == 4) update_access();
    V.dirty = true;
}
void gc_w(u8 i, u8 v) {
    if (i > 8) return;
    if (i >= 5 && i <= 6 && V.gc[i] != v) V.geodirty = true;
    V.gc[i] = v;
    update_access();
}
void ac_w(u8 i, u8 v) {
    i &= 0x1f;
    if (i > 0x14) return;
    if (i == 0x13) latch_sync();
    V.ac[i] = v;
    if (i == 0x10) V.geodirty = true;
    V.paldirty = V.dirty = true;
}

// CGA-era programs that program the 6845 directly. Their timing values mean nothing to a VGA CRTC.
static bool is_6845(u8 i, u8 v) {
    if (V.mode > 6) return false;
    return (i == 0 && (v == 0x71 || v == 0x38)) || (i == 1 && v == 0x50) || (i == 4 && (v == 0x7f || v == 0x1f)) ||
           (i == 6 && (v == 0x64 || v == 0x19)) || (i == 7 && (v == 0x70 || v == 0x1c));
}
static void legacy_crtc(u8 i, u8 v) {
    V.cga_cr[i] = v;
    switch (i) {
    case 9:
        if (V.mode <= 3) { V.cr[9] = 0xc0 | (v & 0x1f); V.cr[0x12] = 0x8f; V.cr[7] = 0x1f; V.geodirty = true; }
        break;
    case 0x0a: V.cr[0x0a] = (v & 0x60) == 0x20 ? 0x20 : (V.cr[9] & 0x80 ? v & 0x1f : (v & 7) * 2); break;
    case 0x0b: V.cr[0x0b] = V.cr[9] & 0x80 ? v & 0x1f : (v & 7) * 2 + 1; break;
    case 0x0c: case 0x0d: latch_sync(); V.cr[i] = v; break;
    case 0x0e: case 0x0f: V.cr[i] = v; break;
    }
    V.dirty = true;
}

void cr_w(u8 i, u8 v) {
    if (i > 0x18) return;
    if (!V.cga_legacy && i < 10 && is_6845(i, v)) V.cga_legacy = true;
    if (V.cga_legacy) { legacy_crtc(i, v); return; }
    if (i <= 7 && (V.cr[0x11] & 0x80)) {
        if (i != 7) return;
        v = (V.cr[7] & ~0x10) | (v & 0x10);
    }
    if (i == 0x0c || i == 0x0d) { latch_sync(); V.cr[i] = v; V.dirty = true; return; }
    V.cr[i] = v;
    if (i != 0x0a && i != 0x0b && i != 0x0e && i != 0x0f && i != 8) V.geodirty = true;
    V.dirty = true;
}

static inline u8 cga2ega(int c) { return (c & 7) | ((c & 8) << 1); }

// Map the CGA color select register onto the attribute controller.
void cga_apply_color() {
    u8 c = V.cga_color;
    if (V.mode == 4 || V.mode == 5) {
        V.ac[0] = cga2ega(c & 15);
        int in = (c & 0x10) ? 0x10 : 0;
        if (V.cga_mode & 4) { V.ac[1] = 3 | in; V.ac[2] = 4 | in; V.ac[3] = 7 | in; }
        else for (int i = 1; i < 4; i++) V.ac[i] = (i * 2) | ((c >> 5) & 1) | in;
    } else if (V.mode == 6) {
        V.ac[0] = 0; V.ac[1] = cga2ega(c & 15);
    } else if (V.mode <= 3) {
        V.ac[0x11] = cga2ega(c & 15);
    }
    V.paldirty = V.dirty = true;
}

static void cga_mode_w(u8 v) {
    u8 old = V.cga_mode;
    if (V.mode > 6 || V.sv.on) { V.cga_mode = v; return; }
    V.cga_mode = v;
    // Some CGA-era programs switch modes through this port alone.
    int want;
    if (v & 2) want = (v & 0x10) ? 6 : ((v & 4) ? 5 : 4);
    else want = (v & 1) ? ((v & 4) ? 2 : 3) : ((v & 4) ? 0 : 1);
    bool gfx = V.mode >= 4;
    if (((want >= 4) != gfx || (gfx && (want == 6) != (V.mode == 6))) && (v & 8)) {
        u8 col = V.cga_color;
        set_mode(want, false);
        V.cga_mode = v; V.cga_color = col;
    }
    if (V.mode <= 3) V.ac[0x10] = (V.ac[0x10] & ~8) | ((v & 0x20) ? 8 : 0);
    if ((old ^ v) & 4 || V.mode >= 4) cga_apply_color();
    V.dirty = true;
}

// ------------------------------------------------------------------ ports
static u8 in8(u16 p) {
    switch (p) {
    case 0x3b4: case 0x3d4: return V.cri;
    case 0x3b5: case 0x3d5:
        if (V.cga_legacy && V.cri < 0x0c) return V.cga_cr[V.cri];
        return V.cri < 32 ? V.cr[V.cri] : 0xff;
    case 0x3ba: case 0x3da: return status1();
    case 0x3c0: return V.aci;
    case 0x3c1: return V.ac[V.aci & 0x1f];
    case 0x3c2: return 0x10;
    case 0x3c4: return V.seqi;
    case 0x3c5: return V.seqi < 8 ? V.seq[V.seqi] : 0;
    case 0x3c6: return V.dacmask;
    case 0x3c7: return V.dacstate;
    case 0x3c8: return V.dacw;
    case 0x3c9: {
        u8 r = V.dac[V.dacr][V.dacrc];
        if (++V.dacrc == 3) { V.dacrc = 0; V.dacr++; V.dacw = V.dacr; }
        return r;
    }
    case 0x3ca: return V.feat;
    case 0x3cc: return V.misc;
    case 0x3ce: return V.gci;
    case 0x3cf: return V.gci < 16 ? V.gc[V.gci] : 0;
    case 0x3d8: return V.cga_mode;
    case 0x3d9: return V.cga_color;
    }
    return 0xff;
}

static void out8(u16 p, u8 v) {
    switch (p) {
    case 0x3b4: case 0x3d4: V.cri = v; break;
    case 0x3b5: case 0x3d5:
        if (trace_level() > 1 && V.cri != 0x0c && V.cri != 0x0d) logf("vga: cr[%02x]=%02x", V.cri, v);
        cr_w(V.cri, v); break;
    case 0x3ba: case 0x3da: V.feat = v; break;
    case 0x3c0: case 0x3c1:
        if (!V.acflip) {
            if ((V.aci ^ v) & 0x20) V.dirty = true;
            V.aci = v;
        } else {
            if (trace_level() > 1 && (V.aci & 0x1f) != 0x13) logf("vga: ac[%02x]=%02x", V.aci & 0x1f, v);
            ac_w(V.aci, v);
        }
        V.acflip = !V.acflip;
        break;
    case 0x3c2: V.misc = v; V.geodirty = true; update_access(); break;
    case 0x3c4: V.seqi = v; break;
    case 0x3c5:
        if (trace_level() > 1 && V.seqi != 2) logf("vga: seq[%02x]=%02x", V.seqi, v);
        seq_w(V.seqi, v); break;
    case 0x3c6: V.dacmask = v; V.paldirty = V.dirty = true; break;
    case 0x3c7: V.dacr = v; V.dacw = v + 1; V.dacrc = V.dacwc = 0; V.dacstate = 3; break;
    case 0x3c8: V.dacw = v; V.dacwc = V.dacrc = 0; V.dacstate = 0; break;
    case 0x3c9:
        V.dacbuf[V.dacwc] = v;
        if (++V.dacwc == 3) { V.dacwc = 0; dac_set(V.dacw++, V.dacbuf[0], V.dacbuf[1], V.dacbuf[2]); }
        break;
    case 0x3ce: V.gci = v; break;
    case 0x3cf:
        if (trace_level() > 1 && (V.gci == 5 || V.gci == 6)) logf("vga: gc[%02x]=%02x", V.gci, v);
        gc_w(V.gci, v); break;
    case 0x3d8: if (trace_level()) logf("vga: cga mode %02x", v); cga_mode_w(v); break;
    case 0x3d9: if (trace_level()) logf("vga: cga color %02x", v); V.cga_color = v; if (!V.sv.on) cga_apply_color(); break;
    }
}

static u32 port_in(u16 p, int n) {
    if (n == 1) return in8(p);
    u32 r = 0;
    for (int i = 0; i < n; i++) r |= u32(in8(p + i)) << (i * 8);
    return r;
}
static void port_out(u16 p, u32 v, int n) {
    for (int i = 0; i < n; i++) out8(p + i, v >> (i * 8));
}

}  // namespace vga

using namespace vga;

u32 vga_rd(u32 a, int n) {
    if (n == 1) return rd8(a);
    u32 o = a - V.winbase;
    if (o + n <= V.winsize) {
        if (V.acc == A_CHAIN4) {
            V.latch = vram[(o + n - 1) >> 2];
            u32 r = 0; memcpy(&r, vb() + o, n); return r;
        }
        if (V.acc == A_SVGA && V.sv.bank + o + n <= svsize) { u32 r = 0; memcpy(&r, svmem + V.sv.bank + o, n); return r; }
    }
    u32 r = 0;
    for (int i = 0; i < n; i++) r |= u32(rd8(a + i)) << (i * 8);
    return r;
}

void vga_wr(u32 a, u32 v, int n) {
    V.dirty = true;
    if (n == 1) { wr8(a, v); return; }
    u32 o = a - V.winbase;
    if (o + n <= V.winsize) {
        switch (V.acc) {
        case A_CHAIN4: memcpy(vb() + o, &v, n); return;
        case A_SVGA:
            if (V.sv.bank + o + n <= svsize) { memcpy(svmem + V.sv.bank + o, &v, n); return; }
            break;
        case A_FAST: {
            u32 m = V.wmask; u32* d = vram + (o & 0xffff);
            for (int i = 0; i < n; i++) d[i] = (d[i] & ~m) | (spread[(v >> (i * 8)) & 0xff] & m);
            return;
        }
        case A_LATCH: {
            u32 m = V.wmask, l = V.latch & m; u32* d = vram + (o & 0xffff);
            for (int i = 0; i < n; i++) d[i] = (d[i] & ~m) | l;
            return;
        }
        default: break;
        }
    }
    for (int i = 0; i < n; i++) wr8(a + i, v >> (i * 8));
}

double vga_refresh() {
    if (V.geodirty) update_geo();
    return V.frame_ns ? 1e9 / double(V.frame_ns) : 70.0;
}

void vga_init() {
    init_tables();
    memset((void*)&V, 0, sizeof V);
    memset(vram, 0, sizeof vram);
    V.sv = Svga{};
    V.tbase = now();
    V.frame_ns = 14268000; V.line_ns = 31778; V.vrs_ns = 13000000; V.vre_ns = 13100000; V.vdisp_ns = 12700000; V.hdisp_ns = 25000;
    V.dacmask = 0xff; V.dacbits = 6;
    io_reg(0x3b0, 0x30, port_in, port_out);
    vbe_init();
    bios_init();
    draw_init();
}

}  // namespace dos
