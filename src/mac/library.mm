#include "library.h"
#include "pack/zip.h"
#include <algorithm>
#include <cctype>
#include <climits>
#include <dirent.h>
#include <map>
#include <set>
#include <strings.h>
#include <sys/stat.h>

namespace mac {

static bool exists(const std::string& p) { struct stat st; return !stat(p.c_str(), &st); }
static bool isdir(const std::string& p) { struct stat st; return !stat(p.c_str(), &st) && S_ISDIR(st.st_mode); }
static std::string slashes(std::string s) { std::replace(s.begin(), s.end(), '\\', '/'); return s; }
static std::vector<std::string> list_dir(const std::string& d) {
    std::vector<std::string> v;
    if (DIR* h = opendir(d.c_str())) {
        while (auto* e = readdir(h)) if (e->d_name[0] != '.') v.push_back(e->d_name);
        closedir(h);
    }
    std::sort(v.begin(), v.end());
    return v;
}
// Case-insensitive lookup, as the runtime does it.
static std::string find_ci(const std::string& base, const std::string& rel) {
    if (exists(base + "/" + rel)) return base + "/" + rel;
    if (!isdir(base)) return "";
    std::string out = base;
    for (auto& part : split_str(rel, '/')) {
        if (part.empty() || part == ".") continue;
        std::string hit = part;
        if (!exists(out + "/" + part)) {
            hit.clear();
            for (auto& n : list_dir(out)) if (!strcasecmp(n.c_str(), part.c_str())) { hit = n; break; }
            if (hit.empty()) return "";
        }
        out += "/" + hit;
    }
    return out;
}
static std::string guest_rel(const std::string& exe) {
    if (exe.size() < 3 || exe[1] != ':') return slashes(exe);
    return std::string(1, char(toupper((unsigned char)exe[0]))) + "/" + slashes(exe.substr(2));
}
static std::string under(const std::string& base, const std::string& p) { return !p.empty() && p[0] == '/' ? p : base + "/" + p; }

bool game_is_dos(const GameDef& g) { return g.get("dos") == "1"; }

static std::string exe_path(const GameDef& g, const std::string& root) {
    std::string r = guest_rel(g.exe), p = find_ci(root + "/saves/" + g.id, r);
    return p.empty() ? find_ci(root + "/data", r) : p;
}

std::string game_missing(const GameDef& g, const std::string& root) {
    std::string data = root + "/data";
    if (game_is_dos(g)) {
        std::string r = under(data, g.get("dosroot"));
        if (!isdir(r)) return "The game folder " + r + " is missing.";
        std::string cd = g.get("doscd");
        if (!cd.empty() && (cd[0] == '/' ? !exists(cd) : find_ci(data, cd).empty() && !exists(w98_disc(data, cd)))) return "The disc image " + under(data, cd) + " is missing.";
        return "";
    }
    if (g.exe.empty()) return "No executable is configured for this game.";
    bool on_disc = g.exe.size() > 1 && g.exe[1] == ':' && toupper((unsigned char)g.exe[0]) == 'E';
    if (!on_disc && exe_path(g, root).empty()) return "The game files are missing (" + g.exe + ").";
    if (!g.disc.empty()) {
        std::string d = w98_disc(w98_discs(root), g.disc);
        if (!exists(d)) return "The disc image " + d + " is missing.";
    } else if (on_disc) return "This game runs from its disc, and none is configured.";
    return "";
}

// DOS and pure 16-bit Windows games run on their own interpreters.
bool game_has_jit(const GameDef& g) { return !game_is_dos(g) && g.get("win16") != "1"; }

// ---------------------------------------------------------------- packages
std::string pkg_user_dir() {
    if (const char* d = getenv("W98_PACKAGES")) return d;
    return std::string(getenv("HOME") ?: ".") + "/Library/Application Support/w98/packages";
}
static std::string canon(const std::string& p) { char r[PATH_MAX]; return realpath(p.c_str(), r) ? r : p; }
static std::vector<std::string> get_list(NSString* k) {
    std::vector<std::string> v;
    for (id s in [prefs() arrayForKey:k]) if ([s isKindOfClass:NSString.class]) v.push_back(C(s));
    return v;
}
static void put_list(NSString* k, const std::vector<std::string>& v) {
    NSMutableArray* a = [NSMutableArray new];
    for (auto& s : v) [a addObject:S(s)];
    [prefs() setObject:a forKey:k];
}
static void erase(std::vector<std::string>& v, const std::string& s) { v.erase(std::remove(v.begin(), v.end(), s), v.end()); }

// Opened packages come first, newest in front, so the one the user just chose wins over a duplicate.
static std::vector<std::string> candidates(const std::string& root) {
    auto hidden = get_list(@"lib.hiddenPackages");
    std::set<std::string> seen(hidden.begin(), hidden.end());
    std::vector<std::string> out;
    auto add = [&](const std::string& p) {
        if (!exists(p)) return;
        std::string c = canon(p);
        if (seen.insert(c).second) out.push_back(c);
    };
    for (auto& p : get_list(@"lib.packages")) add(p);
    for (auto& d : {root + "/packages", root + "/build/packages", pkg_user_dir()})
        for (auto& n : list_dir(d))
            if (n.size() > 4 && !strcasecmp(n.c_str() + n.size() - 4, ".w98")) add(d + "/" + n);
    return out;
}
static std::string stamp_of(const std::string& p, uint64_t* size = nullptr) {
    struct stat st;
    if (stat(p.c_str(), &st)) return "";
    if (size) *size = st.st_size;
    return p + "|" + std::to_string(st.st_size) + "|" + std::to_string(st.st_mtime);
}
std::string pkg_stamp(const std::string& root) {
    std::string s;
    for (auto& p : candidates(root)) s += stamp_of(p) + "\n";
    return s;
}

static bool read_meta(const std::string& p, Package& out) {
    static std::map<std::string, std::pair<bool, Package>> cache;
    Package k; k.path = p;
    std::string key = stamp_of(p, &k.size);
    if (key.empty()) return false;
    auto it = cache.find(key);
    if (it == cache.end()) {
        std::string err;
        bool ok = pack_meta(p, k.meta, err, false);
        if (!ok) fprintf(stderr, "launcher: skipping %s: %s\n", p.c_str(), err.c_str());
        it = cache.emplace(key, std::make_pair(ok, k)).first;
    }
    if (it->second.first) out = it->second.second;
    return it->second.first;
}

std::vector<Package> pkg_scan(const std::string& root) {
    std::vector<Package> out; std::set<std::string> ids;
    for (auto& p : candidates(root)) {
        Package k;
        if (read_meta(p, k) && ids.insert(k.meta.def.id).second) out.push_back(std::move(k));
    }
    return out;
}

void pkg_art(const std::string& path, std::string& cover, std::string& shot) {
    zip::Archive a; std::string err, pre;
    if (!a.open(path, err) || !pack_prefix(a, pre)) return;
    for (auto [n, out] : {std::pair{"cover", &cover}, std::pair{"shot", &shot}})
        for (const char* x : {".jpg", ".jpeg", ".png"})
            if (auto* e = a.find(pre + "art/" + n + x); e && !e->dir && a.load(*e, *out, 16 << 20)) break;
}

std::string pkg_remember(const std::string& path, const std::string& id) {
    std::string c = canon(path);
    auto hidden = get_list(@"lib.hiddenPackages");
    erase(hidden, c); put_list(@"lib.hiddenPackages", hidden);
    std::vector<std::string> v{c};
    for (auto& p : get_list(@"lib.packages")) {
        Package k;
        if (p != c && !(read_meta(p, k) && k.meta.def.id == id)) v.push_back(p);
    }
    put_list(@"lib.packages", v);
    return c;
}

void pkg_forget(const std::string& path) {
    auto v = get_list(@"lib.packages"); erase(v, path); put_list(@"lib.packages", v);
    auto hidden = get_list(@"lib.hiddenPackages"); erase(hidden, path); hidden.push_back(path);
    put_list(@"lib.hiddenPackages", hidden);
}

}  // namespace mac
