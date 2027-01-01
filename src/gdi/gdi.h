// Software GDI internals.
#pragma once
#include "core.h"
#include "ui.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

extern int g_bpp;

#define GAPI(n, c) API("gdi32.dll", n, c)
#define UAPI(n, c) API("user32.dll", n, c)
// Same implementation under another name.
#define GALIAS(n, orig, c) GAPI(n, c) { return api_##orig(a); }

namespace gdi {

// Internal colors are 0x00RRGGBB.
inline u32 swap_rb(u32 c) { return (c & 0xff) << 16 | (c & 0xff00) | ((c >> 16) & 0xff); }
inline bool gok(u32 p) { return p >= 0x10000 && p < 0x80000000u; }
inline int clampc(s64 v) { return (int)std::clamp<s64>(v, -0x1000000, 0x1000000); }

struct Rc {
    int l = 0, t = 0, r = 0, b = 0;
    int w() const { return r - l; }
    int h() const { return b - t; }
    bool empty() const { return r <= l || b <= t; }
    bool has(int x, int y) const { return x >= l && x < r && y >= t && y < b; }
    bool operator==(const Rc&) const = default;
};
inline Rc isect(Rc a, Rc b) { return {std::max(a.l, b.l), std::max(a.t, b.t), std::min(a.r, b.r), std::min(a.b, b.b)}; }
inline Rc norm(Rc a) { if (a.l > a.r) std::swap(a.l, a.r); if (a.t > a.b) std::swap(a.t, a.b); return a; }
inline Rc offs(Rc a, int x, int y) { return {a.l + x, a.t + y, a.r + x, a.b + y}; }
inline Rc getrc(u32 p) { return {(s32)r32(p), (s32)r32(p + 4), (s32)r32(p + 8), (s32)r32(p + 12)}; }
inline void putrc(u32 p, Rc r) { if (p) { w32(p, r.l); w32(p + 4, r.t); w32(p + 8, r.r); w32(p + 12, r.b); } }
inline void putpt(u32 p, int x, int y) { if (p) { w32(p, x); w32(p + 4, y); } }
struct Pt { int x = 0, y = 0; bool operator==(const Pt&) const = default; };
inline Pt getpt(u32 p) { return {(s32)r32(p), (s32)r32(p + 4)}; }

// ---------- regions ----------
enum { R_AND = 1, R_OR, R_XOR, R_DIFF, R_COPY };
struct Rgn {
    std::vector<Rc> v;  // banded, sorted, non-overlapping
    Rc box;
    Rgn() {}
    explicit Rgn(Rc r) { set(r); }
    void set(Rc r);
    void fix();
    int type() const { return v.empty() ? 1 : v.size() == 1 ? 2 : 3; }
    bool has(int x, int y) const;
    bool hits(Rc r) const;
    void move(int x, int y);
    Rgn moved(int x, int y) const { Rgn o = *this; o.move(x, y); return o; }
    // Append a span; spans must arrive in scan order.
    void span(int y, int l, int r);
};
Rgn combine(const Rgn& a, const Rgn& b, int op);
Rgn rgn_ellipse(Rc r);
Rgn rgn_roundrect(Rc r, int ew, int eh);
Rgn rgn_poly(const std::vector<std::vector<Pt>>& polys, bool winding);

// ---------- surfaces ----------
struct Chan { u32 mask = 0; int sh = 0, bits = 0; u32 mx = 0; void set(u32 m); };
struct CMap {  // nearest-color cache
    std::vector<u32> key; std::vector<u8> val;
    void clear() { key.clear(); val.clear(); }
};
int nearest(const u32* pal, int n, u32 c);

struct Surf {
    int w = 0, h = 0, bpp = 32, pitch = 0;
    u8* top = nullptr;  // first (topmost) row
    Chan ch[3];
    bool std888 = false;
    const u32* lut16 = nullptr;
    u32 pal[256] = {};
    int npal = 0;
    bool devpal = false;  // indexed by the system palette
    bool mono = false;    // 1bpp DDB
    mutable CMap cmap;

