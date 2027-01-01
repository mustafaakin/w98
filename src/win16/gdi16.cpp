// Win16 GDI, translated onto the 32-bit gdi32 in src/gdi.
#include "gdi16.h"
#include "gdi/gdi.h"

using namespace x16;

template <class... T> static inline u32 G(const char* fn, T... v) { return call("gdi32.dll", fn, v...); }
#define G16(ord, name, sig) W16(GDI, ord, name, sig)

// ---------------- plain forwarding ----------------
FWD16(GDI, 1, SetBkColor, "wl", "gdi32.dll", "SetBkColor", "hl", 'l')
FWD16(GDI, 2, SetBkMode, "ww", "gdi32.dll", "SetBkMode", "hw", 'w')
FWD16(GDI, 3, SetMapMode, "ww", "gdi32.dll", "SetMapMode", "hw", 'w')
FWD16(GDI, 4, SetROP2, "ww", "gdi32.dll", "SetROP2", "hw", 'w')
FWD16(GDI, 6, SetPolyFillMode, "ww", "gdi32.dll", "SetPolyFillMode", "hw", 'w')
FWD16(GDI, 7, SetStretchBltMode, "ww", "gdi32.dll", "SetStretchBltMode", "hw", 'w')
FWD16(GDI, 8, SetTextCharacterExtra, "ws", "gdi32.dll", "SetTextCharacterExtra", "hs", 'w')
FWD16(GDI, 9, SetTextColor, "wl", "gdi32.dll", "SetTextColor", "hl", 'l')
FWD16(GDI, 10, SetTextJustification, "wss", "gdi32.dll", "SetTextJustification", "hss", 'w')
FWD16(GDI, 19, LineTo, "wss", "gdi32.dll", "LineTo", "hss", 'w')
FWD16(GDI, 21, ExcludeClipRect, "wssss", "gdi32.dll", "ExcludeClipRect", "hssss", 'w')
FWD16(GDI, 22, IntersectClipRect, "wssss", "gdi32.dll", "IntersectClipRect", "hssss", 'w')
FWD16(GDI, 23, Arc, "wssssssss", "gdi32.dll", "Arc", "hssssssss", 'w')
FWD16(GDI, 24, Ellipse, "wssss", "gdi32.dll", "Ellipse", "hssss", 'w')
FWD16(GDI, 25, FloodFill, "wssl", "gdi32.dll", "FloodFill", "hssl", 'w')
FWD16(GDI, 26, Pie, "wssssssss", "gdi32.dll", "Pie", "hssssssss", 'w')
FWD16(GDI, 27, Rectangle, "wssss", "gdi32.dll", "Rectangle", "hssss", 'w')
FWD16(GDI, 28, RoundRect, "wssssss", "gdi32.dll", "RoundRect", "hssssss", 'w')
FWD16(GDI, 29, PatBlt, "wssssl", "gdi32.dll", "PatBlt", "hssssl", 'w')
FWD16(GDI, 30, SaveDC, "w", "gdi32.dll", "SaveDC", "h", 'w')
FWD16(GDI, 31, SetPixel, "wssl", "gdi32.dll", "SetPixel", "hssl", 'l')
FWD16(GDI, 32, OffsetClipRgn, "wss", "gdi32.dll", "OffsetClipRgn", "hss", 'w')
FWD16(GDI, 34, BitBlt, "wsssswssl", "gdi32.dll", "BitBlt", "hsssshssl", 'w')
FWD16(GDI, 35, StretchBlt, "wsssswssssl", "gdi32.dll", "StretchBlt", "hsssshssssl", 'w')
FWD16(GDI, 39, RestoreDC, "ws", "gdi32.dll", "RestoreDC", "hs", 'w')
FWD16(GDI, 40, FillRgn, "www", "gdi32.dll", "FillRgn", "hhh", 'w')
FWD16(GDI, 41, FrameRgn, "wwwss", "gdi32.dll", "FrameRgn", "hhhss", 'w')
FWD16(GDI, 42, InvertRgn, "ww", "gdi32.dll", "InvertRgn", "hh", 'w')
FWD16(GDI, 43, PaintRgn, "ww", "gdi32.dll", "PaintRgn", "hh", 'w')
FWD16(GDI, 44, SelectClipRgn, "ww", "gdi32.dll", "SelectClipRgn", "hh", 'w')
FWD16(GDI, 47, CombineRgn, "wwws", "gdi32.dll", "CombineRgn", "hhhs", 'w')
FWD16(GDI, 51, CreateCompatibleBitmap, "wss", "gdi32.dll", "CreateCompatibleBitmap", "hss", 'h')
FWD16(GDI, 52, CreateCompatibleDC, "w", "gdi32.dll", "CreateCompatibleDC", "h", 'h')
FWD16(GDI, 54, CreateEllipticRgn, "ssss", "gdi32.dll", "CreateEllipticRgn", "ssss", 'h')
FWD16(GDI, 56, CreateFont, "ssssswwwwwwwwp", "gdi32.dll", "CreateFontA", "ssssswwwwwwwwp", 'h')
FWD16(GDI, 58, CreateHatchBrush, "wl", "gdi32.dll", "CreateHatchBrush", "wl", 'h')
FWD16(GDI, 60, CreatePatternBrush, "w", "gdi32.dll", "CreatePatternBrush", "h", 'h')
FWD16(GDI, 61, CreatePen, "ssl", "gdi32.dll", "CreatePen", "ssl", 'h')
FWD16(GDI, 66, CreateSolidBrush, "l", "gdi32.dll", "CreateSolidBrush", "l", 'h')
FWD16(GDI, 72, EqualRgn, "ww", "gdi32.dll", "EqualRgn", "hh", 'w')
FWD16(GDI, 75, GetBkColor, "w", "gdi32.dll", "GetBkColor", "h", 'l')
FWD16(GDI, 76, GetBkMode, "w", "gdi32.dll", "GetBkMode", "h", 'w')
FWD16(GDI, 81, GetMapMode, "w", "gdi32.dll", "GetMapMode", "h", 'w')
FWD16(GDI, 83, GetPixel, "wss", "gdi32.dll", "GetPixel", "hss", 'l')
FWD16(GDI, 84, GetPolyFillMode, "w", "gdi32.dll", "GetPolyFillMode", "h", 'w')
FWD16(GDI, 85, GetROP2, "w", "gdi32.dll", "GetROP2", "h", 'w')
FWD16(GDI, 87, GetStockObject, "w", "gdi32.dll", "GetStockObject", "w", 'h')
FWD16(GDI, 88, GetStretchBltMode, "w", "gdi32.dll", "GetStretchBltMode", "h", 'w')
FWD16(GDI, 89, GetTextCharacterExtra, "w", "gdi32.dll", "GetTextCharacterExtra", "h", 'w')
FWD16(GDI, 90, GetTextColor, "w", "gdi32.dll", "GetTextColor", "h", 'l')
FWD16(GDI, 101, OffsetRgn, "wss", "gdi32.dll", "OffsetRgn", "hss", 'w')
FWD16(GDI, 103, PtVisible, "wss", "gdi32.dll", "PtVisible", "hss", 'w')
FWD16(GDI, 150, UnrealizeObject, "w", "gdi32.dll", "UnrealizeObject", "h", 'w')
FWD16(GDI, 154, GetNearestColor, "wl", "gdi32.dll", "GetNearestColor", "hl", 'l')
FWD16(GDI, 156, CreateDiscardableBitmap, "wss", "gdi32.dll", "CreateDiscardableBitmap", "hss", 'h')
FWD16(GDI, 161, PtInRegion, "wss", "gdi32.dll", "PtInRegion", "hss", 'w')
FWD16(GDI, 348, Chord, "wssssssss", "gdi32.dll", "Chord", "hssssssss", 'w')
FWD16(GDI, 345, GetTextAlign, "w", "gdi32.dll", "GetTextAlign", "h", 'w')
FWD16(GDI, 346, SetTextAlign, "ww", "gdi32.dll", "SetTextAlign", "hw", 'w')
FWD16(GDI, 349, SetMapperFlags, "wl", "gdi32.dll", "SetMapperFlags", "hl", 'l')
FWD16(GDI, 360, CreatePalette, "p", "gdi32.dll", "CreatePalette", "p", 'h')
FWD16(GDI, 363, GetPaletteEntries, "wwwp", "gdi32.dll", "GetPaletteEntries", "hwwp", 'w')
FWD16(GDI, 364, SetPaletteEntries, "wwwp", "gdi32.dll", "SetPaletteEntries", "hwwp", 'w')
FWD16(GDI, 366, UpdateColors, "w", "gdi32.dll", "UpdateColors", "h", 'w')
FWD16(GDI, 367, AnimatePalette, "wwwp", "gdi32.dll", "AnimatePalette", "hwwp", 'w')
FWD16(GDI, 368, ResizePalette, "ww", "gdi32.dll", "ResizePalette", "hw", 'w')
FWD16(GDI, 370, GetNearestPaletteIndex, "wl", "gdi32.dll", "GetNearestPaletteIndex", "hl", 'w')
FWD16(GDI, 372, ExtFloodFill, "wsslw", "gdi32.dll", "ExtFloodFill", "hsslw", 'w')
FWD16(GDI, 373, SetSystemPaletteUse, "ww", "gdi32.dll", "SetSystemPaletteUse", "hw", 'w')
FWD16(GDI, 374, GetSystemPaletteUse, "w", "gdi32.dll", "GetSystemPaletteUse", "h", 'w')
FWD16(GDI, 375, GetSystemPaletteEntries, "wwwp", "gdi32.dll", "GetSystemPaletteEntries", "hwwp", 'w')
FWD16(GDI, 378, EndDoc, "w", "gdi32.dll", "EndDoc", "h", 'w')
FWD16(GDI, 379, StartPage, "w", "gdi32.dll", "StartPage", "h", 'w')
FWD16(GDI, 380, EndPage, "w", "gdi32.dll", "EndPage", "h", 'w')
FWD16(GDI, 382, AbortDoc, "w", "gdi32.dll", "AbortDoc", "h", 'w')
FWD16(GDI, 508, ExtSelectClipRgn, "www", "gdi32.dll", "ExtSelectClipRgn", "hhw", 'w')
FWD16(GDI, 511, AbortPath, "w", "gdi32.dll", "AbortPath", "h", 'w')
FWD16(GDI, 512, BeginPath, "w", "gdi32.dll", "BeginPath", "h", 'w')
FWD16(GDI, 513, CloseFigure, "w", "gdi32.dll", "CloseFigure", "h", 'w')
FWD16(GDI, 514, EndPath, "w", "gdi32.dll", "EndPath", "h", 'w')
FWD16(GDI, 515, FillPath, "w", "gdi32.dll", "FillPath", "h", 'w')
FWD16(GDI, 516, FlattenPath, "w", "gdi32.dll", "FlattenPath", "h", 'w')
FWD16(GDI, 518, PathToRegion, "w", "gdi32.dll", "PathToRegion", "h", 'h')
FWD16(GDI, 519, SelectClipPath, "ww", "gdi32.dll", "SelectClipPath", "hw", 'w')
FWD16(GDI, 520, StrokeAndFillPath, "w", "gdi32.dll", "StrokeAndFillPath", "h", 'w')
FWD16(GDI, 521, StrokePath, "w", "gdi32.dll", "StrokePath", "h", 'w')
FWD16(GDI, 522, WidenPath, "w", "gdi32.dll", "WidenPath", "h", 'w')
FWD16(GDI, 524, GetArcDirection, "w", "gdi32.dll", "GetArcDirection", "h", 'w')
FWD16(GDI, 525, SetArcDirection, "ww", "gdi32.dll", "SetArcDirection", "hw", 'w')
FWD16(GDI, 529, CreateHalftonePalette, "w", "gdi32.dll", "CreateHalftonePalette", "h", 'h')
FWD16(GDI, 602, SetDIBColorTable, "wwwp", "gdi32.dll", "SetDIBColorTable", "hwwp", 'w')
FWD16(GDI, 603, GetDIBColorTable, "wwwp", "gdi32.dll", "GetDIBColorTable", "hwwp", 'w')
FWD16(GDI, 607, GetRegionData, "wlp", "gdi32.dll", "GetRegionData", "hlp", 'l')
FWD16(GDI, 612, GetTextCharset, "w", "gdi32.dll", "GetTextCharset", "h", 'w')
FWD16(GDI, 616, GetFontLanguageInfo, "w", "gdi32.dll", "GetFontLanguageInfo", "h", 'l')
FWD16(GDI, 1000, SetLayout, "wl", "gdi32.dll", "SetLayout", "hl", 'w')
FWD16(GDI, 311, GetFontData, "wllpl", "gdi32.dll", "GetFontData", "hllpl", 'l')
FWD16(GDI, 313, GetRasterizerCaps, "pw", "gdi32.dll", "GetRasterizerCaps", "pw", 'w')
FWD16(GDI, 310, CreateScalableFontResource, "wppp", "gdi32.dll", "CreateScalableFontResourceA", "wppp", 'w')

