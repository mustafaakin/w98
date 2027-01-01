// oleaut32.dll: BSTR, VARIANT, SAFEARRAY.
#include "k32.h"
#include <cmath>
#define A(n, c) KAPI("oleaut32.dll", n, c)

enum : u32 { MISMATCH = 0x80020005, EOVER = 0x8002000a, BADINDEX = 0x8002000b, BADVT = 0x80020008, LOCKED = 0x8002000d };

// ---- BSTR ----
static u32 bstr(const void* d, u32 n) {
    u32 p = galloc(n + 8); if (!p) return 0;
    w32(p, n); if (d && n) memcpy(gptr(p + 4), d, n); return p + 4;
}
static u32 bstr(const std::string& s) { wstr w = widen(s); return bstr(w.data(), w.size() * 2); }
static u32 blen(u32 b) { return b ? r32(b - 4) : 0; }
static void bfree(u32 b) { if (b) gfree(b - 4); }
static u32 bdup(u32 b) { return b ? bstr(gptr(b), blen(b)) : 0; }
static std::string bget(u32 b) { return b ? narrow(wget(b, blen(b) / 2)) : ""; }
A(SysAllocString, 1) { return a[0] ? bstr(gptr(a[0]), 2 * wlen(a[0])) : 0; }
A(SysAllocStringLen, 2) { return bstr(a[0] ? gptr(a[0]) : nullptr, 2 * a[1]); }
A(SysAllocStringByteLen, 2) { return bstr(a[0] ? gptr(a[0]) : nullptr, a[1]); }
A(SysFreeString, 1) { bfree(a[0]); return 0; }
A(SysStringLen, 1) { return blen(a[0]) / 2; }
A(SysStringByteLen, 1) { return blen(a[0]); }
A(SysReAllocString, 2) { u32 n = a[1] ? bstr(gptr(a[1]), 2 * wlen(a[1])) : 0; bfree(r32(a[0])); w32(a[0], n); return 1; }
A(SysReAllocStringLen, 3) { u32 n = bstr(a[1] ? gptr(a[1]) : nullptr, 2 * a[2]); bfree(r32(a[0])); w32(a[0], n); return n != 0; }
A(VarBstrCat, 3) { std::string d((char*)gptr(a[0] ? a[0] : 0x10000), blen(a[0])); if (a[1]) d.append((char*)gptr(a[1]), blen(a[1])); w32(a[2], bstr(d.data(), d.size())); return 0; }

// ---- VARIANT ----
static u32 vsize(u32 vt) {
    switch (vt) {
    case 16: case 17: return 1; case 2: case 11: case 18: return 2;
    case 5: case 6: case 7: case 20: case 21: return 8; case 12: case 14: return 16;
    case 3: case 4: case 8: case 9: case 10: case 13: case 19: case 22: case 23: return 4;
    }
    return 0;
}
static u32 sa_destroy(u32 sa);
static u32 sa_copy(u32 sa);
static u32 vclear(u32 v) {
    u32 vt = r16(v), p = r32(v + 8);
    if (!(vt & 0x4000)) {
        if (vt & 0x2000) { if (p) sa_destroy(p); }
        else if (vt == 8) bfree(p);
        else if ((vt == 9 || vt == 13) && p) k_com(p, 2, {});
    }
    memset(gptr(v), 0, 16); return 0;
}
static u32 vcopy(u32 d, u32 s) {
    if (d == s) return 0;
    vclear(d); memcpy(gptr(d), gptr(s), 16);
    u32 vt = r16(d), p = r32(d + 8);
    if (!(vt & 0x4000) && p) {
        if (vt & 0x2000) w32(d + 8, sa_copy(p));
        else if (vt == 8) w32(d + 8, bdup(p));
        else if (vt == 9 || vt == 13) k_com(p, 1, {});
    }
    return 0;
}
static u32 vcopyind(u32 d, u32 s) {
    u32 vt = r16(s);
    if (!(vt & 0x4000)) return vcopy(d, s);
    u32 p = r32(s + 8), t = vt & ~0x4000;
    if (t == 12) return vcopyind(d, p);
    GBuf tmp(16); w16(tmp, t);
    memcpy(gptr(tmp + 8), gptr(p), t & 0x2000 ? 4 : std::min<u32>(vsize(t), 8));
    return vcopy(d, tmp);
}

