#include "k32.h"
#include <sys/time.h>

std::unordered_map<std::string, ApiFn>& k_table() { static std::unordered_map<std::string, ApiFn> t; return t; }
void k_def(const char* dll, const char* name, int n, ApiFn fn) {
    api_def(dll, name, n, fn);
    k_table()[name] = fn;
}

static std::unordered_map<u32, KStub>& stubtab() { static std::unordered_map<u32, KStub> t; return t; }
KStubs::KStubs(const char* dll, std::initializer_list<KStub> l) {
    for (auto& s : l) {
        api_def(dll, s.name, s.n, [](const Args& a) -> u32 {
            auto& s = stubtab()[a.c->eip];
            static std::set<u32> seen;
            if (seen.insert(a.c->eip).second) TRACE("k32 stub %s -> %x", s.name, s.ret);
            if (s.err) set_last_error(s.err);
            return s.ret;
        });
        stubtab()[api_find(dll, s.name)] = s;
    }
}

u32 k_callv(ApiFn fn, const std::vector<u32>& args) {
    // Scratch args live below the guest stack pointer so nested calls and fibers don't collide.
    Cpu* c = &cur->cpu; u32 sp = c->r[ESP];
    u32 at = (sp - 64 - 4 * (u32)args.size() - 32) & ~15u;
    w32(at, 0);
    for (size_t i = 0; i < args.size(); i++) w32(at + 4 + 4 * i, args[i]);
    for (int i = 0; i < 4; i++) w32(at + 4 + 4 * (args.size() + i), 0);
    c->r[ESP] = at;
    Args a{c, at + 4};
    u32 r = fn(a);
    c->r[ESP] = sp;
    return r;
}
u32 k_call(ApiFn fn, std::initializer_list<u32> args) { return k_callv(fn, std::vector<u32>(args)); }
u32 k_call(const char* name, std::initializer_list<u32> args) {
    auto it = k_table().find(name);
    if (it == k_table().end()) fatal("k_call: %s", name);
    return k_call(it->second, args);
}
u32 k_guest(u32 fn, const std::vector<u32>& v) {
    switch (v.size()) {
    case 0: return guest_call(fn, {});
    case 1: return guest_call(fn, {v[0]});
    case 2: return guest_call(fn, {v[0], v[1]});
    case 3: return guest_call(fn, {v[0], v[1], v[2]});
    case 4: return guest_call(fn, {v[0], v[1], v[2], v[3]});
    case 5: return guest_call(fn, {v[0], v[1], v[2], v[3], v[4]});
    case 6: return guest_call(fn, {v[0], v[1], v[2], v[3], v[4], v[5]});
    case 7: return guest_call(fn, {v[0], v[1], v[2], v[3], v[4], v[5], v[6]});
    case 8: return guest_call(fn, {v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]});
    case 9: return guest_call(fn, {v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8]});
    case 10: return guest_call(fn, {v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9]});
    }
    fatal("k_guest: too many args");
}

// ---- cp1252 ----
static const u16 cp1252[32] = {
    0x20AC, 0x81, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0x8D, 0x17D, 0x8F,
    0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0x9D, 0x17E, 0x178};