// ---------------- struct translation ----------------
namespace {
enum { LF16 = 50, LF32 = 60, TM16 = 31, TM32 = 56 };

void lf_up(u32 s, u32 d) { up16(s, d, 5); memcpy(MEM + d + 20, MEM + s + 10, 40); w8(d + 59, 0); }
void lf_dn(u32 s, u32 d) { dn16(s, d, 5); memcpy(MEM + d + 10, MEM + s + 20, 40); w8(d + 49, 0); }
void tm_dn(u32 s, u32 d) {
    dn16(s, d, 8);
    memcpy(MEM + d + 16, MEM + s + 48, 3);  // italic, underlined, struck out
    memcpy(MEM + d + 19, MEM + s + 44, 4);  // first, last, default, break
    memcpy(MEM + d + 23, MEM + s + 51, 2);  // pitch and family, charset
    dn16(s + 32, d + 25, 3);                // overhang, aspect x/y
}
void pen_dn(u32 s, u32 d) { dn16(s, d, 3); w32(d + 6, r32(s + 12)); }

// Original 16-bit hatch values of pattern brushes, for GetObject.
std::map<u32, u16> brush_hatch;
std::map<u32, u16> dib_sel;      // DIB section -> selector over its bits
std::map<u32, u32> dib_dc;       // CreateDC("DIB") -> bitmap over the caller's memory
std::map<u32, u32> abort_proc;
u32 primary_pal;

void brush_dn(u32 hb, u32 s, u32 d) {
    u32 st = r32(s), hatch = r32(s + 8);
    auto it = brush_hatch.find(hb);
    if (it != brush_hatch.end()) { hatch = it->second; if (st == 6) st = 5; }
    else if (st == 3) hatch = H16(hatch);
    w16(d, st); w32(d + 2, r32(s + 4)); w16(d + 6, hatch);
}

struct Rect32 : Buf {
    bool on;
    Rect32(u32 src) : Buf(16), on(src != 0) { if (src) up16(src, p, 4); }
    operator u32() const { return on ? p : 0; }
};
struct Ints : Buf {
    Ints(u32 src, int n) : Buf(4 * std::max(n, 1)) { if (src && n > 0) up16(src, p, n); }
};

// ---------------- DIB helpers ----------------
u32 dib_bytes(u32 bi, int lines = -1) {
    gdi::DibInfo i;
    if (!bi || !gdi::dib_parse(bi, 0, i) || i.bpp <= 0 || i.bpp > 32) return 0;
    if (i.comp == 1 || i.comp == 2) return std::min<u32>(i.size, 64u << 20);
    u64 n = u64(gdi::dib_stride(i.w, i.bpp)) * (lines < 0 ? i.h : std::min(lines, i.h));
    return n > (256u << 20) ? 0 : u32(n);
}
// DIB_PAL_INDICES (2): the bits index the logical palette directly.
struct DibHdr {
    u32 p, usage; Buf* tmp = nullptr;
    DibHdr(u32 bi, u32 u) : p(bi), usage(u) {
        if (u != 2 || !bi) return;
        gdi::DibInfo i;
        if (!gdi::dib_parse(bi, 1, i)) return;
        u32 hs = i.tab - bi;
        tmp = new Buf(hs + 512);
        memcpy(MEM + tmp->p, MEM + bi, hs);
        int n = i.bpp > 0 && i.bpp <= 8 ? 1 << i.bpp : 0;
        if (!i.core) w32(tmp->p + 32, 0);
        for (int k = 0; k < n; k++) w16(tmp->p + hs + 2 * k, k);
        p = tmp->p; usage = 1;
    }
    ~DibHdr() { delete tmp; }
};
u32 ddb_bytes(int w, int hh, int planes, int bpp) {
    int t = planes * bpp;
    if (w <= 0 || hh <= 0 || t <= 0 || t > 32) return 0;
    t = t == 1 ? 1 : t <= 4 ? 4 : t <= 8 ? 8 : t <= 16 ? 16 : t <= 24 ? 24 : 32;
    return u32(gdi::ddb_stride(w, t)) * hh;
}

u32 dib_brush(u16 hm, u32 usage) {
    u32 p = gmem_lin(hm);
    if (!p) return 0;
    u32 b = G("CreateDIBPatternBrushPt", p, usage & 0xffff);
    if (b) brush_hatch[b] = hm;
    return b;
}

u32 create_dc(const char* fn, const A16& a) {
    std::string drv = lower(gstr(a[0]));
    if (drv.size() > 4 && drv.ends_with(".drv")) drv.resize(drv.size() - 4);
    if ((drv == "dib" || drv == "dirdib" || drv == "dib.drv") && a[3]) {
        gdi::init();
        gdi::DibInfo i;
        if (!gdi::dib_parse(a[3], 0, i) || i.comp == 1 || i.comp == 2) return 0;
        bool bf = i.comp == 3;
        gdi::Bitmap* b = gdi::bmp_new(i.w, i.h, i.bpp, true, i.topdown, bf ? i.masks[0] : 0, bf ? i.masks[1] : 0, bf ? i.masks[2] : 0, i.bits);
        if (!b) return 0;
        if (i.bpp <= 8) {
            u32 c[256] = {};
            bool raw = !i.core && !r32(a[3] + 32);
            for (int k = 0; k < i.ncol; k++) c[k] = raw ? k * 0x010101u : r32(i.tab + (i.core ? 3 : 4) * k) & 0xffffff;
            b->set_pal(c, i.ncol);
        }
        if (!i.core) memcpy(b->bmih, MEM + a[3], 40);
        u32 hb = gdi::obj_add(b), dc = G("CreateCompatibleDC", 0);
        G("SelectObject", dc, hb);
        dib_dc[dc] = hb;
        return H16(dc);
    }
    if (drv == "display" || drv == "vga" || drv == "svga" || drv == "vga256" || drv == "svga256") {
        Str s("DISPLAY");
        return H16(G(fn, s.p, 0, 0, 0));
    }
    return H16(G(fn, a[0], a[1], a[2], 0));
}

void forget(u32 o) {
    if (auto it = dib_sel.find(o); it != dib_sel.end()) { seg_free(it->second); dib_sel.erase(it); }
    brush_hatch.erase(o);
    if (o == primary_pal) primary_pal = 0;
}
u32 delete_dc(u32 dc) {
    u32 r = G("DeleteDC", dc);
    if (!r) return 0;
    if (auto it = dib_dc.find(dc); it != dib_dc.end()) { G("DeleteObject", it->second); dib_dc.erase(it); }
    abort_proc.erase(dc);
    if (!gdi::obj_get(dc)) h16_drop(dc);
    return 1;
}
u32 delete_obj(u32 o) {
    gdi::init();
    gdi::Obj* ob = gdi::obj_get(o);
    if (ob && ob->type == gdi::T_DC && dib_dc.count(o)) return delete_dc(o);
    bool stock = !ob || ob->stock;
    if (!stock) forget(o);
    u32 r = G("DeleteObject", o);
    if (r && !stock && !gdi::obj_get(o)) h16_drop(o);
    return u16(r);
}
}  // namespace

