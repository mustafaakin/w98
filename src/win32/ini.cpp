// Private profile (.ini) files.
#include "k32.h"
#include "pack/deps.h"
#define K(n, c) KAPI("kernel32.dll", n, c)

static std::string ini_path(const char* f) {
    std::string s = f ? f : "win.ini";
    if (s.find_first_of("\\/:") == s.npos) s = "C:\\WINDOWS\\" + s;
    return vfs_full(s);
}
struct Ini {
    std::string path; std::vector<std::string> lines; bool exists = false;
    explicit Ini(const char* f) : path(ini_path(f)) {
        std::vector<u8> d; if (!vfs_load(path, d)) return;
        exists = true;
        std::string s;
        if (d.size() >= 2 && d[0] == 0xff && d[1] == 0xfe) for (size_t i = 2; i + 1 < d.size(); i += 2) s += char(w_to_cp(d[i] | d[i + 1] << 8));
        else s.assign(d.begin(), d.end());
        if (auto z = s.find('\0'); z != s.npos) s.resize(z);
        size_t i = 0;
        while (i < s.size()) {
            size_t j = s.find_first_of("\r\n", i);
            if (j == s.npos) { lines.push_back(s.substr(i)); break; }
            lines.push_back(s.substr(i, j - i));
            i = j + (s[j] == '\r' && j + 1 < s.size() && s[j + 1] == '\n' ? 2 : 1);
        }
    }
    bool save() {
        std::string s; for (auto& l : lines) s += l + "\r\n";
        return k_save_file(path, s.data(), s.size());
    }
    static bool sec(const std::string& l, std::string& out) {
        std::string t = trim(l); if (t.size() < 2 || t[0] != '[') return false;
        size_t e = t.find(']'); out = trim(t.substr(1, e == t.npos ? e : e - 1)); return true;
    }
    static bool kv(const std::string& l, std::string& k, std::string& v) {
        std::string t = trim(l); if (t.empty() || t[0] == ';') return false;
        size_t e = t.find('='); if (e == t.npos) return false;
        k = trim(t.substr(0, e)); v = trim(t.substr(e + 1)); return true;
    }
    // [begin, end) of the section body; begin-1 is the header
    bool find(const std::string& name, size_t& b, size_t& e) {
        std::string s, want = lower(trim(name));
        for (size_t i = 0; i < lines.size(); i++) if (sec(lines[i], s) && lower(s) == want) {
            b = i + 1; e = b; while (e < lines.size() && !sec(lines[e], s)) e++; return true;
        }
        return false;
    }
    int findkey(size_t b, size_t e, const std::string& key, std::string* val = nullptr) {
        std::string k, v, want = lower(trim(key));
        for (size_t i = b; i < e; i++) if (kv(lines[i], k, v) && lower(k) == want) { if (val) *val = v; return i; }
        return -1;
    }
    bool get(const std::string& s, const std::string& k, std::string& v) {
        size_t b, e; if (!find(s, b, e) || findkey(b, e, k, &v) < 0) { DEPS_INI(path, s, k, false); return false; }
        DEPS_INI(path, s, k, true);
        if (v.size() >= 2 && (v[0] == '"' || v[0] == '\'') && v.back() == v[0]) v = v.substr(1, v.size() - 2);
        return true;
    }
    std::vector<std::string> sections() {
        std::vector<std::string> r; std::string s;
        DEPS_INI(path, "*", "*", true);
        for (auto& l : lines) if (sec(l, s)) r.push_back(s);
        return r;
    }
    std::vector<std::string> body(const std::string& s, bool keys) {
        std::vector<std::string> r; size_t b, e; std::string k, v;
        DEPS_INI(path, s, "*", find(s, b, e));
        if (find(s, b, e)) for (size_t i = b; i < e; i++) {
            std::string t = trim(lines[i]);
            if (t.empty() || t[0] == ';') continue;
            if (keys) { if (kv(t, k, v)) r.push_back(k); } else r.push_back(t);
        }
        return r;
    }
    bool put(const std::string& s, const char* key, const char* val) {
        size_t b, e;
        if (!find(s, b, e)) {
            if (!key || !val) return true;
            lines.push_back("[" + trim(s) + "]"); b = e = lines.size();
        }
        if (!key) { lines.erase(lines.begin() + b - 1, lines.begin() + e); return save(); }
        int i = findkey(b, e, key);
        if (!val) { if (i >= 0) lines.erase(lines.begin() + i); return save(); }
        std::string l = trim(key) + "=" + val;
        if (i >= 0) lines[i] = l;
        else { while (e > b && trim(lines[e - 1]).empty()) e--; lines.insert(lines.begin() + e, l); }
        return save();
    }
    bool putsec(const std::string& s, const std::vector<std::string>* v) {
        size_t b, e;
        if (!find(s, b, e)) { if (!v) return true; lines.push_back("[" + trim(s) + "]"); b = e = lines.size(); }
        if (!v) lines.erase(lines.begin() + b - 1, lines.begin() + e);
        else { lines.erase(lines.begin() + b, lines.begin() + e); lines.insert(lines.begin() + b, v->begin(), v->end()); }
        return save();
    }
};

