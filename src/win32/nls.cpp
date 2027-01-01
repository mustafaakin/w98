// Locale, code pages, character classification and string helpers.
#include "k32.h"
#include <cmath>
#define K(n, c) KAPI("kernel32.dll", n, c)
static const u16 cp437[128] = {0xc7,0xfc,0xe9,0xe2,0xe4,0xe0,0xe5,0xe7,0xea,0xeb,0xe8,0xef,0xee,0xec,0xc4,0xc5,0xc9,0xe6,0xc6,0xf4,0xf6,0xf2,0xfb,0xf9,0xff,0xd6,0xdc,0xa2,0xa3,0xa5,0x20a7,0x192,0xe1,0xed,0xf3,0xfa,0xf1,0xd1,0xaa,0xba,0xbf,0x2310,0xac,0xbd,0xbc,0xa1,0xab,0xbb,0x2591,0x2592,0x2593,0x2502,0x2524,0x2561,0x2562,0x2556,0x2555,0x2563,0x2551,0x2557,0x255d,0x255c,0x255b,0x2510,0x2514,0x2534,0x252c,0x251c,0x2500,0x253c,0x255e,0x255f,0x255a,0x2554,0x2569,0x2566,0x2560,0x2550,0x256c,0x2567,0x2568,0x2564,0x2565,0x2559,0x2558,0x2552,0x2553,0x256b,0x256a,0x2518,0x250c,0x2588,0x2584,0x258c,0x2590,0x2580,0x3b1,0xdf,0x393,0x3c0,0x3a3,0x3c3,0xb5,0x3c4,0x3a6,0x398,0x3a9,0x3b4,0x221e,0x3c6,0x3b5,0x2229,0x2261,0xb1,0x2265,0x2264,0x2320,0x2321,0xf7,0x2248,0xb0,0x2219,0xb7,0x221a,0x207f,0xb2,0x25a0,0xa0};
static const u16 cp850[128] = {0xc7,0xfc,0xe9,0xe2,0xe4,0xe0,0xe5,0xe7,0xea,0xeb,0xe8,0xef,0xee,0xec,0xc4,0xc5,0xc9,0xe6,0xc6,0xf4,0xf6,0xf2,0xfb,0xf9,0xff,0xd6,0xdc,0xf8,0xa3,0xd8,0xd7,0x192,0xe1,0xed,0xf3,0xfa,0xf1,0xd1,0xaa,0xba,0xbf,0xae,0xac,0xbd,0xbc,0xa1,0xab,0xbb,0x2591,0x2592,0x2593,0x2502,0x2524,0xc1,0xc2,0xc0,0xa9,0x2563,0x2551,0x2557,0x255d,0xa2,0xa5,0x2510,0x2514,0x2534,0x252c,0x251c,0x2500,0x253c,0xe3,0xc3,0x255a,0x2554,0x2569,0x2566,0x2560,0x2550,0x256c,0xa4,0xf0,0xd0,0xca,0xcb,0xc8,0x131,0xcd,0xce,0xcf,0x2518,0x250c,0x2588,0x2584,0xa6,0xcc,0x2580,0xd3,0xdf,0xd4,0xd2,0xf5,0xd5,0xb5,0xfe,0xde,0xda,0xdb,0xd9,0xfd,0xdd,0xaf,0xb4,0xad,0xb1,0x2017,0xbe,0xb6,0xa7,0xf7,0xb8,0xb0,0xa8,0xb7,0xb9,0xb3,0xb2,0x25a0,0xa0};

static const u16* oem(u32 cp) { return cp == 1 || cp == 437 ? cp437 : cp == 850 ? cp850 : nullptr; }
static u16 dec1(u32 cp, u8 c) {
    if (c < 0x80) return c;
    if (auto* t = oem(cp)) return t[c - 0x80];
    if (cp == 28591) return c;
    return cp_to_w(c);
}
static bool enc1(u32 cp, u16 c, u8& o) {
    if (c < 0x80) { o = c; return true; }
    if (auto* t = oem(cp)) { for (int i = 0; i < 128; i++) if (t[i] == c) { o = 0x80 + i; return true; } return false; }
    if (cp == 28591) { o = c; return c < 256; }
    o = w_to_cp(c); return o != '?';
}
static bool cp_ok(u32 cp) {
    switch (cp) { case 0: case 1: case 2: case 3: case 437: case 850: case 1250: case 1251: case 1252: case 1253: case 1254: case 1257: case 20127: case 28591: case 65001: return true; }
    return false;
}
K(GetACP, 0) { return 1252; }
K(GetOEMCP, 0) { return 437; }
K(GetConsoleCP, 0) { return 437; }
K(GetConsoleOutputCP, 0) { return 437; }
K(IsValidCodePage, 1) { return a[0] > 3 && cp_ok(a[0]); }
K(GetCPInfo, 2) {
    if (!cp_ok(a[0])) return k_err(87);
    memset(gptr(a[1]), 0, 20); w32(a[1], a[0] == 65001 ? 4 : 1); w8(a[1] + 4, '?'); return 1;
}
K(IsDBCSLeadByte, 1) { return 0; }
K(IsDBCSLeadByteEx, 2) { return 0; }
K(EnumSystemCodePagesA, 2) {
    for (auto s : {"437", "850", "1252", "28591", "65001"}) { GStr g{std::string(s)}; if (!guest_call(a[0], {g})) break; }
    return 1;
}