// dates: days since 1899-12-30
static const u64 FT1899 = 94353120000000000ull;
static void date_to_st(double d, u32 st) {
    double ip = trunc(d), fr = fabs(d - ip);
    GBuf f(8); wr<u64>(f, FT1899 + (s64)llround((ip + fr) * 86400.0) * 10000000ll); k_call("FileTimeToSystemTime", {f, st});
}
static bool st_to_date(u32 st, double& d) {
    GBuf f(8); if (!k_call("SystemTimeToFileTime", {st, f})) return false;
    s64 t = (s64)(rd<u64>(f) - FT1899) / 10000000; s64 days = t >= 0 ? t / 86400 : -((-t + 86399) / 86400);
    double fr = (t - days * 86400) / 86400.0; d = days < 0 ? days - fr : days + fr; return true;
}
static std::string date_str(double d) {
    GBuf st(16), b(64); date_to_st(d, st);
    k_call("GetDateFormatA", {0x409, 0, st, 0, b, 64}); std::string s = gstr(b);
    if (d != trunc(d)) { k_call("GetTimeFormatA", {0x409, 0, st, 0, b, 64}); s = (trunc(d) ? s + " " : "") + gstr(b); }
    return s;
}
static bool str_date(const std::string& s, double& d) {
    int mo = 12, da = 30, y = 1899, h = 0, mi = 0, se = 0; bool any = false;
    const char* c = s.c_str();
    if (sscanf(c, "%d/%d/%d", &mo, &da, &y) == 3 || sscanf(c, "%d-%d-%d", &mo, &da, &y) == 3) { any = true; if (mo > 31) std::swap(mo, y); if (y < 100) y += y < 30 ? 2000 : 1900; }
    else { mo = 12; da = 30; y = 1899; }
    if (const char* t = strchr(c, ':')) {
        while (t > c && isdigit((u8)t[-1])) t--;
        if (sscanf(t, "%d:%d:%d", &h, &mi, &se) >= 2) { any = true; std::string u = upper(t); if (u.find("PM") != u.npos && h < 12) h += 12; if (u.find("AM") != u.npos && h == 12) h = 0; }
    }
    if (!any) return false;
    GBuf st(16); u16 v[8] = {(u16)y, (u16)mo, 0, (u16)da, (u16)h, (u16)mi, (u16)se, 0}; memcpy(gptr(st), v, 16);
    return st_to_date(st, d);
}
A(SystemTimeToVariantTime, 2) { double d; if (!st_to_date(a[0], d)) return 0; wr<double>(a[1], d); return 1; }
A(VariantTimeToSystemTime, 3) { date_to_st(rd<double>(a.sp), a[2]); return 1; }

