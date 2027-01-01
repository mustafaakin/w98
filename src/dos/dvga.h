// Internal interface of the VGA/SVGA video module.
#pragma once
#include "dos.h"
#include <algorithm>

namespace dos::vga {

extern const u8 font8[256 * 8], font14[256 * 14], font16[256 * 16];

enum Kind : u8 { K_TEXT, K_CGA4, K_PLANAR, K_256, K_SVGA };
enum Acc : u8 { A_NONE, A_CHAIN4, A_ODDEVEN, A_FAST, A_LATCH, A_PLANAR, A_SVGA };

constexpr u32 ROM_BASE = 0xC0000;
constexpr u32 ROM_F16 = 0xC1000, ROM_F14 = 0xC2000, ROM_F8 = 0xC3000, ROM_FALT = 0xC3800;
constexpr u32 ROM_WINFUNC = 0xC0100, ROM_PMIF = 0xC0140, ROM_STR = 0xC0300, ROM_MODES = 0xC0400;
constexpr u32 ROM_STATIC = 0xC0600, ROM_SAVEPTR = 0xC0620, ROM_PARAMS = 0xC0700;
constexpr u16 PORT_EXT = 0x5E0;  // private ports driven by the VBE protected-mode stubs

struct VbeMode { u16 id, w, h; u8 bpp; };

struct Svga {
    bool on = false, linear = false;
    u16 mode = 0, flags = 0;
    int w = 0, h = 0, bpp = 0, bytespp = 0;
    u32 pitch = 0, start = 0;
    u32 bank = 0;
    int sx = 0, sy = 0;
};

struct State {
    // registers
    u8 misc, feat, seqi, gci, cri, aci;
    bool acflip;
    u8 seq[8], gc[16], cr[32], ac[32];
    u8 cga_mode, cga_color;
    bool cga_legacy;       // a program drives the CRTC with 6845 values
    u8 cga_cr[32];
    // DAC
    u8 dac[256][3];
    u8 dacw, dacr, dacwc, dacrc, dacmask, dacstate, dacbits;
    u8 dacbuf[3];
    u32 latch;
    // BIOS
    u8 mode;
    u8 kind;               // Kind of the BIOS mode
    u8 dcc;
    Svga sv;
    // derived
    Acc acc;
    u32 winbase, winsize;
    u32 wmask, setres, setmask, bitmask, cmpval, cmpmask;
    int rshift, rot, op, wmode;
    bool rmode1;
    bool dirty, paldirty, geodirty;
    u32 pal[256];
    u32 pal16[16];
    // geometry
    Kind rk;
    int w, h, chars, vlines, maxscan, dscan, stride, split;
    bool wordmode;
    // timing (ns)
    u64 frame_ns, line_ns, vdisp_ns, vrs_ns, vre_ns, hdisp_ns;
    u64 tbase;
    u32 latched;           // start address sampled at the last retrace
    u64 latch_frame, pan_frame;
    u8 pan;
    u32 shown;             // start address paired with `pan`
};

extern State V;
extern u32 vram[0x10000 + 512];
extern u8* svmem;
extern u32 svsize, svphys;

inline u8* vb() { return (u8*)vram; }
inline u8& plane(int p, u32 i) { return vb()[((i & 0xffff) << 2) | p]; }

void update_access();
void announce();
void draw_init();
const u32* native_frame();
void update_geo();
void update_pal();
void seq_w(u8 i, u8 v);
void gc_w(u8 i, u8 v);
void cr_w(u8 i, u8 v);
void ac_w(u8 i, u8 v);
void dac_set(int i, u8 r, u8 g, u8 b);
void set_start(u32 a);
void latch_sync();
void cga_apply_color();
u64 now();
void wait_vretrace();
int vdisp_lines();
int trace_level();

// bios
struct ModeDef {
    u8 mode, kind, cols, rows, ch;
    u16 pagesz;
    u8 pal, misc;
    u8 seq[4], cr[25], ac[20], gc[9];
};
const ModeDef* find_mode(int m);
bool set_mode(int m, bool clear);
void load_default_pal(int which);
void bios_init();
int state_xfer(int cmd, int what, u32 addr);   // cmd 0 size, 1 save, 2 restore; returns bytes
u32 font_block(int b);

// guest access for BIOS pointers
u32 gptr_(int seg, int reg);
u8 g8(u32 a);
u16 g16(u32 a);
u32 g32(u32 a);
void g8w(u32 a, u8 v);
void g16w(u32 a, u16 v);
void g32w(u32 a, u32 v);
void gread(u32 a, void* d, u32 n);
void gwrite(u32 a, const void* s, u32 n);
void gset_es(u16 seg);
inline u32 farptr(u32 phys) { return (0xC000u << 16) | (phys - ROM_BASE); }

// vbe
void vbe_init();
void vbe_call();
void vbe_off();
void vbe_bank(u32 b);
void vbe_start(u32 off);
bool vbe_set(int mode, u16 flags);
void vbe_mem();

}  // namespace dos::vga
