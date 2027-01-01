// MCI video for 16-bit programs: movies keep their own palette and are drawn unscaled, as MCIAVI does.
// Also decodes Gryphon's ARBC animation codec (Lion King Activity Center), whose 16-bit driver takes a
// background DIB through a private message and paints transparent pixels from it.
#include "mm16.h"
#include "media/media.h"
#include "gdi/gdi.h"

using namespace x16;
using namespace med;

namespace {
constexpr u32 ARBC = fourcc("ARBC"), VIDC = fourcc("vidc");
enum : u32 { E_IC_UNSUP = u32(-1), E_IC_FMT = u32(-2), E_IC_PARAM = u32(-6) };

// Walks one ARBC frame. f(x, y, n, color) covers n pixels of row y (bottom-up); color is 0xRRGGBB.
// key is the transparent color when `keyed`.
template <class Begin, class Fill> bool arbc_walk(const u8* d, u32 n, int w, int h, Begin begin, Fill fill) {
    if (n < 10) return n == 0;
    if (d[0]) return false;
    bool keyed = d[1] != 0;
    u32 key = d[2] << 16 | d[4] << 8 | d[6];
    u32 cnt = ld<u16>(d + 8), o = 10;
    for (u32 s = 0; s < cnt; s++) {
        if (o + 7 > n) return false;
        u32 c = d[o] << 16 | d[o + 2] << 8 | d[o + 4];
        u8 fl = d[o + 6]; o += 7;
        begin(c, keyed && c == key);
        for (int bit = 5; bit >= 0; bit--) {
            if (!(fl >> bit & 1)) continue;
            if (o + 2 > n) return false;
            int st = 1 << (2 * bit);
            u32 t = ld<u16>(d + o); o += 2;
            if (o + 4 * t > n) return false;
            for (u32 i = 0; i < t; i++, o += 4) {
                int ty = d[o] * 4 * st, tx = d[o + 1] * 4 * st; u32 m = ld<u16>(d + o + 2);
                for (int q = 0; q < 16; q++) {
                    if (!(m & (0x8000 >> q))) continue;
                    int x = tx + (q & 3) * st, y = ty + (q >> 2) * st;
                    if (x >= w) continue;
                    int len = std::min(st, w - x);
                    for (int yy = y; yy < std::min(y + st, h); yy++) fill(x, yy, len);
                }
            }
        }
    }
    return true;
}

struct Back {  // packed 8-bit DIB supplied by the program
    bool on = false;
    Dib d;
    std::vector<u8> bits;  // bottom-up
    u32 raw[256] = {};
    int ncol = 0;
    u8 at(int x, int y, int h) const {  // aligned to the top-left corner
        int r = y + (d.h - h);
        return x < d.w && r >= 0 && r < d.h ? bits[size_t(r) * d.stride() + x] : 0;
    }
};
Back pending_back;

int ncol_of(u32 bi) { u32 n = r32(bi + 32); return n && n <= 256 ? n : 256; }
void read_pal(u32 bi, u32* raw) {
    memset(raw, 0, 1024);
    memcpy(raw, MEM + bi + r32(bi), 4 * ncol_of(bi));
}
Back read_back(u32 bi) {
    Back b;
    if (!dib_parse_g(bi, b.d) || b.d.bpp != 8 || b.d.comp) return b;
    b.ncol = ncol_of(bi); read_pal(bi, b.raw);
    u32 bits = bi + r32(bi) + 4 * b.ncol; int st = b.d.stride();
    b.bits.resize(size_t(st) * b.d.h);
    for (int y = 0; y < b.d.h; y++) memcpy(&b.bits[size_t(y) * st], MEM + bits + size_t(b.d.topdown ? b.d.h - 1 - y : y) * st, st);
    b.on = true;
    return b;
}

struct Arbc {
    int w = 0, h = 0;
    u32 pal[256] = {};  // 0xRRGGBB
    int ncol = 256;
    Back back;
    std::unordered_map<u32, u8> cache;
    void setup(const Dib& d, const u32* raw, int n, const Back& b) {
        w = d.w; h = d.h; back = b;
        ncol = b.on ? b.ncol : n;
        for (int i = 0; i < 256; i++) pal[i] = (b.on ? b.raw[i] : raw[i]) & 0xffffff;
        cache.clear();
    }
    u8 index(u32 c) {
        if (!c) return 0;
        if (c == 0xffffff) return 255;
        auto it = cache.find(c);
        if (it != cache.end()) return it->second;
        int k = -1;
        for (int i = 0; i < ncol; i++) if (pal[i] == c) { k = i; break; }
        if (k < 0) k = gdi::nearest(pal, ncol, c);
        return cache[c] = u8(k);
    }
    // dst: bottom-up rows.
    bool decode(const u8* d, u32 n, u8* dst, int stride) {
        u8 c = 0; bool tr = false;
        return arbc_walk(d, n, w, h, [&](u32 col, bool t) { tr = t && back.on; if (!tr) c = index(col); },
            [&](int x, int y, int len) {
                u8* o = dst + size_t(y) * stride + x;
                if (!tr) { memset(o, c, len); return; }
                int r = y + (back.d.h - h);
                if (r < 0 || r >= back.d.h || x >= back.d.w) return;
                memcpy(o, &back.bits[size_t(r) * back.d.stride() + x], std::min(len, back.d.w - x));
            });
    }
};

// ---------------- IC interface ----------------
struct Ic { Back back; Arbc dec; bool began = false; };
std::map<u16, std::unique_ptr<Ic>> ics;
u16 next_ic = 0x7e01;
bool arbc_in(u32 bi, Dib& d) { return dib_parse_g(bi, d) && d.bpp == 8 && fcc_up(d.comp) == ARBC; }
bool arbc_out(u32 bi, const Dib& in) {
    Dib o;
    return dib_parse_g(bi, o) && o.bpp == 8 && !o.comp && o.w == in.w && o.h == in.h;
}
void ic_begin(Ic& ic, u32 bi, const Dib& d) {
    u32 raw[256]; read_pal(bi, raw);
    ic.dec.setup(d, raw, ncol_of(bi), ic.back); ic.began = true;
}
u32 ic_query(u32 in, u32 out) {
    Dib d;
    if (!arbc_in(in, d)) return E_IC_FMT;
    return out && !arbc_out(out, d) ? E_IC_FMT : 0;
}
u32 ic_decode(Ic& ic, u32 in, u32 src, u32 out, u32 dst) {
    Dib d, o;
    if (!arbc_in(in, d) || !arbc_out(out, d) || !dib_parse_g(out, o)) return E_IC_FMT;
    if (!src || !dst) return E_IC_PARAM;
    if (!ic.began) ic_begin(ic, in, d);
    u32 n = r32(in + 20);
    if (!n) {  // length unknown: measure the frame
        u32 p = src + 10, cnt = r16(src + 8);
        for (u32 s = 0; s < cnt && p - src < (16u << 20); s++) {
            u8 fl = r8(p + 6); p += 7;
            for (int b = 0; b < 6; b++) if (fl >> b & 1) p += 2 + 4 * r16(p);
        }
        n = p - src;
    }
    if (!o.topdown) { ic.dec.decode(MEM + src, n, MEM + dst, o.stride()); return 0; }
    int st = o.stride(); std::vector<u8> t(size_t(st) * o.h);
    for (int y = 0; y < o.h; y++) memcpy(&t[size_t(y) * st], MEM + dst + size_t(o.h - 1 - y) * st, st);
    ic.dec.decode(MEM + src, n, t.data(), st);
    for (int y = 0; y < o.h; y++) memcpy(MEM + dst + size_t(o.h - 1 - y) * st, &t[size_t(y) * st], st);
    return 0;
}

// ---------------- movies ----------------
struct ArbcMovie : Movie {
    std::shared_ptr<Avi> a;
    int s = 0;
    Arbc dec;
    std::vector<u8> idx, buf;  // bottom-up indices
    bool at(double t) override {
        auto& ix = a->st[s].idx;
        int want = std::clamp(int(t * fps + 1e-6), 0, int(ix.size()) - 1);
        if (want == cur) return false;
        int k = want;
        while (k > 0 && !(ix[k].flags & 0x10)) k--;
        if (want < cur || k > cur) cur = k - 1;
        while (cur < want) {
            auto& c = ix[++cur];
            buf.resize(c.size + 16);
            if (c.size && a->read(c.off, buf.data(), c.size)) dec.decode(buf.data(), c.size, idx.data(), w);
        }
        return true;
    }
};

struct Vid : Media {
    std::shared_ptr<Player> p;
    ArbcMovie* am = nullptr;
    u32 pal = 0;
    bool assert_pal = true;
    u32 hwnd = 0; Rect dst; bool full = false, vis = false;
    std::vector<gdi::Rc> covered;  // top-level windows above the movie at the last draw
    ~Vid() override { if (pal) { gdi::obj_del(pal); h16_drop(pal); } }