K(MultiByteToWideChar, 6) {
    u32 cp = a[0], src = a[2], dst = a[4]; int n = a.i(3), cap = a.i(5);
    if (!src || !n || cap < 0) return k_err(87);
    if (n < 0) n = strlen(gstr(src)) + 1;
    if (cp == 65001) {
        wstr w;
        for (int i = 0; i < n;) {
            u32 c = r8(src + i++), k = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
            if (k) c &= 0x3f >> k;
            while (k-- && i < n) c = c << 6 | (r8(src + i++) & 0x3f);
            if (c >= 0x10000) { c -= 0x10000; w += char16_t(0xd800 + (c >> 10)); w += char16_t(0xdc00 + (c & 0x3ff)); } else w += char16_t(c);
        }
        if (!cap) return w.size();
        if ((int)w.size() > cap) return k_err(122);
        memcpy(gptr(dst), w.data(), 2 * w.size()); return w.size();
    }
    if (!cap) return n;
    if (n > cap) return k_err(122);
    for (int i = 0; i < n; i++) w16(dst + 2 * i, dec1(cp, r8(src + i)));
    return n;
}
K(WideCharToMultiByte, 8) {
    u32 cp = a[0], src = a[2], dst = a[4]; int n = a.i(3), cap = a.i(5);
    if (!src || !n || cap < 0) return k_err(87);
    if (n < 0) n = wlen(src) + 1;
    if (cp == 65001) {
        std::string o;
        for (int i = 0; i < n; i++) {
            u32 c = r16(src + 2 * i);
            if (c >= 0xd800 && c < 0xdc00 && i + 1 < n) { c = 0x10000 + ((c - 0xd800) << 10) + (r16(src + 2 * ++i) & 0x3ff); }
            if (c < 0x80) o += char(c);
            else if (c < 0x800) { o += char(0xc0 | c >> 6); o += char(0x80 | (c & 63)); }
            else if (c < 0x10000) { o += char(0xe0 | c >> 12); o += char(0x80 | (c >> 6 & 63)); o += char(0x80 | (c & 63)); }
            else { o += char(0xf0 | c >> 18); o += char(0x80 | (c >> 12 & 63)); o += char(0x80 | (c >> 6 & 63)); o += char(0x80 | (c & 63)); }
        }
        if (!cap) return o.size();
        if ((int)o.size() > cap) return k_err(122);
        memcpy(gptr(dst), o.data(), o.size()); return o.size();
    }
    if (!cap) return n;
    if (n > cap) return k_err(122);
    u8 def = a[6] ? r8(a[6]) : '?'; bool used = false;
    for (int i = 0; i < n; i++) {
        u8 o; u16 c = r16(src + 2 * i);
        if (!enc1(cp, c, o)) {
            // best fit for common lookalikes, else default char
            if (c >= 0x100 && c < 0x180) { static const char* bf = "AaAaAaCcCcCcCcDdDdEeEeEeEeEeGgGgGgGgHhHhIiIiIiIiIiJjJjKkkLlLlLlLlLlNnNnNnnNnOoOoOoOoRrRrRrSsSsSsSsTtTtTtUuUuUuUuUuUuWwYyYZzZzZzs"; o = bf[c - 0x100]; }
            else { o = def; used = true; }
        }
        w8(dst + i, o);
    }
    if (a[7]) w32(a[7], used);
    return n;
}

