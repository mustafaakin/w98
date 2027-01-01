#include "deps.h"
#include "core.h"
#include <cstdlib>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <unordered_set>

bool g_deps;
static int fd = -1, quiet;
static std::unordered_set<std::string> seen;
const std::vector<Module*>& mod_list();
bool mod_is_builtin(const std::string& n);

DepsQuiet::DepsQuiet() { quiet++; }
DepsQuiet::~DepsQuiet() { quiet--; }

static std::string clean(std::string s) {
    for (auto& c : s) if (c == '\t' || c == '\n' || c == '\r' || !c) c = ' ';
    return s;
}
static std::string caller() { return cur && cur->in_api ? clean(cur->in_api) : "-"; }
static void emit(const std::string& l) {
    if (!seen.insert(lower(l)).second) return;
    std::string o = l + '\t' + caller() + '\n';
    write(fd, o.data(), o.size());
}
static void modules() {
    static size_t n; static Module* last;
    auto& l = mod_list();
    if (l.empty() || (l.size() == n && l.back() == last)) return;
    n = l.size(); last = l.back();
    for (auto* m : l) if (!m->builtin) emit("module\tload\t" + clean(m->path));
}

void deps_init() {
    const char* p = getenv("W98_DEPS");
    if (!p || !*p || fd >= 0) return;
    fd = open(p, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0644);
    if (fd < 0) { logf("cannot write %s", p); return; }
    g_deps = true;
    emit("game\t" + clean(cfg.id) + "\t" + clean(cfg.exe));
}

// Where a path lives: "base" (the installed data), "save" (created by the game) or "disc".
static const char* layer(const std::string& f) {
    if (f[0] == 'E') return "disc";
    std::string r = f.substr(0, 1) + f.substr(2);
    for (auto& c : r) if (c == '\\') c = '/';
    struct stat st;
    return stat((cfg.root + "/" + r).c_str(), &st) ? "save" : "base";
}
void deps_file(const char* op, const std::string& f) {
    if (quiet || f.size() < 3) return;
    modules();
    std::string k = std::string("file\t") + op + '\t' + clean(f);
    if (seen.count(lower(k))) return;
    seen.insert(lower(k));
    bool miss = !strcmp(op, "missing");
    if (miss && f[0] != 'C') return;
    if (f[0] == 'E' && strcmp(op, "read") && strcmp(op, "load")) return;
    std::string base = f.substr(f.rfind('\\') + 1);
    const char* l = miss ? "none" : layer(f);
    if (!miss && f[0] == 'C' && mod_is_builtin(base)) l = "builtin";
    std::string o = k + '\t' + l + '\t' + caller() + '\n';
    write(fd, o.data(), o.size());
}
void deps_reg(const char* op, const std::string& key, const std::string& name, unsigned type, const std::string& data) {
    if (quiet) return;
    modules();
    std::string k = std::string("reg\t") + op + '\t' + clean(key) + '\t' + clean(name);
    if (!seen.insert(lower(k)).second) return;
    static const char* h = "0123456789abcdef";
    std::string x; for (u8 c : data) { x += h[c >> 4]; x += h[c & 15]; }
    std::string o = k + '\t' + std::to_string(type) + '\t' + x + '\t' + caller() + '\n';
    write(fd, o.data(), o.size());
}
void deps_ini(const std::string& file, const std::string& sec, const std::string& key, bool found) {
    if (quiet) return;
    emit(std::string("ini\t") + (found ? "get" : "missing") + '\t' + clean(file) + '\t' + clean(sec) + '\t' + clean(key));
}
// Called by src/gdi/font.cpp for each face it picks.
void deps_font(const std::string& file, const std::string& family) {
    if (!g_deps) return;
    bool en = caller().starts_with("EnumFont");
    emit(std::string(en ? "font\tenum\t" : "font\tuse\t") + clean(file) + '\t' + clean(family));
}