u16 cp_to_w(u8 c) { return c >= 0x80 && c < 0xa0 ? cp1252[c - 0x80] : c; }
u8 w_to_cp(u16 c) {
    if (c < 0x80 || (c >= 0xa0 && c < 0x100)) return c;
    for (int i = 0; i < 32; i++) if (cp1252[i] == c) return 0x80 + i;
    return '?';
}
u16 w_upper(u16 c) {
    if (c < 0x80) return c >= 'a' && c <= 'z' ? c - 32 : c;
    if (c >= 0xe0 && c <= 0xfe && c != 0xf7) return c - 32;
    if (c == 0xff) return 0x178;
    if (c >= 0x100 && c < 0x180) {
        bool odd = (c >= 0x139 && c < 0x149) || c >= 0x179;
        if (c == 0x131) return 'I';
        if (c == 0x17f) return 'S';
        if (c == 0x138 || c == 0x149) return c;
        return odd ? ((c & 1) ? c : c - 1) : ((c & 1) ? c - 1 : c);
    }
    if (c >= 0x3b1 && c <= 0x3c9) return c == 0x3c2 ? 0x3a3 : c - 32;
    if (c >= 0x430 && c <= 0x44f) return c - 32;
    if (c >= 0x450 && c <= 0x45f) return c - 80;
    return c;
}
u16 w_lower(u16 c) {
    if (c < 0x80) return c >= 'A' && c <= 'Z' ? c + 32 : c;
    if (c >= 0xc0 && c <= 0xde && c != 0xd7) return c + 32;
    if (c == 0x178) return 0xff;
    if (c >= 0x100 && c < 0x180) {
        bool odd = (c >= 0x139 && c < 0x149) || c >= 0x179;
        if (c == 0x130) return 'i';
        if (c == 0x138 || c == 0x149 || c == 0x17f) return c;
        return odd ? ((c & 1) ? c + 1 : c) : ((c & 1) ? c : c + 1);
    }
    if (c >= 0x391 && c <= 0x3a9 && c != 0x3a2) return c + 32;
    if (c >= 0x410 && c <= 0x42f) return c + 32;
    if (c >= 0x400 && c <= 0x40f) return c + 80;
    return c;
}
wstr widen(const std::string& s) { wstr w(s.size(), 0); for (size_t i = 0; i < s.size(); i++) w[i] = cp_to_w(s[i]); return w; }
std::string narrow(const wstr& s) { std::string o(s.size(), 0); for (size_t i = 0; i < s.size(); i++) o[i] = w_to_cp(s[i]); return o; }
u32 wlen(u32 p) { u32 n = 0; if (p) while (r16(p + 2 * n)) n++; return n; }
wstr wget(u32 p, int n) {
    wstr w; if (!p) return w;
    u32 l = n < 0 ? wlen(p) : n; w.resize(l);
    if (l) memcpy(w.data(), gptr(p), 2 * l);
    return w;
}
std::string aget(u32 p, int n) { if (!p) return ""; return n < 0 ? std::string(gstr(p)) : std::string(gstr(p), n); }
u32 wput(u32 d, const wstr& s, u32 cap) {
    if (!d || !cap) return 0;
    u32 n = std::min<u32>(s.size(), cap - 1);
    memcpy(gptr(d), s.data(), 2 * n); w16(d + 2 * n, 0); return n;
}
u32 wdup(const wstr& s) { u32 p = galloc(2 * s.size() + 2); memcpy(gptr(p), s.data(), 2 * s.size()); return p; }
u32 retstr(const std::string& s, u32 buf, u32 cap) {
    if (s.size() + 1 > cap || !buf) return s.size() + 1;
    gstrcpy(buf, s, cap); return s.size();
}
u32 retwstr(const std::string& s, u32 buf, u32 cap) {
    if (s.size() + 1 > cap || !buf) return s.size() + 1;
    return atow(buf, s, cap);
}
std::string upper(std::string s) { for (auto& c : s) c = toupper((u8)c); return s; }
std::string trim(const std::string& x) {
    size_t i = 0, j = x.size();
    while (i < j && isspace((u8)x[i])) i++;
    while (j > i && isspace((u8)x[j - 1])) j--;
    return x.substr(i, j - i);
}

bool guid_parse(const std::string& in, u32 out) {
    std::string s = trim(in);
    if (!s.empty() && s[0] == '{') s = s.substr(1);
    unsigned a, b, c, d[8];
    if (sscanf(s.c_str(), "%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x", &a, &b, &c, &d[0], &d[1], &d[2], &d[3], &d[4], &d[5], &d[6], &d[7]) != 11) return false;
    w32(out, a); w16(out + 4, b); w16(out + 6, c);
    for (int i = 0; i < 8; i++) w8(out + 8 + i, d[i]);
    return true;
}
std::string guid_braced(u32 p) { return "{" + upper(guid_str(p)) + "}"; }
void guid_random(u32 p) {
    arc4random_buf(gptr(p), 16);
    w8(p + 7, (r8(p + 7) & 0x0f) | 0x40); w8(p + 8, (r8(p + 8) & 0x3f) | 0x80);
}
u64 ft_now() { timeval tv; gettimeofday(&tv, nullptr); return ft_from_unix(tv.tv_sec) + tv.tv_usec * 10ull; }

u32 k_vtable(const char* iface, const std::vector<ComMethod>& m) {
    u32 v = galloc(4 * m.size() + 64), i = 0;
    for (auto& e : m) {
        std::string n = std::string(iface) + "::" + e.name;
        w32(v + 4 * i++, api_thunk(n.c_str(), e.nargs + 1, e.fn ? e.fn : [](const Args&) -> u32 { return E_NOTIMPL_; }));
    }
    return v;
}
u32 k_obj(u32 vtbl, u32 id, u32 extra) { u32 o = com_new(vtbl, id); w32(o + 8, 1); w32(o + 12, extra); return o; }
u32 k_guid(const char* s) {
    static std::map<std::string, u32> g;
    u32& p = g[s]; if (!p) { p = galloc(16); guid_parse(s, p); }
    return p;
}
