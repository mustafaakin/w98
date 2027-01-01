// Rectangles, strings, keyboard layout, system metrics, display settings, clipboard.
#include "uiint.h"

namespace ui {

// ---------- rects ----------
U(SetRect, 5) { if (!okp(a[0])) return 0; putrc(a[0], {a.i(1), a.i(2), a.i(3), a.i(4)}); return 1; }
U(SetRectEmpty, 1) { if (!okp(a[0])) return 0; putrc(a[0], {}); return 1; }
U(CopyRect, 2) { if (!okp(a[0]) || !okp(a[1])) return 0; memmove(gptr(a[0]), gptr(a[1]), 16); return 1; }
U(InflateRect, 3) { putrc(a[0], getrc(a[0]).inf(a.i(1), a.i(2))); return 1; }
U(IsRectEmpty, 1) { return getrc(a[0]).empty(); }
U(EqualRect, 2) { return getrc(a[0]) == getrc(a[1]); }
U(PtInRect, 3) { return getrc(a[0]).in(a.i(1), a.i(2)); }
U(IntersectRect, 3) { Rc r = isect(getrc(a[1]), getrc(a[2])); putrc(a[0], r); return !r.empty(); }
U(UnionRect, 3) { Rc r = unite(getrc(a[1]), getrc(a[2])); putrc(a[0], r); return !r.empty(); }
U(SubtractRect, 3) {
    Rc s = getrc(a[1]), d = getrc(a[2]), i = isect(s, d), r = s;
    if (!i.empty()) {
        if (i == s) r = {};
        else if (i.t == s.t && i.b == s.b) { if (i.l == s.l) r.l = i.r; else if (i.r == s.r) r.r = i.l; }
        else if (i.l == s.l && i.r == s.r) { if (i.t == s.t) r.t = i.b; else if (i.b == s.b) r.b = i.t; }
    }
    putrc(a[0], r); return !r.empty();
}

// ---------- characters ----------
static u8 up(u8 c) { if (c >= 'a' && c <= 'z') return c - 32; if (c >= 0xe0 && c != 0xf7 && c != 0xff) return c - 32; if (c == 0x9a) return 0x8a; if (c == 0x9c) return 0x8c; if (c == 0x9e) return 0x8e; if (c == 0xff) return 0x9f; return c; }
static u8 lo(u8 c) { if (c >= 'A' && c <= 'Z') return c + 32; if (c >= 0xc0 && c < 0xe0 && c != 0xd7) return c + 32; if (c == 0x8a) return 0x9a; if (c == 0x8c) return 0x9c; if (c == 0x8e) return 0x9e; if (c == 0x9f) return 0xff; return c; }
static bool isup(u8 c) { return lo(c) != c; }
static bool islo(u8 c) { return up(c) != c || c == 0xdf || c == 0xaa || c == 0xba || c == 0xb5; }
U(CharUpperA, 1) { if (a[0] < 0x10000) return up(a[0]); for (u8* s = MEM + a[0]; *s; s++) *s = up(*s); return a[0]; }
U(CharLowerA, 1) { if (a[0] < 0x10000) return lo(a[0]); for (u8* s = MEM + a[0]; *s; s++) *s = lo(*s); return a[0]; }
U(CharUpperBuffA, 2) { if (!okp(a[0])) return 0; for (u32 i = 0; i < a[1]; i++) MEM[a[0] + i] = up(MEM[a[0] + i]); return a[1]; }
U(CharLowerBuffA, 2) { if (!okp(a[0])) return 0; for (u32 i = 0; i < a[1]; i++) MEM[a[0] + i] = lo(MEM[a[0] + i]); return a[1]; }
U(CharUpperW, 1) { if (a[0] < 0x10000) return a[0] < 256 ? up(a[0]) : a[0]; for (u32 p = a[0]; r16(p); p += 2) if (r16(p) < 256) w16(p, up(r16(p))); return a[0]; }
U(CharLowerW, 1) { if (a[0] < 0x10000) return a[0] < 256 ? lo(a[0]) : a[0]; for (u32 p = a[0]; r16(p); p += 2) if (r16(p) < 256) w16(p, lo(r16(p))); return a[0]; }
U(CharNextA, 1) { return okp(a[0]) && r8(a[0]) ? a[0] + 1 : a[0]; }
U(CharNextExA, 3) { return okp(a[1]) && r8(a[1]) ? a[1] + 1 : a[1]; }
U(CharPrevA, 2) { return a[1] > a[0] ? a[1] - 1 : a[0]; }
U(CharPrevExA, 4) { return a[2] > a[1] ? a[2] - 1 : a[1]; }
U(IsCharAlphaA, 1) { return isup(a[0]) || islo(a[0]); }
U(IsCharAlphaNumericA, 1) { return isup(a[0]) || islo(a[0]) || isdigit(a[0] & 255); }
U(IsCharUpperA, 1) { return isup(a[0]); }
U(IsCharLowerA, 1) { return islo(a[0]); }
static void conv(u32 s, u32 d, u32 n) { if (okp(s) && okp(d) && s != d) memmove(gptr(d), gptr(s), n); }
U(CharToOemA, 2) { if (okp(a[0])) conv(a[0], a[1], strlen(gstr(a[0])) + 1); return 1; }
U(OemToCharA, 2) { if (okp(a[0])) conv(a[0], a[1], strlen(gstr(a[0])) + 1); return 1; }
U(CharToOemBuffA, 3) { conv(a[0], a[1], a[2]); return 1; }
U(OemToCharBuffA, 3) { conv(a[0], a[1], a[2]); return 1; }

std::string load_string(u32 inst, u32 id) {
    u32 n = 0, r = res_find(inst, 6, ((id & 0xffff) >> 4) + 1, &n); if (!r) return "";
    for (u32 i = 0; i < (id & 15); i++) r += 2 + 2 * r16(r);
    return wstr(r + 2, r16(r));
}
U(LoadStringA, 4) {
    if (!a[3] || !okp(a[2])) return 0;
    return putstr(a[2], load_string(a[0], a[1]), a.i(3));
}
U(LoadStringW, 4) {
    u32 r = res_find(a[0], 6, ((a[1] & 0xffff) >> 4) + 1, nullptr);
    if (!r) { if (a[3] && okp(a[2])) w16(a[2], 0); return 0; }
    for (u32 i = 0; i < (a[1] & 15); i++) r += 2 + 2 * r16(r);
    u32 n = r16(r);
    if (!a[3]) { w32(a[2], r + 2); return n; }
    n = std::min(n, a[3] - 1); memcpy(gptr(a[2]), gptr(r + 2), 2 * n); w16(a[2] + 2 * n, 0); return n;
}

// ---------- wsprintf ----------
static std::string gformat(const std::string& f, u32 ap, bool wide) {
    std::string o; size_t i = 0;
    auto arg = [&] { u32 v = r32(ap); ap += 4; return v; };
    while (i < f.size() && o.size() < 1024) {
        if (f[i] != '%') { o += f[i++]; continue; }
        i++;
        if (i < f.size() && f[i] == '%') { o += '%'; i++; continue; }
        bool left = false, alt = false, zero = false;
        for (; i < f.size(); i++) { if (f[i] == '-') left = true; else if (f[i] == '#') alt = true; else if (f[i] == '0') zero = true; else break; }
        int width = 0, prec = -1;
        while (i < f.size() && isdigit((u8)f[i])) width = width * 10 + f[i++] - '0';
        if (i < f.size() && f[i] == '.') { i++; prec = 0; while (i < f.size() && isdigit((u8)f[i])) prec = prec * 10 + f[i++] - '0'; }
        width = std::min(width, 1024); prec = std::min(prec, 1024);
        char mod = 0; bool i64 = false;
        if (f.compare(i, 3, "I64") == 0) { i64 = true; i += 3; }
        else if (i < f.size() && (f[i] == 'l' || f[i] == 'h' || f[i] == 'w')) mod = f[i++];
        if (i >= f.size()) break;
        char c = f[i++]; std::string s, pre;
        switch (c) {
        case 'c': case 'C': s = std::string(1, (char)arg()); break;
        case 's': case 'S': {
            u32 p = arg(); bool w = mod == 'l' || mod == 'w' ? true : mod == 'h' ? false : (c == 'S') != wide;
            if (!okp(p)) s = "(null)"; else s = w ? wstr(p, prec) : SN(p, prec);
            break;
        }
        case 'd': case 'i': case 'u': case 'x': case 'X': case 'p': {
            u64 v = arg(); if (i64) v |= (u64)arg() << 32;
            bool sg = c == 'd' || c == 'i';
            if (mod == 'h') v = sg ? (u64)(s64)(s16)v : (u16)v;
            else if (!i64 && sg) v = (u64)(s64)(s32)v;
            char b[64];
            if (sg) { s64 sv = v; if (sv < 0) { pre = "-"; v = -(u64)sv; } snprintf(b, sizeof b, "%llu", (unsigned long long)v); }
            else if (c == 'u') snprintf(b, sizeof b, "%llu", (unsigned long long)v);
            else { snprintf(b, sizeof b, c == 'x' ? "%llx" : "%llX", (unsigned long long)v); if (alt) pre = c == 'x' ? "0x" : "0X"; if (c == 'p') prec = 8; }
            s = b;
            if (prec == 0 && v == 0) s.clear();
            if (prec > (int)s.size()) s.insert(0, prec - s.size(), '0');
            if (zero && !left && prec < 0 && width > (int)(s.size() + pre.size())) s.insert(0, width - s.size() - pre.size(), '0');
            s = pre + s; break;
        }
        default: o += c; continue;
        }
        int pad = width - (int)s.size();
        if (pad > 0 && !left) o.append(pad, ' ');
        o += s;
        if (pad > 0 && left) o.append(pad, ' ');
    }
    if (o.size() > 1024) o.resize(1024);
    return o;
}
U(wsprintfA, -1) { return putstr(a[0], gformat(S(a[1]), a.sp + 8, false), 1025); }
U(wvsprintfA, 3) { return putstr(a[0], gformat(S(a[1]), a[2], false), 1025); }
U(wsprintfW, -1) { return putwstr(a[0], gformat(wstr(a[1]), a.sp + 8, true), 1025); }
U(wvsprintfW, 3) { return putwstr(a[0], gformat(wstr(a[1]), a[2], true), 1025); }

// ---------- keyboard layout (US) ----------
struct Key { u8 vk, sc; char n, s; const char* name; };
static const Key keys[] = {
    {VK_ESCAPE, 0x01, 27, 27, "Esc"}, {'1', 2, '1', '!', "1"}, {'2', 3, '2', '@', "2"}, {'3', 4, '3', '#', "3"}, {'4', 5, '4', '$', "4"}, {'5', 6, '5', '%', "5"},
    {'6', 7, '6', '^', "6"}, {'7', 8, '7', '&', "7"}, {'8', 9, '8', '*', "8"}, {'9', 10, '9', '(', "9"}, {'0', 11, '0', ')', "0"},
    {VK_OEM_MINUS, 12, '-', '_', "-"}, {VK_OEM_PLUS, 13, '=', '+', "="}, {VK_BACK, 14, 8, 8, "Backspace"}, {VK_TAB, 15, 9, 9, "Tab"},
    {'Q', 0x10, 'q', 'Q', "Q"}, {'W', 0x11, 'w', 'W', "W"}, {'E', 0x12, 'e', 'E', "E"}, {'R', 0x13, 'r', 'R', "R"}, {'T', 0x14, 't', 'T', "T"}, {'Y', 0x15, 'y', 'Y', "Y"},
    {'U', 0x16, 'u', 'U', "U"}, {'I', 0x17, 'i', 'I', "I"}, {'O', 0x18, 'o', 'O', "O"}, {'P', 0x19, 'p', 'P', "P"},
    {VK_OEM_4, 0x1a, '[', '{', "["}, {VK_OEM_6, 0x1b, ']', '}', "]"}, {VK_RETURN, 0x1c, 13, 13, "Enter"}, {VK_CONTROL, 0x1d, 0, 0, "Ctrl"},
    {'A', 0x1e, 'a', 'A', "A"}, {'S', 0x1f, 's', 'S', "S"}, {'D', 0x20, 'd', 'D', "D"}, {'F', 0x21, 'f', 'F', "F"}, {'G', 0x22, 'g', 'G', "G"}, {'H', 0x23, 'h', 'H', "H"},
    {'J', 0x24, 'j', 'J', "J"}, {'K', 0x25, 'k', 'K', "K"}, {'L', 0x26, 'l', 'L', "L"}, {VK_OEM_1, 0x27, ';', ':', ";"}, {VK_OEM_7, 0x28, '\'', '"', "'"}, {VK_OEM_3, 0x29, '`', '~', "`"},
    {VK_SHIFT, 0x2a, 0, 0, "Shift"}, {VK_OEM_5, 0x2b, '\\', '|', "\\"}, {'Z', 0x2c, 'z', 'Z', "Z"}, {'X', 0x2d, 'x', 'X', "X"}, {'C', 0x2e, 'c', 'C', "C"}, {'V', 0x2f, 'v', 'V', "V"},
    {'B', 0x30, 'b', 'B', "B"}, {'N', 0x31, 'n', 'N', "N"}, {'M', 0x32, 'm', 'M', "M"}, {VK_OEM_COMMA, 0x33, ',', '<', ","}, {VK_OEM_PERIOD, 0x34, '.', '>', "."}, {VK_OEM_2, 0x35, '/', '?', "/"},
    {VK_RSHIFT, 0x36, 0, 0, "Right Shift"}, {VK_MULTIPLY, 0x37, '*', '*', "Num *"}, {VK_MENU, 0x38, 0, 0, "Alt"}, {VK_SPACE, 0x39, ' ', ' ', "Space"}, {VK_CAPITAL, 0x3a, 0, 0, "Caps Lock"},
    {VK_F1, 0x3b, 0, 0, "F1"}, {VK_F2, 0x3c, 0, 0, "F2"}, {VK_F3, 0x3d, 0, 0, "F3"}, {VK_F4, 0x3e, 0, 0, "F4"}, {VK_F5, 0x3f, 0, 0, "F5"}, {VK_F6, 0x40, 0, 0, "F6"},
    {VK_F7, 0x41, 0, 0, "F7"}, {VK_F8, 0x42, 0, 0, "F8"}, {VK_F9, 0x43, 0, 0, "F9"}, {VK_F10, 0x44, 0, 0, "F10"}, {VK_NUMLOCK, 0x45, 0, 0, "Num Lock"}, {VK_SCROLL, 0x46, 0, 0, "Scroll Lock"},
    {VK_NUMPAD7, 0x47, '7', '7', "Num 7"}, {VK_NUMPAD8, 0x48, '8', '8', "Num 8"}, {VK_NUMPAD9, 0x49, '9', '9', "Num 9"}, {VK_SUBTRACT, 0x4a, '-', '-', "Num -"},
    {VK_NUMPAD4, 0x4b, '4', '4', "Num 4"}, {VK_NUMPAD5, 0x4c, '5', '5', "Num 5"}, {VK_NUMPAD6, 0x4d, '6', '6', "Num 6"}, {VK_ADD, 0x4e, '+', '+', "Num +"},
    {VK_NUMPAD1, 0x4f, '1', '1', "Num 1"}, {VK_NUMPAD2, 0x50, '2', '2', "Num 2"}, {VK_NUMPAD3, 0x51, '3', '3', "Num 3"}, {VK_NUMPAD0, 0x52, '0', '0', "Num 0"}, {VK_DECIMAL, 0x53, '.', '.', "Num Del"},
    {VK_OEM_102, 0x56, '\\', '|', "\\"}, {VK_F11, 0x57, 0, 0, "F11"}, {VK_F12, 0x58, 0, 0, "F12"},
    {VK_HOME, 0xc7, 0, 0, "Home"}, {VK_UP, 0xc8, 0, 0, "Up"}, {VK_PRIOR, 0xc9, 0, 0, "Page Up"}, {VK_LEFT, 0xcb, 0, 0, "Left"}, {VK_RIGHT, 0xcd, 0, 0, "Right"},
    {VK_END, 0xcf, 0, 0, "End"}, {VK_DOWN, 0xd0, 0, 0, "Down"}, {VK_NEXT, 0xd1, 0, 0, "Page Down"}, {VK_INSERT, 0xd2, 0, 0, "Insert"}, {VK_DELETE, 0xd3, 0, 0, "Delete"},
    {VK_DIVIDE, 0xb5, '/', '/', "Num /"}, {VK_RCONTROL, 0x9d, 0, 0, "Right Ctrl"}, {VK_RMENU, 0xb8, 0, 0, "Right Alt"}, {VK_LSHIFT, 0x2a, 0, 0, "Shift"},
    {VK_LCONTROL, 0x1d, 0, 0, "Ctrl"}, {VK_LMENU, 0x38, 0, 0, "Alt"}, {VK_SNAPSHOT, 0xb7, 0, 0, "Prnt Scrn"}, {VK_PAUSE, 0x45, 0, 0, "Pause"},
    {VK_LWIN, 0xdb, 0, 0, "Left Windows"}, {VK_RWIN, 0xdc, 0, 0, "Right Windows"}, {VK_APPS, 0xdd, 0, 0, "Application"},
};
static const Key* byvk(int vk) { for (auto& k : keys) if (k.vk == vk) return &k; return nullptr; }
int vk_to_scan(int vk) { auto* k = byvk(vk); return k ? k->sc : 0; }
int scan_to_vk(int sc, bool ext) {
    for (auto& k : keys) if (k.sc == (ext ? (sc | 0x80) : sc)) return k.vk;
    if (ext && sc == 0x1c) return VK_RETURN;
    return 0;
}
int vk_to_char(int vk, bool shift, bool ctrl, bool caps) {
    auto* k = byvk(vk); if (!k || !k->n) return 0;
    if (ctrl) { if (vk >= 'A' && vk <= 'Z') return vk - 'A' + 1; if (vk == VK_RETURN) return 10; if (vk == VK_BACK) return 127; if (vk == VK_OEM_4) return 27; if (vk == VK_OEM_6) return 29; return 0; }
    if (vk >= 'A' && vk <= 'Z' && caps) shift = !shift;
    return shift ? k->s : k->n;
}
int char_to_vk(int c) {
    c &= 255;
    for (auto& k : keys) { if (k.vk >= VK_NUMPAD0 && k.vk <= VK_DIVIDE) continue; if (k.n && k.n == c) return k.vk; }
    for (auto& k : keys) if (k.s && k.s == c) return k.vk | 0x100;
    if (c >= 1 && c <= 26) return ('A' + c - 1) | 0x200;
    return -1;
}
static u32 mapvk(u32 code, u32 type) {
    switch (type) {
    case 0: case 4: { int s = vk_to_scan(code); return type == 4 && (s & 0x80) ? 0xe000 | (s & 0x7f) : s & 0x7f; }
    case 1: case 3: {
        bool ext = (code & 0xff00) == 0xe000; int s = code & 0x7f;
        if (!ext) switch (s) {  // Windows reports the navigation keys for the keypad block
            case 0x47: return VK_HOME; case 0x48: return VK_UP; case 0x49: return VK_PRIOR; case 0x4b: return VK_LEFT; case 0x4c: return VK_CLEAR;
            case 0x4d: return VK_RIGHT; case 0x4f: return VK_END; case 0x50: return VK_DOWN; case 0x51: return VK_NEXT; case 0x52: return VK_INSERT; case 0x53: return VK_DELETE;
        }
        int v = scan_to_vk(s, ext);
        if (type == 1) { if (v == VK_RSHIFT) v = VK_SHIFT; if (v == VK_RCONTROL) v = VK_CONTROL; if (v == VK_RMENU) v = VK_MENU; }
        else { if (v == VK_SHIFT) v = VK_LSHIFT; if (v == VK_CONTROL) v = VK_LCONTROL; if (v == VK_MENU) v = VK_LMENU; }
        return v;
    }
    case 2: { if (code >= 'A' && code <= 'Z') return code; auto* k = byvk(code); return k ? (u8)k->n : 0; }
    }
    return 0;
}
U(MapVirtualKeyA, 2) { return mapvk(a[0], a[1]); }
U(MapVirtualKeyExA, 3) { return mapvk(a[0], a[1]); }
static int toascii(u32 vk, u32 sc, u32 st) {
    if ((sc & 0x8000) || !okp(st)) return 0;
    bool sh = r8(st + VK_SHIFT) & 0x80, ct = r8(st + VK_CONTROL) & 0x80, al = r8(st + VK_MENU) & 0x80;
    if (al && !ct) return 0;
    return vk_to_char(vk & 255, sh, ct, r8(st + VK_CAPITAL) & 1);
}
U(ToAscii, 5) { int c = toascii(a[0], a[1], a[2]); if (!c) return 0; w16(a[3], c); return 1; }
U(ToAsciiEx, 6) { return api_ToAscii(a); }
U(ToUnicode, 6) { int c = toascii(a[0], a[1], a[2]); if (!c || !a[4]) return 0; w16(a[3], c); return 1; }
U(VkKeyScanA, 1) { return (u32)(s32)(s16)char_to_vk(a[0]); }
U(VkKeyScanExA, 2) { return (u32)(s32)(s16)char_to_vk(a[0]); }
U(OemKeyScan, 1) { int v = char_to_vk(a[0]); return v < 0 ? -1 : mklong(vk_to_scan(v & 255) & 0x7f, v >> 8); }
U(GetKeyNameTextA, 3) {
    int sc = (a[0] >> 16) & 0xff; bool ext = a[0] & (1 << 24);
    if (ext && sc == 0x1c) return putstr(a[1], "Num Enter", a.i(2));
    for (auto& k : keys) if (k.sc == (ext ? (sc | 0x80) : sc)) return putstr(a[1], k.name, a.i(2));
    return putstr(a[1], "", a.i(2));
}
U(GetKeyboardType, 1) { return a[0] == 0 ? 4 : a[0] == 2 ? 12 : 0; }
U(GetKeyboardLayout, 1) { return 0x04090409; }
U(GetKeyboardLayoutList, 2) { if (a[0] && okp(a[1])) w32(a[1], 0x04090409); return 1; }
U(GetKeyboardLayoutNameA, 1) { putstr(a[0], "00000409", 9); return 1; }
U(ActivateKeyboardLayout, 2) { return 0x04090409; }
U(LoadKeyboardLayoutA, 2) { return 0x04090409; }
U(UnloadKeyboardLayout, 1) { return 1; }

// ---------- metrics ----------
int sysmetric(int i) {
    int W_ = g_screen_w, H_ = g_screen_h;
    switch (i) {
    case SM_CXSCREEN: case SM_CXFULLSCREEN: case SM_CXVIRTUALSCREEN: return W_;
    case SM_CYSCREEN: case SM_CYVIRTUALSCREEN: return H_;
    case SM_CYFULLSCREEN: return g_ui ? H_ - 19 : H_;
    case SM_CXVSCROLL: case SM_CYHSCROLL: case SM_CYVTHUMB: case SM_CXHTHUMB: case SM_CYVSCROLL: case SM_CXHSCROLL: return 16;
    case SM_CYCAPTION: case SM_CYMENU: return 19;
    case SM_CXBORDER: case SM_CYBORDER: case SM_CXFOCUSBORDER: case SM_CYFOCUSBORDER: return 1;
    case SM_CXDLGFRAME: case SM_CYDLGFRAME: return 3;
    case SM_CXFRAME: case SM_CYFRAME: return 4;
    case SM_CXEDGE: case SM_CYEDGE: return 2;
    case SM_CXICON: case SM_CYICON: case SM_CXCURSOR: case SM_CYCURSOR: return 32;
    case SM_CXSMICON: case SM_CYSMICON: return 16;
    case SM_MOUSEPRESENT: case SM_MOUSEWHEELPRESENT: case SM_CMONITORS: case SM_SAMEDISPLAYFORMAT: case SM_NETWORK: return 1;
    case SM_CMOUSEBUTTONS: return 3;
    case SM_CXMIN: case SM_CXMINTRACK: return 112;
    case SM_CYMIN: case SM_CYMINTRACK: return 27;
    case SM_CXSIZE: case SM_CYSIZE: case SM_CXMENUSIZE: case SM_CYMENUSIZE: return 18;
    case SM_CXDOUBLECLK: case SM_CYDOUBLECLK: case SM_CXDRAG: case SM_CYDRAG: return 4;
    case SM_CXICONSPACING: case SM_CYICONSPACING: return 75;
    case SM_CXMINSPACING: return 160; case SM_CYMINSPACING: return 24;
    case SM_CXMINIMIZED: return 160; case SM_CYMINIMIZED: return 24;
    case SM_CYSMCAPTION: return 16; case SM_CXSMSIZE: return 12; case SM_CYSMSIZE: return 15;
    case SM_ARRANGE: return 8;
    case SM_CXMAXTRACK: return W_ + 12; case SM_CYMAXTRACK: return H_ + 12;
    case SM_CXMAXIMIZED: return g_ui ? W_ + 8 : W_; case SM_CYMAXIMIZED: return g_ui ? H_ + 8 : H_;
    case SM_CXMENUCHECK: case SM_CYMENUCHECK: return 13;
    }
    return 0;
}
U(GetSystemMetrics, 1) { sync_process(); return sysmetric(a.i(0)); }

static void logfont(u32 p, bool bold) {
    memset(gptr(p), 0, 60); w32(p, -11); w32(p + 16, bold ? 700 : 400); gstrcpy(p + 28, "MS Sans Serif", 32);
}
static std::map<u32, u32> spi;
U(SystemParametersInfoA, 4) {
    u32 act = a[0], ui_ = a[1], p = a[2];
    auto put = [&](u32 v) { if (!okp(p)) return 0u; auto it = spi.find(act); w32(p, it != spi.end() ? it->second : v); return 1u; };
    auto zero = [&](u32 def) { if (!okp(p)) return 0u; u32 n = r32(p); if (n < 8 || n > 256) n = def; memset(gptr(p + 4), 0, n - 4); return 1u; };
    switch (act) {
    case SPI_GETWORKAREA: putrc(p, {0, 0, g_screen_w, g_screen_h}); return 1;
    case SPI_GETNONCLIENTMETRICS: {
        if (!okp(p)) return 0;
        u32 v[] = {1, 16, 16, 18, 18}; memcpy(gptr(p + 4), v, 20);
        logfont(p + 24, true); w32(p + 84, 12); w32(p + 88, 15); logfont(p + 92, true);
        w32(p + 152, 18); w32(p + 156, 18); logfont(p + 160, false); logfont(p + 220, false); logfont(p + 280, false);
        return 1;
    }
    case SPI_GETICONTITLELOGFONT: if (okp(p)) logfont(p, false); return 1;
    case SPI_GETICONMETRICS: if (okp(p)) { w32(p + 4, 75); w32(p + 8, 75); w32(p + 12, 1); logfont(p + 16, false); } return 1;
    case SPI_GETMINIMIZEDMETRICS: if (okp(p)) { w32(p + 4, 154); w32(p + 8, 0); w32(p + 12, 0); w32(p + 16, 8); } return 1;
    case SPI_GETMOUSE: if (okp(p)) { w32(p, 6); w32(p + 4, 10); w32(p + 8, 1); } return 1;
    case SPI_GETFILTERKEYS: return zero(24); case SPI_GETTOGGLEKEYS: return zero(8); case SPI_GETMOUSEKEYS: return zero(28);
    case SPI_GETSTICKYKEYS: return zero(8); case SPI_GETACCESSTIMEOUT: return zero(12); case SPI_GETSERIALKEYS: return zero(28);
    case SPI_GETSOUNDSENTRY: return zero(48); case SPI_GETHIGHCONTRAST: return zero(12); case SPI_GETANIMATION: return zero(8);
    case SPI_GETBEEP: case SPI_GETBORDER: case SPI_GETICONTITLEWRAP: case SPI_GETFASTTASKSWITCH: case SPI_GETDRAGFULLWINDOWS: case SPI_GETKEYBOARDDELAY: return put(1);
    case SPI_GETKEYBOARDSPEED: return put(31);
    case SPI_GETSCREENSAVETIMEOUT: return put(600);
    case SPI_GETSCREENSAVEACTIVE: case SPI_GETGRIDGRANULARITY: case SPI_GETMENUDROPALIGNMENT: case SPI_GETSHOWSOUNDS: case SPI_GETKEYBOARDPREF:
    case SPI_GETSCREENREADER: case SPI_GETFONTSMOOTHING: case SPI_GETLOWPOWERTIMEOUT: case SPI_GETPOWEROFFTIMEOUT: case SPI_GETLOWPOWERACTIVE:
    case SPI_GETPOWEROFFACTIVE: case SPI_GETMOUSETRAILS: case SPI_GETSNAPTODEFBUTTON: case SPI_GETSCREENSAVERRUNNING: case SPI_GETSHOWIMEUI: return put(0);
    case SPI_GETDEFAULTINPUTLANG: return put(0x04090409);
    case SPI_GETMOUSEHOVERWIDTH: case SPI_GETMOUSEHOVERHEIGHT: return put(4);
    case SPI_GETMOUSEHOVERTIME: case SPI_GETMENUSHOWDELAY: return put(400);
    case SPI_GETWHEELSCROLLLINES: case SPI_GETWHEELSCROLLCHARS: return put(3);
    case SPI_GETMOUSESPEED: return put(10);
    case SPI_GETDESKWALLPAPER: putstr(p, "", ui_); return 1;
    case SPI_SETSCREENSAVEACTIVE: spi[SPI_GETSCREENSAVEACTIVE] = ui_; return 1;
    case SPI_ICONHORIZONTALSPACING: case SPI_ICONVERTICALSPACING: if (okp(p)) w32(p, 75); return 1;
    }
    if (act >= 0x1000 && act < 0x1100 && !(act & 1)) return put(act == SPI_GETGRADIENTCAPTIONS || act == SPI_GETKEYBOARDCUES || act == SPI_GETUIEFFECTS || act == SPI_GETHOTTRACKING);
    if (act >= 0x2000 && act < 0x2100 && !(act & 1)) return put(act == 0x2006 ? 1 : act == 0x200a ? 819200 : 0);
    return 1;
}

// ---------- display ----------
static const int modes[][2] = {{320, 200}, {320, 240}, {512, 384}, {640, 400}, {640, 480}, {800, 600}, {1024, 768}, {1280, 1024}};
static int orig_w, orig_h, orig_bpp;
static void devmode(u32 p, int w, int h, int bpp) {
    u32 sz = r16(p + 36); if (sz < 124 || sz > 156) sz = 148;
    memset(gptr(p), 0, sz);
    gstrcpy(p, "DISPLAY", 32); w16(p + 32, 0x400); w16(p + 34, 0x400); w16(p + 36, sz);
    w32(p + 40, DM_BITSPERPEL | DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFLAGS | DM_DISPLAYFREQUENCY);
    w32(p + 104, bpp); w32(p + 108, w); w32(p + 112, h); w32(p + 120, 60);
}
void reset_display() { if (orig_w) g_bpp = orig_bpp; orig_w = 0; }
static u32 enum_disp(u32 i, u32 p) {
    sync_process();
    if (!okp(p)) return 0;
    if (i == 0xffffffff || i == 0xfffffffe) { devmode(p, g_screen_w, g_screen_h, g_bpp); return 1; }
    const int n = std::size(modes); static const int bpp[] = {8, 16, 32};
    if (i >= n * 3) return 0;
    devmode(p, modes[i % n][0], modes[i % n][1], bpp[i / n]); return 1;
}
U(EnumDisplaySettingsA, 3) { return enum_disp(a[1], a[2]); }
U(EnumDisplaySettingsExA, 4) { return enum_disp(a[1], a[2]); }
static void apply_mode(int w, int h, int bpp) {
    bool ch = w != g_screen_w || h != g_screen_h || bpp != g_bpp;
    g_screen_w = w; g_screen_h = h; g_bpp = bpp;
    g_mx = std::min(g_mx, w - 1); g_my = std::min(g_my, h - 1);
    if (!ch) return;
    if (g_ui) { gdi_desktop(w, h); expose({0, 0, w, h}); }
    for (u32 t : std::vector<u32>(tops)) if (Win* x = W(t); x && !x->internal) post(t, WM_DISPLAYCHANGE, bpp, mklong(w, h));
}
static u32 change_disp(u32 p, u32 fl) {
    if (!okp(p)) { if (orig_w && !(fl & CDS_TEST)) { apply_mode(orig_w, orig_h, orig_bpp); orig_w = 0; } return 0; }
    u32 f = r32(p + 40);
    int w = r32(p + 108), h = r32(p + 112), bpp = r32(p + 104);
    if (!(f & DM_PELSWIDTH) && !(f == 0 && w)) w = g_screen_w;
    if (!(f & DM_PELSHEIGHT) && !(f == 0 && h)) h = g_screen_h;
    if (!(f & DM_BITSPERPEL) || !bpp) bpp = g_bpp;
    if (w < 320 || h < 200 || w > 4096 || h > 4096 || (bpp != 8 && bpp != 16 && bpp != 24 && bpp != 32)) return DISP_CHANGE_BADMODE;
    if (fl & CDS_TEST) return 0;
    logf("ui: display mode %dx%dx%d", w, h, bpp);
    if (!orig_w) { orig_w = g_screen_w; orig_h = g_screen_h; orig_bpp = g_bpp; }
    apply_mode(w, h, bpp); return 0;
}
U(ChangeDisplaySettingsA, 2) { return change_disp(a[0], a[1]); }
U(ChangeDisplaySettingsExA, 5) { return change_disp(a[1], a[3]); }
U(EnumDisplayDevicesA, 4) {
    if (a[1] || !okp(a[2])) return 0; u32 p = a[2], n = std::min<u32>(r32(p), 424); if (n < 168) return 0;
    memset(gptr(p + 4), 0, n - 4); gstrcpy(p + 4, "\\\\.\\DISPLAY1", 32); gstrcpy(p + 36, "Primary Display Driver", 128); w32(p + 164, 5); return 1;
}
constexpr u32 MON = 0x12340042;
U(MonitorFromWindow, 2) { return MON; }
U(MonitorFromRect, 2) { return MON; }
U(MonitorFromPoint, 3) { return MON; }
U(GetMonitorInfoA, 2) {
    u32 p = a[1]; if (!okp(p)) return 0;
    putrc(p + 4, {0, 0, g_screen_w, g_screen_h}); putrc(p + 20, {0, 0, g_screen_w, g_screen_h}); w32(p + 36, 1);
    if (r32(p) >= 72) gstrcpy(p + 40, "\\\\.\\DISPLAY1", 32);
    return 1;
}
U(EnumDisplayMonitors, 4) { GBuf r({0, 0, (u32)g_screen_w, (u32)g_screen_h}); guest_call(a[2], {MON, a[0], r, a[3]}); return 1; }

// ---------- clipboard ----------
static std::map<u32, u32> clip;
static u32 clip_owner, clip_viewer;
static bool clip_open;
static void clip_clear() { clip.clear(); }
std::string clip_get() { auto it = clip.find(CF_TEXT); return it == clip.end() ? "" : S(it->second); }
void clip_set(const std::string& s) { clip_clear(); clip[CF_TEXT] = gstrdup(s); }
U(OpenClipboard, 1) { clip_open = true; clip_owner = a[0]; return 1; }
U(CloseClipboard, 0) { clip_open = false; return 1; }
U(EmptyClipboard, 0) { clip_clear(); return 1; }
U(SetClipboardData, 2) { clip[a[0]] = a[1]; return a[1]; }
U(GetClipboardData, 1) {
    auto it = clip.find(a[0]); if (it != clip.end()) return it->second;
    if (a[0] == CF_OEMTEXT && clip.count(CF_TEXT)) return clip[CF_TEXT];
    if (a[0] == CF_TEXT && clip.count(CF_OEMTEXT)) return clip[CF_OEMTEXT];
    return 0;
}
U(IsClipboardFormatAvailable, 1) { return clip.count(a[0]) > 0; }
U(CountClipboardFormats, 0) { return clip.size(); }
U(EnumClipboardFormats, 1) { auto it = clip.upper_bound(a[0]); return it == clip.end() ? 0 : it->first; }
U(GetPriorityClipboardFormat, 2) { if (clip.empty()) return 0; for (int i = 0; i < a.i(1); i++) if (clip.count(r32(a[0] + 4 * i))) return r32(a[0] + 4 * i); return -1; }
U(GetClipboardOwner, 0) { return clip_owner; }
U(GetOpenClipboardWindow, 0) { return clip_open ? clip_owner : 0; }
U(GetClipboardViewer, 0) { return clip_viewer; }
U(SetClipboardViewer, 1) { u32 o = clip_viewer; clip_viewer = a[0]; return o; }
U(ChangeClipboardChain, 2) { if (clip_viewer == a[0]) clip_viewer = a[1]; return 1; }
U(GetClipboardFormatNameA, 3) { return 0; }
U(GetClipboardSequenceNumber, 0) { return 1; }

// ---------- caret ----------
static u32 caret_w; static int caret_x, caret_y;
U(CreateCaret, 4) { caret_w = a[0]; return 1; }
U(DestroyCaret, 0) { caret_w = 0; return 1; }
U(ShowCaret, 1) { return 1; }
U(HideCaret, 1) { return 1; }
U(SetCaretPos, 2) { caret_x = a.i(0); caret_y = a.i(1); return 1; }
U(GetCaretPos, 1) { w32(a[0], caret_x); w32(a[0] + 4, caret_y); return 1; }
U(GetCaretBlinkTime, 0) { return 530; }
U(SetCaretBlinkTime, 1) { return 1; }

// ---------- misc ----------
U(MessageBeep, 1) { return 1; }
U(WINNLSEnableIME, 2) { return 0; }
static u32 msgbox(const std::string& title, const std::string& text, u32 type) {
    logf("MessageBox [%s]: %s", title.c_str(), text.c_str());
    if (!cfg.headless && g_ask_hook) return g_ask_hook(title, text, type & 15);
    if (!cfg.headless) host_message(title, text);
    u32 t = type & 15; return t == 4 || t == 3 ? 6 : t == 2 ? 5 : t == 5 ? 4 : 1;
}
U(MessageBoxA, 4) { return msgbox(gstr(a[2]), gstr(a[1]), a[3]); }
U(MessageBoxExA, 5) { return msgbox(gstr(a[2]), gstr(a[1]), a[3]); }
U(MessageBoxIndirectA, 1) {
    u32 p = a[0]; auto str = [&](u32 v) { return v && v < 0x10000 ? load_string(r32(p + 8), v) : S(v); };
    return msgbox(str(r32(p + 16)), str(r32(p + 12)), r32(p + 20));
}
U(MessageBoxW, 4) { return msgbox(wstr(a[2]), wstr(a[1]), a[3]); }
U(WinHelpA, 4) { return 1; }
U(ExitWindowsEx, 2) { logf("ExitWindowsEx(%x)", a[0]); return 1; }
U(SetDebugErrorLevel, 1) { return 0; }
U(SetProcessDefaultLayout, 1) { return 1; }
U(GetProcessDefaultLayout, 1) { if (a[0]) w32(a[0], 0); return 1; }
U(GetThreadDesktop, 1) { return 0x5c; }  // QuickTime checks that a thread is alive this way
U(GetUserObjectInformationA, 5) { return 0; }
U(GetProcessWindowStation, 0) { return 0x100; }
U(SetShellWindow, 1) { return 0; }
U(RegisterDeviceNotificationA, 3) { return 0x1234; }
U(UnregisterDeviceNotification, 1) { return 1; }
U(BroadcastSystemMessageA, 5) { return 1; }
U(GetLastInputInfo, 1) { w32(a[0] + 4, now_ms()); return 1; }
U(IsGUIThread, 1) { return 1; }
U(GetGuiResources, 2) { return 100; }
U(AllowSetForegroundWindow, 1) { return 1; }
U(LockSetForegroundWindow, 1) { return 1; }

// DDE: not available.
U(DdeInitializeA, 4) { if (okp(a[0])) w32(a[0], 1); return 0; }
U(DdeUninitialize, 1) { return 1; }
U(DdeConnect, 4) { return 0; }
U(DdeDisconnect, 1) { return 1; }
U(DdeClientTransaction, 8) { return 0; }
U(DdeCreateStringHandleA, 3) { return reg_message(S(a[1])); }
U(DdeFreeStringHandle, 2) { return 1; }
U(DdeQueryStringA, 5) { return putstr(a[2], "", a.i(3)); }
U(DdeCreateDataHandle, 7) { return 0; }
U(DdeFreeDataHandle, 1) { return 1; }
U(DdeGetData, 4) { return 0; }
U(DdeGetLastError, 1) { return 0x400a; }
U(DdeNameService, 4) { return 1; }
U(DdePostAdvise, 3) { return 1; }
U(DdeCmpStringHandles, 2) { return a[0] == a[1] ? 0 : a[0] < a[1] ? -1 : 1; }
U(PackDDElParam, 3) { return mklong(a[1], a[2]); }
U(UnpackDDElParam, 4) { if (a[2]) w32(a[2], ulo16(a[1])); if (a[3]) w32(a[3], uhi16(a[1])); return 1; }
U(FreeDDElParam, 2) { return 1; }
U(ReuseDDElParam, 5) { return mklong(a[3], a[4]); }

}  // namespace ui