// ---------------- objects and DCs ----------------
G16(45, SelectObject, "ww") {
    u32 o = H(a[1]), r = G("SelectObject", H(a[0]), o);
    if (!r) return 0;
    gdi::Obj* ob = gdi::obj_get(o);
    return ob && ob->type == gdi::T_RGN ? u16(r) : H16(r);
}
G16(53, CreateDC, "pppp") { return create_dc("CreateDCA", a); }
G16(153, CreateIC, "pppp") { return create_dc("CreateICA", a); }
G16(376, ResetDC, "wp") { return H16(G("ResetDCA", H(a[0]), 0)); }
G16(68, DeleteDC, "w") { return delete_dc(H(a[0])); }
G16(69, DeleteObject, "w") { return delete_obj(H(a[0])); }
G16(605, SysDeleteObject, "w") { return delete_obj(H(a[0])); }
G16(80, GetDeviceCaps, "ws") {
    u32 r = u16(G("GetDeviceCaps", H(a[0]), a.s(1)));
    if (a.s(1) == 24 && r == 0xffff) r = 2048;  // some programs take -1 colors for a monochrome screen
    return r;
}
G16(82, GetObject, "wsp") {
    u32 o = H(a[0]), out = a[2]; int n = a.s(1);
    u32 t = G("GetObjectType", o);
    if (!t && o >= 1 && o <= 31) t = 2;
    Buf s(128), d(64);
    int sz;
    switch (t) {
    case 1: case 11: sz = 10; break;
    case 2: sz = 8; break;
    case 5: return u16(G("GetObjectA", o, std::max(n, 0), out));
    case 6: sz = LF16; break;
    case 7: sz = 14; break;
    default: return 0;
    }
    if (!out) return sz;
    if (n <= 0 || !G("GetObjectA", o, 84, s.p)) return 0;
    switch (t) {
    case 1: pen_dn(s, d); break;
    case 11: w16(d, r32(s)); w16(d + 2, r32(s + 4)); w32(d + 6, r32(s + 12)); break;
    case 2: brush_dn(o, s, d); break;
    case 6: lf_dn(s, d); break;
    case 7:
        dn16(s, d, 4); w8(d + 8, r16(s + 16)); w8(d + 9, r16(s + 18));
        if (auto it = dib_sel.find(o); it != dib_sel.end()) {
            w16(d + 6, gdi::dib_stride(r32(s + 4), r16(s + 18)));
            w32(d + 10, mkseg(it->second, 0));
        }
        break;
    }
    n = std::min(n, sz);
    memcpy(MEM + out, MEM + d.p, n);
    return n;
}
G16(462, IsGDIObject, "w") {
    static const u8 m[] = {0, 1, 2, 7, 9, 4, 3, 5, 6, 10, 7, 1, 9, 12, 0};
    u32 t = G("GetObjectType", H(a[0]));
    return t < sizeof m ? m[t] : 0;
}
G16(411, GetCurLogFont, "w") { return H16(G("GetCurrentObject", H(a[0]), 6)); }
G16(461, SetObjectOwner, "ww") { return 0; }
G16(463, MakeObjectPrivate, "ww") { return 0; }
G16(604, SetSolidBrush, "wl") {
    gdi::Brush* b = gdi::as<gdi::Brush>(H(a[0]));
    if (!b || b->stock || b->style) return 0;
    b->color = a[1]; return 1;
}
G16(5, SetRelAbs, "ww") { return 1; }
G16(86, GetRelAbs, "w") { return 1; }

