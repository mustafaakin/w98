// advapi32: registry and a few security stubs.
#include "k32.h"
#include <fstream>
#include <sstream>
#include "pack/pack.h"
#include "pack/deps.h"
#define R(n, c) KAPI("advapi32.dll", n, c)

struct RVal { std::string name; u32 type; std::string data; };
struct RKey { std::string name; std::map<std::string, RVal> vals; };
static std::map<std::string, RKey> reg;
static std::map<u32, std::string> rkeys;
static u32 rnext = 0x100;
static bool regloaded;
static std::vector<std::string> journal;  // changes on top of data/registry.tsv

static std::string canon(std::string k) {
    std::string o; for (char c : k) { if (c == '\\' && (o.empty() || o.back() == '\\')) continue; o += c; }
    while (!o.empty() && o.back() == '\\') o.pop_back();
    std::string h = lower(o.substr(0, o.find('\\')));
    static const std::map<std::string, std::string> al = {{"hkcr", "HKLM\\Software\\CLASSES"}, {"hkey_classes_root", "HKLM\\Software\\CLASSES"},
        {"hkey_local_machine", "HKLM"}, {"hkey_current_user", "HKCU"}, {"hkey_users", "HKU"}, {"hkey_current_config", "HKCC"}};
    auto it = al.find(h);
    return it == al.end() ? o : it->second + o.substr(h.size());
}
static void reg_ensure(const std::string& k) {
    for (size_t i = k.find('\\'); ; i = k.find('\\', i + 1)) {
        std::string p = k.substr(0, i); auto& e = reg[lower(p)]; if (e.name.empty()) e.name = p;
        if (i == k.npos) break;
    }
}
static bool is_str(u32 t) { return t == 1 || t == 2 || t == 7; }
static std::string hex(const std::string& d) { static const char* h = "0123456789abcdef"; std::string o; for (u8 c : d) { o += h[c >> 4]; o += h[c & 15]; } return o; }
static int hv(char c) { return c <= '9' ? c - '0' : (c | 32) - 'a' + 10; }
static void del_tree(const std::string& lk) {
    reg.erase(lk);
    for (auto it = reg.lower_bound(lk + "\\"); it != reg.end() && it->first.starts_with(lk + "\\");) it = reg.erase(it);
}
static void reg_load(std::istream& f, bool keep) {
    std::string l;
    while (std::getline(f, l)) {
        std::vector<std::string> c; size_t i = 0;
        for (;;) { size_t j = l.find('\t', i); c.push_back(l.substr(i, j - i)); if (j == l.npos) break; i = j + 1; }
        if (c.size() < 4) continue;
        if (keep) journal.push_back(l);
        std::string k = canon(c[0]); int t = atoi(c[2].c_str());
        if (t == -1) { del_tree(lower(k)); continue; }
        if (t == -2) { auto it = reg.find(lower(k)); if (it != reg.end()) it->second.vals.erase(lower(c[1])); continue; }
        reg_ensure(k); if (!t) continue;
        RVal v{c[1], (u32)t, ""};
        for (size_t n = 0; n + 1 < c[3].size(); n += 2) v.data += char(hv(c[3][n]) << 4 | hv(c[3][n + 1]));
        if ((t == 1 || t == 2) && (v.data.empty() || v.data.back())) v.data += '\0';
        reg[lower(k)].vals[lower(c[1])] = v;
    }
}
static void reg_load(const std::string& path, bool keep) { std::ifstream f(path); reg_load(f, keep); }
static void reg_init() {
    if (regloaded) return; regloaded = true;
    for (auto r : {"HKLM\\Software\\CLASSES", "HKCU", "HKLM", "HKU\\.DEFAULT", "HKCC", "HKDD"}) reg_ensure(r);
    if (g_pack) { std::istringstream f(pack_registry()); reg_load(f, false); } else reg_load(cfg.root + "/registry.tsv", false);
    reg_load(cfg.savedir + "/registry.tsv", true);
}
static void log_change(const std::string& k, const std::string& n, int t, const std::string& d = "") {
    std::string l = k + '\t' + n + '\t' + std::to_string(t) + '\t' + hex(d);
    journal.push_back(l);
    std::ofstream f(cfg.savedir + "/registry.tsv", std::ios::app); f << l << '\n';
}
static RKey* key(const std::string& k) { reg_init(); auto it = reg.find(lower(canon(k))); return it == reg.end() ? nullptr : &it->second; }

