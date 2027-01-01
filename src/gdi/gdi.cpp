// GDI core: surfaces, object table, device contexts, palettes and the desktop framebuffer.
#include "gdi.h"
#include "games.h"

int g_bpp = 16;
extern u64 g_frames;

namespace gdi {

// ---------- surfaces ----------
void Chan::set(u32 m) {
    mask = m; sh = m ? __builtin_ctz(m) : 0; mx = m >> sh; bits = __builtin_popcount(m);
}
static inline u32 unpack(u32 v, const Chan& c) {
    if (!c.mask) return 0;
    u32 x = (v & c.mask) >> c.sh;
    if (c.bits == 8) return x;
    if (c.bits > 8) return x >> (c.bits - 8);
    return x * 255 / c.mx;
}
static inline u32 pack(u32 v, const Chan& c) {
    if (!c.mask) return 0;
    if (c.bits == 8) return v << c.sh;
    if (c.bits > 8) return (v << (c.bits - 8)) << c.sh;
    return ((v * c.mx + 127) / 255) << c.sh;
}
static const u32* lut_for(const Surf& s) {
    static std::map<u64, std::vector<u32>> luts;
    u64 k = (u64)s.ch[0].mask << 32 | s.ch[1].mask << 16 | s.ch[2].mask;
    auto& l = luts[k];
    if (l.empty()) {
        l.resize(65536);
        for (u32 i = 0; i < 65536; i++) l[i] = unpack(i, s.ch[0]) << 16 | unpack(i, s.ch[1]) << 8 | unpack(i, s.ch[2]);
    }
    return l.data();
}
const u32* vga16() {
    static const u32 v[16] = {0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0x808080,
                              0xc0c0c0, 0xff0000, 0x00ff00, 0xffff00, 0x0000ff, 0xff00ff, 0x00ffff, 0xffffff};
    return v;
}
void Surf::fmt(int b, u32 rm, u32 gm, u32 bm) {
    bpp = b; lut16 = nullptr; std888 = false;
    if (b <= 8) { ch[0].set(0); ch[1].set(0); ch[2].set(0); return; }
    if (!rm && !gm && !bm) {
        if (b == 16) { rm = 0x7c00; gm = 0x3e0; bm = 0x1f; } else { rm = 0xff0000; gm = 0xff00; bm = 0xff; }
    }
    ch[0].set(rm); ch[1].set(gm); ch[2].set(bm);
    std888 = rm == 0xff0000 && gm == 0xff00 && bm == 0xff;
    if (b == 16) lut16 = lut_for(*this);
}
const u32* Surf::colors() const { return devpal ? g_syspal : pal; }
void Surf::set_pal(const u32* c, int n) {
    memset(pal, 0, sizeof pal); npal = std::min(n, 256);
    memcpy(pal, c, 4 * npal); touch_pal();
}
int nearest(const u32* p, int n, u32 c) {
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255, best = 0, bd = INT32_MAX;
    for (int i = 0; i < n; i++) {
        u32 e = p[i] & 0xffffff;
        if (e == c) return i;
        int dr = (int)((e >> 16) & 255) - r, dg = (int)((e >> 8) & 255) - g, db = (int)(e & 255) - b;
        int d = dr * dr + dg * dg + db * db;
        if (d < bd) { bd = d; best = i; }
    }
    return best;
}
u32 Surf::rgb(u32 v) const {
    if (bpp <= 8) return colors()[v & 255] & 0xffffff;
    if (std888) return v & 0xffffff;
    if (lut16) return lut16[v & 0xffff];
    return unpack(v, ch[0]) << 16 | unpack(v, ch[1]) << 8 | unpack(v, ch[2]);
}
static int sys_nearest(u32 c);
int Surf::near_idx(u32 c) const {
    c &= 0xffffff;
    if (devpal) return sys_nearest(c);
    if (npal <= 16) return nearest(pal, npal, c);
    if (cmap.key.empty()) { cmap.key.assign(4096, 0xffffffff); cmap.val.assign(4096, 0); }
    u32 k = ((c * 2654435761u) >> 20) & 4095;
    if (cmap.key[k] == c) return cmap.val[k];
    int i = nearest(pal, npal, c); cmap.key[k] = c; cmap.val[k] = i; return i;
}
u32 Surf::raw(u32 c) const {
    if (bpp <= 8) {
        if (mono) { u32 l = ((c >> 16) & 255) * 30 + ((c >> 8) & 255) * 59 + (c & 255) * 11; return l >= 12750; }
        return near_idx(c);
    }
    if (std888) return c & 0xffffff;
    return pack((c >> 16) & 255, ch[0]) | pack((c >> 8) & 255, ch[1]) | pack(c & 255, ch[2]);
}
void Surf::fill(u8* r, int x0, int x1, u32 v) const {
    if (x1 <= x0) return;
    switch (bpp) {
    case 8: memset(r + x0, v, x1 - x0); break;
    case 16: for (int x = x0; x < x1; x++) { u16 t = v; memcpy(r + 2 * x, &t, 2); } break;
    case 32: for (int x = x0; x < x1; x++) memcpy(r + 4 * x, &v, 4); break;
    default: for (int x = x0; x < x1; x++) put(r, x, v);
    }
}

// ---------- object table ----------
// Handles stay in 16 bits while possible, like Win9x GDI.
static std::vector<Obj*> tab;
static std::vector<u32> freeslots;
static std::deque<u32> quarantine;
static u32 slot_h(u32 i) { return i < 0x3000 ? 0x3000 + 4 * i : 0x40000 + 4 * i; }
static int h_slot(u32 h) {
    if (h & 3) return -1;
    u32 i;
    if (h >= 0x3000 && h < 0xf000) i = (h - 0x3000) / 4;
    else if (h >= 0x40000 + 4 * 0x3000) i = (h - 0x40000) / 4;
    else return -1;
    return i < tab.size() ? (int)i : -1;
}
u32 obj_add(Obj* o) {
    u32 i;
    if (!freeslots.empty()) { i = freeslots.back(); freeslots.pop_back(); tab[i] = o; }
    else { i = tab.size(); tab.push_back(o); }
    o->h = slot_h(i); return o->h;
}
static bool inited;
static Bitmap* placeholder;
Obj* obj_get(u32 h) {
    int i = h_slot(h);
    if (i >= 0) return tab[i];
    if (h == 0x2003 && inited) {  // handle user32 returns for bitmaps it cannot load
        if (!placeholder) {
            placeholder = bmp_compat(16, 16); placeholder->Obj::h = h; placeholder->stock = true;
            u32 c = placeholder->raw(0xc0c0c0);
            for (int y = 0; y < 16; y++) placeholder->fill(placeholder->row(y), 0, 16, c);
        }
        return placeholder;
    }
    return nullptr;
}
static void obj_kill(Obj* o) {
    int i = h_slot(o->h);
    if (i >= 0) {
        tab[i] = nullptr; quarantine.push_back(i);
        if (quarantine.size() > 1024) { freeslots.push_back(quarantine.front()); quarantine.pop_front(); }
    }
    if (o == g_fgpal) g_fgpal = nullptr;
    delete o;
}
void obj_del(u32 h) {
    Obj* o = obj_get(h);
    if (!o || o->stock) return;
    if (o->refs > 0) { o->dead = true; return; }
    obj_kill(o);
}
void obj_ref(Obj* o) { if (o) o->refs++; }
void obj_unref(Obj* o) { if (o && --o->refs <= 0 && o->dead) obj_kill(o); }
template <class T> static void swapref(T*& slot, T* n) { obj_ref(n); T* o = slot; slot = n; obj_unref(o); }

// ---------- palettes ----------
u32 g_syspal[256];
static u32 g_syspal_gen = 1;
int g_syspal_use = 1;
Palette* g_fgpal;
static const u32 static20[20] = {0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xc0c0c0, 0xc0dcc0, 0xa6caf0,
                                 0xfffbf0, 0xa0a0a4, 0x808080, 0xff0000, 0x00ff00, 0xffff00, 0x0000ff, 0xff00ff, 0x00ffff, 0xffffff};
static bool sys_used[256];
static std::vector<u8> sys_list;  // indices eligible for matching
static u32 sc_key[8192]; static u8 sc_val[8192]; static u32 sc_gen;

static void syspal_changed() {
    g_syspal_gen++;
    sys_list.clear();
    for (int i = 0; i < 256; i++) if (sys_used[i]) sys_list.push_back(i);
    if (g_desk.bpp == 8) desk_dirty();
}
static int sys_nearest(u32 c) {
    if (sc_gen != g_syspal_gen) { memset(sc_key, 0xff, sizeof sc_key); sc_gen = g_syspal_gen; }
    u32 k = ((c * 2654435761u) >> 19) & 8191;
    if (sc_key[k] == c) return sc_val[k];
    int r = (c >> 16) & 255, g = (c >> 8) & 255, b = c & 255, best = 0, bd = INT32_MAX;
    // Prefer entries of the foreground palette so that duplicates resolve to the app's own slots.
    if (g_fgpal) for (size_t i = 0; i < g_fgpal->map.size(); i++) if (g_syspal[g_fgpal->map[i]] == c) { sc_key[k] = c; sc_val[k] = g_fgpal->map[i]; return sc_val[k]; }
    for (u8 i : sys_list) {
        u32 e = g_syspal[i];
        if (e == c) { best = i; break; }
        int dr = (int)((e >> 16) & 255) - r, dg = (int)((e >> 8) & 255) - g, db = (int)(e & 255) - b;
        int d = dr * dr + dg * dg + db * db;
        if (d < bd) { bd = d; best = i; }
    }
    sc_key[k] = c; sc_val[k] = best; return best;
}
static void syspal_reset() {
    memset(g_syspal, 0, sizeof g_syspal); memset(sys_used, 0, sizeof sys_used);
    for (int i = 0; i < 10; i++) { g_syspal[i] = static20[i]; g_syspal[246 + i] = static20[10 + i]; }
    if (g_syspal_use == 1) for (int i = 0; i < 10; i++) sys_used[i] = sys_used[246 + i] = true;
    else { g_syspal[0] = 0; g_syspal[255] = 0xffffff; sys_used[0] = sys_used[255] = true; }
    syspal_changed();
}
u32 pal_rgb(Palette* p, int i) {
    if (!p || p->e.empty()) return 0;
    if (i < 0 || i >= (int)p->e.size()) i = 0;
    u32 e = p->e[i];
    if ((e >> 24) & 2) return g_syspal[e & 255];
    return swap_rb(e);
}
int pal_map(Palette* p, int i) {
    if (!p || p->e.empty()) return 0;
    if (i < 0 || i >= (int)p->e.size()) i = 0;
    if (p->realized && i < (int)p->map.size()) return p->map[i];
    u32 e = p->e[i];
    if ((e >> 24) & 2) return e & 255;
    return sys_nearest(swap_rb(e));
}
int realize(Palette* p, bool bg) {
    if (!p || p->e.empty()) return 0;
    int n = p->e.size();
    if (dev_bpp() != 8) return 0;
    u32 before[256]; memcpy(before, g_syspal, sizeof before);
    if (p->stock) {
        if (!bg && g_fgpal) { g_fgpal->realized = false; g_fgpal = nullptr; syspal_reset(); }
        p->map.resize(n);
        for (int i = 0; i < n; i++) p->map[i] = sys_nearest(swap_rb(p->e[i]));
        p->realized = true;
    } else if (bg && g_fgpal && g_fgpal != p) {
        p->map.resize(n);
        for (int i = 0; i < n; i++) p->map[i] = ((p->e[i] >> 24) & 2) ? p->e[i] & 255 : sys_nearest(swap_rb(p->e[i]));
        p->realized = true;
        return 0;
    } else {
        if (g_fgpal && g_fgpal != p) g_fgpal->realized = false;
        g_fgpal = nullptr;
        p->map.assign(n, 0);
        if (n >= 256) {
            // Full palettes map one to one, which is what games building identity palettes rely on.
            for (int i = 0; i < 256; i++) {
                u32 e = p->e[i];
                if ((e >> 24) & 2) { p->map[i] = e & 255; continue; }
                g_syspal[i] = swap_rb(e); p->map[i] = i; sys_used[i] = true;
            }
            for (int i = 256; i < n; i++) p->map[i] = nearest(g_syspal, 256, swap_rb(p->e[i]));
        } else if (n <= 16 && g_game.num_opt("win16", 0)) {
            // Small palettes (often just black and white) share the colors already in use, as on Windows.
            bool taken[256] = {};
            std::vector<int> fresh;
            for (int i = 0; i < n; i++) {
                u32 e = p->e[i], fl = e >> 24, c = swap_rb(e);
                if (fl & 2) { p->map[i] = e & 255; continue; }
                int hit = -1;
                if (!(fl & 5)) {
                    if (c == 0xffffff && g_syspal[255] == c) hit = 255;
                    else for (int k = 0; k < 256; k++) if (sys_used[k] && g_syspal[k] == c) { hit = k; break; }
                }
                if (hit >= 0) { p->map[i] = hit; taken[hit] = true; } else fresh.push_back(i);
            }
            int lo = g_syspal_use == 1 ? 10 : 1, end = g_syspal_use == 1 ? 246 : 255, next = lo;
            for (int i : fresh) {
                int k = lo;
                while (k < end && (sys_used[k] || taken[k])) k++;
                if (k == end) { while (next < end && taken[next]) next++; k = next; }
                if (k >= end) { p->map[i] = nearest(g_syspal, 256, swap_rb(p->e[i])); continue; }
                g_syspal[k] = swap_rb(p->e[i]); sys_used[k] = taken[k] = true; p->map[i] = k;
            }
        } else {
            syspal_reset();
            int next = g_syspal_use == 1 ? 10 : 1, end = g_syspal_use == 1 ? 246 : 255;
            std::vector<int> late;
            for (int i = 0; i < n; i++) {
                u32 e = p->e[i], fl = e >> 24, c = swap_rb(e);
                if (fl & 2) { p->map[i] = e & 255; continue; }
                int hit = -1;
                if (!(fl & 5)) for (int k = 0; k < 256; k++) if (sys_used[k] && g_syspal[k] == c) { hit = k; break; }
                if (hit >= 0) { p->map[i] = hit; continue; }
                if (next < end) { g_syspal[next] = c; sys_used[next] = true; p->map[i] = next++; }
                else late.push_back(i);
            }
            syspal_changed();
            for (int i : late) p->map[i] = sys_nearest(swap_rb(p->e[i]));
        }
        p->realized = true; g_fgpal = p;
        syspal_changed();
    }
    int ch = 0;
    for (int i = 0; i < 256; i++) ch += before[i] != g_syspal[i];
    return ch;
}

// ---------- desktop ----------
Surf g_desk;
u32 g_desk_gen = 1;
static std::vector<u8> desk_mem;
static std::vector<u32> desk_out;
static bool dirty, active, foreign, known;
static u64 last_present, first_dirty, seen_frames;
static int want_w, want_h, base_w, base_h;

int dev_bpp() { return g_bpp == 8 || g_bpp == 16 || g_bpp == 24 || g_bpp == 32 ? g_bpp : g_bpp < 8 ? 8 : g_bpp < 16 ? 16 : 32; }
void dev_fmt(Surf& s) {
    int b = dev_bpp();
    s.devpal = b == 8; s.mono = false;
    if (b == 16) s.fmt(16, 0xf800, 0x7e0, 0x1f); else s.fmt(b);
    if (b == 8) s.npal = 256;
}
static void desk_alloc(int w, int h) {
    Surf n; n.w = w; n.h = h; dev_fmt(n);
    n.pitch = dib_stride(w, n.bpp);
    std::vector<u8> m((size_t)n.pitch * h + 16);
    n.top = m.data();
    if (g_desk.top) {
        int cw = std::min(w, g_desk.w), chh = std::min(h, g_desk.h);
        for (int y = 0; y < chh; y++) {
            if (n.same_fmt(g_desk)) memcpy(n.row(y), g_desk.row(y), cw * n.bpp / 8);
            else for (int x = 0; x < cw; x++) n.put(x, y, n.raw(g_desk.rgb(g_desk.get(x, y))));
        }
    }
    desk_mem.swap(m); g_desk = n; g_desk_gen++;
    if (active) dirty = true;
}
void desk_sync() {
    if (!inited) init();
    if (want_w && (base_w != g_screen_w || base_h != g_screen_h)) want_w = want_h = 0;
    int w = want_w ? want_w : g_screen_w, h = want_h ? want_h : g_screen_h;
    w = std::clamp(w, 1, 8192); h = std::clamp(h, 1, 8192);
    if (g_desk.w != w || g_desk.h != h || g_desk.bpp != dev_bpp()) desk_alloc(w, h);
}
void desk_resize(int w, int h) { want_w = w; want_h = h; base_w = g_screen_w; base_h = g_screen_h; desk_sync(); }

// DirectDraw, Glide and any other presenter that counts frames in g_frames take priority over GDI.
static int get_policy();
static void watch_foreign() {
    int dd = ddraw_owns(); bool gl = glide_owns(), now = dd == 1 || gl;
    if (now) { foreign = true; known = true; }
    else if (known) {
        known = false; foreign = false;
        if (get_policy() == 1) dirty = active;
        else { dirty = false; last_present = 0; first_dirty = 0; }
    }
    else if (g_frames != seen_frames) foreign = true;
    seen_frames = g_frames;
}
bool foreign_display() { watch_foreign(); return foreign; }
void desk_dirty() {
    if (!active || !first_dirty) { active = true; first_dirty = now_us(); }
    dirty = true;
}
static void present_now() {
    dirty = false; last_present = now_us();
    const Surf& s = g_desk; if (!s.top) return;
    desk_out.resize((size_t)s.w * s.h);
    u32 pal[256];
    if (s.bpp == 8) for (int i = 0; i < 256; i++) pal[i] = 0xff000000 | g_syspal[i];
    for (int y = 0; y < s.h; y++) {
        const u8* r = s.row(y); u32* o = &desk_out[(size_t)y * s.w];
        switch (s.bpp) {
        case 8: for (int x = 0; x < s.w; x++) o[x] = pal[r[x]]; break;
        case 16: for (int x = 0; x < s.w; x++) { u16 v; memcpy(&v, r + 2 * x, 2); o[x] = 0xff000000 | s.lut16[v]; } break;
        default: for (int x = 0; x < s.w; x++) o[x] = 0xff000000 | s.rgb(s.get(r, x));
        }
    }
    g_frames++; seen_frames = g_frames;
    host_present(desk_out.data(), s.w, s.h);
}
static int policy = -1;  // 0: yield to fullscreen presenters, 1: GDI game, 2: never present
static int get_policy() {
    if (policy < 0) {
        std::string m = g_game.get("gdi");
        if (m == "0" || m == "off") policy = 2;
        else if (m == "1" || m == "on" || g_game.gfx == "gdi" || g_game.gfx.empty()) policy = 1;
        else policy = 0;
    }
    return policy;
}
static std::vector<std::pair<u32, Rc>> painted_w;
Rc g_painted;
static void desk_tick() {
    if (!active || get_policy() == 2) return;
    if (!painted_w.empty()) { auto v = std::move(painted_w); painted_w.clear(); for (auto& [h, r] : v) { g_painted = r; user_painted(h); } }
    bool ui = user_ui_active();
    if (foreign_display() && !ui) { dirty = false; return; }
    if (!dirty) return;
    u64 n = now_us();
    if (policy == 0 && !ui) {
        // Fullscreen games often clear their window just before DirectDraw takes over.
        if (user_fullscreen() || !first_dirty) return;
        if (!last_present && n - first_dirty < 1500000) return;
    }
    if (n - last_present < 16000) return;
    present_now();
}

// ---------- bitmaps ----------
Bitmap::~Bitmap() { if (owned && mem) gfree(mem); }
Bitmap* bmp_new(int w, int h, int bpp, bool dib, bool topdown, u32 rm, u32 gm, u32 bm, u32 extmem) {
    if (w <= 0 || h <= 0 || w > 32768 || h > 65536) return nullptr;
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return nullptr;
    int st = dib ? dib_stride(w, bpp) : ddb_stride(w, bpp);
    u64 sz = (u64)st * h;
    if (sz > 0x20000000) return nullptr;
    u32 mem = extmem ? extmem : galloc((u32)sz + 16);
    if (!mem) return nullptr;
    auto* b = new Bitmap;
    b->w = w; b->h = h; b->mem = mem; b->owned = !extmem; b->dib = dib; b->topdown = topdown;
    b->fmt(bpp, rm, gm, bm);
    if (topdown) { b->top = MEM + mem; b->pitch = st; }
    else { b->top = MEM + mem + (size_t)st * (h - 1); b->pitch = -st; }
    if (bpp == 1) { b->pal[0] = 0; b->pal[1] = 0xffffff; b->npal = 2; b->mono = !dib; }
    else if (bpp == 4) b->set_pal(vga16(), 16);
    else if (bpp == 8) { b->npal = 256; if (!dib) b->devpal = true; }
    return b;
}
Bitmap* bmp_compat(int w, int h) {
    int b = dev_bpp();
    return b == 16 ? bmp_new(w, h, 16, false, true, 0xf800, 0x7e0, 0x1f) : bmp_new(w, h, b);
}
u32 brush_solid(u32 c) { auto* b = new Brush; b->color = c; return obj_add(b); }
Brush* brush_get(u32 h) {
    if (h >= 1 && h <= 31) return as<Brush>(sys_brush(h - 1));
    return as<Brush>(h);
}
u32 font_new(const LogFont& lf) { auto* f = new Font; f->lf = lf; f->lf.face[31] = 0; return obj_add(f); }

// ---------- DCs ----------
u32 g_stock[21];
static void state_ref(DCState& s) { obj_ref(s.pen); obj_ref(s.brush); obj_ref(s.font); obj_ref(s.pal); }
static void state_unref(DCState& s) { obj_unref(s.pen); obj_unref(s.brush); obj_unref(s.font); obj_unref(s.pal); }
DC::~DC() { for (auto& s : saved) state_unref(s); state_unref(*this); obj_unref(bmp); }
DC* dc_get(u32 h) {
    if (!inited) init();
    DC* d = as<DC>(h);
    if (d && d->track) {
        int x, y, w, hh;
        if ((d->track == 2 ? user_window_rect(d->hwnd, x, y, w, hh) : user_client_rect(d->hwnd, x, y, w, hh)) && (x != d->ox || y != d->oy || w != d->cw || hh != d->ch)) {
            d->ox = x; d->oy = y; d->cw = w; d->ch = hh; d->dirty_clip();
        }
    }
    return d;
}
DC* dc_new(DCKind k) {
    init();
    auto* d = new DC; d->kind = k;
    d->pen = as<Pen>(g_stock[7]); d->brush = as<Brush>(g_stock[0]); d->font = as<Font>(g_stock[13]); d->pal = as<Palette>(g_stock[15]);
    state_ref(*d);
    if (k == K_MEM) { d->bmp = as<Bitmap>(g_stock[20]); obj_ref(d->bmp); }
    obj_add(d); return d;
}
void dc_free(DC* d) { if (d) obj_kill(d); }
void dc_select_bmp(DC* d, Bitmap* b) { swapref(d->bmp, b); d->dirty_clip(); }
Surf* DC::surf() {
    if (bmp) return bmp;
    desk_sync(); return &g_desk;
}
Rc DC::bounds() {
    if (bmp) return {0, 0, bmp->w, bmp->h};
    desk_sync();
    if (kind == K_WIN) return {0, 0, std::max(cw, 0), std::max(ch, 0)};
    return {0, 0, g_desk.w, g_desk.h};
}
Rgn dc_clipdev(DC* d) {
    Rgn r = d->hasclip ? d->clip : Rgn(d->bounds());
    if (d->hasmeta) r = combine(r, d->meta, R_AND);
    return r;
}
const Rgn& DC::clipr() {
    Surf* s = surf();
    if (eff_ok && (bmp || eff_gen == g_desk_gen)) return eff;
    Rc lim = isect(offs(bounds(), ox, oy), {0, 0, s->w, s->h});
    eff = Rgn(lim);
    if (hasvis) eff = combine(eff, vis, R_AND);
    if (hasclip) eff = combine(eff, clip.moved(ox, oy), R_AND);
    if (hasmeta) eff = combine(eff, meta.moved(ox, oy), R_AND);
    eff_ok = true; eff_gen = g_desk_gen;
    return eff;
}
int dc_cliptype(DC* d) { return d->clipr().type(); }
int dc_setclip(DC* d, const Rgn* r, int op) {
    if (!r) { d->hasclip = false; d->clip = {}; }
    else {
        if (op == R_COPY) d->clip = *r;
        else d->clip = combine(d->hasclip ? d->clip : Rgn(d->bounds()), *r, op);
        d->hasclip = true;
    }
    d->dirty_clip();
    return dc_cliptype(d);
}
static int scale(s64 v, int num, int den) {
    if (num == den) return clampc(v);
    double q = (double)v * num / den;
    return clampc((s64)std::floor(q + 0.5));
}
int DC::dx(int x) const { return scale((s64)x - worg.x, vext.x, wext.x) + vorg.x; }
int DC::dy(int y) const { return scale((s64)y - worg.y, vext.y, wext.y) + vorg.y; }
int DC::lx(int x) const { return scale((s64)x - vorg.x, wext.x, vext.x) + worg.x; }
int DC::ly(int y) const { return scale((s64)y - vorg.y, wext.y, vext.y) + worg.y; }
u32 DC::rgb(u32 c) {
    switch (c >> 24) {
    case 1: return pal_rgb(pal, c & 0xffff);
    case 0x10: return g_syspal[c & 255];
    }
    return swap_rb(c);
}
u32 DC::raw(u32 c) {
    Surf* s = surf();
    if (s->indexed() && !s->mono) {
        if ((c >> 24) == 1) {
            if (s->devpal) return pal_map(pal, c & 0xffff);
            if (s->bpp == 8 && (int)(c & 0xffff) < s->npal) return c & 0xffff;
        }
        if ((c >> 24) == 0x10 && (int)(c & 0xffff) < s->ncolors()) return c & 0xffff;
        if ((c >> 24) == 2 && s->devpal && pal && !pal->e.empty()) {
            u32 want = swap_rb(c); std::vector<u32> t(pal->e.size());
            for (size_t i = 0; i < t.size(); i++) t[i] = pal_rgb(pal, i);
            return pal_map(pal, nearest(t.data(), t.size(), want));
        }
    }
    return s->raw(rgb(c));
}
void DC::touched(const Rc* area) {
    if (!screen()) return;
    desk_dirty();
    if (!track || inpaint || !hwnd) return;
    Rc r = area ? *area : Rc{-100000, -100000, 100000, 100000};
    for (auto& [h, o] : painted_w) if (h == hwnd) { o = {std::min(o.l, r.l), std::min(o.t, r.t), std::max(o.r, r.r), std::max(o.b, r.b)}; return; }
    painted_w.push_back({hwnd, r});
}

u32 dc_select(DC* d, u32 h) {
    if (h >= 1 && h <= 31) h = sys_brush(h - 1);
    Obj* o = obj_get(h);
    if (!o) return 0;
    u32 old;
    switch (o->type) {
    case T_PEN: case T_EXTPEN: old = d->pen->h; swapref(d->pen, (Pen*)o); return old;
    case T_BRUSH: old = d->brush->h; swapref(d->brush, (Brush*)o); return old;
    case T_FONT: old = d->font->h; swapref(d->font, (Font*)o); return old;
    case T_BMP:
        if (d->kind != K_MEM) return 0;
        old = d->bmp->Obj::h; dc_select_bmp(d, (Bitmap*)o); return old;
    case T_RGN: return dc_setclip(d, &((Region*)o)->r, R_COPY);
    case T_PAL: old = d->pal->h; swapref(d->pal, (Palette*)o); return old;
    default: return 0;
    }
}

u32 call_api(const char* dll, const char* name, std::initializer_list<u32> args) {
    u32 f = api_find(dll, name);
    return f ? guest_call(f, args) : 0;
}

static u32 stock_font(int h, int w, int weight, int cs, int pf, const char* face) {
    LogFont lf; lf.height = h; lf.width = w; lf.weight = weight; lf.charset = cs; lf.pitch = pf;
    strncpy(lf.face, face, 31);
    return font_new(lf);
}
void init() {
    if (inited) return;
    inited = true;
    int b = g_game.num_opt("bpp", 0);
    if (b == 8 || b == 16 || b == 24 || b == 32) g_bpp = b;
    syspal_reset();
    g_stock[0] = brush_solid(0xffffff); g_stock[1] = brush_solid(0xc0c0c0); g_stock[2] = brush_solid(0x808080);
    g_stock[3] = brush_solid(0x404040); g_stock[4] = brush_solid(0); g_stock[5] = brush_solid(0);
    as<Brush>(g_stock[5])->style = 1;
    auto pen = [](u32 c, u32 st) { auto* p = new Pen; p->color = c; p->style = st; return obj_add(p); };
    g_stock[6] = pen(0xffffff, 0); g_stock[7] = pen(0, 0); g_stock[8] = pen(0, 5);
    g_stock[10] = stock_font(12, 8, 400, 255, 1, "Terminal");
    g_stock[11] = stock_font(12, 9, 400, 0, 1, "Courier");
    g_stock[12] = stock_font(12, 9, 400, 0, 2, "MS Sans Serif");
    g_stock[13] = stock_font(16, 7, 700, 0, 0x22, "System");
    g_stock[14] = stock_font(16, 7, 700, 0, 0x22, "System");
    auto* p = new Palette; for (u32 c : static20) p->e.push_back(swap_rb(c));
    g_stock[15] = obj_add(p);
    g_stock[16] = stock_font(16, 8, 400, 0, 1, "Fixedsys");
    g_stock[17] = stock_font(-11, 0, 400, 1, 0x22, "MS Sans Serif");
    g_stock[18] = brush_solid(0xffffff); g_stock[19] = pen(0, 0);
    g_stock[20] = obj_add(bmp_new(1, 1, 1));
    for (u32 h : g_stock) if (h) obj_get(h)->stock = true;
    on_tick(desk_tick);
}

}  // namespace gdi

