#include "games.h"
#include <algorithm>
#include <cstdlib>
#include <dirent.h>
#include <cctype>
#include <fstream>
#include <iterator>
#include <sstream>
#include <sys/stat.h>

GameDef g_game;
std::vector<std::string> split_str(const std::string& s, char c) {
    std::vector<std::string> v; size_t i = 0;
    if (s.empty()) return v;
    for (;;) { size_t j = s.find(c, i); v.push_back(s.substr(i, j - i)); if (j == s.npos) return v; i = j + 1; }
}
static GameDef parse(const std::string& id, std::istream& f) {
    GameDef g; g.id = id;
    std::string l;
    while (std::getline(f, l)) {
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        auto q = l.find('='); if (l.empty() || l[0] == '#' || q == l.npos) continue;
        std::string k = l.substr(0, q), v = l.substr(q + 1);
        if (k == "title") g.title = v; else if (k == "exe") g.exe = v; else if (k == "alt") g.alt = v;
        else if (k == "disc") g.disc = v; else if (k == "gfx") g.gfx = v; else if (k == "controls") g.controls = v;
        else if (k == "status") g.status = v; else if (k == "note") g.note = v; else if (k == "args") g.args = v;
        else if (k == "touch") g.touch = v; else if (k == "touch2") g.touch2 = v;
        else if (k == "year") g.year = atoi(v.c_str()); else if (k == "num") g.num = atoi(v.c_str());
        else if (k == "joystick") g.joystick = v == "1"; else if (k == "pad") g.pad = split_str(v, ',');
        else if (k == "reg") g.reg.push_back(v); else if (k == "patch") g.patch.push_back(v);
        g.opt[k] = v;
    }
    if (g.pad.size() < 8) {
        if (g.controls == "race") g.pad = split_str("enter,space,c,h,z,a,down,up", ',');
        else if (g.controls == "mouse") g.pad = split_str("enter,esc,space,p,pgup,pgdn,pgup,pgdn", ',');
        else g.pad = split_str("space,ctrl,alt,enter,z,x,shift,enter", ',');
    }
    return g;
}
GameDef game_parse(const std::string& id, const std::string& text) { std::istringstream f(text); return parse(id, f); }
std::vector<GameDef> games_load(const std::string& dir) {
    std::vector<GameDef> out;
    DIR* d = opendir(dir.c_str()); if (!d) return out;
    while (auto* e = readdir(d)) {
        std::string n = e->d_name;
        if (n.size() < 5 || !n.ends_with(".ini")) continue;
        std::ifstream f(dir + "/" + n);
        std::string text((std::istreambuf_iterator<char>(f)), {});
        // Untracked per-machine settings (local paths, copy-specific fixes) override the shared ones.
        std::ifstream loc(dir + "/../data/local/" + n);
        if (loc) text += '\n' + std::string((std::istreambuf_iterator<char>(loc)), {});
        out.push_back(game_parse(n.substr(0, n.size() - 4), text));
    }
    closedir(d);
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.num < b.num; });
    return out;
}

namespace {
bool exists(const std::string& p) { struct stat st; return !stat(p.c_str(), &st); }
bool isdir(const std::string& p) { struct stat st; return !stat(p.c_str(), &st) && S_ISDIR(st.st_mode); }

// An image named <base>.<ext>, or the first image inside the folder <base>.
std::string find_image(const std::string& base) {
    static const char* exts[] = {".cue", ".mds", ".iso", ".bin", ".img"};
    auto ext = [](std::string n) {
        auto d = n.rfind('.'); if (d == n.npos) return std::string();
        n = n.substr(d); for (auto& c : n) c = tolower((unsigned char)c); return n;
    };
    auto list = [](const std::string& d) {
        std::vector<std::string> v;
        if (DIR* h = opendir(d.c_str())) { while (auto* e = readdir(h)) if (e->d_name[0] != '.') v.push_back(e->d_name); closedir(h); }
        std::sort(v.begin(), v.end()); return v;
    };
    if (isdir(base)) {
        auto v = list(base);
        for (auto* x : exts) for (auto& n : v) if (ext(n) == x) return base + "/" + n;
        return "";
    }
    auto s = base.rfind('/');
    std::string d = s == base.npos ? "." : base.substr(0, s), stem = base.substr(s + 1);
    auto v = list(d);
    for (auto* x : exts) for (auto& n : v) if (ext(n) == x && n.substr(0, n.size() - 4) == stem) return d + "/" + n;
    return "";
}

std::string expand(const std::string& v, const std::string& root) {
    if (v.starts_with("~/")) return std::string(getenv("HOME") ?: "") + v.substr(1);
    return v.empty() || v[0] == '/' ? v : root + "/" + v;
}
}  // namespace

// A value from the untracked <root>/w98.local (KEY=VALUE lines).
std::string w98_local(const std::string& root, const std::string& key) {
    std::ifstream f(root + "/w98.local");
    std::string l, v;
    while (std::getline(f, l)) {
        while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
        if (l.starts_with(key + "=")) v = l.substr(key.size() + 1);
    }
    if (v.size() > 1 && (v[0] == '"' || v[0] == '\'') && v.back() == v[0]) v = v.substr(1, v.size() - 2);
    return v;
}

// A project tree has games/ next to its sources or its installed data.
bool w98_is_root(const std::string& p) {
    return isdir(p + "/games") && (isdir(p + "/data") || exists(p + "/src/games.h") || isdir(p + "/recipes"));
}

// W98_DISCS, then W98_DISCS in w98.local, then <root>/discs.
std::string w98_discs(const std::string& root) {
    if (const char* e = getenv("W98_DISCS"); e && *e) return e;
    std::string v = w98_local(root, "W98_DISCS");
    return v.empty() ? root + "/discs" : expand(v, root);
}

// disc=<name> without an extension stands for <name>.cue, <name>.iso, ... or an image inside the folder <name>.
std::string w98_disc(const std::string& dir, const std::string& disc) {
    std::string p = dir + "/" + disc;
    if (exists(p) && !isdir(p)) return p;
    std::string i = find_image(p);
    return i.empty() ? p : i;
}
