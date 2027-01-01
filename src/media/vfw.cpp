// msvfw32: installable compressor manager and DrawDib. Native codec DLLs are driven through the
// winmm driver layer; the native MSVFW32 itself depends on 16-bit thunks, so it is replaced.
#include "media.h"

using namespace med;
BUILTIN_DLL(msvfw32, "msvfw32.dll")

namespace {
enum : u32 { OK = 0, E_UNSUP = u32(-1), E_FMT = u32(-2), E_MEM = u32(-3), E_PARAM = u32(-6), E_HANDLE = u32(-8) };
constexpr u32 VIDC = fourcc("vidc");
constexpr u32 EX_BEGIN = 0x403C, EX_QUERY = 0x403D, EX_DEC = 0x403E, EX_END = 0x403F;

struct Entry { u32 handler; std::string file, desc; u32 proc = 0; int soft = 0; };
std::vector<Entry>& table() {
    static std::vector<Entry>* t = [] {
        auto* t = new std::vector<Entry>;
        struct { const char *f, *d; } nat[] = {{"cvid", "Cinepak Codec by Radius"}, {"iv31", "Intel Indeo(R) Video R3.1"}, {"iv32", "Intel Indeo(R) Video R3.2"},
                                               {"iv41", "Intel Indeo(R) Video Interactive"}, {"iv50", "Indeo(R) video 5.10"}};
        for (auto& n : nat) { std::string f = drv_lookup(std::string("vidc.") + n.f); if (!f.empty()) t->push_back({fourcc(n.f), f, n.d}); }
        t->push_back({fourcc("msvc"), "msvidc32.dll", "Microsoft Video 1", 0, 1});
        t->push_back({fourcc("mrle"), "msrle32.dll", "Microsoft RLE", 0, 2});
        if (drv_lookup("vidc.cvid").empty()) t->push_back({fourcc("cvid"), "iccvid.dll", "Cinepak Codec", 0, 3});
        return t;
    }();
    return *t;
}
u32 canon(u32 f) {
    u32 u = fcc_up(f);
    if (u == fourcc("CRAM") || u == fourcc("WHAM")) return fourcc("MSVC");
    if (f == 1 || f == 2 || u == fourcc("RLE ")) return fourcc("MRLE");
    if (u == fourcc("IV33")) return fourcc("IV32");
    return u;
}
Entry* lookup(u32 f) { for (auto& e : table()) if (canon(e.handler) == canon(f)) return &e; return nullptr; }

// Conversion session used for software codecs and for native codecs asked for a format they refuse.
struct Conv {
    std::unique_ptr<SoftCodec> soft;
    u32 drv = 0;
    Dib in, mid, out;
    u32 gin = 0, gmid = 0, gbuf = 0, gdesc = 0;
    bool began = false;
    ~Conv() { end(); }
    void end() {
        if (drv && began) drv_send(drv, ICM_END, 0, 0);
        began = false; soft.reset();
        for (u32* p : {&gin, &gmid, &gbuf, &gdesc}) { if (*p) gfree(*p); *p = 0; }
    }
};
u32 bi_len(u32 bi) {
    u32 hs = r32(bi), n = r32(bi + 32), comp = r32(bi + 16); u16 bpp = r16(bi + 14);
    if (hs < 40 || hs > 4096) hs = 40;
    if (comp == 3) return std::max<u32>(hs, 52);
    if (bpp && bpp <= 8) return hs + 4 * (n && n <= 256 ? n : 1u << bpp);
    return hs;
}
u32 bi_dup(u32 bi) { u32 n = bi_len(bi), p = galloc(n + 1064); memcpy(MEM + p, MEM + bi, n); return p; }

bool out_ok(u32 bi, Dib& d) { return dib_parse_g(bi, d) && d.rgb() && (d.bpp == 8 || d.bpp == 16 || d.bpp == 24 || d.bpp == 32); }

struct Ic {
    u32 h, type, handler, drv = 0;
    Entry e;
    bool conv = false;  // decoding goes through `cv`
    Conv cv;
    u32 desc = galloc(64);
    ~Ic() { cv.end(); gfree(desc); }
};
std::map<u32, std::unique_ptr<Ic>>& ics = *new std::map<u32, std::unique_ptr<Ic>>;
u32 next_h = 0x7800;
Ic* get(u32 h) { auto it = ics.find(h); return it == ics.end() ? nullptr : it->second.get(); }

bool soft_accepts(const Ic& ic, u32 bi) {
    Dib d;
    if (!dib_parse_g(bi, d) || !soft_supported(d)) return false;
    return canon(d.comp) == canon(ic.e.handler);
}
void default_out(u32 in, u32 out) {
    Dib d; dib_parse_g(in, d);
    if (d.bpp <= 8 && d.ncol && d.comp != 0) {
        make_bih(MEM + out, d.w, d.h, PixFmt{8, 0, 0, 0});
        for (int i = 0; i < 256; i++) w32(out + 40 + 4 * i, d.pal[i] & 0xFFFFFF);
    } else make_bih(MEM + out, d.w, d.h, PixFmt{24});
}
u32 default_len(u32 in) { Dib d; dib_parse_g(in, d); return d.bpp <= 8 && d.ncol ? 1064 : 40; }

void write_out(const Image& img, Rect sr, const Dib& o, u32 dst, Rect dr) {
    int st = o.stride();
    u8* top = MEM + dst + (o.topdown ? 0 : size_t(o.h - 1) * st);
    if (o.bpp == 8 && memcmp(o.pal, pal332(), 1024)) {
        // Map to the caller's palette through a coarse cache.
        std::vector<s16> cache(32768, -1);
        Image tmp; tmp.size(dr.w, dr.h);
        blit(img, sr, (u8*)tmp.px.data(), dr.w * 4, dr.w, dr.h, {0, 0, dr.w, dr.h}, PixFmt{});
        for (int y = 0; y < dr.h; y++) for (int x = 0; x < dr.w; x++) {
            int X = dr.x + x, Y = dr.y + y;
            if (X < 0 || Y < 0 || X >= o.w || Y >= o.h) continue;
            u32 c = tmp.px[y * dr.w + x], k = ((c >> 9) & 0x7C00) | ((c >> 6) & 0x3E0) | ((c >> 3) & 31);
            if (cache[k] < 0) {
                int best = 1 << 30;
                for (int i = 0; i < std::max(o.ncol, 1); i++) {
                    u32 p = o.pal[i]; int r = int((p >> 16) & 255) - int((c >> 16) & 255), g = int((p >> 8) & 255) - int((c >> 8) & 255), b = int(p & 255) - int(c & 255);
                    int e = r * r + g * g + b * b; if (e < best) { best = e; cache[k] = i; }
                }
            }
            top[ptrdiff_t(Y) * (o.topdown ? st : -st) + X] = u8(cache[k]);
        }
        return;
    }
    blit(img, sr, top, o.topdown ? st : -st, o.w, o.h, dr, o.pf);
}

// Choose an intermediate format a native codec accepts.
bool mid_format(u32 drv, u32 in, u32 mid) {
    Dib d;
    if (!dib_parse_g(in, d)) return false;
    for (int bpp : {24, 32, 16}) {
        make_bih(MEM + mid, d.w, d.h, bpp == 16 ? PixFmt{16, 0x7C00, 0x3E0, 0x1F} : PixFmt{bpp});
        if (drv_send(drv, ICM_QUERY, in, mid) == 0) return true;
    }
    return false;
}
bool conv_begin(Ic& ic, u32 in, u32 out) {
    Conv& c = ic.cv;
    c.end();
    if (!dib_parse_g(in, c.in) || !out_ok(out, c.out)) return false;
    if (ic.drv) {
        c.drv = ic.drv; c.gin = bi_dup(in); c.gmid = galloc(1100); c.gdesc = galloc(24);
        if (!mid_format(ic.drv, c.gin, c.gmid) || !dib_parse_g(c.gmid, c.mid) || drv_send(ic.drv, ICM_BEGIN, c.gin, c.gmid)) { c.end(); return false; }
        c.gbuf = galloc(c.mid.stride() * c.mid.h + 4096);
    } else {
        c.soft = soft_open(c.in);
        if (!c.soft) return false;
    }
    c.began = true;
    return true;
}
u32 conv_decode(Ic& ic, u32 fl, u32 in, u32 src, u32 out, u32 dst, Rect sr, Rect dr) {
    Conv& c = ic.cv;
    if (!c.began && !conv_begin(ic, in, out)) return E_FMT;
    if (gok(out)) { Dib o; if (out_ok(out, o)) c.out = o; }
    u32 n = gok(in) ? r32(in + 20) : 0;
    Image tmp; const Image* img = &tmp;
    if (c.drv) {
        w32(c.gin + 20, n);
        u32 v[6] = {fl & ~0x80000000u, c.gin, src, c.gmid, c.gbuf, 0};
        memcpy(MEM + c.gdesc, v, 24);
        if (gok(src) && !(fl & 0x50000000)) { u32 r = drv_send(c.drv, ICM_DECOMP, c.gdesc, 24); if (s32(r) < 0) return r; }
        if (fl & 0xA0000000) return 1;
        dib_to_image(c.mid, MEM + c.gbuf, tmp);
    } else {
        if (gok(src) && !(fl & 0x50000000)) c.soft->decode(MEM + src, n ? n : 0x100000);
        if (fl & 0xA0000000) return 1;
        img = &c.soft->img;
    }
    if (!gok(dst)) return E_PARAM;
    if (sr.w <= 0 || sr.h <= 0) sr = {0, 0, img->w, img->h};
    if (dr.w <= 0 || dr.h <= 0) dr = {0, 0, c.out.w, c.out.h};
    write_out(*img, sr, c.out, dst, dr);
    return OK;
}

void fill_info(u32 p, u32 cap, const Entry& e, u32 type) {
    u32 t = galloc(568);
    u32 v[6] = {568, type, e.handler, 4, 0x10000, 0x104};
    memcpy(MEM + t, v, 24);
    putw(t + 24, fcc_str(e.handler), 16); putw(t + 56, e.desc, 128); putw(t + 312, e.file, 128);
    memcpy(MEM + p, MEM + t, std::min<u32>(cap, 568));
    gfree(t);
}

u32 send(Ic& ic, u32 msg, u32 a, u32 b) {
    if (ic.drv) {
        switch (msg) {
            case ICM_QUERY: {
                u32 r = drv_send(ic.drv, msg, a, b);
                Dib o;
                if (r && gok(b) && out_ok(b, o) && !drv_send(ic.drv, msg, a, 0)) { GTmp m(1100); if (mid_format(ic.drv, a, m)) return OK; }
                return r;
            }
            case ICM_BEGIN: {
                ic.conv = false; ic.cv.end();
                u32 r = drv_send(ic.drv, msg, a, b);
                if (r && gok(a) && gok(b) && conv_begin(ic, a, b)) { ic.conv = true; return OK; }
                return r;
            }
            case ICM_DECOMP:
                if (ic.conv && gok(a)) return conv_decode(ic, r32(a), r32(a + 4), r32(a + 8), r32(a + 12), r32(a + 16), {}, {});
                break;
            case ICM_END:
                if (ic.conv) { ic.conv = false; ic.cv.end(); return OK; }
                break;
            case EX_BEGIN: case EX_QUERY: {
                if (!gok(a)) break;
                u32 in = r32(a + 4), out = r32(a + 12);
                if (msg == EX_BEGIN) { ic.conv = false; ic.cv.end(); }
                u32 r = drv_send(ic.drv, msg, a, b);
                Dib o;
                if (r && gok(in) && out_ok(out, o) && !drv_send(ic.drv, ICM_QUERY, in, 0)) {
                    if (msg == EX_QUERY) return OK;
                    if (conv_begin(ic, in, out)) { ic.conv = true; return OK; }
                }
                return r;
            }
            case EX_DEC:
                if (ic.conv && gok(a)) goto exdec;
                break;
            case EX_END:
                if (ic.conv) { ic.conv = false; ic.cv.end(); return OK; }
                break;
        }
        return drv_send(ic.drv, msg, a, b);
    }
    switch (msg) {
        case 0x5002: if (!gok(a)) return 568; fill_info(a, b, ic.e, ic.type); return std::min<u32>(b, 568);
        case 0x5000: return 0;
        case 0x5001: return 0;
        case ICM_GET_FORMAT:
            if (!soft_accepts(ic, a)) return E_FMT;
            if (gok(b)) default_out(a, b);
            return gok(b) ? OK : default_len(a);
        case ICM_QUERY: { Dib o; return soft_accepts(ic, a) && (!b || out_ok(b, o)) ? OK : E_FMT; }
        case ICM_BEGIN: return soft_accepts(ic, a) && conv_begin(ic, a, b) ? OK : E_FMT;
        case ICM_DECOMP:
            if (!gok(a)) return E_PARAM;
            if (!ic.cv.began && !soft_accepts(ic, r32(a + 4))) return E_FMT;
            return conv_decode(ic, r32(a), r32(a + 4), r32(a + 8), r32(a + 12), r32(a + 16), {}, {});
        case ICM_END: case EX_END: ic.cv.end(); return OK;
        case EX_QUERY: { Dib o; return gok(a) && soft_accepts(ic, r32(a + 4)) && (!r32(a + 12) || out_ok(r32(a + 12), o)) ? OK : E_FMT; }
        case EX_BEGIN: return gok(a) && soft_accepts(ic, r32(a + 4)) && conv_begin(ic, r32(a + 4), r32(a + 12)) ? OK : E_FMT;
        case EX_DEC: if (!gok(a)) return E_PARAM; goto exdec;
        case 0x401E:  // GET_PALETTE
            if (!soft_accepts(ic, a)) return E_FMT;
            if (gok(b)) default_out(a, b);
            return OK;
    }
    return E_UNSUP;
exdec:
    return conv_decode(ic, r32(a), r32(a + 4), r32(a + 8), r32(a + 12), r32(a + 16),
                       {s32(r32(a + 36)), s32(r32(a + 40)), s32(r32(a + 44)), s32(r32(a + 48))},
                       {s32(r32(a + 20)), s32(r32(a + 24)), s32(r32(a + 28)), s32(r32(a + 32))});
}

u32 open_entry(const Entry& e, u32 type, u32 handler, u32 mode) {
    auto ic = std::make_unique<Ic>();
    ic->h = next_h += 4; ic->type = type; ic->handler = handler; ic->e = e;
    if (!e.soft) {
        GTmp o(36);
        u32 v[9] = {36, type, handler, 0x104, mode & 0xFFFF};
        memcpy(MEM + o.p, v, 36);
        ic->drv = drv_open(e.file, "drivers32", o, e.proc);
        if (!ic->drv) { TRACE("ICOpen %s failed (%d)", fcc_str(handler).c_str(), s32(r32(o + 20))); return 0; }
    }
    u32 h = ic->h;
    ics[h] = std::move(ic);
    return h;
}
}  // namespace