// Generic value used for conversions.
struct Val { u32 vt; double d = 0; std::string s; };
static bool parse_num(std::string s, double& d) {
    s = trim(s); std::string c; for (char ch : s) if (ch != ',' && ch != '$') c += ch;
    if (c.empty()) return false;
    std::string u = upper(c);
    if (u == "TRUE" || u == "#TRUE#") { d = -1; return true; }
    if (u == "FALSE" || u == "#FALSE#") { d = 0; return true; }
    if (u.starts_with("&H")) { d = (s32)strtoul(c.c_str() + 2, nullptr, 16); return true; }
    char* e; d = strtod(c.c_str(), &e); return !*e;
}
static bool vget(u32 vt, u32 p, Val& v) {
    v.vt = vt;
    switch (vt) {
    case 0: v.d = 0; return true;
    case 2: v.d = (s16)r16(p); return true; case 11: v.d = r16(p) ? -1 : 0; return true; case 18: v.d = r16(p); return true;
    case 3: case 22: v.d = (s32)r32(p); return true; case 10: case 19: case 23: v.d = r32(p); return true;
    case 4: v.d = rf(p); return true; case 5: case 7: v.d = rd<double>(p); return true;
    case 6: v.d = rd<s64>(p) / 10000.0; return true; case 20: v.d = rd<s64>(p); return true; case 21: v.d = rd<u64>(p); return true;
    case 16: v.d = (s8)r8(p); return true; case 17: v.d = r8(p); return true;
    case 8: v.s = bget(r32(p)); return true;
    }
    return false;
}
static std::string vstr(const Val& v, u32 fl) {
    char b[64];
    switch (v.vt) {
    case 8: return v.s; case 0: return "";
    case 11: return fl & 2 ? (v.d ? "True" : "False") : (v.d ? "-1" : "0");
    case 7: return date_str(v.d);
    case 4: snprintf(b, sizeof b, "%.7G", v.d); return b;
    case 5: case 6: snprintf(b, sizeof b, "%.15G", v.d); return b;
    }
    snprintf(b, sizeof b, "%.0f", v.d); return b;
}
static u32 vput(const Val& v, u32 vt, u32 p, u32 fl = 0) {
    if (vt == 8) { w32(p, bstr(vstr(v, fl))); return 0; }
    if (vt == 0) return 0;
    double d = v.d;
    if (v.vt == 8) {
        if (vt == 7) { if (!str_date(v.s, d) && !parse_num(v.s, d)) return MISMATCH; }
        else if (!parse_num(v.s, d)) { if (vt == 11 || !str_date(v.s, d)) return MISMATCH; }
    }
    auto in = [&](double lo, double hi) { d = nearbyint(d); return d >= lo && d <= hi; };
    switch (vt) {
    case 2: if (!in(-32768, 32767)) return EOVER; w16(p, (s16)d); return 0;
    case 18: if (!in(0, 65535)) return EOVER; w16(p, d); return 0;
    case 3: case 22: if (!in(-2147483648.0, 2147483647.0)) return EOVER; w32(p, (s32)d); return 0;
    case 10: case 19: case 23: if (!in(0, 4294967295.0)) return EOVER; w32(p, d); return 0;
    case 16: if (!in(-128, 127)) return EOVER; w8(p, (s8)d); return 0;
    case 17: if (!in(0, 255)) return EOVER; w8(p, d); return 0;
    case 11: w16(p, d != 0 ? 0xffff : 0); return 0;
    case 4: wr<float>(p, d); return 0;
    case 5: case 7: wr<double>(p, d); return 0;
    case 6: wr<s64>(p, llround(d * 10000)); return 0;
    case 20: case 21: wr<s64>(p, llround(d)); return 0;
    }
    return MISMATCH;
}
static u32 vchange(u32 d, u32 s, u32 fl, u32 vt) {
    GBuf src(16); vcopyind(src, s);
    u32 from = r16(src), r = 0;
    if (from == vt) { vcopy(d, src); }
    else if (vt == 0) vclear(d);
    else if ((from == 9 || from == 13) && (vt == 9 || vt == 13)) { vcopy(d, src); w16(d, vt); }
    else if (vt == 1) { if (from == 1) vcopy(d, src); else r = MISMATCH; }
    else {
        Val v; GBuf out(16);
        if (!vget(from, src + 8, v)) r = MISMATCH;
        else if (!(r = vput(v, vt, out + 8, fl))) { w16(out, vt); vclear(d); memcpy(gptr(d), gptr(out), 16); }
    }
    vclear(src); return r;
}
A(VariantInit, 1) { memset(gptr(a[0]), 0, 16); return 0; }
A(VariantClear, 1) { return vclear(a[0]); }
A(VariantCopy, 2) { return vcopy(a[0], a[1]); }
A(VariantCopyInd, 2) { return vcopyind(a[0], a[1]); }
A(VariantChangeType, 4) { return vchange(a[0], a[1], a[2], a[3] & 0xffff); }
A(VariantChangeTypeEx, 5) { return vchange(a[0], a[1], a[3], a[4] & 0xffff); }