G16(57, CreateFontIndirect, "p") {
    if (!a[0]) return 0;
    Buf b(LF32); lf_up(a[0], b);
    return H16(G("CreateFontIndirectA", b.p));
}
G16(62, CreatePenIndirect, "p") {
    u32 p = a[0];
    if (!p || r16(p) > 6) return 0;
    Buf b(16); up16(p, b, 3); w32(b + 12, r32(p + 6));
    return H16(G("CreatePenIndirect", b.p));
}
G16(50, CreateBrushIndirect, "p") {
    u32 p = a[0];
    if (!p) return 0;
    u32 st = r16(p), c = r32(p + 2); u16 hatch = r16(p + 6);
    if (st == 5 || st == 8) return H16(dib_brush(hatch, c));
    Buf b(12);
    w32(b, st); w32(b + 4, c); w32(b + 8, st == 3 ? H(hatch) : u32(s32(s16(hatch))));
    return H16(G("CreateBrushIndirect", b.p));
}
G16(445, CreateDIBPatternBrush, "ww") { return H16(dib_brush(a[0], a[1])); }

// ---------------- mapping: packed POINT/SIZE results ----------------
#define PTSET(ord, name) G16(ord, name, "wss") { Buf b(8); return G(#name "Ex", H(a[0]), a.s(1), a.s(2), b.p) ? pack_at(b) : 0; }
#define PTSCALE(ord, name) G16(ord, name, "wssss") { Buf b(8); return G(#name "Ex", H(a[0]), a.s(1), a.s(2), a.s(3), a.s(4), b.p) ? pack_at(b) : 0; }
#define PTGET(ord, name) G16(ord, name, "w") { Buf b(8); return G(#name "Ex", H(a[0]), b.p) ? pack_at(b) : 0; }
#define PTGETEX(ord, name) G16(ord, name, "wp") { Buf b(8); if (!a[1] || !G(#name, H(a[0]), b.p)) return 0; dn16(b, a[1], 2); return 1; }
#define PTSETEX(ord, name) G16(ord, name, "wssp") { Buf b(8); u32 r = G(#name, H(a[0]), a.s(1), a.s(2), b.p); if (r && a[3]) dn16(b, a[3], 2); return u16(r); }
#define PTSCALEEX(ord, name) G16(ord, name, "wssssp") { Buf b(8); u32 r = G(#name, H(a[0]), a.s(1), a.s(2), a.s(3), a.s(4), b.p); if (r && a[5]) dn16(b, a[5], 2); return u16(r); }
PTSET(11, SetWindowOrg) PTSET(12, SetWindowExt) PTSET(13, SetViewportOrg) PTSET(14, SetViewportExt)
PTSET(15, OffsetWindowOrg) PTSET(17, OffsetViewportOrg) PTSET(20, MoveTo) PTSET(148, SetBrushOrg) PTSET(163, SetBitmapDimension)
PTSCALE(16, ScaleWindowExt) PTSCALE(18, ScaleViewportExt)
PTGET(78, GetCurrentPosition) PTGET(79, GetDCOrg) PTGET(94, GetViewportExt) PTGET(95, GetViewportOrg)
PTGET(96, GetWindowExt) PTGET(97, GetWindowOrg) PTGET(149, GetBrushOrg) PTGET(162, GetBitmapDimension) PTGET(353, GetAspectRatioFilter)
PTGETEX(468, GetBitmapDimensionEx) PTGETEX(469, GetBrushOrgEx) PTGETEX(470, GetCurrentPositionEx) PTGETEX(472, GetViewportExtEx)
PTGETEX(473, GetViewportOrgEx) PTGETEX(474, GetWindowExtEx) PTGETEX(475, GetWindowOrgEx) PTGETEX(486, GetAspectRatioFilterEx)
PTSETEX(476, OffsetViewportOrgEx) PTSETEX(477, OffsetWindowOrgEx) PTSETEX(478, SetBitmapDimensionEx) PTSETEX(479, SetViewportExtEx)
PTSETEX(480, SetViewportOrgEx) PTSETEX(481, SetWindowExtEx) PTSETEX(482, SetWindowOrgEx) PTSETEX(483, MoveToEx)
PTSCALEEX(484, ScaleViewportExtEx) PTSCALEEX(485, ScaleWindowExtEx)

static u32 xform(const char* fn, const A16& a) {
    int n = a.s(2);
    if (!a[1] || n < 0) return 0;
    Ints v(a[1], 2 * n);
    u32 r = G(fn, H(a[0]), v.p, n);
    if (r) dn16(v, a[1], 2 * n);
    return u16(r);
}
G16(67, DPtoLP, "wps") { return xform("DPtoLP", a); }
G16(99, LPtoDP, "wps") { return xform("LPtoDP", a); }
G16(117, SetDCOrg, "wss") {
    gdi::DC* d = gdi::dc_get(H(a[0]));
    if (!d) return 0;
    u32 o = pack(d->ox, d->oy);
    d->ox = a.s(1); d->oy = a.s(2); d->dirty_clip();
    return o;
}

