// Win16 USER: rectangles, strings, wsprintf, drawing helpers, clipboard, system parameters, drivers.
#include "user16.h"

using namespace u16w;

U16(1, MessageBox, "wzzw") { return ret16(ua("MessageBoxA", {H(0), a[1] < 0x10000 ? 0 : a[1], a[2] < 0x10000 ? 0 : a[2], a[3]})); }
U16(930, MessageBoxEx, "wzzww") { return ret16(ua("MessageBoxExA", {H(0), a[1] < 0x10000 ? 0 : a[1], a[2] < 0x10000 ? 0 : a[2], a[3], a[4]})); }
U16(827, MessageBoxIndirect, "p") {
    u32 p = a[0]; if (!p) return 0;
    u16 inst = r16(p + 6);
    auto str = [&](u32 v) { return v >> 16 ? std::string(gstr(lin(v))) : load_str16(inst, v); };
    GStr t(str(r32(p + 8))), c(str(r32(p + 12)));
    return ret16(ua("MessageBoxA", {to32(r16(p + 4)), t, c, r32(p + 16)}));
}
U16(2, OldExitWindows, "") { return ret16(ua("ExitWindowsEx", {0, 0})); }
U16(7, ExitWindows, "lw") { return ret16(ua("ExitWindowsEx", {0, 0})); }
U16(246, ExitWindowsExec, "zz") { return ret16(ua("ExitWindowsEx", {0, 0})); }
U16(13, GetTickCount, "") { return ka("GetTickCount"); }
U16(15, GetCurrentTime, "") { return ka("GetTickCount"); }
U16(14, GetTimerResolution, "") { return 1000; }
U16(86, IconSize, "") { return mklong(32, 32); }
U16(171, WinHelp, "wzwl") { return ret16(ua("WinHelpA", {H(0), a[1], a[2], 0})); }

// ---------------- rectangles ----------------
U16(72, SetRect, "pssss") { if (!a[0]) return 0; put16(a[0], {a.s(1), a.s(2), a.s(3), a.s(4)}); return 1; }
U16(73, SetRectEmpty, "p") { if (!a[0]) return 0; memset(gptr(a[0]), 0, 8); return 1; }
U16(74, CopyRect, "pp") { if (!a[0] || !a[1]) return 0; memmove(gptr(a[0]), gptr(a[1]), 8); return 1; }
U16(75, IsRectEmpty, "p") { return rc16(a[0]).empty(); }
U16(76, PtInRect, "pl") { return rc16(a[0]).in(lo16(a[1]), hi16(a[1])); }
U16(77, OffsetRect, "pss") { if (!a[0]) return 0; put16(a[0], rc16(a[0]).off(a.s(1), a.s(2))); return 1; }
U16(78, InflateRect, "pss") { if (!a[0]) return 0; put16(a[0], rc16(a[0]).inf(a.s(1), a.s(2))); return 1; }
U16(79, IntersectRect, "ppp") { Rc r = isect(rc16(a[1]), rc16(a[2])); put16(a[0], r); return !r.empty(); }
U16(80, UnionRect, "ppp") { Rc r = unite(rc16(a[1]), rc16(a[2])); put16(a[0], r); return !r.empty(); }
U16(244, EqualRect, "pp") { return rc16(a[0]) == rc16(a[1]); }
U16(373, SubtractRect, "ppp") {
    X32 d(a[0]), s(a[1], 4, false), t(a[2], 4, false);
    return ret16(ua("SubtractRect", {d, s, t}));
}