using namespace gdi;
#define DCARG(v, i, fail) DC* v = dc_get(a[i]); if (!v) return fail

// ---------- bridge ----------
u32 gdi_surface_dc(u32 bits, int w, int h, int pitch, int bpp, u32 rm, u32 gm, u32 bm, const u32* pal) {
    init();
    DC* d = dc_new(K_EXT);
    auto* b = new Bitmap;
    b->w = std::max(w, 0); b->h = std::max(h, 0); b->mem = bits; b->owned = false; b->ext = true; b->topdown = true;
    if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) { b->w = b->h = 0; bpp = 32; }
    if (!bits) b->w = b->h = 0;
    b->fmt(bpp, rm, gm, bm);
    b->top = MEM + bits; b->pitch = pitch;
    if (bpp == 8) {
        u32 c[256];
        for (int i = 0; i < 256; i++) c[i] = pal ? pal[i] & 0xffffff : i * 0x010101u;
        b->set_pal(c, 256);
    }
    obj_add(b); b->dead = true; dc_select_bmp(d, b);
    return d->h;
}
void gdi_release_dc(u32 h) { DC* d = dc_get(h); if (d && d->kind == K_EXT) dc_free(d); }

u32 gdi_window_dc(u32 hwnd, int x, int y, int w, int h) {
    DC* d = dc_new(K_WIN);
    d->hwnd = hwnd; d->ox = x; d->oy = y; d->cw = w; d->ch = h;
    return d->h;
}
void gdi_window_release(u32 h) {
    DC* d = dc_get(h); if (!d || !d->screen()) return;
    d->inpaint = false;
    if (!d->owned) dc_free(d);
}
void gdi_desktop(int w, int h) { init(); desk_resize(w, h); }
void gdi_present() { if (inited) desk_tick(); }
bool gdi_desktop_active() {
    if (get_policy() == 2) return false;
    if (user_ui_active()) return true;
    if (foreign_display()) return false;
    if (policy == 1) return active || !g_game.gfx.empty();
    return active && !user_fullscreen();
}