bool reg_exists(const std::string& k) { DEPS_REG(key(k) ? "open" : "nokey", canon(k)); return key(k); }
bool reg_get(const std::string& k, const std::string& n, u32& type, std::string& data) {
    auto* r = key(k); if (!r) { DEPS_REG("nokey", canon(k), n); return false; }
    auto v = r->vals.find(lower(n)); if (v == r->vals.end()) { DEPS_REG("noval", r->name, n); return false; }
    DEPS_REG("get", r->name, v->second.name, v->second.type, v->second.data);
    type = v->second.type; data = v->second.data; return true;
}
std::string reg_str(const std::string& k, const std::string& n) { u32 t; std::string d; return reg_get(k, n, t, d) ? std::string(d.c_str()) : ""; }
std::string reg_get_str(const std::string& k, const std::string& n) { return reg_str(k, n); }
static void set_val(RKey& r, const std::string& n, u32 t, std::string d) {
    if ((t == 1 || t == 2) && (d.empty() || d.back())) d += '\0';
    auto it = r.vals.find(lower(n));
    if (g_deps && it != r.vals.end()) deps_reg("over", r.name, it->second.name, it->second.type, it->second.data);
    if (it != r.vals.end() && it->second.type == t && it->second.data == d) return;
    r.vals[lower(n)] = {n, t, d}; log_change(r.name, n, t, d);
}
static void create_key(const std::string& k) { reg_init(); if (!reg.count(lower(k))) { reg_ensure(k); log_change(k, "", 0); } }
void reg_put_str(const std::string& k, const std::string& n, const std::string& v) { std::string c = canon(k); create_key(c); set_val(reg[lower(c)], n, 1, v); }
static std::vector<std::string> rsubs(const std::string& k) {
    std::vector<std::string> r; std::string p = lower(k) + "\\";
    for (auto it = reg.lower_bound(p); it != reg.end() && it->first.starts_with(p); ++it)
        if (it->first.find('\\', p.size()) == std::string::npos) r.push_back(it->second.name.substr(p.size()));
    return r;
}
std::vector<std::string> reg_subkeys(const std::string& k) { reg_init(); DEPS_REG("enum", canon(k)); return rsubs(canon(k)); }
void reg_override(const std::string& k, const std::string& n, const std::string& val, bool dword) {
    reg_init(); std::string c = canon(k); reg_ensure(c);
    RVal v{n, dword ? 4u : 1u, val + '\0'};
    if (dword) { u32 x = strtoul(val.c_str(), nullptr, 0); v.data.assign((char*)&x, 4); }
    reg[lower(c)].vals[lower(n)] = v;
}