    void fmt(int bpp, u32 rm = 0, u32 gm = 0, u32 bm = 0);
    u8* row(int y) const { return top + (ptrdiff_t)y * pitch; }
    bool indexed() const { return bpp <= 8; }
    const u32* colors() const;
    int ncolors() const { return devpal ? 256 : npal; }
    u32 allbits() const { return bpp >= 32 ? 0xffffffffu : (1u << bpp) - 1; }
    u32 rgb(u32 raw) const;
    u32 raw(u32 rgb) const;
    int near_idx(u32 rgb) const;
    bool same_fmt(const Surf& o) const {
        if (bpp != o.bpp) return false;
        if (bpp > 8) return ch[0].mask == o.ch[0].mask && ch[1].mask == o.ch[1].mask && ch[2].mask == o.ch[2].mask;
        return (devpal && o.devpal) || (mono && o.mono);
    }
    u32 get(const u8* r, int x) const {
        switch (bpp) {
        case 1: return (r[x >> 3] >> (7 - (x & 7))) & 1;
        case 4: return (x & 1) ? r[x >> 1] & 15 : r[x >> 1] >> 4;
        case 8: return r[x];
        case 16: { u16 v; memcpy(&v, r + 2 * x, 2); return v; }
        case 24: return r[3 * x] | r[3 * x + 1] << 8 | r[3 * x + 2] << 16;
        default: { u32 v; memcpy(&v, r + 4 * x, 4); return v; }
        }
    }
    void put(u8* r, int x, u32 v) const {
        switch (bpp) {
        case 1: { u8 m = 0x80 >> (x & 7); if (v & 1) r[x >> 3] |= m; else r[x >> 3] &= ~m; break; }
        case 4: r[x >> 1] = (x & 1) ? (r[x >> 1] & 0xf0) | (v & 15) : (r[x >> 1] & 0x0f) | (v << 4); break;
        case 8: r[x] = v; break;
        case 16: { u16 t = v; memcpy(r + 2 * x, &t, 2); break; }
        case 24: r[3 * x] = v; r[3 * x + 1] = v >> 8; r[3 * x + 2] = v >> 16; break;
        default: memcpy(r + 4 * x, &v, 4);
        }
    }
    u32 get(int x, int y) const { return get(row(y), x); }
    void put(int x, int y, u32 v) const { put(row(y), x, v); }
    void fill(u8* r, int x0, int x1, u32 v) const;
    void set_pal(const u32* c, int n);
    void touch_pal() { cmap.clear(); }
};
inline int dib_stride(int w, int bpp) { return ((w * bpp + 31) / 32) * 4; }
inline int ddb_stride(int w, int bpp) { return ((w * bpp + 15) / 16) * 2; }
const u32* vga16();

// ---------- objects ----------
enum Type { T_PEN = 1, T_BRUSH = 2, T_DC = 3, T_META = 9, T_PAL = 5, T_FONT = 6, T_BMP = 7, T_RGN = 8, T_EXTPEN = 11 };
struct Obj {
    Type type; u32 h = 0; bool stock = false, dead = false; int refs = 0;
    explicit Obj(Type t) : type(t) {}
    virtual ~Obj() {}
};
u32 obj_add(Obj* o);
Obj* obj_get(u32 h);
void obj_del(u32 h);
void obj_ref(Obj* o);
void obj_unref(Obj* o);
template <class T> T* as(u32 h) { Obj* o = obj_get(h); return o && T::is(o->type) ? static_cast<T*>(o) : nullptr; }

struct Bitmap : Obj, Surf {
    using Surf::h;
    Bitmap() : Obj(T_BMP) {}
    ~Bitmap() override;
    static bool is(Type t) { return t == T_BMP; }
    u32 mem = 0; bool owned = true;
    bool dib = false, topdown = false, ext = false;
    u32 bmih[10] = {};
    u32 section = 0, offset = 0;
    int dimx = 0, dimy = 0;
};
Bitmap* bmp_new(int w, int h, int bpp, bool dib = false, bool topdown = true, u32 rm = 0, u32 gm = 0, u32 bm = 0, u32 extmem = 0);
Bitmap* bmp_compat(int w, int h);
void dev_fmt(Surf& s);

struct Palette : Obj {
    Palette() : Obj(T_PAL) {}
    static bool is(Type t) { return t == T_PAL; }
    std::vector<u32> e;   // PALETTEENTRY as stored (COLORREF | flags << 24)
    std::vector<u8> map;  // logical -> system
    bool realized = false;
};
extern u32 g_syspal[256];
extern int g_syspal_use;
extern Palette* g_fgpal;
int realize(Palette* p, bool background);
int pal_map(Palette* p, int i);
u32 pal_rgb(Palette* p, int i);

struct Pen : Obj {
    Pen() : Obj(T_PEN) {}
    static bool is(Type t) { return t == T_PEN || t == T_EXTPEN; }
    u32 style = 0, color = 0; int width = 0;
    u32 bstyle = 0, hatch = 0; std::vector<u32> dashes;
    bool null() const { return (style & 15) == 5; }
};
struct Brush : Obj {
    Brush() : Obj(T_BRUSH) {}
    static bool is(Type t) { return t == T_BRUSH; }
    u32 style = 0, color = 0, hatch = 0;
    int pw = 0, ph = 0; bool pmono = false;
    std::vector<u32> pat;   // rgb, or 0/1 if pmono
    std::vector<u16> pidx;  // raw indices for device-palette patterns
    bool null() const { return style == 1; }
};
Brush* brush_get(u32 h);  // accepts COLOR_xxx+1
u32 brush_solid(u32 colorref);

struct LogFont {
    s32 height = 0, width = 0, esc = 0, orient = 0, weight = 0;
    u8 italic = 0, underline = 0, strike = 0, charset = 0, outprec = 0, clipprec = 0, quality = 0, pitch = 0;
    char face[32] = {};
};
static_assert(sizeof(LogFont) == 60);
struct RFont;
struct Font : Obj {
    Font() : Obj(T_FONT) {}
    static bool is(Type t) { return t == T_FONT; }
    LogFont lf;
};
u32 font_new(const LogFont& lf);

struct Region : Obj {
    Region() : Obj(T_RGN) {}
    static bool is(Type t) { return t == T_RGN; }
    Rgn r;
};
u32 rgn_new(Rgn r);

struct Path { std::vector<std::vector<Pt>> figs; std::vector<bool> closed; };

struct DCState {
    Pen* pen = nullptr; Brush* brush = nullptr; Font* font = nullptr; Palette* pal = nullptr;
    u32 fg = 0, bg = 0xffffff, dcpencol = 0, dcbrushcol = 0xffffff;
    int bkmode = 2, rop2 = 13, fillmode = 1, stretch = 1, mapmode = 1, arcdir = 1, gfxmode = 1;
    u32 align = 0, mapper = 0, layout = 0;
    int extra = 0, jextra = 0, jcount = 0;
    Pt pos, vorg, worg, vext{1, 1}, wext{1, 1}, borg;
    float miter = 10;
    bool hasclip = false; Rgn clip;
    bool hasmeta = false; Rgn meta;
    bool bgpal = false;
};

enum DCKind { K_MEM, K_WIN, K_SCREEN, K_EXT };
struct DC : Obj, DCState {
    DC() : Obj(T_DC) {}
    ~DC() override;
    static bool is(Type t) { return t == T_DC; }
    Bitmap* bmp = nullptr;
    DCKind kind = K_MEM;
    u32 hwnd = 0;
    int ox = 0, oy = 0, cw = 0, ch = 0;  // origin and client size on the surface
    bool hasvis = false; Rgn vis;        // extra visibility clip, surface coords
    bool owned = false;                  // persistent (CS_OWNDC)
    int track = 0;                       // follows the window: 1 client rect, 2 outer rect
    bool inpaint = false;
    std::vector<DCState> saved;
    bool inpath = false, haspath = false; Path path;
    Rgn eff; bool eff_ok = false; u32 eff_gen = 0;

