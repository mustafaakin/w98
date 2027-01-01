#include "core.h"
#include "win32/k32.h"
#include <set>

u32 api_missing(const std::string& dll, const std::string& name);
std::string api_canon(const std::string& dll, const std::string& name);
Module* g_exe;
static std::vector<Module*> mods;
struct ModX {
    bool data = false, no_thread = false, is_dll = false;
    u32 tls_cb = 0;
    int refs = 0;  // >0 only for modules that are really unloaded by FreeLibrary
    std::map<u32, std::string> fwd;  // ordinal -> "dll.func"
    std::map<std::string, u32> name_ord;
};
static std::map<Module*, ModX> modx;
static std::vector<Module*> init_order;
static std::set<std::string>& extra_builtins() { static std::set<std::string> s; return s; }
void builtin_dll(const std::string& n) { extra_builtins().insert(n); }
static const std::set<std::string> builtins0 = {
    "kernel32.dll", "user32.dll", "gdi32.dll", "advapi32.dll", "winmm.dll", "ddraw.dll", "dsound.dll",
    "dinput.dll", "wsock32.dll", "ws2_32.dll", "ole32.dll", "comdlg32.dll", "shell32.dll", "dsetup.dll",
    "glide2x.dll", "glide3x.dll", "ntdll.dll", "version.dll", "dplayx.dll", "dinput8.dll", "comctl32.dll",
    "oleaut32.dll", "lz32.dll", "imm32.dll", "winspool.drv", "rpcrt4.dll", "wininet.dll", "opengl32.dll",
    "shlwapi.dll", "dciman32.dll", "mpr.dll", "aweman32.dll", "tapi32.dll", "msimg32.dll"};

static bool is_builtin(const std::string& n) { return builtins0.count(n) || extra_builtins().count(n); }
static std::string norm(std::string n) {
    n = lower(n);
    auto s = n.find_last_of("\\/"); if (s != std::string::npos) n = n.substr(s + 1);
    if (!n.empty() && n.back() == '.') n.pop_back();
    else if (n.find('.') == std::string::npos) n += ".dll";
    if (n == "crtdll.dll") n = "msvcrt.dll";  // crtdll is served by the real msvcrt
    return n;
}
bool mod_is_builtin(const std::string& n) { return is_builtin(norm(n)); }
std::string mod_norm(const std::string& n) { return norm(n); }
const std::vector<Module*>& mod_list() { return mods; }
Module* mod_find(const std::string& n) {
    std::string k = norm(n);
    for (auto* m : mods) if (m->name == k && !modx[m].data) return m;
    return nullptr;
}
Module* mod_at(u32 a) {
    if (!a) return g_exe;
    for (auto* m : mods) if (a >= m->base && a < m->base + m->size) return m;
    return nullptr;
}
static std::vector<std::string> loading;

// ---- static TLS ----
static std::vector<std::vector<u8>> tls_tmpl;
void tls_attach(Thread* t) {
    if (tls_tmpl.empty()) return;
    u32 arr = r32(t->teb + 0x2c);
    if (!arr) { arr = galloc(256); w32(t->teb + 0x2c, arr); }
    for (size_t i = 0; i < tls_tmpl.size(); i++) if (!r32(arr + 4 * i)) {
        u32 b = galloc(tls_tmpl[i].size());
        memcpy(gptr(b), tls_tmpl[i].data(), tls_tmpl[i].size()); w32(arr + 4 * i, b);
    }
}
static void tls_callbacks(Module* m, u32 reason) {
    u32 cb = modx[m].tls_cb; if (!cb) return;
    for (int i = 0; i < 64 && r32(cb + 4 * i); i++) guest_call(r32(cb + 4 * i), {m->base, reason, 0});
}
void mod_disable_thread_calls(Module* m) { if (m) modx[m].no_thread = true; }
void mod_thread_notify(u32 reason) {
    auto list = init_order;
    if (reason == 3 || reason == 0) std::reverse(list.begin(), list.end());
    for (auto* m : list) {
        auto& x = modx[m];
        if (x.tls_cb) tls_callbacks(m, reason);
        if (x.is_dll && m->entry && !x.no_thread) guest_call(m->entry, {m->base, reason, 0});
    }
}