// ---------------- drawing ----------------
FWD_TABLE(USER, "user32.dll",
    {81, "FillRect", "FillRect", "hih", 'w'},
    {82, "InvertRect", "InvertRect", "hi", 'w'},
    {83, "FrameRect", "FrameRect", "hih", 'w'},
    {84, "DrawIcon", "DrawIcon", "hssh", 'w'},
    {85, "DrawText", "DrawTextA", "hPsrw", 's'},
    {221, "ScrollDC", "ScrollDC", "hssiihr", 'w'},
    {466, "DrawFocusRect", "DrawFocusRect", "hi", 'w'},
    {656, "DrawFrameControl", "DrawFrameControl", "hrww", 'w'},
    {659, "DrawEdge", "DrawEdge", "hrww", 'w'},
    {660, "DrawCaption", "DrawCaption", "hhiw", 'w'},
    {433, "IsCharAlpha", "IsCharAlphaA", "w", 'w'},
    {434, "IsCharAlphaNumeric", "IsCharAlphaNumericA", "w", 'w'},
    {435, "IsCharUpper", "IsCharUpperA", "w", 'w'},
    {436, "IsCharLower", "IsCharLowerA", "w", 'w'},
    {477, "GetKeyboardLayoutName", "GetKeyboardLayoutNameA", "P", 'w'},
    {137, "OpenClipboard", "OpenClipboard", "h", 'w'},
    {138, "CloseClipboard", "CloseClipboard", "", 'w'},
    {140, "GetClipboardOwner", "GetClipboardOwner", "", 'h'},
    {143, "CountClipboardFormats", "CountClipboardFormats", "", 'w'},
    {144, "EnumClipboardFormats", "EnumClipboardFormats", "w", 'w'},
    {145, "RegisterClipboardFormat", "RegisterClipboardFormatA", "P", 'w'},
    {146, "GetClipboardFormatName", "GetClipboardFormatNameA", "wPs", 'w'},
    {147, "SetClipboardViewer", "SetClipboardViewer", "h", 'h'},
    {148, "GetClipboardViewer", "GetClipboardViewer", "", 'h'},
    {149, "ChangeClipboardChain", "ChangeClipboardChain", "hh", 'w'},
    {193, "IsClipboardFormatAvailable", "IsClipboardFormatAvailable", "w", 'w'},
    {248, "GetOpenClipboardWindow", "GetOpenClipboardWindow", "", 'h'},
)

U16(181, SetSysColors, "spp") {
    int n = std::max<int>(a.s(0), 0); if (!n || !a[1] || !a[2]) return 0;
    X32 x(a[1], n, false); return ret16(ua("SetSysColors", {(u32)n, x, a[2]}));
}
static std::vector<u32> cbs;
static u32 gray_thunk() {
    static u32 t = thunk32("graystring16", 3, [](const Args& a) -> u32 {
        return cbs.empty() ? 0 : call16(cbs.back(), "wlw", {to16(a[0]), a[1], a[2]}) & 0xffff;
    });
    return t;
}
static u32 state_thunk() {
    static u32 t = thunk32("drawstate16", 5, [](const Args& a) -> u32 {
        return cbs.empty() ? 0 : call16(cbs.back(), "wlwww", {to16(a[0]), a[1], a[2], a[3], a[4]}) & 0xffff;
    });
    return t;
}
U16(185, GrayString, "wwSSsssss") {
    if (!lin(a[2])) return ret16(ua("GrayStringA", {H(0), H(1), 0, lin(a[3]), I(4), I(5), I(6), I(7), I(8)}));
    u32 n = a[4]; if (!n && lin(a[3])) n = strlen(gstr(lin(a[3])));
    cbs.push_back(a[2]);
    u32 r = ua("GrayStringA", {H(0), H(1), gray_thunk(), a[3], n, I(5), I(6), I(7), I(8)});
    cbs.pop_back();
    return ret16(r);
}
U16(449, DrawState, "wwSlwssssw") {
    u32 type = a[9] & 15, d = a[3], cb = 0;
    if (type == DST_TEXT || type == DST_PREFIXTEXT) d = lin(d);
    else if (type == DST_ICON || type == DST_BITMAP) d = to32(d);
    else if (lin(a[2])) { cbs.push_back(a[2]); cb = state_thunk(); }
    u32 r = ua("DrawStateA", {H(0), H(1), cb, d, a[4], I(5), I(6), I(7), I(8), a[9]});
    if (cb) cbs.pop_back();
    return ret16(r);
}
U16(196, TabbedTextOut, "wsspssps") {
    int n = std::max<int>(a.s(5), 0); X32 x(n ? a[6] : 0, n, false);
    return ua("TabbedTextOutA", {H(0), I(1), I(2), a[3], I(4), (u32)n, x, I(7)});
}
U16(197, GetTabbedTextExtent, "wpssp") {
    int n = std::max<int>(a.s(3), 0); X32 x(n ? a[4] : 0, n, false);
    return ua("GetTabbedTextExtentA", {H(0), a[1], I(2), (u32)n, x});
}
U16(448, DrawAnimatedRects, "wspp") { return 1; }
U16(657, DrawCaptionTemp, "wwpwwzw") { X32 x(a[2], 4, false); return ret16(ua("DrawCaption", {H(0), H(1), x, a[6] & 0x1f})); }

