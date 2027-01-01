// Bitmaps and device-independent bitmaps.
#include "gdi.h"

namespace gdi {

bool dib_parse(u32 p, int usage, DibInfo& i) {
    if (!gok(p)) return false;
    i = {}; i.hdr = p; i.hsize = r32(p);
    int used = 0; s32 h;
    if (i.hsize == 12) {
        i.core = true; i.w = r16(p + 4); h = r16(p + 6); i.bpp = r16(p + 10);
    } else if (i.hsize >= 40 && i.hsize <= 124) {
        i.w = r32(p + 4); h = r32(p + 8); i.bpp = r16(p + 14); i.comp = r32(p + 16); i.size = r32(p + 20); used = r32(p + 32);
    } else return false;
    if (i.w <= 0 || i.w > 32768 || h == 0 || h > 65536 || h < -65536) return false;
    i.h = abs(h); i.topdown = h < 0;
    i.tab = p + i.hsize;
    if (i.comp == 3 || i.comp == 6) {
        u32 m = p + 40;
        for (int k = 0; k < 3; k++) i.masks[k] = r32(m + 4 * k);
        if (i.hsize == 40) i.tab += i.comp == 6 ? 16 : 12;
    }
    if (i.bpp <= 8 && i.bpp > 0) i.ncol = used > 0 && used <= (1 << i.bpp) ? used : 1 << i.bpp;
    else if (used > 0 && used <= 256) i.ncol = used;
    int es = usage == 1 ? 2 : i.core ? 3 : 4;
    i.bits = i.tab + i.ncol * es;
    return true;
}
static bool dib_ok(const DibInfo& i) {
    bool b = i.bpp == 1 || i.bpp == 4 || i.bpp == 8 || i.bpp == 16 || i.bpp == 24 || i.bpp == 32;
    if (!b) { ONCE("gdi: unsupported DIB depth %d", i.bpp); return false; }
    if (i.comp > 3 && i.comp != 6) { ONCE("gdi: unsupported DIB compression %d", i.comp); return false; }
    return true;
}
static u32 tab_rgb(const DibInfo& i, int k) { return i.core ? (r32(i.tab + 3 * k) & 0xffffff) : (r32(i.tab + 4 * k) & 0xffffff); }
static void dib_colors(const DibInfo& i, int usage, Palette* pal, u32* out) {
    memset(out, 0, 1024);
    if (i.bpp > 8) return;
    for (int k = 0; k < i.ncol; k++) out[k] = usage == 1 ? pal_rgb(pal, r16(i.tab + 2 * k)) : tab_rgb(i, k);
}

static void unrle(const DibInfo& i, const u8* src, u8* dst) {  // dst: bottom-up rows at dib stride
    int st = dib_stride(i.w, i.bpp);
    size_t n = i.size ? i.size : (size_t)st * i.h * 2 + 1024, k = 0;
    int x = 0, y = 0;
    auto put = [&](int v) {
        if (x < i.w && y < i.h) {
            u8* r = dst + (size_t)y * st;
            if (i.bpp == 8) r[x] = v; else if (x & 1) r[x >> 1] = (r[x >> 1] & 0xf0) | v; else r[x >> 1] = (r[x >> 1] & 0x0f) | v << 4;
        }
        x++;
    };
    while (k + 1 < n && y < i.h) {
        int c = src[k], v = src[k + 1]; k += 2;
        if (c) { for (int j = 0; j < c; j++) put(i.bpp == 8 ? v : (j & 1) ? v & 15 : v >> 4); continue; }
        if (v == 0) { x = 0; y++; }
        else if (v == 1) break;
        else if (v == 2) { if (k + 1 >= n) break; x += src[k]; y += src[k + 1]; k += 2; }
        else {
            size_t bytes = i.bpp == 8 ? v : (v + 1) / 2;
            if (k + bytes > n) break;
            for (int j = 0; j < v; j++) put(i.bpp == 8 ? src[k + j] : (j & 1) ? src[k + j / 2] & 15 : src[k + j / 2] >> 4);
            k += (bytes + 1) & ~1;
        }
    }
}

// A view of DIB bits. `lines` rows starting at scan line `start` are present in memory.
struct DibView {
    Surf s; std::vector<u8> buf;
    bool open(const DibInfo& i, u32 bits, int usage, Palette* pal, int lines = -1) {
        if (!gok(bits) || !dib_ok(i)) return false;
        s.w = i.w; s.h = lines < 0 ? i.h : lines;
        s.fmt(i.bpp, i.masks[0], i.masks[1], i.masks[2]);
        int st = dib_stride(i.w, i.bpp);
        u8* base = MEM + bits;
        if (i.comp == 1 || i.comp == 2) {
            if ((i.comp == 1) != (i.bpp == 8) || (i.bpp != 8 && i.bpp != 4)) return false;
            buf.assign((size_t)st * i.h, 0); unrle(i, base, buf.data()); base = buf.data(); s.h = i.h;
        }
        if (i.topdown) { s.top = base; s.pitch = st; }
        else { s.top = base + (size_t)st * std::max(s.h - 1, 0); s.pitch = -st; }
        if (i.bpp <= 8) { u32 c[256]; dib_colors(i, usage, pal, c); s.set_pal(c, 1 << i.bpp); s.npal = std::max(i.ncol, 1); }
        return true;
    }
};

static void dib_xlate(Xlate& x, const DibInfo& i, int usage, Palette* pal, const Surf* s, Surf* d) {
    if (i.bpp <= 8 && usage == 1 && d->devpal) {
        x.s = s; x.d = d; x.ident = x.tomono = false; x.table = true;
        for (int k = 0; k < 256; k++) x.t[k] = k < i.ncol ? pal_map(pal, r16(i.tab + 2 * k)) : 0;
        return;
    }
    if (i.bpp <= 8 && d->devpal && pal && !pal->stock && !pal->e.empty()) {
        // Map through the logical palette, preferring identical indices.
        x.s = s; x.d = d; x.ident = x.tomono = false; x.table = true;
        int n = pal->e.size(); std::vector<u32> t(n);
        for (int k = 0; k < n; k++) t[k] = pal_rgb(pal, k);
        for (int k = 0; k < (1 << i.bpp); k++) {
            u32 c = s->pal[k] & 0xffffff;
            x.t[k] = pal_map(pal, k < n && t[k] == c ? k : nearest(t.data(), n, c));
        }
        return;
    }
    xlate_init(x, s, d);
}
static void copy_rows(Surf* d, int dy, const Surf* s, int sy, int n, const Xlate& x) {
    int w = std::min(d->w, s->w);
    for (int j = 0; j < n; j++) {
        if (dy + j < 0 || dy + j >= d->h || sy + j < 0 || sy + j >= s->h) continue;
        u8* dr = d->row(dy + j); const u8* sr = s->row(sy + j);
        if (x.ident && d->bpp >= 8) memcpy(dr, sr, w * d->bpp / 8);
        else for (int k = 0; k < w; k++) d->put(dr, k, x(s->get(sr, k)));
    }
}
static Palette* defpal() { init(); return as<Palette>(g_stock[15]); }
static Palette* dc_pal(DC* d) { return d ? d->pal : defpal(); }
static void ensure_map(DC* d) {
    if (d && dev_bpp() == 8 && !d->pal->stock && !d->pal->realized) realize(d->pal, g_fgpal != nullptr);
}

static void fill_bmih(Bitmap* b, int comp, u32 xp = 0, u32 yp = 0, u32 used = 0, u32 imp = 0) {
    u32 v[10] = {40, (u32)b->w, (u32)(b->topdown ? -b->h : b->h), 1u | b->bpp << 16, (u32)comp, (u32)(dib_stride(b->w, b->bpp) * b->h), xp, yp, used, imp};
    memcpy(b->bmih, v, 40);
}
static Bitmap* dib_section(const DibInfo& i, int usage, Palette* pal, u32 section = 0, u32 off = 0) {
    if (!dib_ok(i) || i.comp == 1 || i.comp == 2) return nullptr;
    u32 ext = 0;
    if (section) { ext = call_api("kernel32.dll", "MapViewOfFile", {section, 0xf001f, 0, off, 0}); if (!ext) return nullptr; }
    bool bf = (i.comp == 3 || i.comp == 6) && i.bpp >= 16;
    Bitmap* b = bmp_new(i.w, i.h, i.bpp, true, i.topdown, bf ? i.masks[0] : 0, bf ? i.masks[1] : 0, bf ? i.masks[2] : 0, ext);
    if (!b) return nullptr;
    b->section = section; b->offset = off;
    if (i.bpp <= 8) {
        u32 c[256]; dib_colors(i, usage, pal, c); b->set_pal(c, 1 << i.bpp);
    }
    if (i.core) fill_bmih(b, 0);
    else fill_bmih(b, bf ? 3 : 0, r32(i.hdr + 24), r32(i.hdr + 28), i.bpp <= 8 ? i.ncol : 0, r32(i.hdr + 36));
    return b;
}
static Bitmap* ddb_for(DC* d, int w, int h) {
    if (d && d->bmp) {
        Bitmap* m = d->bmp;
        if (m->dib) {
            Bitmap* b = bmp_new(w, h, m->bpp, true, m->topdown, m->ch[0].mask, m->ch[1].mask, m->ch[2].mask);
            if (b) { if (m->bpp <= 8) b->set_pal(m->pal, m->npal); fill_bmih(b, m->bmih[4], m->bmih[6], m->bmih[7], m->bmih[8], m->bmih[9]); }
            return b;
        }
        return bmp_new(w, h, m->bpp, false, true, m->ch[0].mask, m->ch[1].mask, m->ch[2].mask);
    }
    return bmp_compat(w, h);
}

u32 dib_load(u32 hdr, u32 bits) {
    init(); DibInfo i;
    if (!dib_parse(hdr, 0, i)) return 0;
    if (!bits) bits = i.bits;
    DibView v; if (!v.open(i, bits, 0, defpal())) return 0;
    Bitmap* b = i.bpp == 1 ? bmp_new(i.w, i.h, 1) : bmp_compat(i.w, i.h);
    if (!b) return 0;
    Xlate x; xlate_init(x, &v.s, b);
    if (i.bpp == 1 && v.s.pal[0] == 0 && v.s.pal[1] == 0xffffff) x.ident = true;
    copy_rows(b, 0, &v.s, 0, i.h, x);
    return obj_add(b);
}
bool dib_brush(Brush* b, u32 hdr, int usage) {
    DibInfo i; if (!dib_parse(hdr, usage, i)) return false;
    Palette* pal = g_fgpal ? g_fgpal : defpal();
    DibView v; if (!v.open(i, i.bits, usage, pal)) return false;
    brush_fill_from(b, v.s);
    if (usage == 1 && i.bpp <= 8 && dev_bpp() == 8) {
        b->pidx.resize(b->pat.size());
        for (int y = 0; y < b->ph; y++) for (int x = 0; x < b->pw; x++) {
            int k = v.s.get(x, y); b->pidx[y * b->pw + x] = k < i.ncol ? pal_map(pal, r16(i.tab + 2 * k)) : 0;
        }
    }
    return true;
}

}  // namespace gdi

