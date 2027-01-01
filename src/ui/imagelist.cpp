// comctl32 image lists.
#include "uiint.h"

namespace ui {

struct Iml { int cx = 16, cy = 16; u32 flags = 0, bk = CLR_NONE; std::vector<Img> im; int ovl[16] = {}; u32 cache = 0, mcache = 0; };
static std::map<u32, Iml> imls;
static u32 inext = 0x70000;
static Iml* I(u32 h) { auto i = imls.find(h); return i == imls.end() ? nullptr : &i->second; }
static void drop(Iml* l) { if (l->cache) G("DeleteObject", {l->cache}); if (l->mcache) G("DeleteObject", {l->mcache}); l->cache = l->mcache = 0; }
static u32 cref(u32 c) { return 0xff000000 | (c & 255) << 16 | (c & 0xff00) | ((c >> 16) & 255); }
static Img blank(int w, int h) { Img i; i.w = w; i.h = h; i.px.assign(w * h, 0); return i; }
static Img crop(const Img& s, int x, int y, int w, int h) {
    Img o = blank(w, h);
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) if (x + i < s.w && y + j < s.h) o.px[j * w + i] = s.px[(y + j) * s.w + x + i];
    return o;
}
static Img fit(const Img& s, int w, int h) {
    if (s.w == w && s.h == h) return s;
    Img o = blank(w, h); if (!s.w || !s.h) return o;
    for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) o.px[j * w + i] = s.px[(j * s.h / h) * s.w + i * s.w / w];
    return o;
}
u32 iml_create(int cx, int cy, u32 flags) {
    if (cx <= 0 || cy <= 0 || cx > 2048 || cy > 2048) return 0;
    Iml& l = imls[inext += 4]; l.cx = cx; l.cy = cy; l.flags = flags; return inext;
}
static bool load(Iml* l, u32 bmp, u32 mask, u32 key, Img& out) {
    if (!read_bitmap(bmp, out)) return false;
    if (!(l->flags & ILC_MASK)) return true;
    Img m;
    if (key != 0xffffffff) { u32 k = cref(key) & 0xffffff; for (u32& p : out.px) if ((p & 0xffffff) == k) p = 0; }
    else if (mask && read_bitmap(mask, m)) for (int y = 0; y < std::min(m.h, out.h); y++) for (int x = 0; x < std::min(m.w, out.w); x++) if (m.px[y * m.w + x] & 0xffffff) out.px[y * out.w + x] = 0;
    return true;
}
int iml_add(u32 h, u32 bmp, u32 mask, u32 key) {
    Iml* l = I(h); Img s; if (!l || !load(l, bmp, mask, key, s)) return -1;
    int first = l->im.size(), n = std::max(1, s.w / l->cx);
    for (int i = 0; i < n; i++) l->im.push_back(crop(s, i * l->cx, 0, l->cx, l->cy));
    drop(l); return first;
}
bool iml_size(u32 h, int& w, int& hh) { Iml* l = I(h); if (!l) return false; w = l->cx; hh = l->cy; return true; }
static bool draw(u32 h, int i, u32 dc, int x, int y, int cx, int cy, u32 bk, u32 fg, u32 st) {
    Iml* l = I(h); if (!l || i < 0 || i >= (int)l->im.size()) return false;
    if (cx <= 0) cx = l->cx; if (cy <= 0) cy = l->cy;
    Img im = (cx < l->cx || cy < l->cy) ? crop(l->im[i], 0, 0, std::min(cx, l->cx), std::min(cy, l->cy)) : l->im[i];
    if (bk == CLR_DEFAULT) bk = l->bk;
    if (bk != CLR_NONE && !(st & ILD_TRANSPARENT)) gdi_fill(dc, x, y, x + cx, y + cy, bk);
    if (st & ILD_MASK) for (u32& p : im.px) p = (p >> 24) ? 0xff000000 : 0xffffffff;
    else if (st & ILD_IMAGE) for (u32& p : im.px) p |= 0xff000000;
    else if (st & (ILD_BLEND25 | ILD_BLEND50)) {
        u32 c = cref(fg == CLR_DEFAULT || fg == CLR_NONE ? syscolor(COLOR_HIGHLIGHT) : fg); int k = (st & ILD_BLEND50) ? 2 : 1;
        for (u32& p : im.px) if (p >> 24) { u32 o = p & 0xff000000; for (int s = 0; s < 24; s += 8) o |= ((((p >> s) & 255) * (4 - k) + ((c >> s) & 255) * k) / 4) << s; p = o; }
    }
    draw_img(dc, x, y, im);
    int o = (st & ILD_OVERLAYMASK) >> 8;
    if (o && l->ovl[o] > 0 && l->ovl[o] <= (int)l->im.size()) draw_img(dc, x, y, l->im[l->ovl[o] - 1]);
    return true;
}
void iml_draw(u32 h, int i, u32 dc, int x, int y) { draw(h, i, dc, x, y, 0, 0, CLR_NONE, CLR_DEFAULT, ILD_TRANSPARENT); }

