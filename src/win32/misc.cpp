// Small system DLLs: rpcrt4, imm32, wininet, winspool, mpr, tapi32, aweman32, dciman32, dsetup.
#include "k32.h"

API("user32.dll", OffsetRect, 3) { for (int i = 0; i < 4; i++) w32(a[0] + 4 * i, r32(a[0] + 4 * i) + a[1 + (i & 1)]); return 1; }
API("kernel32.dll", DeviceIoControl, 8) { logf("DeviceIoControl %x", a[1]); if (a[6]) w32(a[6], 0); set_last_error(1); return 0; }
API("dsetup.dll", DirectXSetupGetVersion, 2) { if (a[0]) w32(a[0], 0x00040008); if (a[1]) w32(a[1], 0x00010385); return 1; }

// ---- rpcrt4 ----
#define RP(n, c) KAPI("rpcrt4.dll", n, c)
static bool nil(u32 p) { static const u8 z[16] = {}; return !p || !memcmp(gptr(p), z, 16); }
static void st0(u32 p) { if (p) w32(p, 0); }
RP(UuidCreate, 1) { guid_random(a[0]); return 0; }
RP(UuidCreateSequential, 1) { guid_random(a[0]); return 0; }
RP(UuidCreateNil, 1) { memset(gptr(a[0]), 0, 16); return 0; }
RP(UuidToStringA, 2) { w32(a[1], gstrdup(guid_str(a[0]))); return 0; }
RP(UuidToStringW, 2) { w32(a[1], adupw(guid_str(a[0]))); return 0; }
static u32 ufrom(u32 s, const std::string& v, u32 o) { if (!s) { memset(gptr(o), 0, 16); return 0; } return v.size() == 36 && guid_parse(v, o) ? 0 : 1705; }
RP(UuidFromStringA, 2) { return ufrom(a[0], gstr(a[0]), a[1]); }
RP(UuidFromStringW, 2) { return ufrom(a[0], wtoa(a[0]), a[1]); }
RP(RpcStringFreeA, 1) { gfree(r32(a[0])); w32(a[0], 0); return 0; }
RP(RpcStringFreeW, 1) { gfree(r32(a[0])); w32(a[0], 0); return 0; }
static int ucmp(u32 x, u32 y) {
    u8 z[16] = {}; u8 *p = x ? MEM + x : z, *q = y ? MEM + y : z;
    u32 a1, b1; memcpy(&a1, p, 4); memcpy(&b1, q, 4); if (a1 != b1) return a1 < b1 ? -1 : 1;
    for (int i = 4; i < 8; i += 2) { u16 m, n; memcpy(&m, p + i, 2); memcpy(&n, q + i, 2); if (m != n) return m < n ? -1 : 1; }
    int r = memcmp(p + 8, q + 8, 8); return r < 0 ? -1 : r > 0;
}
RP(UuidCompare, 3) { st0(a[2]); return ucmp(a[0], a[1]); }
RP(UuidEqual, 3) { st0(a[2]); return !ucmp(a[0], a[1]); }
RP(UuidIsNil, 2) { st0(a[1]); return nil(a[0]); }
RP(UuidHash, 2) { st0(a[1]); u16 h = 0; if (a[0]) for (int i = 0; i < 8; i++) h ^= r16(a[0] + 2 * i); return h; }
RP(NdrOleAllocate, 1) { return galloc(a[0]); }
RP(NdrOleFree, 1) { gfree(a[0]); return 0; }
KSTUBS(rpc, "rpcrt4.dll", {"CStdStubBuffer_AddRef", 1, 1}, {"CStdStubBuffer_Connect", 2, 0}, {"CStdStubBuffer_CountRefs", 1, 0},
    {"CStdStubBuffer_DebugServerQueryInterface", 2, 0x80004001}, {"CStdStubBuffer_DebugServerRelease", 2, 0}, {"CStdStubBuffer_Disconnect", 1, 0},
    {"CStdStubBuffer_Invoke", 3, 0x80004001}, {"CStdStubBuffer_IsIIDSupported", 2, 0}, {"CStdStubBuffer_QueryInterface", 3, 0x80004002},
    {"IUnknown_AddRef_Proxy", 1, 1}, {"IUnknown_QueryInterface_Proxy", 3, 0x80004002}, {"IUnknown_Release_Proxy", 1, 0},
    {"NdrCStdStubBuffer2_Release", 2, 0}, {"NdrCStdStubBuffer_Release", 2, 0}, {"NdrClientCall2", -1, 0x80004001}, {"NdrDllCanUnloadNow", 1, 1},
    {"NdrDllGetClassObject", 6, 0x80040111}, {"NdrDllRegisterProxy", 3, 0}, {"NdrDllUnregisterProxy", 3, 0}, {"NdrStubCall2", 4, 0},
    {"NdrStubForwardingFunction", 4, 0x80004001});