using namespace gdi;
#define DCARG(v, i, fail) DC* v = dc_get(a[i]); if (!v) return fail
#define BMP(v, i, fail) init(); Bitmap* v = as<Bitmap>(a[i]); if (!v) return fail

u32 gdi_load_dib(u32 dib) { return dib_load(dib, 0); }
u32 gdi_load_bmp(const std::string& path) {
    std::vector<u8> f;
    if (!vfs_load(path, f) || f.size() < 26 || f[0] != 'B' || f[1] != 'M') return 0;
    u32 m = galloc(f.size() + 4096); if (!m) return 0;
    memcpy(MEM + m, f.data(), f.size());
    u32 off = r32(m + 10), h = 0; DibInfo i;
    if (dib_parse(m + 14, 0, i)) {
        u32 bits = off >= 26 && off < f.size() ? m + off : i.bits;
        u64 need = (i.comp == 1 || i.comp == 2) ? 0 : (u64)dib_stride(i.w, i.bpp) * i.h;
        if (bits - m + need <= f.size() + 4096) {
            if (i.comp == 1 || i.comp == 2) { u32 avail = m + f.size() - bits; if (!i.size || i.size > avail) w32(m + 14 + 20, avail); }
            h = dib_load(m + 14, bits);
        }
    }
    gfree(m); return h;
}
bool gdi_bitmap_size(u32 h, int& w, int& hh) {
    Bitmap* b = as<Bitmap>(h); if (!b) return false;
    w = b->w; hh = b->h; return true;
}
void gdi_blit_bitmap(u32 dc, int x, int y, u32 h) {
    DC* d = dc_get(dc); Bitmap* m = as<Bitmap>(h); if (!d || !m) return;
    Blt b; b.d = d; b.x = d->dx(x); b.y = d->dy(y); b.w = b.sw = m->w; b.h = b.sh = m->h; b.s = m;
    blit(b);
}