// ---------- objects ----------
GAPI(GetStockObject, 1) { init(); return a[0] < 20 ? g_stock[a[0]] : 0; }
GAPI(SelectObject, 2) { DCARG(d, 0, 0); return dc_select(d, a[1]); }
GAPI(DeleteObject, 1) {
    init(); Obj* o = obj_get(a[0]);
    if (!o) return a[0] >= 1 && a[0] <= 31;
    if (o->type == T_DC) { DC* d = (DC*)o; if (d->kind == K_MEM) dc_free(d); return 1; }
    obj_del(a[0]); return 1;
}
GAPI(GetObjectType, 1) {
    init(); Obj* o = obj_get(a[0]); if (!o) return 0;
    if (o->type == T_DC) return ((DC*)o)->kind == K_MEM ? 10 : 3;
    return o->type;
}
GAPI(GetCurrentObject, 2) {
    DCARG(d, 0, 0);
    switch (a[1]) {
    case 1: case 11: return d->pen->h;
    case 2: return d->brush->h;
    case 5: return d->pal->h;
    case 6: return d->font->h;
    case 7: return d->bmp ? d->bmp->Obj::h : g_stock[20];
    }
    return 0;
}
GAPI(UnrealizeObject, 1) {
    init(); Obj* o = obj_get(a[0]); if (!o) return 0;
    if (o->type == T_PAL && o != g_fgpal) ((Palette*)o)->realized = false;
    return 1;
}