static u32 next_builtin = 0x7FF00000;

static bool is_optional_dep, dep_failed;
static u32 resolve(const std::string& dll, const std::string& fn, u32 ord) {
    std::string d = norm(dll);
    if (is_builtin(d)) {
        mod_load(d);
        std::string key = fn.empty() ? "#" + std::to_string(ord) : fn;
        u32 t = api_find(d.c_str(), key.c_str());
        if (!t && fn.empty()) { key = api_canon(d, key); t = api_find(d.c_str(), key.c_str()); }
        if (!t) { TRACE("missing import %s!%s", d.c_str(), key.c_str()); t = api_missing(d, key); }
        return t;
    }
    Module* m = mod_load(d);
    if (!m) {
        if (is_optional_dep) { logf("missing dependency %s", d.c_str()); dep_failed = true; return api_missing(d, fn); }
        fatal("cannot load dependency %s", d.c_str());
    }
    u32 t = fn.empty() ? mod_proc_ord(m, ord) : mod_proc(m, fn);
    if (!t) fatal("missing export %s!%s", d.c_str(), fn.c_str());
    return t;
}

static std::string with_ext(std::string t) {
    auto s = t.find_last_of("\\/:"); std::string base = s == t.npos ? t : t.substr(s + 1);
    if (!base.empty() && base.back() == '.') { t.pop_back(); return t; }
    if (base.find('.') == base.npos) t += ".dll";
    return t;
}
static std::string find_image(const std::string& name, const std::string& k, bool is_exe, std::vector<u8>& d) {
    std::vector<std::string> tries;
    bool crtdll = lower(name).find("crtdll") != std::string::npos;
    if (!crtdll && (is_exe || name.find_first_of("\\/:") != std::string::npos)) tries.push_back(name);
    if (!is_exe) {
        if (g_exe) tries.push_back(g_exe->path.substr(0, g_exe->path.rfind('\\') + 1) + k);
        for (auto it = loading.rbegin(); it != loading.rend(); ++it) tries.push_back(*it + k);
        tries.push_back(k);
        tries.push_back("C:\\WINDOWS\\SYSTEM\\" + k);
        tries.push_back("C:\\WINDOWS\\" + k);
    }
    for (auto& t : tries) {
        std::string tt = is_exe ? t : with_ext(t);
        if (vfs_load(tt, d)) return vfs_full(tt);
        if (tt != t && vfs_load(t, d)) return vfs_full(t);
    }
    return "";
}