// ---------- DDBs ----------
static u32 copy_bits(Bitmap* b, u32 n, u32 p, bool set) {
    int st = ddb_stride(b->w, b->bpp);
    n = std::min<u32>(n, (u32)st * b->h);
    if (!p) return set ? 0 : (u32)st * b->h;
    for (u32 o = 0; o < n; o += st) {
        u32 k = std::min<u32>(st, n - o); u8* r = b->row(o / st);
        if (set) memcpy(r, MEM + p + o, k); else memcpy(MEM + p + o, r, k);
    }
    return n;
}
static u32 create_bitmap(int w, int h, int planes, int bpp, u32 bits) {
    init();
    if (w < 0 || h < 0) return 0;
    if (!w || !h) return g_stock[20];
    int t = planes * bpp;
    if (t <= 0 || t > 32) return 0;
    t = t == 1 ? 1 : t <= 4 ? 4 : t <= 8 ? 8 : t <= 16 ? 16 : t <= 24 ? 24 : 32;
    Bitmap* b = t == 16 && dev_bpp() == 16 ? bmp_compat(w, h) : bmp_new(w, h, t);
    if (!b) return 0;
    if (bits) copy_bits(b, (u32)ddb_stride(w, t) * h, bits, true);
    return obj_add(b);
}
GAPI(CreateBitmap, 5) { return create_bitmap(a.i(0), a.i(1), a.i(2), a.i(3), a[4]); }
GAPI(CreateBitmapIndirect, 1) { u32 p = a[0]; return gok(p) ? create_bitmap(r32(p + 4), r32(p + 8), r16(p + 16), r16(p + 18), r32(p + 20)) : 0; }
GAPI(CreateCompatibleBitmap, 3) {
    DCARG(d, 0, 0);
    int w = abs(a.i(1)), h = abs(a.i(2));
    if (!w || !h) return g_stock[20];
    Bitmap* b = ddb_for(d, w, h); return b ? obj_add(b) : 0;
}
GALIAS(CreateDiscardableBitmap, CreateCompatibleBitmap, 3)
GAPI(GetBitmapBits, 3) { BMP(b, 0, 0); return a.i(1) < 0 ? 0 : copy_bits(b, a[1], a[2], false); }
GAPI(SetBitmapBits, 3) { BMP(b, 0, 0); return a.i(1) < 0 ? 0 : copy_bits(b, a[1], a[2], true); }
GAPI(GetBitmapDimensionEx, 2) { BMP(b, 0, 0); putpt(a[1], b->dimx, b->dimy); return 1; }
GAPI(SetBitmapDimensionEx, 4) { BMP(b, 0, 0); putpt(a[3], b->dimx, b->dimy); b->dimx = a.i(1); b->dimy = a.i(2); return 1; }