// ---- imm32: no IME installed ----
KSTUBS(imm2, "imm32.dll", {"ImmCreateContext", 0, 0x1c00}, {"ImmDestroyContext", 1, 1}, {"ImmReleaseContext", 2, 1}, {"ImmDisableIME", 1, 1});

// ---- wininet: offline ----
#define IN(n, c) KAPI("wininet.dll", n, c)
IN(InternetOpenA, 5) { return 0xcc0004; }
IN(InternetOpenW, 5) { return 0xcc0004; }
IN(InternetCloseHandle, 1) { return 1; }
IN(InternetGetConnectedState, 2) { if (a[0]) w32(a[0], 0x20); return 0; }
IN(InternetGetConnectedStateExA, 4) { if (a[0]) w32(a[0], 0x20); return 0; }
IN(InternetGetLastResponseInfoA, 3) { st0(a[0]); if (a[1] && a[2] && r32(a[2])) w8(a[1], 0); st0(a[2]); return 1; }
IN(InternetQueryOptionA, 4) {
    if (!a[2] || !a[3] || r32(a[3]) < 4) { if (a[3]) w32(a[3], 4); return k_err(122); }
    w32(a[2], 0); w32(a[3], 4); return 1;
}
IN(InternetCanonicalizeUrlA, 4) {
    std::string s = gstr(a[0]); u32 cap = r32(a[2]);
    if (cap <= s.size()) { w32(a[2], s.size() + 1); return k_err(122); }
    gstrcpy(a[1], s, cap); w32(a[2], s.size()); return 1;
}
IN(InternetCombineUrlA, 5) {
    std::string b = gstr(a[0]), r = gstr(a[1]), s = r.find("://") != r.npos ? r : b.substr(0, b.rfind('/') + 1) + r; u32 cap = r32(a[3]);
    if (cap <= s.size()) { w32(a[3], s.size() + 1); return k_err(122); }
    gstrcpy(a[2], s, cap); w32(a[3], s.size()); return 1;
}
// URL_COMPONENTS: size, scheme, schemelen, nScheme, host, hostlen, port, user, userlen, pass, passlen, path, pathlen, extra, extralen
IN(InternetCrackUrlA, 4) {
    std::string u = a[1] ? aget(a[0], a[1]) : std::string(gstr(a[0])); u32 c = a[3];
    size_t k = u.find("://"); if (k == u.npos) return k_err(12006);
    std::string sch = lower(u.substr(0, k));
    u32 id = sch == "ftp" ? 1 : sch == "gopher" ? 2 : sch == "http" ? 3 : sch == "https" ? 4 : sch == "file" ? 5 : 0;
    u32 port = id == 1 ? 21 : id == 2 ? 70 : id == 3 ? 80 : id == 4 ? 443 : 0;
    size_t h = k + 3, e = u.find_first_of("/?#", h); if (e == u.npos) e = u.size();
    size_t us = h, ul = 0, ps = h, pl = 0;
    size_t at = u.find('@', h);
    if (at != u.npos && at < e) { size_t co = u.find(':', h); if (co < at) { ul = co - h; ps = co + 1; pl = at - ps; } else ul = at - h; h = at + 1; }
    size_t he = e, co = u.find(':', h);
    if (co < e) { he = co; port = atoi(u.c_str() + co + 1); }
    size_t x = u.find_first_of("?#", e); if (x == u.npos) x = u.size();
    bool ok = true;
    auto put = [&](u32 o, size_t s, size_t n) {
        u32 p = r32(c + o), cap = r32(c + o + 4);
        if (p) { if (cap <= n) { w32(c + o + 4, n + 1); ok = false; return; } gstrcpy(p, u.substr(s, n), cap); w32(c + o + 4, n); }
        else if (cap) { w32(c + o, n ? a[0] + s : 0); w32(c + o + 4, n); }
    };
    bool ex = r32(c + 52) || r32(c + 56);
    put(4, 0, k); w32(c + 12, id); put(16, h, he - h); w16(c + 24, port); put(28, us, ul); put(36, ps, pl);
    put(44, e, (ex ? x : u.size()) - e); if (ex) put(52, x, u.size() - x);
    return ok ? 1 : k_err(122);
}
KSTUBS(inet2, "wininet.dll", {"InternetSetStatusCallback", 2, 0}, {"InternetSetStatusCallbackA", 2, 0}, {"InternetSetOptionA", 4, 1},
    {"InternetSetOptionExA", 5, 1}, {"InternetSetFilePointer", 5, 0xffffffff, 6}, {"InternetAttemptConnect", 1, 12007}, {"InternetErrorDlg", 5, 1223});