// ---------------- strings ----------------
static u32 fmt16(u32 dst, u32 fp, u32 ap) {
    if (!dst) return 0;
    if (!okp(fp)) { w8(dst, 0); return 0; }
    std::string f = gstr(fp), o; size_t i = 0;
    auto w = [&] { u32 v = r16(ap); ap += 2; return v; };
    auto l = [&] { u32 v = r32(ap); ap += 4; return v; };
    while (i < f.size() && o.size() < 1024) {
        if (f[i] != '%') { o += f[i++]; continue; }
        i++;
        if (i < f.size() && f[i] == '%') { o += f[i++]; continue; }
        bool left = false, alt = false, zero = false, lng = false;
        for (; i < f.size(); i++) {
            if (f[i] == '-') left = true; else if (f[i] == '#') alt = true; else if (f[i] == '0') zero = true; else break;
        }
        int width = 0, prec = 0;
        while (i < f.size() && isdigit((u8)f[i])) width = std::min(width * 10 + f[i++] - '0', 1024);
        if (i < f.size() && f[i] == '.') { i++; while (i < f.size() && isdigit((u8)f[i])) prec = std::min(prec * 10 + f[i++] - '0', 1024); }
        while (i < f.size() && (f[i] == 'l' || f[i] == 'h' || f[i] == 'F' || f[i] == 'N')) { if (f[i] == 'l') lng = true; i++; }
        if (i >= f.size()) break;
        char c = f[i]; std::string s, pre;
        switch (c) {
        case 'c': case 'C': { char ch = w(); if (ch) s = ch; else if (width > 1) s = " "; break; }
        case 's': case 'S': {
            u32 p = lin(l());
            if (p) s.assign(gstr(p), strnlen(gstr(p), prec ? prec : 1024)); else s = "(null)";
            break;
        }
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'p': {
            char b[32];
            if (c == 'p') { lng = true; width = 8; zero = true; }
            u32 v = lng ? l() : w();
            if (c == 'd' || c == 'i') {
                s64 sv = lng ? (s64)(s32)v : (s64)(s16)v;
                if (sv < 0) { pre = "-"; sv = -sv; }
                snprintf(b, sizeof b, "%lld", (long long)sv);
            } else if (c == 'u') snprintf(b, sizeof b, "%u", v);
            else { snprintf(b, sizeof b, c == 'x' ? "%x" : "%X", v); if (alt) pre = c == 'x' ? "0x" : "0X"; }
            s = b;
            int len = s.size() + (pre == "-" ? 1 : 0);
            if (prec > len) s.insert(0, prec - len, '0');
            if (zero && !left && width > (int)(s.size() + pre.size())) s.insert(0, width - s.size() - pre.size(), '0');
            s = pre + s; break;
        }
        default: continue;  // unknown conversions are dropped and the character is copied
        }
        i++;
        int pad = width - (int)s.size();
        if (pad > 0 && !left) o.append(pad, ' ');
        o += s;
        if (pad > 0 && left) o.append(pad, ' ');
    }
    return putstr(dst, o, 1025);
}
U16(420, _wsprintf, "@pz") { return fmt16(a[0], a[1], a.sp + 8); }
U16(421, wvsprintf, "pzp") { return a[2] ? fmt16(a[0], a[1], a[2]) : 0; }

