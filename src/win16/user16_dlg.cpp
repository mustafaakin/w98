// Win16 USER: dialogs, menus and resources.
#include "user16.h"

namespace u16w {

u32 res(u16 inst, u32 type, u32 name, u32* size) {
    if (!name) return 0;
    if (okp(name) && r8(name) == '#') name = atoi(gstr(name) + 1) & 0xffff;
    if (!inst) inst = w16_hinst();
    u32 n = 0, r = res16(inst, type, name, &n);
    if (size) *size = n;
    return r;
}
static std::string rname(u32 n) { return n < 0x10000 ? "#" + std::to_string(n) : S(n); }

// ---------------- images ----------------
static std::map<std::string, u32> icache;
u32 icon_from(u32 d, u32 n, bool cursor) {
    if (!okp(d) || n < 16) return 0;
    u32 o = cursor ? 4 : 0;
    if (r32(d + o) == 40) return ua("CreateIconFromResourceEx", {d, n, !cursor, 0x30000, 0, 0, 0});
    return 0;
}
u32 load_icon16(u16 inst, u32 name, bool cursor, int cx, int cy) {
    const char* fn = cursor ? "LoadCursorA" : "LoadIconA";
    if (!name) return 0;
    if (!inst) return ua(fn, {0, name});
    u16 mod = w16_module_of(inst);
    std::string k = std::to_string(mod ? mod : inst) + (cursor ? "c" : "i") + lower(rname(name)) + "/" + std::to_string(cx);
    auto it = icache.find(k);
    if (it != icache.end() && icon_get(it->second)) return it->second;
    u32 n = 0, g = res(inst, cursor ? 12 : 14, name, &n), h = 0;
    if (g && n >= 6) {
        u32 id = ua("LookupIconIdFromDirectoryEx", {g, !cursor, (u32)(cx ? cx : 32), (u32)(cy ? cy : 32), 0});
        u32 d = id ? res(inst, cursor ? 1 : 3, id, &n) : 0;
        if (d) h = icon_from(d, n, cursor);
    }
    if (h) { if (Icon* i = icon_get(h)) i->shared = true; return icache[k] = h; }
    if (name >= 32512 && name < 32768) return ua(fn, {0, name});
    TRACE("user16: %s %s not found", cursor ? "cursor" : "icon", rname(name).c_str());
    return 0;
}
u32 load_bmp16(u16 inst, u32 name) {
    if (!name) return 0;
    if (!inst) return ua("LoadBitmapA", {0, name});
    u32 n = 0, d = res(inst, 2, name, &n);
    if (!d) {
        if (name >= 32734 && name < 32768) return ua("LoadBitmapA", {0, name});
        TRACE("user16: bitmap %s not found", rname(name).c_str());
        return 0;
    }
    // Copy with slack so a short resource cannot run into neighbouring memory.
    GBuf b(n + 4096); memcpy(gptr(b), gptr(d), n);
    return gdi_load_dib(b);
}
std::string load_str16(u16 inst, u32 id, bool* found) {
    if (found) *found = false;
    u32 n = 0, d = res(inst, 6, ((id & 0xffff) >> 4) + 1, &n);
    if (!d) return "";
    u32 o = 0;
    for (u32 i = 0; i < (id & 15); i++) { if (o >= n) return ""; o += 1 + r8(d + o); }
    if (o >= n) return "";
    if (found) *found = true;
    return std::string(gstr(d + o + 1), std::min<u32>(r8(d + o), n - o - 1));
}

// ---------------- menus ----------------
static bool parse_menu(u32 m, u32& p, u32 end, int depth) {
    if (depth > 16) return false;
    for (;;) {
        if (p + 2 > end) return false;
        u32 fl = r16(p); p += 2; u32 id = 0;
        if (!(fl & MF_POPUP)) { id = r16(p); p += 2; }
        u32 s = p; p += strnlen(gstr(p), end > p ? end - p : 0) + 1;
        u32 f = fl & ~MF_END;
        if (fl & MF_POPUP) {
            u32 sub = ua("CreatePopupMenu");
            if (!parse_menu(sub, p, end, depth + 1)) { ua("DestroyMenu", {sub}); return false; }
            ua("AppendMenuA", {m, f, sub, s});
        } else ua("AppendMenuA", {m, f, id, r8(s) ? s : 0});
        if (fl & MF_END) return true;
    }
}
static u32 menu_from(u32 t, u32 n) {
    if (!okp(t) || n < 6 || r16(t)) return 0;
    u32 p = t + 4 + r16(t + 2), m = ua("CreateMenu");
    if (!parse_menu(m, p, t + n, 0)) { ua("DestroyMenu", {m}); return 0; }
    return m;
}
u32 load_menu16(u16 inst, u32 name) {
    u32 n = 0, d = res(inst, 4, name, &n);
    if (!d) { TRACE("user16: menu %s not found", rname(name).c_str()); return 0; }
    return menu_from(d, n);
}
static u32 mdata(u32 fl, u32 d) {
    if (fl & MF_BITMAP) return to32(d);
    if (fl & MF_OWNERDRAW) return d;
    if (fl & MF_SEPARATOR) return 0;
    return lin(d);
}
static u32 mid(u32 fl, u32 id) { return fl & MF_POPUP ? to32(id) : id; }
static u32 mpos(u32 fl, u32 pos) {
    if (fl & MF_BYPOSITION) return pos;
    u32 h = to32(pos);  // a popup may be addressed by its handle
    return h != pos && is_menu(h) ? h : pos;
}
static u32 minsert(u32 m, u32 pos, u32 fl, u32 id, u32 d) {
    u32 p = (fl & MF_BYPOSITION) && pos == 0xffff ? 0xffffffff : mpos(fl, pos);
    return ret16(ua("InsertMenuA", {m, p, fl, mid(fl, id), mdata(fl, d)}));
}

// ---------------- dialogs ----------------
struct Tmpl {
    std::vector<u8> b;
    void w(u32 v) { b.push_back(v); b.push_back(v >> 8); }
    void l(u32 v) { w(v); w(v >> 16); }
    void s(const std::string& t) { for (u8 c : t) w(c); w(0); }
    void id(u32 v) { w(0xffff); w(v); }
    void align() { while (b.size() & 3) b.push_back(0); }
};
struct Rd {
    u32 p, end;
    bool bad = false;
    u32 u8_() { if (p >= end) { bad = true; return 0; } return r8(p++); }
    u32 u16_() { if (p + 2 > end) { bad = true; return 0; } p += 2; return r16(p - 2); }
    u32 u32_() { if (p + 4 > end) { bad = true; return 0; } p += 4; return r32(p - 4); }
    std::string s() { std::string o; while (u32 c = u8_()) o += char(c); return o; }
};

// Convert a 16-bit dialog template to the 32-bit layout and run it.
static u32 dialog(u16 inst, u32 t, u32 n, u32 owner, u32 proc, u32 param, bool modal) {
    init16();
    u32 fail = modal ? 0xffff : 0;
    if (!okp(t)) return fail;
    Rd r{t, t + (n ? n : 0x10000)};
    DlgCtx ctx;
    Frame f;
    u32 style = r.u32_(), cnt = r.u8_();
    int x = (s16)r.u16_(), y = (s16)r.u16_(), cx = (s16)r.u16_(), cy = (s16)r.u16_();
    if (r8(r.p) == 0xff) { r.p++; ctx.menu = load_menu16(inst, r.u16_()); }
    else { std::string m = r.s(); if (!m.empty()) { GStr g(m); ctx.menu = load_menu16(inst, g); } }
    std::string cls = r.s(), title = r.s();
    if (x == -32768) x = -1;
    Tmpl o;
    o.l(style); o.l(0); o.w(cnt); o.w(x); o.w(y); o.w(cx); o.w(cy);
    o.w(0); o.s(cls); o.s(title);
    if (style & DS_SETFONT) { o.w(r.u16_()); o.s(r.s()); }
    struct Extra { size_t off; u32 seg; };
    std::vector<Extra> extras;
    for (u32 i = 0; i < cnt && !r.bad; i++) {
        o.align();
        u32 ix = r.u16_(), iy = r.u16_(), iw = r.u16_(), ih = r.u16_(), id = r.u16_(), cs = r.u32_() | WS_CHILD;
        o.l(cs); o.l(0); o.w(ix); o.w(iy); o.w(iw); o.w(ih); o.w(id);
        if (r.p < r.end && (r8(r.p) & 0x80)) o.id(r.u8_()); else o.s(r.s());
        if (r.p < r.end && r8(r.p) == 0xff) { r.p++; o.id(r.u16_()); } else o.s(r.s());
        u32 e = r.u8_();
        if (e) {
            u32 seg = seg_from_lin(r.p);
            if (!seg) seg = f.copy(r.p, e);
            extras.push_back({o.b.size(), seg});
            u32 len = std::max<u32>(e + 2, 4);
            o.w(len); for (u32 k = 0; k < len - 2; k++) o.b.push_back(k < e ? r8(r.p + k) : 0);
            r.p += e;
        } else o.w(0);
    }
    if (r.bad) { logf("user16: truncated dialog template"); return fail; }
    GBuf b(o.b.size() + 16); memcpy(gptr(b), o.b.data(), o.b.size());
    for (auto& e : extras) ctx.data[b + e.off] = e.seg;
    dlgctx.push_back(&ctx);
    u32 h = ua(modal ? "DialogBoxIndirectParamA" : "CreateDialogIndirectParamA", {inst, b, owner, proc32(proc, true), param});
    std::erase(dlgctx, &ctx);
    if (!ctx.h && ctx.menu) ua("DestroyMenu", {ctx.menu});
    return modal ? ret16(h) : to16(h);
}
static u32 dialog_res(u16 inst, u32 name, u32 owner, u32 proc, u32 param, bool modal) {
    u32 n = 0, d = res(inst, 5, name, &n);
    if (!d) { logf("user16: dialog %s not found", rname(name).c_str()); return 0; }
    return dialog(inst, d, n, owner, proc, param, modal);
}
static u32 item(u32 h, u32 id) { return ua("GetDlgItem", {h, id}); }
static std::map<std::string, u32> acache;

}  // namespace u16w