struct Out {
    u32 p, cap; bool w;
    void put(u32 i, u8 c) { if (w) w16(p + 2 * i, cp_to_w(c)); else w8(p + i, c); }
    u32 str(const std::string& s) {
        if (!cap || !p) return 0;
        u32 n = std::min<u32>(s.size(), cap - 1);
        for (u32 i = 0; i < n; i++) put(i, s[i]);
        put(n, 0); return n;
    }
    u32 multi(const std::vector<std::string>& v) {
        if (!cap || !p) return 0;
        if (cap < 2) { put(0, 0); return 0; }
        u32 n = 0;
        for (auto& s : v) {
            if (n + s.size() + 2 > cap) {
                for (size_t i = 0; n < cap - 2; i++) put(n++, i < s.size() ? s[i] : 0);
                put(cap - 2, 0); put(cap - 1, 0); return cap - 2;
            }
            for (char c : s) put(n++, c);
            put(n++, 0);
        }
        put(n, 0); if (!n) put(1, 0);
        return n;
    }
};
static std::vector<std::string> multi_in(u32 p, bool w) {
    std::vector<std::string> v;
    for (;;) {
        std::string s = w ? wtoa(p) : std::string(gstr(p));
        if (s.empty()) return v;
        p += (s.size() + 1) * (w ? 2 : 1); v.push_back(s);
    }
}
struct S { std::string s; bool on; S(u32 p, bool w) : on(p) { if (p) s = w ? wtoa(p) : gstr(p); } const char* c() const { return on ? s.c_str() : nullptr; } };

static u32 get_string(bool w, u32 sec, u32 key, u32 def, u32 buf, u32 cap, const char* file) {
    Ini f(file); Out o{buf, cap, w};
    if (!sec) return o.multi(f.sections());
    S s(sec, w), k(key, w), d(def, w);
    if (!key) return o.multi(f.body(s.s, true));
    std::string v;
    if (!f.get(s.s, k.s, v)) { v = d.s; while (!v.empty() && v.back() == ' ') v.pop_back(); }
    return o.str(v);
}
static u32 get_int(const std::string& sec, const std::string& key, u32 def, const char* file) {
    Ini f(file); std::string v;
    if (!f.get(sec, key, v) || v.empty()) return def;
    if (v.size() > 2 && v[0] == '0' && tolower(v[1]) == 'x') return strtoul(v.c_str() + 2, nullptr, 16);
    return strtol(v.c_str(), nullptr, 10);
}
static u32 put_string(bool w, u32 sec, u32 key, u32 val, const char* file) {
    if (!sec) return 1;  // flush
    Ini f(file); S s(sec, w), k(key, w), v(val, w);
    return f.put(s.s, k.c(), v.c()) ? 1 : k_err(5);
}
static u32 put_section(bool w, u32 sec, u32 data, const char* file) {
    Ini f(file); S s(sec, w); auto v = data ? multi_in(data, w) : std::vector<std::string>();
    return f.putsec(s.s, data ? &v : nullptr) ? 1 : k_err(5);
}

