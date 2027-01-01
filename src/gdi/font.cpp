// Fonts: CoreText for TrueType, plus the original Windows raster fonts when present.
#include "gdi.h"
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <set>

__asm__(".linker_option \"-framework\", \"CoreText\"");

__attribute__((weak)) void deps_font(const std::string&, const std::string&) {}  // src/pack/deps.cpp

namespace gdi {

// ---------- character sets ----------
static const u16 cp1252[32] = {0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f,
                               0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178};
static int cs_cp(int cs) {
    switch (cs) {
    case 238: return 1250; case 204: return 1251; case 161: return 1253; case 162: return 1254; case 177: return 1255;
    case 178: return 1256; case 186: return 1257; case 163: return 1258; case 222: return 874; case 128: return 932;
    case 129: return 949; case 134: return 936; case 136: return 950; case 255: return 437;
    }
    return 1252;
}
static const u16* cp_table(int cp) {
    static std::map<int, std::vector<u16>> tabs;
    auto& t = tabs[cp];
    if (t.empty()) {
        t.resize(256);
        CFStringEncoding e = CFStringConvertWindowsCodepageToEncoding(cp);
        for (int i = 0; i < 256; i++) {
            t[i] = i;
            if (i < 128) continue;
            if (cp == 1252 || e == kCFStringEncodingInvalidId) { if (i < 160) t[i] = cp1252[i - 128]; continue; }
            UInt8 b = i; CFStringRef s = CFStringCreateWithBytes(nullptr, &b, 1, e, false);
            if (s) { if (CFStringGetLength(s)) t[i] = CFStringGetCharacterAtIndex(s, 0); CFRelease(s); }
        }
    }
    return t.data();
}
std::u16string widen(const char* s, int n, int cs) {
    std::u16string o; if (n <= 0 || !s) return o;
    int cp = cs_cp(cs);
    if (cp >= 932 && cp <= 950) {
        CFStringRef r = CFStringCreateWithBytes(nullptr, (const UInt8*)s, n, CFStringConvertWindowsCodepageToEncoding(cp), false);
        if (r) { o.resize(CFStringGetLength(r)); CFStringGetCharacters(r, CFRangeMake(0, o.size()), (UniChar*)o.data()); CFRelease(r); return o; }
        cp = 1252;
    }
    o.resize(n);
    const u16* t = cs == 2 ? nullptr : cp_table(cp);
    for (int i = 0; i < n; i++) { u8 c = s[i]; o[i] = c < 128 || !t ? c : t[c]; }
    return o;
}
std::u16string wide_g(u32 p, int n) {
    std::u16string o; if (!gok(p)) return o;
    if (n < 0) { for (; r16(p); p += 2) o += (char16_t)r16(p); return o; }
    o.resize(n); memcpy(o.data(), MEM + p, 2 * (size_t)n); return o;
}
static std::string narrow_s(const std::u16string& w) { std::string s; for (char16_t c : w) s += c < 256 ? (char)c : '?'; return s; }

// ---------- font catalogue ----------
struct Glyph { int w = 0, h = 0, l = 0, t = 0, adv = 0; std::vector<u8> a; };  // t: rows above baseline
struct Raster {
    std::string face; std::vector<u8> d;
    int ver, pts, asc, il, el, weight, cs, pw, ph, pf, aw, mw, first, last, def, brk; bool italic;
};
struct Face {
    std::string family, style, full, file;
    CGFontRef cg = nullptr;
    int weight = 400; bool italic = false, fixed = false, symbol = false, added = false;
    int upem = 2048, wasc = 0, wdesc = 0, avgw = 0, gap = 0, fam = 0x20;
    u8 panose[10] = {}; int caph = 0, xh = 0;
};
static std::vector<std::unique_ptr<Face>> faces;
static std::vector<std::unique_ptr<Raster>> rasters;
static bool loaded;

static std::string cfs(CFStringRef s) {
    if (!s) return "";
    char b[256] = ""; CFStringGetCString(s, b, sizeof b, kCFStringEncodingUTF8); CFRelease(s); return b;
}
static u16 be16(const u8* p) { return p[0] << 8 | p[1]; }
static u32 be32(const u8* p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static std::vector<u8> table(CGFontRef f, u32 tag) {
    std::vector<u8> v; CFDataRef d = CGFontCopyTableForTag(f, tag);
    if (d) { v.assign(CFDataGetBytePtr(d), CFDataGetBytePtr(d) + CFDataGetLength(d)); CFRelease(d); }
    return v;
}
constexpr u32 TAG(const char* s) { return (u32)s[0] << 24 | s[1] << 16 | s[2] << 8 | s[3]; }
static std::string name_of(const std::vector<u8>& n, int id) {
    if (n.size() < 6) return "";
    int cnt = be16(&n[2]), so = be16(&n[4]); std::string mac;
    for (int i = 0; i < cnt && 6 + 12 * i + 12 <= (int)n.size(); i++) {
        const u8* r = &n[6 + 12 * i]; int pl = be16(r), lang = be16(r + 4), nid = be16(r + 6), len = be16(r + 8), off = so + be16(r + 10);
        if (nid != id || off + len > (int)n.size()) continue;
        if (pl == 3 && lang == 0x409) { std::string s; for (int k = 0; k + 1 < len; k += 2) s += (char)n[off + k + 1]; return s; }
        if (pl == 1 && mac.empty()) mac.assign((const char*)&n[off], len);
    }
    return mac;
}
static void describe(Face& f) {
    auto nm = table(f.cg, TAG("name"));
    f.family = name_of(nm, 1); f.style = name_of(nm, 2); f.full = name_of(nm, 4);
    if (f.full.empty()) f.full = cfs(CGFontCopyFullName(f.cg));
    if (f.family.empty()) f.family = f.full;
    f.upem = CGFontGetUnitsPerEm(f.cg); if (f.upem <= 0) f.upem = 1000;
    f.wasc = CGFontGetAscent(f.cg); f.wdesc = -CGFontGetDescent(f.cg); f.gap = CGFontGetLeading(f.cg);
    f.avgw = f.upem / 2; f.caph = CGFontGetCapHeight(f.cg); f.xh = CGFontGetXHeight(f.cg);
    auto o = table(f.cg, TAG("OS/2"));
    if (o.size() >= 78) {
        f.avgw = (s16)be16(&o[2]); f.weight = be16(&o[4]);
        if (f.weight < 10) f.weight *= 100;
        memcpy(f.panose, &o[32], 10);
        int sel = be16(&o[62]); f.italic = sel & 1;
        int wa = be16(&o[74]), wd = be16(&o[76]);
        if (wa + wd > 0) { f.gap = std::max(0, f.gap - ((wa + wd) - (f.wasc + f.wdesc))); f.wasc = wa; f.wdesc = wd; }
        int cls = o[30];
        if (cls >= 1 && cls <= 7 && cls != 6) f.fam = 0x10; else if (cls == 10) f.fam = 0x40; else if (cls == 9) f.fam = 0x50;
        else if (f.panose[0] == 2 && f.panose[1] >= 2 && f.panose[1] <= 10) f.fam = 0x10;
    }
    auto po = table(f.cg, TAG("post"));
    if (po.size() >= 16 && be32(&po[12])) { f.fixed = true; f.fam = 0x30; }
    auto cm = table(f.cg, TAG("cmap"));
    if (cm.size() >= 4) for (int i = 0, n = be16(&cm[2]); i < n && 12 + 8 * i <= (int)cm.size(); i++)
        if (be16(&cm[4 + 8 * i]) == 3 && be16(&cm[6 + 8 * i]) == 0) f.symbol = true;
}
static u16 le16(const std::vector<u8>& d, size_t o) { return o + 2 <= d.size() ? d[o] | d[o + 1] << 8 : 0; }
static u32 le32(const std::vector<u8>& d, size_t o) { return le16(d, o) | (u32)le16(d, o + 2) << 16; }
static bool add_fnt(std::vector<u8> d) {
    if (d.size() < 148) return false;
    auto r = std::make_unique<Raster>();
    r->ver = le16(d, 0);
    if ((r->ver != 0x200 && r->ver != 0x300) || (le16(d, 66) & 1)) return false;
    r->pts = le16(d, 68); r->asc = le16(d, 74); r->il = le16(d, 76); r->el = le16(d, 78); r->italic = d[80];
    r->weight = le16(d, 83); r->cs = d[85]; r->pw = le16(d, 86); r->ph = le16(d, 88); r->pf = d[90];
    r->aw = le16(d, 91); r->mw = le16(d, 93); r->first = d[95]; r->last = d[96]; r->def = d[97] + d[95]; r->brk = d[98] + d[95];
    for (size_t o = le32(d, 105); o < d.size() && d[o]; o++) r->face += (char)d[o];
    if (!r->ph || r->last < r->first) return false;
    r->d = std::move(d); rasters.push_back(std::move(r)); return true;
}
static int add_font_data(const std::vector<u8>& d, const std::string& file, bool added) {
    if (d.size() < 64) return 0;
    if (d[0] == 'M' && d[1] == 'Z') {
        u32 ne = le32(d, 0x3c); if (le16(d, ne) != 0x454e) return 0;
        size_t p = ne + le16(d, ne + 0x24); int sh = le16(d, p), cnt = 0; p += 2;
        if (sh > 16) return 0;
        for (;;) {
            int t = le16(d, p), n = le16(d, p + 2); p += 8;
            if (!t || p + 12 * (size_t)n > d.size()) break;
            for (int i = 0; i < n; i++, p += 12) if (t == 0x8008) {
                size_t o = (size_t)le16(d, p) << sh, l = (size_t)le16(d, p + 2) << sh;
                if (o < d.size()) cnt += add_fnt({d.begin() + o, d.begin() + std::min(d.size(), o + l)});
            }
        }
        return cnt;
    }
    if (le16(d, 0) == 0x200 || le16(d, 0) == 0x300) return add_fnt(d);
    u32 tag = be32(d.data());
    if (tag != 0x10000 && tag != TAG("true") && tag != TAG("OTTO")) return 0;
    CFDataRef cd = CFDataCreate(nullptr, d.data(), d.size());
    CGDataProviderRef dp = CGDataProviderCreateWithCFData(cd); CFRelease(cd);
    CGFontRef cg = CGFontCreateWithDataProvider(dp); CGDataProviderRelease(dp);
    if (!cg) return 0;
    auto f = std::make_unique<Face>(); f->cg = cg; f->file = lower(file); f->added = added; describe(*f);
    faces.push_back(std::move(f)); return 1;
}
static void load_fonts() {
    if (loaded) return;
    loaded = true;
    static const std::set<std::string> fon = {"sserife.fon", "serife.fon", "coure.fon", "smalle.fon", "vgasys.fon", "vgafix.fon", "vgaoem.fon"};
    for (auto& e : vfs_list("C:\\WINDOWS\\FONTS")) {
        std::string n = lower(e.name);
        if (e.dir || !(n.ends_with(".ttf") || n.ends_with(".otf") || fon.count(n))) continue;
        std::vector<u8> d;
        if (vfs_load("C:\\WINDOWS\\FONTS\\" + e.name, d)) add_font_data(d, e.name, false);
    }
}

struct Alias { const char* from; const char* to; };
static const Alias aliases[] = {
    {"helv", "Arial"}, {"helvetica", "Arial"}, {"ms sans serif", "Microsoft Sans Serif"}, {"ms shell dlg", "Microsoft Sans Serif"},
    {"ms shell dlg 2", "Tahoma"}, {"microsoft sans serif", "Arial"}, {"system", "Arial"}, {"small fonts", "Arial"}, {"tahoma", "Verdana"},
    {"segoe ui", "Arial"}, {"ms serif", "Times New Roman"}, {"tms rmn", "Times New Roman"}, {"times", "Times New Roman"}, {"roman", "Times New Roman"},
    {"courier", "Courier New"}, {"fixedsys", "Courier New"}, {"terminal", "Courier New"}, {"modern", "Courier New"}, {"lucida console", "Courier New"},
    {"consolas", "Courier New"}, {"script", "Comic Sans MS"}, {"calibri", "Arial"}, {"ms dialog", "Arial"}, {"ms dialog light", "Arial"},
};
static Face* find_face(const std::string& name, int weight, bool italic) {
    std::string n = lower(name); Face* best = nullptr; int bs = INT32_MAX;
    for (auto& f : faces) {
        if (lower(f->family) != n) continue;
        int s = abs(f->weight - weight) + (f->italic != italic ? 1000 : 0) - (f->added ? 1 : 0);
        if (s < bs) { bs = s; best = f.get(); }
    }
    if (!best) for (auto& f : faces) if (lower(f->full) == n) return f.get();
    return best;
}
// Fonts installed on the host, for faces missing from C:\WINDOWS\FONTS.
static Face* host_face(const std::string& name, int weight, bool italic) {
    static std::map<std::string, Face*> cache;
    std::string key = lower(name) + (weight >= 600 ? "/b" : "/") + (italic ? "i" : "");
    auto it = cache.find(key); if (it != cache.end()) return it->second;
    Face* res = nullptr;
    CFStringRef s = CFStringCreateWithCString(nullptr, name.c_str(), kCFStringEncodingWindowsLatin1);
    if (s) {
        const void* k[] = {kCTFontFamilyNameAttribute}; const void* v[] = {s};
        CFDictionaryRef at = CFDictionaryCreate(nullptr, k, v, 1, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
        CTFontDescriptorRef ds = CTFontDescriptorCreateWithAttributes(at);
        CFSetRef mand = CFSetCreate(nullptr, k, 1, &kCFTypeSetCallBacks);
        CTFontDescriptorRef m = CTFontDescriptorCreateMatchingFontDescriptor(ds, mand);
        if (m) {
            CTFontRef f = CTFontCreateWithFontDescriptor(m, 12, nullptr);
            CTFontSymbolicTraits tr = (weight >= 600 ? kCTFontTraitBold : 0) | (italic ? kCTFontTraitItalic : 0);
            if (tr) {
                CTFontRef g = CTFontCreateCopyWithSymbolicTraits(f, 12, nullptr, tr, tr);
                if (!g && (tr & kCTFontTraitBold)) g = CTFontCreateCopyWithSymbolicTraits(f, 12, nullptr, kCTFontTraitBold, kCTFontTraitBold);
                if (g) { CFRelease(f); f = g; }
            }
            auto nf = std::make_unique<Face>(); nf->cg = CTFontCopyGraphicsFont(f, nullptr); describe(*nf);
            nf->family = cfs(CTFontCopyFamilyName(f));
            res = nf.get(); faces.push_back(std::move(nf));
            CFRelease(f); CFRelease(m);
        }
        CFRelease(mand); CFRelease(ds); CFRelease(at); CFRelease(s);
    }
    cache[key] = res; return res;
}
static Face* any_face(const std::string& n, int w, bool it) {
    if (n.empty()) return nullptr;
    Face* f = find_face(n, w, it);
    if (f && f->file.empty()) return host_face(n, w, it);
    return f ? f : host_face(n, w, it);
}
static Face* resolve(const LogFont& lf, std::string& shown) {
    int w = lf.weight ? lf.weight : 400; bool it = lf.italic; std::string n = lf.face;
    shown = n;
    if (Face* f = find_face(n, w, it); f && !f->file.empty()) { shown = f->family; return f; }
    std::string cur = n;
    for (int hop = 0; hop < 3; hop++) {
        const char* nx = nullptr;
        for (auto& al : aliases) if (lower(cur) == al.from) { nx = al.to; break; }
        if (!nx) break;
        cur = nx;
        if (Face* f = any_face(cur, w, it)) return f;
    }
    if (Face* f = any_face(n, w, it)) { shown = f->family; return f; }
    int fam = lf.pitch & 0xf0;
    const char* fb = lf.charset == 2 ? "Symbol" : (fam == 0x30 || (lf.pitch & 3) == 1) ? "Courier New" : fam == 0x10 ? "Times New Roman" : fam == 0x40 ? "Comic Sans MS" : "Arial";
    for (const char* c : {fb, "Arial", "Helvetica", "Helvetica Neue"}) if (Face* f = any_face(c, w, it)) { shown = f->family; return f; }
    static Face* last;
    if (!last) {
        CTFontRef f = CTFontCreateUIFontForLanguage(kCTFontUIFontSystem, 12, nullptr);
        auto nf = std::make_unique<Face>(); nf->cg = CTFontCopyGraphicsFont(f, nullptr); describe(*nf); CFRelease(f);
        last = nf.get(); faces.push_back(std::move(nf));
    }
    shown = last->family; return last;
}

// ---------- realized fonts ----------
struct RFont {
    LogFont lf; Metrics m{}; std::string face;
    Face* f = nullptr; Raster* r = nullptr; CTFontRef ct = nullptr;
    double em = 12, xs = 1; int rscale = 1; bool fbold = false, fitalic = false, aa = false;
    int ulpos = 1, ulw = 1;
    std::unordered_map<u32, Glyph> cache;
    Glyph ascii[256]; bool have[256] = {};
    ~RFont() { if (ct) CFRelease(ct); }
};
const Metrics& font_metrics(RFont* f) { return f->m; }

static Raster* pick_raster(const LogFont& lf, int h, bool cell) {
    std::string n = lower(lf.face);
    if (n == "helv") n = "ms sans serif"; else if (n == "tms rmn") n = "ms serif"; else if (n == "ms shell dlg") n = "ms sans serif";
    if (lf.esc || lf.quality == 4 || lf.quality == 5 || lf.outprec == 4 || lf.outprec == 7) return nullptr;
    Raster* best = nullptr; int bd = INT32_MAX, maxh = 0;
    for (auto& r : rasters) {
        if (lower(r->face) != n) continue;
        int rh = cell ? r->ph : r->ph - r->il; maxh = std::max(maxh, rh);
        int dd = rh > h ? (rh - h) * 3 : h - rh;
        if (dd < bd) { bd = dd; best = r.get(); }
    }
    if (best && h > maxh * 3 / 2 + 1 && n != "system" && n != "fixedsys" && n != "terminal") return nullptr;
    return best;
}

static RFont* build(const LogFont& lf, double sx, double sy) {
    load_fonts();
    auto* R = new RFont; R->lf = lf;
    int h = (int)lround(abs(lf.height) * fabs(sy)); bool cell = lf.height > 0;
    if (!h) { h = 16; cell = true; }
    h = std::clamp(h, 2, 1000);
    int wreq = (int)lround(abs(lf.width) * fabs(sx));
    int weight = lf.weight ? lf.weight : 400;
    Metrics& m = R->m;
    m.first = 32; m.last = 255; m.def = 31; m.brk = 32; m.under = lf.underline ? 255 : 0; m.strike = lf.strike ? 255 : 0;
    m.charset = lf.charset == 1 ? 0 : lf.charset;
    if (Raster* r = pick_raster(lf, h, cell)) {
        R->r = r; R->face = r->face;
        ::deps_font("", r->face);
        int rh = cell ? r->ph : std::max(1, r->ph - r->il);
        R->rscale = std::clamp((int)lround((double)h / rh), 1, 8);
        int k = R->rscale;
        R->fbold = weight >= 600 && r->weight < 600; R->fitalic = lf.italic && !r->italic;
        m.height = r->ph * k; m.ascent = r->asc * k; m.descent = m.height - m.ascent; m.ilead = r->il * k; m.elead = r->el * k;
        m.avg = r->aw * k + R->fbold; m.maxw = r->mw * k + R->fbold; m.weight = R->fbold ? 700 : r->weight; m.overhang = R->fbold;
        m.first = r->first; m.last = r->last; m.def = r->def; m.brk = r->brk; m.italic = lf.italic || r->italic ? 255 : 0;
        m.pf = r->pf; m.charset = r->cs;
        R->ulpos = std::max(1, m.descent / 2); R->ulw = k;
        return R;
    }
    Face* f = R->f = resolve(lf, R->face);
    if (!f->file.empty() && !f->added) ::deps_font(f->file, f->family);
    double em = cell ? (double)h * f->upem / (f->wasc + f->wdesc) : h;
    if (cell) em = std::max(1.0, std::round(em));
    R->em = em;
    double k = em / f->upem;
    int avg = std::max(1, (int)lround(f->avgw * k));
    if (wreq > 0) R->xs = std::clamp((double)wreq / avg, 0.1, 10.0);
    else if (fabs(fabs(sx) - fabs(sy)) > 0.01 && sy != 0) R->xs = std::clamp(fabs(sx / sy), 0.1, 10.0);
    R->fbold = weight >= 600 && f->weight < 550; R->fitalic = lf.italic && !f->italic;
    CGAffineTransform t = CGAffineTransformMake(R->xs, 0, R->fitalic ? 0.2 : 0, 1, 0, 0);
    R->ct = CTFontCreateWithGraphicsFont(f->cg, em, &t, nullptr);
    m.ascent = std::max(1, (int)lround(f->wasc * k)); m.descent = std::max(0, (int)lround(f->wdesc * k));
    m.height = m.ascent + m.descent; m.ilead = std::max(0, m.height - (int)lround(em)); m.elead = (int)lround(f->gap * k);
    m.avg = std::max(1, (int)lround(f->avgw * k * R->xs)) + R->fbold;
    CGRect bb = CGFontGetFontBBox(f->cg);
    m.maxw = std::max(m.avg, (int)lround(bb.size.width * k * R->xs));
    m.weight = R->fbold ? 700 : f->weight; m.italic = lf.italic || f->italic ? 255 : 0;
    m.pf = (f->fixed ? 0 : 1) | 6 | f->fam;
    if (f->symbol) m.charset = 2;
    m.first = 30; m.def = 31;
    R->aa = lf.quality == 4 || lf.quality == 5 || (lf.quality != 3 && em >= 20);
    R->ulw = std::max(1, (int)lround(CTFontGetUnderlineThickness(R->ct)));
    R->ulpos = std::max(1, (int)lround(-CTFontGetUnderlinePosition(R->ct)));
    return R;
}
RFont* font_realize(const LogFont& lf, double sx, double sy) {
    static std::unordered_map<std::string, std::unique_ptr<RFont>> cache;
    LogFont k = lf; k.orient = 0;
    size_t n = strnlen(k.face, 31); memset(k.face + n, 0, 32 - n);
    std::string key((const char*)&k, sizeof k);
    float sc[2] = {(float)fabs(sx), (float)fabs(sy)}; key.append((const char*)sc, 8);
    auto it = cache.find(key); if (it != cache.end()) return it->second.get();
    if (cache.size() > 400) cache.clear();
    RFont* r = build(k, sc[0], sc[1]); cache[key].reset(r); return r;
}
RFont* dc_font(DC* d) { return font_realize(d->font->lf, d->sx(), d->sy()); }
std::u16string widen_g(u32 p, int n, DC* d) {
    if (!gok(p)) return {};
    if (n < 0) n = strlen(gstr(p));
    int cs = 0;
    if (d) { RFont* f = dc_font(d); cs = f->r ? (f->r->cs == 255 ? 2 : 0) : f->m.charset; }
    return widen(gstr(p), n, cs);
}

static void trim(Glyph& g) {
    int x0 = g.w, x1 = -1, y0 = g.h, y1 = -1;
    for (int y = 0; y < g.h; y++) for (int x = 0; x < g.w; x++) if (g.a[y * g.w + x]) { x0 = std::min(x0, x); x1 = std::max(x1, x); y0 = std::min(y0, y); y1 = std::max(y1, y); }
    if (x1 < 0) { g.w = g.h = g.l = g.t = 0; g.a.clear(); return; }
    if (!x0 && !y0 && x1 == g.w - 1 && y1 == g.h - 1) return;
    int w = x1 - x0 + 1, h = y1 - y0 + 1; std::vector<u8> o(w * h);
    for (int y = 0; y < h; y++) memcpy(&o[y * w], &g.a[(y + y0) * g.w + x0], w);
    g.a.swap(o); g.w = w; g.h = h; g.l += x0; g.t -= y0;
}
static Glyph raster_glyph(RFont* R, u32 c) {
    Raster* r = R->r; Glyph g;
    int b = c;
    if (c >= 128 && r->cs != 255) {
        const u16* t = cp_table(1252); b = r->def;
        if (c < 256 && t[c] == c) b = c; else for (int i = 128; i < 256; i++) if (t[i] == c) { b = i; break; }
    }
    if (b < r->first || b > r->last) { if (b < 32) return g; b = r->def; }
    int i = b - r->first, w; u32 off;
    if (r->ver == 0x300) { w = le16(r->d, 148 + 6 * i); off = le32(r->d, 150 + 6 * i); }
    else { w = le16(r->d, 118 + 4 * i); off = le16(r->d, 120 + 4 * i); }
    int k = R->rscale, slant = R->fitalic ? r->ph / 2 : 0;
    g.adv = w * k + R->fbold; g.w = w * k + R->fbold + slant * k; g.h = r->ph * k; g.t = r->asc * k;
    if (!w) { g.w = g.h = 0; return g; }
    g.a.assign((size_t)g.w * g.h, 0);
    for (int y = 0; y < r->ph; y++) for (int x = 0; x < w; x++) {
        size_t o = off + (size_t)(x / 8) * r->ph + y;
        if (o >= r->d.size() || !(r->d[o] & (0x80 >> (x & 7)))) continue;
        int sl = R->fitalic ? (r->ph - 1 - y) / 2 * k : 0;
        for (int j = 0; j < k; j++) for (int q = 0; q < k + R->fbold; q++) g.a[(y * k + j) * g.w + x * k + q + sl] = 255;
    }
    trim(g); return g;
}
static CGGlyph ct_glyph(RFont* R, u32 c, CTFontRef& font) {
    font = R->ct; UniChar u = c; CGGlyph g = 0;
    if (R->f->symbol && c < 256) { u = 0xf000 | c; if (CTFontGetGlyphsForCharacters(font, &u, &g, 1) && g) return g; u = c; }
    if (CTFontGetGlyphsForCharacters(font, &u, &g, 1) && g) return g;
    if (c > 127) {
        CFStringRef s = CFStringCreateWithCharacters(nullptr, &u, 1);
        CTFontRef f2 = CTFontCreateForString(R->ct, s, CFRangeMake(0, 1)); CFRelease(s);
        if (f2) {
            if (CTFontGetGlyphsForCharacters(f2, &u, &g, 1) && g) { font = f2; return g; }
            CFRelease(f2);
        }
    }
    return 0;
}
static Glyph ct_render(RFont* R, u32 c, bool idx, bool aa) {
    Glyph g; CTFontRef font = R->ct; CGGlyph gl = idx ? (CGGlyph)c : ct_glyph(R, c, font);
    CGSize adv; CTFontGetAdvancesForGlyphs(font, kCTFontOrientationHorizontal, &gl, &adv, 1);
    CGRect bb; CTFontGetBoundingRectsForGlyphs(font, kCTFontOrientationHorizontal, &gl, &bb, 1);
    g.adv = (int)lround(adv.width) + R->fbold;
    if (bb.size.width > 0 && bb.size.height > 0) {
        int l = (int)floor(bb.origin.x) - 1, b = (int)floor(bb.origin.y) - 1;
        int r = (int)ceil(bb.origin.x + bb.size.width) + 2 + R->fbold, t = (int)ceil(bb.origin.y + bb.size.height) + 1;
        g.w = std::min(r - l, 4096); g.h = std::min(t - b, 4096); g.l = l; g.t = b + g.h;
        g.a.assign((size_t)g.w * g.h, 0);
        CGColorSpaceRef cs = CGColorSpaceCreateDeviceGray();
        CGContextRef cx = CGBitmapContextCreate(g.a.data(), g.w, g.h, 8, g.w, cs, kCGImageAlphaNone);
        CGColorSpaceRelease(cs);
        if (cx) {
            CGContextSetShouldAntialias(cx, true); CGContextSetShouldSmoothFonts(cx, false);
            CGContextSetAllowsFontSubpixelPositioning(cx, false); CGContextSetShouldSubpixelPositionFonts(cx, false);
            CGContextSetGrayFillColor(cx, 1, 1);
            CGPoint p = CGPointMake(-l, -b);
            CTFontDrawGlyphs(font, &gl, &p, 1, cx);
            CGContextRelease(cx);
        }
        if (R->fbold) {
            int n = std::max(1, (int)(R->em / 24));
            for (int y = 0; y < g.h; y++) for (int x = g.w - 1; x > 0; x--) for (int q = 1; q <= n && q <= x; q++) g.a[y * g.w + x] = std::max(g.a[y * g.w + x], g.a[y * g.w + x - 1]);
        }
        if (!aa) for (u8& v : g.a) v = v >= 100 ? 255 : 0;
        trim(g);
    }
    if (font != R->ct) CFRelease(font);
    return g;
}
static const Glyph& glyph(RFont* R, u32 c, bool idx = false) {
    if (!idx && c < 256) {
        if (!R->have[c]) { R->ascii[c] = R->r ? raster_glyph(R, c) : c < 32 ? Glyph{} : ct_render(R, c, false, R->aa); R->have[c] = true; }
        return R->ascii[c];
    }
    u32 k = c | (idx ? 0x10000 : 0);
    auto it = R->cache.find(k); if (it != R->cache.end()) return it->second;
    return R->cache[k] = R->r ? raster_glyph(R, c) : ct_render(R, c, idx, R->aa);
}

// ---------- output ----------
static int advance(DC* d, const Glyph& g, u32 c) {
    int a = g.adv + (d ? d->extra : 0);
    if (d && c == 32 && d->jcount > 0) a += d->jextra / d->jcount;
    return a;
}
int text_width(DC* d, RFont* f, const u16* s, int n) {
    int w = 0; for (int i = 0; i < n; i++) w += advance(d, glyph(f, s[i]), s[i]);
    return w;
}
static inline u32 mix(u32 f, u32 b, int a) {
    a += a >> 7;
    return ((((f & 0xff00ff) * a + (b & 0xff00ff) * (256 - a)) >> 8) & 0xff00ff) | ((((f & 0xff00) * a + (b & 0xff00) * (256 - a)) >> 8) & 0xff00);
}
static void put_cov(Surf* s, const Rgn& clip, const Rc* lim, int x, int y, const u8* a, int w, int h, u32 raw, u32 rgb) {
    Rc r = isect({x, y, x + w, y + h}, clip.box);
    if (lim) r = isect(r, *lim);
    bool one = clip.v.size() == 1, smooth = !s->indexed();
    for (int j = r.t; j < r.b; j++) {
        u8* row = s->row(j); const u8* src = a + (size_t)(j - y) * w;
        for (int i = r.l; i < r.r; i++) {
            int v = src[i - x]; if (!v) continue;
            if (!one && !clip.has(i, j)) continue;
            if (v == 255) s->put(row, i, raw);
            else if (smooth) s->put(row, i, s->raw(mix(rgb, s->rgb(s->get(row, i)), v)));
            else if (v >= 110) s->put(row, i, raw);
        }
    }
}
void text_out(DC* d, int x, int y, const u16* s, int n, const TextOpts& o) {
    RFont* f = o.font ? o.font : dc_font(d);
    const Metrics& m = f->m;
    Surf* sf = d->surf();
    Rc lim{}; const Rc* lp = nullptr;
    if (o.rc) {
        if (o.flags & 2) fill_color(d, *o.rc, d->bg);
        if (o.flags & 4) { lim = offs(*o.rc, d->ox, d->oy); lp = &lim; }
    }
    if (n <= 0) return;
    std::vector<int> adv(n); int w = 0;
    for (int i = 0; i < n; i++) { adv[i] = o.adv ? o.adv[i] : advance(d, glyph(f, s[i], o.glyphs), s[i]); w += adv[i]; }
    u32 al = o.noalign ? 0 : d->align;
    int dx = (al & 6) == 6 ? -w / 2 : (al & 6) == 2 ? -w : 0;
    int dy = (al & 24) == 24 ? -m.ascent : (al & 24) == 8 ? -m.height : 0;
    u32 col = o.usecolor ? o.color : d->fg, raw = d->raw(col), rgb = d->rgb(col);
    bool opaque = d->bkmode == 2 && !o.nobg;
    int esc = ((f->lf.esc % 3600) + 3600) % 3600;
    const Rgn& clip = d->clipr();
    if (al & 1) { d->pos.x = d->lx(x + ((al & 6) == 6 ? 0 : (al & 6) == 2 ? -w : w)); }

    if (esc) {
        int pad = m.height / 2 + 2, bw = w + 2 * pad, bh = m.height + 2 * pad;
        if (bw <= 0 || (s64)bw * bh > 16 << 20) return;
        std::vector<u8> buf((size_t)bw * bh);
        int cx = pad;
        for (int i = 0; i < n; i++) {
            const Glyph& g = glyph(f, s[i], o.glyphs);
            for (int j = 0; j < g.h; j++) for (int k = 0; k < g.w; k++) {
                int X = cx + g.l + k, Y = pad + m.ascent - g.t + j;
                if (X >= 0 && Y >= 0 && X < bw && Y < bh) buf[(size_t)Y * bw + X] = std::max(buf[(size_t)Y * bw + X], g.a[j * g.w + k]);
            }
            cx += adv[i];
        }
        if (m.under) for (int j = 0; j < f->ulw; j++) for (int k = 0; k < w; k++) buf[(size_t)std::min(bh - 1, pad + m.ascent + f->ulpos + j) * bw + pad + k] = 255;
        double t = esc * M_PI / 1800, c = cos(t), sn = sin(t);
        auto rot = [&](double u, double v) { return std::pair<double, double>(x + u * c + v * sn, y - u * sn + v * c); };
        double xs[4], ys[4]; int q = 0;
        for (int i = 0; i < 2; i++) for (int j = 0; j < 2; j++) { auto p = rot(dx - pad + i * bw, dy - pad + j * bh); xs[q] = p.first; ys[q++] = p.second; }
        Rc bb{(int)floor(*std::min_element(xs, xs + 4)) + d->ox, (int)floor(*std::min_element(ys, ys + 4)) + d->oy,
              (int)ceil(*std::max_element(xs, xs + 4)) + d->ox, (int)ceil(*std::max_element(ys, ys + 4)) + d->oy};
        bb = isect(bb, clip.box); if (lp) bb = isect(bb, lim);
        u32 bg = d->raw(d->bg);
        for (int j = bb.t; j < bb.b; j++) for (int i = bb.l; i < bb.r; i++) {
            double rx = i - d->ox - x + 0.5, ry = j - d->oy - y + 0.5;
            int u = (int)floor(rx * c - ry * sn - dx) + pad, v = (int)floor(rx * sn + ry * c - dy) + pad;
            if (u < 0 || v < 0 || u >= bw || v >= bh || !clip.has(i, j)) continue;
            int a = buf[(size_t)v * bw + u];
            if (opaque && u >= pad && u < pad + w && v >= pad && v < pad + m.height) sf->put(i, j, bg);
            if (a == 255 || (a >= 110 && sf->indexed())) sf->put(i, j, raw);
            else if (a && !sf->indexed()) sf->put(i, j, sf->raw(mix(rgb, sf->rgb(sf->get(i, j)), a)));
        }
        d->touched(); return;
    }
    int L = x + dx, T = y + dy;
    auto fillc = [&](Rc r, u32 v) { if (lp) r = isect(r, *o.rc); if (!r.empty()) fill_raw(d, r, v); };
    if (opaque) fillc({L, T, L + w, T + m.height}, d->raw(d->bg));
    int cx = L;
    for (int i = 0; i < n; i++) {
        const Glyph& g = glyph(f, s[i], o.glyphs);
        if (g.w) put_cov(sf, clip, lp, cx + g.l + d->ox, T + m.ascent - g.t + d->oy, g.a.data(), g.w, g.h, raw, rgb);
        cx += adv[i];
    }
    if (m.under) { int u = T + m.ascent + f->ulpos; fillc({L, u, L + w, u + f->ulw}, raw); }
    if (m.strike) { int u = T + m.ascent - (m.ascent - m.ilead) / 3; fillc({L, u, L + w, u + f->ulw}, raw); }
    d->touched();
}

// ---------- DrawText ----------
struct Line { std::u16string s; std::vector<int> ul; int w = 0; };
int draw_text(DC* d, std::u16string src, Rc& rc, u32 fmt, int tab, int lm, int rm) {
    RFont* f = (fmt & 0x1000) ? font_realize(as<Font>(g_stock[13])->lf) : dc_font(d);
    const Metrics& m = f->m;
    Rc r = d->devrc(rc); r.l += lm; r.r -= rm;
    int lh = m.height + ((fmt & 0x200) ? m.elead : 0);
    int tabw = std::max(1, (tab > 0 ? tab : 8) * m.avg);
    bool single = fmt & 0x20, wrap = (fmt & 0x10) && !single;
    auto cw = [&](char16_t c, int x) { if (c == '\t') return (fmt & 0x40) ? tabw - x % tabw : 0; return advance(d, glyph(f, c), c); };
    auto width = [&](const std::u16string& s) { int x = 0; for (char16_t c : s) x += cw(c, x); return x; };
    // Strip prefixes and split paragraphs.
    std::vector<Line> paras(1);
    for (size_t i = 0; i < src.size(); i++) {
        char16_t c = src[i];
        if (c == '&' && !(fmt & 0x800)) {
            if (i + 1 >= src.size()) break;
            c = src[++i];
            if (c != '&') paras.back().ul.push_back(paras.back().s.size());
        } else if ((c == '\n' || c == '\r') && !single) {
            if (c == '\r' && i + 1 < src.size() && src[i + 1] == '\n') i++;
            paras.emplace_back(); continue;
        }
        paras.back().s += c;
    }
    if (paras.size() > 1 && paras.back().s.empty()) paras.pop_back();
    std::vector<Line> lines;
    int avail = r.w();
    for (auto& p : paras) {
        if (!wrap) { p.w = width(p.s); lines.push_back(p); continue; }
        size_t st = 0, n = p.s.size();
        do {
            size_t i = st, brk = 0; int x = 0;
            for (; i < n; i++) {
                int a = cw(p.s[i], x);
                if (x + a > avail && i > st && p.s[i] != ' ') {
                    if (brk > st) { i = brk; break; }
                    if (fmt & 0x2000) break;
                    while (i < n && p.s[i] != ' ' && p.s[i] != '\t') i++;
                    break;
                }
                x += a;
                if (p.s[i] == ' ' || p.s[i] == '\t' || p.s[i] == '-') brk = i + 1;
            }
            size_t e = i; while (e > st && i < n && p.s[e - 1] == ' ') e--;
            Line l; l.s = p.s.substr(st, e - st);
            for (int u : p.ul) if (u >= (int)st && u < (int)e) l.ul.push_back(u - st);
            l.w = width(l.s); lines.push_back(l);
            st = i; while (st < n && p.s[st] == ' ') st++;
        } while (st < n);
    }
    if ((fmt & 0x4c000) && !(fmt & 0x400)) for (auto& l : lines) {
        if (l.w <= avail) continue;
        if ((fmt & 0x40000) && !(fmt & 0xc000)) { while (!l.s.empty() && width(l.s + u"...") > avail) l.s.pop_back(); l.s += u"..."; }
        else if (fmt & 0x4000 && l.s.find(u'\\') != l.s.npos) {
            size_t k = l.s.rfind(u'\\'); std::u16string tail = l.s.substr(k), head = l.s.substr(0, k);
            while (!head.empty() && width(head + u"..." + tail) > avail) head.pop_back();
            l.s = head + u"..." + tail;
        } else { while (!l.s.empty() && width(l.s + u"...") > avail) l.s.pop_back(); l.s += u"..."; }
        l.w = width(l.s);
    }
    int th = lh * (int)lines.size();
    if (fmt & 0x400) {
        int mw = 0; for (auto& l : lines) mw = std::max(mw, l.w);
        Rc o{r.l - lm, r.t, r.l + mw + rm, r.t + th};
        if (src.empty()) o.b = o.t;
        Rc lg = d->logrc(o);
        rc.r = rc.l + lg.w(); rc.b = rc.t + lg.h();
        return src.empty() ? 1 : std::max(1, lg.h());
    }
    int y = r.t;
    if (single) { if (fmt & 4) y = r.t + (r.h() - m.height) / 2; else if (fmt & 8) y = r.b - m.height; }
    TextOpts o; o.noalign = true; o.font = f;
    Rc cr = d->devrc(rc);
    if (!(fmt & 0x100)) { o.flags = 4; o.rc = &cr; }
    for (auto& l : lines) {
        if (!(fmt & 0x100) && y >= cr.b) break;
        int x = (fmt & 1) ? r.l + (avail - l.w) / 2 : (fmt & 2) ? r.r - l.w : r.l;
        std::vector<int> adv(l.s.size()); int cx = 0;
        std::u16string s = l.s;
        for (size_t i = 0; i < s.size(); i++) { adv[i] = cw(s[i], cx); cx += adv[i]; if (s[i] == '\t') s[i] = ' '; }
        o.adv = adv.data();
        if (!(fmt & 0x200000)) text_out(d, x, y, (const u16*)s.data(), s.size(), o);
        if (!(fmt & 0x100000)) for (int u : l.ul) if (u < (int)adv.size()) {
            int ux = x; for (int i = 0; i < u; i++) ux += adv[i];
            Rc ur{ux, y + m.ascent + 1, ux + adv[u], y + m.ascent + 2};
            if (!(fmt & 0x100)) ur = isect(ur, cr);
            if (!ur.empty()) fill_color(d, ur, d->fg);
        }
        y += lh;
    }
    int ret = single ? y - r.t : th;
    if (d->sy() != 1) ret = (int)lround(ret / fabs(d->sy()));
    return ret ? ret : 1;
}

LogFont logfont_w(u32 p) {
    LogFont lf; memcpy(&lf, gptr(p), 28);
    std::u16string w; for (int i = 0; i < 31 && r16(p + 28 + 2 * i); i++) w += (char16_t)r16(p + 28 + 2 * i);
    strncpy(lf.face, narrow_s(w).c_str(), 31); return lf;
}
static LogFont logfont_a(u32 p) { LogFont lf; memcpy(&lf, gptr(p), 60); lf.face[31] = 0; return lf; }

static void put_tm(u32 p, const Metrics& m, bool wide, double sx = 1, double sy = 1) {
    auto X = [&](int v) { return (u32)(s32)lround(v / fabs(sx)); };
    auto Y = [&](int v) { return (u32)(s32)lround(v / fabs(sy)); };
    u32 v[11] = {Y(m.height), Y(m.ascent), Y(m.descent), Y(m.ilead), Y(m.elead), X(m.avg), X(m.maxw), (u32)m.weight, X(m.overhang), 96, 96};
    memcpy(gptr(p), v, 44);
    u8 c[4] = {m.first, m.last, m.def, m.brk}, e[5] = {m.italic, m.under, m.strike, m.pf, m.charset};
    if (wide) { for (int i = 0; i < 4; i++) w16(p + 44 + 2 * i, c[i]); memcpy(gptr(p + 52), e, 5); memset(gptr(p + 57), 0, 3); }
    else { memcpy(gptr(p + 44), c, 4); memcpy(gptr(p + 48), e, 5); memset(gptr(p + 53), 0, 3); }
}
static void put_str(u32 p, const std::string& s, int cap, bool wide) {
    if (!wide) { gstrcpy(p, s, cap); return; }
    auto w = widen(s.data(), std::min<int>(s.size(), cap - 1));
    memcpy(gptr(p), w.data(), 2 * w.size()); w16(p + 2 * w.size(), 0);
}

static u32 enum_fonts(std::string face, int cs, u32 proc, u32 lp, bool wide) {
    if (!proc) return 0;
    load_fonts();
    struct E { std::string face, style, full; LogFont lf; RFont* f; };
    std::vector<std::string> fams; std::set<std::string> seen;
    auto add = [&](const std::string& n) { if (seen.insert(lower(n)).second) fams.push_back(n); };
    for (auto& r : rasters) add(r->face);
    for (auto& f : faces) if (!f->file.empty()) add(f->family);
    for (const char* n : {"Arial", "Courier New", "Times New Roman", "Tahoma", "Verdana", "MS Sans Serif", "System"}) add(n);
    std::vector<E> out;
    auto mk = [&](const std::string& n, int h, int w, bool it, const std::string& style, const std::string& full) {
        LogFont lf; lf.height = h; lf.weight = w; lf.italic = it; strncpy(lf.face, n.c_str(), 31);
        RFont* f = font_realize(lf);
        if (cs != 1 && cs != f->m.charset) return;
        lf.height = f->m.height; lf.width = f->m.avg; lf.weight = f->m.weight; lf.charset = f->m.charset;
        lf.pitch = (f->m.pf & 0xf0) | ((f->m.pf & 1) ? 2 : 1); lf.outprec = f->r ? 1 : 3; lf.clipprec = 2; lf.quality = 1;
        out.push_back({n, style, full, lf, f});
    };
    auto one = [&](const std::string& n, bool all) {
        bool any = false;
        for (auto& r : rasters) if (lower(r->face) == lower(n)) { mk(r->face, r->ph, r->weight, r->italic, "Regular", r->face); any = true; if (!all) return; }
        if (any) return;
        std::vector<Face*> fam;
        for (auto& f : faces) if (!f->file.empty() && lower(f->family) == lower(n)) fam.push_back(f.get());
        std::stable_sort(fam.begin(), fam.end(), [](Face* x, Face* y) { return x->weight + 2000 * x->italic < y->weight + 2000 * y->italic; });
        for (Face* f : fam) {
            mk(f->family, -24, f->weight, f->italic, f->style.empty() ? "Regular" : f->style, f->full); any = true;
            if (!all) return;
        }
        if (any) return;
        mk(n, -24, 400, false, "Regular", n);
        if (all) { mk(n, -24, 700, false, "Bold", n + " Bold"); mk(n, -24, 400, true, "Italic", n + " Italic"); mk(n, -24, 700, true, "Bold Italic", n + " Bold Italic"); }
    };
    if (face.empty()) for (auto& n : fams) one(n, false);
    else {
        bool known = seen.count(lower(face)) > 0;
        for (auto& al : aliases) if (lower(face) == al.from) known = true;
        if (!known && !find_face(face, 400, false) && !host_face(face, 400, false)) return 1;
        one(face, true);
    }
    u32 L = galloc(512), T = galloc(128), ret = 1;
    for (auto& e : out) {
        memset(gptr(L), 0, 512); memset(gptr(T), 0, 128);
        memcpy(gptr(L), &e.lf, 28);
        int k = wide ? 2 : 1, b = 28 + 32 * k;
        put_str(L + 28, e.face, 32, wide); put_str(L + b, e.full, 64, wide); put_str(L + b + 64 * k, e.style, 32, wide); put_str(L + b + 96 * k, "Western", 32, wide);
        put_tm(T, e.f->m, wide);
        u32 t = T + (wide ? 60 : 56);
        if (e.f->f) {
            w32(t, (e.f->m.italic ? 1 : 0) | (e.f->m.weight >= 600 ? 0x20 : 0) | (!e.f->m.italic && e.f->m.weight < 600 ? 0x40 : 0));
            w32(t + 4, e.f->f->upem); w32(t + 8, e.f->f->wasc + e.f->f->wdesc); w32(t + 12, e.f->f->avgw);
            w32(t + 16, 7); w32(t + 32, 1);
        }
        ret = guest_call(proc, {L, T, e.f->r ? 1u : 4u, lp});
        if (!ret) break;
    }
    gfree(L); gfree(T);
    return ret;
}

// ---------- glyph outlines ----------
struct PathOut { std::vector<u8> o; size_t hdr = 0, cur = 0; int type = 0; CGPoint last{}; bool open = false; CGAffineTransform t; };
static void fx(std::vector<u8>& o, CGPoint p) { s32 v[2] = {(s32)lround(p.x * 65536), (s32)lround(p.y * 65536)}; o.insert(o.end(), (u8*)v, (u8*)v + 8); }
static void p16(std::vector<u8>& o, size_t at, u16 v) { memcpy(&o[at], &v, 2); }
static void close_path(PathOut& P) { if (P.open) { u32 n = P.o.size() - P.hdr; memcpy(&P.o[P.hdr], &n, 4); P.open = false; } }
static void curve(PathOut& P, int type, std::initializer_list<CGPoint> pts) {
    if (!P.open) return;
    if (type != 1 || P.type != 1) { P.cur = P.o.size(); P.o.insert(P.o.end(), {(u8)type, 0, 0, 0}); P.type = type; }
    u16 n; memcpy(&n, &P.o[P.cur + 2], 2);
    for (auto p : pts) { fx(P.o, p); n++; }
    p16(P.o, P.cur + 2, n);
}
static void path_el(void* info, const CGPathElement* e) {
    PathOut& P = *(PathOut*)info; auto* q = e->points;
    switch (e->type) {
    case kCGPathElementMoveToPoint: {
        close_path(P); P.hdr = P.o.size(); P.type = 0; P.open = true;
        u32 h[2] = {16, 24}; P.o.insert(P.o.end(), (u8*)h, (u8*)h + 8); fx(P.o, q[0]); P.last = q[0]; break;
    }
    case kCGPathElementAddLineToPoint: curve(P, 1, {q[0]}); P.last = q[0]; break;
    case kCGPathElementAddQuadCurveToPoint: curve(P, 2, {q[0], q[1]}); P.last = q[1]; break;
    case kCGPathElementAddCurveToPoint: {
        CGPoint a = P.last, b = q[2];
        for (int i = 1; i <= 8; i++) {
            double t = i / 8.0, u = 1 - t;
            curve(P, 1, {CGPointMake(u * u * u * a.x + 3 * u * u * t * q[0].x + 3 * u * t * t * q[1].x + t * t * t * b.x, u * u * u * a.y + 3 * u * u * t * q[0].y + 3 * u * t * t * q[1].y + t * t * t * b.y)});
        }
        P.last = b; break;
    }
    case kCGPathElementCloseSubpath: close_path(P); break;
    }
}
static RFont* outline_font(DC* d) {
    RFont* f = dc_font(d);
    if (!f->r) return f;
    LogFont lf = d->font->lf; lf.outprec = 7; lf.height = -f->m.height + f->m.ilead; lf.width = 0;
    return font_realize(lf);
}
static u32 glyph_outline(DC* d, u32 c, u32 fmt, u32 gm, u32 cb, u32 buf, u32 mat) {
    RFont* f = outline_font(d); bool idx = fmt & 0x80; fmt &= 0x7f;
    if (!gok(gm)) return 0xffffffff;
    Glyph g = ct_render(f, c, idx, fmt != 1);
    bool empty = !g.w;
    u32 v[4] = {(u32)std::max(g.w, 1), (u32)std::max(g.h, 1), (u32)g.l, (u32)g.t};
    memcpy(gptr(gm), v, 16); w16(gm + 16, g.adv); w16(gm + 18, 0);
    if (fmt == 0 || empty) return 0;
    std::vector<u8> o;
    if (fmt == 1) {
        int st = dib_stride(g.w, 1); o.assign(st * g.h, 0);
        for (int y = 0; y < g.h; y++) for (int x = 0; x < g.w; x++) if (g.a[y * g.w + x]) o[y * st + x / 8] |= 0x80 >> (x & 7);
    } else if (fmt >= 4 && fmt <= 6) {
        int mx = fmt == 4 ? 4 : fmt == 5 ? 16 : 64, st = dib_stride(g.w, 8); o.assign(st * g.h, 0);
        for (int y = 0; y < g.h; y++) for (int x = 0; x < g.w; x++) o[y * st + x] = (g.a[y * g.w + x] * mx + 127) / 255;
    } else if (fmt == 2 || fmt == 3) {
        CGAffineTransform t = CGAffineTransformIdentity;
        if (gok(mat)) { auto F = [&](int i) { return (s32)r32(mat + 4 * i) / 65536.0; }; t = CGAffineTransformMake(F(0), F(1), F(2), F(3), 0, 0); }
        CTFontRef font = f->ct; CGGlyph gl = idx ? c : ct_glyph(f, c, font);
        CGPathRef p = CTFontCreatePathForGlyph(font, gl, &t);
        if (p) { PathOut P; CGPathApply(p, &P, path_el); close_path(P); o.swap(P.o); CGPathRelease(p); }
        if (font != f->ct) CFRelease(font);
    } else return 0xffffffff;
    if (!buf || !cb) return o.size();
    if (cb < o.size()) return 0xffffffff;
    memcpy(gptr(buf), o.data(), o.size()); return o.size();
}
static u32 outline_tm(DC* d, u32 cb, u32 p) {
    RFont* f = outline_font(d); Face* F = f->f; const Metrics& m = f->m;
    std::string names[4] = {F->family, F->full, F->style.empty() ? "Regular" : F->style, F->full};
    u32 sz = 212; for (auto& n : names) sz += n.size() + 1;
    if (!p) return sz;
    std::vector<u8> b(sz); auto W = [&](int o, s32 v) { memcpy(&b[o], &v, 4); };
    W(0, sz); memcpy(&b[61], F->panose, 10);
    W(72, (m.italic ? 1 : 0) | (m.weight >= 600 ? 0x20 : 0x40)); W(80, 1); W(84, m.italic ? 1 : 0); W(88, m.italic ? -120 : 0); W(92, F->upem);
    W(96, m.ascent); W(100, -m.descent); W(104, m.elead);
    double k = f->em / F->upem; W(108, lround(F->caph * k)); W(112, lround(F->xh * k));
    CGRect bb = CGFontGetFontBBox(F->cg);
    W(116, lround(bb.origin.x * k)); W(120, lround((bb.origin.y + bb.size.height) * k)); W(124, lround((bb.origin.x + bb.size.width) * k)); W(128, lround(bb.origin.y * k));
    W(132, m.ascent); W(136, -m.descent); W(140, m.elead); W(144, 8);
    int e = lround(f->em * 0.65);
    W(148, e); W(152, e); W(160, e / 3); W(164, e); W(168, e); W(176, e * 2 / 3);
    W(180, f->ulw); W(184, m.ascent / 3); W(188, f->ulw); W(192, -f->ulpos);
    u32 o = 212; for (int i = 0; i < 4; i++) { W(196 + 4 * i, o); memcpy(&b[o], names[i].c_str(), names[i].size()); o += names[i].size() + 1; }
    u32 n = std::min(cb, sz); memcpy(gptr(p), b.data(), n);
    if (n >= 60) put_tm(p + 4, m, false, d->sx(), d->sy());
    return n;
}
static u32 chr(DC* d, u32 c, bool wide) {
    if (wide) return c & 0xffff;
    char ch = c & 255; RFont* f = dc_font(d);
    auto w = widen(&ch, 1, f->r ? 0 : f->m.charset); return w.empty() ? 0 : w[0];
}
static int add_res(std::string path) {
    load_fonts();
    std::vector<u8> d; std::string got;
    for (std::string t : {path, "C:\\WINDOWS\\FONTS\\" + path, "C:\\WINDOWS\\SYSTEM\\" + path}) if (vfs_load(t, d)) { got = t; break; }
    if (got.empty()) return 0;
    if (lower(got).ends_with(".fot")) {  // .fot stub: find the embedded .ttf name
        std::string s(d.begin(), d.end()), l = lower(s); size_t k = l.find(".ttf");
        if (k == s.npos) return 0;
        size_t b = k; while (b > 0 && (u8)s[b - 1] >= 32) b--;
        return add_res(s.substr(b, k + 4 - b));
    }
    std::string base = lower(got.substr(got.find_last_of("\\/") + 1));
    for (auto& f : faces) if (f->file == base) return 1;
    return add_font_data(d, base, true);
}

}  // namespace gdi

using namespace gdi;
#define DCARG(v, i, fail) DC* v = dc_get(a[i]); if (!v) return fail
#define U16(s) ((const u16*)(s).data())

// ---------- helpers ----------
static RFont* helper_font(DC* d, u32 font) {
    init();
    if (Font* f = as<Font>(font)) return d ? font_realize(f->lf, d->sx(), d->sy()) : font_realize(f->lf);
    return d ? dc_font(d) : font_realize(as<Font>(g_stock[17])->lf);
}
void gdi_text(u32 dc, int x, int y, const std::string& s, u32 color, u32 font) {
    DC* d = dc_get(dc); if (!d) return;
    auto w = widen(s.data(), s.size());
    TextOpts o; o.usecolor = true; o.color = color; o.nobg = true; o.noalign = true; o.font = helper_font(d, font);
    text_out(d, d->dx(x), d->dy(y), U16(w), w.size(), o);
}
void gdi_text_size(u32 dc, const std::string& s, int& w, int& h, u32 font) {
    DC* d = dc_get(dc); RFont* f = helper_font(d, font);
    auto t = widen(s.data(), s.size());
    w = text_width(d, f, U16(t), t.size()); h = f->m.height;
}
u32 gdi_make_font(int height, bool bold, const std::string& face) {
    init(); LogFont lf; lf.height = height; lf.weight = bold ? 700 : 400; lf.charset = 1;
    strncpy(lf.face, face.empty() ? "MS Sans Serif" : face.c_str(), 31);
    return font_new(lf);
}

// ---------- API ----------
static u32 create_font(const Args& a, const std::string& face) {
    init(); LogFont lf;
    lf.height = a.i(0); lf.width = a.i(1); lf.esc = a.i(2); lf.orient = a.i(3); lf.weight = a.i(4);
    lf.italic = a[5]; lf.underline = a[6]; lf.strike = a[7]; lf.charset = a[8]; lf.outprec = a[9]; lf.clipprec = a[10]; lf.quality = a[11]; lf.pitch = a[12];
    strncpy(lf.face, face.c_str(), 31); return font_new(lf);
}
GAPI(CreateFontA, 14) { return create_font(a, gstr(a[13])); }
GAPI(CreateFontW, 14) { return create_font(a, narrow_s(wide_g(a[13], -1))); }
GAPI(CreateFontIndirectA, 1) { init(); return gok(a[0]) ? font_new(logfont_a(a[0])) : 0; }
GAPI(CreateFontIndirectW, 1) { init(); return gok(a[0]) ? font_new(logfont_w(a[0])) : 0; }

static std::u16string gtext(DC* d, u32 p, int n, bool wide) {
    if (n <= 0 || !gok(p)) return {};
    n = std::min(n, 1 << 20);
    return wide ? wide_g(p, n) : widen_g(p, n, d);
}
static u32 ext_text(DC* d, int x, int y, u32 fl, u32 prc, u32 ps, int n, u32 pdx, bool wide) {
    bool gi = fl & 0x10;
    auto s = gtext(d, ps, n, wide || gi);
    TextOpts o; o.flags = fl; o.glyphs = gi; Rc r;
    if (gok(prc)) { r = d->devrc(getrc(prc)); o.rc = &r; }
    std::vector<int> adv;
    if (gok(pdx) && (int)s.size() == n) {
        int k = fl & 0x2000 ? 8 : 4;
        for (int i = 0; i < n; i++) adv.push_back((int)lround((s32)r32(pdx + k * i) * d->sx()));
        o.adv = adv.data();
    }
    if (d->align & 1) { x = d->pos.x; y = d->pos.y; }
    if (g_verbose && !s.empty()) logf("TextOut(%d,%d): %s", x, y, narrow_s(s).c_str());
    text_out(d, d->dx(x), d->dy(y), U16(s), s.size(), o);
    return 1;
}
GAPI(TextOutA, 5) { DCARG(d, 0, 0); return ext_text(d, a.i(1), a.i(2), 0, 0, a[3], a.i(4), 0, false); }
GAPI(TextOutW, 5) { DCARG(d, 0, 0); return ext_text(d, a.i(1), a.i(2), 0, 0, a[3], a.i(4), 0, true); }
GAPI(ExtTextOutA, 8) { DCARG(d, 0, 0); return ext_text(d, a.i(1), a.i(2), a[3], a[4], a[5], a.i(6), a[7], false); }
GAPI(ExtTextOutW, 8) { DCARG(d, 0, 0); return ext_text(d, a.i(1), a.i(2), a[3], a[4], a[5], a.i(6), a[7], true); }
GAPI(PolyTextOutA, 3) {
    DCARG(d, 0, 0);
    for (int i = 0; i < a.i(2); i++) { u32 p = a[1] + 40 * i; ext_text(d, r32(p), r32(p + 4), r32(p + 16), p + 20, r32(p + 12), r32(p + 8), r32(p + 36), false); }
    return 1;
}
static int LX(DC* d, int v) { return (int)lround(v / fabs(d->sx())); }
static int LY(DC* d, int v) { return (int)lround(v / fabs(d->sy())); }
static u32 extent(const Args& a, bool wide, bool gi = false) {
    DCARG(d, 0, 0); if (!a[3]) return 0;
    auto s = gtext(d, a[1], a.i(2), wide || gi); RFont* f = dc_font(d); int w = 0;
    for (char16_t c : s) w += advance(d, glyph(f, c, gi), c);
    putpt(a[3], LX(d, w), LY(d, f->m.height)); return 1;
}
GAPI(GetTextExtentPoint32A, 4) { return extent(a, false); }
GAPI(GetTextExtentPoint32W, 4) { return extent(a, true); }
GAPI(GetTextExtentPointA, 4) { return extent(a, false); }
GAPI(GetTextExtentPointW, 4) { return extent(a, true); }
GAPI(GetTextExtentPointI, 4) { return extent(a, true, true); }
static u32 extent_ex(const Args& a, bool wide) {
    DCARG(d, 0, 0);
    auto s = gtext(d, a[1], a.i(2), wide); RFont* f = dc_font(d); int w = 0, fit = 0; bool full = false;
    for (size_t i = 0; i < s.size(); i++) {
        w += advance(d, glyph(f, s[i]), s[i]); int lw = LX(d, w);
        if (a[4] && lw > a.i(3)) full = true;
        if (!full) { fit++; if (a[5]) w32(a[5] + 4 * i, lw); }
    }
    if (a[4]) w32(a[4], fit);
    putpt(a[6], LX(d, w), LY(d, f->m.height)); return 1;
}
GAPI(GetTextExtentExPointA, 7) { return extent_ex(a, false); }
GAPI(GetTextExtentExPointW, 7) { return extent_ex(a, true); }
GAPI(GetTextMetricsA, 2) { DCARG(d, 0, 0); if (!a[1]) return 0; put_tm(a[1], dc_font(d)->m, false, d->sx(), d->sy()); return 1; }
GAPI(GetTextMetricsW, 2) { DCARG(d, 0, 0); if (!a[1]) return 0; put_tm(a[1], dc_font(d)->m, true, d->sx(), d->sy()); return 1; }
GAPI(GetOutlineTextMetricsA, 3) { DCARG(d, 0, 0); return outline_tm(d, a[1], a[2]); }
GAPI(GetTextFaceA, 3) {
    DCARG(d, 0, 0); auto& f = dc_font(d)->face;
    if (!a[2]) return f.size() + 1;
    if (a.i(1) <= 0) return 0;
    gstrcpy(a[2], f, a[1]); return std::min<u32>(f.size(), a[1] - 1) + 1;
}
GAPI(GetTextFaceW, 3) {
    DCARG(d, 0, 0); auto& f = dc_font(d)->face;
    if (!a[2]) return f.size() + 1;
    if (a.i(1) <= 0) return 0;
    put_str(a[2], f, a[1], true); return std::min<u32>(f.size(), a[1] - 1) + 1;
}
GAPI(GetTextCharset, 1) { DCARG(d, 0, 1); return dc_font(d)->m.charset; }
GAPI(GetTextCharsetInfo, 3) { DCARG(d, 0, 1); if (a[1]) { memset(gptr(a[1]), 0, 24); w32(a[1], 1); w32(a[1] + 16, 1); } return dc_font(d)->m.charset; }
GAPI(GetFontLanguageInfo, 1) { return 0; }
GAPI(GetAspectRatioFilterEx, 2) { putpt(a[1], 0, 0); return 1; }

static u32 char_width(const Args& a, bool wide, bool flt) {
    DCARG(d, 0, 0); if (a[2] < a[1] || a[2] - a[1] > 65536 || !a[3]) return 0;
    RFont* f = dc_font(d);
    for (u32 c = a[1]; c <= a[2]; c++) {
        int w = LX(d, glyph(f, chr(d, c, wide)).adv);
        if (flt) wr<float>(a[3] + 4 * (c - a[1]), w); else w32(a[3] + 4 * (c - a[1]), w);
    }
    return 1;
}
GAPI(GetCharWidthA, 4) { return char_width(a, false, false); }
GAPI(GetCharWidthW, 4) { return char_width(a, true, false); }
GAPI(GetCharWidth32A, 4) { return char_width(a, false, false); }
GAPI(GetCharWidth32W, 4) { return char_width(a, true, false); }
GAPI(GetCharWidthFloatA, 4) { return char_width(a, false, true); }
GAPI(GetCharWidthFloatW, 4) { return char_width(a, true, true); }
static u32 abc(const Args& a, bool wide) {
    DCARG(d, 0, 0); if (a[2] < a[1] || a[2] - a[1] > 65536 || !a[3]) return 0;
    RFont* f = dc_font(d);
    for (u32 c = a[1]; c <= a[2]; c++) {
        const Glyph& g = glyph(f, chr(d, c, wide)); u32 p = a[3] + 12 * (c - a[1]);
        int b = std::max(g.w, 1);
        w32(p, LX(d, g.l)); w32(p + 4, std::max(1, LX(d, b))); w32(p + 8, LX(d, g.adv - g.l - b));
    }
    return 1;
}
GAPI(GetCharABCWidthsA, 4) { return abc(a, false); }
GAPI(GetCharABCWidthsW, 4) { return abc(a, true); }
GAPI(GetKerningPairsA, 3) { return 0; }
GAPI(GetKerningPairsW, 3) { return 0; }
GAPI(GetGlyphOutlineA, 7) { DCARG(d, 0, 0xffffffff); return glyph_outline(d, a[2] & 0x80 ? a[1] : chr(d, a[1], false), a[2], a[3], a[4], a[5], a[6]); }
GAPI(GetGlyphOutlineW, 7) { DCARG(d, 0, 0xffffffff); return glyph_outline(d, a[1] & 0xffff, a[2], a[3], a[4], a[5], a[6]); }
static u32 glyph_idx(const Args& a, bool wide) {
    DCARG(d, 0, 0xffffffff); RFont* f = outline_font(d);
    auto s = gtext(d, a[1], a.i(2), wide);
    for (size_t i = 0; i < s.size(); i++) {
        UniChar u = s[i]; CGGlyph g = 0; CTFontGetGlyphsForCharacters(f->ct, &u, &g, 1);
        w16(a[3] + 2 * i, !g && (a[4] & 1) ? 0xffff : g);
    }
    return s.size();
}
GAPI(GetGlyphIndicesA, 5) { return glyph_idx(a, false); }
GAPI(GetGlyphIndicesW, 5) { return glyph_idx(a, true); }
GAPI(GetFontData, 5) {
    DCARG(d, 0, 0xffffffff); RFont* f = dc_font(d); if (!f->f || !a[1]) return 0xffffffff;
    auto t = table(f->f->cg, __builtin_bswap32(a[1]));
    if (t.empty() || a[2] > t.size()) return 0xffffffff;
    u32 n = t.size() - a[2];
    if (!a[3] || !a[4]) return n;
    n = std::min(n, a[4]); memcpy(gptr(a[3]), t.data() + a[2], n); return n;
}
GAPI(GetRasterizerCaps, 2) { if (!a[0] || a[1] < 6) return 0; w16(a[0], 6); w16(a[0] + 2, 3); w16(a[0] + 4, 0x409); return 1; }

GAPI(EnumFontsA, 4) { return enum_fonts(gstr(a[1]), 1, a[2], a[3], false); }
GAPI(EnumFontsW, 4) { return enum_fonts(narrow_s(wide_g(a[1], -1)), 1, a[2], a[3], true); }
GAPI(EnumFontFamiliesA, 4) { return enum_fonts(gstr(a[1]), 1, a[2], a[3], false); }
GAPI(EnumFontFamiliesW, 4) { return enum_fonts(narrow_s(wide_g(a[1], -1)), 1, a[2], a[3], true); }
GAPI(EnumFontFamiliesExA, 5) { if (!gok(a[1])) return 0; LogFont l = logfont_a(a[1]); return enum_fonts(l.face, l.charset, a[2], a[3], false); }
GAPI(EnumFontFamiliesExW, 5) { if (!gok(a[1])) return 0; LogFont l = logfont_w(a[1]); return enum_fonts(l.face, l.charset, a[2], a[3], true); }
GAPI(AddFontResourceA, 1) { return gok(a[0]) ? add_res(gstr(a[0])) : 0; }
GAPI(AddFontResourceW, 1) { return gok(a[0]) ? add_res(narrow_s(wide_g(a[0], -1))) : 0; }
GAPI(AddFontResourceExA, 3) { return gok(a[0]) ? add_res(gstr(a[0])) : 0; }
GAPI(RemoveFontResourceA, 1) { return 1; }
GAPI(RemoveFontResourceW, 1) { return 1; }
GAPI(RemoveFontResourceExA, 3) { return 1; }
GAPI(AddFontMemResourceEx, 4) {
    load_fonts(); if (!gok(a[0]) || !a[1]) return 0;
    int n = add_font_data({MEM + a[0], MEM + a[0] + a[1]}, "mem", true);
    if (a[3]) w32(a[3], n);
    return n ? 0x1000 : 0;
}
GAPI(RemoveFontMemResourceEx, 1) { return 1; }
GAPI(CreateScalableFontResourceA, 4) {
    if (!gok(a[1]) || !gok(a[2])) return 0;
    std::string t = gstr(a[2]);
    if (gok(a[3]) && *gstr(a[3]) && t.find('\\') == t.npos) { std::string dir = gstr(a[3]); if (dir.back() != '\\') dir += '\\'; t = dir + t; }
    VFile* f = vfs_open(gstr(a[1]), true, true, true); if (!f) return 0;
    std::string blob = std::string("FOT\0", 4) + t + '\0';
    vfs_write(f, blob.data(), blob.size()); vfs_close(f); return 1;
}

// ---------- user32 text ----------
static u32 dtext(const Args& a, bool wide, bool ex) {
    DCARG(d, 0, 0); if (!gok(a[3])) return 0;
    int n = a.i(2); if (n < -1) n = -1;
    auto s = wide ? wide_g(a[1], n) : widen_g(a[1], n, d);
    u32 fl = a[4]; int tab = 8, lm = 0, rm = 0;
    if (fl & 0x80) { tab = (fl >> 8) & 255; fl &= 0xff; }
    u32 p = ex ? a[5] : 0;
    if (gok(p)) { if (r32(p + 4)) tab = r32(p + 4); lm = r32(p + 8); rm = r32(p + 12); w32(p + 16, s.size()); }
    Rc r = getrc(a[3]);
    int h = draw_text(d, s, r, fl, tab, lm, rm);
    if (fl & 0x400) putrc(a[3], r);
    return h;
}
UAPI(DrawTextA, 5) { return dtext(a, false, false); }
UAPI(DrawTextW, 5) { return dtext(a, true, false); }
UAPI(DrawTextExA, 6) { return dtext(a, false, true); }
UAPI(DrawTextExW, 6) { return dtext(a, true, true); }

static std::vector<int> tabs(DC* d, RFont* f, const std::u16string& s, int n, u32 pt, int org, int& w) {
    std::vector<int> adv(s.size()); int x = 0, def = std::max(1, 8 * f->m.avg);
    std::vector<int> st; for (int i = 0; i < n && gok(pt) && i < 256; i++) st.push_back(abs((int)lround((s32)r32(pt + 4 * i) * d->sx())));
    if (st.size() == 1 && st[0] > 0) { def = st[0]; st.clear(); }
    for (size_t i = 0; i < s.size(); i++) {
        int a;
        if (s[i] == '\t') {
            int nx = -1; for (int t : st) if (t + org > x) { nx = t + org; break; }
            if (nx < 0) nx = org + ((x - org) / def + 1) * def;
            a = std::max(0, nx - x);
        } else a = advance(d, glyph(f, s[i]), s[i]);
        adv[i] = a; x += a;
    }
    w = x; return adv;
}
static u32 tabbed(const Args& a, bool wide, bool draw) {
    DCARG(d, 0, 0); int k = draw ? 3 : 1;
    auto s = gtext(d, a[k], a.i(k + 1), wide); RFont* f = dc_font(d); int w;
    int org = draw ? d->dx(a.i(7)) - d->dx(a.i(1)) : 0;
    auto adv = tabs(d, f, s, a.i(k + 2), a[k + 3], org, w);
    if (draw) {
        for (auto& c : s) if (c == '\t') c = ' ';
        TextOpts o; o.adv = adv.data(); o.noalign = true;
        text_out(d, d->dx(a.i(1)), d->dy(a.i(2)), U16(s), s.size(), o);
    }
    return (LX(d, w) & 0xffff) | (LY(d, f->m.height) << 16);
}
UAPI(TabbedTextOutA, 8) { return tabbed(a, false, true); }
UAPI(TabbedTextOutW, 8) { return tabbed(a, true, true); }
UAPI(GetTabbedTextExtentA, 5) { return tabbed(a, false, false); }
UAPI(GetTabbedTextExtentW, 5) { return tabbed(a, true, false); }
