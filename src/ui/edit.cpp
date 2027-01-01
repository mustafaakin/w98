// EDIT control.
#include "uiint.h"

namespace ui {

struct Edit : Ctl {
    int anchor = 0, caret = 0, top = 0, xoff = 0, limit = 30000, lm = 2, rm = 2;
    char pw = 0; bool mod = false, drag = false, rich = false;
    std::string undo; bool canundo = false;
    u32 handle = 0;
    struct L { int a, n; };
    std::vector<L> lines; bool dirty = true;
    int s0() const { return std::min(anchor, caret); }
    int s1() const { return std::max(anchor, caret); }
};
static bool multi(Win* w) { return w->style & ES_MULTILINE; }
static std::string shown(Edit* e, const std::string& s) { return e->pw ? std::string(s.size(), e->pw) : s; }
static Gfx egfx(Win* w) { return Gfx(measure_dc(), w->font ? w->font : def_font()); }

static void layout(Win* w, Edit* e) {
    if (!e->dirty) return;
    e->dirty = false; e->lines.clear();
    auto& s = w->title; int n = s.size();
    if (!multi(w)) { e->lines.push_back({0, n}); return; }
    Gfx g = egfx(w); int width = w->cw() - e->lm - e->rm;
    bool wrap = !(w->style & (ES_AUTOHSCROLL | WS_HSCROLL)) && width > 8;
    int i = 0;
    for (;;) {
        int end = i; while (end < n && s[end] != '\n' && s[end] != '\r') end++;
        if (wrap) while (end - i > 1 && g.tw(s.substr(i, end - i)) > width) {
            int lo = i + 1, hi = end;
            while (lo < hi) { int mid = (lo + hi + 1) / 2; if (g.tw(s.substr(i, mid - i)) <= width) lo = mid; else hi = mid - 1; }
            int cut = lo;
            if (cut < end && s[cut] != ' ') { size_t sp = s.rfind(' ', cut); if (sp != s.npos && (int)sp > i) cut = sp + 1; }
            else if (cut < end) cut++;
            e->lines.push_back({i, cut - i}); i = cut;
        }
        e->lines.push_back({i, end - i});
        if (end >= n) break;
        i = end + 1; if (s[end] == '\r' && i < n && s[i] == '\n') i++;
    }
}
static int line_of(Win* w, Edit* e, int pos) {
    layout(w, e);
    for (int i = e->lines.size() - 1; i > 0; i--) if (pos >= e->lines[i].a) return i;
    return 0;
}
static int vis_lines(Win* w) { return std::max(1, (w->ch() - 2) / egfx(w).th()); }
static int x_of(Win* w, Edit* e, int li, int pos) {
    auto& l = e->lines[li]; Gfx g = egfx(w);
    int x = g.tw(shown(e, w->title.substr(l.a, std::clamp(pos - l.a, 0, l.n))));
    u32 al = w->style & 3;
    if (al) {
        int tw = g.tw(shown(e, w->title.substr(l.a, l.n))), avail = w->cw() - e->lm - e->rm;
        if (tw < avail) x += al == ES_CENTER ? (avail - tw) / 2 : avail - tw;
    }
    return x;
}
static int pos_at(Win* w, Edit* e, int li, int x) {
    layout(w, e); li = std::clamp(li, 0, (int)e->lines.size() - 1);
    auto& l = e->lines[li];
    int lo = 0, hi = l.n;
    while (lo < hi) { int mid = (lo + hi) / 2; int a = x_of(w, e, li, l.a + mid), b = x_of(w, e, li, l.a + mid + 1); if (x < (a + b) / 2) hi = mid; else lo = mid + 1; }
    return l.a + lo;
}
static void upd_sb(Win* w, Edit* e) {
    if (!multi(w) || !(w->style & WS_VSCROLL || w->sb[1].set)) return;
    layout(w, e);
    int n = e->lines.size(), v = vis_lines(w);
    if (n > v || (w->style & WS_VSCROLL)) set_scroll(w->hwnd, SB_VERT, 0, std::max(0, n - 1), v, e->top);
}
static void scroll_to(Win* w, Edit* e, int top) {
    layout(w, e);
    top = std::clamp(top, 0, std::max(0, (int)e->lines.size() - vis_lines(w)));
    if (top != e->top) { e->top = top; w->sb[1].pos = top; invalidate(w->hwnd); }
}
static void ensure_vis(Win* w, Edit* e) {
    int li = line_of(w, e, e->caret);
    if (multi(w)) { int v = vis_lines(w); if (li < e->top) scroll_to(w, e, li); else if (li >= e->top + v) scroll_to(w, e, li - v + 1); }
    int x = x_of(w, e, li, e->caret), avail = w->cw() - e->lm - e->rm;
    if (avail <= 0) return;
    if (x - e->xoff > avail) e->xoff = x - avail;
    else if (x < e->xoff) e->xoff = std::max(0, x - avail / 3);
    if (e->xoff > 0) { auto& l = e->lines[li]; int tw = x_of(w, e, li, l.a + l.n); if (!multi(w) && tw - e->xoff < avail) e->xoff = std::max(0, tw - avail); }
}
static void changed(Win* w, Edit* e, bool notify_) {
    e->dirty = true; e->mod = true; invalidate(w->hwnd);
    upd_sb(w, e);
    if (notify_) { u32 h = w->hwnd; notify_cmd(h, EN_UPDATE); notify_cmd(h, EN_CHANGE); }
}
static void replace(Win* w, Edit* e, std::string s, bool user) {
    auto& t = w->title;
    int a = e->s0(), b = e->s1();
    if (!multi(w)) { size_t k = s.find_first_of("\r\n"); if (k != s.npos) s.resize(k); }
    if (w->style & ES_UPPERCASE) for (auto& c : s) c = toupper((u8)c);
    if (w->style & ES_LOWERCASE) for (auto& c : s) c = tolower((u8)c);
    bool over = false;
    if (user) { int room = e->limit - ((int)t.size() - (b - a)); if ((int)s.size() > room) { s.resize(std::max(0, room)); over = true; } }
    if (a == b && s.empty()) { if (over) notify_cmd(w->hwnd, EN_MAXTEXT); return; }
    e->undo = t; e->canundo = true;
    t.replace(a, b - a, s);
    e->anchor = e->caret = a + s.size(); e->dirty = true;
    ensure_vis(w, e);
    u32 h = w->hwnd;
    changed(w, e, true);
    if (over) notify_cmd(h, EN_MAXTEXT);
}
static void move_to(Win* w, Edit* e, int p, bool ext) {
    e->caret = std::clamp(p, 0, (int)w->title.size());
    if (!ext) e->anchor = e->caret;
    ensure_vis(w, e); invalidate(w->hwnd);
}
static int step(const std::string& s, int p, int d) {
    if (d < 0) { if (p <= 0) return 0; p--; if (p > 0 && s[p] == '\n' && s[p - 1] == '\r') p--; return p; }
    if (p >= (int)s.size()) return s.size();
    if (s[p] == '\r' && p + 1 < (int)s.size() && s[p + 1] == '\n') p++;
    return p + 1;
}
static int word(const std::string& s, int p, int d) {
    int n = s.size();
    if (d < 0) { while (p > 0 && isspace((u8)s[p - 1])) p--; while (p > 0 && !isspace((u8)s[p - 1])) p--; }
    else { while (p < n && !isspace((u8)s[p])) p++; while (p < n && s[p] == ' ') p++; }
    return p;
}
static std::string rtf_strip(const std::string& s) {
    if (!s.starts_with("{\\rtf")) return s;
    std::string o; int depth = 0, skip = 0;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '{') { depth++; continue; }
        if (c == '}') { if (skip == depth) skip = 0; depth--; continue; }
        if (c == '\r' || c == '\n') continue;
        if (c != '\\') { if (!skip) o += c; continue; }
        if (++i >= s.size()) break;
        c = s[i];
        if (c == '*') { if (!skip) skip = depth; continue; }
        if (c == '\'') { if (!skip) o += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16); i += 2; continue; }
        if (!isalpha((u8)c)) { if (!skip) o += c; continue; }
        size_t st = i; while (i < s.size() && isalpha((u8)s[i])) i++;
        std::string k = s.substr(st, i - st);
        while (i < s.size() && (isdigit((u8)s[i]) || s[i] == '-')) i++;
        if (i >= s.size() || s[i] != ' ') i--;
        if (!skip && (k == "fonttbl" || k == "colortbl" || k == "stylesheet" || k == "info" || k == "pict")) skip = depth;
        else if (!skip && (k == "par" || k == "line")) o += "\r\n";
        else if (!skip && k == "tab") o += '\t';
    }
    return o;
}
static void edit_paint(u32 h, u32 wp) {
    Win* w = W(h); auto e = ctl<Edit>(h);
    Gfx g = begin_paint(h, wp); layout(w, e.get());
    bool ro = w->style & ES_READONLY, dis = !w->enabled(), foc = g_focus == h;
    Colors c = ctl_colors(h, g.dc, ro || dis ? WM_CTLCOLORSTATIC : WM_CTLCOLOREDIT);
    g.fill(w->client(), c.bg);
    u32 fg = dis ? syscolor(COLOR_GRAYTEXT) : c.fg;
    int lh = g.th(), y0 = multi(w) ? 1 : std::max(0, (w->ch() - lh) / 2);
    if (multi(w) || y0 > 2) y0 = multi(w) ? 1 : std::min(y0, 2);
    bool sel = (foc || (w->style & ES_NOHIDESEL)) && e->s0() != e->s1();
    for (int i = e->top; i < (int)e->lines.size(); i++) {
        int y = y0 + (i - e->top) * lh; if (y >= w->ch()) break;
        auto& l = e->lines[i]; std::string t = shown(e.get(), w->title.substr(l.a, l.n));
        for (auto& ch : t) if (ch == '\t') ch = ' ';
        int x = e->lm + x_of(w, e.get(), i, l.a) - e->xoff;
        int a = std::clamp(e->s0() - l.a, 0, l.n), b = std::clamp(e->s1() - l.a, 0, l.n);
        if (sel && b > a) {
            std::string p1 = t.substr(0, a), p2 = t.substr(a, b - a), p3 = t.substr(b);
            int x1 = x + g.tw(p1), x2 = x1 + g.tw(p2);
            g.text(x, y, p1, fg); g.fill(x1, y, x2, y + lh, syscolor(COLOR_HIGHLIGHT));
            g.text(x1, y, p2, syscolor(COLOR_HIGHLIGHTTEXT)); g.text(x2, y, p3, fg);
        } else g.text(x, y, t, fg);
        if (foc && e->s0() == e->s1() && line_of(w, e.get(), e->caret) == i) {
            int cx = e->lm + x_of(w, e.get(), i, e->caret) - e->xoff; g.fill(cx, y, cx + 1, y + lh, fg);
        }
    }
    end_paint(h, g);
}
static u32 edit_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0;
    auto sp = ctl<Edit>(h);
    if (!sp) { sp = std::make_shared<Edit>(); w->ctl = sp; sp->rich = w->cls->name.find("richedit") != std::string::npos; if (sp->rich) sp->limit = 1 << 24; }
    Edit* e = sp.get(); auto& t = w->title;
    bool ro = w->style & ES_READONLY;
    switch (m) {
    case WM_NCCREATE:
        defproc(h, m, wp, lp);
        if (w->style & ES_PASSWORD) e->pw = '*';
        if ((w->style & WS_BORDER) && !e->rich) { w->style &= ~WS_BORDER; w->exstyle |= WS_EX_CLIENTEDGE; }
        return 1;
    case WM_CREATE: e->dirty = true; upd_sb(w, e); return 0;
    case WM_NCDESTROY: if (e->handle) gfree(e->handle); e->handle = 0; return 0;
    case WM_SIZE: e->dirty = true; upd_sb(w, e); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: case WM_PRINTCLIENT: edit_paint(h, wp); return 0;
    case WM_SETFONT: w->font = wp; e->dirty = true; upd_sb(w, e); invalidate(h); return 0;
    case WM_GETFONT: return w->font;
    case WM_SETTEXT: {
        t = e->rich ? rtf_strip(S(lp)) : S(lp);
        if (!multi(w)) { size_t k = t.find_first_of("\r\n"); if (k != t.npos) t.resize(k); }
        e->anchor = e->caret = e->top = e->xoff = 0; e->canundo = false;
        changed(w, e, !multi(w)); e->mod = false; return 1;
    }
    case WM_ENABLE: invalidate(h); return 0;
    case WM_SETFOCUS: invalidate(h); notify_cmd(h, EN_SETFOCUS); return 0;
    case WM_KILLFOCUS: invalidate(h); notify_cmd(h, EN_KILLFOCUS); return 0;
    case WM_GETDLGCODE: {
        u32 r = DLGC_WANTCHARS | DLGC_HASSETSEL | DLGC_WANTARROWS;
        if (multi(w)) {
            r |= DLGC_WANTALLKEYS;
            if (okp(lp) && r32(lp + 4) == WM_KEYDOWN) {
                u32 k = r32(lp + 8);
                if (k == VK_TAB && !keydown(VK_CONTROL)) r &= ~DLGC_WANTALLKEYS;
                if (k == VK_RETURN && !(w->style & ES_WANTRETURN) && !e->rich) r &= ~DLGC_WANTALLKEYS;
                if (k == VK_ESCAPE) r &= ~DLGC_WANTALLKEYS;
            }
        }
        return r;
    }
    case EM_GETSEL: if (okp(wp)) w32(wp, e->s0()); if (okp(lp)) w32(lp, e->s1()); return mklong(e->s0(), e->s1());
    case EM_SETSEL: {
        int a = wp, b = lp, n = t.size();
        if (a == -1) { e->anchor = e->caret; invalidate(h); return 1; }
        if (b < 0 || b > n) b = n;
        a = std::clamp(a, 0, n);
        e->anchor = a; e->caret = b; invalidate(h); return 1;
    }
    case 0x437: if (e->rich && okp(lp)) return edit_proc(h, EM_SETSEL, r32(lp), r32(lp + 4)); break;  // EM_EXSETSEL
    case 0x434: if (e->rich && okp(lp)) { w32(lp, e->s0()); w32(lp + 4, e->s1()); return 0; } break;
    case 0x435: if (e->rich) { e->limit = lp; return 0; } break;
    case 0x449: if (e->rich && okp(lp)) {  // EM_STREAMIN
        u32 cookie = r32(lp), cb = r32(lp + 8); GBuf buf(4096), got(4); std::string s;
        for (;;) { got.set(0, 0); if (guest_call(cb, {cookie, buf, 4096, got}) || !got[0]) break; s.append(gstr(buf), std::min<u32>(got[0], 4096)); }
        s = rtf_strip(s);
        if (wp & 0x8000) replace(w, e, s, false); else { t = s; e->anchor = e->caret = e->top = 0; changed(w, e, false); }
        return s.size();
    } break;
    case 0x443: case 0x444: case 0x445: case 0x447: case 0x448: if (e->rich) return 1; break;
    case EM_GETRECT: putrc(lp, {e->lm, 1, w->cw() - e->rm, w->ch() - 1}); return 0;
    case EM_SETRECT: case EM_SETRECTNP: return 0;
    case EM_REPLACESEL: replace(w, e, S(lp), false); return 0;
    case EM_SCROLLCARET: ensure_vis(w, e); invalidate(h); return 1;
    case EM_LINESCROLL: scroll_to(w, e, e->top + (int)lp); return 1;
    case EM_SCROLL: { int o = e->top; edit_proc(h, WM_VSCROLL, wp, 0); return mklong(e->top - o, 1); }
    case EM_GETMODIFY: return e->mod;
    case EM_SETMODIFY: e->mod = wp != 0; return 0;
    case EM_GETLINECOUNT: layout(w, e); return e->lines.size();
    case EM_LINEINDEX: {
        layout(w, e); int i = (int)wp == -1 ? line_of(w, e, e->caret) : (int)wp;
        return i >= 0 && i < (int)e->lines.size() ? e->lines[i].a : -1;
    }
    case EM_LINELENGTH: {
        layout(w, e);
        if ((int)wp == -1) { auto& a = e->lines[line_of(w, e, e->s0())]; auto& b = e->lines[line_of(w, e, e->s1())]; return (e->s0() - a.a) + (b.a + b.n - e->s1()); }
        return e->lines[line_of(w, e, wp)].n;
    }
    case EM_LINEFROMCHAR: return line_of(w, e, (int)wp == -1 ? e->caret : (int)wp);
    case EM_GETLINE: {
        layout(w, e); if (wp >= e->lines.size() || !okp(lp)) return 0;
        int n = std::min<int>(r16(lp), e->lines[wp].n); memcpy(gptr(lp), t.data() + e->lines[wp].a, n); return n;
    }
    case EM_LIMITTEXT: e->limit = wp ? wp : 0x7ffffffe; return 0;
    case EM_GETLIMITTEXT: return e->limit;
    case EM_CANUNDO: return e->canundo;
    case EM_UNDO: case WM_UNDO:
        if (!e->canundo || ro) return 0;
        std::swap(t, e->undo); e->anchor = e->caret = t.size(); changed(w, e, true); return 1;
    case EM_EMPTYUNDOBUFFER: e->canundo = false; return 0;
    case EM_FMTLINES: return wp;
    case EM_SETTABSTOPS: return 1;
    case EM_SETPASSWORDCHAR: e->pw = wp; if (wp) w->style |= ES_PASSWORD; else w->style &= ~ES_PASSWORD; invalidate(h); return 1;
    case EM_GETPASSWORDCHAR: return (u8)e->pw;
    case EM_GETFIRSTVISIBLELINE: return multi(w) ? e->top : pos_at(w, e, 0, e->xoff);
    case EM_SETREADONLY: if (wp) w->style |= ES_READONLY; else w->style &= ~ES_READONLY; invalidate(h); return 1;
    case EM_SETMARGINS: if (wp & 1) e->lm = ulo16(lp) == 0xffff ? 2 : ulo16(lp); if (wp & 2) e->rm = uhi16(lp) == 0xffff ? 2 : uhi16(lp); e->dirty = true; return 0;
    case EM_GETMARGINS: return mklong(e->lm, e->rm);
    case EM_POSFROMCHAR: { int li = line_of(w, e, wp); return mklong(e->lm + x_of(w, e, li, wp) - e->xoff, 1 + (li - e->top) * egfx(w).th()); }
    case EM_CHARFROMPOS: { layout(w, e); int li = multi(w) ? std::clamp(e->top + hi16(lp) / egfx(w).th(), 0, (int)e->lines.size() - 1) : 0; return mklong(pos_at(w, e, li, lo16(lp) - e->lm + e->xoff), li); }
    case EM_GETHANDLE: if (e->handle) gfree(e->handle); e->handle = gstrdup(t); return e->handle;
    case EM_SETHANDLE: t = S(wp); e->handle = wp; e->anchor = e->caret = e->top = 0; changed(w, e, false); return 0;
    case EM_GETTHUMB: return e->top;
    case WM_COPY: if (!e->pw && e->s0() != e->s1()) clip_set(t.substr(e->s0(), e->s1() - e->s0())); return 0;
    case WM_CUT: if (!ro && !e->pw && e->s0() != e->s1()) { clip_set(t.substr(e->s0(), e->s1() - e->s0())); replace(w, e, "", true); } return 0;
    case WM_CLEAR: if (!ro) replace(w, e, "", true); return 0;
    case WM_PASTE: if (!ro) replace(w, e, clip_get(), true); return 0;
    case WM_LBUTTONDOWN: {
        if (g_focus != h) set_focus(h);
        if (!W(h)) return 0;
        layout(w, e);
        int li = multi(w) ? e->top + std::max(0, hi16(lp)) / egfx(w).th() : 0;
        move_to(w, e, pos_at(w, e, li, lo16(lp) - e->lm + e->xoff), wp & MK_SHIFT);
        e->drag = true; set_capture(h); return 0;
    }
    case WM_LBUTTONDBLCLK: {
        int a = e->caret, b = a;
        while (a > 0 && !isspace((u8)t[a - 1])) a--;
        while (b < (int)t.size() && !isspace((u8)t[b])) b++;
        e->anchor = a; e->caret = b; invalidate(h); return 0;
    }
    case WM_MOUSEMOVE:
        if (e->drag) { layout(w, e); int li = multi(w) ? e->top + (hi16(lp) < 0 ? -1 : hi16(lp) / egfx(w).th()) : 0; move_to(w, e, pos_at(w, e, li, lo16(lp) - e->lm + e->xoff), true); }
        return 0;
    case WM_LBUTTONUP: if (e->drag) { e->drag = false; release_capture(); } return 0;
    case WM_CAPTURECHANGED: e->drag = false; return 0;
    case WM_VSCROLL: {
        int v = vis_lines(w);
        switch (ulo16(wp)) {
        case SB_LINEUP: scroll_to(w, e, e->top - 1); break; case SB_LINEDOWN: scroll_to(w, e, e->top + 1); break;
        case SB_PAGEUP: scroll_to(w, e, e->top - v); break; case SB_PAGEDOWN: scroll_to(w, e, e->top + v); break;
        case SB_THUMBTRACK: case SB_THUMBPOSITION: scroll_to(w, e, uhi16(wp)); break;
        case SB_TOP: scroll_to(w, e, 0); break; case SB_BOTTOM: scroll_to(w, e, 1 << 30); break;
        }
        return 0;
    }
    case WM_MOUSEWHEEL: if (multi(w)) { scroll_to(w, e, e->top - hi16(wp) / 40); return 0; } break;
    case WM_KEYDOWN: {
        bool sh = keydown(VK_SHIFT), ct = keydown(VK_CONTROL);
        layout(w, e); int li = line_of(w, e, e->caret); auto l = e->lines[li];
        switch (wp) {
        case VK_LEFT: move_to(w, e, ct ? word(t, e->caret, -1) : (!sh && e->s0() != e->s1()) ? e->s0() : step(t, e->caret, -1), sh); break;
        case VK_RIGHT: move_to(w, e, ct ? word(t, e->caret, 1) : (!sh && e->s0() != e->s1()) ? e->s1() : step(t, e->caret, 1), sh); break;
        case VK_UP: case VK_DOWN: case VK_PRIOR: case VK_NEXT:
            if (multi(w)) { int d = wp == VK_UP ? -1 : wp == VK_DOWN ? 1 : wp == VK_PRIOR ? -vis_lines(w) : vis_lines(w); move_to(w, e, pos_at(w, e, li + d, x_of(w, e, li, e->caret)), sh); }
            else if (w->style & ES_COMBO) return send(w->parent, m, wp, lp);
            break;
        case VK_HOME: move_to(w, e, ct ? 0 : l.a, sh); break;
        case VK_END: move_to(w, e, ct ? t.size() : l.a + l.n, sh); break;
        case VK_DELETE:
            if (ro) break;
            if (sh && e->s0() != e->s1()) { edit_proc(h, WM_CUT, 0, 0); break; }
            if (e->s0() == e->s1()) e->caret = step(t, e->caret, 1);
            replace(w, e, "", true); break;
        case VK_INSERT: if (ct) edit_proc(h, WM_COPY, 0, 0); else if (sh) edit_proc(h, WM_PASTE, 0, 0); break;
        case VK_F4: case VK_RETURN: case VK_ESCAPE: if (w->style & ES_COMBO) return send(w->parent, m, wp, lp); break;
        }
        return 0;
    }
    case WM_SYSKEYDOWN: if ((w->style & ES_COMBO) && (wp == VK_DOWN || wp == VK_UP)) return send(w->parent, m, wp, lp); break;
    case WM_CHAR:
        switch (wp) {
        case 3: edit_proc(h, WM_COPY, 0, 0); return 0;
        case 22: edit_proc(h, WM_PASTE, 0, 0); return 0;
        case 24: edit_proc(h, WM_CUT, 0, 0); return 0;
        case 26: edit_proc(h, WM_UNDO, 0, 0); return 0;
        case 1: e->anchor = 0; e->caret = t.size(); invalidate(h); return 0;
        case 8: if (!ro) { if (e->s0() == e->s1()) e->anchor = step(t, e->caret, -1); replace(w, e, "", true); } return 0;
        case 13: if (!ro && multi(w)) replace(w, e, "\r\n", true); return 0;
        case 9: if (!ro && multi(w)) replace(w, e, "\t", true); return 0;
        }
        if (wp >= 32 && wp < 256 && !ro) {
            if ((w->style & ES_NUMBER) && !isdigit(wp)) return 0;
            replace(w, e, std::string(1, (char)wp), true);
        }
        return 0;
    }
    return defproc(h, m, wp, lp);
}

void init_edit() {
    reg_builtin("Edit", edit_proc, K_EDIT, CS_DBLCLKS | CS_PARENTDC, 4, IDC_IBEAM);
    reg_builtin("RICHEDIT", edit_proc, K_EDIT, CS_DBLCLKS, 4, IDC_IBEAM);
    reg_builtin("RichEdit20A", edit_proc, K_EDIT, CS_DBLCLKS, 4, IDC_IBEAM);
    reg_builtin("RichEdit20W", edit_proc, K_EDIT, CS_DBLCLKS, 4, IDC_IBEAM);
}

}  // namespace ui