static u32 get_object(u32 h, u32 n, u32 out, bool wide) {
    init();
    if (h >= 1 && h <= 31) h = sys_brush(h - 1);
    Obj* o = obj_get(h); if (!o) return 0;
    u8 buf[256] = {}; u32 sz = 0;
    auto P = [&](int i, u32 v) { memcpy(buf + 4 * i, &v, 4); };
    switch (o->type) {
    case T_BMP: {
        auto* b = (Bitmap*)o;
        P(1, b->w); P(2, b->h); P(3, ddb_stride(b->w, b->bpp)); P(4, 1 | b->bpp << 16); P(5, b->dib ? b->mem : 0);
        sz = 24;
        if (b->dib && out && n >= 84) {
            memcpy(buf + 24, b->bmih, 40);
            if (b->bmih[4] == 3) { P(16, b->ch[0].mask); P(17, b->ch[1].mask); P(18, b->ch[2].mask); }
            P(19, b->section); P(20, b->offset); sz = 84;
        }
        break;
    }
    case T_PEN: { auto* p = (Pen*)o; P(0, p->style); P(1, p->width); P(3, p->color); sz = 16; break; }
    case T_EXTPEN: {
        auto* p = (Pen*)o; P(0, p->style); P(1, p->width); P(2, p->bstyle); P(3, p->color); P(4, p->hatch);
        u32 k = std::min<u32>(p->dashes.size(), 16); P(5, k);
        for (u32 i = 0; i < k; i++) P(6 + i, p->dashes[i]);
        sz = 28 + (k > 1 ? 4 * (k - 1) : 0); break;
    }
    case T_BRUSH: { auto* b = (Brush*)o; P(0, b->style); P(1, b->color); P(2, b->hatch); sz = 12; break; }
    case T_FONT: {
        auto& lf = ((Font*)o)->lf;
        if (!wide) { memcpy(buf, &lf, 60); sz = 60; }
        else { memcpy(buf, &lf, 28); auto w = widen(lf.face, strlen(lf.face)); memcpy(buf + 28, w.data(), 2 * std::min<size_t>(w.size(), 31)); sz = 92; }
        break;
    }
    case T_PAL: { u16 c = ((Palette*)o)->e.size(); memcpy(buf, &c, 2); sz = 2; break; }
    default: return 0;
    }
    if (!out) return sz;
    u32 k = std::min(n, sz); memcpy(gptr(out), buf, k); return k;
}
GAPI(GetObjectA, 3) { return get_object(a[0], a[1], a[2], false); }
GAPI(GetObjectW, 3) { return get_object(a[0], a[1], a[2], true); }