// VarXFromY family
template <int F, int T> static u32 conv(const Args& a) {
    Val v; int n = vsize(F) == 8 ? 2 : 1;
    if (F == 8) { v.vt = 8; v.s = wtoa(a[0]); return vput(v, T, a[3], a[2]); }
    vget(F, a.sp, v);
    if (T == 8) return vput(v, T, a[n + 2], a[n + 1]);
    return vput(v, T, a[n]);
}
static std::deque<std::string> cnames;
template <int F, int T> static void cdef(const char* t, const char* f) {
    if (F == T) return;
    cnames.push_back(std::string("Var") + t + "From" + f);
    int n = vsize(F) == 8 ? 2 : 1;
    api_def("oleaut32.dll", cnames.back().c_str(), F == 8 ? 4 : T == 8 ? n + 3 : n + 1, conv<F, T>);
}
template <int T> static void cto(const char* t) {
    cdef<17, T>(t, "UI1"); cdef<2, T>(t, "I2"); cdef<3, T>(t, "I4"); cdef<4, T>(t, "R4"); cdef<5, T>(t, "R8");
    cdef<6, T>(t, "Cy"); cdef<7, T>(t, "Date"); cdef<8, T>(t, "Str"); cdef<11, T>(t, "Bool");
}
static struct ConvReg { ConvReg() { cto<17>("UI1"); cto<2>("I2"); cto<3>("I4"); cto<4>("R4"); cto<5>("R8"); cto<6>("Cy"); cto<7>("Date"); cto<8>("Bstr"); cto<11>("Bool"); } } convreg;