static u32 cmp(const char* fn, u32 x, u32 y) {
    if (x < 0x10000) x = 0; if (y < 0x10000) y = 0;
    if (!x || !y) return x ? 1 : y ? 0xffffffff : 0;
    s32 r = ka(fn, {x, y}); return r < 0 ? 0xffffffff : r > 0;
}
U16(430, lstrcmp, "zz") { return cmp("lstrcmpA", a[0], a[1]); }
U16(471, lstrcmpi, "zz") { return cmp("lstrcmpiA", a[0], a[1]); }
static u32 chcase(const char* fn, u32 s) {
    if (s >> 16) { if (u32 p = lin(s)) ua(fn, {p}); return s; }
    return ua(fn, {s & 0xff}) & 0xff;
}
U16(431, AnsiUpper, "P") { return chcase("CharUpperA", a[0]); }
U16(432, AnsiLower, "P") { return chcase("CharLowerA", a[0]); }
U16(437, AnsiUpperBuff, "pw") { if (a[0]) ua("CharUpperBuffA", {a[0], a[1] ? a[1] : 65536}); return a[1]; }
U16(438, AnsiLowerBuff, "pw") { if (a[0]) ua("CharLowerBuffA", {a[0], a[1] ? a[1] : 65536}); return a[1]; }
U16(472, AnsiNext, "S") { u32 p = lin(a[0]); return p && r8(p) ? a[0] + 1 : a[0]; }
U16(473, AnsiPrev, "SS") { return (a[1] & 0xffff) > (a[0] & 0xffff) ? a[1] - 1 : a[0]; }

U16(268, GlobalAddAtom, "z") { return ret16(ka("GlobalAddAtomA", {a[0]})); }
U16(269, GlobalDeleteAtom, "w") { return ret16(ka("GlobalDeleteAtom", {a[0]})); }
U16(270, GlobalFindAtom, "z") { return ret16(ka("GlobalFindAtomA", {a[0]})); }
U16(271, GlobalGetAtomName, "wps") { return a.s(2) > 0 ? ret16(ka("GlobalGetAtomNameA", {a[0], a[1], I(2)})) : 0; }

// ---------------- clipboard ----------------
struct ClipE { u16 h; u32 src; bool own; };
static std::map<u32, ClipE> clip;
static bool clip_gdi(u32 f) { return f == CF_BITMAP || f == CF_PALETTE || f == CF_DSPBITMAP || (f >= CF_GDIOBJFIRST && f <= CF_GDIOBJLAST); }
static bool clip_raw(u32 f) { return f >= CF_PRIVATEFIRST && f <= CF_PRIVATELAST; }
static void clip_del(u32 f, u16 keep = 0) {
    auto it = clip.find(f); if (it == clip.end()) return;
    if (it->second.h != keep) gmem_free(it->second.h);
    if (it->second.own) gfree(it->second.src);
    clip.erase(it);
}
U16(139, EmptyClipboard, "") { u32 r = ua("EmptyClipboard"); while (!clip.empty()) clip_del(clip.begin()->first); return ret16(r); }
U16(141, SetClipboardData, "ww") {
    u32 f = a[0]; u16 h = a[1];
    if (clip_gdi(f)) return ua("SetClipboardData", {f, to32(h)}) ? h : 0;
    if (clip_raw(f)) return ua("SetClipboardData", {f, h}) ? h : 0;
    u32 p = gmlin(h), n = gmem_size(h);
    clip_del(f, h);
    if (!p) { ua("SetClipboardData", {f, 0}); return 0; }
    u32 c = galloc(n + 2); memcpy(gptr(c), gptr(p), n);
    clip[f] = {h, c, true};
    ua("SetClipboardData", {f, c});
    return h;
}
U16(142, GetClipboardData, "w") {
    u32 f = a[0], c = ua("GetClipboardData", {f});
    if (!c) return 0;
    if (clip_gdi(f)) return to16(c);
    if (clip_raw(f)) return ret16(c);
    for (auto& [k, e] : clip) if (e.src == c && (e.own || k == f)) return e.h;
    if (!okp(c)) return 0;
    clip_del(f);
    u32 n = gsize(c); if (!n) n = strlen(gstr(c)) + 1;
    u16 h = gmem_alloc(n + 1, 0x42); if (!h) return 0;
    memcpy(gptr(gmlin(h)), gptr(c), n);
    clip[f] = {h, c, false};
    return h;
}
U16(402, GetPriorityClipboardFormat, "ps") {
    int n = std::max<int>(a.s(1), 0); GBuf b(4 * n + 4);
    for (int i = 0; i < n; i++) b.set(i, r16(a[0] + 2 * i));
    return ret16(ua("GetPriorityClipboardFormat", {b, (u32)n}));
}