// ---- classification ----
static u16 ctype1(u32 c) {
    u16 t = 0;
    if (c < 0x80) {
        if (isupper(c)) t |= 0x101; if (islower(c)) t |= 0x102; if (isdigit(c)) t |= 4; if (isspace(c)) t |= 8;
        if (ispunct(c)) t |= 0x10; if (iscntrl(c)) t |= 0x20; if (c == ' ' || c == '\t') t |= 0x40; if (isxdigit(c)) t |= 0x80;
        return t;
    }
    if (c < 0xa0) return 0x20;
    if (c == 0xa0) return 0x48;
    if (c < 0xc0) {
        if (c == 0xaa || c == 0xb5 || c == 0xba) return 0x112;
        if (c == 0xb2 || c == 0xb3 || c == 0xb9) return 0x14;
        if (c == 0xad) return 0x30;
        return 0x10;
    }
    if (c < 0x100) {
        if (c == 0xd7 || c == 0xf7) return 0x10;
        if (c == 0xdf || c >= 0xe0) return 0x102;
        return 0x101;
    }
    if (w_lower(c) != c) return 0x101;
    if (w_upper(c) != c) return 0x102;
    if (c < 0x250 || (c >= 0x370 && c < 0x530)) return 0x100;
    if (c >= 0x2b0 && c < 0x300) return 0x10;
    if (c >= 0x2000 && c <= 0x200a) return 0x48;
    if (c >= 0x2000 && c < 0x2c00) return 0x10;
    if (c >= 0x3000) return c < 0xd800 ? 0x100 : 0;
    return 0x100;
}
static u16 ctype(u32 type, u32 c) {
    u16 t = ctype1(c);
    if (type == 1) return t;
    if (type == 2) {
        if (t & 0x100) return 1;
        if (c >= '0' && c <= '9') return 2;
        if (c == '+' || c == '-') return 4;
        if (c == '#' || c == '$' || c == '%' || c == 0xb0) return 5;
        if (c == ',' || c == '.' || c == '/' || c == ':') return 7;
        if (c == '\n' || c == '\r' || (c >= 0x1c && c <= 0x1e)) return 8;
        if (c == '\t' || c == 0xb || c == 0x1f) return 9;
        if (c == ' ' || c == 0xc) return 0xa;
        if (t & 0x20) return 0;
        return 0xb;
    }
    if (type == 4) {
        u16 r = 0;
        if (t & 0x100) r |= 0x8000;
        if (c < 0x80 && ispunct(c)) r |= 0x400;
        if (c < 0x80 && strchr("$+<=>^`|~", c ? c : 1)) r |= 8;
        if (c >= 0x80 && (t & 0x10)) r |= 8;
        return r;
    }
    return 0;
}
static u32 strtype(u32 type, const wstr& s, u32 out) {
    if (type != 1 && type != 2 && type != 4) return k_err(1004);
    for (size_t i = 0; i < s.size(); i++) w16(out + 2 * i, ctype(type, s[i]));
    return 1;
}
static wstr agetw(u32 p, int n) { if (n < 0) n = strlen(gstr(p)) + 1; return widen(aget(p, n)); }
static wstr wgetn(u32 p, int n) { if (n < 0) n = wlen(p) + 1; return wget(p, n); }
K(GetStringTypeA, 5) { return strtype(a[1], agetw(a[2], a.i(3)), a[4]); }
K(GetStringTypeExA, 5) { return strtype(a[1], agetw(a[2], a.i(3)), a[4]); }
K(GetStringTypeW, 4) { return strtype(a[0], wgetn(a[1], a.i(2)), a[3]); }
K(GetStringTypeExW, 5) { return strtype(a[1], wgetn(a[2], a.i(3)), a[4]); }

// ---- collation ----
static u16 fold(u16 c) {
    static const char* l1 = "aaaaaaaceeeeiiiidnooooo/ouuuuyts";
    c = w_lower(c);
    if (c >= 0xe0 && c <= 0xff) return l1[c - 0xe0];
    return c;
}
static int collate(wstr x, wstr y, u32 f) {
    while (!x.empty() && !x.back()) x.pop_back();
    while (!y.empty() && !y.back()) y.pop_back();
    if (f & 4) {
        auto strip = [](wstr& s) { wstr o; for (auto c : s) if (!(ctype1(c) & 0x18)) o += c; s = o; };
        strip(x); strip(y);
    }
    size_t n = std::min(x.size(), y.size());
    for (size_t i = 0; i < n; i++) {
        u16 p = fold(x[i]), q = fold(y[i]);
        if (p != q) return p < q ? -1 : 1;
    }
    if (x.size() != y.size()) return x.size() < y.size() ? -1 : 1;
    if (!(f & 2)) for (size_t i = 0; i < n; i++) {
        u16 p = w_lower(x[i]), q = w_lower(y[i]);
        if (p != q) return p < q ? -1 : 1;
    }
    if (!(f & 0x11)) for (size_t i = 0; i < n; i++) if (x[i] != y[i]) return x[i] == w_lower(x[i]) ? -1 : 1;
    return 0;
}
static u32 cmpres(const wstr& x, const wstr& y, u32 f) { int r = collate(x, y, f); return r < 0 ? 1 : r > 0 ? 3 : 2; }
K(CompareStringA, 6) {
    if (!a[2] || !a[4]) return k_err(87);
    return cmpres(widen(aget(a[2], a.i(3))), widen(aget(a[4], a.i(5))), a[1]);
}
K(CompareStringW, 6) {
    if (!a[2] || !a[4]) return k_err(87);
    return cmpres(wget(a[2], a.i(3)), wget(a[4], a.i(5)), a[1]);
}