// Optional source for DLLs that are not installed (set by src/media).
bool (*g_mod_fallback)(const std::string& name, std::vector<u8>& out, std::string& path);
static Module* load_image(const std::string& name, bool is_exe, u32 flags) {
    std::string k = norm(name);
    bool data = flags & 0x22;  // LOAD_LIBRARY_AS_DATAFILE | AS_IMAGE_RESOURCE
    if (auto* m = mod_find(k)) return m;
    if (is_builtin(k)) {
        if (k.starts_with("glide") && !cfg.glide) return nullptr;
        auto* m = new Module; m->name = k; m->builtin = true; m->base = next_builtin; m->size = 0x10000;
        m->path = "C:\\WINDOWS\\SYSTEM\\" + k; next_builtin -= 0x10000;
        w16(m->base, 0x5a4d);
        mods.push_back(m); return m;
    }
    std::vector<u8> d; std::string path = find_image(name, k, is_exe, d);
    if (path.empty() && !is_exe && g_mod_fallback && !g_mod_fallback(k, d, path)) path.clear();
    if (path.empty() || d.size() < 0x40) { logf("LoadLibrary: %s not found", name.c_str()); return nullptr; }
    if (data) for (auto* m : mods) if (modx[m].data && lower(m->path) == lower(path)) return m;
    auto D = [&](u32 o) { u32 v = 0; if (o + 4 <= d.size()) memcpy(&v, &d[o], 4); return v; };
    auto W = [&](u32 o) { u16 v = 0; if (o + 2 <= d.size()) memcpy(&v, &d[o], 2); return v; };
    u32 pe = D(0x3c);
    if (pe > d.size() - 0x40 || D(pe) != 0x4550) { logf("%s is not PE", name.c_str()); return nullptr; }
    u32 nsec = W(pe + 6), opt = pe + 24, osz = W(pe + 20);
    u32 base = D(opt + 28), size = D(opt + 56), hdr = D(opt + 60);
    if (!size || size > 0x40000000) return nullptr;
    u32 at = data ? 0 : vm_alloc(base, size);
    if (!at) at = vm_alloc(0, size);
    if (!at) return nullptr;
    auto* m = new Module; m->name = k; m->path = path; m->base = at; m->size = size;
    m->entry = D(opt + 16) ? at + D(opt + 16) : 0;
    memcpy(MEM + at, d.data(), std::min<u32>(std::min(hdr, size), d.size()));
    for (u32 i = 0; i < nsec; i++) {
        u32 s = opt + osz + 40 * i, vs = D(s + 8), va = D(s + 12), rs = D(s + 16), rp = D(s + 20);
        u32 n = vs ? std::min(vs, rs) : rs;
        if (va >= size) continue;
        n = std::min(n, size - va);
        if (rp && rp < d.size()) memcpy(MEM + at + va, &d[rp], std::min<u32>(n, d.size() - rp));
    }
    u32 ndir = std::min<u32>(r32(at + opt + 92), 16);
    auto dir = [&](u32 i) { return i < ndir ? r32(at + opt + 96 + 8 * i) : 0; };
    auto dsz = [&](u32 i) { return i < ndir ? r32(at + opt + 100 + 8 * i) : 0; };
    ModX& x = modx[m];
    if (data) {
        x.data = true; m->entry = 0; mods.push_back(m);
        logf("loaded %s at %08x (resources)", path.c_str(), at);
        return m;
    }
    if (at != base) {
        u32 delta = at - base, r = at + dir(5), end = r + dsz(5);
        if (!dir(5)) {
            if (flags & 1) { x.data = true; m->entry = 0; mods.push_back(m); return m; }
            if (!is_exe && !is_optional_dep) { logf("%s cannot be relocated", k.c_str()); modx.erase(m); vm_free(at); delete m; return nullptr; }
            fatal("%s cannot be relocated", k.c_str());
        }
        while (r < end && r32(r + 4)) {
            u32 pg = r32(r), n = (r32(r + 4) - 8) / 2;
            for (u32 i = 0; i < n; i++) {
                u16 e = r16(r + 8 + 2 * i);
                if (e >> 12 == 3) { u32 a = at + pg + (e & 0xfff); w32(a, r32(a) + delta); }
            }
            r += r32(r + 4);
        }
        w32(at + opt + 28, at);
    }
    mods.push_back(m);
    if (is_exe) g_exe = m;
    if (u32 ex = dir(0)) {
        u32 e = at + ex, ob = r32(e + 16), nf = r32(e + 20), nn = r32(e + 24);
        u32 fa = at + r32(e + 28), na = at + r32(e + 32), oa = at + r32(e + 36);
        for (u32 i = 0; i < nf; i++) if (u32 f = r32(fa + 4 * i)) {
            m->ordinals[ob + i] = at + f;
            if (f >= ex && f < ex + dsz(0)) x.fwd[ob + i] = gstr(at + f);
        }
        for (u32 i = 0; i < nn; i++) {
            u32 o = r16(oa + 2 * i); std::string n = gstr(at + r32(na + 4 * i));
            m->exports[n] = at + r32(fa + 4 * o);
            if (x.fwd.count(ob + o)) x.name_ord[n] = ob + o;
        }
    }
    loading.push_back(path.substr(0, path.rfind('\\') + 1));
    bool outer = !is_optional_dep && !is_exe;
    if (outer) { is_optional_dep = true; dep_failed = false; }
    if (u32 im = dir(1)) {
        for (u32 e = at + im; r32(e + 12); e += 20) {
            std::string dll = gstr(at + r32(e + 12));
            u32 src = at + (r32(e) ? r32(e) : r32(e + 16)), dst = at + r32(e + 16);
            for (; r32(src); src += 4, dst += 4) {
                u32 v = r32(src);
                w32(dst, v >> 31 ? resolve(dll, "", v & 0xffff) : resolve(dll, gstr(at + v + 2), 0));
            }
        }
    }
    loading.pop_back();
    if (outer) {
        is_optional_dep = false;
        if (dep_failed) { std::erase(mods, m); modx.erase(m); vm_free(at); delete m; return nullptr; }
    }
    // Delay imports are bound by the image's own helper through LoadLibrary/GetProcAddress.
    // Pre-bind the ones served by built-in DLLs so they also work when that path is unavailable.
    if (u32 dl = dir(13)) {
        for (u32 e = at + dl; r32(e + 4); e += 32) {
            u32 adj = r32(e) & 1 ? at : 0;
            std::string dll = norm(gstr(r32(e + 4) + adj));
            if (!is_builtin(dll)) { TRACE("delay import %s left to guest", dll.c_str()); continue; }
            u32 src = r32(e + 16) + adj, dst = r32(e + 12) + adj;
            Module* dm = mod_load(dll); if (!dm) continue;
            for (; r32(src); src += 4, dst += 4) {
                u32 v = r32(src);
                std::string key = v >> 31 ? "#" + std::to_string(v & 0xffff) : std::string(gstr(v + adj + 2));
                u32 t = api_find(dll.c_str(), key.c_str());
                if (!t && (v >> 31)) { key = api_canon(dll, key); t = api_find(dll.c_str(), key.c_str()); }
                if (!t && cfg.lenient) t = api_missing(dll, key);
                if (t) w32(dst, t);
            }
        }
    }
    if (u32 tl = dir(9)) {  // static TLS
        u32 t = at + tl, s = r32(t), e = r32(t + 4), idx = r32(t + 8), z = r32(t + 16);
        std::vector<u8> tmpl;
        if (e > s) tmpl.assign(MEM + s, MEM + e);
        tmpl.resize(tmpl.size() + z + 16);
        if (idx) w32(idx, tls_tmpl.size());
        tls_tmpl.push_back(tmpl);
        for (auto* th : threads) tls_attach(th);
        x.tls_cb = r32(t + 12);
    }
    logf("loaded %s at %08x", path.c_str(), at);
    x.is_dll = !is_exe && (W(pe + 22) & 0x2000);
    if (flags & 1) return m;  // DONT_RESOLVE_DLL_REFERENCES: imports bound, no DllMain
    init_order.push_back(m);
    // Miles plugins register themselves from DllMain, so they must be unloaded for real to survive AIL_shutdown/AIL_startup.
    if (outer && x.is_dll && m->entry && !x.tls_cb && (k.ends_with(".asi") || k.ends_with(".m3d") || k.ends_with(".flt") || k.ends_with(".mix")))
        x.refs = 1;
    // unload=a.dll,b.dll in games/<id>.ini: engine DLLs that rely on fresh globals every time they are loaded.
    if (outer && x.is_dll && m->entry && !x.tls_cb)
        for (auto& n : split_str(lower(g_game.get("unload")), ',')) if (n == k) x.refs = 1;
    tls_callbacks(m, 1);
    if (!is_exe && m->entry) {
        extern bool g_thunk_refused;
        bool outer_refused = g_thunk_refused; g_thunk_refused = false;
        u32 ok = guest_call(m->entry, {at, 1, 0});
        bool refused = g_thunk_refused; g_thunk_refused = outer_refused;
        // A glue DLL that gives up without its 16-bit half is unusable; fail the load as Windows would.
        if (!ok && refused && outer) {
            logf("%s needs 16-bit thunks, not loading it", k.c_str());
            std::erase(init_order, m); std::erase(mods, m); modx.erase(m); vm_free(at); delete m; return nullptr;
        }
    }
    m->inited = true;
    return m;
}
Module* mod_load(const std::string& name, bool is_exe) { return load_image(name, is_exe, 0); }
Module* mod_load_ex(const std::string& name, u32 flags) {
    Module* had = mod_find(name);
    Module* m = load_image(name, flags & 0x80000000, flags & 0x7fffffff);
    if (had && m == had && !m->builtin && modx[m].refs > 0) modx[m].refs++;
    return m;
}
void mod_free(u32 base) {
    Module* m = base ? mod_at(base) : nullptr;
    if (!m || m->builtin || m->base != base) return;
    auto it = modx.find(m);
    if (it == modx.end() || it->second.refs <= 0 || --it->second.refs) return;
    std::erase(init_order, m);
    guest_call(m->entry, {base, 0, 0});
    TRACE("unloaded %s", m->path.c_str());
    std::erase(mods, m); modx.erase(m); vm_free(base); delete m;
}

