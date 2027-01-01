// Per-game renderer configuration applied to the save overlay before the guest starts.
// Keys in games/<id>.ini (relative paths are relative to the executable's directory):
//   ini.<n>=<file>|<section>|<key>|<value>   set a value in a game ini file (section may be empty)
//   copy.<n>=<src>|<dst>                     copy a game file into the overlay
#include "core.h"
#include "games.h"
#include <sstream>

namespace {

std::string trim(std::string s) {
    while (!s.empty() && isspace((u8)s.back())) s.pop_back();
    size_t i = 0;
    while (i < s.size() && isspace((u8)s[i])) i++;
    return s.substr(i);
}

void mkdirs(const std::string& file) {
    std::string f = vfs_full(file);
    for (size_t i = f.find('\\', 3); i != f.npos; i = f.find('\\', i + 1)) vfs_mkdir(f.substr(0, i));
}
void store(const std::string& file, const void* d, u32 n) {
    mkdirs(file);
    VFile* f = vfs_open(file, true, true, true);
    if (!f) { logf("gamecfg: cannot write %s", file.c_str()); return; }
    vfs_write(f, d, n);
    vfs_close(f);
}

void set_ini(const std::string& file, const std::string& sec, const std::string& key, const std::string& val) {
    std::vector<u8> d;
    vfs_load(file, d);
    std::string in(d.begin(), d.end()), nl = in.find("\r\n") != in.npos || in.empty() ? "\r\n" : "\n";
    std::vector<std::string> lines;
    std::istringstream ss(in);
    for (std::string l; std::getline(ss, l);) { if (!l.empty() && l.back() == '\r') l.pop_back(); lines.push_back(l); }
    bool inside = sec.empty(), seen = sec.empty(), done = false;
    size_t at = 0;
    for (size_t i = 0; i < lines.size(); i++) {
        std::string l = trim(lines[i]);
        if (!sec.empty() && l.size() > 1 && l[0] == '[') {
            inside = lower(trim(l.substr(1, l.find(']') - 1))) == lower(sec);
            if (inside) { seen = true; at = i + 1; }
            continue;
        }
        if (!inside) continue;
        if (!l.empty()) at = i + 1;
        size_t e = l.find('=');
        if (e != l.npos && lower(trim(l.substr(0, e))) == lower(key)) {
            if (trim(l.substr(e + 1)) == val) return;
            lines[i] = key + "=" + val; done = true; break;
        }
    }
    if (!done) {
        if (!seen) { lines.push_back("[" + sec + "]"); at = lines.size(); }
        lines.insert(lines.begin() + at, key + "=" + val);
    }
    std::string out;
    for (auto& l : lines) out += l + nl;
    store(file, out.data(), out.size());
}

}  // namespace

void gl_game_config() {
    if (!cfg.glide) return;
    for (auto& [k, v] : g_game.opt) if (k.starts_with("copy.")) {
        auto f = split_str(v, '|');
        std::vector<u8> d, o;
        if (f.size() != 2 || !vfs_load(f[0], d)) { logf("gamecfg: bad %s=%s", k.c_str(), v.c_str()); continue; }
        if (!vfs_load(f[1], o) || o != d) store(f[1], d.data(), d.size());
    }
    for (auto& [k, v] : g_game.opt) if (k.starts_with("ini.")) {
        auto f = split_str(v, '|');
        if (f.size() != 4) { logf("gamecfg: bad %s=%s", k.c_str(), v.c_str()); continue; }
        set_ini(f[0], f[1], f[2], f[3]);
    }
}
