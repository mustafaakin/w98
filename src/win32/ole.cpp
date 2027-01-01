// ole32.dll: COM activation, memory, streams.
#include "k32.h"
#define O(n, c) KAPI("ole32.dll", n, c)

static const u32 CLASSNOTREG = 0x80040154;
static std::map<std::string, std::function<u32(u32, u32)>>& classes() { static std::map<std::string, std::function<u32(u32, u32)>> m; return m; }
void com_register(const std::string& c, std::function<u32(u32, u32)> f) {
    std::string k = lower(c); if (!k.empty() && k[0] == '{') k = k.substr(1, 36);
    classes()[k] = std::move(f);
}
static const char* IID_CF = "00000001-0000-0000-c000-000000000046";

// Factories registered at runtime by the guest.
static std::map<u32, std::pair<std::string, u32>> guest_classes;
static u32 next_cookie = 1;

static u32 builtin_factory(const std::string& c) {
    static std::vector<std::string> ids; static u32 vt;
    if (!vt) vt = k_vtable("IClassFactory", {IUNK,
        M(CreateInstance, 3, { auto it = classes().find(ids[com_id(a[0])]); return it == classes().end() ? CLASSNOTREG : it->second(a[2], a[3]); }),
        MOK(LockServer, 1)});
    ids.push_back(c); return k_obj(vt, ids.size() - 1);
}
static std::string server_path(u32 clsid) {
    std::string k = "HKCR\\CLSID\\" + guid_braced(clsid);
    std::string t = reg_str(k + "\\TreatAs");
    if (!t.empty() && strcasecmp(t.c_str(), guid_braced(clsid).c_str())) k = "HKCR\\CLSID\\" + t;
    std::string p = trim(k_expand_env(reg_str(k + "\\InprocServer32")));
    if (!p.empty() && p[0] == '"') p = p.substr(1, p.find('"', 1) - 1);
    return p;
}
static u32 guest_factory(u32 clsid, u32 iid, u32 out) {
    std::string c = guid_str(clsid);
    for (auto& [k, v] : guest_classes) if (v.first == c) return k_com(v.second, 0, {iid, out});
    if (g_game.get("comfallback") == "0") return CLASSNOTREG;
    std::string p = server_path(clsid);
    if (p.empty() || mod_is_builtin(p)) return CLASSNOTREG;
    std::string f = k_search_path(p);
    if (f.empty()) f = k_search_path(p.substr(p.find_last_of("\\/") + 1));
    if (f.empty()) { logf("COM %s: server %s not installed", c.c_str(), p.c_str()); return CLASSNOTREG; }
    Module* m = mod_load(f); if (!m) return CLASSNOTREG;
    u32 fn = mod_proc(m, "DllGetClassObject"); if (!fn) return CLASSNOTREG;
    logf("COM %s via %s", c.c_str(), f.c_str());
    return guest_call(fn, {clsid, iid, out});
}
static u32 create(u32 clsid, u32 outer, u32 iid, u32 out) {
    if (!out) return E_POINTER_;
    w32(out, 0);
    std::string c = guid_str(clsid);
    auto it = classes().find(c);
    if (it != classes().end()) return it->second(iid, out);
    GBuf f(4);
    u32 r = guest_factory(clsid, k_guid(IID_CF), f);
    if (r || !r32(f)) { logf("CoCreateInstance %s (iid %s) unsupported (%x)", c.c_str(), guid_str(iid).c_str(), r); return r ? r : CLASSNOTREG; }
    u32 fac = r32(f);
    r = k_com(fac, 3, {outer, iid, out});
    k_com(fac, 2, {});
    if (r) logf("COM %s: CreateInstance failed %x", c.c_str(), r);
    return r;
}
u32 k_cocreate(u32 clsid, u32 outer, u32 iid, u32 out) { return create(clsid, outer, iid, out); }