// ---------- DIBs ----------
GAPI(CreateDIBSection, 6) {
    init(); if (a[3]) w32(a[3], 0);
    DibInfo i; if (!dib_parse(a[1], a[2], i)) return 0;
    Bitmap* b = dib_section(i, a[2], dc_pal(dc_get(a[0])), a[4], a[5]);
    if (!b) return 0;
    TRACE("CreateDIBSection %dx%d %d", b->w, b->h, b->bpp);
    if (a[3]) w32(a[3], b->mem);
    return obj_add(b);
}
static u32 set_dibits(DC* d, Bitmap* b, int start, int lines, u32 bits, u32 hdr, int usage) {
    DibInfo i; if (!dib_parse(hdr, usage, i) || start < 0 || lines <= 0) return 0;
    if (start >= i.h) return 0;
    lines = std::min(lines, i.h - start);
    bool rle = i.comp == 1 || i.comp == 2;
    ensure_map(d);
    DibView v; if (!v.open(i, bits, usage, dc_pal(d), lines)) return 0;
    Xlate x; dib_xlate(x, i, usage, dc_pal(d), &v.s, b);
    if (b->mono && i.bpp == 1) { x.ident = false; x.table = true; x.t[0] = b->raw(v.s.pal[0]); x.t[1] = b->raw(v.s.pal[1]); }
    if (rle) { copy_rows(b, 0, &v.s, 0, i.h, x); return lines; }
    int top = i.topdown ? start : i.h - start - lines;
    copy_rows(b, top, &v.s, 0, lines, x);
    return lines;
}
GAPI(SetDIBits, 7) { BMP(b, 1, 0); return set_dibits(dc_get(a[0]), b, a.i(2), a.i(3), a[4], a[5], a[6]); }
GAPI(CreateDIBitmap, 6) {
    init(); DC* d = dc_get(a[0]); DibInfo i;
    if (!gok(a[1])) return 0;
    if (!dib_parse(a[1], 0, i)) {
        if (r32(a[1]) >= 40 && (!r32(a[1] + 4) || !r32(a[1] + 8))) return g_stock[20];
        return 0;
    }
    Bitmap* b = ddb_for(d, i.w, i.h); if (!b) return 0;
    if ((a[2] & 4) && a[3] && a[4]) set_dibits(d, b, 0, i.h, a[3], a[4], a[5]);
    return obj_add(b);
}