// ---------------- shapes and regions ----------------
#define POLY(ord, name) G16(ord, name, "wps") { int n = a.s(2); if (!a[1] || n <= 0) return 0; Ints v(a[1], 2 * n); return u16(G(#name, H(a[0]), v.p, n)); }
POLY(36, Polygon) POLY(37, Polyline) POLY(502, PolyBezier) POLY(503, PolyBezierTo)
static int poly_total(u32 c, int n) {
    if (!c || n <= 0) return -1;
    int t = 0;
    for (int i = 0; i < n; i++) { int k = S(c + 2 * i); if (k < 0) return -1; t += k; }
    return t;
}
G16(450, PolyPolygon, "wpps") {
    int t = poly_total(a[2], a.s(3));
    if (t <= 0 || !a[1]) return 0;
    Ints v(a[1], 2 * t), c(a[2], a.s(3));
    return u16(G("PolyPolygon", H(a[0]), v.p, c.p, a.s(3)));
}
G16(451, CreatePolyPolygonRgn, "ppsw") {
    int t = poly_total(a[1], a.s(2));
    if (t <= 0 || !a[0]) return 0;
    Ints v(a[0], 2 * t), c(a[1], a.s(2));
    return H16(G("CreatePolyPolygonRgn", v.p, c.p, a.s(2), a[3]));
}
G16(63, CreatePolygonRgn, "psw") {
    int n = a.s(1);
    if (!a[0] || n <= 0) return 0;
    Ints v(a[0], 2 * n);
    return H16(G("CreatePolygonRgn", v.p, n, a[2]));
}
G16(64, CreateRectRgn, "ssss") {
    if (a.s(0) >= a.s(2)) return H16(G("CreateRectRgn", 0, 0, 0, 0));
    return H16(G("CreateRectRgn", a.s(0), a.s(1), a.s(2), a.s(3)));
}
G16(172, SetRectRgn, "wssss") {
    if (a.s(1) >= a.s(3)) return u16(G("SetRectRgn", H(a[0]), 0, 0, 0, 0));
    return u16(G("SetRectRgn", H(a[0]), a.s(1), a.s(2), a.s(3), a.s(4)));
}
G16(444, CreateRoundRectRgn, "ssssss") {
    if (!a.s(4) || !a.s(5)) return w16_CreateRectRgn(a);
    return H16(G("CreateRoundRectRgn", a.s(0), a.s(1), a.s(2), a.s(3), a.s(4), a.s(5)));
}
G16(65, CreateRectRgnIndirect, "p") { Rect32 r(a[0]); return H16(G("CreateRectRgnIndirect", u32(r))); }
G16(55, CreateEllipticRgnIndirect, "p") { Rect32 r(a[0]); return H16(G("CreateEllipticRgnIndirect", u32(r))); }
#define RCIN(ord, name, fn) G16(ord, name, "wp") { Rect32 r(a[1]); return u16(G(fn, H(a[0]), u32(r))); }
RCIN(104, RectVisibleOld, "RectVisible") RCIN(465, RectVisible, "RectVisible")
RCIN(181, RectInRegionOld, "RectInRegion") RCIN(466, RectInRegion, "RectInRegion")
#define RCOUT(ord, name) G16(ord, name, "wp") { if (!a[1]) return 0; Buf b(16); u32 r = G(#name, H(a[0]), b.p); if (r) dn16(b, a[1], 4); return u16(r); }
RCOUT(77, GetClipBox) RCOUT(134, GetRgnBox)
G16(193, SetBoundsRect, "wpw") { Rect32 r(a[1]); return u16(G("SetBoundsRect", H(a[0]), u32(r), a[2])); }
G16(194, GetBoundsRect, "wpw") { Buf b(16); u32 r = G("GetBoundsRect", H(a[0]), b.p, a[2]); if (a[1]) dn16(b, a[1], 4); return u16(r); }
G16(173, GetClipRgn, "w") {
    static u32 rg;
    if (!rg) rg = G("CreateRectRgn", 0, 0, 0, 0);
    return G("GetClipRgn", H(a[0]), rg) == 1 ? H16(rg) : 0;
}
G16(131, InquireVisRgn, "w") {
    static u32 rg;
    if (!rg) rg = G("CreateRectRgn", 0, 0, 0, 0);
    G("GetRandomRgn", H(a[0]), rg, 4);
    return H16(rg);
}
G16(517, GetPath, "wpps") {
    int n = a.s(3);
    if (!a[1] || n <= 0) return u16(G("GetPath", H(a[0]), 0, 0, 0));
    Buf b(8 * n);
    s32 r = G("GetPath", H(a[0]), b.p, a[2], n);
    if (r > 0) dn16(b, a[1], 2 * r);
    return u16(r);
}
G16(100, LineDDA, "ssssSl") {
    int x = a.s(0), y = a.s(1), dx = a.s(2) - x, dy = a.s(3) - y;
    int n = std::max(abs(dx), abs(dy));
    if (!a[4]) return 0;
    for (int i = 0; i < n; i++) cb16(a[4], "wwl", u16(x + int(lround(double(dx) * i / n))), u16(y + int(lround(double(dy) * i / n))), a[5]);
    return 1;
}
G16(400, FastWindowFrame, "wpssl") {
    if (!a[1]) return 0;
    u32 dc = H(a[0]); int l = S(a[1]), t = S(a[1] + 2), r = S(a[1] + 4), b = S(a[1] + 6), w = a.s(2), hh = a.s(3);
    u32 o = G("SelectObject", dc, G("GetStockObject", 2));
    G("PatBlt", dc, l, t, r - l - w, hh, a[4]);
    G("PatBlt", dc, l, t + hh, w, b - t - hh, a[4]);
    G("PatBlt", dc, l + w, b - 1, r - l - w, -hh, a[4]);
    G("PatBlt", dc, r - 1, t, -w, b - t - hh, a[4]);
    G("SelectObject", dc, o);
    return 1;
}

// ---------------- bitmaps and DIBs ----------------
static u32 create_bitmap(int w, int hh, int planes, int bpp, u32 bits) {
    planes &= 0xff; bpp &= 0xff;
    Huge m(bits, bits ? ddb_bytes(w, hh, planes, bpp) : 0);
    return H16(G("CreateBitmap", w, hh, planes, bpp, m.p));
}
G16(48, CreateBitmap, "sswwS") { return create_bitmap(a.s(0), a.s(1), a[2], a[3], a[4]); }
G16(407, CreateUserBitmap, "sswwS") { return create_bitmap(a.s(0), a.s(1), a[2], a[3], a[4]); }
G16(49, CreateBitmapIndirect, "p") {
    u32 p = a[0];
    return p ? create_bitmap(S(p + 2), S(p + 4), r8(p + 8), r8(p + 9), r32(p + 10)) : 0;
}
G16(409, CreateUserDiscardableBitmap, "wss") {
    gdi::init();
    gdi::Bitmap* b = gdi::bmp_compat(a.s(1), a.s(2));
    return b ? H16(gdi::obj_add(b)) : 0;
}
static u32 bitmap_bits(const A16& a, bool set) {
    u32 o = H(a[0]);
    gdi::Bitmap* b = gdi::as<gdi::Bitmap>(o);
    if (!b || a.i(1) < 0) return 0;
    u32 n = std::min<u32>(a[1], u32(gdi::ddb_stride(b->w, b->bpp)) * b->h);
    Huge m(a[2], n, !set);
    return G(set ? "SetBitmapBits" : "GetBitmapBits", o, a[1], m.p);
}
G16(74, GetBitmapBits, "wlS") { return bitmap_bits(a, false); }
G16(106, SetBitmapBits, "wlS") { return bitmap_bits(a, true); }