namespace med {
u32 ic_open(u32 type, u32 handler, u32 mode) {
    if (fcc_up(type) != fcc_up(VIDC)) return 0;
    Entry* e = lookup(handler);
    if (!e) {
        std::string f = drv_lookup("vidc." + lower(fcc_str(handler)));
        if (f.empty()) return 0;
        table().push_back({handler, f, fcc_str(handler)});
        e = &table().back();
    }
    return open_entry(*e, VIDC, handler, mode);
}
u32 ic_send(u32 h, u32 msg, u32 a, u32 b) { Ic* ic = get(h); return ic ? send(*ic, msg, a, b) : E_HANDLE; }
u32 ic_close(u32 h) {
    Ic* ic = get(h);
    if (!ic) return E_HANDLE;
    ic->cv.end();
    if (ic->drv) drv_close(ic->drv);
    ics.erase(h);
    return OK;
}
u32 ic_decompress(u32 h, u32 fl, u32 in, u32 src, u32 out, u32 dst) {
    Ic* ic = get(h);
    if (!ic) return E_HANDLE;
    u32 v[6] = {fl, in, src, out, dst, 0};
    memcpy(MEM + ic->desc, v, 24);
    return send(*ic, ICM_DECOMP, ic->desc, 24);
}
u32 ic_locate(u32 type, u32 handler, u32 in, u32 out, u32 mode) {
    mode &= 0xFFFF;
    u32 q = mode == 1 || mode == 5 ? 0x4006 : mode == 8 ? 0x401F : ICM_QUERY;
    auto tryit = [&](u32 f) -> u32 {
        u32 h = ic_open(type, f, mode);
        if (h && !ic_send(h, q, in, out)) return h;
        if (h) ic_close(h);
        return 0;
    };
    if (handler) if (u32 h = tryit(handler)) return h;
    u32 comp = gok(in) ? r32(in + 16) : 0;
    if (comp && comp != handler) if (u32 h = tryit(comp)) return h;
    if (q == ICM_QUERY) return 0;  // every decoder we host is reachable by its fourcc
    for (size_t i = 0; i < table().size(); i++) if (u32 h = tryit(table()[i].handler)) return h;
    return 0;
}

// ---- Decoder ----
namespace {
struct SoftDec : Decoder {
    std::unique_ptr<SoftCodec> c;
    bool decode(const u8* d, u32 n, bool) override { return !n || c->decode(d, n); }
    const Image& image() override { return c->img; }
};
struct NatDec : Decoder {
    u32 hic = 0, gin = 0, gout = 0, gsrc = 0, cap = 0, gdst = 0;
    Dib out; Image img; bool stale = true;
    ~NatDec() override {
        if (hic) { ic_send(hic, ICM_END, 0, 0); ic_close(hic); }
        for (u32 p : {gin, gout, gsrc, gdst}) if (p) gfree(p);
    }
    bool decode(const u8* d, u32 n, bool key) override {
        if (!n) return true;
        if (n > cap) { if (gsrc) gfree(gsrc); cap = n + n / 2 + 1024; gsrc = galloc(cap + 4096); }
        memcpy(MEM + gsrc, d, n);
        w32(gin + 20, n);
        u32 r = ic_decompress(hic, key ? 0 : 0x08000000, gin, gsrc, gout, gdst);
        stale = true;
        return s32(r) >= 0;
    }
    const Image& image() override { if (stale) { dib_to_image(out, MEM + gdst, img); stale = false; } return img; }
};
}  // namespace

std::unique_ptr<Decoder> decoder_open(const std::vector<u8>& fmt, u32 handler) {
    Dib d;
    if (!dib_parse(fmt.data(), fmt.size(), d)) return nullptr;
    bool prefer_soft = d.rgb() || (lookup(d.comp) && lookup(d.comp)->soft);
    if (!prefer_soft) {
        auto n = std::make_unique<NatDec>();
        n->gin = galloc(u32(fmt.size()) + 1100);
        memcpy(MEM + n->gin, fmt.data(), fmt.size());
        n->gout = galloc(1100);
        n->hic = ic_locate(VIDC, handler, n->gin, 0, 2);
        Ic* ic = get(n->hic);
        if (ic && ic->drv && mid_format(ic->drv, n->gin, n->gout) && dib_parse_g(n->gout, n->out) && !ic_send(n->hic, ICM_BEGIN, n->gin, n->gout)) {
            n->gdst = galloc(n->out.stride() * n->out.h + 65536);
            n->img.size(d.w, d.h);
            return n;
        }
    }
    auto s = std::make_unique<SoftDec>();
    s->c = soft_open(d);
    if (!s->c) { logf("video: no decoder for '%s'", fcc_str(d.comp).c_str()); return nullptr; }
    return s;
}
}  // namespace med