O(CoInitialize, 1) { return 0; }
O(CoInitializeEx, 2) { return 0; }
O(CoUninitialize, 0) { return 0; }
O(OleInitialize, 1) { return 0; }
O(OleUninitialize, 0) { return 0; }
O(CoCreateInstance, 5) { return create(a[0], a[1], a[3], a[4]); }
O(CoCreateInstanceEx, 6) {
    GBuf u(4); u32 r = create(a[0], a[1], k_guid("00000000-0000-0000-c000-000000000046"), u);
    if (r) return r;
    u32 ok = 0;
    for (u32 i = 0; i < a[4]; i++) { u32 q = a[5] + 12 * i, h = k_com(r32(u), 0, {r32(q), q + 4}); w32(q + 8, h); ok += !h; }
    k_com(r32(u), 2, {});
    return ok == a[4] ? 0 : ok ? 0x80012 : E_NOINTERFACE_;
}
O(CoGetClassObject, 5) {
    if (!a[4]) return E_POINTER_;
    w32(a[4], 0); std::string c = guid_str(a[0]);
    if (classes().count(c)) { w32(a[4], builtin_factory(c)); return 0; }
    u32 r = guest_factory(a[0], a[3], a[4]);
    if (r) logf("CoGetClassObject %s unsupported", c.c_str());
    return r;
}
O(CoRegisterClassObject, 5) { k_com(a[1], 1, {}); guest_classes[next_cookie] = {guid_str(a[0]), a[1]}; w32(a[4], next_cookie++); return 0; }
O(CoRevokeClassObject, 1) { auto it = guest_classes.find(a[0]); if (it != guest_classes.end()) { u32 o = it->second.second; guest_classes.erase(it); k_com(o, 2, {}); } return 0; }
O(CoCreateGuid, 1) { guid_random(a[0]); return 0; }
O(IsEqualGUID, 2) { return guid_eq(a[0], a[1]); }
O(CoTaskMemAlloc, 1) { return galloc(a[0]); }
O(CoTaskMemFree, 1) { gfree(a[0]); return 0; }
O(CoTaskMemRealloc, 2) { if (!a[1] && a[0]) { gfree(a[0]); return 0; } return grealloc(a[0], a[1]); }
O(CoFileTimeNow, 1) { wr<u64>(a[0], ft_now()); return 0; }
O(CoGetTreatAsClass, 2) { memcpy(gptr(a[1]), gptr(a[0]), 16); return 1; }
O(CoLoadLibrary, 2) { Module* m = mod_load(wtoa(a[0])); return m ? m->base : 0; }
O(CoRegisterMessageFilter, 2) { static u32 f; if (a[1]) w32(a[1], f); else if (f) k_com(f, 2, {}); f = a[0]; if (f) k_com(f, 1, {}); return 0; }

u32 k_malloc_obj() {
    static u32 o;
    if (!o) o = k_obj(k_vtable("IMalloc", {IUNK,
        M(Alloc, 1, { return galloc(a[1]); }),
        M(Realloc, 2, { if (!a[2] && a[1]) { gfree(a[1]); return 0; } return grealloc(a[1], a[2]); }),
        M(Free, 1, { gfree(a[1]); return 0; }),
        M(GetSize, 1, { return gsize(a[1]); }),
        MRET(DidAlloc, 1, 0xffffffff), MOK(HeapMinimize, 0)}), 0);
    return o;
}
O(CoGetMalloc, 2) { w32(a[1], k_malloc_obj()); return 0; }

// ---- strings ----
static u32 clsid_from_progid(const std::string& p, u32 out) {
    std::string c = reg_str("HKCR\\" + p + "\\CLSID");
    if (c.empty()) { std::string v = reg_str("HKCR\\" + p + "\\CurVer"); if (!v.empty()) c = reg_str("HKCR\\" + v + "\\CLSID"); }
    return !c.empty() && guid_parse(c, out) ? 0 : 0x800401f3;
}
O(CLSIDFromProgID, 2) { return clsid_from_progid(wtoa(a[0]), a[1]); }
O(CLSIDFromString, 2) {
    if (!a[0]) { memset(gptr(a[1]), 0, 16); return 0; }
    std::string s = wtoa(a[0]);
    if (!s.empty() && s[0] == '{') return guid_parse(s, a[1]) ? 0 : 0x800401f3;
    return clsid_from_progid(s, a[1]);
}
O(IIDFromString, 2) { if (!a[0]) { memset(gptr(a[1]), 0, 16); return 0; } return guid_parse(wtoa(a[0]), a[1]) ? 0 : 0x800401f4; }
O(StringFromCLSID, 2) { w32(a[1], adupw(guid_braced(a[0]))); return 0; }
O(StringFromIID, 2) { w32(a[1], adupw(guid_braced(a[0]))); return 0; }
O(StringFromGUID2, 3) { if (a[2] < 39) return 0; atow(a[1], guid_braced(a[0]), 39); return 39; }
O(ProgIDFromCLSID, 2) {
    std::string p = reg_str("HKCR\\CLSID\\" + guid_braced(a[0]) + "\\ProgID");
    if (p.empty()) { w32(a[1], 0); return CLASSNOTREG; }
    w32(a[1], adupw(p)); return 0;
}