G16(439, StretchDIBits, "wssssssssSpwl") {
    DibHdr d(a[10], a[11]);
    Huge m(a[9], a[9] ? dib_bytes(a[10]) : 0);
    return u16(G("StretchDIBits", H(a[0]), a.s(1), a.s(2), a.s(3), a.s(4), a.s(5), a.s(6), a.s(7), a.s(8), m.p, d.p, d.usage, a[12]));
}
G16(443, SetDIBitsToDevice, "wsssssswwSpw") {
    DibHdr d(a[10], a[11]);
    Huge m(a[9], a[9] ? dib_bytes(a[10], a[8]) : 0);
    return u16(G("SetDIBitsToDevice", H(a[0]), a.s(1), a.s(2), a.s(3), a.s(4), a.s(5), a.s(6), a[7], a[8], m.p, d.p, d.usage));
}
G16(440, SetDIBits, "wwwwSpw") {
    DibHdr d(a[5], a[6]);
    Huge m(a[4], a[4] ? dib_bytes(a[5], a[3]) : 0);
    return u16(G("SetDIBits", H(a[0]), H(a[1]), a[2], a[3], m.p, d.p, d.usage));
}
G16(441, GetDIBits, "wwwwSpw") {
    u32 bm = H(a[1]), bi = a[5];
    u32 n = 0;
    if (a[4] && bi) {
        n = dib_bytes(bi, a[3]);
        if (!n) if (gdi::Bitmap* b = gdi::as<gdi::Bitmap>(bm)) n = u32(gdi::dib_stride(b->w, 32)) * std::min<u32>(a[3], b->h);
    }
    Huge m(a[4], n, true);
    return u16(G("GetDIBits", H(a[0]), bm, a[2], a[3], m.p, bi, a[6]));
}
G16(442, CreateDIBitmap, "wplSpw") {
    DibHdr d(a[4], a[5]);
    Huge m(a[3], a[3] && (a[2] & 4) ? dib_bytes(a[4]) : 0);
    return H16(G("CreateDIBitmap", H(a[0]), a[1], a[2], m.p, d.p, d.usage));
}
G16(489, CreateDIBSection, "wpwpll") {
    Buf b(4);
    u32 o = G("CreateDIBSection", H(a[0]), a[1], a[2], b.p, 0, 0);
    if (!o) return 0;
    u16 sel = seg_alloc(r32(b), dib_bytes(a[1]));
    if (!sel) { G("DeleteObject", o); return 0; }
    dib_sel[o] = sel;
    if (a[3]) w32(a[3], mkseg(sel, 0));
    return H16(o);
}

// ---------------- palettes ----------------
G16(361, GDISelectPalette, "www") {
    u32 p = H(a[1]), r = G("SelectPalette", H(a[0]), p, a[2]);
    if (r && !a[2]) primary_pal = p;
    return H16(r);
}
G16(362, GDIRealizePalette, "w") { return u16(G("RealizePalette", H(a[0]))); }
G16(365, RealizeDefaultPalette, "w") { return u16(G("RealizePalette", H(a[0]))); }
G16(412, IsDCCurrentPalette, "w") {
    u32 p = G("GetCurrentObject", H(a[0]), 5);
    return p && (p == primary_pal || (gdi::g_fgpal && gdi::g_fgpal->h == p));
}
G16(606, SetMagicColors, "wlw") { return 0; }

// ---------------- text ----------------
G16(33, TextOut, "wssps") { return u16(G("TextOutA", H(a[0]), a.s(1), a.s(2), a[3], a.s(4))); }
G16(351, ExtTextOut, "wsswppsp") {
    int n = a.s(6);
    Rect32 r(a[4]);
    Ints dx(a[7], a[7] ? n : 0);
    return u16(G("ExtTextOutA", H(a[0]), a.s(1), a.s(2), a[3] & 0x16, u32(r), a[5], n, a[7] ? dx.p : 0));
}
G16(91, GetTextExtent, "wps") {
    Buf b(8);
    return G("GetTextExtentPoint32A", H(a[0]), a[1], a.s(2), b.p) ? pack_at(b) : 0;
}
G16(471, GetTextExtentPoint, "wpsp") {
    Buf b(8);
    if (!a[3] || !G("GetTextExtentPoint32A", H(a[0]), a[1], a.s(2), b.p)) return 0;
    dn16(b, a[3], 2); return 1;
}
G16(92, GetTextFace, "wsp") {
    u32 r = G("GetTextFaceA", H(a[0]), a.s(1), a[2]);
    return r ? r - 1 : 0;  // Win16 does not count the terminator
}
G16(93, GetTextMetrics, "wp") {
    Buf b(TM32);
    if (!a[1] || !G("GetTextMetricsA", H(a[0]), b.p)) return 0;
    tm_dn(b, a[1]); return 1;
}
G16(350, GetCharWidth, "wwwp") {
    if (!a[3] || a[2] < a[1]) return 0;
    int n = a[2] - a[1] + 1; Buf b(4 * n);
    if (!G("GetCharWidth32A", H(a[0]), a[1], a[2], b.p)) return 0;
    dn16(b, a[3], n); return 1;
}
G16(307, GetCharABCWidths, "wwwp") {
    if (!a[3] || a[2] < a[1]) return 0;
    int n = a[2] - a[1] + 1; Buf b(12 * n);
    if (!G("GetCharABCWidthsA", H(a[0]), a[1], a[2], b.p)) return 0;
    dn16(b, a[3], 3 * n); return 1;
}
G16(332, GetKerningPairs, "wsp") {
    int n = a.s(1);
    if (n <= 0 || !a[2]) return u16(G("GetKerningPairsA", H(a[0]), 0, 0));
    Buf b(8 * n);
    int r = std::min<int>(G("GetKerningPairsA", H(a[0]), n, b.p), n);
    for (int i = 0; i < r; i++) { w32(a[2] + 6 * i, r32(b + 8 * i)); w16(a[2] + 6 * i + 4, r32(b + 8 * i + 4)); }
    return r;
}
G16(309, GetGlyphOutline, "wwwplpp") {
    Buf b(20);
    u32 r = G("GetGlyphOutlineA", H(a[0]), a[1], a[2], b.p, a[4], a[5], a[6]);
    if (r != 0xffffffff && a[3]) { dn16(b, a[3], 4); w32(a[3] + 8, r32(b + 16)); }
    return r;
}
G16(308, GetOutlineTextMetrics, "wwp") {
    u32 dc = H(a[0]), n = G("GetOutlineTextMetricsA", dc, 0, 0);
    if (n < 212) return 0;
    Buf s(n); G("GetOutlineTextMetricsA", dc, n, s.p);
    u32 strs = n - 212, sz = 114 + strs;
    if (!a[2]) return sz;
    Buf d(sz);
    w16(d, sz); tm_dn(s + 4, d + 2);
    memcpy(MEM + d.p + 34, MEM + s.p + 61, 10);
    dn16(s + 72, d + 44, 31);  // fsSelection .. underscore position
    for (int i = 0; i < 4; i++) w16(d + 106 + 2 * i, r32(s + 196 + 4 * i) - 212 + 114);
    memcpy(MEM + d.p + 114, MEM + s.p + 212, strs);
    u32 k = std::min(sz, a[1]);
    memcpy(MEM + a[2], MEM + d.p, k);
    return k;
}