#define V(n, c) API("msvfw32.dll", n, c)
V(VideoForWindowsVersion, 0) { return 0x040003B6; }
V(ICOpen, 3) { return ic_open(a[0], a[1], a[2]); }
V(ICOpenFunction, 4) { return a[3] ? open_entry(Entry{a[1], "", "", a[3]}, a[0], a[1], a[2]) : 0; }
V(ICClose, 1) { return ic_close(a[0]); }
V(ICSendMessage, 4) { return ic_send(a[0], a[1], a[2], a[3]); }
V(ICLocate, 5) { return ic_locate(a[0], a[1], a[2], a[3], a[4]); }
V(ICDecompress, -1) { return ic_decompress(a[0], a[1], a[2], a[3], a[4], a[5]); }
V(ICGetInfo, 3) {
    Ic* ic = get(a[0]);
    if (!ic || !gok(a[1])) return 0;
    u32 r = send(*ic, 0x5002, a[1], a[2]);
    if (s32(r) <= 0) { fill_info(a[1], a[2], ic->e, ic->type); r = std::min<u32>(a[2], 568); }
    if (a[2] >= 568) { w32(a[1] + 20, 0x104); if (!r16(a[1] + 312)) putw(a[1] + 312, ic->e.file, 128); }
    return r;
}
V(ICInfo, 3) {
    if (fcc_up(a[0]) != fcc_up(VIDC) || !gok(a[2])) return 0;
    auto& t = table();
    Entry* e = a[1] < 256 ? (a[1] < t.size() ? &t[a[1]] : nullptr) : lookup(a[1]);
    if (!e) return 0;
    u32 cap = r32(a[2]); if (!cap || cap > 568) cap = 568;
    fill_info(a[2], cap, *e, VIDC);
    return 1;
}
V(ICInstall, 5) {
    if (fcc_up(a[0]) != fcc_up(VIDC) || !gok(a[2])) return 0;
    Entry e{a[1], "", gok(a[3]) ? gstr(a[3]) : ""};
    if (a[4] & 2) e.proc = a[2]; else e.file = gstr(a[2]);
    if (Entry* o = lookup(a[1])) *o = e; else table().push_back(e);
    return 1;
}
V(ICRemove, 3) { return std::erase_if(table(), [&](Entry& e) { return canon(e.handler) == canon(a[1]); }) ? 1 : 0; }
V(ICGetDisplayFormat, 6) {
    u32 hic = a[0], in = a[1], out = a[2];
    int depth = a.i(3), dx = a.i(4), dy = a.i(5);
    Dib d;
    if (!dib_parse_g(in, d) || !gok(out)) return 0;
    bool own = !hic;
    if (own) hic = ic_locate(VIDC, 0, in, 0, 2);
    if (!hic) return 0;
    if (depth <= 0) depth = 24;
    int w = dx > 0 ? dx : d.w, h = dy > 0 ? dy : d.h;
    for (int pass = 0; pass < 2; pass++, w = d.w, h = d.h) for (int bpp : {depth, 24, 16, 32}) {
        if (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32) continue;
        make_bih(MEM + out, w, h, bpp == 16 ? PixFmt{16, 0x7C00, 0x3E0, 0x1F} : PixFmt{bpp});
        if (bpp == 8) ic_send(hic, 0x401E, in, out);
        if (!ic_send(hic, ICM_QUERY, in, out)) return hic;
    }
    if (!ic_send(hic, ICM_GET_FORMAT, in, out)) return hic;
    if (own) ic_close(hic);
    return 0;
}
V(ICImageDecompress, 5) {
    u32 hic = a[0], in = a[2], bits = a[3], out = a[4];
    if (!gok(in) || !gok(bits)) return 0;
    bool own = !hic;
    if (own) hic = ic_locate(VIDC, 0, in, out, 2);
    if (!hic) return 0;
    GTmp f(1100);
    if (gok(out)) memcpy(MEM + f.p, MEM + out, std::min<u32>(bi_len(out), 1100));
    else ic_send(hic, ICM_GET_FORMAT, in, f);
    Dib d; u32 res = 0;
    if (dib_parse_g(f, d)) {
        u32 hl = bi_len(f);
        res = galloc(hl + d.stride() * d.h + 4096);
        memcpy(MEM + res, MEM + f.p, hl);
        ic_send(hic, ICM_BEGIN, in, f);
        if (s32(ic_decompress(hic, 0, in, bits, f, res + hl)) < 0) { gfree(res); res = 0; }
        ic_send(hic, ICM_END, 0, 0);
    }
    if (own) ic_close(hic);
    return res;
}
V(ICCompress, -1) {
    Ic* ic = get(a[0]);
    if (!ic) return E_HANDLE;
    GTmp c(40);
    for (int i = 0; i < 10; i++) w32(c + 4 * i, a[1 + i]);
    return send(*ic, 0x4008, c, 40);
}
V(ICDrawBegin, -1) {
    GTmp c(64);
    for (int i = 0; i < 16; i++) w32(c + 4 * i, a[1 + i]);
    return ic_send(a[0], 0x400F, c, 64);
}
V(ICDraw, -1) {
    GTmp c(20);
    for (int i = 0; i < 5; i++) w32(c + 4 * i, a[1 + i]);
    return ic_send(a[0], 0x4021, c, 20);
}
V(ICImageCompress, 7) { return 0; }
V(ICCompressorChoose, 6) { return 0; }
V(ICCompressorFree, 1) { return 0; }
V(ICSeqCompressFrameStart, 2) { return 0; }
V(ICSeqCompressFrame, 5) { return 0; }
V(ICSeqCompressFrameEnd, 1) { return 0; }
V(GetOpenFileNamePreviewA, 1) { return 0; }
V(GetOpenFileNamePreview, 1) { return 0; }
V(GetSaveFileNamePreviewA, 1) { return 0; }