static void default_table(int bpp, u32* c) {
    if (bpp == 1) { c[0] = 0; c[1] = 0xffffff; }
    else if (bpp == 4) memcpy(c, vga16(), 64);
    else if (dev_bpp() == 8) memcpy(c, g_syspal, 1024);
    else for (int i = 0; i < 256; i++) c[i] = ((i & 7) * 255 / 7) << 16 | (((i >> 3) & 7) * 255 / 7) << 8 | ((i >> 6) * 255 / 3);
}
GAPI(GetDIBits, 7) {
    BMP(b, 1, 0);
    int start = a.i(2), lines = a.i(3); u32 bits = a[4], p = a[5]; int usage = a[6];
    if (!gok(p)) return 0;
    u32 hs = r32(p); bool core = hs == 12;
    if (!core && (hs < 40 || hs > 124)) return 0;
    int bpp = core ? r16(p + 10) : r16(p + 14);
    if (!bpp) {
        if (core) { w16(p + 4, b->w); w16(p + 6, b->h); w16(p + 8, 1); w16(p + 10, b->bpp); }
        else {
            memset(MEM + p + 4, 0, 36);
            w32(p + 4, b->w); w32(p + 8, b->h); w16(p + 12, 1); w16(p + 14, b->bpp);
            w32(p + 16, b->dib ? b->bmih[4] : (b->bpp == 16 || b->bpp == 32) ? 3 : 0);
            w32(p + 20, dib_stride(b->w, b->bpp) * b->h);
            if (b->dib) { w32(p + 24, b->bmih[6]); w32(p + 28, b->bmih[7]); }
        }
        return 1;
    }
    if (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) return 0;
    int w = core ? r16(p + 4) : (s32)r32(p + 4), h = core ? r16(p + 6) : (s32)r32(p + 8);
    bool td = h < 0; h = abs(h);
    if (w <= 0 || !h) { w = b->w; h = b->h; }
    if (w > 32768 || h > 65536) return 0;
    u32 comp = core ? 0 : r32(p + 16);
    Surf t; t.w = w; t.h = h;
    u32 tab = p + hs;
    if (comp == 3 && (bpp == 16 || bpp == 32)) {
        u32 m[3] = {0x7c00, 0x3e0, 0x1f};
        if (bpp == 32) { m[0] = 0xff0000; m[1] = 0xff00; m[2] = 0xff; }
        if (b->bpp == bpp) for (int k = 0; k < 3; k++) m[k] = b->ch[k].mask;
        memcpy(MEM + p + 40, m, 12);
        t.fmt(bpp, m[0], m[1], m[2]);
    } else t.fmt(bpp);
    int st = dib_stride(w, bpp);
    if (!core) { w32(p + 20, st * h); w16(p + 12, 1); w32(p + 32, 0); w32(p + 36, 0); }
    bool same = bpp <= 8 && b->bpp == bpp;
    if (bpp <= 8) {
        u32 c[256] = {}; int n = 1 << bpp;
        if (same) { memcpy(c, b->colors(), 4 * n); if (b->mono) { c[0] = 0; c[1] = 0xffffff; } }
        else default_table(bpp, c);
        t.set_pal(c, n);
        if (b->devpal && bpp == 8) t.devpal = true;
        for (int k = 0; k < n; k++) {
            if (usage == 1) w16(tab + 2 * k, k);
            else if (core) { w8(tab + 3 * k, c[k]); w8(tab + 3 * k + 1, c[k] >> 8); w8(tab + 3 * k + 2, c[k] >> 16); }
            else w32(tab + 4 * k, c[k] & 0xffffff);
        }
    }
    if (!bits) return 1;
    if (start < 0 || lines <= 0 || start >= b->h) return 0;
    lines = std::min(lines, std::min(b->h, h) - start);
    if (lines <= 0) return 0;
    t.h = lines;
    if (td) { t.top = MEM + bits; t.pitch = st; } else { t.top = MEM + bits + (size_t)st * (lines - 1); t.pitch = -st; }
    Xlate x; xlate_init(x, b, &t);
    if (same) x.ident = true;
    int top = td ? start : b->h - start - lines;
    copy_rows(&t, 0, b, top, lines, x);
    return lines;
}
GAPI(SetDIBColorTable, 4) {
    DCARG(d, 0, 0); Bitmap* b = d->bmp;
    if (!b || !b->dib || b->bpp > 8 || !a[3]) return 0;
    u32 n = 1 << b->bpp; if (a[1] >= n) return 0;
    u32 k = std::min(a[2], n - a[1]);
    for (u32 i = 0; i < k; i++) b->pal[a[1] + i] = r32(a[3] + 4 * i) & 0xffffff;
    b->touch_pal(); return k;
}
GAPI(GetDIBColorTable, 4) {
    DCARG(d, 0, 0); Bitmap* b = d->bmp;
    if (!b || !b->dib || b->bpp > 8 || !a[3]) return 0;
    u32 n = 1 << b->bpp; if (a[1] >= n) return 0;
    u32 k = std::min(a[2], n - a[1]);
    for (u32 i = 0; i < k; i++) w32(a[3] + 4 * i, b->pal[a[1] + i] & 0xffffff);
    return k;
}

