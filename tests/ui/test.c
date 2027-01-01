// Standalone Win32 GUI smoke test for the user32 implementation.
#include "api.h"
typedef unsigned int u32; typedef unsigned short u16;
#define S __stdcall
typedef struct { int l, t, r, b; } RECT;
typedef struct { u32 hwnd, msg, wp, lp, time; int x, y; } MSG;
void* memset(void* d, int c, unsigned n) { char* p = d; while (n--) *p++ = c; return d; }
void* memcpy(void* d, const void* s, unsigned n) { char* p = d; const char* q = s; while (n--) *p++ = *q++; return d; }
static int eq(const char* a, const char* b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int fails;
static void check(int c, const char* what) { char b[200]; if (!c) { fails++; wsprintfA(b, "FAIL %s", what); OutputDebugStringA(b); } }
#define CHECK(x) check(!!(x), #x)
static void logi(const char* f, int v) { char b[200]; wsprintfA(b, f, v); OutputDebugStringA(b); }

static int main_, inst, ticks, cbt, cwp, gm, kb, ms, cmd, lastcmd, drawn, xthread, seen_minmax, seen_pos, seen_erase, seen_enable, seen_scroll;
static int S wndproc(int h, u32 m, u32 wp, u32 lp) {
    switch (m) {
    case 0x24: seen_minmax++; break;
    case 0x47: seen_pos++; break;
    case 0x14: seen_erase++; break;
    case 0x0a: seen_enable++; break;
    case 0x114: case 0x115: seen_scroll++; break;
    case 0x113: ticks++; return 0;
    case 0x500: xthread = GetCurrentThreadId(); return wp + lp;
    case 0x111: cmd++; lastcmd = wp & 0xffff; if (lastcmd == 900) PostQuitMessage(0); return 0;
    case 0x2b: { u32* d = (u32*)lp; drawn++; int br = CreateSolidBrush(0x2080ff); FillRect(d[6], d + 7, br); DeleteObject(br); return 1; }
    case 0x10: DestroyWindow(h); PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, m, wp, lp);
}
static int S cbtproc(int c, u32 wp, u32 lp) { if (c == 3) cbt++; return CallNextHookEx(0, c, wp, lp); }
static int S cwpproc(int c, u32 wp, u32 lp) { cwp++; return CallNextHookEx(0, c, wp, lp); }
static int S gmproc(int c, u32 wp, u32 lp) { gm++; return CallNextHookEx(0, c, wp, lp); }
static int S kbproc(int c, u32 wp, u32 lp) { kb++; return CallNextHookEx(0, c, wp, lp); }
static int S msproc(int c, u32 wp, u32 lp) { ms++; return CallNextHookEx(0, c, wp, lp); }
static int counted;
static int S enumcb(int h, u32 lp) { counted++; return 1; }
static int S worker(u32 p) { return SendMessageA(main_, 0x500, 40, 2); }

static int mk(const char* cls, const char* t, u32 st, int x, int y, int w, int h, int id) {
    return CreateWindowExA(0, cls, t, 0x50000000 | st, x, y, w, h, main_, id, inst, 0);
}

// dialog template builder
static u16 tb[1024]; static int tn;
static void W16(int v) { tb[tn++] = v; }
static void W32(u32 v) { W16(v); W16(v >> 16); }
static void WS(const char* s) { while (*s) W16(*s++); W16(0); }
static void AL(void) { if (tn & 1) W16(0); }
static void dlg_begin(int ex, int n) {
    tn = 0; u32 st = 0x80c808c0;
    if (ex) { W16(1); W16(0xffff); W32(0); W32(0); W32(st); } else { W32(st); W32(0); }
    W16(n); W16(0); W16(0); W16(160); W16(80); W16(0); W16(0); WS("Test dialog");
    W16(8); if (ex) { W16(400); W16(0x100); } WS("MS Sans Serif");
}
static void dlg_item(int ex, int cls, int id, u32 st, int x, int y, int w, int h, const char* t) {
    AL(); st |= 0x50000000;
    if (ex) { W32(0); W32(0); W32(st); } else { W32(st); W32(0); }
    W16(x); W16(y); W16(w); W16(h); if (ex) W32(id); else W16(id);
    W16(0xffff); W16(cls); WS(t); W16(0);
}
static int S dlgproc(int h, u32 m, u32 wp, u32 lp) {
    if (m == 0x110) {
        char b[32]; int ok;
        CHECK(lp == 1234);
        CHECK(GetDlgCtrlID(GetDlgItem(h, 10)) == 10);
        SetDlgItemTextA(h, 10, "hello"); CHECK(GetDlgItemTextA(h, 10, b, 32) == 5 && eq(b, "hello"));
        SetDlgItemInt(h, 10, -42, 1); CHECK(GetDlgItemInt(h, 10, &ok, 1) == -42 && ok);
        CheckDlgButton(h, 11, 1); CHECK(IsDlgButtonChecked(h, 11) == 1);
        CheckRadioButton(h, 12, 13, 13); CHECK(IsDlgButtonChecked(h, 13) && !IsDlgButtonChecked(h, 12));
        CHECK(SendDlgItemMessageA(h, 10, 0x0e, 0, 0) == 3);
        RECT r = {0, 0, 4, 8}; MapDialogRect(h, &r); CHECK(r.r == 6 && r.b == 13);
        GetClientRect(h, &r); CHECK(r.r == 240 && r.b == 130);
        CHECK(GetNextDlgTabItem(h, GetDlgItem(h, 10), 0) == GetDlgItem(h, 11));
        SetTimer(h, 1, 50, 0);
        return 1;
    }
    if (m == 0x113) { CHECK(GetFocus() == GetDlgItem(h, 10)); KillTimer(h, 1); PostMessageA(h, 0x100, 13, 0); }
    if (m == 0x111 && (wp & 0xffff) == 1) { EndDialog(h, 77); return 1; }
    return 0;
}
static void test_dialog(int ex) {
    dlg_begin(ex, 5);
    dlg_item(ex, 0x81, 10, 0x810080, 10, 10, 100, 12, "");
    dlg_item(ex, 0x80, 11, 0x10003, 10, 26, 100, 10, "Check");
    dlg_item(ex, 0x80, 12, 0x30009, 10, 40, 50, 10, "A");
    dlg_item(ex, 0x80, 13, 0x9, 70, 40, 50, 10, "B");
    dlg_item(ex, 0x80, 1, 0x10001, 100, 60, 50, 14, "OK");
    CHECK(DialogBoxIndirectParamA(inst, tb, main_, dlgproc, 1234) == 77);
    CHECK(IsWindowEnabled(main_));
}

void start(void) {
    char b[256]; MSG msg; RECT r, r2;
    inst = GetModuleHandleA(0); int tid = GetCurrentThreadId();
    InitCommonControls();
    // strings and rects
    wsprintfA(b, "%d|%5s|%-4x|%04X|%c|%%|%lu|%.2s", -5, "ab", 255, 0xbe, 'z', 7, "xyz"); CHECK(eq(b, "-5|   ab|ff  |00BE|z|%|7|xy"));
    SetRect(&r, 0, 0, 10, 10); SetRect(&r2, 5, 5, 20, 20); RECT r3; CHECK(IntersectRect(&r3, &r, &r2) && r3.l == 5 && r3.r == 10);
    CHECK(UnionRect(&r3, &r, &r2) && r3.r == 20); InflateRect(&r3, 1, 1); CHECK(r3.l == -1 && PtInRect(&r3, 20, 20));
    CHECK(CharUpperA('a') == 'A' && IsCharAlphaA('q') && !IsCharAlphaA('1'));
    CHECK(MapVirtualKeyA('A', 0) == 0x1e && MapVirtualKeyA(0x1e, 1) == 'A' && VkKeyScanA('A') == 0x141);
    CHECK(GetKeyboardLayout(0) == 0x04090409);
    CHECK(GetSystemMetrics(0) >= 640 && GetSystemMetrics(2) == 16);
    u32 ncm[100]; memset(ncm, 0, sizeof ncm); ncm[0] = 340; CHECK(SystemParametersInfoA(0x29, 340, ncm, 0) && eq((char*)ncm + 24 + 28, "MS Sans Serif"));
    u32 dm[40]; memset(dm, 0, sizeof dm); ((u16*)dm)[18] = 124; CHECK(EnumDisplaySettingsA(0, -1, dm) && dm[27] >= 640); CHECK(EnumDisplaySettingsA(0, 0, dm)); CHECK(ChangeDisplaySettingsA(dm, 2) == 0);
    CHECK(RegisterWindowMessageA("foo") >= 0xc000 && RegisterWindowMessageA("foo") == RegisterWindowMessageA("FOO"));
    int g = GlobalAlloc(0, 8); memcpy((void*)GlobalLock(g), "clip", 5);
    OpenClipboard(0); EmptyClipboard(); SetClipboardData(1, g); CloseClipboard(); CHECK(IsClipboardFormatAvailable(1) && eq((char*)GetClipboardData(1), "clip"));

    int h1 = SetWindowsHookExA(5, cbtproc, 0, tid), h2 = SetWindowsHookExA(4, cwpproc, 0, tid);
    SetWindowsHookExA(3, gmproc, 0, tid); SetWindowsHookExA(2, kbproc, 0, tid); SetWindowsHookExA(7, msproc, 0, tid);
    u32 wc[10] = {8, (u32)wndproc, 0, 8, inst, LoadIconA(0, 32512), LoadCursorA(0, 32512), 16, 0, (u32)"TestWnd"};
    CHECK(RegisterClassA(wc));
    int menu = CreateMenu(), sub = CreatePopupMenu();
    AppendMenuA(sub, 0, 800, "&Open\tCtrl+O"); AppendMenuA(sub, 0x800, 0, 0); AppendMenuA(sub, 8, 801, "&Checked"); AppendMenuA(sub, 1, 802, "Disabled");
    AppendMenuA(menu, 0x10, sub, "&File"); AppendMenuA(menu, 0, 803, "&Help");
    CHECK(GetMenuItemCount(menu) == 2 && GetSubMenu(menu, 0) == sub && GetMenuItemID(sub, 0) == 800);
    CHECK(CheckMenuItem(menu, 800, 8) == 0 && (GetMenuState(menu, 800, 0) & 8)); CheckMenuItem(menu, 800, 0);
    CHECK(EnableMenuItem(menu, 800, 1) == 0); EnableMenuItem(menu, 800, 0);
    main_ = CreateWindowExA(0, "TestWnd", "w98 UI test", 0x00cf0000, 10, 10, 620, 460, 0, menu, inst, 0);
    CHECK(main_ && cbt == 1 && seen_minmax && GetMenu(main_) == menu);
    ShowWindow(main_, 1); UpdateWindow(main_);
    CHECK(GetActiveWindow() == main_ && GetFocus() == main_);
    SetWindowPos(main_, 0, 10, 10, 620, 461, 4); CHECK(seen_pos);
    SetWindowLongA(main_, 4, 99); CHECK(GetWindowLongA(main_, 4) == 99);
    SetPropA(main_, "p", 5); CHECK(GetPropA(main_, "P") == 5 && RemovePropA(main_, "p") == 5 && !GetPropA(main_, "p"));

    // client origin is (14, 52)
    int b1 = mk("BUTTON", "&Push", 0x10001, 40, 30, 100, 26, 100);
    int ed = mk("EDIT", "", 0x810080, 40, 62, 120, 22, 101);
    int cb = mk("BUTTON", "Check me", 0x10003, 40, 110, 100, 16, 102);
    int co = mk("COMBOBOX", "", 0x210003, 240, 38, 120, 120, 103);
    SendMessageA(co, 0x143, 0, "640 x 480"); SendMessageA(co, 0x143, 0, "800 x 600"); SendMessageA(co, 0x143, 0, "1024 x 768"); SendMessageA(co, 0x14e, 0, 0);
    mk("BUTTON", "Group", 7, 30, 135, 160, 70, 104);
    int ra = mk("BUTTON", "One", 0x20009, 40, 155, 100, 16, 105), rb = mk("BUTTON", "Two", 9, 40, 178, 100, 16, 106);
    SendMessageA(ra, 0xf1, 1, 0); SendMessageA(rb, 0xf5, 0, 0); CHECK(SendMessageA(rb, 0xf0, 0, 0) == 1 && !SendMessageA(ra, 0xf0, 0, 0));
    int dis = mk("BUTTON", "Disabled", 0x08000000, 40, 215, 100, 24, 107); CHECK(!IsWindowEnabled(dis));
    mk("BUTTON", "", 0xb, 40, 250, 100, 24, 108);
    mk("STATIC", "Some wrapped static text that spans more than one line.", 0, 40, 285, 150, 40, 109);
    int ic = mk("STATIC", "", 3, 40, 330, 32, 32, 110); SendMessageA(ic, 0x170, LoadIconA(0, 32516), 0);
    int lb = mk("LISTBOX", "", 0xa10003, 240, 80, 120, 80, 111);
    const char* names[] = {"delta", "alpha", "charlie", "bravo", "echo", "foxtrot", "golf", "hotel"};
    for (int i = 0; i < 8; i++) SendMessageA(lb, 0x180, 0, names[i]);
    SendMessageA(lb, 0x189, 0, b); CHECK(eq(b, "alpha") && SendMessageA(lb, 0x18b, 0, 0) == 8);
    SendMessageA(lb, 0x186, 2, 0); CHECK(SendMessageA(lb, 0x188, 0, 0) == 2);
    int me = mk("EDIT", "Multi\r\nline edit", 0xa01044, 240, 170, 120, 60, 112); CHECK(SendMessageA(me, 0xba, 0, 0) == 2);
    SendMessageA(me, 0xb1, 0, 5);
    int sb = mk("SCROLLBAR", "", 0, 240, 240, 120, 16, 113); SetScrollPos(sb, 2, 30, 1); CHECK(GetScrollPos(sb, 2) == 30);
    int pb = mk("msctls_progress32", "", 0, 240, 270, 120, 18, 114); SendMessageA(pb, 0x402, 60, 0); CHECK(SendMessageA(pb, 0x408, 0, 0) == 60);
    int tr = mk("msctls_trackbar32", "", 1, 240, 300, 120, 32, 115); SendMessageA(tr, 0x406, 1, 10 << 16); SendMessageA(tr, 0x405, 1, 4); CHECK(SendMessageA(tr, 0x400, 0, 0) == 4);
    int ue = mk("EDIT", "5", 0x800000, 240, 345, 50, 20, 116);
    int ud = mk("msctls_updown32", "", 0x16, 0, 0, 16, 20, 117); SendMessageA(ud, 0x466 - 1, 0, 100); CHECK(SendMessageA(ud, 0x46a, 0, 0) == ue && (SendMessageA(ud, 0x468, 0, 0) & 0xffff) == 5);
    int tab = mk("SysTabControl32", "", 0, 380, 30, 210, 300, 118);
    u32 ti[7] = {1, 0, 0, (u32)"First"}; SendMessageA(tab, 0x1307, 0, ti); ti[3] = (u32)"Second"; SendMessageA(tab, 0x1307, 1, ti); CHECK(SendMessageA(tab, 0x1304, 0, 0) == 2);
    int lv = mk("SysListView32", "", 0x800001, 390, 70, 190, 120, 119);
    u32 lc[8] = {7, 0, 100, (u32)"Name"}; SendMessageA(lv, 0x101b, 0, lc); lc[2] = 70; lc[3] = (u32)"Value"; SendMessageA(lv, 0x101b, 1, lc);
    for (int i = 0; i < 4; i++) { u32 li[10] = {1, i, 0, 0, 0, (u32)names[i]}; CHECK(SendMessageA(lv, 0x1007, 0, li) == i); li[2] = 1; li[5] = (u32)"42"; SendMessageA(lv, 0x102e, i, li); }
    u32 ls[10] = {0, 0, 0, 3, 3}; SendMessageA(lv, 0x102b, 1, ls); CHECK(SendMessageA(lv, 0x100c, -1, 2) == 1);
    int iml = ImageList_Create(16, 16, 0x21, 1, 1); CHECK(ImageList_ReplaceIcon(iml, -1, LoadIconA(0, 32515)) == 0 && ImageList_GetImageCount(iml) == 1);
    int st = CreateStatusWindowA(0x50000000, "Ready", main_, 120); CHECK(st);

    // hierarchy
    CHECK(GetParent(b1) == main_ && IsChild(main_, b1) && GetWindow(main_, 5) == b1 && GetWindow(b1, 2) == ed);
    int pt[2] = {0, 0}; ClientToScreen(b1, pt); CHECK(pt[0] == 54 && pt[1] == 82);
    CHECK(WindowFromPoint(pt[0] + 5, pt[1] + 5) == b1);
    MapWindowPoints(0, ed, pt, 1); CHECK(pt[0] == -2 && pt[1] == -34);
    counted = 0; EnumChildWindows(main_, enumcb, 0); CHECK(counted > 20);
    counted = 0; EnumThreadWindows(tid, enumcb, 0); CHECK(counted == 1);
    counted = 0; EnumWindows(enumcb, 0); CHECK(counted == 1);
    SetCapture(b1); CHECK(GetCapture() == b1); ReleaseCapture(); CHECK(!GetCapture());
    SetFocus(b1); CHECK(GetFocus() == b1); EnableWindow(b1, 0); CHECK(GetFocus() != b1); EnableWindow(b1, 1);
    UnhookWindowsHookEx(h1); UnhookWindowsHookEx(h2); CHECK(cwp > 0);

    // threads, timers, waits
    int th = CreateThread(0, 0, worker, 0, 0, 0);
    while (MsgWaitForMultipleObjects(1, &th, 0, 3000, 0xff) == 1) while (PeekMessageA(&msg, 0, 0, 0, 1)) DispatchMessageA(&msg);
    int code = 0; GetExitCodeThread(th, &code); CHECK(code == 42 && xthread == tid);
    SetTimer(main_, 7, 20, 0);
    int ev = CreateEventA(0, 1, 0, 0);
    while (!ticks && MsgWaitForMultipleObjects(1, &ev, 0, 2000, 0xff) == 1) while (PeekMessageA(&msg, 0, 0, 0, 1)) DispatchMessageA(&msg);
    CHECK(ticks > 0 && KillTimer(main_, 7));
    CHECK(MsgWaitForMultipleObjects(1, &ev, 0, 30, 0xff) == 0x102);

    test_dialog(0); test_dialog(1);
    SetFocus(main_);
    logi("setup done, %d failures", fails);

    SetTimer(main_, 9, 10000, 0);
    while (GetMessageA(&msg, 0, 0, 0)) {
        if (msg.msg == 0x113 && msg.wp == 9) break;
        if (msg.msg == 0x100 && msg.wp == 13) break;
        TranslateMessage(&msg); DispatchMessageA(&msg);
    }
    GetWindowTextA(ed, b, 100);
    CHECK(eq(b, "hi"));
    CHECK(SendMessageA(cb, 0xf0, 0, 0) == 1);
    CHECK(SendMessageA(co, 0x147, 0, 0) > 0);
    CHECK(lastcmd == 800);
    CHECK(seen_erase && drawn && gm && kb && ms);
    logi("interactive done, %d failures", fails);
    ExitProcess(fails ? 1 : 0);
}