void mod_unload_all() {
    std::vector<Module*> keep;
    for (auto* m : mods) {
        if (m->builtin) { keep.push_back(m); continue; }
        vm_free(m->base); modx.erase(m); delete m;
    }
    mods = keep; init_order.clear(); tls_tmpl.clear(); g_exe = nullptr;
    for (auto* t : threads) w32(t->teb + 0x2c, 0);
}

static u32 forward(Module* m, u32 o) {
    auto& x = modx[m];
    auto it = x.fwd.find(o); if (it == x.fwd.end()) return m->ordinals[o];
    std::string f = it->second; size_t dot = f.rfind('.');
    if (dot == f.npos) return 0;
    Module* t = mod_load(f.substr(0, dot)); if (!t) return 0;
    std::string fn = f.substr(dot + 1);
    u32 r = fn[0] == '#' ? mod_proc_ord(t, atoi(fn.c_str() + 1)) : mod_proc(t, fn);
    if (r) { m->ordinals[o] = r; x.fwd.erase(o); }
    return r;
}
u32 mod_proc(Module* m, const std::string& n) {
    if (m->builtin) {
        u32 t = api_find(m->name.c_str(), n.c_str());
        if (!t && n[0] == '#') t = api_find(m->name.c_str(), api_canon(m->name, n).c_str());
        if (!t) logf("GetProcAddress(%s, %s) -> null", m->name.c_str(), n.c_str());
        return t;
    }
    auto it = m->exports.find(n); if (it == m->exports.end()) return 0;
    auto& x = modx[m];
    if (auto f = x.name_ord.find(n); f != x.name_ord.end()) return it->second = forward(m, f->second);
    return it->second;
}
u32 mod_proc_ord(Module* m, u32 o) {
    if (m->builtin) return mod_proc(m, "#" + std::to_string(o));
    auto it = m->ordinals.find(o); if (it == m->ordinals.end()) return 0;
    return modx[m].fwd.empty() ? it->second : forward(m, o);
}