// ---------------- enumeration callbacks ----------------
namespace {
struct EnumCtx { u32 proc, lp; Tmp16 lf, tm; };
std::vector<EnumCtx*> enum_stack;
u32 enum_thunk() {
    static u32 t;
    if (!t) t = thunk32("EnumFonts16", 4, [](const Args& a) -> u32 {
        EnumCtx& c = *enum_stack[a[3]];
        memset(MEM + c.lf.lin, 0, 192); memset(MEM + c.tm.lin, 0, 80);
        lf_dn(a[0], c.lf.lin);
        memcpy(MEM + c.lf.lin + LF16, MEM + a[0] + LF32, 128);  // full name, style, script
        tm_dn(a[1], c.tm.lin);
        w32(c.tm.lin + 31, r32(a[1] + 56));
        dn16(a[1] + 60, c.tm.lin + 35, 3);
        memcpy(MEM + c.tm.lin + 41, MEM + a[1] + 72, 24);
        return u16(cb16(c.proc, "llwl", c.lf.seg, c.tm.seg, a[2], c.lp));
    });
    return t;
}
template <class F> u32 with_enum(u32 proc, u32 lp, F f) {
    if (!proc) return 0;
    EnumCtx c{proc, lp, tmp16(192), tmp16(80)};
    u32 id = enum_stack.size();
    enum_stack.push_back(&c);
    u32 r = f(enum_thunk(), id);
    enum_stack.resize(id);
    return u16(r);
}
}  // namespace
G16(70, EnumFonts, "wpSl") { return with_enum(a[2], a[3], [&](u32 t, u32 id) { return G("EnumFontsA", H(a[0]), a[1], t, id); }); }
G16(330, EnumFontFamilies, "wpSl") {
    if (a[1] && !r8(a[1])) return 1;
    return with_enum(a[2], a[3], [&](u32 t, u32 id) { return G("EnumFontFamiliesA", H(a[0]), a[1], t, id); });
}
G16(613, EnumFontFamiliesEx, "wpSll") {
    Buf b(LF32);
    if (a[1]) lf_up(a[1], b); else w8(b + 23, 1);
    return with_enum(a[2], a[3], [&](u32 t, u32 id) { return G("EnumFontFamiliesExA", H(a[0]), b.p, t, id, 0); });
}
G16(71, EnumObjects, "wwSl") {
    if (!a[2] || (a[1] != 1 && a[1] != 2)) return 0;
    Tmp16 t = tmp16(16);
    u32 r = 1;
    for (int i = 0; i < 16 && r; i++) {
        u32 c = gdi::swap_rb(gdi::vga16()[i]);
        memset(MEM + t.lin, 0, 16);
        if (a[1] == 1) { w16(t.lin + 2, 1); w32(t.lin + 6, c); } else w32(t.lin + 2, c);
        r = u16(cb16(a[2], "ll", t.seg, a[3]));
    }
    return r;
}

// ---------------- font resources ----------------
namespace {
bool exists(const std::string& p) { VEntry e; return vfs_stat(p, e) && !e.dir; }
std::string dir_of(const std::string& p) { size_t k = p.find_last_of("\\/"); return k == std::string::npos ? "" : p.substr(0, k + 1); }
std::string exe_dir() { return dir_of(vfs_full(cfg.exe)); }
// Compressed install media: NAME.TT_ in SZDD format.
bool unszdd(const std::vector<u8>& in, std::vector<u8>& out) {
    if (in.size() < 14 || memcmp(in.data(), "SZDD\x88\xf0\x27\x33", 8)) return false;
    u8 win[4096]; memset(win, ' ', sizeof win);
    int pos = 4096 - 16; size_t i = 14;
    u32 want; memcpy(&want, &in[10], 4);
    if (want > (64u << 20)) return false;
    out.clear(); out.reserve(want);
    auto put = [&](u8 c) { out.push_back(c); win[pos] = c; pos = (pos + 1) & 4095; };
    while (i < in.size() && out.size() < want) {
        u8 m = in[i++];
        for (int b = 0; b < 8 && i < in.size(); b++, m >>= 1) {
            if (m & 1) put(in[i++]);
            else {
                if (i + 1 >= in.size()) break;
                int o = in[i] | (in[i + 1] & 0xf0) << 4, l = (in[i + 1] & 15) + 3; i += 2;
                while (l--) put(win[o++ & 4095]);
            }
        }
    }
    return !out.empty();
}
u32 add_mem(const std::vector<u8>& d) {
    Buf b(d.size()), n(4);
    memcpy(MEM + b.p, d.data(), d.size());
    return G("AddFontMemResourceEx", b.p, d.size(), 0, n.p) ? r32(n) : 0;
}
std::map<std::string, u32> added;
u32 add_font_file(const std::string& name, const std::string& near_ = "", int depth = 0) {
    std::string path;
    std::vector<std::string> tries = {name};
    if (!near_.empty()) tries.push_back(near_ + name);
    tries.push_back("C:\\WINDOWS\\FONTS\\" + name); tries.push_back("C:\\WINDOWS\\SYSTEM\\" + name);
    tries.push_back(exe_dir() + name);
    for (auto& t : tries) if (exists(t)) { path = t; break; }
    std::string key = lower(path.empty() ? name : path);
    if (auto it = added.find(key); it != added.end()) return it->second;
    u32 r = 0;
    if (path.empty()) {
        for (auto t : tries) {
            if (t.empty()) continue;
            t.back() = '_';
            std::vector<u8> in, out;
            if (exists(t) && vfs_load(t, in) && unszdd(in, out)) { r = add_mem(out); break; }
        }
    } else if (key.ends_with(".fot") && !depth) {
        std::vector<u8> d;
        if (vfs_load(path, d)) {
            std::string s(d.begin(), d.end()); size_t k = lower(s).find(".ttf");
            if (k != std::string::npos) {
                size_t b = k; while (b > 0 && u8(s[b - 1]) >= 32 && u8(s[b - 1]) < 127) b--;
                r = add_font_file(s.substr(b, k + 4 - b), dir_of(path), 1);
            }
        }
    } else { Str s(path); r = G("AddFontResourceA", s.p); }
    if (r) added[key] = r;
    return r;
}
}  // namespace
G16(119, AddFontResource, "P") {
    if (!(a[0] >> 16)) {  // a module handle holding RT_FONT resources
        u16 mod = a[0] ? u16(a[0]) : w16_hinst();
        std::string key = "#" + std::to_string(mod);
        if (added.count(key)) return added[key];
        u32 n = 0, sz = 0;
        for (u32 id = 1, miss = 0; id < 256 && miss < 32; id++) {
            u32 p = res16(mod, 8, id, &sz);
            if (!p || !sz) { miss++; continue; }
            miss = 0; n += add_mem({MEM + p, MEM + p + sz});
        }
        if (n) added[key] = n;
        return n;
    }
    u32 p = lin16(a[0]);
    return p ? u16(add_font_file(gstr(p))) : 0;
}
G16(136, RemoveFontResource, "P") {
    if (!(a[0] >> 16)) return 1;
    return u16(G("RemoveFontResourceA", lin16(a[0])));
}