// ---------- DCs ----------
static u32 create_dc(const std::string& drv, const std::string& dev, DCKind k) {
    std::string s = lower(drv), t = lower(dev);
    if (!s.empty() && s != "display" && !s.starts_with("\\\\.\\display") && !t.starts_with("\\\\.\\display") && t != "display") {
        TRACE("gdi: CreateDC(%s, %s) unsupported", drv.c_str(), dev.c_str());
        return 0;
    }
    if (s.empty() && t.empty()) return 0;
    return dc_new(k)->h;
}
static std::string narrow(u32 p) { std::string s; for (char16_t c : wide_g(p, -1)) s += (char)c; return s; }
GAPI(CreateDCA, 4) { return create_dc(gstr(a[0]), gstr(a[1]), K_SCREEN); }
GAPI(CreateDCW, 4) { return create_dc(narrow(a[0]), narrow(a[1]), K_SCREEN); }
GAPI(CreateICA, 4) { return create_dc(gstr(a[0]), gstr(a[1]), K_SCREEN); }
GAPI(CreateICW, 4) { return create_dc(narrow(a[0]), narrow(a[1]), K_SCREEN); }
GAPI(CreateCompatibleDC, 1) { return dc_new(K_MEM)->h; }
GAPI(DeleteDC, 1) {
    DCARG(d, 0, 0);
    if (d->kind == K_EXT || d->owned) return 1;
    dc_free(d); return 1;
}
GAPI(ResetDCA, 2) { DCARG(d, 0, 0); return a[0]; }
GAPI(SaveDC, 1) { DCARG(d, 0, 0); d->saved.push_back(*d); state_ref(d->saved.back()); return d->saved.size(); }
GAPI(RestoreDC, 2) {
    DCARG(d, 0, 0);
    int n = d->saved.size(), i = a.i(1);
    i = i < 0 ? n + i : i - 1;
    if (i < 0 || i >= n) return 0;
    DCState s = d->saved[i]; state_ref(s);
    DCState old = *d; (DCState&)*d = s; state_unref(old);
    while ((int)d->saved.size() > i) { state_unref(d->saved.back()); d->saved.pop_back(); }
    d->dirty_clip(); return 1;
}
GAPI(GetDeviceCaps, 2) {
    init();
    DC* d = as<DC>(a[0]);
    int bpp = dev_bpp();
    if (d && d->kind == K_EXT) bpp = d->bmp->bpp;
    switch (a[1]) {
    case 0: return 0x400;
    case 2: return 1;
    case 4: return g_screen_w * 254 / 960;
    case 6: return g_screen_h * 254 / 960;
    case 8: case 118: return g_screen_w;
    case 10: case 117: return g_screen_h;
    case 12: return bpp;
    case 14: return 1;
    case 16: case 18: return bpp == 8 ? 256 : (u32)-1;
    case 24: return bpp == 8 ? 20 : (u32)-1;
    case 28: return 0x1ff;
    case 30: return 0xfe;
    case 32: return 0xff;
    case 34: return 0x7807;
    case 36: return 1;
    case 38: return 0x7e99 | (bpp == 8 ? 0x100 : 0);
    case 40: case 42: return 36;
    case 44: return 51;
    case 88: case 90: return 96;
    case 104: return bpp == 8 ? 256 : 0;
    case 106: return 20;
    case 108: return bpp == 8 ? 18 : 24;
    case 116: return 60;
    case 120: return 3;
    }
    return 0;
}