static std::string sortkey(wstr s, u32 f) {
    while (!s.empty() && !s.back()) s.pop_back();
    std::string k;
    for (auto c : s) { u16 p = fold(c); k += char((p >> 8) % 255 + 1); k += char((p & 0xff) ? (p & 0xff) : 1); }
    k += char(1);
    if (!(f & 2)) for (auto c : s) k += char(w_lower(c) != fold(c) ? 3 : 2);
    k += char(1);
    if (!(f & 1)) for (auto c : s) k += char(c != w_lower(c) ? 3 : 2);
    k += char(0);
    return k;
}
static u32 lcmap(u32 f, wstr s, u32 dst, int cap, bool wide) {
    if (f & 0x400) {
        std::string k = sortkey(s, f);
        if (!cap) return k.size();
        if ((int)k.size() > cap) return k_err(122);
        memcpy(gptr(dst), k.data(), k.size()); return k.size();
    }
    for (auto& c : s) c = (f & 0x100) ? w_lower(c) : (f & 0x200) ? w_upper(c) : c;
    if (!cap) return s.size();
    if ((int)s.size() > cap) return k_err(122);
    if (wide) memcpy(gptr(dst), s.data(), 2 * s.size());
    else { std::string o = narrow(s); memcpy(gptr(dst), o.data(), o.size()); }
    return s.size();
}
K(LCMapStringA, 6) { if (!a[2] || !a[3]) return k_err(87); return lcmap(a[1], agetw(a[2], a.i(3)), a[4], a.i(5), false); }
K(LCMapStringW, 6) { if (!a[2] || !a[3]) return k_err(87); return lcmap(a[1], wgetn(a[2], a.i(3)), a[4], a.i(5), true); }

// ---- locale info ----
static const char* days[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};
static const char* months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
static std::map<u32, std::string>& linfo() {
    static std::map<u32, std::string> m;
    if (!m.empty()) return m;
    m = {
        {0x01, "0409"}, {0x02, "English (United States)"}, {0x03, "ENU"}, {0x04, "English"}, {0x05, "1"},
        {0x06, "United States"}, {0x07, "USA"}, {0x08, "United States"}, {0x09, "0409"}, {0x0a, "1"}, {0x0b, "437"},
        {0x0c, ","}, {0x0d, "1"}, {0x0e, "."}, {0x0f, ","}, {0x10, "3;0"}, {0x11, "2"}, {0x12, "1"}, {0x13, "0123456789"},
        {0x14, "$"}, {0x15, "USD"}, {0x16, "."}, {0x17, ","}, {0x18, "3;0"}, {0x19, "2"}, {0x1a, "2"}, {0x1b, "0"}, {0x1c, "0"},
        {0x1d, "/"}, {0x1e, ":"}, {0x1f, "M/d/yyyy"}, {0x20, "dddd, MMMM dd, yyyy"}, {0x21, "0"}, {0x22, "0"}, {0x23, "0"},
        {0x24, "1"}, {0x25, "0"}, {0x26, "0"}, {0x27, "0"}, {0x28, "AM"}, {0x29, "PM"},
        {0x50, ""}, {0x51, "-"}, {0x52, "3"}, {0x53, "0"}, {0x54, "1"}, {0x55, "0"}, {0x56, "1"}, {0x57, "0"}, {0x58, "244"},
        {0x59, "en"}, {0x5a, "US"}, {0x5b, "244"}, {0x5c, "en-US"}, {0x5d, "Default"},
        {0x67, "eng"}, {0x68, "USA"}, {0x6d, ""}, {0x72, "English (United States)"}, {0x73, "English"},
        {0x1001, "English"}, {0x1002, "United States"}, {0x1003, "h:mm:ss tt"}, {0x1004, "1252"}, {0x1005, "0"},
        {0x1006, "MMMM, yyyy"}, {0x1007, "US Dollar"}, {0x1008, "US Dollar"}, {0x1009, "1"}, {0x100a, "1"}, {0x100b, "0"},
        {0x100c, "6"}, {0x100d, "0"}, {0x100e, ""}, {0x100f, "0"}, {0x1010, "1"}, {0x1011, "10000"}, {0x1012, "037"},
        {0x1013, "Default"}, {0x1014, "0"},
    };
    for (int i = 0; i < 7; i++) { m[0x2a + i] = days[i]; m[0x31 + i] = std::string(days[i], 3); }
    for (int i = 0; i < 12; i++) { m[0x38 + i] = months[i]; m[0x44 + i] = std::string(months[i], 3); }
    return m;
}
static u32 thread_lcid = 0x409;
static bool lcid_ok(u32 l) { l &= 0xffff; return l == 0x409 || l == 0x400 || l == 0x800 || l == 0x7f || l == 0xc00 || l == 0 || l == 9 || l == 0x809; }
static u32 locale_info(u32 lcid, u32 type, u32 buf, int cap, bool wide) {
    u32 t = type & 0xffff;
    if (!lcid_ok(lcid)) { TRACE("GetLocaleInfo lcid %x", lcid); }
    auto& m = linfo(); auto it = m.find(t);
    if (it == m.end()) { logf("GetLocaleInfo: unknown type %x", type); return k_err(1004); }
    const std::string& s = it->second;
    if (type & 0x20000000) {
        u32 need = wide ? 2 : 4;
        if (!cap) return need;
        if (cap < (int)need) return k_err(122);
        w32(buf, strtoul(s.c_str(), nullptr, t == 1 || t == 9 ? 16 : 10)); return need;
    }
    if (!cap) return s.size() + 1;
    if ((int)s.size() + 1 > cap) return k_err(122);
    if (wide) atow(buf, s, cap); else gstrcpy(buf, s, cap);
    return s.size() + 1;
}
K(GetLocaleInfoA, 4) { return locale_info(a[0], a[1], a[2], a.i(3), false); }
K(GetLocaleInfoW, 4) { return locale_info(a[0], a[1], a[2], a.i(3), true); }
K(SetLocaleInfoA, 3) { linfo()[a[1] & 0xffff] = gstr(a[2]); return 1; }
K(SetLocaleInfoW, 3) { linfo()[a[1] & 0xffff] = wtoa(a[2]); return 1; }
K(GetUserDefaultLCID, 0) { return 0x409; }
K(GetSystemDefaultLCID, 0) { return 0x409; }
K(GetUserDefaultLangID, 0) { return 0x409; }
K(GetSystemDefaultLangID, 0) { return 0x409; }
K(GetUserDefaultUILanguage, 0) { return 0x409; }
K(GetSystemDefaultUILanguage, 0) { return 0x409; }
K(GetThreadLocale, 0) { return thread_lcid; }
K(SetThreadLocale, 1) { thread_lcid = (a[0] == 0x400 || a[0] == 0x800 || !a[0]) ? 0x409 : a[0]; return 1; }
K(IsValidLocale, 2) { return lcid_ok(a[0]); }
K(ConvertDefaultLocale, 1) { return (a[0] == 0x400 || a[0] == 0x800 || a[0] == 0 || a[0] == 9) ? 0x409 : a[0]; }
K(EnumSystemLocalesA, 2) { GStr s{std::string("00000409")}; guest_call(a[0], {s}); return 1; }
K(EnumSystemLocalesW, 2) { GStr s{widen("00000409")}; guest_call(a[0], {s}); return 1; }