using namespace u16w;

U16(87, DialogBox, "wzwS") { return dialog_res(a[0], a[1], H(2), a[3], 0, true); }
U16(239, DialogBoxParam, "wzwSl") { return dialog_res(a[0], a[1], H(2), a[3], a[4], true); }
U16(89, CreateDialog, "wzwS") { return dialog_res(a[0], a[1], H(2), a[3], 0, false); }
U16(241, CreateDialogParam, "wzwSl") { return dialog_res(a[0], a[1], H(2), a[3], a[4], false); }
U16(218, DialogBoxIndirect, "wwwS") { return dialog(a[0], gmlin(a[1]), gmem_size(a[1]), H(2), a[3], 0, true); }
U16(240, DialogBoxIndirectParam, "wwwSl") { return dialog(a[0], gmlin(a[1]), gmem_size(a[1]), H(2), a[3], a[4], true); }
static u32 avail(u32 seg) { Seg16* s = seg_get(seg >> 16); return s && s->limit >= (seg & 0xffff) ? s->limit - (seg & 0xffff) + 1 : 0; }
U16(219, CreateDialogIndirect, "wSwS") { return dialog(a[0], lin(a[1]), avail(a[1]), H(2), a[3], 0, false); }
U16(242, CreateDialogIndirectParam, "wSwSl") { return dialog(a[0], lin(a[1]), avail(a[1]), H(2), a[3], a[4], false); }