// ---------------- system parameters ----------------
static void lf16(u32 d, u32 s) { l2i(d, s, 5); memcpy(gptr(d + 10), gptr(s + 20), 40); }
U16(483, SystemParametersInfo, "wwSw") {
    u32 act = a[0], par = a[1], p = lin(a[2]), fl = a[3];
    GBuf b(512);
    switch (act) {
    case SPI_GETMOUSE: { u32 r = ua("SystemParametersInfoA", {act, par, b, fl}); if (p) l2i(p, b, 3); return ret16(r); }
    case SPI_GETWORKAREA: { u32 r = ua("SystemParametersInfoA", {act, par, b, fl}); if (p) l2i(p, b, 4); return ret16(r); }
    case SPI_GETICONTITLELOGFONT: { u32 r = ua("SystemParametersInfoA", {act, par, b, fl}); if (p) lf16(p, b); return ret16(r); }
    case SPI_GETNONCLIENTMETRICS: {
        if (!p) return 0;
        b.set(0, 340); u32 r = ua("SystemParametersInfoA", {act, 340, b, fl});
        l2i(p + 2, b + 4, 5); lf16(p + 12, b + 24); l2i(p + 62, b + 84, 2); lf16(p + 66, b + 92);
        l2i(p + 116, b + 152, 2); lf16(p + 120, b + 160); lf16(p + 170, b + 220); lf16(p + 220, b + 280);
        return ret16(r);
    }
    case SPI_GETICONMETRICS: {
        if (!p) return 0;
        b.set(0, 76); u32 r = ua("SystemParametersInfoA", {act, 76, b, fl});
        l2i(p + 2, b + 4, 3); lf16(p + 8, b + 16); return ret16(r);
    }
    case SPI_GETMINIMIZEDMETRICS: {
        if (!p) return 0;
        b.set(0, 20); u32 r = ua("SystemParametersInfoA", {act, 20, b, fl}); l2i(p + 2, b + 4, 4); return ret16(r);
    }
    case SPI_GETDESKWALLPAPER: return ret16(ua("SystemParametersInfoA", {act, par, p, fl}));
    case SPI_GETBEEP: case SPI_GETBORDER: case SPI_GETKEYBOARDSPEED: case SPI_ICONHORIZONTALSPACING: case SPI_GETSCREENSAVETIMEOUT:
    case SPI_GETSCREENSAVEACTIVE: case SPI_GETGRIDGRANULARITY: case SPI_GETKEYBOARDDELAY: case SPI_ICONVERTICALSPACING:
    case SPI_GETICONTITLEWRAP: case SPI_GETMENUDROPALIGNMENT: case SPI_GETFASTTASKSWITCH: case SPI_GETDRAGFULLWINDOWS:
    case SPI_GETSHOWSOUNDS: case SPI_GETKEYBOARDPREF: case SPI_GETSCREENREADER: case SPI_GETFONTSMOOTHING:
    case SPI_GETLOWPOWERTIMEOUT: case SPI_GETPOWEROFFTIMEOUT: case SPI_GETLOWPOWERACTIVE: case SPI_GETPOWEROFFACTIVE:
    case SPI_GETMOUSETRAILS: case SPI_GETSNAPTODEFBUTTON: case SPI_GETMOUSEHOVERWIDTH: case SPI_GETMOUSEHOVERHEIGHT:
    case SPI_GETMOUSEHOVERTIME: case SPI_GETWHEELSCROLLLINES: case SPI_GETMENUSHOWDELAY: case SPI_GETMOUSESPEED: {
        u32 r = ua("SystemParametersInfoA", {act, par, p ? b.p : 0, fl});
        if (p && r) w16(p, std::min<u32>(b[0], 0xffff));
        return ret16(r);
    }
    case SPI_SETMOUSE: case SPI_SETDESKWALLPAPER: case SPI_SETDESKPATTERN: case SPI_LANGDRIVER: case SPI_SETICONTITLELOGFONT:
        return ret16(ua("SystemParametersInfoA", {act, par, p, fl}));
    }
    // Everything else: never let the 32-bit side write through a 16-bit pointer.
    return ret16(ua("SystemParametersInfoA", {act, par, p ? b.p : 0, fl}));
}
U16(273, ControlPanelInfo, "wwz") { return 0; }
U16(279, OldSetDeskPattern, "") { return 1; }
U16(285, SetDeskWallpaper, "z") { return 1; }
U16(284, GetFreeSystemResources, "w") { return a[0] <= 2 ? 80 : 0; }
U16(231, GetSystemDebugState, "") { return 0; }
U16(331, EnableHardwareInput, "w") { return 1; }
U16(333, IsUserIdle, "") { return !(keydown(1) || keydown(2) || keydown(4)); }
U16(314, SignalProc, "wwwww") { return 0; }
U16(321, SetEventHook, "S") { return 0; }
U16(400, FinalUserInit, "") { return 0; }
U16(216, UserSeeUserDo, "wwww") { return 0xffffffff; }
U16(289, keybd_event, "!") {
    u32 ax = reg16(a.c, EAX), bx = reg16(a.c, EBX);
    ua("keybd_event", {ax & 0xff, bx & 0xff, ((ax & 0x8000) ? 2u : 0u) | ((bx & 0x100) ? 1u : 0u), 0});
    return 0;
}
U16(299, mouse_event, "!") {
    ua("mouse_event", {reg16(a.c, EAX), reg16(a.c, EBX), reg16(a.c, ECX), reg16(a.c, EDX), 0});
    return 0;
}
U16(640, MsgWaitForMultipleObjects, "lplll") { return ua("MsgWaitForMultipleObjects", {a[0], a[1], a[2], a[3], a[4]}); }