static std::string calinfo(u32 t) {
    t &= 0xffff; auto& m = linfo();
    switch (t) {
    case 1: return "1"; case 2: return "Gregorian Calendar"; case 3: return "1"; case 4: return "A.D.";
    case 5: return m[0x1f]; case 6: return m[0x20]; case 0x2f: return m[0x1006]; case 0x30: return "2029";
    }
    if (t >= 7 && t <= 0x14) return m[0x2a + t - 7];
    if (t >= 0x15 && t <= 0x20) return m[0x38 + t - 0x15];
    if (t >= 0x22 && t <= 0x2d) return m[0x44 + t - 0x22];
    return "";
}
K(EnumCalendarInfoA, 4) {
    std::string s = calinfo(a[3]); if (s.empty()) return k_err(1004);
    GStr g{s}; guest_call(a[0], {g}); return 1;
}
K(EnumDateFormatsA, 3) { GStr g{linfo()[a[2] & 2 ? 0x20 : 0x1f]}; guest_call(a[0], {g}); return 1; }
K(EnumTimeFormatsA, 3) { GStr g{linfo()[0x1003]}; guest_call(a[0], {g}); return 1; }

// ---- date/time formatting ----
struct ST { u16 y, mo, dow, d, h, mi, s, ms; };
static ST get_st(u32 p) {
    ST t;
    if (p) memcpy(&t, gptr(p), 16);
    else { GBuf b(16); k_call("GetLocalTime", {b}); memcpy(&t, gptr(b), 16); }
    return t;
}
static int dow_of(int y, int m, int d) { static int t[] = {0, 3, 2, 5, 0, 3, 5, 1, 4, 6, 2, 4}; if (m < 3) y--; return (y + y / 4 - y / 100 + y / 400 + t[(m + 11) % 12] + d) % 7; }
static std::string fmt_dt(const std::string& f, ST t, bool date) {
    std::string o; char b[32];
    if (t.mo < 1 || t.mo > 12) t.mo = 1;
    int dw = (dow_of(t.y, t.mo, t.d) + 6) % 7;
    auto num = [&](int v, int n) { snprintf(b, sizeof b, n >= 2 ? "%02d" : "%d", v); o += b; };
    for (size_t i = 0; i < f.size();) {
        char c = f[i];
        if (c == '\'') {
            i++;
            if (i < f.size() && f[i] == '\'') { o += '\''; i++; continue; }
            while (i < f.size() && f[i] != '\'') o += f[i++];
            i++; continue;
        }
        int n = 1; while (i + n < f.size() && f[i + n] == c) n++;
        if (date && c == 'd') { if (n <= 2) num(t.d, n); else o += n == 3 ? std::string(days[dw], 3) : days[dw]; }
        else if (date && c == 'M') { if (n <= 2) num(t.mo, n); else o += n == 3 ? std::string(months[t.mo - 1], 3) : months[t.mo - 1]; }
        else if (date && c == 'y') { if (n <= 2) num(t.y % 100, n); else num(t.y, 4); }
        else if (date && c == 'g') o += "A.D.";
        else if (!date && c == 'h') num(t.h % 12 ? t.h % 12 : 12, n);
        else if (!date && c == 'H') num(t.h, n);
        else if (!date && c == 'm') num(t.mi, n);
        else if (!date && c == 's') num(t.s, n);
        else if (!date && c == 't') { std::string s = t.h < 12 ? "AM" : "PM"; o += n == 1 ? s.substr(0, 1) : s; }
        else { o += c; n = 1; }
        i += n;
    }
    return o;
}
static u32 fmt_out(const std::string& s, u32 buf, int cap, bool wide) {
    if (!cap) return s.size() + 1;
    if ((int)s.size() + 1 > cap) return k_err(122);
    if (wide) atow(buf, s, cap); else gstrcpy(buf, s, cap);
    return s.size() + 1;
}
static std::string dfmt(u32 f) { return linfo()[f & 2 ? 0x20 : f & 8 ? 0x1006 : 0x1f]; }
static std::string tfmt(u32 f) { std::string s = f & 1 ? "h" : f & 2 ? "h:mm" : "h:mm:ss"; if (!(f & 4)) s += " tt"; if (f & 8) s[0] = 'H'; return s; }
K(GetDateFormatA, 6) { return fmt_out(fmt_dt(a[3] ? gstr(a[3]) : dfmt(a[1]), get_st(a[2]), true), a[4], a.i(5), false); }
K(GetDateFormatW, 6) { return fmt_out(fmt_dt(a[3] ? wtoa(a[3]) : dfmt(a[1]), get_st(a[2]), true), a[4], a.i(5), true); }
K(GetTimeFormatA, 6) { return fmt_out(fmt_dt(a[3] ? gstr(a[3]) : tfmt(a[1]), get_st(a[2]), false), a[4], a.i(5), false); }
K(GetTimeFormatW, 6) { return fmt_out(fmt_dt(a[3] ? wtoa(a[3]) : tfmt(a[1]), get_st(a[2]), false), a[4], a.i(5), true); }
static std::string numfmt(const std::string& in, bool cur_) {
    double v = atof(in.c_str()); char b[64]; snprintf(b, sizeof b, "%.2f", fabs(v));
    std::string s = b; size_t d = s.find('.'); std::string ip = s.substr(0, d), o;
    for (size_t i = 0; i < ip.size(); i++) { if (i && (ip.size() - i) % 3 == 0) o += ','; o += ip[i]; }
    o += s.substr(d);
    if (cur_) return v < 0 ? "($" + o + ")" : "$" + o;
    return v < 0 ? "-" + o : o;
}
K(GetNumberFormatA, 6) { return fmt_out(numfmt(gstr(a[2]), false), a[4], a.i(5), false); }
K(GetCurrencyFormatA, 6) { return fmt_out(numfmt(gstr(a[2]), true), a[4], a.i(5), false); }