    double length() override { return p->length(); }
    double pos() override { return p->pos(); }
    void play() override { p->play(); }
    void pause() override { p->pause(); }
    void seek(double t) override { p->seek(t); }
    void gain(float l, float r) override { p->gain(l, r); }
    void speed(double r) override { p->speed(r); }
    bool has_audio() override { return p->has_audio(); }
    bool has_video() override { return p->has_video(); }
    int width() override { return p->width(); }
    int height() override { return p->height(); }
    double fps() override { return p->fps(); }
    Fmt audio_fmt() override { return p->audio_fmt(); }
    void tick() override {
        p->tick();
        if (p->on && p->mv->has_video() && p->mv->at(p->pos())) draw(0);
        else if (vis && !covered.empty() && p->mv->cur >= 0 && covers() != covered) draw(0);
    }
    void target(u32 hw, const Rect* r, bool f) override {
        hwnd = hw; dst = r ? *r : Rect{}; full = f;
        p->target(hw, r, f);
    }
    void show(bool v) override {
        if (vis && !v) p->scr.clear();
        vis = v; p->show(v);
        if (v) realize_pal();
    }
    void redraw(u32 dc) override {
        if (!p->mv->has_video()) return;
        p->mv->at(p->pos());
        draw(dc);
    }
    void realize_pal() {
        if (!pal || !assert_pal) return;
        gdi::init();
        if (gdi::dev_bpp() == 8) if (auto* q = gdi::as<gdi::Palette>(pal)) gdi::realize(q, false);
    }
    // Menus and dialogs stacked above the movie's top-level window.
    std::vector<gdi::Rc> covers() {
        std::vector<gdi::Rc> v;
        if (full || !hwnd) return v;
        u32 top = call("user32.dll", "GetAncestor", hwnd, 2);
        if (!top) return v;
        u32 t = call("user32.dll", "GetWindow", top, 0);
        for (int i = 0; t && t != top && i < 64; i++, t = call("user32.dll", "GetWindow", t, 2)) {
            int x, y, w, h;
            if (call("user32.dll", "IsWindowVisible", t) && user_window_rect(t, x, y, w, h) && w > 0 && h > 0) v.push_back({x, y, x + w, y + h});
        }
        return v;
    }
    void draw(u32 dc) {
        if (!vis && !dc) return;
        Movie& m = *p->mv;
        Rect cl;
        bool win = !full && client_rect(hwnd, cl) && cl.w > 0 && cl.h > 0;
        Rect r = dst.w > 0 && dst.h > 0 ? dst : Rect{0, 0, m.w, m.h};
        if (!am && !dc && !(win && gdi_desktop_active())) { p->scr.draw(m.frame); return; }
        u32 d = dc;
        if (!d) {
            if (win) {
                d = gdi_window_dc(hwnd, cl.x, cl.y, cl.w, cl.h);
                covered = covers();
                if (!covered.empty()) if (gdi::DC* g = gdi::dc_get(d)) {
                    g->vis = gdi::Rgn(gdi::Rc{cl.x, cl.y, cl.x + cl.w, cl.y + cl.h});
                    for (auto& c : covered) g->vis = gdi::combine(g->vis, gdi::Rgn(c), gdi::R_DIFF);
                    g->hasvis = true; g->dirty_clip();
                }
            } else {
                d = gdi_window_dc(0, 0, 0, g_screen_w, g_screen_h);
                double k = std::min(double(g_screen_w) / m.w, double(g_screen_h) / m.h);
                r.w = int(m.w * k); r.h = int(m.h * k); r.x = (g_screen_w - r.w) / 2; r.y = (g_screen_h - r.h) / 2;
            }
        }
        if (am) draw_idx(d, r);
        else if (!dither(d, m.frame, r)) draw_to_dc(d, m.frame, {0, 0, m.w, m.h}, r);
        if (!dc) { gdi_window_release(d); gdi_present(); }
    }
    // Truecolor film on an 8-bit desktop: ordered dithering into the colors in use.
    std::vector<s16> lut; u32 lut_pal[256] = {}; std::vector<u8> dbuf;
    bool dither(u32 dc, const Image& img, Rect r) {
        gdi::DC* g = gdi::dc_get(dc);
        if (!g || img.px.empty() || r.w <= 0 || r.h <= 0 || !g->surf()->devpal) return false;
        gdi::Surf* t = g->surf();
        if (lut.empty() || memcmp(lut_pal, gdi::g_syspal, 1024)) { lut.assign(32768, -1); memcpy(lut_pal, gdi::g_syspal, 1024); }
        static const int bay[16] = {0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5};
        dbuf.resize(img.px.size());
        for (int y = 0; y < img.h; y++) for (int x = 0; x < img.w; x++) {
            size_t i = size_t(y) * img.w + x; u32 c = img.px[i]; int o = (bay[(y & 3) * 4 + (x & 3)] - 8) * 2;
            int R = std::clamp(int(c >> 16 & 255) + o, 0, 255) >> 3, G = std::clamp(int(c >> 8 & 255) + o, 0, 255) >> 3, B = std::clamp(int(c & 255) + o, 0, 255) >> 3;
            s16& k = lut[R << 10 | G << 5 | B];
            if (k < 0) k = s16(t->near_idx((R * 255 / 31) << 16 | (G * 255 / 31) << 8 | B * 255 / 31));
            dbuf[i] = u8(k);
        }
        gdi::Surf s; s.w = img.w; s.h = img.h; s.fmt(8); s.pitch = img.w; s.top = dbuf.data(); s.devpal = true; s.npal = 256;
        gdi::Blt b; b.d = g; b.s = &s; b.x = r.x; b.y = r.y; b.w = r.w; b.h = r.h; b.sw = s.w; b.sh = s.h;
        gdi::blit(b);
        return true;
    }
    void draw_idx(u32 dc, Rect r) {
        gdi::DC* g = gdi::dc_get(dc);
        if (!g || r.w <= 0 || r.h <= 0) return;
        gdi::Surf s;
        s.w = am->w; s.h = am->h; s.fmt(8); s.pitch = -am->w; s.top = am->idx.data() + size_t(am->h - 1) * am->w;
        s.set_pal(am->dec.pal, 256);
        gdi::Surf* t = g->surf();
        gdi::Xlate x;
        gdi::xlate_init(x, &s, t);
        if (t->devpal) {
            x.s = &s; x.d = t; x.ident = x.tomono = false; x.table = true;
            for (int i = 0; i < 256; i++) x.t[i] = gdi::g_syspal[i] == am->dec.pal[i] ? i : t->near_idx(am->dec.pal[i]);
        }
        gdi::Blt b; b.d = g; b.s = &s; b.xl = &x;
        b.x = r.x; b.y = r.y; b.w = r.w; b.h = r.h; b.sw = s.w; b.sh = s.h;
        gdi::blit(b);
    }
};

std::weak_ptr<Vid> last;
std::map<u32, std::weak_ptr<Vid>> vids;
std::shared_ptr<Vid> vid(u32 id) { auto it = vids.find(id); return it == vids.end() ? nullptr : it->second.lock(); }

u32 make_pal(const u32* rgb) {
    Buf b(4 + 1024);
    w16(b, 0x300); w16(b + 2, 256);
    for (int i = 0; i < 256; i++) w32(b + 4 + 4 * i, gdi::swap_rb(rgb[i]) | (i && i < 255 ? 0x04000000u : 0));
    return call("gdi32.dll", "CreatePalette", b.p);
}

MediaP (*orig_open)(const std::string&);
MediaP open_video(const std::string& path) {
    last.reset();
    auto a = avi_open(path);
    int s = a ? a->find(fourcc("vids")) : -1;
    Dib d;
    bool have = s >= 0 && !a->st[s].idx.empty() && dib_parse(a->st[s].fmt.data(), a->st[s].fmt.size(), d);
    u32 raw[256] = {}; int n = 0;
    if (have && d.bpp <= 8 && d.bpp > 0) {
        auto& f = a->st[s].fmt; u32 hs = ld<u32>(f.data());
        n = std::min<int>(d.ncol, f.size() > hs ? (f.size() - hs) / 4 : 0);
        memcpy(raw, f.data() + hs, 4 * n);
    }
    auto v = std::make_shared<Vid>();
    if (have && fcc_up(d.comp) == ARBC) {
        auto m = std::make_unique<ArbcMovie>();
        m->a = a; m->s = s;
        int as = a->find(fourcc("auds"));
        if (as >= 0) avi_audio(*a, as, m->audio);
        m->dec.setup(d, raw, n ? n : 256, pending_back);
        m->w = d.w; m->h = d.h;
        m->idx.assign(size_t(d.w) * d.h, 0);
        if (m->dec.back.on) for (int y = 0; y < d.h; y++) for (int x = 0; x < d.w; x++) m->idx[size_t(y) * d.w + x] = m->dec.back.at(x, y, d.h);
        auto& st = a->st[s];
        m->fps = st.fps() > 0 && st.fps() < 1000 ? st.fps() : 15;
        m->dur = st.idx.size() / m->fps;
        v->am = m.get();
        v->pal = make_pal(m->dec.pal);
        v->p = std::make_shared<Player>(std::move(m));
    } else {
        MediaP m = orig_open ? orig_open(path) : nullptr;
        if (!m) return nullptr;
        v->p = std::static_pointer_cast<Player>(m);
        if (n > 16) {
            u32 c[256];
            for (int i = 0; i < 256; i++) c[i] = raw[i] & 0xffffff;
            c[255] = 0xffffff;
            v->pal = make_pal(c);
        } else if (v->p->has_video()) {
            gdi::init();
            if (gdi::dev_bpp() == 8) v->pal = call("gdi32.dll", "CreateHalftonePalette", 0);
        }
    }
    v->p->out = false;
    last = v;
    return v;
}
}  // namespace

