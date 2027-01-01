#include "meta.h"
#include "zip.h"
#include <cctype>
#include <utility>

static std::string low(std::string s) { for (auto& c : s) c = char(tolower((unsigned char)c)); return s; }

std::string pack_clean_id(const std::string& s) {
    std::string o;
    for (unsigned char c : s) {
        if (c < 0x80 && (isalnum(c) || c == '_' || c == '-')) o += char(tolower(c));
        else if (!o.empty() && o.back() != '-') o += '-';
        if (o.size() >= 64) break;
    }
    while (!o.empty() && o.back() == '-') o.pop_back();
    return o;
}
std::string pack_id(const GameDef& g, const std::string& path) {
    std::string id = pack_clean_id(g.get("id"));
    if (!id.empty()) return id;
    std::string stem = path.substr(path.rfind('/') + 1);
    if (auto d = stem.rfind('.'); d != stem.npos && d) stem.resize(d);
    id = pack_clean_id(stem);
    return id.empty() ? "game" : id;
}
bool pack_prefix(const zip::Archive& a, std::string& prefix) {
    prefix.clear();
    if (a.find("game.ini")) return true;
    for (auto& e : a.entries()) {
        size_t s = e.name.find('/');
        if (s == e.name.npos || !s || low(e.name.substr(s + 1)) != "game.ini" || e.name.starts_with("__MACOSX")) continue;
        prefix = e.name.substr(0, s + 1);
        return true;
    }
    return false;
}

bool pack_meta(const std::string& path, PackMeta& m, std::string& err, bool art) {
    m = PackMeta();
    zip::Archive a;
    if (!a.open(path, err)) return false;
    std::string pre;
    if (!pack_prefix(a, pre)) { err = "this is not a game package (game.ini is missing)"; return false; }
    auto get = [&](const std::string& n, std::string& out, uint64_t lim) {
        auto* e = a.find(pre + n);
        return e && !e->dir && a.load(*e, out, lim);
    };
    if (!get("game.ini", m.ini, 1 << 20)) { err = "game.ini cannot be read"; return false; }
    if (m.ini.starts_with("\xef\xbb\xbf")) m.ini.erase(0, 3);
    m.def = game_parse("", m.ini);
    m.def.id = pack_id(m.def, path);
    bool dos = m.def.get("dos") == "1";
    if (dos && m.def.exe.empty()) m.def.exe = "C:\\";
    if (dos && m.def.disc.empty()) m.def.disc = m.def.get("doscd");
    if (m.def.exe.empty()) { err = "game.ini does not name an executable"; return false; }
    if (m.def.title.empty()) m.def.title = m.def.id;
    if (m.def.status.empty()) m.def.status = "playable";

    std::string lp = low(pre);
    bool exe = false;
    std::string want = low(m.def.exe);
    for (auto& c : want) if (c == '\\') c = '/';
    if (want.size() > 2 && want[1] == ':') want.erase(1, 1);
    if (dos) {  // the folder that becomes C:
        want.clear();
        std::string r = low(m.def.get("dosroot", "dos"));
        for (auto& c : r) if (c == '\\') c = '/';
        for (auto& s : split_str(r, '/')) if (!s.empty() && s != ".") want += s + "/";
        if (want.empty()) want = "dos/";
    }
    for (auto& e : a.entries()) {
        std::string n = low(e.name);
        if (e.dir || !n.starts_with(lp)) continue;
        m.files++; m.bytes += e.size;
        if (dos ? n.compare(lp.size(), want.size(), want) == 0 : n.compare(lp.size(), n.npos, want) == 0) exe = true;
    }
    if (dos && !exe) { err = "the DOS game folder " + want + " is missing from the package"; return false; }
    if (!exe && !want.starts_with("e/")) { err = "the executable " + m.def.exe + " is missing from the package"; return false; }
    if (art) for (auto [n, out] : {std::pair{"cover", &m.cover}, std::pair{"shot", &m.shot}})
        for (const char* x : {".jpg", ".jpeg", ".png"}) if (get(std::string("art/") + n + x, *out, 16 << 20)) break;
    if (art) get("models/ArtCNN_C4F16.onnx", m.model, 16 << 20);
    return true;
}