CC(ImageList_Create, 5) { return iml_create(a.i(0), a.i(1), a[2]); }
CC(ImageList_Destroy, 1) { Iml* l = I(a[0]); if (!l) return 0; drop(l); imls.erase(a[0]); return 1; }
CC(ImageList_Add, 3) { return iml_add(a[0], a[1], a[2], 0xffffffff); }
CC(ImageList_AddMasked, 3) { return iml_add(a[0], a[1], 0, a[2] & 0xffffff); }
CC(ImageList_Replace, 4) {
    Iml* l = I(a[0]); Img s; if (!l || a[1] >= l->im.size() || !load(l, a[2], a[3], 0xffffffff, s)) return 0;
    l->im[a[1]] = crop(s, 0, 0, l->cx, l->cy); drop(l); return 1;
}
static u32 rep_icon(u32 h, int i, u32 ic) {
    Iml* l = I(h); Icon* c = icon_get(ic); if (!l || !c) return -1;
    Img im = fit(c->img, l->cx, l->cy); drop(l);
    if (i == -1) { l->im.push_back(im); return l->im.size() - 1; }
    if (i < 0 || i >= (int)l->im.size()) return -1;
    l->im[i] = im; return i;
}
CC(ImageList_ReplaceIcon, 3) { return rep_icon(a[0], a.i(1), a[2]); }
CC(ImageList_AddIcon, 2) { return rep_icon(a[0], -1, a[1]); }
CC(ImageList_Remove, 2) {
    Iml* l = I(a[0]); if (!l) return 0; drop(l);
    if (a.i(1) == -1) { l->im.clear(); return 1; }
    if (a[1] >= l->im.size()) return 0; l->im.erase(l->im.begin() + a[1]); return 1;
}
CC(ImageList_GetImageCount, 1) { Iml* l = I(a[0]); return l ? l->im.size() : 0; }
CC(ImageList_SetImageCount, 2) { Iml* l = I(a[0]); if (!l || a[1] > 10000) return 0; l->im.resize(a[1], blank(l->cx, l->cy)); drop(l); return 1; }
CC(ImageList_GetIconSize, 3) { Iml* l = I(a[0]); if (!l) return 0; if (a[1]) w32(a[1], l->cx); if (a[2]) w32(a[2], l->cy); return 1; }
CC(ImageList_SetIconSize, 3) { Iml* l = I(a[0]); if (!l || a.i(1) <= 0 || a.i(2) <= 0) return 0; drop(l); l->cx = a[1]; l->cy = a[2]; l->im.clear(); return 1; }
CC(ImageList_GetBkColor, 1) { Iml* l = I(a[0]); return l ? l->bk : CLR_NONE; }
CC(ImageList_SetBkColor, 2) { Iml* l = I(a[0]); if (!l) return CLR_NONE; u32 o = l->bk; l->bk = a[1]; return o; }
CC(ImageList_GetFlags, 1) { Iml* l = I(a[0]); return l ? l->flags : 0; }
CC(ImageList_SetFlags, 2) { Iml* l = I(a[0]); if (l) l->flags = a[1]; return l != nullptr; }
CC(ImageList_SetOverlayImage, 3) { Iml* l = I(a[0]); if (!l || a[2] < 1 || a[2] > 15) return 0; l->ovl[a[2]] = a[1] + 1; return 1; }
CC(ImageList_Draw, 6) { return draw(a[0], a.i(1), a[2], a.i(3), a.i(4), 0, 0, CLR_DEFAULT, CLR_DEFAULT, a[5]); }
CC(ImageList_DrawEx, 10) { return draw(a[0], a.i(1), a[2], a.i(3), a.i(4), a.i(5), a.i(6), a[7], a[8], a[9]); }
CC(ImageList_DrawIndirect, 1) { u32 p = a[0]; return draw(r32(p + 4), r32(p + 8), r32(p + 12), r32(p + 16), r32(p + 20), r32(p + 24), r32(p + 28), r32(p + 40), r32(p + 44), r32(p + 48)); }
CC(ImageList_GetIcon, 3) { Iml* l = I(a[0]); return l && a[1] < l->im.size() ? icon_new(l->im[a[1]]) : 0; }
static Img strip(Iml* l) {
    Img s = blank(l->cx * std::max<int>(1, l->im.size()), l->cy);
    for (size_t k = 0; k < l->im.size(); k++) for (int y = 0; y < l->cy; y++) memcpy(&s.px[y * s.w + k * l->cx], &l->im[k].px[y * l->cx], 4 * l->cx);
    return s;
}
CC(ImageList_GetImageInfo, 3) {
    Iml* l = I(a[0]); if (!l || a[1] >= l->im.size()) return 0;
    if (!l->cache) { Img s = strip(l); l->cache = make_bitmap(s); if (l->flags & ILC_MASK) l->mcache = make_mask(s); }
    u32 p = a[2]; w32(p, l->cache); w32(p + 4, l->mcache); w32(p + 8, 0); w32(p + 12, 0); putrc(p + 16, xywh(a[1] * l->cx, 0, l->cx, l->cy)); return 1;
}
CC(ImageList_GetImageRect, 3) { Iml* l = I(a[0]); if (!l || a[1] >= l->im.size()) return 0; putrc(a[2], xywh(a[1] * l->cx, 0, l->cx, l->cy)); return 1; }
CC(ImageList_LoadImageA, 7) {
    u32 b = load_bitmap(a[0], a[1], a[6]); int w, h;
    if (!b || !gdi_bitmap_size(b, w, h)) return 0;
    u32 key = a[3];
    if (key == CLR_DEFAULT) { Img s; if (read_bitmap(b, s)) key = cref(s.px[0]) & 0xffffff; }
    u32 l = iml_create(a[2] ? a[2] : h, h, ILC_COLOR24 | (key != CLR_NONE ? ILC_MASK : 0));
    iml_add(l, b, 0, key == CLR_NONE ? 0xffffffff : key & 0xffffff);
    G("DeleteObject", {b}); return l;
}
ALIAS("comctl32.dll", ImageList_LoadImage, 7, ImageList_LoadImageA)
CC(ImageList_Duplicate, 1) { Iml* l = I(a[0]); if (!l) return 0; Iml c = *l; c.cache = c.mcache = 0; imls[inext += 4] = c; return inext; }
CC(ImageList_Copy, 5) {
    Iml *d = I(a[0]), *s = I(a[2]); if (!d || !s || a[1] >= d->im.size() || a[3] >= s->im.size()) return 0;
    if (a[4] & 1) std::swap(d->im[a[1]], s->im[a[3]]); else d->im[a[1]] = s->im[a[3]];
    drop(d); drop(s); return 1;
}
CC(ImageList_Merge, 6) {
    Iml *x = I(a[0]), *y = I(a[2]); if (!x || !y || a[1] >= x->im.size() || a[3] >= y->im.size()) return 0;
    int dx = a.i(4), dy = a.i(5), ox = std::min(0, dx), oy = std::min(0, dy);
    Img o = blank(std::max(x->cx, dx + y->cx) - ox, std::max(x->cy, dy + y->cy) - oy);
    auto put = [&](const Img& s, int px, int py) { for (int j = 0; j < s.h; j++) for (int i = 0; i < s.w; i++) if (s.px[j * s.w + i] >> 24) o.px[(py + j) * o.w + px + i] = s.px[j * s.w + i]; };
    put(x->im[a[1]], -ox, -oy); put(y->im[a[3]], dx - ox, dy - oy);
    u32 h = iml_create(o.w, o.h, x->flags | ILC_MASK); if (h) I(h)->im.push_back(o); return h;
}
static u32 drag_iml; static int drag_x, drag_y;
CC(ImageList_BeginDrag, 4) { drag_iml = a[0]; drag_x = a[2]; drag_y = a[3]; return I(a[0]) != nullptr; }
CC(ImageList_EndDrag, 0) { drag_iml = 0; return 0; }
CC(ImageList_DragEnter, 3) { return 1; }
CC(ImageList_DragLeave, 1) { return 1; }
CC(ImageList_DragMove, 2) { return 1; }
CC(ImageList_DragShowNolock, 1) { return 1; }
CC(ImageList_SetDragCursorImage, 4) { return 1; }
CC(ImageList_GetDragImage, 2) { if (a[0]) { w32(a[0], 0); w32(a[0] + 4, 0); } if (a[1]) { w32(a[1], drag_x); w32(a[1] + 4, drag_y); } return drag_iml; }