namespace mm16 {
void video_hook() {
    static bool done;
    if (done || !g_video.open) return;
    done = true;
    orig_open = g_video.open; g_video.open = open_video;
}
void video_opened(u32 id) {
    std::erase_if(vids, [](auto& e) { return e.second.expired(); });
    if (!last.expired()) { vids[id] = last; last.reset(); }
}
u32 video_palette(u32 id) { auto v = vid(id); return v ? v->pal : 0; }
void video_show(u32 id) { if (auto v = vid(id)) { v->show(true); v->redraw(0); } }
void video_assert(u32 id, bool on) { if (auto v = vid(id)) v->assert_pal = on; }

u16 arbc_open(u32 handler) {
    if (fcc_up(handler) != ARBC) return 0;
    u16 h = next_ic; next_ic = next_ic >= 0x7ffd ? 0x7e01 : next_ic + 4;
    auto ic = std::make_unique<Ic>(); ic->back = pending_back;
    ics[h] = std::move(ic);
    return h;
}
bool arbc_is(u16 h) { return ics.count(h) != 0; }
u32 arbc_close(u16 h) { ics.erase(h); return 0; }
u32 arbc_send(u16 h, u32 msg, u32 a, u32 b) {
    auto it = ics.find(h);
    if (it == ics.end()) return u32(-8);
    Ic& ic = *it->second;
    u32 p = lin16(a), q = lin16(b);
    switch (msg) {
    case 0x4001: pending_back = b && p ? read_back(p) : Back{}; return 0x20;
    case 0x5002:
        if (!p) return 296;
        if (b < 296) return 0;
        { u32 v[6] = {296, VIDC, ARBC, 4, 0x10000, 0x104}; memcpy(MEM + p, v, 24); }
        memset(MEM + p + 24, 0, 272);
        gstrcpy(p + 24, "MS-ARBC", 16); gstrcpy(p + 40, "Gryphon's Anim Codec", 128); gstrcpy(p + 168, "arbc.drv", 128);
        return 296;
    case 0x5000: case 0x5001: case 0x401d: return 0;
    case 0x400a: case 0x401e: {
        Dib d;
        if (!arbc_in(p, d)) return E_IC_FMT;
        int n = ncol_of(p);
        if (!q) return msg == 0x400a ? 40 + 4 * n : E_IC_FMT;
        u32 raw[256]; read_pal(p, raw);
        if (ic.back.on) memcpy(raw, ic.back.raw, 1024);
        if (msg == 0x400a) { memcpy(MEM + q, MEM + p, 40); w32(q + 16, 0); w32(q + 20, d.stride() * d.h); }
        w32(q + 32, n); memcpy(MEM + q + r32(q), raw, 4 * n);
        return 0;
    }
    case 0x400b: return ic_query(p, q);
    case 0x400c: { u32 r = ic_query(p, q); if (!r) { Dib d; arbc_in(p, d); ic_begin(ic, p, d); } return r; }
    case 0x400d: return p ? ic_decode(ic, lin16(r32(p + 4)), lin16(r32(p + 8)), lin16(r32(p + 12)), lin16(r32(p + 16))) : u32(E_IC_PARAM);
    case 0x400e: case 0x403f: ic.began = false; return 0;
    case 0x403d: return p ? ic_query(lin16(r32(p + 4)), lin16(r32(p + 12))) : u32(E_IC_PARAM);
    case 0x403c: return p ? arbc_send(h, 0x400c, r32(p + 4), r32(p + 12)) : u32(E_IC_PARAM);
    case 0x403e: return p ? arbc_send(h, 0x400d, a, 0) : u32(E_IC_PARAM);
    }
    return E_IC_UNSUP;
}
}  // namespace mm16