// ---------- attributes ----------
#define ATTR(set, get, field, fail) \
    GAPI(set, 2) { DCARG(d, 0, fail); u32 o = d->field; d->field = a[1]; return o; } \
    GAPI(get, 1) { DCARG(d, 0, fail); return d->field; }
ATTR(SetBkColor, GetBkColor, bg, 0xffffffff)
ATTR(SetTextColor, GetTextColor, fg, 0xffffffff)
ATTR(SetDCBrushColor, GetDCBrushColor, dcbrushcol, 0xffffffff)
ATTR(SetDCPenColor, GetDCPenColor, dcpencol, 0xffffffff)
ATTR(SetBkMode, GetBkMode, bkmode, 0)
ATTR(SetROP2, GetROP2, rop2, 0)
ATTR(SetPolyFillMode, GetPolyFillMode, fillmode, 0)
ATTR(SetStretchBltMode, GetStretchBltMode, stretch, 0)
ATTR(SetTextAlign, GetTextAlign, align, 0xffffffff)
ATTR(SetArcDirection, GetArcDirection, arcdir, 0)
ATTR(SetGraphicsMode, GetGraphicsMode, gfxmode, 0)
ATTR(SetLayout, GetLayout, layout, 0xffffffff)
GAPI(SetMapperFlags, 2) { DCARG(d, 0, 0xffffffff); u32 o = d->mapper; d->mapper = a[1]; return o; }
GAPI(SetTextCharacterExtra, 2) { DCARG(d, 0, 0x80000000); u32 o = d->extra; d->extra = a.i(1); return o; }
GAPI(GetTextCharacterExtra, 1) { DCARG(d, 0, 0x80000000); return d->extra; }
GAPI(SetTextJustification, 3) { DCARG(d, 0, 0); d->jextra = a.i(1); d->jcount = a.i(2); return 1; }
GAPI(SetMiterLimit, 3) { DCARG(d, 0, 0); if (a[2]) wr<float>(a[2], d->miter); d->miter = a.f(1); return 1; }
GAPI(GetMiterLimit, 2) { DCARG(d, 0, 0); if (a[1]) wr<float>(a[1], d->miter); return 1; }
GAPI(SetBrushOrgEx, 4) { DCARG(d, 0, 0); putpt(a[3], d->borg.x, d->borg.y); d->borg = {a.i(1), a.i(2)}; return 1; }
GAPI(GetBrushOrgEx, 2) { DCARG(d, 0, 0); putpt(a[1], d->borg.x, d->borg.y); return 1; }
GAPI(GetDCOrgEx, 2) { DCARG(d, 0, 0); putpt(a[1], d->ox, d->oy); return 1; }
GAPI(GetCurrentPositionEx, 2) { DCARG(d, 0, 0); putpt(a[1], d->pos.x, d->pos.y); return 1; }
GAPI(MoveToEx, 4) { DCARG(d, 0, 0); putpt(a[3], d->pos.x, d->pos.y); d->pos = {a.i(1), a.i(2)};
    if (d->inpath) { d->path.figs.push_back({d->dev(d->pos.x, d->pos.y)}); d->path.closed.push_back(false); } return 1; }

