// Internal interfaces of the user32 / comctl32 implementation.
#pragma once
#include "ui.h"
#include "games.h"
#include "consts.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>

// Exports are registered from init_user, so legacy mode keeps the original API set
// and anything another module already provides is left alone.
#define UAPI_(dll, n, c) \
    static u32 api_##n(const Args& a); \
    static struct Reg_##n { Reg_##n() { ui::fallback(dll, #n, c, api_##n); } } reg_##n; \
    static u32 api_##n([[maybe_unused]] const Args& a)
#define U(n, c) UAPI_("user32.dll", n, c)
#define CC(n, c) UAPI_("comctl32.dll", n, c)
#define ALIAS(dll, n, c, target) \
    static struct Reg_##n { Reg_##n() { ui::fallback(dll, #n, c, api_##target); } } reg_##n;

extern int g_bpp;
extern u64 g_frames;

namespace ui {

void fallback(const char* dll, const char* name, int n, ApiFn fn);

struct Rc {
    int l = 0, t = 0, r = 0, b = 0;
    int w() const { return r - l; }
    int h() const { return b - t; }
    bool empty() const { return r <= l || b <= t; }
    bool in(int x, int y) const { return x >= l && x < r && y >= t && y < b; }
    Rc off(int dx, int dy) const { return {l + dx, t + dy, r + dx, b + dy}; }
    Rc inf(int dx, int dy) const { return {l - dx, t - dy, r + dx, b + dy}; }
    bool operator==(const Rc& o) const { return l == o.l && t == o.t && r == o.r && b == o.b; }
    bool operator!=(const Rc& o) const { return !(*this == o); }
};
inline Rc xywh(int x, int y, int w, int h) { return {x, y, x + w, y + h}; }
inline Rc isect(const Rc& a, const Rc& b) {
    Rc r{std::max(a.l, b.l), std::max(a.t, b.t), std::min(a.r, b.r), std::min(a.b, b.b)};
    return r.empty() ? Rc{} : r;
}
inline Rc unite(const Rc& a, const Rc& b) {
    if (a.empty()) return b.empty() ? Rc{} : b;
    if (b.empty()) return a;
    return {std::min(a.l, b.l), std::min(a.t, b.t), std::max(a.r, b.r), std::max(a.b, b.b)};
}
inline Rc getrc(u32 p) { return p < 0x10000 ? Rc{} : Rc{(s32)r32(p), (s32)r32(p + 4), (s32)r32(p + 8), (s32)r32(p + 12)}; }
inline void putrc(u32 p, const Rc& r) { if (p < 0x10000) return; w32(p, r.l); w32(p + 4, r.t); w32(p + 8, r.r); w32(p + 12, r.b); }
inline u32 mklong(int lo, int hi) { return (lo & 0xffff) | ((u32)(hi & 0xffff) << 16); }
inline int lo16(u32 v) { return (s16)(v & 0xffff); }
inline int hi16(u32 v) { return (s16)(v >> 16); }
inline int ulo16(u32 v) { return v & 0xffff; }
inline int uhi16(u32 v) { return v >> 16; }
inline bool okp(u32 p) { return p >= 0x10000 && p < 0x80000000; }
inline std::string S(u32 p) { return okp(p) ? std::string(gstr(p)) : std::string(); }
inline std::string SN(u32 p, int n) { if (!okp(p)) return ""; return n < 0 ? std::string(gstr(p)) : std::string(gstr(p), strnlen(gstr(p), n)); }
inline u32 putstr(u32 dst, const std::string& s, int cap) {
    if (!okp(dst) || cap <= 0) return 0;
    gstrcpy(dst, s, cap); return std::min<u32>(s.size(), cap - 1);
}
inline int muldiv(int a, int b, int c) { return c ? (int)llround((double)a * b / c) : -1; }

// Temporary guest memory.
struct GBuf {
    u32 p;
    explicit GBuf(u32 n) : p(galloc(n)) {}
    GBuf(std::initializer_list<u32> v) : p(galloc(4 * v.size() + 64)) { memcpy(gptr(p), v.begin(), 4 * v.size()); }
    ~GBuf() { gfree(p); }
    GBuf(const GBuf&) = delete;
    operator u32() const { return p; }
    u32 operator[](int i) const { return r32(p + 4 * i); }
    void set(int i, u32 v) { w32(p + 4 * i, v); }
};
struct GStr {
    u32 p;
    explicit GStr(const std::string& s) : p(gstrdup(s)) {}
    ~GStr() { gfree(p); }
    GStr(const GStr&) = delete;
    operator u32() const { return p; }
};

// Call another module's export. Returns def when it does not exist.
u32 callapi(const char* dll, const char* name, std::initializer_list<u32> args, u32 def = 0);
bool hasapi(const char* dll, const char* name);
inline u32 G(const char* n, std::initializer_list<u32> a, u32 def = 0) { return callapi("gdi32.dll", n, a, def); }
inline bool hasG(const char* n) { return hasapi("gdi32.dll", n); }

char to_ansi(u16 c);
std::string wstr(u32 p, int n = -1);  // UTF-16 in guest memory -> ANSI
u32 putwstr(u32 dst, const std::string& s, int cap);

// ---------- classes and windows ----------
typedef u32 (*Proc)(u32 h, u32 m, u32 wp, u32 lp);
enum Kind { K_USER, K_DLG, K_BUTTON, K_STATIC, K_EDIT, K_LIST, K_COMBO, K_SCROLL, K_COMBOLBOX, K_COMMON, K_MENU, K_INTERNAL };

struct WClass {
    std::string name, orig;
    u32 style = 0, proc = 0, clsextra = 0, wndextra = 0, inst = 0, icon = 0, cursor = 0, brush = 0, menu = 0, iconsm = 0, atom = 0;
    std::string menuname;
    std::vector<u8> extra;
    Kind kind = K_USER;
    bool builtin = false;
};
struct Scroll { int lo = 0, hi = 100, page = 0, pos = 0, track = 0; u32 flags = 0; bool set = false; };
struct Ctl { virtual ~Ctl() {} };
struct Dlg;

struct Win {
    u32 hwnd = 0, proc = 0, style = 0, exstyle = 0, parent = 0, owner = 0, inst = 0, id = 0, user = 0, menu = 0, sysmenu = 0;
    u32 icon = 0, iconsm = 0, helpid = 0, rgn = 0, font = 0;
    Rc wr, cr;  // relative to the parent's client origin
    Rc normal;
    bool dead = false, destroying = false, paint = false, erase = false, ncpaint = false, needsize = false, flat = false;
    bool internal = false, painting = false, backdrop = false, queued = false;
    Rc upd;
    WClass* cls = nullptr;
    Kind kind = K_USER;
    std::string title;
    Thread* thr = nullptr;
    std::vector<u8> extra;
    std::vector<u32> kids;  // top of z-order first
    std::map<std::string, u32> props;
    Scroll sb[3];
    std::shared_ptr<Ctl> ctl;
    std::shared_ptr<Dlg> dlg;
    bool vis() const { return style & WS_VISIBLE; }
    bool child() const { return parent != 0; }
    bool enabled() const { return !(style & WS_DISABLED); }
    int cw() const { return std::max(0, cr.w()); }
    int ch() const { return std::max(0, cr.h()); }
    Rc client() const { return {0, 0, cw(), ch()}; }
    u32 xget(int o) const { u32 v = 0; if (o >= 0 && o + 4 <= (int)extra.size()) memcpy(&v, &extra[o], 4); return v; }
    void xset(int o, u32 v) { if (o >= 0 && o + 4 <= (int)extra.size()) memcpy(&extra[o], &v, 4); }
};

constexpr u32 DESKTOP = 0x10000;
extern std::map<u32, Win> wins;
extern std::vector<u32> tops;  // top of z-order first
extern u32 g_main, g_focus, g_active, g_capture;
extern bool g_ui;      // a GDI desktop is being shown
extern bool g_excl;    // DirectDraw/Glide owns the screen
extern bool g_legacy;

Win* W(u32 h);
template <class T> std::shared_ptr<T> ctl(u32 h) { Win* w = W(h); return w ? std::dynamic_pointer_cast<T>(w->ctl) : nullptr; }
WClass* reg_builtin(const char* name, Proc fn, Kind k, u32 style = 0, u32 extra = 0, u32 cursor = IDC_ARROW);
WClass* find_class(const std::string& n);
WClass* find_class(u32 p);
u32 native_thunk(const char* name, Proc fn);
void ensure_init();
// Drop state left behind by a launcher when the next executable is chained in.
void sync_process();
void reset_msg();
void reset_images();
void reset_menus();
void reset_display();

struct CreateArgs {
    u32 exstyle = 0; std::string cls, title; u32 style = 0; int x = 0, y = 0, w = 0, h = 0;
    u32 parent = 0, menu = 0, inst = 0, param = 0, gcls = 0, gtitle = 0; bool internal = false;
};
u32 create_window(CreateArgs& c);
bool destroy_window(u32 h);
u32 defproc(u32 h, u32 m, u32 wp, u32 lp);
u32 callproc(u32 proc, u32 h, u32 m, u32 wp, u32 lp);
bool setpos(u32 h, u32 after, int x, int y, int cx, int cy, u32 flags);
bool show(u32 h, int cmd);
bool enable(u32 h, bool on);
u32 set_focus(u32 h);
u32 set_active(u32 h);
u32 set_capture(u32 h);
void release_capture();
u32 toplevel(u32 h);
bool is_child(u32 parent, u32 h);
bool visible(u32 h);
bool enabled_tree(u32 h);
void client_org(u32 h, int& x, int& y);
Rc screen_rect(u32 h);
Rc screen_client(u32 h);
u32 window_at(int x, int y, bool forinput = false);
u32 child_at(u32 h, int x, int y, u32 flags);
Rc nc_adjust(u32 style, u32 ex, bool menu);  // returns insets as positive l,t,r,b
void recalc(u32 h);
void invalidate(u32 h, const Rc* r = nullptr, bool erase = true);
void invalidate_all();
void update_now(u32 h);
void expose(const Rc& r);
std::string get_text(u32 h);
void set_text(u32 h, const std::string& s);
std::vector<u32> descendants(u32 h);
void want_ui(const char* why);
void check_ui(u32 h);
void ui_present();
void fit_desktop(int w, int h);
bool flat_mode();
void dump_windows();
u32 next_paint(Thread* t, u32 filter);
void paint_window(u32 h, u32 wp, u32 lp);
void desk_touch();
bool draw_backdrop();
void restore_backdrop();
void ui_after_close();

// ---------- messages ----------
u32 send(u32 h, u32 m, u32 wp = 0, u32 lp = 0);
void post(u32 h, u32 m, u32 wp = 0, u32 lp = 0);
u32 notify_cmd(u32 h, u32 code);
u32 notify(u32 h, int code, u32 extra_size = 0, std::function<void(u32)> fill = nullptr, std::function<void(u32)> after = nullptr, u32 to = 0);
bool get_msg(Msg& m, u32 hwnd = 0, u32 lo = 0, u32 hi = 0);
bool peek_msg(Msg& m, u32 hwnd, u32 lo, u32 hi, bool remove);
void wait_msg(u32 timeout = 0xffffffff);
u32 dispatch(const Msg& m);
void translate(const Msg& m);
void put_msg(u32 p, const Msg& m);
Msg get_msg_at(u32 p);
u32 set_timer(u32 h, u32 id, u32 ms, u32 proc = 0, bool sys = false);
bool kill_timer(u32 h, u32 id, bool sys = false);
void drop_window_msgs(u32 h);
bool has_hook(int type);
u32 hook(int type, int code, u32 wp, u32 lp);
bool msg_filter(Msg& m, int code);
u32 reg_message(const std::string& n);
void input_event(const HostEvent& e);
void init_msg();
extern u8 g_toggle[256];
inline bool keydown(int vk) { return g_keys[vk & 255] & 0x80; }
u32 mouse_keys();
inline bool is_key_msg(u32 m) { return m >= WM_KEYDOWN && m <= WM_SYSDEADCHAR; }
int vk_to_char(int vk, bool shift, bool ctrl, bool caps);
int vk_to_scan(int vk);
int scan_to_vk(int sc, bool ext);
int char_to_vk(int c);
extern u32 g_cursor;
void set_cursor(u32 c);

// ---------- drawing ----------
u32 syscolor(int i);
u32 sysbrush(int i);
u32 brush_color(u32 br, u32 def);
u32 def_font();
u32 bold_font();
u32 make_font(int px, bool bold, const std::string& face);
struct Colors { u32 fg, bg, brush; };
Colors ctl_colors(u32 h, u32 dc, u32 msg);

struct Gfx {
    u32 dc = 0, font = 0; bool own = false; int w = 0, h = 0;
    Gfx() {}
    Gfx(u32 d, u32 f = 0) : dc(d), font(f) {}
    void fill(int l, int t, int r, int b, u32 c) const { if (r > l && b > t) gdi_fill(dc, l, t, r, b, c); }
    void fill(const Rc& r, u32 c) const { fill(r.l, r.t, r.r, r.b, c); }
    void frame(const Rc& r, u32 c) const;
    void bevel(const Rc& r, u32 tl, u32 br) const;
    void edge(const Rc& r, u32 type, u32 flags = BF_RECT) const;
    void focus(const Rc& r) const;
    void text(int x, int y, const std::string& s, u32 c) const { if (!s.empty()) gdi_text(dc, x, y, s, c, font ? font : def_font()); }
    int tw(const std::string& s) const;
    int th() const;
    int draw(const std::string& s, Rc r, u32 fmt, u32 c) const;  // DrawText subset
    void arrow(int cx, int cy, int dir, u32 c, int n = 4) const;  // 0 up 1 down 2 left 3 right
    void button(const Rc& r, bool pressed, bool def = false) const;
    void check(int x, int y, int state, bool radio, bool dis, bool pressed) const;
    void line(int x0, int y0, int x1, int y1, u32 c) const;
};
Gfx begin_paint(u32 h, u32 wp = 0);
void end_paint(u32 h, Gfx& g);
u32 win_dc(u32 h);
u32 measure_dc();
void win_dc_release(u32 dc);
void nc_paint(u32 h);
int nc_hit(u32 h, int x, int y);
void nc_click(u32 h, int hit, int x, int y);
void draw_scroll(const Gfx& g, const Rc& r, const Scroll& s, bool vert, bool dis);
void track_scroll(u32 h, int bar, const Rc& scr, bool vert, int x, int y);
Scroll* scroll_of(u32 h, int bar);
void set_scroll(u32 h, int bar, int lo, int hi, int page, int pos);
int draw_text_calc(const Gfx& g, const std::string& s, Rc& r, u32 fmt, u32 c);
std::string strip_amp(const std::string& s, int* idx = nullptr);
char mnemonic(const std::string& s);
void draw_item(u32 h, u32 type, u32 item, u32 action, u32 state, u32 dc, const Rc& r, u32 data, u32 to = 0);
void fill_brush(u32 dc, const Rc& r, u32 br, u32 def);
void blit(u32 dc, int x, int y, int w, int h, u32 bmp, int sx, int sy, int sw = -1, int sh = -1);
void draw_frame_control(const Gfx& g, Rc r, u32 type, u32 state);
void draw_caption(const Gfx& g, Rc r, const std::string& t, bool active, u32 icon, u32 flags);

// ---------- images ----------
struct Img { int w = 0, h = 0; std::vector<u32> px; };  // 0xAARRGGBB
struct Icon { Img img; int hx = 0, hy = 0; bool cursor = false, shared = false; };
Icon* icon_get(u32 h);
u32 icon_new(const Img& i, bool cursor = false, int hx = 0, int hy = 0);
u32 load_icon(u32 inst, u32 name, bool cursor, int cx = 0, int cy = 0);
u32 load_bitmap(u32 inst, u32 name, u32 flags = 0);
void draw_icon(u32 dc, int x, int y, u32 icon, int cx = 0, int cy = 0);
void draw_img(u32 dc, int x, int y, const Img& i, int cx = 0, int cy = 0);
bool decode_dib(const u8* d, u32 n, Img& out, const u8* bits = nullptr, int forceh = 0);
bool read_bitmap(u32 bmp, Img& out);
u32 make_bitmap(const Img& i);
u32 make_mask(const Img& i);
u32 sys_cursor(u32 id);

// ---------- dialogs ----------
struct Dlg {
    u32 proc = 0, font = 0, defid = IDOK, result = 0, saved = 0, owner = 0;
    int bx = 8, by = 16;
    bool modal = false, ended = false, ownfont = false;
    std::string title;
};
extern std::shared_ptr<Dlg> pending_dlg;
u32 dlg_proc(u32 h, u32 m, u32 wp, u32 lp);
u32 dlg_item(u32 h, u32 id);
u32 create_dialog(u32 inst, u32 tmpl, u32 owner, u32 proc, u32 param, bool modal);
u32 run_dialog(u32 inst, u32 tmpl, u32 owner, u32 proc, u32 param);
bool is_dialog_msg(u32 h, Msg& m);
u32 next_tab(u32 dlg, u32 from, bool prev);
u32 next_group(u32 dlg, u32 from, bool prev);
void end_dialog(u32 h, u32 r);
std::string auto_accept();
bool auto_click(u32 top);

// ---------- menus ----------
u32 load_menu(u32 inst, u32 name);
bool is_menu(u32 m);
void destroy_menu(u32 m);
int menubar_height(u32 m, int width);
void draw_menubar(const Gfx& g, u32 h, const Rc& r);
void track_menubar(u32 h, int x, int y);
void menu_key(u32 h, int ch);
bool menu_overlay();  // repaints the menu bar shown over a fullscreen game; false when none is open
u32 track_popup(u32 m, u32 flags, int x, int y, u32 owner);

// ---------- controls ----------
void init_controls();
void init_edit();
void init_list();
void init_comctl();
void init_menu();
void init_mdi();
std::string clip_get();
void clip_set(const std::string& s);
std::string load_string(u32 inst, u32 id);
int sysmetric(int i);
void iml_draw(u32 iml, int i, u32 dc, int x, int y);
bool iml_size(u32 iml, int& w, int& h);
u32 iml_create(int cx, int cy, u32 flags);
int iml_add(u32 iml, u32 bmp, u32 mask, u32 key);

}  // namespace ui