// ---- IStream / ILockBytes on HGLOBAL ----
struct Store { u32 h, size; bool own; int refs = 1; };
struct Strm { std::shared_ptr<Store> s; u32 pos = 0; };
static std::map<u32, Strm> strms; static u32 nexts = 1;
static Strm& ST(const Args& a) { return strms[com_id(a[0])]; }
static void grow(Store& s, u32 n) {
    if (n > gsize(s.h)) s.h = grealloc(s.h, std::max(n, n + n / 2));
    if (n > s.size) { memset(gptr(s.h + s.size), 0, n - s.size); s.size = n; }
}
static u32 st_read(Store& s, u32 off, u32 buf, u32 n, u32 pn) {
    u32 k = off < s.size ? std::min(n, s.size - off) : 0;
    if (k) memcpy(gptr(buf), gptr(s.h + off), k);
    if (pn) w32(pn, k); return k;
}
static void st_write(Store& s, u32 off, u32 buf, u32 n, u32 pn) {
    if (n) { grow(s, off + n); memcpy(gptr(s.h + off), gptr(buf), n); }
    if (pn) w32(pn, n);
}
static u32 st_stat(Store& s, u32 p, u32 type) { memset(gptr(p), 0, 72); w32(p + 4, type); w32(p + 8, s.size); w32(p + 40, 2); return 0; }
static u32 st_release(const Args& a) {
    u32 r = k_release(a);
    if (!r) { auto it = strms.find(com_id(a[0])); if (it != strms.end()) { auto s = it->second.s; strms.erase(it); if (s.use_count() == 1 && s->own) gfree(s->h); } }
    return r;
}
static u32 new_stream(std::shared_ptr<Store> s, u32 pos);
static u32 new_stream(std::shared_ptr<Store> s, u32 pos) {
    static u32 vt;
    if (!vt) vt = k_vtable("IStream", {ComMethod{"QueryInterface", 2, k_qi_self}, ComMethod{"AddRef", 0, k_addref}, ComMethod{"Release", 0, st_release},
        M(Read, 3, { auto& t = ST(a); t.pos += st_read(*t.s, t.pos, a[1], a[2], a[3]); return 0; }),
        M(Write, 3, { auto& t = ST(a); st_write(*t.s, t.pos, a[1], a[2], a[3]); t.pos += a[2]; return 0; }),
        M(Seek, 4, { auto& t = ST(a); s64 b = a[3] == 0 ? 0 : a[3] == 1 ? t.pos : t.s->size, n = b + a.i(1);
            if (n < 0) return 0x80030001; t.pos = n; if (a[4]) wr<u64>(a[4], n); return 0; }),
        M(SetSize, 2, { auto& s = *ST(a).s; if (a[1] > s.size) grow(s, a[1]); else s.size = a[1]; return 0; }),
        M(CopyTo, 5, { auto& t = ST(a); u32 n = t.pos < t.s->size ? std::min(a[2], t.s->size - t.pos) : 0; GBuf w(4);
            u32 src = t.s->h + t.pos; t.pos += n; u32 r = k_com(a[1], 4, {src, n, w});
            if (a[4]) wr<u64>(a[4], n); if (a[5]) wr<u64>(a[5], r32(w)); return r; }),
        MOK(Commit, 1), MOK(Revert, 0), MRET(LockRegion, 5, 0x80030001), MRET(UnlockRegion, 5, 0x80030001),
        M(Stat, 2, { return st_stat(*ST(a).s, a[1], 2); }),
        M(Clone, 1, { auto& t = ST(a); w32(a[1], new_stream(t.s, t.pos)); return 0; })});
    strms[nexts] = {s, pos}; return k_obj(vt, nexts++);
}
static std::shared_ptr<Store> mkstore(u32 h, bool own) {
    auto s = std::make_shared<Store>(); s->h = h ? h : galloc(256); s->size = h ? gsize(h) : 0; s->own = own; return s;
}
O(CreateStreamOnHGlobal, 3) { if (!a[2]) return E_INVALIDARG_; w32(a[2], new_stream(mkstore(a[0], a[1]), 0)); return 0; }
static u32 hg_of(u32 o, u32 out) {
    if (!k_valid(o, 16)) return E_INVALIDARG_;
    auto it = strms.find(com_id(o)); if (it == strms.end()) return E_INVALIDARG_;
    auto& s = *it->second.s; s.h = grealloc(s.h, s.size); w32(out, s.h); return 0;
}
O(GetHGlobalFromStream, 2) { return hg_of(a[0], a[1]); }
O(GetHGlobalFromILockBytes, 2) { return hg_of(a[0], a[1]); }
O(CreateILockBytesOnHGlobal, 3) {
    static u32 vt;
    if (!vt) vt = k_vtable("ILockBytes", {ComMethod{"QueryInterface", 2, k_qi_self}, ComMethod{"AddRef", 0, k_addref}, ComMethod{"Release", 0, st_release},
        M(ReadAt, 5, { st_read(*ST(a).s, a[1], a[3], a[4], a[5]); return 0; }),
        M(WriteAt, 5, { st_write(*ST(a).s, a[1], a[3], a[4], a[5]); return 0; }),
        MOK(Flush, 0),
        M(SetSize, 2, { auto& s = *ST(a).s; if (a[1] > s.size) grow(s, a[1]); else s.size = a[1]; return 0; }),
        MRET(LockRegion, 5, 0x80030001), MRET(UnlockRegion, 5, 0x80030001),
        M(Stat, 2, { return st_stat(*ST(a).s, a[1], 3); })});
    strms[nexts] = {mkstore(a[0], a[1]), 0}; w32(a[2], k_obj(vt, nexts++)); return 0;
}
O(WriteClassStm, 2) { return k_com(a[0], 4, {a[1], 16, 0}); }
O(ReadClassStm, 2) { GBuf n(4); u32 r = k_com(a[0], 3, {a[1], 16, n}); return r ? r : r32(n) == 16 ? 0 : 0x8003001e; }
O(WriteClassStg, 2) { return k_com(a[0], 15, {a[1]}); }
O(ReadClassStg, 2) { GBuf st(72); u32 r = k_com(a[0], 17, {st, 1}); if (!r) memcpy(gptr(a[1]), gptr(st + 48), 16); return r; }
O(OleSaveToStream, 2) {
    GBuf c(16); u32 r = k_com(a[0], 3, {c}); if (r) return r;
    if ((r = k_com(a[1], 4, {c, 16, 0}))) return r;
    return k_com(a[0], 6, {a[1], 1});
}
O(OleLoadFromStream, 3) { GBuf c(16); u32 r = k_com(a[0], 3, {c, 16, 0}); if (r) return r; if ((r = create(c, 0, a[1], a[2]))) return r; return k_com(r32(a[2]), 5, {a[0]}); }
O(StgIsStorageFile, 1) {
    VFile* f = vfs_open(wtoa(a[0])); if (!f) return 0x80030002;
    u8 h[8] = {}; vfs_read(f, h, 8); vfs_close(f);
    static const u8 sig[8] = {0xd0, 0xcf, 0x11, 0xe0, 0xa1, 0xb1, 0x1a, 0xe1}; return memcmp(h, sig, 8) ? 1 : 0;
}
O(ReleaseStgMedium, 1) {
    u32 m = a[0]; if (!m) return 0;
    u32 ty = r32(m), h = r32(m + 4), u = r32(m + 8);
    if (ty == 4 || ty == 8) { if (h) k_com(h, 2, {}); }
    else if (!u) { if (ty == 1) gfree(h); else if (ty == 2) gfree(h); }
    if (u) k_com(u, 2, {});
    w32(m, 0); w32(m + 4, 0); w32(m + 8, 0); return 0;
}
O(OleDuplicateData, 3) { u32 n = gsize(a[0]); if (!n) return 0; u32 p = galloc(n); memcpy(gptr(p), gptr(a[0]), n); return p; }
O(OleRegGetUserType, 3) { std::string s = reg_str("HKCR\\CLSID\\" + guid_braced(a[0])); if (s.empty()) return 0x80040150; w32(a[2], adupw(s)); return 0; }
O(OleRegGetMiscStatus, 3) { w32(a[2], atoi(reg_str("HKCR\\CLSID\\" + guid_braced(a[0]) + "\\MiscStatus").c_str())); return 0; }
O(CoCreateFreeThreadedMarshaler, 2) {
    static u32 vt = k_vtable("IMarshal", {
        M(QueryInterface, 2, { u32 id = r32(a[1]); if (id == 3 || id == 0) return k_qi_self(a); w32(a[2], 0); return E_NOINTERFACE_; }),
        ComMethod{"AddRef", 0, k_addref}, ComMethod{"Release", 0, k_release},
        M(GetUnmarshalClass, 6, { memcpy(gptr(a[6]), gptr(k_guid("0000033a-0000-0000-c000-000000000046")), 16); return 0; }),
        M(GetMarshalSizeMax, 6, { w32(a[6], 8); return 0; }),
        M(MarshalInterface, 6, { GBuf b(8); w32(b, r32(a[0] + 12) ? r32(a[0] + 12) : a[3]); w32(b + 4, a[3]); k_com(a[3], 1, {}); return k_com(a[1], 4, {b, 8, 0}); }),
        M(UnmarshalInterface, 3, { GBuf b(8); u32 r = k_com(a[1], 3, {b, 8, 0}); if (r) return r; u32 o = r32(b + 4); r = k_com(o, 0, {a[2], a[3]}); k_com(o, 2, {}); return r; }),
        M(ReleaseMarshalData, 1, { GBuf b(8); u32 r = k_com(a[1], 3, {b, 8, 0}); if (!r) k_com(r32(b + 4), 2, {}); return r; }),
        MOK(DisconnectObject, 1)});
    w32(a[1], k_obj(vt, 0, a[0])); return 0;
}