// ---- resources ----
static std::string res_name(u32 root, u32 id) {
    u32 s = root + (id & 0x7fffffff); return narrow(wget(s + 2, r16(s)));
}
static bool res_match(u32 root, u32 id, u32 want) {
    if (want < 0x10000) return id == want;
    std::string w = gstr(want);
    if (w[0] == '#') return id == (u32)atoi(w.c_str() + 1);
    if (!(id >> 31)) return false;
    return lower(res_name(root, id)) == lower(w);
}
u32 res_root(u32 mod) {
    Module* m = mod_at(mod); if (!m || m->builtin) return 0;
    u32 pe = m->base + r32(m->base + 0x3c), rv = r32(pe + 24 + 96 + 16);
    return rv ? m->base + rv : 0;
}
static u32 res_lookup(u32 root, u32 d, u32 want) {
    u32 n = r16(d + 12) + r16(d + 14);
    for (u32 i = 0; i < n; i++) if (res_match(root, r32(d + 16 + 8 * i), want)) return r32(d + 20 + 8 * i);
    return 0;
}
u32 res_entry(u32 mod, u32 type, u32 name, u32 lang) {
    u32 root = res_root(mod); if (!root) return 0;
    u32 o = res_lookup(root, root, type); if (!(o >> 31)) return 0;
    o = res_lookup(root, root + (o & 0x7fffffff), name); if (!(o >> 31)) return 0;
    u32 d = root + (o & 0x7fffffff), n = r16(d + 12) + r16(d + 14);
    if (!n) return 0;
    o = r32(d + 20);
    // Default lookup prefers en-US (the system language), then neutral, then any English.
    if (n > 1) {
        int best = 0;
        for (u32 i = 0; i < n; i++) {
            u32 l = r32(d + 16 + 8 * i);
            int s = l == 0x409 ? 3 : !(l & 0x3ff) ? 2 : (l & 0x3ff) == 9 ? 1 : 0;
            if (s > best) { best = s; o = r32(d + 20 + 8 * i); }
        }
    }
    if (lang != 0xffff && lang) for (u32 i = 0; i < n; i++) if (r32(d + 16 + 8 * i) == lang) o = r32(d + 20 + 8 * i);
    return root + (o & 0x7fffffff);
}
u32 res_find(u32 mod, u32 type, u32 name, u32* size) {
    u32 d = res_entry(mod, type, name); if (!d) return 0;
    if (size) *size = r32(d + 4);
    return mod_at(mod)->base + r32(d);
}
// HRSRC is the address of the resource data entry, as on Windows.
u32 res_handle(u32 mod, u32 type, u32 name, u32 lang) { return res_entry(mod, type, name, lang); }