static std::string rkey(u32 h) {
    reg_init();
    switch (h) {
    case 0x80000000: return "HKLM\\Software\\CLASSES"; case 0x80000001: return "HKCU"; case 0x80000002: return "HKLM";
    case 0x80000003: return "HKU"; case 0x80000005: return "HKCC"; case 0x80000006: return "HKDD";
    }
    auto it = rkeys.find(h); return it == rkeys.end() ? "" : it->second;
}
static RKey* hkey(u32 h) { std::string k = rkey(h); if (k.empty()) return nullptr; auto it = reg.find(lower(k)); return it == reg.end() ? nullptr : &it->second; }
static std::string rjoin(u32 h, const std::string& s) { std::string k = rkey(h); return k.empty() ? "" : canon(k + "\\" + s); }
static u32 ropen(const std::string& k, u32 out) {
    if (k.empty()) return 6;
    auto it = reg.find(lower(k));
    DEPS_REG(it == reg.end() ? "nokey" : "open", k);
    if (it == reg.end()) { logf("registry: no key %s", k.c_str()); return 2; }
    rkeys[rnext] = it->second.name; w32(out, rnext); rnext += 4; return 0;
}
static u32 rcreate(u32 h, const std::string& s, u32 out, u32 disp) {
    std::string k = rjoin(h, s); if (k.empty()) return 6;
    bool ex = reg.count(lower(k)); if (!ex) DEPS_REG("create", k); create_key(k);
    if (disp) w32(disp, ex ? 2 : 1);
    return ropen(k, out);
}
static std::string to_w(u32 t, const std::string& d) {
    if (!is_str(t)) return d;
    wstr w = widen(d); return std::string((const char*)w.data(), w.size() * 2);
}
static std::string from_w(u32 t, u32 p, u32 n) {
    if (!p) return "";
    if (!is_str(t)) return std::string((char*)gptr(p), n);
    if (n == 0xffffffff) n = 2 * (wlen(p) + 1);
    return narrow(wget(p, n / 2));
}
static std::string from_a(u32 t, u32 p, u32 n) {
    if (!p) return "";
    if (n == 0xffffffff && is_str(t)) n = strlen(gstr(p)) + 1;
    return std::string((char*)gptr(p), n);
}
static u32 out_data(const std::string& d, u32 buf, u32 pcb) {
    if (!pcb) return buf ? 87 : 0;
    u32 cap = r32(pcb); w32(pcb, d.size());
    if (!buf) return 0;
    if (cap < d.size()) return 234;
    memcpy(gptr(buf), d.data(), d.size()); return 0;
}
static u32 query(u32 h, const std::string& n, u32 ptype, u32 buf, u32 pcb, bool w) {
    RKey* k = hkey(h); if (!k) return 6;
    auto it = k->vals.find(lower(n));
    if (g_deps) { if (it == k->vals.end()) deps_reg("noval", k->name, n); else deps_reg("get", k->name, it->second.name, it->second.type, it->second.data); }
    if (it == k->vals.end()) { logf("registry: no value %s\\%s", k->name.c_str(), n.c_str()); return 2; }
    auto& v = it->second; if (ptype) w32(ptype, v.type);
    return out_data(w ? to_w(v.type, v.data) : v.data, buf, pcb);
}
static u32 query1(u32 h, const std::string& sub, u32 buf, u32 pcb, bool w) {
    std::string kn = rjoin(h, sub); if (kn.empty()) return 6;
    RKey* k = key(kn); if (!k) { DEPS_REG("nokey", kn); logf("registry: no key %s", kn.c_str()); return 2; }
    auto it = k->vals.find("");
    if (g_deps) { if (it == k->vals.end()) deps_reg("open", k->name); else deps_reg("get", k->name, "", it->second.type, it->second.data); }
    std::string d = it == k->vals.end() ? std::string(1, '\0') : it->second.data;
    if (d.empty() || d.back()) d += '\0';
    return out_data(w ? to_w(1, d) : d, buf, pcb);
}
static u32 set1(u32 h, const std::string& sub, const std::string& v) {
    std::string kn = rjoin(h, sub); if (kn.empty()) return 6;
    create_key(kn); set_val(reg[lower(kn)], "", 1, v); return 0;
}
static u32 setv(u32 h, const std::string& n, u32 t, const std::string& d) { RKey* k = hkey(h); if (!k) return 6; set_val(*k, n, t, d); return 0; }
static u32 delkey(u32 h, const std::string& sub) {
    std::string kn = rjoin(h, sub); if (kn.empty()) return 6;
    if (!reg.count(lower(kn))) return 2;
    del_tree(lower(kn)); log_change(kn, "", -1); return 0;
}
static u32 delval(u32 h, const std::string& n) {
    RKey* k = hkey(h); if (!k) return 6;
    if (!k->vals.erase(lower(n))) return 2;
    log_change(k->name, n, -2); return 0;
}
static u32 put_name(const std::string& s, u32 buf, u32 cap, bool w) {
    if (cap < s.size() + 1) return 234;
    if (w) atow(buf, s, cap); else gstrcpy(buf, s, cap);
    return 0;
}
static u32 enumkey(u32 h, u32 i, u32 buf, u32 cap, u32 pcap, bool w) {
    if (!hkey(h)) return 6;
    DEPS_REG("enum", rkey(h));
    auto s = rsubs(rkey(h)); if (i >= s.size()) return 259;
    if (u32 e = put_name(s[i], buf, cap, w)) return e;
    if (pcap) w32(pcap, s[i].size());
    return 0;
}
static u32 enumval(const Args& a, bool w) {
    RKey* k = hkey(a[0]); if (!k) return 6;
    DEPS_REG("enumval", k->name);
    if (a[1] >= k->vals.size()) return 259;
    auto it = k->vals.begin(); std::advance(it, a[1]); auto& v = it->second;
    if (u32 e = put_name(v.name, a[2], r32(a[3]), w)) return e;
    w32(a[3], v.name.size());
    if (a[5]) w32(a[5], v.type);
    return out_data(w ? to_w(v.type, v.data) : v.data, a[6], a[7]);
}
static u32 info(const Args& a, bool w) {
    RKey* k = hkey(a[0]); if (!k) return 6;
    DEPS_REG("info", k->name);
    auto s = rsubs(k->name);
    u32 ms = 0, mn = 0, md = 0; for (auto& x : s) ms = std::max<u32>(ms, x.size());
    for (auto& [n, v] : k->vals) { mn = std::max<u32>(mn, n.size()); md = std::max<u32>(md, v.data.size() * (w && is_str(v.type) ? 2 : 1)); }
    u32 v[] = {0, 0, 0, 0, (u32)s.size(), ms, 0, (u32)k->vals.size(), mn, md, 0};
    for (int i = 4; i <= 10; i++) if (a[i]) w32(a[i], v[i]);
    if (a[1] && a[2] && r32(a[2])) { if (w) w16(a[1], 0); else w8(a[1], 0); }
    if (a[2]) w32(a[2], 0); if (a[11]) wr<u64>(a[11], ft_from_unix(900000000)); return 0;
}
static u32 enumex(const Args& a, bool w) {
    u32 r = enumkey(a[0], a[1], a[2], r32(a[3]), a[3], w);
    if (!r) { if (a[6]) w32(a[6], 0); if (a[7]) wr<u64>(a[7], ft_from_unix(900000000)); }
    return r;
}