GAPI(SetDIBitsToDevice, 12) {
    DCARG(d, 0, 0);
    int w = a.i(3), h = a.i(4), xs = a.i(5), ys = a.i(6), start = a.i(7), lines = a.i(8), usage = a[11];
    DibInfo i; if (!dib_parse(a[10], usage, i) || w <= 0 || h <= 0 || start < 0 || lines <= 0) return 0;
    bool rle = i.comp == 1 || i.comp == 2;
    if (rle) { start = 0; lines = i.h; }
    if (start >= i.h) return 0;
    lines = std::min(lines, i.h - start);
    ensure_map(d);
    DibView v; if (!v.open(i, a[9], usage, d->pal, lines)) return 0;
    // Rows of the request, in scan-line numbering.
    int s0 = std::max(ys, start), s1 = std::min(ys + h, start + lines);
    if (s1 <= s0) return 0;
    Blt b; b.d = d; b.s = &v.s;
    b.x = d->dx(a.i(1)); b.y = d->dy(a.i(2));
    if (d->sy() < 0) b.y -= h;
    if (d->sx() < 0) b.x -= w;
    b.sx = xs; b.sw = b.w = w; b.sh = b.h = s1 - s0;
    if (i.topdown) { b.y += s0 - ys; b.sy = s0 - start; }
    else { b.y += (ys + h) - s1; b.sy = (start + lines) - s1; }
    Xlate x; dib_xlate(x, i, usage, d->pal, &v.s, d->surf()); b.xl = &x;
    blit(b);
    return s1 - s0;
}
GAPI(StretchDIBits, 13) {
    DCARG(d, 0, 0);
    int xs = a.i(5), ys = a.i(6), sw = a.i(7), sh = a.i(8), usage = a[11];
    DibInfo i; if (!dib_parse(a[10], usage, i)) return 0;
    Blt b; b.d = d; b.rop = (a[12] >> 16) & 255;
    b.x = d->dx(a.i(1)); b.y = d->dy(a.i(2));
    b.w = d->dx(clampc((s64)a.i(1) + a.i(3))) - b.x; b.h = d->dy(clampc((s64)a.i(2) + a.i(4))) - b.y;
    if (!rop_src(b.rop)) { blit(b); return abs(sh); }
    if (!sw || !sh) return 0;
    ensure_map(d);
    DibView v; if (!v.open(i, a[9], usage, d->pal)) return 0;
    Xlate x; dib_xlate(x, i, usage, d->pal, &v.s, d->surf()); b.xl = &x; b.s = &v.s;
    // The source origin is the bottom-left corner of the image.
    int l = sw < 0 ? xs + sw : xs, bot = sh < 0 ? ys + sh : ys;
    int aw = abs(sw), ah = abs(sh), top = i.h - (bot + ah);
    b.sx = sw < 0 ? l + aw : l; b.sw = sw;
    b.sy = sh < 0 ? top + ah : top; b.sh = sh;
    blit(b);
    return i.h;
}