// ---------------- installable drivers ----------------
// Shared with MMSYSTEM's DrvOpen family (mm16_drv.cpp).
namespace mm16 {
u16 drv_open16(const std::string& name, const std::string& section, u32 param);
u32 drv_send16(u16 h, u32 msg, u32 a, u32 b);
u32 drv_close16(u16 h, u32 a, u32 b);
u16 drv_module16(u16 h);
bool drv_is16(u16 h);
u32 def_driver(u32 id, u32 h, u32 msg, u32 a, u32 b);
}
static std::vector<u16> drvs;
U16(252, OpenDriver, "zzl") {
    u16 h = mm16::drv_open16(S(a[0]), S(a[1]), a[2]);
    if (h) drvs.push_back(h); else TRACE("user16: OpenDriver(%s) failed", S(a[0]).c_str());
    return h;
}
U16(251, SendDriverMessage, "wwll") {
    u32 m = a[1];
    return m == 1 || m == 3 || m == 4 || m == 6 ? 0 : mm16::drv_send16(a[0], m, a[2], a[3]);
}
U16(253, CloseDriver, "wll") { std::erase(drvs, u16(a[0])); return mm16::drv_close16(a[0], a[1], a[2]); }
U16(254, GetDriverModuleHandle, "w") { return mm16::drv_module16(a[0]); }
U16(255, DefDriverProc, "lwwll") { return mm16::def_driver(a[0], a[1], a[2], a[3], a[4]); }
U16(256, GetDriverInfo, "wp") {
    if (!a[1] || !mm16::drv_is16(a[0])) return 0;
    u16 m = mm16::drv_module16(a[0]);
    w16(a[1] + 2, m); gstrcpy(a[1] + 4, m ? w16_module_path(m) : "", 128); return 1;
}
U16(257, GetNextDriver, "wl") {
    std::erase_if(drvs, [](u16 h) { return !mm16::drv_is16(h); });
    if (drvs.empty()) return 0;
    bool back = a[1] & 2;
    if (!a[0]) return back ? drvs.back() : drvs.front();
    auto it = std::find(drvs.begin(), drvs.end(), u16(a[0])); if (it == drvs.end()) return 0;
    int i = (it - drvs.begin()) + (back ? -1 : 1);
    return i >= 0 && i < (int)drvs.size() ? drvs[i] : 0;
}