// ---- SAFEARRAY: [16 hidden][cDims:2 fFeatures:2 cbElements cLocks pvData rgsabound[]] ----
static u32 sa_desc(u32 dims) { u32 p = galloc(16 + 16 + 8 * dims) + 16; w16(p, dims); return p; }
static u32 sa_count(u32 sa) { u32 n = 1; for (u32 i = 0; i < r16(sa); i++) n *= r32(sa + 16 + 8 * i); return n; }
static u32 sa_vt(u32 sa) {
    u32 f = r16(sa + 2);
    if (f & 0x100) return 8; if (f & 0x200) return 13; if (f & 0x400) return 9; if (f & 0x800) return 12;
    return f & 0x80 ? r32(sa - 4) : 0;
}
static void sa_setup(u32 sa, u32 vt) {
    w32(sa + 4, vsize(vt)); w32(sa - 4, vt);
    w16(sa + 2, vt == 8 ? 0x180 : vt == 13 ? 0x200 : vt == 9 ? 0x400 : vt == 12 ? 0x880 : 0x80);
}
static u32 sa_alloc(u32 sa) { u32 n = sa_count(sa) * r32(sa + 4); u32 p = galloc(n ? n : 4); w32(sa + 12, p); return p ? 0 : E_OUTOFMEMORY_; }
static u32 sa_create(u32 vt, u32 dims, u32 b) {
    if (!vsize(vt) || !dims) return 0;
    u32 sa = sa_desc(dims); sa_setup(sa, vt);
    for (u32 i = 0; i < dims; i++) memcpy(gptr(sa + 16 + 8 * (dims - 1 - i)), gptr(b + 8 * i), 8);
    sa_alloc(sa); return sa;
}
static void el_clear(u32 vt, u32 p) {
    if (vt == 8) { bfree(r32(p)); w32(p, 0); }
    else if ((vt == 9 || vt == 13) && r32(p)) { k_com(r32(p), 2, {}); w32(p, 0); }
    else if (vt == 12) vclear(p);
}
static void el_copy(u32 vt, u32 d, u32 s, u32 n) {
    if (vt == 8) w32(d, bdup(r32(s)));
    else if (vt == 9 || vt == 13) { w32(d, r32(s)); if (r32(d)) k_com(r32(d), 1, {}); }
    else if (vt == 12) vcopy(d, s);
    else memcpy(gptr(d), gptr(s), n);
}
static u32 sa_freedata(u32 sa) {
    u32 d = r32(sa + 12), vt = sa_vt(sa), n = sa_count(sa), z = r32(sa + 4);
    if (d) { if (vt == 8 || vt == 9 || vt == 12 || vt == 13) for (u32 i = 0; i < n; i++) el_clear(vt, d + i * z); gfree(d); w32(sa + 12, 0); }
    return 0;
}
static u32 sa_destroy(u32 sa) { if (!sa) return 0; if (r32(sa + 8)) return LOCKED; sa_freedata(sa); gfree(sa - 16); return 0; }
static u32 sa_copy(u32 sa) {
    u32 dims = r16(sa), c = sa_desc(dims); memcpy(gptr(c - 16), gptr(sa - 16), 32 + 8 * dims); w32(c + 8, 0); sa_alloc(c);
    u32 vt = sa_vt(sa), n = sa_count(sa), z = r32(sa + 4);
    for (u32 i = 0; i < n; i++) el_copy(vt, r32(c + 12) + i * z, r32(sa + 12) + i * z, z);
    return c;
}
static u32 sa_ptr(u32 sa, u32 idx, u32& out) {
    u32 dims = r16(sa), off = 0, mul = 1;
    for (u32 i = 0; i < dims; i++) {
        u32 b = sa + 16 + 8 * (dims - 1 - i); s32 k = (s32)r32(idx + 4 * i) - (s32)r32(b + 4);
        if (k < 0 || (u32)k >= r32(b)) return BADINDEX;
        off += k * mul; mul *= r32(b);
    }
    out = r32(sa + 12) + off * r32(sa + 4); return 0;
}
#define SA if (!a[0]) return E_INVALIDARG_;
A(SafeArrayCreate, 3) { return sa_create(a[0] & 0xffff, a[1], a[2]); }
A(SafeArrayCreateVector, 3) { GBuf b(8); w32(b, a[2]); w32(b + 4, a[1]); return sa_create(a[0] & 0xffff, 1, b); }
A(SafeArrayDestroy, 1) { return sa_destroy(a[0]); }
A(SafeArrayGetDim, 1) { return a[0] ? r16(a[0]) : 0; }
A(SafeArrayGetElemsize, 1) { return a[0] ? r32(a[0] + 4) : 0; }
A(SafeArrayGetUBound, 3) { SA u32 d = r16(a[0]); if (!a[1] || a[1] > d) return BADINDEX; u32 b = a[0] + 16 + 8 * (d - a[1]); w32(a[2], r32(b + 4) + r32(b) - 1); return 0; }
A(SafeArrayGetLBound, 3) { SA u32 d = r16(a[0]); if (!a[1] || a[1] > d) return BADINDEX; w32(a[2], r32(a[0] + 20 + 8 * (d - a[1]))); return 0; }
A(SafeArrayLock, 1) { SA w32(a[0] + 8, r32(a[0] + 8) + 1); return 0; }
A(SafeArrayUnlock, 1) { SA if (r32(a[0] + 8)) w32(a[0] + 8, r32(a[0] + 8) - 1); return 0; }
A(SafeArrayAccessData, 2) { SA w32(a[0] + 8, r32(a[0] + 8) + 1); w32(a[1], r32(a[0] + 12)); return 0; }
A(SafeArrayUnaccessData, 1) { SA if (r32(a[0] + 8)) w32(a[0] + 8, r32(a[0] + 8) - 1); return 0; }
A(SafeArrayPtrOfIndex, 3) { SA u32 p; if (u32 r = sa_ptr(a[0], a[1], p)) return r; w32(a[2], p); return 0; }
A(SafeArrayGetElement, 3) {
    SA u32 p; if (u32 r = sa_ptr(a[0], a[1], p)) return r;
    u32 vt = sa_vt(a[0]); if (vt == 12) memset(gptr(a[2]), 0, 16);
    el_copy(vt, a[2], p, r32(a[0] + 4)); return 0;
}
A(SafeArrayPutElement, 3) {
    SA u32 p; if (u32 r = sa_ptr(a[0], a[1], p)) return r;
    u32 vt = sa_vt(a[0]); GBuf t(16);
    if (vt == 8 || vt == 9 || vt == 13) { w32(t + 8, a[2]); el_copy(vt, t, t + 8, 4); el_clear(vt, p); w32(p, r32(t)); }
    else el_copy(vt, p, a[2], r32(a[0] + 4));
    return 0;
}
A(SafeArrayCopy, 2) { w32(a[1], a[0] ? sa_copy(a[0]) : 0); return 0; }
A(SafeArrayAllocDescriptor, 2) { w32(a[1], sa_desc(a[0])); return 0; }
A(SafeArrayAllocDescriptorEx, 3) { u32 s = sa_desc(a[1]); sa_setup(s, a[0] & 0xffff); w32(a[2], s); return 0; }
A(SafeArrayAllocData, 1) { SA return sa_alloc(a[0]); }
A(SafeArrayDestroyData, 1) { SA return sa_freedata(a[0]); }
A(SafeArrayDestroyDescriptor, 1) { if (a[0]) gfree(a[0] - 16); return 0; }
A(SafeArrayGetVartype, 2) { SA w16(a[1], sa_vt(a[0])); return 0; }
A(SafeArrayRedim, 2) {
    SA u32 sa = a[0], old = sa_count(sa), z = r32(sa + 4), vt = sa_vt(sa);
    u32 nc = r32(a[1]); u32 per = 0;
    w32(sa + 16, 1); per = sa_count(sa);
    u32 n = per * nc;
    for (u32 i = n; i < old; i++) el_clear(vt, r32(sa + 12) + i * z);
    w32(sa + 12, grealloc(r32(sa + 12), n * z ? n * z : 4));
    memcpy(gptr(sa + 16), gptr(a[1]), 8); return 0;
}