// ---- lstr* ----
K(lstrlenA, 1) { return strlen(gstr(a[0])); }
K(lstrlenW, 1) { return wlen(a[0]); }
K(lstrcpyA, 2) { if (!a[0] || !a[1]) return 0; memmove(gptr(a[0]), gptr(a[1]), strlen(gstr(a[1])) + 1); return a[0]; }
K(lstrcpyW, 2) { if (!a[0] || !a[1]) return 0; memmove(gptr(a[0]), gptr(a[1]), 2 * wlen(a[1]) + 2); return a[0]; }
K(lstrcpynA, 3) { if (a.i(2) > 0) gstrcpy(a[0], std::string(gstr(a[1]), strnlen(gstr(a[1]), a[2])), a[2]); return a[0]; }
K(lstrcpynW, 3) { if (a.i(2) > 0) wput(a[0], wget(a[1], std::min(wlen(a[1]), a[2])), a[2]); return a[0]; }
K(lstrcatA, 2) { strcat((char*)gptr(a[0]), gstr(a[1])); return a[0]; }
K(lstrcatW, 2) { memmove(gptr(a[0] + 2 * wlen(a[0])), gptr(a[1]), 2 * wlen(a[1]) + 2); return a[0]; }
K(lstrcmpA, 2) { return strcmp(gstr(a[0]), gstr(a[1])); }
K(lstrcmpiA, 2) { return strcasecmp(gstr(a[0]), gstr(a[1])); }
K(lstrcmpW, 2) { int r = wget(a[0]).compare(wget(a[1])); return r < 0 ? -1 : r > 0; }
K(lstrcmpiW, 2) { return collate(wget(a[0]), wget(a[1]), 1); }
K(MulDiv, 3) { return a[2] ? (u32)(s32)llround((double)a.i(0) * a.i(1) / a.i(2)) : -1; }