#define NI(n, c) {#n, c, 0x80004001}
KSTUBS(ole, "ole32.dll",
    {"CoFreeUnusedLibraries", 0, 0}, {"CoFreeAllLibraries", 0, 0}, {"CoFreeLibrary", 1, 0}, {"CoDisconnectObject", 2, 0},
    {"CoLockObjectExternal", 3, 0}, {"CoIsOle1Class", 1, 0}, {"CoTreatAsClass", 2, 0}, {"CoGetCurrentProcess", 0, 0x42},
    {"CoBuildVersion", 0, 0x1702b0}, {"OleBuildVersion", 0, 0x1702b0}, {"IsValidInterface", 1, 1}, {"CoInitializeSecurity", 9, 0},
    {"CoSetProxyBlanket", 8, 0}, {"CoAddRefServerProcess", 0, 1}, {"CoReleaseServerProcess", 0, 1},
    {"OleFlushClipboard", 0, 0}, {"OleIsCurrentClipboard", 1, 1}, {"OleIsRunning", 1, 1}, {"OleLockRunning", 3, 0}, {"OleRun", 1, 0},
    {"OleSetContainedObject", 2, 0}, {"OleSetMenuDescriptor", 5, 0}, {"OleGetIconOfClass", 3, 0}, {"RegisterDragDrop", 2, 0},
    {"RevokeDragDrop", 1, 0}, {"DoDragDrop", 4, 0x40101}, {"SetConvertStg", 2, 0}, {"OleTranslateAccelerator", 3, 1}, {"IsAccelerator", 4, 0},
    {"OleCreateMenuDescriptor", 2, 0}, {"OleDestroyMenuDescriptor", 1, 0}, {"OleQueryCreateFromData", 1, 1}, {"OleQueryLinkFromData", 1, 1},
    {"GetClassFile", 2, 0x800401ea}, {"StgCreateDocfile", 4, 0x80030005}, {"StgOpenStorage", 6, 0x80030005},
    {"StgCreateDocfileOnILockBytes", 4, 0x80030005}, {"StgOpenStorageOnILockBytes", 6, 0x80030005},
    NI(CreateAntiMoniker, 1), NI(CreateDataAdviseHolder, 1),
    NI(CreateOleAdviseHolder, 1),
    NI(OleConvertIStorageToOLESTREAM, 2), NI(OleConvertIStorageToOLESTREAMEx, 7), NI(OleConvertOLESTREAMToIStorage, 3), NI(OleCreate, 7),
    NI(OleCreateDefaultHandler, 4), NI(OleCreateFromData, 7), NI(OleCreateFromFile, 8), NI(OleCreateLinkFromData, 7), NI(OleCreateLinkToFile, 7),
    NI(OleCreateStaticFromData, 7), NI(OleDraw, 4), NI(OleGetClipboard, 1), NI(OleLoad, 4), NI(OleRegEnumVerbs, 2), NI(OleSave, 3),
    NI(OleSetClipboard, 1), NI(ReadFmtUserTypeStg, 3), NI(WriteFmtUserTypeStg, 3), NI(CreateDataCache, 4),
    NI(CoMarshalInterface, 6), NI(CoUnmarshalInterface, 3), NI(CoGetMarshalSizeMax, 6));