// ---------------- serial ports and networking: none present ----------------
U16(200, OpenComm, "zww") { return rets(-10); }  // IE_HARDWARE
U16(513, WNetGetCaps, "w") { return 0; }
U16(512, WNetGetConnection, "ppp") { return 0x30; }  // WN_NOT_CONNECTED
static struct Stubs {
    Stubs() {
        auto reg = [](int o, const char* n, const char* s, Fn16 f) { api16("USER", o, n, s, f); };
        Fn16 bad = [](const A16&) -> u32 { return 0xffffffff; };
        Fn16 zero = [](const A16&) -> u32 { return 0; };
        Fn16 nosup = [](const A16&) -> u32 { return 1; };
        struct E { int o; const char* n; const char* s; };
        for (E e : {E{201, "SetCommState", "p"}, E{202, "GetCommState", "wp"}, E{203, "GetCommError", "wp"}, E{204, "ReadComm", "wpw"},
                    E{205, "WriteComm", "wpw"}, E{206, "TransmitCommChar", "ww"}, E{207, "CloseComm", "w"}, E{210, "SetCommBreak", "w"},
                    E{211, "ClearCommBreak", "w"}, E{212, "UngetCommChar", "ww"}, E{213, "BuildCommDCB", "pp"},
                    E{214, "EscapeCommFunction", "ww"}, E{215, "FlushComm", "ww"}}) reg(e.o, e.n, e.s, bad);
        for (E e : {E{208, "SetCommEventMask", "ww"}, E{209, "GetCommEventMask", "ww"}, E{245, "EnableCommNotification", "swss"}}) reg(e.o, e.n, e.s, zero);
        for (E e : {E{499, "WNetErrorText", "wpw"}, E{501, "WNetOpenJob", "ppwp"}, E{502, "WNetCloseJob", "wpp"}, E{503, "WNetAbortJob", "pw"},
                    E{504, "WNetHoldJob", "pw"}, E{505, "WNetReleaseJob", "pw"}, E{506, "WNetCancelJob", "pw"}, E{507, "WNetSetJobCopies", "pww"},
                    E{508, "WNetWatchQueue", "wppw"}, E{509, "WNetUnwatchQueue", "z"}, E{510, "WNetLockQueueData", "ppp"},
                    E{511, "WNetUnlockQueueData", "p"}, E{514, "WNetDeviceMode", "w"}, E{515, "WNetBrowseDialog", "wwp"},
                    E{516, "WNetGetUser", "pp"}, E{517, "WNetAddConnection", "zzz"}, E{518, "WNetCancelConnection", "zw"},
                    E{519, "WNetGetError", "p"}, E{520, "WNetGetErrorText", "wpp"}, E{523, "WNetRestoreConnection", "wp"},
                    E{524, "WNetWriteJob", "wpp"}, E{525, "WNetConnectDialog", "ww"}, E{526, "WNetDisconnectDialog", "ww"},
                    E{527, "WNetConnectionDialog", "ww"}, E{528, "WNetViewQueueDialog", "wp"}, E{529, "WNetPropertyDialog", "wwwzw"},
                    E{530, "WNetGetDirectoryType", "pp"}, E{531, "WNetDirectoryNotify", "wpw"}, E{532, "WNetGetPropertyText", "wwzzww"}})
            reg(e.o, e.n, e.s, nosup);
    }
} stubs;