U16(92, SetDlgItemText, "wwP") { u32 c = item(H(0), a[1]); return c ? ret16(send16(c, WM_SETTEXT, 0, a[2])) : 0; }
U16(93, GetDlgItemText, "wwSw") {
    u32 c = item(H(0), a[1]);
    if (!c) { if (u32 p = lin(a[2]); p && a[3]) w8(p, 0); return 0; }
    return ret16(send16(c, WM_GETTEXT, a[3], a[2]));
}
U16(94, SetDlgItemInt, "wwww") { return ret16(ua("SetDlgItemInt", {H(0), a[1], a[3] ? I(2) : a[2], a[3]})); }
U16(95, GetDlgItemInt, "wwpw") {
    GBuf b(4); u32 r = ua("GetDlgItemInt", {H(0), a[1], b, a[3]});
    bool ok = b[0] && (a[3] ? (s32)r >= -32767 && (s32)r <= 32767 : r <= 65535);
    if (a[2]) w16(a[2], ok);
    return ok ? ret16(r) : 0;
}
U16(96, CheckRadioButton, "wwww") {
    Win* w = W(H(0)); if (!w) return 0;
    for (u32 k : std::vector<u32>(w->kids)) if (Win* c = W(k); c && (c->id & 0xffff) >= a[1] && (c->id & 0xffff) <= a[2])
        send16(k, WM_USER + 1, (c->id & 0xffff) == a[3], 0);
    return 1;
}
U16(97, CheckDlgButton, "www") { if (u32 c = item(H(0), a[1])) send16(c, WM_USER + 1, a[2], 0); return 1; }
U16(98, IsDlgButtonChecked, "ww") { u32 c = item(H(0), a[1]); return c ? ret16(send16(c, WM_USER, 0, 0)) : 0; }
U16(101, SendDlgItemMessage, "wwwwl") { u32 c = item(H(0), a[1]); return c ? send16(c, a[2], a[3], a[4]) : 0; }
U16(99, DlgDirSelect, "wpw") { return ret16(ua("DlgDirSelectExA", {H(0), a[1], 128, a[2]})); }
U16(194, DlgDirSelectComboBox, "wpw") { return ret16(ua("DlgDirSelectComboBoxExA", {H(0), a[1], 128, a[2]})); }
U16(100, DlgDirList, "wpwww") { return ret16(ua("DlgDirListA", {H(0), a[1], a[2], a[3], a[4] == DDL_DRIVES ? a[4] | DDL_EXCLUSIVE : a[4]})); }