K(GetPrivateProfileStringA, 6) { return get_string(false, a[0], a[1], a[2], a[3], a[4], a.s(5)); }
K(GetPrivateProfileStringW, 6) { S f(a[5], true); return get_string(true, a[0], a[1], a[2], a[3], a[4], f.c()); }
K(GetProfileStringA, 5) { return get_string(false, a[0], a[1], a[2], a[3], a[4], "win.ini"); }
K(GetProfileStringW, 5) { return get_string(true, a[0], a[1], a[2], a[3], a[4], "win.ini"); }
K(GetPrivateProfileIntA, 4) { return get_int(gstr(a[0]), gstr(a[1]), a[2], a.s(3)); }
K(GetPrivateProfileIntW, 4) { S f(a[3], true); return get_int(wtoa(a[0]), wtoa(a[1]), a[2], f.c()); }
K(GetProfileIntA, 3) { return get_int(gstr(a[0]), gstr(a[1]), a[2], "win.ini"); }
K(GetProfileIntW, 3) { return get_int(wtoa(a[0]), wtoa(a[1]), a[2], "win.ini"); }
K(WritePrivateProfileStringA, 4) { return put_string(false, a[0], a[1], a[2], a.s(3)); }
K(WritePrivateProfileStringW, 4) { S f(a[3], true); return put_string(true, a[0], a[1], a[2], f.c()); }
K(WriteProfileStringA, 3) { return put_string(false, a[0], a[1], a[2], "win.ini"); }
K(WriteProfileStringW, 3) { return put_string(true, a[0], a[1], a[2], "win.ini"); }
K(GetPrivateProfileSectionA, 4) { return Out{a[1], a[2], false}.multi(Ini(a.s(3)).body(gstr(a[0]), false)); }
K(GetPrivateProfileSectionW, 4) { S f(a[3], true); return Out{a[1], a[2], true}.multi(Ini(f.c()).body(wtoa(a[0]), false)); }
K(GetProfileSectionA, 3) { return Out{a[1], a[2], false}.multi(Ini("win.ini").body(gstr(a[0]), false)); }
K(GetProfileSectionW, 3) { return Out{a[1], a[2], true}.multi(Ini("win.ini").body(wtoa(a[0]), false)); }
K(WritePrivateProfileSectionA, 3) { return put_section(false, a[0], a[1], a.s(2)); }
K(WritePrivateProfileSectionW, 3) { S f(a[2], true); return put_section(true, a[0], a[1], f.c()); }
K(WriteProfileSectionA, 2) { return put_section(false, a[0], a[1], "win.ini"); }
K(WriteProfileSectionW, 2) { return put_section(true, a[0], a[1], "win.ini"); }
K(GetPrivateProfileSectionNamesA, 3) { return Out{a[0], a[1], false}.multi(Ini(a.s(2)).sections()); }
K(GetPrivateProfileSectionNamesW, 3) { S f(a[2], true); return Out{a[0], a[1], true}.multi(Ini(f.c()).sections()); }
K(WritePrivateProfileStructA, 5) {
    Ini f(a.s(4));
    if (!a[2]) return f.put(gstr(a[0]), gstr(a[1]), nullptr);
    std::string s; u8 sum = 0; char b[3];
    for (u32 i = 0; i < a[3]; i++) { u8 c = r8(a[2] + i); sum += c; snprintf(b, 3, "%02X", c); s += b; }
    snprintf(b, 3, "%02X", sum); s += b;
    return f.put(gstr(a[0]), gstr(a[1]), s.c_str());
}
K(GetPrivateProfileStructA, 5) {
    Ini f(a.s(4)); std::string v;
    if (!f.get(gstr(a[0]), gstr(a[1]), v) || v.size() != 2 * a[3] + 2) return 0;
    for (u32 i = 0; i < a[3]; i++) w8(a[2] + i, strtoul(v.substr(2 * i, 2).c_str(), nullptr, 16));
    return 1;
}