// ---- atoms ----
struct Atom { std::string name; int refs; };
static std::map<u16, Atom> atoms;
static u16 atom_find(const std::string& s) {
    if (s.size() > 1 && s[0] == '#') return atoi(s.c_str() + 1);
    for (auto& [k, v] : atoms) if (!strcasecmp(v.name.c_str(), s.c_str())) return k;
    return 0;
}
static u32 atom_add(const std::string& s) {
    if (s.empty() || s.size() > 255) return k_err(87);
    if (u16 k = atom_find(s)) { if (k >= 0xc000) atoms[k].refs++; return k; }
    u16 k = 0xc000; while (atoms.count(k)) k++;
    atoms[k] = {s, 1}; return k;
}
static u32 atom_del(u32 k) { auto it = atoms.find(k); if (it != atoms.end() && !--it->second.refs) atoms.erase(it); return 0; }
static std::string atom_name(u32 k) {
    k &= 0xffff;
    if (k && k < 0xc000) return "#" + std::to_string(k);
    auto it = atoms.find(k); return it == atoms.end() ? "" : it->second.name;
}
static u32 atom_get(u32 k, u32 b, u32 cap, bool w) {
    std::string s = atom_name(k); if (s.empty()) return k_err(6);
    if (w) return atow(b, s, cap);
    gstrcpy(b, s, cap); return cap ? strlen(gstr(b)) : 0;
}
#define ATOM_IN(x, conv) (x < 0x10000 ? std::string("#") + std::to_string(x) : std::string(conv(x)))
K(InitAtomTable, 1) { return 1; }
K(AddAtomA, 1) { return a[0] < 0x10000 ? a[0] : atom_add(gstr(a[0])); }
K(GlobalAddAtomA, 1) { return a[0] < 0x10000 ? a[0] : atom_add(gstr(a[0])); }
K(AddAtomW, 1) { return a[0] < 0x10000 ? a[0] : atom_add(wtoa(a[0])); }
K(GlobalAddAtomW, 1) { return a[0] < 0x10000 ? a[0] : atom_add(wtoa(a[0])); }
K(FindAtomA, 1) { u32 r = atom_find(ATOM_IN(a[0], gstr)); return r ? r : k_err(2); }
K(GlobalFindAtomA, 1) { u32 r = atom_find(ATOM_IN(a[0], gstr)); return r ? r : k_err(2); }
K(FindAtomW, 1) { u32 r = atom_find(ATOM_IN(a[0], wtoa)); return r ? r : k_err(2); }
K(GlobalFindAtomW, 1) { u32 r = atom_find(ATOM_IN(a[0], wtoa)); return r ? r : k_err(2); }
K(DeleteAtom, 1) { return atom_del(a[0]); }
K(GlobalDeleteAtom, 1) { return atom_del(a[0]); }
K(GetAtomNameA, 3) { return atom_get(a[0], a[1], a[2], false); }
K(GlobalGetAtomNameA, 3) { return atom_get(a[0], a[1], a[2], false); }
K(GetAtomNameW, 3) { return atom_get(a[0], a[1], a[2], true); }
K(GlobalGetAtomNameW, 3) { return atom_get(a[0], a[1], a[2], true); }