FWD_TABLE(USER, "user32.dll",
    {88, "EndDialog", "EndDialog", "hs", 'w'},
    {91, "GetDlgItem", "GetDlgItem", "hw", 'h'},
    {103, "MapDialogRect", "MapDialogRect", "hr", 'w'},
    {195, "DlgDirListComboBox", "DlgDirListComboBoxA", "hPwww", 'w'},
    {227, "GetNextDlgGroupItem", "GetNextDlgGroupItem", "hhw", 'h'},
    {228, "GetNextDlgTabItem", "GetNextDlgTabItem", "hhw", 'h'},
    {243, "GetDialogBaseUnits", "GetDialogBaseUnits", "", 'l'},
    {422, "DlgDirSelectEx", "DlgDirSelectExA", "hPsw", 'w'},
    {423, "DlgDirSelectComboBoxEx", "DlgDirSelectComboBoxExA", "hPsw", 'w'},
    {151, "CreateMenu", "CreateMenu", "", 'h'},
    {159, "GetSubMenu", "GetSubMenu", "hw", 'h'},
    {187, "EndMenu", "EndMenu", "", 'w'},
    {263, "GetMenuItemCount", "GetMenuItemCount", "h", 's'},
    {264, "GetMenuItemID", "GetMenuItemID", "hw", 'w'},
    {358, "IsMenu", "IsMenu", "h", 'w'},
    {384, "SetMenuContextHelpId", "SetMenuContextHelpId", "hw", 'w'},
    {385, "GetMenuContextHelpId", "GetMenuContextHelpId", "h", 'w'},
    {415, "CreatePopupMenu", "CreatePopupMenu", "", 'h'},
    {416, "TrackPopupMenu", "TrackPopupMenu", "hwssshi", 'w'},
    {417, "GetMenuCheckMarkDimensions", "GetMenuCheckMarkDimensions", "", 'l'},
    {665, "GetMenuItemRect", "GetMenuItemRect", "hhwr", 'w'},
    {666, "CheckMenuRadioItem", "CheckMenuRadioItem", "hwwww", 'w'},
    {406, "CreateCursor", "CreateCursor", "wssssPP", 'h'},
    {407, "CreateIcon", "CreateIcon", "wsswwPP", 'h'},
    {364, "LookupIconIdFromDirectoryEx", "LookupIconIdFromDirectoryEx", "Pwssw", 'w'},
)