bool pe_resource(const std::vector<u8>& d, u32 type, u32 name, std::vector<u8>& out) {
    auto D = [&](size_t o) { u32 v = 0; if (o + 4 <= d.size()) memcpy(&v, &d[o], 4); return v; };
    auto W = [&](size_t o) { u16 v = 0; if (o + 2 <= d.size()) memcpy(&v, &d[o], 2); return v; };
    if (d.size() < 0x40 || W(0) != 0x5a4d) return false;
    u32 pe = D(0x3c); if (pe > d.size() || D(pe) != 0x4550) return false;
    u32 nsec = W(pe + 6), opt = pe + 24, osz = W(pe + 20), rv = D(opt + 112);
    if (!rv) return false;
    auto r2o = [&](u32 r) -> u32 {
        for (u32 i = 0; i < nsec; i++) {
            u32 s = opt + osz + 40 * i, vs = D(s + 8), va = D(s + 12), rs = D(s + 16), rp = D(s + 20);
            if (r >= va && r < va + std::max(vs, rs)) return r - va + rp;
        }
        return 0;
    };
    u32 root = r2o(rv); if (!root) return false;
    u32 dd = root;
    for (int l = 0; l < 3; l++) {
        u32 n = W(dd + 12) + W(dd + 14), f = 0;
        for (u32 i = 0; i < n; i++) {
            u32 id = D(dd + 16 + 8 * i);
            if (l == 2 || (l == 1 && name == 0xffffffff) || id == (l ? name : type)) { f = D(dd + 20 + 8 * i); break; }
        }
        if (!f) return false;
        dd = root + (f & 0x7fffffff);
    }
    u32 o = r2o(D(dd)), sz = D(dd + 4);
    if (!o || (u64)o + sz > d.size()) return false;
    out.assign(d.begin() + o, d.begin() + o + sz); return true;
}

