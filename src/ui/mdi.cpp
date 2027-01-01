// Multiple document interface: MDICLIENT, DefFrameProc and DefMDIChildProc.
#include "uiint.h"

namespace ui {

struct Mdi : Ctl { u32 active = 0, wmenu = 0, first = 0xff00, n = 0; bool maxed = false; };
static std::shared_ptr<Mdi> mdi(u32 h) { return ctl<Mdi>(h); }
static std::vector<u32> mdi_kids(u32 c) {
    std::vector<u32> v; if (Win* w = W(c)) for (u32 k : w->kids) if (Win* x = W(k); x && (x->exstyle & WS_EX_MDICHILD) && !x->destroying) v.push_back(k);
    return v;
}
static Rc max_rect(u32 c, Win* k) {
    Win* p = W(c); Rc a = nc_adjust(k->style, k->exstyle, false);
    return {-a.l, -a.t, p->cw() + a.r, p->ch() + a.b};
}
static void mdi_max(u32 c, u32 k) {
    auto m = mdi(c); Win* w = W(k); if (!m || !w) return;
    if (!(w->style & WS_MAXIMIZE)) w->normal = w->wr;
    w->style |= WS_MAXIMIZE; m->maxed = true;
    Rc r = max_rect(c, w);
    setpos(k, 0, r.l, r.t, r.w(), r.h(), SWP_FRAMECHANGED | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}
static void mdi_restore(u32 c, u32 k) {
    auto m = mdi(c); Win* w = W(k); if (!m || !w) return;
    m->maxed = false;
    if (!(w->style & WS_MAXIMIZE)) return;
    w->style &= ~WS_MAXIMIZE;
    setpos(k, 0, w->normal.l, w->normal.t, w->normal.w(), w->normal.h(), SWP_FRAMECHANGED | SWP_NOACTIVATE);
}
static void mdi_activate(u32 c, u32 k) {
    auto m = mdi(c); if (!m || m->active == k) return;
    u32 old = W(m->active) ? m->active : 0;
    if (old) {
        send(old, WM_NCACTIVATE, 0, 0); send(old, WM_MDIACTIVATE, old, k);
        if (Win* o = W(old); o && (o->style & WS_MAXIMIZE)) { o->style &= ~WS_MAXIMIZE; setpos(old, 0, o->normal.l, o->normal.t, o->normal.w(), o->normal.h(), SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED); }
    }
    m->active = k;
    if (!W(k)) return;
    if (m->maxed) mdi_max(c, k); else setpos(k, 0, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    send(k, WM_NCACTIVATE, 1, 0);
    send(k, WM_MDIACTIVATE, old, k);
    if (W(k) && (g_focus == c || is_child(c, g_focus) || g_active == toplevel(c)) && visible(k)) set_focus(k);
}
static u32 mdi_create(u32 c, u32 cs) {
    auto m = mdi(c); Win* p = W(c); if (!m || !p) return 0;
    CreateArgs a;
    a.gcls = r32(cs); a.gtitle = r32(cs + 4); a.title = S(a.gtitle); a.inst = r32(cs + 8);
    a.x = r32(cs + 12); a.y = r32(cs + 16); a.w = r32(cs + 20); a.h = r32(cs + 24);
    u32 st = r32(cs + 28);
    bool wantmax = (st & WS_MAXIMIZE) || m->maxed;
    if (!(p->style & 1)) st = (st & ~(WS_POPUP | WS_MAXIMIZE | WS_MINIMIZE)) | WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS | WS_OVERLAPPEDWINDOW;
    else st = (st & ~(WS_POPUP | WS_MAXIMIZE | WS_MINIMIZE)) | WS_CHILD;
    int off = 22 * (m->n % 8);
    if ((u32)a.x == CW_USEDEFAULT) a.x = a.y = off;
    if ((u32)a.w == CW_USEDEFAULT) { a.w = p->cw() * 3 / 4; a.h = p->ch() * 3 / 4; }
    a.style = st; a.exstyle = WS_EX_MDICHILD; a.parent = c; a.menu = m->first + m->n++; a.param = cs;
    u32 k = create_window(a);
    if (!k) return 0;
    if (wantmax) m->maxed = true;
    if (W(k)->vis() || wantmax) { send(k, WM_CHILDACTIVATE); if (W(k) && !m->active) mdi_activate(c, k); }
    return k;
}
static u32 mdi_proc(u32 h, u32 m, u32 wp, u32 lp) {
    Win* w = W(h); if (!w) return 0;
    auto s = mdi(h); if (!s) { s = std::make_shared<Mdi>(); w->ctl = s; }
    switch (m) {
    case WM_CREATE: { u32 cs = r32(lp); if (okp(cs)) { s->wmenu = r32(cs); s->first = r32(cs + 4); } return 0; }
    case WM_MDICREATE: return mdi_create(h, lp);
    case WM_MDIDESTROY:
        if (s->active == wp) { u32 n = 0; for (u32 k : mdi_kids(h)) if (k != wp && W(k)->vis()) { n = k; break; } mdi_activate(h, n); if (!n) s->maxed = false; }
        destroy_window(wp); return 0;
    case WM_MDIACTIVATE: mdi_activate(h, wp); return 0;
    case WM_MDIMAXIMIZE: mdi_max(h, wp); return 0;
    case WM_MDIRESTORE: mdi_restore(h, wp); return 0;
    case WM_MDIGETACTIVE: if (okp(lp)) w32(lp, s->maxed); return W(s->active) ? s->active : 0;
    case WM_MDINEXT: {
        auto v = mdi_kids(h); if (v.size() < 2) return 0;
        u32 cur_ = wp ? wp : s->active; auto it = std::find(v.begin(), v.end(), cur_);
        int i = it == v.end() ? 0 : it - v.begin(), n = v.size();
        u32 nx = v[(i + (lp ? n - 1 : 1)) % n];
        if (!lp) setpos(cur_, 1, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        mdi_activate(h, nx); return 0;
    }
    case WM_MDITILE: case WM_MDICASCADE: {
        auto v = mdi_kids(h); int n = v.size(); if (!n) return 1;
        if (s->maxed) mdi_restore(h, s->active);
        for (int i = 0; i < n; i++) {
            if (m == WM_MDICASCADE) setpos(v[n - 1 - i], 0, 22 * i, 22 * i, w->cw() * 3 / 4, w->ch() * 3 / 4, SWP_NOZORDER | SWP_NOACTIVATE);
            else if (wp & 1) setpos(v[i], 0, 0, w->ch() * i / n, w->cw(), w->ch() / n, SWP_NOZORDER | SWP_NOACTIVATE);
            else setpos(v[i], 0, w->cw() * i / n, 0, w->cw() / n, w->ch(), SWP_NOZORDER | SWP_NOACTIVATE);
        }
        return 1;
    }
    case WM_MDIICONARRANGE: return 0;
    case WM_MDISETMENU: {
        Win* f = W(w->parent); if (!f) return 0; u32 old = f->menu;
        if (lp) s->wmenu = lp;
        if (wp && wp != old) { f->menu = wp; setpos(f->hwnd, 0, 0, 0, 0, 0, SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED); }
        return old;
    }
    case WM_MDIREFRESHMENU: { Win* f = W(w->parent); return f ? f->menu : 0; }
    case WM_SETFOCUS: if (W(s->active)) set_focus(s->active); return 0;
    case WM_SIZE: if (s->maxed && W(s->active)) mdi_max(h, s->active); return 0;
    case WM_ERASEBKGND: if (g_ui) gdi_fill(wp, 0, 0, w->cw(), w->ch(), syscolor(COLOR_APPWORKSPACE)); return 1;
    }
    return defproc(h, m, wp, lp);
}

U(CreateMDIWindowA, 10) {
    GBuf cs({a[0], a[1], a[8], a[3], a[4], a[5], a[6], a[2], a[9]});
    return mdi_create(a[7], cs);
}
U(DefFrameProcA, 5) {
    u32 h = a[0], c = a[1], m = a[2], wp = a[3], lp = a[4];
    auto s = mdi(c);
    if (s) switch (m) {
        case WM_COMMAND: {
            u32 id = ulo16(wp);
            if (id >= s->first && id < s->first + s->n) { for (u32 k : mdi_kids(c)) if (W(k)->id == id) { mdi_activate(c, k); return 0; } }
            break;
        }
        case WM_SETFOCUS: set_focus(c); return 0;
        case WM_SIZE: setpos(c, 0, 0, 0, ulo16(lp), uhi16(lp), SWP_NOZORDER | SWP_NOACTIVATE); return 0;
        case WM_NCACTIVATE: if (W(s->active)) send(s->active, WM_NCACTIVATE, wp, lp); break;
    }
    return defproc(h, m, wp, lp);
}
U(DefMDIChildProcA, 4) {
    u32 h = a[0], m = a[1], wp = a[2], lp = a[3];
    Win* w = W(h); if (!w) return 0;
    u32 c = w->parent; auto s = mdi(c);
    if (s) switch (m) {
        case WM_SETFOCUS: if (s->active != h) mdi_activate(c, h); return 0;
        case WM_CHILDACTIVATE: mdi_activate(c, h); return 0;
        case WM_MOUSEACTIVATE: if (s->active != h) mdi_activate(c, h); break;
        case WM_CLOSE: send(c, WM_MDIDESTROY, h); return 0;
        case WM_GETMINMAXINFO: { Rc r = max_rect(c, w); w32(lp + 8, r.w()); w32(lp + 12, r.h()); w32(lp + 16, r.l); w32(lp + 20, r.t); return 0; }
        case WM_SYSCOMMAND:
            switch (wp & 0xfff0) {
            case SC_CLOSE: return send(h, WM_CLOSE);
            case SC_MAXIMIZE: return send(c, WM_MDIMAXIMIZE, h);
            case SC_RESTORE: return send(c, WM_MDIRESTORE, h);
            case SC_MINIMIZE: return 0;
            case SC_NEXTWINDOW: return send(c, WM_MDINEXT, h, 0);
            case SC_PREVWINDOW: return send(c, WM_MDINEXT, h, 1);
            }
            return send(toplevel(h), m, wp, lp);
    }
    return defproc(h, m, wp, lp);
}
void init_mdi() { reg_builtin("MDIClient", mdi_proc, K_INTERNAL, 0, 8)->brush = COLOR_APPWORKSPACE + 1; }

}  // namespace ui