// ---- winspool.drv: no printers ----
KAPI("winspool.drv", EnumPrintersA, 7) { st0(a[5]); st0(a[6]); return 1; }
KAPI("winspool.drv", OpenPrinterA, 3) { st0(a[1]); return k_err(1801); }
KSTUBS(prn, "winspool.drv", {"ClosePrinter", 1, 1}, {"DocumentPropertiesA", 6, 0xffffffff, 1801}, {"GetPrinterA", 5, 0, 6},
    {"GetPrinterDriverA", 6, 0, 6}, {"GetDefaultPrinterA", 2, 0, 2}, {"DeviceCapabilitiesA", 5, 0xffffffff, 1801}, {"PrinterProperties", 2, 0, 6});

// ---- mpr ----
KSTUBS(mpr, "mpr.dll", {"WNetGetConnectionA", 3, 2250}, {"WNetGetConnectionW", 3, 2250}, {"WNetGetUserA", 3, 1222}, {"WNetOpenEnumA", 5, 1222},
    {"WNetEnumResourceA", 4, 259}, {"WNetCloseEnum", 1, 0}, {"WNetAddConnection2A", 4, 1222}, {"WNetCancelConnection2A", 3, 1222},
    {"WNetGetLastErrorA", 5, 1222}, {"WNetConnectionDialog", 2, 1222});

// ---- tapi32: no devices ----
KAPI("tapi32.dll", lineInitialize, 5) { w32(a[0], 0x7a01); w32(a[4], 0); return 0; }
KAPI("tapi32.dll", lineInitializeExA, 7) { w32(a[0], 0x7a01); w32(a[4], 0); return 0; }
KAPI("tapi32.dll", lineInitializeExW, 7) { w32(a[0], 0x7a01); w32(a[4], 0); return 0; }
KAPI("tapi32.dll", lineShutdown, 1) { return 0; }

// ---- aweman32: no AWE hardware (AWE_NO_DEVICE = 2) ----
KSTUBS(awe, "aweman32.dll", {"AWEManager", 4, 2}, {"_AWEManager@16", 4, 2}, {"#1", 4, 2}, {"#2", 4, 2});  // #2 is AWEManager in the real DLL

// ---- dciman32 ----
KSTUBS(dci, "dciman32.dll", {"DCIOpenProvider", 0, 0}, {"DCICloseProvider", 1, 0}, {"DCICreatePrimary", 2, 0xffffffff},
    {"DCICreateOffscreen", 9, 0xffffffff}, {"DCICreateOverlay", 3, 0xffffffff}, {"DCIEnum", 7, 0xffffffff}, {"DCISetSrcDestClip", 4, 0xffffffff},
    {"WinWatchOpen", 1, 0}, {"WinWatchClose", 1, 0}, {"WinWatchGetClipList", 4, 0}, {"WinWatchDidStatusChange", 1, 0},
    {"GetWindowRegionData", 3, 0}, {"GetDCRegionData", 3, 0}, {"DCIBeginAccess", 5, 0xffffffff}, {"DCIEndAccess", 1, 0},
    {"DCIDestroy", 1, 0}, {"DCIDraw", 1, 0xffffffff}, {"DCISetClipList", 2, 0xffffffff}, {"DCISetDestination", 3, 0xffffffff});