// ---------------- printing and escapes ----------------
static u32 start_doc(u32 dc, u32 p) {
    Buf b(20);
    w32(b, 20);
    if (p) {
        int n = S(p + 0);
        w32(b + 4, lin16(r32(p + 2))); w32(b + 8, lin16(r32(p + 6)));
        if (n >= 14) w32(b + 12, lin16(r32(p + 10)));
        if (n >= 18) w32(b + 16, r32(p + 14));
    }
    return u16(G("StartDocA", dc, b.p));
}
static u32 set_abort(u32 dc, u32 proc) {
    if (proc) abort_proc[dc] = proc; else abort_proc.erase(dc);
    return u16(G("SetAbortProc", dc, 0));
}
G16(377, StartDoc, "wp") { return start_doc(H(a[0]), a[1]); }
G16(381, SetAbortProc, "wS") { return set_abort(H(a[0]), a[1]); }
G16(155, QueryAbort, "ww") {
    auto it = abort_proc.find(H(a[0]));
    return it == abort_proc.end() ? 0 : u16(cb16(it->second, "ww", a[0], a[1]));
}
G16(38, Escape, "wswSp") {
    u32 dc = H(a[0]), in = a[3] ? lin16(a[3]) : 0, out = a[4];
    int esc = a.s(1), n = a.s(2);
    Buf i(64), o(64);
    switch (esc) {
    case 9: return set_abort(dc, a[3]);                       // SETABORTPROC
    case 10:                                                  // STARTDOC
        if (out) { u32 r = start_doc(dc, out); if (s16(r) > 0) r = u16(G("StartPage", dc)); return r; }
        break;
    case 7: case 8: case 28: case 31: case 33: case 38: case 39: case 4097: case 4099: case 4102: case 4104: case 4105: case 4106:
        if (in) w32(i, S(in));
        return u16(G("Escape", dc, esc, 4, i.p, out));
    case 12: case 13: case 14: {                              // GETPHYSPAGESIZE, GETPRINTINGOFFSET, GETSCALINGFACTOR
        s32 r = G("Escape", dc, esc, 0, 0, o.p);
        if (r > 0 && out) dn16(o, out, 2);
        return u16(r);
    }
    case 3: {                                                 // NEXTBAND
        s32 r = G("Escape", dc, esc, 0, 0, o.p);
        if (r > 0 && out) dn16(o, out, 4);
        return u16(r);
    }
    case 17: case 768: case 769: case 770: case 21: case 22: case 23: {
        if (in) w32(i, S(in));
        s32 r = G("Escape", dc, esc, 4, i.p, o.p);
        if (r > 0 && out) dn16(o, out, 1);
        return u16(r);
    }
    }
    return u16(G("Escape", dc, esc, std::max(n, 0), in, out));
}
namespace { std::map<std::string, std::vector<u8>> env; }
G16(132, SetEnvironment, "ppw") {
    std::string k = lower(gstr(a[0]));
    if (!a[1] || !a[2]) { env.erase(k); return 0xffff; }
    env[k].assign(MEM + a[1], MEM + a[1] + a[2]);
    return a[2];
}
G16(133, GetEnvironment, "ppw") {
    auto it = env.find(lower(gstr(a[0])));
    if (it == env.end() || !a[1]) return 0;
    u32 n = std::min<u32>(a[2], it->second.size());
    memcpy(MEM + a[1], it->second.data(), n);
    return n;
}
G16(240, OpenJob, "ppw") { return 0xffff; }
G16(241, WriteSpool, "wpw") { return 0xffff; }
G16(242, WriteDialog, "wpw") { return 0xffff; }
G16(243, CloseJob, "w") { return 0xffff; }
G16(244, DeleteJob, "ww") { return 0xffff; }
G16(246, StartSpoolPage, "w") { return 0xffff; }
G16(247, EndSpoolPage, "w") { return 0xffff; }

// ---------------- metafiles: a 16-bit metafile handle is a global block holding the bits ----------------
namespace {
u32 mf_new(const u8* d, u32 n) {
    u16 m = gmem_alloc(n, 0x2002);
    if (m) memcpy(MEM + gmem_lin(m), d, n);
    return m;
}
u32 mf_empty() {
    u16 v[12] = {1, 9, 0x300, 12, 0, 0, 3, 0, 0, 3, 0, 0};
    return mf_new((u8*)v, 24);
}
bool mf_ok(u32 m) {
    u32 p = gmem_lin(m);
    return p && (r16(p) == 1 || r16(p) == 2) && r16(p + 2) == 9 && (r16(p + 4) == 0x300 || r16(p + 4) == 0x100);
}
}  // namespace
G16(125, CreateMetaFile, "p") { return H16(G("CreateMetaFileA", a[0])); }
G16(126, CloseMetaFile, "w") {
    u32 dc = H(a[0]), m = G("CloseMetaFile", dc);
    if (!m) return 0;
    h16_drop(dc); G("DeleteMetaFile", m);
    return mf_empty();
}
G16(124, GetMetaFile, "p") {
    std::vector<u8> d;
    if (!a[0] || !vfs_load(gstr(a[0]), d) || d.size() < 18) return 0;
    u32 o = d.size() > 40 && !memcmp(d.data(), "\xd7\xcd\xc6\x9a", 4) ? 22 : 0;
    return mf_new(d.data() + o, d.size() - o);
}
G16(151, CopyMetaFile, "wp") {
    if (!mf_ok(a[0])) return 0;
    u32 p = gmem_lin(a[0]), n = std::min(r32(p + 6) * 2, gmem_size(a[0]));
    std::vector<u8> d(MEM + p, MEM + p + n);
    return mf_new(d.data(), n);
}
G16(127, DeleteMetaFile, "w") { if (!gmem_lin(a[0])) return 0; gmem_free(a[0]); return 1; }
G16(123, PlayMetaFile, "ww") { return mf_ok(a[1]); }
G16(159, GetMetaFileBits, "w") { return a[0]; }
G16(160, SetMetaFileBits, "w") { return a[0]; }
G16(196, SetMetaFileBitsBetter, "w") { return mf_ok(a[0]) ? a[0] : 0; }
G16(410, IsValidMetaFile, "w") { return mf_ok(a[0]); }
G16(176, PlayMetaFileRecord, "wppw") { return 0; }
G16(175, EnumMetaFile, "wwSl") {
    if (!mf_ok(a[1]) || !a[2]) return 0;
    u32 p = gmem_lin(a[1]), end = std::min(r32(p + 6) * 2, gmem_size(a[1])), base = mkseg(a[1], 0);
    int n = r16(p + 10);
    Tmp16 t = tmp16(2 * n + 4); memset(MEM + t.lin, 0, 2 * n + 4);
    for (u32 o = 18; o + 6 <= end;) {
        u32 len = r32(p + o) * 2;
        if (len < 6 || !r16(p + o + 4)) break;
        if (!u16(cb16(a[2], "wllwl", a[0], t.seg, huge_add(base, o), n, a[3]))) return 0;
        o += len;
    }
    return 1;
}

// ---------------- misc ----------------
G16(128, MulDiv, "sss") {
    s64 n = s64(a.s(0)) * a.s(1), d = a.s(2);
    if (!d) return 0x8000;
    if (d < 0) { n = -n; d = -d; }
    s64 r = n >= 0 ? (n + d / 2) / d : (n - d / 2) / d;
    return r > 32767 || r < -32767 ? 0x8000 : u16(r);
}
G16(121, Death, "w") { TRACE("gdi16: Death(%x)", a[0]); return 1; }
G16(122, Resurrection, "wwwwwww") { TRACE("gdi16: Resurrection(%x)", a[0]); gdi::desk_dirty(); return 1; }
G16(250, Copy, "ppw") { if (a[0] && a[1]) memmove(MEM + a[1], MEM + a[0], a[2]); return 0; }
G16(452, GdiSeeGdiDo, "wwww") { return a[0] == 3 ? 65000 : a[0] == 1 || a[0] == 2 ? 0 : 0xffffffff; }
G16(609, GdiFreeResources, "l") { return 90; }
G16(403, GdiInit2, "ww") { return 1; }
G16(405, FinalGdiInit, "w") { return 0; }
G16(190, SetDCHook, "wSl") { return 1; }
G16(191, GetDCHook, "wp") { if (a[1]) w32(a[1], 0); return 0; }
G16(192, SetHookFlags, "ww") { return 0; }
G16(354, ShrinkGDIHeap, "") { return 0; }