// ---------- mapping ----------
static void fix_iso(DC* d) {
    if (d->mapmode != 7) return;
    double x = fabs(d->sx()), y = fabs(d->sy());
    if (x > y) { int v = std::max(1, (int)lround(fabs(d->wext.x * y))); d->vext.x = d->vext.x < 0 ? -v : v; }
    else if (y > x) { int v = std::max(1, (int)lround(fabs(d->wext.y * x))); d->vext.y = d->vext.y < 0 ? -v : v; }
}
GAPI(SetMapMode, 2) {
    DCARG(d, 0, 0);
    int m = a.i(1), o = d->mapmode;
    if (m < 1 || m > 8) return 0;
    if (m == o) return o;
    int w = g_screen_w, h = g_screen_h, mw = w * 254 / 960, mh = h * 254 / 960;
    switch (m) {
    case 1: d->wext = d->vext = {1, 1}; break;
    case 2: d->wext = {mw * 10, mh * 10}; d->vext = {w, -h}; break;
    case 3: d->wext = {mw * 100, mh * 100}; d->vext = {w, -h}; break;
    case 4: d->wext = {w * 100 / 96, h * 100 / 96}; d->vext = {w, -h}; break;
    case 5: d->wext = {w * 1000 / 96, h * 1000 / 96}; d->vext = {w, -h}; break;
    case 6: d->wext = {w * 15, h * 15}; d->vext = {w, -h}; break;
    case 7: d->wext = {mw * 10, mh * 10}; d->vext = {w, -h}; break;
    }
    d->mapmode = m; fix_iso(d); return o;
}
GAPI(GetMapMode, 1) { DCARG(d, 0, 0); return d->mapmode; }
GAPI(SetViewportOrgEx, 4) { DCARG(d, 0, 0); putpt(a[3], d->vorg.x, d->vorg.y); d->vorg = {a.i(1), a.i(2)}; return 1; }
GAPI(SetWindowOrgEx, 4) { DCARG(d, 0, 0); putpt(a[3], d->worg.x, d->worg.y); d->worg = {a.i(1), a.i(2)}; return 1; }
GAPI(OffsetViewportOrgEx, 4) { DCARG(d, 0, 0); putpt(a[3], d->vorg.x, d->vorg.y); d->vorg.x += a.i(1); d->vorg.y += a.i(2); return 1; }
GAPI(OffsetWindowOrgEx, 4) { DCARG(d, 0, 0); putpt(a[3], d->worg.x, d->worg.y); d->worg.x += a.i(1); d->worg.y += a.i(2); return 1; }
GAPI(GetViewportOrgEx, 2) { DCARG(d, 0, 0); putpt(a[1], d->vorg.x, d->vorg.y); return 1; }
GAPI(GetWindowOrgEx, 2) { DCARG(d, 0, 0); putpt(a[1], d->worg.x, d->worg.y); return 1; }
GAPI(GetViewportExtEx, 2) { DCARG(d, 0, 0); putpt(a[1], d->vext.x, d->vext.y); return 1; }
GAPI(GetWindowExtEx, 2) { DCARG(d, 0, 0); putpt(a[1], d->wext.x, d->wext.y); return 1; }
static u32 set_ext(DC* d, Pt& e, int x, int y, u32 old) {
    putpt(old, e.x, e.y);
    if (d->mapmode < 7) return 1;
    if (!x || !y) return 0;
    e = {x, y}; fix_iso(d); return 1;
}
static u32 scale_ext(const Args& a, bool vp) {
    DCARG(d, 0, 0); Pt& e = vp ? d->vext : d->wext;
    if (d->mapmode < 7) { putpt(a[5], e.x, e.y); return 1; }
    if (!a[2] || !a[4]) return 0;
    return set_ext(d, e, (s64)e.x * a.i(1) / a.i(2), (s64)e.y * a.i(3) / a.i(4), a[5]);
}
GAPI(SetViewportExtEx, 4) { DCARG(d, 0, 0); return set_ext(d, d->vext, a.i(1), a.i(2), a[3]); }
GAPI(SetWindowExtEx, 4) { DCARG(d, 0, 0); return set_ext(d, d->wext, a.i(1), a.i(2), a[3]); }
GAPI(ScaleViewportExtEx, 6) { return scale_ext(a, true); }
GAPI(ScaleWindowExtEx, 6) { return scale_ext(a, false); }
GAPI(LPtoDP, 3) { DCARG(d, 0, 0); for (int i = 0; i < a.i(2); i++) { Pt p = getpt(a[1] + 8 * i); putpt(a[1] + 8 * i, d->dx(p.x), d->dy(p.y)); } return 1; }
GAPI(DPtoLP, 3) { DCARG(d, 0, 0); for (int i = 0; i < a.i(2); i++) { Pt p = getpt(a[1] + 8 * i); putpt(a[1] + 8 * i, d->lx(p.x), d->ly(p.y)); } return 1; }