// ---------------- menus ----------------
U16(150, LoadMenu, "wz") { return to16(load_menu16(a[0], a[1])); }
U16(220, LoadMenuIndirect, "S") { return to16(menu_from(lin(a[0]), avail(a[0]))); }
U16(152, DestroyMenu, "w") { u32 m = H(0), r = ua("DestroyMenu", {m}); if (r) h16_drop(m); return ret16(r); }
U16(153, ChangeMenu, "wwSww") {
    u32 m = H(0), fl = a[4];
    if (fl & MF_APPEND) { fl &= ~MF_APPEND; return ret16(ua("AppendMenuA", {m, fl, mid(fl, a[3]), mdata(fl, a[2])})); }
    if (fl & MF_DELETE) { fl &= ~MF_DELETE; return ret16(ua("DeleteMenu", {m, mpos(fl, a[1]), fl})); }
    if (fl & MF_CHANGE) { fl &= ~MF_CHANGE; return ret16(ua("ModifyMenuA", {m, mpos(fl, a[1]), fl, mid(fl, a[3]), mdata(fl, a[2])})); }
    if (fl & MF_REMOVE) { fl &= ~MF_REMOVE; return ret16(ua("RemoveMenu", {m, mpos(fl, fl & MF_BYPOSITION ? a[1] : a[3]), fl})); }
    return minsert(m, a[1], fl, a[3], a[2]);
}
U16(154, CheckMenuItem, "www") { return ret16(ua("CheckMenuItem", {H(0), mpos(a[2], a[1]), a[2]})); }
U16(155, EnableMenuItem, "www") { return ret16(ua("EnableMenuItem", {H(0), mpos(a[2], a[1]), a[2]})); }
U16(161, GetMenuString, "wwpsw") { return ret16(ua("GetMenuStringA", {H(0), mpos(a[4], a[1]), a[2], I(3), a[4]})); }
U16(162, HiliteMenuItem, "wwww") { return ret16(ua("HiliteMenuItem", {H(0), H(1), mpos(a[3], a[2]), a[3]})); }
U16(217, LookupMenuHandle, "ws") { return a[0]; }
U16(250, GetMenuState, "www") { return ret16(ua("GetMenuState", {H(0), mpos(a[2], a[1]), a[2]})); }
U16(410, InsertMenu, "wwwwS") { return minsert(H(0), a[1], a[2], a[3], a[4]); }
U16(411, AppendMenu, "wwwS") { return ret16(ua("AppendMenuA", {H(0), a[1], mid(a[1], a[2]), mdata(a[1], a[3])})); }
U16(412, RemoveMenu, "www") { return ret16(ua("RemoveMenu", {H(0), mpos(a[2], a[1]), a[2]})); }
U16(413, DeleteMenu, "www") { return ret16(ua("DeleteMenu", {H(0), mpos(a[2], a[1]), a[2]})); }
U16(414, ModifyMenu, "wwwwS") { return ret16(ua("ModifyMenuA", {H(0), mpos(a[2], a[1]), a[2], mid(a[2], a[3]), mdata(a[2], a[4])})); }
U16(418, SetMenuItemBitmaps, "wwwww") { return ret16(ua("SetMenuItemBitmaps", {H(0), mpos(a[2], a[1]), a[2], H(3), H(4)})); }
U16(441, InsertMenuItem, "wwwp") {
    u32 p = a[3]; if (!p) return 0;
    GBuf b({44, r16(p + 2), r16(p + 4), r16(p + 6), r16(p + 8), to32(r16(p + 10)), to32(r16(p + 12)), to32(r16(p + 14)), r32(p + 16),
            mdata(r16(p + 4), r32(p + 20)), r16(p + 24)});
    return ret16(ua("InsertMenuItemA", {H(0), a[1], a[2], b}));
}

