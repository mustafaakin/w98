// Movie playback and presentation.
#include "media.h"
#include "ui.h"


namespace med {

namespace {
struct AviMovie : Movie {
    std::shared_ptr<Avi> a;
    int s = -1;
    std::unique_ptr<Decoder> dec;
    std::vector<u8> buf;
    bool at(double t) override {
        if (!dec) return false;
        auto& ix = a->st[s].idx;
        int want = std::clamp(int(t * fps + 1e-6), 0, int(ix.size()) - 1);
        if (want == cur) return false;
        int k = want;
        while (k > 0 && !(ix[k].flags & 0x10)) k--;
        if (want < cur || k > cur) cur = k - 1;
        while (cur < want) {
            auto& c = ix[++cur];
            buf.resize(c.size + 64);
            if (a->read(c.off, buf.data(), c.size)) dec->decode(buf.data(), c.size, c.flags & 0x10);
        }
        frame = dec->image();
        return true;
    }
};
}  // namespace

std::unique_ptr<Movie> movie_open(const std::string& path) {
    VFile* f = vfs_open(path);
    if (!f) return nullptr;
    u8 h[12] = {};
    vfs_read(f, h, 12);
    s64 size = vfs_size(f);
    vfs_close(f);
    if (!memcmp(h, "RIFF", 4) && !memcmp(h + 8, "AVI ", 4)) {
        auto m = std::make_unique<AviMovie>();
        m->a = avi_open(path);
        if (!m->a) return nullptr;
        int as = m->a->find(fourcc("auds"));
        if (as >= 0) avi_audio(*m->a, as, m->audio);
        m->s = m->a->find(fourcc("vids"));
        if (m->s >= 0 && !m->a->st[m->s].idx.empty()) {
            auto& st = m->a->st[m->s];
            m->dec = decoder_open(st.fmt, st.handler);
            if (!m->dec) return nullptr;
            m->frame = m->dec->image();
            m->w = m->frame.w; m->h = m->frame.h;
            m->fps = st.fps() > 0 && st.fps() < 1000 ? st.fps() : 15;
            m->dur = st.idx.size() / m->fps;
        } else if (m->has_audio()) m->dur = double(m->audio.pcm.size() / m->audio.fmt.align()) / m->audio.fmt.rate;
        else return nullptr;
        return m;
    }
    if (h[0] == 0 && h[1] == 0 && h[2] == 1 && (h[3] == 0xBA || h[3] == 0xB3) && size < (512 << 20)) {
        std::vector<u8> d;
        return vfs_load(path, d) ? mpeg_open(std::move(d)) : nullptr;
    }
    return nullptr;
}

// ---------------- presentation ----------------
bool client_rect(u32 hwnd, Rect& r) { return hwnd && user_client_rect(hwnd, r.x, r.y, r.w, r.h); }

namespace {
struct GBuf {
    u32 bi = 0, bits = 0, cap = 0;
    void fill(const Image& img, Rect sr) {
        if (!bi) bi = galloc(64);
        u32 n = sr.w * sr.h * 4;
        if (n > cap) { if (bits) gfree(bits); bits = galloc(n); cap = n; }
        make_bih(MEM + bi, sr.w, sr.h, PixFmt{});
        blit(img, sr, MEM + bits + (sr.h - 1) * sr.w * 4, -sr.w * 4, sr.w, sr.h, {0, 0, sr.w, sr.h}, PixFmt{});
    }
} gb;
// When no GDI desktop is in use (DirectDraw games, or a minimal GDI) frames go straight to the host.
std::vector<u32> canvas;
int cw, ch;
bool canvas_live;
}  // namespace

void draw_to_dc(u32 dc, const Image& img, Rect sr, Rect dr) {
    if (img.px.empty() || sr.w <= 0 || sr.h <= 0 || dr.w <= 0 || dr.h <= 0 || sr.w > 8192 || sr.h > 8192) return;
    gb.fill(img, sr);
    call_api("gdi32.dll", "StretchDIBits", {dc, u32(dr.x), u32(dr.y), u32(dr.w), u32(dr.h), 0, 0, u32(sr.w), u32(sr.h), gb.bits, gb.bi, 0, 0xCC0020});
}

void Screen::draw(const Image& img, u32 dc) {
    if (!visible || img.px.empty()) return;
    Rect src{0, 0, img.w, img.h}, cl;
    bool win = !full && client_rect(hwnd, cl) && cl.w > 0 && cl.h > 0;
    if (dc) { draw_to_dc(dc, img, src, dst.w > 0 ? dst : win ? Rect{0, 0, cl.w, cl.h} : src); return; }
    if (win && gdi_desktop_active()) {
        u32 d = gdi_window_dc(hwnd, cl.x, cl.y, cl.w, cl.h);
        draw_to_dc(d, img, src, dst.w > 0 ? dst : Rect{0, 0, cl.w, cl.h});
        gdi_window_release(d);
        gdi_present();
        return;
    }
    int W = std::clamp(g_screen_w, 160, 4096), H = std::clamp(g_screen_h, 120, 4096);
    if (!canvas_live || W != cw || H != ch) { cw = W; ch = H; canvas.assign(size_t(W) * H, 0xFF000000); canvas_live = true; }
    Rect dr;
    if (win) {
        dr = dst.w > 0 ? Rect{cl.x + dst.x, cl.y + dst.y, dst.w, dst.h} : cl;
    } else {
        double k = std::min(double(W) / img.w, double(H) / img.h);
        dr.w = int(img.w * k); dr.h = int(img.h * k); dr.x = (W - dr.w) / 2; dr.y = (H - dr.h) / 2;
    }
    blit(img, src, (u8*)canvas.data(), W * 4, W, H, dr, PixFmt{});
    host_present(canvas.data(), W, H);
}
void Screen::clear() {
    if (canvas_live) {
        canvas_live = false;
        std::fill(canvas.begin(), canvas.end(), 0xFF000000);
        host_present(canvas.data(), cw, ch);
    }
}

// ---------------- player ----------------
Player::Player(std::unique_ptr<Movie> m) : mv(std::move(m)) {
    if (mv->has_audio()) snd = media_pcm(std::move(mv->audio));
    scr.visible = false;
}
double Player::pos() {
    if (!on) return base;
    return std::min(mv->dur, base + (now_us() - t0) / 1e6 * rate);
}
void Player::play() {
    if (on) return;
    on = true; t0 = now_us();
    if (snd) { snd->seek(base); snd->play(); }
}
void Player::pause() {
    if (!on) return;
    base = pos(); on = false;
    if (snd) snd->pause();
}
void Player::seek(double t) {
    base = std::clamp(t, 0.0, mv->dur); t0 = now_us();
    if (snd) snd->seek(base);
}
void Player::speed(double r) {
    base = pos(); t0 = now_us();
    rate = std::clamp(r, 0.1, 8.0);
    if (snd) snd->speed(rate);
}
void Player::tick() {
    if (on && pos() >= mv->dur) pause();
    if (on_tick_) on_tick_();
    if (!on || !out || !mv->has_video()) return;
    if (mv->at(pos())) scr.draw(mv->frame);
}
void Player::target(u32 hwnd, const Rect* dst, bool full) {
    scr.hwnd = hwnd; scr.dst = dst ? *dst : Rect{}; scr.full = full;
}
void Player::show(bool v) {
    if (scr.visible && !v) scr.clear();
    scr.visible = v;
}
void Player::redraw(u32 dc) {
    if (!out || !mv->has_video()) return;
    mv->at(pos());
    scr.draw(mv->frame, dc);
}
std::shared_ptr<Player> player_open(const std::string& path) {
    auto m = movie_open(path);
    if (!m) return nullptr;
    auto p = std::make_shared<Player>(std::move(m));
    media_watch(p);
    return p;
}

std::shared_ptr<Player> any_player(const std::string& path) {
    if (auto p = player_open(path)) return p;
    auto m = std::make_unique<Movie>();
    if (load_wav_file(path, m->audio)) {
        m->dur = double(m->audio.pcm.size() / m->audio.fmt.align()) / m->audio.fmt.rate;
        auto p = std::make_shared<Player>(std::move(m));
        media_watch(p);
        return p;
    }
    if (MediaP s = media_midi(path, nullptr)) {
        m->dur = s->length();
        auto p = std::make_shared<Player>(std::move(m));
        p->snd = s;
        media_watch(s); media_watch(p);
        return p;
    }
    return nullptr;
}

namespace { auto& coms = *new std::unordered_map<u32, std::unique_ptr<ComObj>>; u32 com_next = 1; }
u32 com_add(ComObj* o, std::initializer_list<u32> vts) {
    o->id = com_next++;
    for (u32 v : vts) o->ifs.push_back(com_new(v, o->id));
    coms[o->id].reset(o);
    return o->ifs[0];
}
ComObj* com_by_id(u32 id) { auto it = coms.find(id); return it == coms.end() ? nullptr : it->second.get(); }
ComObj* com_get(u32 o) {
    if (!gok(o)) return nullptr;
    auto it = coms.find(com_id(o));
    if (it == coms.end()) return nullptr;
    for (u32 i : it->second->ifs) if (i == o) return it->second.get();
    return nullptr;
}
u32 com_out(ComObj* o, int i, u32 out) {
    if (!gok(out)) return E_PTR;
    o->refs++; w32(out, o->ifs[i]);
    return 0;
}
u32 com_qi(const Args& a) {
    ComObj* o = com_get(a[0]);
    if (!o || !gok(a[1]) || !gok(a[2])) return E_PTR;
    u32 i = r32(a[1]);
    int k = i ? o->query(i) : 0;
    if (k < 0) {
        static std::vector<u32> seen;
        if (std::find(seen.begin(), seen.end(), i) == seen.end()) { seen.push_back(i); logf("media: no interface %s", guid_str(a[1]).c_str()); }
        w32(a[2], 0); return E_NOIFACE; }
    return com_out(o, k, a[2]);
}
u32 com_addref(const Args& a) { ComObj* o = com_get(a[0]); return o ? ++o->refs : 0; }
u32 com_release(const Args& a) {
    ComObj* o = com_get(a[0]);
    if (!o) return 0;
    if (--o->refs) return o->refs;
    for (u32 i : o->ifs) w32(i + 4, 0);
    auto it = coms.find(o->id);
    auto dead = std::move(it->second);
    coms.erase(it);
    return 0;
}
u32 ev_new() { return call_api("kernel32.dll", "CreateEventA", {0, 1, 0, 0}); }
void ev_reset(u32 h) { if (h) call_api("kernel32.dll", "ResetEvent", {h}); }
void ev_free(u32 h) { if (h) call_api("kernel32.dll", "CloseHandle", {h}); }

u32 guid_mem(const char* s) {
    static std::map<std::string, u32> cache;
    u32& p = cache[s];
    if (p) return p;
    p = galloc(16);
    unsigned a, b, c, d[8];
    sscanf(s, "%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x", &a, &b, &c, &d[0], &d[1], &d[2], &d[3], &d[4], &d[5], &d[6], &d[7]);
    w32(p, a); w16(p + 4, b); w16(p + 6, c);
    for (int i = 0; i < 8; i++) w8(p + 8 + i, d[i]);
    return p;
}
}  // namespace med