// ---- FormatMessage ----
static std::string sysmsg(u32 e) {
    static const std::map<u32, const char*> m = {
        {0, "The operation completed successfully."}, {1, "Incorrect function."}, {2, "The system cannot find the file specified."},
        {3, "The system cannot find the path specified."}, {4, "The system cannot open the file."}, {5, "Access is denied."},
        {6, "The handle is invalid."}, {8, "Not enough storage is available to process this command."}, {18, "There are no more files."},
        {21, "The device is not ready."}, {32, "The process cannot access the file because it is being used by another process."},
        {50, "The request is not supported."}, {80, "The file exists."}, {87, "The parameter is incorrect."},
        {112, "There is not enough space on the disk."}, {120, "This function is not supported on this system."},
        {122, "The data area passed to a system call is too small."}, {126, "The specified module could not be found."},
        {127, "The specified procedure could not be found."}, {183, "Cannot create a file when that file already exists."},
        {234, "More data is available."}, {259, "No more data is available."}, {998, "Invalid access to memory location."},
        {1223, "The operation was canceled by the user."},
        {0x80004001, "Not implemented"}, {0x80004002, "No such interface supported"}, {0x80004005, "Unspecified error"},
        {0x8007000e, "Not enough storage is available to complete this operation."}, {0x80070057, "The parameter is incorrect."},
        {0x80040154, "Class not registered"}, {0x800401f0, "CoInitialize has not been called."},
    };
    auto it = m.find(e);
    if (it == m.end() && (e & 0xffff0000) == 0x80070000) it = m.find(e & 0xffff);
    if (it != m.end()) return std::string(it->second) + "\r\n";
    char b[64]; snprintf(b, sizeof b, e > 0xffff ? "Error 0x%08X.\r\n" : "Error %u.\r\n", e); return b;
}
static bool modmsg(u32 mod, u32 id, std::string& out) {
    u32 sz, r = res_find(mod, 11, 1, &sz); if (!r) return false;
    for (u32 i = 0; i < r32(r); i++) {
        u32 b = r + 4 + 12 * i, lo = r32(b), hi = r32(b + 4), e = r + r32(b + 8);
        if (id < lo || id > hi) continue;
        for (u32 k = lo; k < id; k++) e += r16(e);
        out = r16(e + 2) & 1 ? wtoa(e + 4) : std::string(gstr(e + 4));
        return true;
    }
    return false;
}
static u32 format_message(const Args& a, bool wide) {
    u32 fl = a[0], src = a[1], id = a[2], buf = a[4], cap = a[5], args = a[6];
    std::string msg;
    if (fl & 0x400) msg = wide ? wtoa(src) : std::string(gstr(src));
    else if ((fl & 0x800) && modmsg(src, id, msg)) {}
    else if (fl & 0x1000) msg = sysmsg(id);
    else return k_err(317);
    std::string o;
    auto arg = [&](int i) -> u32 { return args ? r32(args + 4 * (i - 1)) : 0; };
    for (size_t i = 0; i < msg.size(); i++) {
        char c = msg[i];
        if (c != '%' || i + 1 >= msg.size()) { o += c; continue; }
        char d = msg[++i];
        if (d >= '1' && d <= '9') {
            size_t st = i - 1; int n = d - '0';
            if (i + 1 < msg.size() && isdigit((u8)msg[i + 1])) n = n * 10 + msg[++i] - '0';
            std::string spec = "s";
            if (i + 1 < msg.size() && msg[i + 1] == '!') { size_t e = msg.find('!', i + 2); if (e != msg.npos) { spec = msg.substr(i + 2, e - i - 2); i = e; } }
            if (fl & 0x200) { o += msg.substr(st, i - st + 1); continue; }
            u32 v = arg(n); char t = spec.empty() ? 's' : spec.back();
            std::string pre = spec.substr(0, spec.size() - 1);
            bool hs = pre.find('h') != pre.npos, ls = pre.find('l') != pre.npos || pre.find('w') != pre.npos;
            std::string clean; for (char ch : pre) if (isdigit((u8)ch) || ch == '-' || ch == '.' || ch == '+' || ch == '#' || ch == ' ') clean += ch;
            char b[1024];
            if (t == 's' || t == 'S') {
                bool w = hs ? false : ls ? true : (t == 's') == wide;
                std::string s = !v ? "(null)" : w ? wtoa(v) : std::string(gstr(v));
                if (clean.empty()) o += s; else { snprintf(b, sizeof b, ("%" + clean + "s").c_str(), s.c_str()); o += b; }
            } else if (t == 'c' || t == 'C') o += char(v);
            else if (strchr("diuxXo", t)) { snprintf(b, sizeof b, ("%" + clean + t).c_str(), v); o += b; }
            else if (t == 'p') { snprintf(b, sizeof b, "%08X", v); o += b; }
            continue;
        }
        if ((fl & 0x200) && d != '0') { o += '%'; o += d; continue; }
        switch (d) {
        case '0': i = msg.size(); break;
        case 'n': case 'r': o += "\r\n"; break;
        case 't': o += '\t'; break;
        case 'b': o += ' '; break;
        default: o += d;
        }
    }
    if (fl & 0x100) {
        u32 n = std::max<u32>(cap, o.size() + 1);
        u32 p = galloc((n + 1) * (wide ? 2 : 1));
        if (wide) atow(p, o, n); else gstrcpy(p, o, n);
        w32(buf, p); return o.size();
    }
    if (o.size() + 1 > cap) return k_err(122);
    if (wide) atow(buf, o, cap); else gstrcpy(buf, o, cap);
    return o.size();
}
K(FormatMessageA, 7) { return format_message(a, false); }
K(FormatMessageW, 7) { return format_message(a, true); }