R(RegOpenKeyExA, 5) { return ropen(rjoin(a[0], gstr(a[1])), a[4]); }
R(RegOpenKeyExW, 5) { return ropen(rjoin(a[0], wtoa(a[1])), a[4]); }
R(RegOpenKeyA, 3) { if (!*gstr(a[1]) && hkey(a[0])) { w32(a[2], a[0]); return 0; } return ropen(rjoin(a[0], gstr(a[1])), a[2]); }
R(RegOpenKeyW, 3) { if (!wlen(a[1]) && hkey(a[0])) { w32(a[2], a[0]); return 0; } return ropen(rjoin(a[0], wtoa(a[1])), a[2]); }
R(RegCreateKeyA, 3) { return rcreate(a[0], gstr(a[1]), a[2], 0); }
R(RegCreateKeyW, 3) { return rcreate(a[0], wtoa(a[1]), a[2], 0); }
R(RegCreateKeyExA, 9) { return rcreate(a[0], gstr(a[1]), a[7], a[8]); }
R(RegCreateKeyExW, 9) { return rcreate(a[0], wtoa(a[1]), a[7], a[8]); }
R(RegCloseKey, 1) { rkeys.erase(a[0]); return 0; }
R(RegFlushKey, 1) { return 0; }
R(RegConnectRegistryA, 3) { if (a[0] && *gstr(a[0])) return 53; return ropen(rkey(a[1]), a[2]); }
R(RegQueryValueExA, 6) { return query(a[0], gstr(a[1]), a[3], a[4], a[5], false); }
R(RegQueryValueExW, 6) { return query(a[0], wtoa(a[1]), a[3], a[4], a[5], true); }
R(RegQueryValueA, 4) { return query1(a[0], gstr(a[1]), a[2], a[3], false); }
R(RegQueryValueW, 4) { return query1(a[0], wtoa(a[1]), a[2], a[3], true); }
R(RegSetValueExA, 6) { return setv(a[0], gstr(a[1]), a[3], from_a(a[3], a[4], a[5])); }
R(RegSetValueExW, 6) { return setv(a[0], wtoa(a[1]), a[3], from_w(a[3], a[4], a[5])); }
R(RegSetValueA, 5) { return set1(a[0], gstr(a[1]), gstr(a[3])); }
R(RegSetValueW, 5) { return set1(a[0], wtoa(a[1]), wtoa(a[3])); }
R(RegDeleteKeyA, 2) { return delkey(a[0], gstr(a[1])); }
R(RegDeleteKeyW, 2) { return delkey(a[0], wtoa(a[1])); }
R(RegDeleteValueA, 2) { return delval(a[0], gstr(a[1])); }
R(RegDeleteValueW, 2) { return delval(a[0], wtoa(a[1])); }
R(RegEnumKeyA, 4) { return enumkey(a[0], a[1], a[2], a[3], 0, false); }
R(RegEnumKeyW, 4) { return enumkey(a[0], a[1], a[2], a[3], 0, true); }
R(RegEnumKeyExA, 8) { return enumex(a, false); }
R(RegEnumKeyExW, 8) { return enumex(a, true); }
R(RegEnumValueA, 8) { return enumval(a, false); }
R(RegEnumValueW, 8) { return enumval(a, true); }
R(RegQueryInfoKeyA, 12) { return info(a, false); }
R(RegQueryInfoKeyW, 12) { return info(a, true); }
R(RegNotifyChangeKeyValue, 5) { return 0; }
R(GetUserNameA, 2) {
    std::string u = "Player"; u32 cap = r32(a[1]); w32(a[1], u.size() + 1);
    if (cap < u.size() + 1) return k_err(122);
    gstrcpy(a[0], u, cap); return 1;
}
R(GetUserNameW, 2) {
    std::string u = "Player"; u32 cap = r32(a[1]); w32(a[1], u.size() + 1);
    if (cap < u.size() + 1) return k_err(122);
    atow(a[0], u, cap); return 1;
}
R(InitializeSecurityDescriptor, 2) { memset(gptr(a[0]), 0, 20); w8(a[0], 1); return 1; }
R(SetSecurityDescriptorDacl, 4) { return 1; }
R(OpenProcessToken, 3) { return k_err(120); }

KSTUBS(adv, "advapi32.dll",
    {"RegLoadKeyA", 3, 120}, {"RegUnLoadKeyA", 2, 120}, {"RegSaveKeyA", 3, 120}, {"RegRestoreKeyA", 3, 120}, {"RegReplaceKeyA", 4, 120},
    {"RegGetKeySecurity", 4, 120}, {"RegSetKeySecurity", 3, 120},
    {"GetFileSecurityA", 5, 0, 120}, {"SetFileSecurityA", 3, 0, 120},
    {"OpenSCManagerA", 3, 0, 120}, {"OpenServiceA", 3, 0, 120}, {"ControlService", 3, 0, 120}, {"DeleteService", 1, 0, 120}, {"CloseServiceHandle", 1, 1},
    {"LookupPrivilegeValueA", 3, 0, 120}, {"AdjustTokenPrivileges", 6, 0, 120}, {"IsValidSid", 1, 0, 120},
    {"SetSecurityDescriptorOwner", 3, 1}, {"SetSecurityDescriptorGroup", 3, 1}, {"SetSecurityDescriptorSacl", 4, 1}, {"IsValidSecurityDescriptor", 1, 1});