// ---------- fallback icons, used only while user32 has no icon support ----------
namespace gdi {
static bool icon_from(u32 p, Bitmap*& mask, Bitmap*& color) {
    DibInfo i; if (!dib_parse(p, 0, i)) return false;
    i.h /= 2; if (!i.h) return false;
    DibView v; if (!v.open(i, i.bits, 0, defpal())) return false;
    u32 mp = i.bits + dib_stride(i.w, i.bpp) * i.h; int ms = dib_stride(i.w, 1);
    bool mono = i.bpp == 1;
    mask = bmp_new(i.w, mono ? 2 * i.h : i.h, 1); if (!mask) return false;
    for (int y = 0; y < i.h; y++) memcpy(mask->row(y), MEM + mp + (i.h - 1 - y) * ms, ddb_stride(i.w, 1));
    obj_add(mask);
    color = nullptr;
    if (mono) { for (int y = 0; y < i.h; y++) memcpy(mask->row(i.h + y), v.s.row(y), ddb_stride(i.w, 1)); return true; }
    color = bmp_new(i.w, i.h, 32);
    Xlate x; xlate_init(x, &v.s, color); copy_rows(color, 0, &v.s, 0, i.h, x);
    for (int y = 0; y < i.h; y++) for (int k = 0; k < i.w; k++) if (mask->get(k, y)) color->put(k, y, 0);
    obj_add(color); return true;
}
bool icon_lookup(u32 h, Bitmap*& mask, Bitmap*& color) {
    if (!h || api_find("user32.dll", "GetIconInfo") || !g_exe) return false;
    static Bitmap *m, *c; static bool tried;
    if (!tried) {
        tried = true;
        u32 base = g_exe->base, rv = r32(base + r32(base + 0x3c) + 24 + 96 + 16);
        if (rv) {
            u32 root = base + rv, n = r16(root + 12) + r16(root + 14);
            for (u32 i = 0; i < n; i++) if (r32(root + 16 + 8 * i) == 14) {
                u32 d = root + (r32(root + 20 + 8 * i) & 0x7fffffff);
                if (!(r16(d + 12) + r16(d + 14))) break;
                u32 e = root + (r32(d + 20) & 0x7fffffff), g = base + r32(root + r32(e + 20));
                int cnt = r16(g + 4), best = -1, bs = -1;
                for (int k = 0; k < cnt; k++) {
                    u32 q = g + 6 + 14 * k; int w = r8(q) ? r8(q) : 256, sc = (w == 32 ? 1000 : 0) + r16(q + 6) + r8(q + 2);
                    if (sc > bs) { bs = sc; best = r16(q + 12); }
                }
                if (best >= 0) if (u32 r = res_find(0, 3, best, nullptr)) icon_from(r, m, c);
                break;
            }
        }
    }
    mask = m; color = c; return m != nullptr;
}
}  // namespace gdi