// ---------------- resources ----------------
U16(173, LoadCursor, "wz") { return to16(load_icon16(a[0], a[1], true)); }
U16(174, LoadIcon, "wz") { return to16(load_icon16(a[0], a[1], false)); }
U16(175, LoadBitmap, "wz") { return to16(load_bmp16(a[0], a[1])); }
U16(176, LoadString, "wwps") {
    bool found; std::string s = load_str16(a[0], a[1], &found);
    if (!a[2]) return s.size();
    int cap = a.s(3);
    if (cap <= 0) return 0;
    return putstr(a[2], s, cap);
}
U16(177, LoadAccelerators, "wz") {
    u32 n = 0, d = res(a[0], 9, a[1], &n);
    if (!d) return 0;
    std::string k = std::to_string(w16_module_of(a[0])) + "/" + lower(rname(a[1]));
    if (auto it = acache.find(k); it != acache.end()) return to16(it->second);
    u32 cnt = n / 5; GBuf b(6 * cnt + 8); u32 i = 0;
    for (; i < cnt; i++) {
        u32 s = d + 5 * i, o = b + 6 * i; u8 fl = r8(s);
        w8(o, fl & 0x7f); w16(o + 2, r16(s + 1)); w16(o + 4, r16(s + 3));
        if (fl & 0x80) { i++; break; }
    }
    u32 h = ua("CreateAcceleratorTableA", {b, i});
    if (h) acache[k] = h;
    return to16(h);
}
static u32 kill_icon(u32 h) {
    Icon* i = icon_get(h); if (!i) return 0;
    bool shared = i->shared;
    u32 r = ua("DestroyIcon", {h});
    if (!shared) h16_drop(h);
    return ret16(r);
}
U16(457, DestroyIcon, "w") { return kill_icon(H(0)); }
U16(458, DestroyCursor, "w") { return kill_icon(H(0)); }
U16(368, CopyIcon, "ww") { return to16(ua("CopyIcon", {H(1)})); }
U16(369, CopyCursor, "ww") { return to16(ua("CopyIcon", {H(1)})); }
U16(390, CopyImage, "wwssw") { return to16(ua("CopyImage", {H(0), a[1], I(2), I(3), a[4]})); }
U16(389, LoadImage, "wzwssw") {
    u32 type = a[2], fl = a[5];
    if (!a[0] || (fl & LR_LOADFROMFILE)) return to16(ua("LoadImageA", {0, a[1], type, I(3), I(4), fl}));
    if (type == IMAGE_ICON || type == IMAGE_CURSOR) return to16(load_icon16(a[0], a[1], type == IMAGE_CURSOR, a.s(3), a.s(4)));
    if (type != IMAGE_BITMAP) return 0;
    u32 h = load_bmp16(a[0], a[1]);
    if (h && (a.s(3) > 0 || a.s(4) > 0)) { u32 c = ua("CopyImage", {h, 0, I(3), I(4), 0}); if (c) { ga("DeleteObject", {h}); h = c; } }
    return to16(h);
}
U16(394, DrawIconEx, "wsswsswww") { return ret16(ua("DrawIconEx", {H(0), I(1), I(2), H(3), I(4), I(5), a[6], H(7), a[8]})); }
U16(395, GetIconInfo, "wp") {
    GBuf b(20);
    if (!a[1] || !ua("GetIconInfo", {H(0), b})) return 0;
    w16(a[1], b[0]); w16(a[1] + 2, b[1]); w16(a[1] + 4, b[2]); w16(a[1] + 6, to16(b[3])); w16(a[1] + 8, to16(b[4]));
    return 1;
}
U16(408, CreateCursorIconIndirect, "wppp") {
    u32 p = a[1]; if (!p) return 0;
    int hx = rs(p), hy = rs(p + 2), w = r16(p + 4), h = r16(p + 6), pl = r8(p + 10), bpp = r8(p + 11);
    if (pl * bpp == 1) return to16(ua("CreateCursor", {0, (u32)hx, (u32)hy, (u32)w, (u32)h, a[2], a[3]}));
    return to16(ua("CreateIcon", {0, (u32)w, (u32)h, (u32)pl, (u32)bpp, a[2], a[3]}));
}
U16(450, CreateIconFromResourceEx, "plwlssw") { return to16(icon_from(a[0], a[1], !a[2])); }
U16(455, GetIconID, "wl") {
    u32 d = gmlin(a[0]); if (!d) return 0;
    return ret16(ua("LookupIconIdFromDirectoryEx", {d, (a[1] & 0xffff) == 3, 32, 32, 0}));
}
U16(456, LoadIconHandler, "ww") { return to16(icon_from(gmlin(a[0]), gmem_size(a[0]), false)); }