    bool screen() const { return kind == K_WIN || kind == K_SCREEN; }
    Surf* surf();
    const Rgn& clipr();  // effective clip in surface coords
    void dirty_clip() { eff_ok = false; }
    Rc bounds();         // visible rect in device coords

    int dx(int x) const;
    int dy(int y) const;
    int lx(int x) const;
    int ly(int y) const;
    Pt dev(int x, int y) const { return {dx(x), dy(y)}; }
    Rc devrc(Rc r) const { return norm({dx(r.l), dy(r.t), dx(r.r), dy(r.b)}); }
    Rc logrc(Rc r) const { return norm({lx(r.l), ly(r.t), lx(r.r), ly(r.b)}); }
    double sx() const { return (double)vext.x / wext.x; }
    double sy() const { return (double)vext.y / wext.y; }
    u32 rgb(u32 colorref);  // resolve COLORREF
    u32 raw(u32 colorref);  // resolve to a pixel of this DC's surface
    void touched(const Rc* area = nullptr);  // area: damaged part, surface coords
};
DC* dc_get(u32 h);
DC* dc_new(DCKind k);
void dc_free(DC* d);
void dc_select_bmp(DC* d, Bitmap* b);
u32 dc_select(DC* d, u32 h);
int dc_setclip(DC* d, const Rgn* r, int op);
int dc_cliptype(DC* d);
Rgn dc_clipdev(DC* d);

extern u32 g_stock[21];
void init();

// ---------- desktop ----------
extern Surf g_desk;
extern u32 g_desk_gen;
void desk_sync();
void desk_dirty();
extern Rc g_painted;  // area behind the current user_painted() call, surface coords
void desk_resize(int w, int h);
int dev_bpp();
bool foreign_display();
bool glide_owns();
int ddraw_owns();  // 1 while a DirectDraw primary surface exists

// ---------- drawing ----------
inline u32 rop3(u32 r, u32 p, u32 s, u32 d) {
    auto sel = [&](int k) { return ((r >> k & 1) ? ~(s | d) : 0) | ((r >> k & 2) ? (~s & d) : 0) | ((r >> k & 4) ? (s & ~d) : 0) | ((r >> k & 8) ? (s & d) : 0); };
    u32 lo = sel(0), hi = sel(4);
    return (lo & ~p) | (hi & p);
}
inline bool rop_src(u32 r) { return ((r >> 2) ^ r) & 0x33; }
inline bool rop_pat(u32 r) { return ((r >> 4) ^ r) & 0x0f; }
inline bool rop_dst(u32 r) { return ((r >> 1) ^ r) & 0x55; }

struct Pat {  // realized brush in destination pixels
    bool solid = true, none = false, transp = false;
    u32 c = 0; int w = 8, h = 8, ox = 0, oy = 0;
    std::vector<u32> px; std::vector<u8> on;
    int idx(int x, int y) const { int i = (x - ox) % w, j = (y - oy) % h; if (i < 0) i += w; if (j < 0) j += h; return j * w + i; }
    u32 at(int x, int y) const { return solid ? c : px[idx(x, y)]; }
};
Pat realize_brush(DC* d, Brush* b, bool for_blt = false);

struct Xlate {  // converts source pixels to destination pixels
    const Surf* s; const Surf* d;
    bool ident = false, table = false;
    u32 t[256];
    u32 key = 0; bool tomono = false;
    u32 operator()(u32 v) const;
};
void xlate_init(Xlate& x, const Surf* s, const Surf* d);

struct Blt {
    DC* d = nullptr;
    int x = 0, y = 0, w = 0, h = 0;        // device coords, may be negative
    const Surf* s = nullptr;
    int sx = 0, sy = 0, sw = 0, sh = 0;    // source pixels (top-down), may be negative
    u32 rop = 0xcc, rop_bg = 0xaa;
    const Surf* mask = nullptr; int mx = 0, my = 0;
    Xlate* xl = nullptr;
    bool keyed = false; u32 key = 0;       // transparent raw source value
    int alpha = -1; bool palpha = false;
    Brush* brush = nullptr;
};
bool blit(Blt& b);
void src_xlate(Xlate& x, DC* d, DC* s);

void fill_raw(DC* d, Rc dev, u32 raw);                       // device coords
void fill_rgn(DC* d, const Rgn& r, const Pat& p, int rop2);  // device coords
void fill_color(DC* d, Rc dev, u32 colorref);
void draw_line(DC* d, Pt a, Pt b, bool last = false);        // device coords, current pen
void draw_poly(DC* d, std::vector<std::vector<Pt>> figs, bool fill, bool close, bool winding);

// ---------- DIB ----------
struct DibInfo {
    u32 hdr = 0, tab = 0, bits = 0;
    int hsize = 0, w = 0, h = 0, bpp = 0, ncol = 0, comp = 0;
    bool topdown = false, core = false;
    u32 size = 0, masks[3] = {};
};
bool dib_parse(u32 hdr, int usage, DibInfo& i);
u32 dib_load(u32 hdr, u32 bits);
bool dib_brush(Brush* b, u32 hdr, int usage);
void brush_fill_from(Brush* b, const Surf& s);

// ---------- text ----------
struct Metrics { int height, ascent, descent, ilead, elead, avg, maxw, weight, overhang; u8 first, last, def, brk, italic, under, strike, pf, charset; };
RFont* dc_font(DC* d);
RFont* font_realize(const LogFont& lf, double sx = 1, double sy = 1);
const Metrics& font_metrics(RFont* f);
int text_width(DC* d, RFont* f, const u16* s, int n);
std::u16string widen(const char* s, int n, int charset = 0);
std::u16string widen_g(u32 p, int n, DC* d = nullptr);
std::u16string wide_g(u32 p, int n);
struct TextOpts { u32 flags = 0; const Rc* rc = nullptr; const int* adv = nullptr; bool glyphs = false; u32 color = 0; bool usecolor = false; bool nobg = false; bool noalign = false; RFont* font = nullptr; };
// Draws at device coords (x,y).
void text_out(DC* d, int x, int y, const u16* s, int n, const TextOpts& o);
int draw_text(DC* d, std::u16string s, Rc& rc, u32 fmt, int tab = 8, int lm = 0, int rm = 0);
LogFont logfont_w(u32 p);

// ---------- user ----------
bool icon_lookup(u32 h, Bitmap*& mask, Bitmap*& color);
u32 sys_color(int i);
u32 sys_brush(int i);
u32 call_api(const char* dll, const char* name, std::initializer_list<u32> args);

}  // namespace gdi