// ---------------- DrawDib ----------------
namespace {
struct DD {
    Dib d;
    std::vector<u8> fmt;
    std::unique_ptr<Decoder> dec;
    Image img;
    Rect sr, dr;
    u32 pal = 0, gbuf = 0, gbi = 0, count = 0;
    bool have = false;
    ~DD() { if (gbuf) gfree(gbuf); if (gbi) gfree(gbi); }
    bool setup(u32 bi) {
        if (!gok(bi)) return have;
        u32 n = bi_len(bi);
        if (have && fmt.size() == n && !memcmp(fmt.data(), MEM + bi, 20) && !memcmp(fmt.data() + 24, MEM + bi + 24, n - 24)) return true;
        if (!dib_parse_g(bi, d)) return false;
        fmt.assign(MEM + bi, MEM + bi + n);
        dec.reset();
        if (!d.rgb() && !(dec = decoder_open(fmt, d.comp))) { have = false; return false; }
        have = true;
        return true;
    }
};
std::map<u32, std::unique_ptr<DD>>& dds = *new std::map<u32, std::unique_ptr<DD>>;
u32 next_dd = 0x7C00;
DD* dd(u32 h) { auto it = dds.find(h); return it == dds.end() ? nullptr : it->second.get(); }
}  // namespace

V(DrawDibOpen, 0) { u32 h = next_dd += 4; dds[h] = std::make_unique<DD>(); return h; }
V(DrawDibClose, 1) { return dds.erase(a[0]) ? 1 : 0; }
V(DrawDibBegin, 8) { DD* d = dd(a[0]); return d && d->setup(a[4]); }
V(DrawDibEnd, 1) { DD* d = dd(a[0]); if (!d) return 0; d->dec.reset(); d->have = false; return 1; }
V(DrawDibDraw, 13) {
    DD* d = dd(a[0]);
    if (!d) return 0;
    u32 fl = a[12];
    if (!d->setup(a[6])) return 0;
    u32 bits = gok(a[7]) ? a[7] : gok(a[6]) ? a[6] + bi_len(a[6]) : 0;
    if (!(fl & 2) && bits) {
        if (d->dec) {
            u32 n = gok(a[6]) ? r32(a[6] + 20) : 0;
            d->dec->decode(MEM + bits, n, !(fl & 0x400));
            d->img = d->dec->image();
        } else dib_to_image(d->d, MEM + bits, d->img);
    }
    if (!(fl & 8) || !d->dr.w) {
        Rect sr{a.i(8), a.i(9), a.i(10), a.i(11)};
        if (sr.w <= 0) sr.w = d->d.w;
        if (sr.h <= 0) sr.h = d->d.h;
        Rect dr{a.i(2), a.i(3), a.i(4), a.i(5)};
        if (dr.w == -1 || dr.w == 0) dr.w = sr.w;
        if (dr.h == -1 || dr.h == 0) dr.h = sr.h;
        d->sr = sr; d->dr = dr;
    }
    if (fl & 0x810) return 1;
    d->count++;
    if (fl & 0x100) { Screen s; s.full = true; s.draw(d->img); return 1; }
    draw_to_dc(a[1], d->img, d->sr, d->dr);
    return 1;
}
V(DrawDibGetBuffer, 4) {
    DD* d = dd(a[0]);
    if (!d || d->img.px.empty()) return 0;
    u32 n = d->img.w * d->img.h * 4;
    d->gbuf = grealloc(d->gbuf, n);
    if (!d->gbi) d->gbi = galloc(64);
    make_bih(MEM + d->gbi, d->img.w, d->img.h, PixFmt{});
    for (int y = 0; y < d->img.h; y++) memcpy(MEM + d->gbuf + y * d->img.w * 4, &d->img.px[(d->img.h - 1 - y) * d->img.w], d->img.w * 4);
    if (gok(a[1])) memcpy(MEM + a[1], MEM + d->gbi, std::min<u32>(a[2], 40));
    return d->gbuf;
}
V(DrawDibGetPalette, 1) {
    DD* d = dd(a[0]);
    if (!d) return 0;
    if (!d->pal) {
        GTmp p(4 + 1024);
        w16(p, 0x300); w16(p + 2, 256);
        for (int i = 0; i < 256; i++) { u32 c = d->d.ncol ? d->d.pal[i] : pal332()[i]; w32(p + 4 + 4 * i, ((c >> 16) & 255) | (c & 0xFF00) | (c & 255) << 16); }
        d->pal = call_api("gdi32.dll", "CreatePalette", {p});
    }
    return d->pal;
}
V(DrawDibSetPalette, 2) { DD* d = dd(a[0]); if (!d) return 0; d->pal = a[1]; return 1; }
V(DrawDibChangePalette, 4) {
    DD* d = dd(a[0]);
    if (!d || !gok(a[3])) return 0;
    for (u32 i = 0; i < a[2] && a[1] + i < 256; i++) { u32 c = r32(a[3] + 4 * i); d->d.pal[a[1] + i] = 0xFF000000 | (c & 255) << 16 | (c & 0xFF00) | ((c >> 16) & 255); }
    return 1;
}
V(DrawDibRealize, 3) { return 0; }
V(DrawDibStart, 2) { return dd(a[0]) != nullptr; }
V(DrawDibStop, 1) { return dd(a[0]) != nullptr; }
V(DrawDibTime, 2) { DD* d = dd(a[0]); if (!d || !gok(a[1])) return 0; memset(MEM + a[1], 0, 28); w32(a[1], d->count); return 1; }
V(DrawDibProfileDisplay, 1) { return 0; }