// ---------- palettes ----------
#define PAL(v, i, fail) init(); Palette* v = as<Palette>(a[i]); if (!v) return fail
GAPI(CreatePalette, 1) {
    init(); u32 p = a[0]; if (!gok(p)) return 0;
    int n = r16(p + 2); if (!n) return 0;
    auto* o = new Palette; o->e.resize(n); memcpy(o->e.data(), gptr(p + 4), 4 * n);
    return obj_add(o);
}
GAPI(CreateHalftonePalette, 1) {
    init(); auto* o = new Palette; o->e.resize(256);
    for (int i = 0; i < 10; i++) { o->e[i] = swap_rb(static20[i]); o->e[246 + i] = swap_rb(static20[10 + i]); }
    int k = 10;
    for (int b = 0; b < 6; b++) for (int g = 0; g < 6; g++) for (int r = 0; r < 6; r++) o->e[k++] = r * 51 | g * 51 << 8 | b * 51 << 16;
    for (int i = 0; k < 246; i++) o->e[k++] = (i * 255 / 19 + 0) * 0x010101u;
    return obj_add(o);
}
GAPI(SelectPalette, 3) {
    DCARG(d, 0, 0); Palette* p = as<Palette>(a[1]); if (!p) return 0;
    u32 o = d->pal->h; swapref(d->pal, p); d->bgpal = a[2] != 0; return o;
}
GAPI(RealizePalette, 1) {
    DCARG(d, 0, 0xffffffff);
    if (dev_bpp() != 8) return 0;
    if (d->kind == K_MEM) {
        // Memory DCs share the device mapping; adopt the palette if nothing owns the device yet.
        if (!g_fgpal && !d->pal->stock) return realize(d->pal, false);
        if (d->pal != g_fgpal && !d->pal->realized) realize(d->pal, true);
        return 0;
    }
    if (d->kind == K_EXT) return 0;
    return realize(d->pal, d->bgpal && g_fgpal);
}
GAPI(GetPaletteEntries, 4) {
    PAL(p, 0, 0);
    u32 n = p->e.size(); if (!a[3]) return n;
    if (a[1] >= n) return 0;
    u32 k = std::min(a[2], n - a[1]); memcpy(gptr(a[3]), &p->e[a[1]], 4 * k); return k;
}
GAPI(SetPaletteEntries, 4) {
    PAL(p, 0, 0);
    u32 n = p->e.size(); if (p->stock || a[1] >= n || !a[3]) return 0;
    u32 k = std::min(a[2], n - a[1]); memcpy(&p->e[a[1]], gptr(a[3]), 4 * k); return k;
}
GAPI(AnimatePalette, 4) {
    PAL(p, 0, 0);
    u32 n = p->e.size(); if (p->stock || a[1] >= n || !a[3]) return 0;
    u32 k = std::min(a[2], n - a[1]); bool ch = false, any = false;
    for (u32 i = 0; i < k; i++) if ((p->e[a[1] + i] >> 24) & 1) { any = true; break; }
    for (u32 i = 0; i < k; i++) {
        u32 j = a[1] + i;
        if (any && !((p->e[j] >> 24) & 1)) continue;
        p->e[j] = (p->e[j] & 0xff000000) | (r32(a[3] + 4 * i) & 0xffffff);
        if (p == g_fgpal && j < p->map.size()) { g_syspal[p->map[j]] = swap_rb(p->e[j]); ch = true; }
    }
    if (ch) syspal_changed();
    return 1;
}
GAPI(ResizePalette, 2) {
    PAL(p, 0, 0); if (p->stock || !a[1] || a[1] > 65536) return 0;
    p->e.resize(a[1]); if (p->realized) p->map.resize(a[1]); return 1;
}
GAPI(GetNearestPaletteIndex, 2) {
    PAL(p, 0, 0xffffffff); if (p->e.empty()) return 0xffffffff;
    std::vector<u32> t(p->e.size()); for (size_t i = 0; i < t.size(); i++) t[i] = pal_rgb(p, i);
    return nearest(t.data(), t.size(), swap_rb(a[1]));
}
GAPI(GetNearestColor, 2) {
    DCARG(d, 0, 0xffffffff); Surf* s = d->surf();
    return swap_rb(s->rgb(d->raw(a[1])));
}
GAPI(GetSystemPaletteEntries, 4) {
    DCARG(d, 0, 0);
    // syspal=1: answer on truecolor desktops too, for games that seed an 8-bit palette from it unchecked.
    if (dev_bpp() != 8 && !g_game.num_opt("syspal", 0)) return 0;
    if (!a[3]) return 256;
    if (a[1] >= 256) return 0;
    u32 k = std::min<u32>(a[2], 256 - a[1]);
    for (u32 i = 0; i < k; i++) w32(a[3] + 4 * i, swap_rb(g_syspal[a[1] + i]));
    return k;
}
GAPI(GetSystemPaletteUse, 1) { DCARG(d, 0, 0); return g_syspal_use; }
GAPI(SetSystemPaletteUse, 2) {
    DCARG(d, 0, 0); if (a[1] < 1 || a[1] > 3) return 0;
    int o = g_syspal_use;
    if (o != a.i(1)) { g_syspal_use = a[1]; if (g_fgpal) { g_fgpal->realized = false; g_fgpal = nullptr; } syspal_reset(); }
    return o;
}
GAPI(UpdateColors, 1) { DCARG(d, 0, 0); return 1; }

// ---------- misc ----------
GAPI(GdiFlush, 0) { return 1; }
static u32 batch = 20;
GAPI(GdiSetBatchLimit, 1) { u32 o = batch; batch = a[0] ? a[0] : 20; return o; }
GAPI(GdiGetBatchLimit, 0) { return batch; }
GAPI(Escape, 5) { TRACE("gdi: Escape %d", a.i(1)); return 0; }
GAPI(ExtEscape, 6) { TRACE("gdi: ExtEscape %d", a.i(1)); return 0; }
GAPI(DrawEscape, 4) { return 0; }
GAPI(StartDocA, 2) { return (u32)-1; }
GAPI(StartPage, 1) { return (u32)-1; }
GAPI(EndPage, 1) { return (u32)-1; }
GAPI(EndDoc, 1) { return (u32)-1; }
GAPI(AbortDoc, 1) { return (u32)-1; }
GAPI(SetAbortProc, 2) { return 1; }
GAPI(SetColorAdjustment, 2) { return 1; }
GAPI(GetColorAdjustment, 2) {
    if (!a[1]) return 0;
    u16 v[12] = {24, 0, 0, 10000, 10000, 10000, 0, 10000, 0, 0, 0, 0}; memcpy(gptr(a[1]), v, 24); return 1;
}
static u16 ramp[768]; static bool ramp_set;
GAPI(GetDeviceGammaRamp, 2) {
    if (!a[1]) return 0;
    if (!ramp_set) for (int i = 0; i < 768; i++) ramp[i] = (i & 255) * 257;
    memcpy(gptr(a[1]), ramp, sizeof ramp); return 1;
}
GAPI(SetDeviceGammaRamp, 2) { if (!a[1]) return 0; memcpy(ramp, gptr(a[1]), sizeof ramp); ramp_set = true; return 1; }
GAPI(SetBoundsRect, 3) { return 1; }
GAPI(GetBoundsRect, 3) { putrc(a[1], {}); return 1; }
GAPI(CancelDC, 1) { return 1; }
GAPI(SetICMMode, 2) { return 1; }