// Stream format: 28-byte ILHEAD followed by the image and mask bitmaps.
static bool sread(u32 st, void* d, u32 n) {
    if (!n) return true;
    GBuf b(n + 4);
    u32 r = guest_call(r32(r32(st) + 12), {st, b, n, b + n});
    if (r & 0x80000000 || r32(b + n) != n) return false;
    memcpy(d, gptr(b), n); return true;
}
static bool swrite(u32 st, const void* d, u32 n) { GBuf b(n + 4); memcpy(gptr(b), d, n); return !(guest_call(r32(r32(st) + 16), {st, b, n, b + n}) & 0x80000000); }
static bool read_bmp(u32 st, Img& out) {
    std::vector<u8> f(54);
    if (!sread(st, f.data(), 54) || f[0] != 'B') return false;
    u32 off, sz; memcpy(&off, &f[10], 4); memcpy(&sz, &f[2], 4);
    s32 w, h; u16 bpp; memcpy(&w, &f[18], 4); memcpy(&h, &f[22], 4); memcpy(&bpp, &f[28], 2);
    u32 need = off + ((w * bpp + 31) / 32) * 4 * abs(h);
    if (off < 54 || need > (64 << 20)) return false;
    f.resize(need);
    return sread(st, &f[54], need - 54) && decode_dib(&f[14], need - 14, out, &f[off]);
}
CC(ImageList_Read, 1) {
    u16 hd[14]; if (!okp(a[0]) || !sread(a[0], hd, 28) || hd[0] != 0x4c49) return 0;
    int n = hd[2], cx = hd[5], cy = hd[6]; u32 fl = hd[9];
    Img s, m; if (!read_bmp(a[0], s)) return 0;
    bool mask = (fl & ILC_MASK) && read_bmp(a[0], m);
    u32 h = iml_create(cx, cy, fl); if (!h) return 0;
    Iml* l = I(h); memcpy(&l->bk, &hd[7], 4);
    int per = std::max(1, s.w / cx);
    for (int i = 0; i < n; i++) {
        int x = (i % per) * cx, y = (i / per) * cy; Img im = crop(s, x, y, cx, cy);
        for (u32& p : im.px) p |= 0xff000000;
        if (mask) { Img mm = crop(m, x, y, cx, cy); for (size_t k = 0; k < im.px.size(); k++) if (mm.px[k] & 0xffffff) im.px[k] = 0; }
        l->im.push_back(im);
    }
    return h;
}
static bool write_bmp(u32 st, const Img& s) {
    int stride = ((s.w * 24 + 31) / 32) * 4; std::vector<u8> f(54 + stride * s.h);
    auto p32 = [&](int o, u32 v) { memcpy(&f[o], &v, 4); };
    f[0] = 'B'; f[1] = 'M'; p32(2, f.size()); p32(10, 54); p32(14, 40); p32(18, s.w); p32(22, s.h); p32(26, 1 | 24 << 16); p32(34, stride * s.h);
    for (int y = 0; y < s.h; y++) for (int x = 0; x < s.w; x++) memcpy(&f[54 + (s.h - 1 - y) * stride + 3 * x], &s.px[y * s.w + x], 3);
    return swrite(st, f.data(), f.size());
}
CC(ImageList_Write, 2) {
    Iml* l = I(a[0]); if (!l || !okp(a[1])) return 0;
    u16 hd[14] = {0x4c49, 0x101, (u16)l->im.size(), (u16)l->im.size(), 4, (u16)l->cx, (u16)l->cy, (u16)l->bk, (u16)(l->bk >> 16), (u16)l->flags, 0xffff, 0xffff, 0xffff, 0xffff};
    Img s = strip(l);
    if (!swrite(a[1], hd, 28) || !write_bmp(a[1], s)) return 0;
    if (l->flags & ILC_MASK) { for (u32& p : s.px) p = (p >> 24) ? 0 : 0xffffff; return write_bmp(a[1], s); }
    return 1;
}

}  // namespace ui