#define K(n, c) KAPI("kernel32.dll", n, c)
static u32 res_id(u32 root, u32 id, bool w) {
    if (!(id >> 31)) return id;
    std::string s = res_name(root, id); return w ? adupw(s) : gstrdup(s);
}
static void res_id_free(u32 p) { if (p >= 0x10000) gfree(p); }
static u32 enum_types(u32 mod, u32 cb, u32 lp, bool w) {
    u32 root = res_root(mod); if (!root) return k_err(1812);
    Module* m = mod_at(mod); u32 n = r16(root + 12) + r16(root + 14);
    for (u32 i = 0; i < n; i++) {
        u32 id = res_id(root, r32(root + 16 + 8 * i), w);
        u32 r = guest_call(cb, {mod ? mod : m->base, id, lp}); res_id_free(id);
        if (!r) break;
    }
    return 1;
}
static u32 enum_names(u32 mod, u32 type, u32 otype, u32 cb, u32 lp, bool w) {
    u32 root = res_root(mod); if (!root) return k_err(1812);
    u32 o = res_lookup(root, root, type); if (!(o >> 31)) return k_err(1813);
    u32 d = root + (o & 0x7fffffff), n = r16(d + 12) + r16(d + 14);
    for (u32 i = 0; i < n; i++) {
        u32 id = res_id(root, r32(d + 16 + 8 * i), w);
        u32 r = guest_call(cb, {mod ? mod : mod_at(mod)->base, otype, id, lp}); res_id_free(id);
        if (!r) break;
    }
    return 1;
}
static u32 enum_langs(u32 mod, u32 type, u32 name, u32 ot, u32 on, u32 cb, u32 lp) {
    u32 root = res_root(mod); if (!root) return k_err(1812);
    u32 o = res_lookup(root, root, type); if (!(o >> 31)) return k_err(1813);
    o = res_lookup(root, root + (o & 0x7fffffff), name); if (!(o >> 31)) return k_err(1814);
    u32 d = root + (o & 0x7fffffff), n = r16(d + 12) + r16(d + 14);
    for (u32 i = 0; i < n; i++) if (!guest_call(cb, {mod ? mod : mod_at(mod)->base, ot, on, r32(d + 16 + 8 * i), lp})) break;
    return 1;
}
K(EnumResourceTypesA, 3) { return enum_types(a[0], a[1], a[2], false); }
K(EnumResourceTypesW, 3) { return enum_types(a[0], a[1], a[2], true); }
K(EnumResourceNamesA, 4) { return enum_names(a[0], a[1], a[1], a[2], a[3], false); }
K(EnumResourceNamesW, 4) { WA t(a[1]); return enum_names(a[0], t, a[1], a[2], a[3], true); }
K(EnumResourceLanguagesA, 5) { return enum_langs(a[0], a[1], a[2], a[1], a[2], a[3], a[4]); }
K(EnumResourceLanguagesW, 5) { WA t(a[1]), n(a[2]); return enum_langs(a[0], t, n, a[1], a[2], a[3], a[4]); }
static u32 find_res(u32 m, u32 t, u32 n, u32 l = 0xffff) { u32 r = res_handle(m, t, n, l); return r ? r : k_err(1814); }
K(FindResourceA, 3) { return find_res(a[0], a[2], a[1]); }
K(FindResourceW, 3) { WA t(a[2]), n(a[1]); return find_res(a[0], t, n); }
K(FindResourceExA, 4) { return find_res(a[0], a[1], a[2], a[3] & 0xffff); }
K(FindResourceExW, 4) { WA t(a[1]), n(a[2]); return find_res(a[0], t, n, a[3] & 0xffff); }
K(LoadResource, 2) {
    if (!a[1]) return k_err(6);
    Module* m = mod_at(a[1]); return m ? m->base + r32(a[1]) : 0;
}
K(LockResource, 1) { return a[0]; }
K(SizeofResource, 2) { return a[1] ? r32(a[1] + 4) : 0; }
K(FreeResource, 1) { return 0; }