// ---- error info ----
struct EInfo { u8 guid[16] = {}; std::string s[3]; u32 ctx = 0; u32 ci, ei; };
static std::vector<EInfo*> einfos; static u32 cur_err;
static EInfo& EI(const Args& a) { return *einfos[com_id(a[0])]; }
static u32 ei_qi(const Args& a) { auto& e = EI(a); u32 id = r32(a[1]); u32 o = id == 0x22f03340 ? e.ci : (id == 0x1cf2b120 || !id) ? e.ei : 0; w32(a[2], o); return o ? 0 : E_NOINTERFACE_; }
A(CreateErrorInfo, 1) {
    static u32 vc, ve;
    if (!vc) {
        vc = k_vtable("ICreateErrorInfo", {ComMethod{"QueryInterface", 2, ei_qi}, ComMethod{"AddRef", 0, k_addref}, ComMethod{"Release", 0, k_release},
            M(SetGUID, 1, { memcpy(EI(a).guid, gptr(a[1]), 16); return 0; }), M(SetSource, 1, { EI(a).s[0] = wtoa(a[1]); return 0; }),
            M(SetDescription, 1, { EI(a).s[1] = wtoa(a[1]); return 0; }), M(SetHelpFile, 1, { EI(a).s[2] = wtoa(a[1]); return 0; }),
            M(SetHelpContext, 1, { EI(a).ctx = a[1]; return 0; })});
        ve = k_vtable("IErrorInfo", {ComMethod{"QueryInterface", 2, ei_qi}, ComMethod{"AddRef", 0, k_addref}, ComMethod{"Release", 0, k_release},
            M(GetGUID, 1, { memcpy(gptr(a[1]), EI(a).guid, 16); return 0; }), M(GetSource, 1, { w32(a[1], bstr(EI(a).s[0])); return 0; }),
            M(GetDescription, 1, { w32(a[1], bstr(EI(a).s[1])); return 0; }), M(GetHelpFile, 1, { w32(a[1], bstr(EI(a).s[2])); return 0; }),
            M(GetHelpContext, 1, { w32(a[1], EI(a).ctx); return 0; })});
    }
    auto* e = new EInfo; u32 id = einfos.size(); einfos.push_back(e);
    e->ci = k_obj(vc, id); e->ei = k_obj(ve, id); w32(a[0], e->ci); return 0;
}
A(SetErrorInfo, 2) { u32 o = cur_err; cur_err = a[1]; if (cur_err) k_com(cur_err, 1, {}); if (o) k_com(o, 2, {}); return 0; }
A(GetErrorInfo, 2) { w32(a[1], cur_err); cur_err = 0; return r32(a[1]) ? 0 : 1; }
A(OleTranslateColor, 3) {
    u32 c = a[0];
    if (c >> 24 == 0x80) { u32 f = api_find("user32.dll", "GetSysColor"); c = f ? guest_call(f, {c & 0xff}) : 0xc0c0c0; }
    if (a[2]) w32(a[2], c & 0xffffff); return 0;
}
A(OaBuildVersion, 0) { return 0x320000 | 4275; }
KSTUBS(oa, "oleaut32.dll", {"LoadRegTypeLib", 5, 0x8002801c}, {"LoadTypeLib", 2, 0x80029c4a}, {"LoadTypeLibEx", 3, 0x80029c4a}, {"RegisterTypeLib", 3, 0},
    {"OleCreatePropertyFrame", 11, 0x80004001}, {"VARIANT_UserFree", 2, 0}, {"VARIANT_UserMarshal", 3, 0}, {"VARIANT_UserSize", 3, 0},
    {"VARIANT_UserUnmarshal", 3, 0}, {"DispGetParam", 5, 0x80020004});