using namespace med;

// ---------------- windows for MCI video ----------------
static u32 make_window(u32 parent, u32 style, int w, int h, const std::string& title) {
    static u32 cls;
    if (!cls) {
        cls = gstrdup("AVIWnd32");
        u32 wc = galloc(40);
        w32(wc + 4, api_find("user32.dll", "DefWindowProcA"));
        w32(wc + 28, call_api("gdi32.dll", "GetStockObject", {4}));
        w32(wc + 36, cls);
        call_api("user32.dll", "RegisterClassA", {wc});
    }
    if (!style) style = parent ? 0x40000000 : 0x00CA0000;
    if (parent && !(style & 0xC0000000)) style |= 0x40000000;
    if ((style & 0x40000000) && !parent) parent = main_hwnd();
    if (!parent) style &= ~0x40000000u;
    u32 t = gstrdup(title);
    u32 hw = call_api("user32.dll", "CreateWindowExA", {0, cls, t, style & ~0x10000000u, 0, 0, u32(w), u32(h), parent, 0, g_exe ? g_exe->base : 0, 0});
    gfree(t);
    return hw;
}
namespace {
static struct Hook { Hook() {
    g_video.open = [](const std::string& p) -> MediaP { return player_open(p); };
    g_video.make_window = make_window;
    g_video.kill_window = [](u32 h) { call_api("user32.dll", "DestroyWindow", {h}); };
    g_video.client = client_rect;
    g_video.window_cmd = [](u32 h, u32 show, const char* title) {
        if (show != 0xFFFFFFFF) call_api("user32.dll", "ShowWindow", {h, show});
        if (title) { u32 t = gstrdup(title); call_api("user32.dll", "SetWindowTextA", {h, t}); gfree(t); }
    };
    g_video.move_window = [](u32 h, const Rect& r) { call_api("user32.dll", "MoveWindow", {h, u32(r.x), u32(r.y), u32(r.w), u32(r.h), 1}); };
} } hook;
}  // namespace
