#include "pack.h"
#include "meta.h"
#include "zip.h"
#include "core.h"
#include "games.h"
#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>

bool g_pack;

namespace {

const std::string ROOT = "//w98pack/";
constexpr int FD0 = 0x40000000;
constexpr u64 MEM_ENTRY = 16 << 20;   // larger deflated entries are inflated to a scratch file
constexpr u64 MEM_CACHE = 48 << 20;   // inflated entries kept after their last handle closes

struct Blob {
    std::string mem;
    int fd = -1;  // scratch file
    int refs = 0;
    u64 used = 0;
};
struct Node {
    std::string name;
    bool dir = false;
    const zip::Entry* e = nullptr;
    s64 mtime = 900000000;
    std::vector<Node*> kids;
    std::unordered_map<std::string, Node*> idx;
    std::unique_ptr<Blob> blob;
};
struct Handle { Node* n; s64 pos = 0; };

zip::Archive arc;
std::deque<Node> nodes;
Node* top;
std::string registry;
std::vector<std::unique_ptr<Handle>> handles;
u64 cached, tick;

Node* add(Node* d, const std::string& name, bool dir) {
    std::string k = lower(name);
    if (auto it = d->idx.find(k); it != d->idx.end()) return it->second;
    nodes.emplace_back();
    Node* n = &nodes.back();
    n->name = name; n->dir = dir;
    d->idx[k] = n; d->kids.push_back(n);
    return n;
}
std::vector<std::string> parts(const std::string& p) {
    std::vector<std::string> v;
    for (auto& s : split_str(p, '/')) if (!s.empty() && s != ".") v.push_back(s);
    return v;
}
Node* find(const std::string& rel) {
    Node* n = top;
    for (auto& s : parts(rel)) {
        if (!n->dir) return nullptr;
        auto it = n->idx.find(lower(s));
        if (it == n->idx.end()) return nullptr;
        n = it->second;
    }
    return n;
}
bool inside(const char* p) { return g_pack && !strncmp(p, ROOT.c_str(), ROOT.size()); }
Node* lookup(const char* p) { return find(p + ROOT.size()); }

// Guest paths are Windows-1252; zip tools write UTF-8. Anything that is not valid UTF-8 is kept as is.
std::string to_guest(const std::string& s) {
    static const u16 hi[32] = {0x20ac, 0x81, 0x201a, 0x192, 0x201e, 0x2026, 0x2020, 0x2021, 0x2c6, 0x2030, 0x160, 0x2039, 0x152, 0x8d, 0x17d, 0x8f,
                               0x90, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014, 0x2dc, 0x2122, 0x161, 0x203a, 0x153, 0x9d, 0x17e, 0x178};
    std::string o;
    for (size_t i = 0; i < s.size();) {
        u8 c = s[i];
        if (c < 0x80) { o += char(c); i++; continue; }
        int n = c >= 0xc2 && c < 0xe0 ? 1 : c >= 0xe0 && c < 0xf0 ? 2 : c >= 0xf0 && c < 0xf5 ? 3 : -1;
        if (n < 0 || i + n >= s.size()) return s;
        u32 cp = c & (0x3f >> n);
        for (int k = 1; k <= n; k++) { u8 x = s[i + k]; if ((x & 0xc0) != 0x80) return s; cp = cp << 6 | (x & 0x3f); }
        i += n + 1;
        char r = '?';
        if (cp >= 0xa0 && cp < 0x100) r = char(cp);
        else for (int k = 0; k < 32; k++) if (hi[k] == cp) r = char(0x80 + k);
        o += r;
    }
    return o;
}

void mkdirs(const std::string& p) {
    for (size_t i = 1; i <= p.size(); i++) if (i == p.size() || p[i] == '/') mkdir(p.substr(0, i).c_str(), 0755);
}
bool isdir(const std::string& p) { struct stat st; return !stat(p.c_str(), &st) && S_ISDIR(st.st_mode); }

int scratch() {
    const char* t = getenv("TMPDIR");
    for (std::string d : {std::string(t && *t ? t : "/tmp"), cfg.savedir}) {
        std::string p = d + "/w98pack.XXXXXX";
        int fd = mkstemp(p.data());
        if (fd >= 0) { unlink(p.c_str()); fcntl(fd, F_SETFD, FD_CLOEXEC); return fd; }
    }
    return -1;
}
void trim_cache() {
    while (cached > MEM_CACHE) {
        Node* v = nullptr;
        for (auto& n : nodes) if (n.blob && n.blob->fd < 0 && !n.blob->refs && (!v || n.blob->used < v->blob->used)) v = &n;
        if (!v) return;
        cached -= v->blob->mem.size(); v->blob.reset();
    }
}
Blob* inflate_node(Node* n) {
    if (n->blob) { n->blob->used = ++tick; return n->blob.get(); }
    auto b = std::make_unique<Blob>();
    bool ok;
    if (n->e->size <= MEM_ENTRY) {
        ok = arc.load(*n->e, b->mem, MEM_ENTRY);
        cached += b->mem.size();
    } else {
        logf("package: inflating %s (%llu MB) to a scratch file; store large files uncompressed", n->e->name.c_str(), (unsigned long long)(n->e->size >> 20));
        b->fd = scratch();
        ok = b->fd >= 0 && arc.extract(*n->e, [&](const void* d, size_t k) { return write(b->fd, d, k) == ssize_t(k); });
        if (!ok && b->fd >= 0) close(b->fd);
    }
    if (!ok) { logf("package: cannot read %s (damaged or unsupported compression)", n->e->name.c_str()); return nullptr; }
    b->used = ++tick;
    n->blob = std::move(b);
    return n->blob.get();
}
int new_handle(Node* n) {
    if (!n || n->dir) { errno = n ? EISDIR : ENOENT; return -1; }
    if (n->e->method || (n->e->flags & 1)) { Blob* b = inflate_node(n); if (!b) { errno = EIO; return -1; } b->refs++; trim_cache(); }
    else if (arc.offset(*n->e) < 0) { errno = EIO; return -1; }
    size_t i = 0;
    while (i < handles.size() && handles[i]) i++;
    if (i == handles.size()) handles.emplace_back();
    handles[i] = std::make_unique<Handle>(Handle{n, 0});
    return FD0 + int(i);
}
Handle* handle(int fd) {
    size_t i = size_t(fd - FD0);
    return fd >= FD0 && i < handles.size() ? handles[i].get() : nullptr;
}
void fill(Node* n, struct stat& st) {
    memset(&st, 0, sizeof st);
    st.st_mode = n->dir ? (S_IFDIR | 0755) : (S_IFREG | 0644);
    st.st_size = n->dir ? 0 : off_t(n->e->size);
    st.st_mtime = st.st_ctime = st.st_atime = n->mtime;
    st.st_nlink = 1;
}
ssize_t pread_node(Node* n, void* b, size_t k, off_t off) {
    if (off < 0) return -1;
    u64 size = n->e->size;
    if (u64(off) >= size) return 0;
    k = std::min<u64>(k, size - off);
    if (!n->blob) return arc.read(*n->e, b, k, off);
    if (n->blob->fd >= 0) return zip::pread_all(n->blob->fd, b, k, off) ? ssize_t(k) : -1;
    memcpy(b, n->blob->mem.data() + off, k);
    return k;
}
bool text(const std::string& rel, std::string& out) {
    Node* n = find(rel);
    return n && !n->dir && arc.load(*n->e, out, 64 << 20);
}

// The disc named by game.ini, or the first plausible image under disc/.
std::string find_disc(const std::string& want) {
    std::string w = want;
    std::replace(w.begin(), w.end(), '\\', '/');
    if (!w.empty()) {
        for (std::string c : {w, "disc/" + w, "disc/" + w.substr(w.rfind('/') + 1)}) {
            Node* n = find(to_guest(c));
            if (n && !n->dir) return ROOT + to_guest(c);
        }
        logf("package: disc %s not found inside the package", want.c_str());
    }
    Node* d = find("disc");
    if (!d || !d->dir) return "";
    for (const char* ext : {".cue", ".mds", ".iso", ".bin", ".img"})
        for (auto* k : d->kids) if (!k->dir && lower(k->name).ends_with(ext)) return ROOT + "disc/" + k->name;
    return "";
}

}  // namespace

bool pack_is(const std::string& a) {
    if (a.empty()) return false;
    if (lower(a).ends_with(".w98")) return true;
    struct stat st;
    return a.find('/') != a.npos && !stat(a.c_str(), &st) && S_ISREG(st.st_mode);
}

void pack_mount(const std::string& path, const std::string& root, std::string& shotdir) {
    std::string err;
    if (!arc.open(path, err)) fatal("%s: %s", path.c_str(), err.c_str());
    // Accept archives whose contents sit inside one wrapping folder.
    std::string prefix;
    if (!pack_prefix(arc, prefix)) fatal("%s is not a game package (no game.ini)", path.c_str());
    if (!prefix.empty()) prefix = lower(to_guest(prefix.substr(0, prefix.size() - 1)));
    nodes.emplace_back(); top = &nodes.back(); top->dir = true;
    for (auto& e : arc.entries()) {
        auto v = parts(to_guest(e.name));
        if (!prefix.empty()) { if (v.empty() || lower(v[0]) != prefix) continue; v.erase(v.begin()); }
        if (v.empty()) continue;
        bool bad = v[0] == "__MACOSX" || v.back().starts_with("._") || v.back() == ".DS_Store";
        for (auto& s : v) if (s == ".." || s.find('\0') != s.npos) bad = true;
        if (!bad && !e.dir && ((e.flags & 1) || (e.method != 0 && e.method != 8))) {
            logf("package: skipping %s (%s)", e.name.c_str(), e.flags & 1 ? "encrypted" : "unsupported compression");
            continue;
        }
        if (bad) continue;
        Node* n = top;
        for (size_t i = 0; i < v.size() && n->dir; i++) n = add(n, v[i], i + 1 < v.size() || e.dir);
        if (n->dir) { if (e.dir) n->mtime = e.mtime; }
        else if (!n->e && !e.dir) { n->e = &e; n->mtime = e.mtime; }
    }
    add(top, "C", true); add(top, "D", true);

    std::string ini;
    if (!text("game.ini", ini)) fatal("%s: cannot read game.ini", path.c_str());
    if (ini.starts_with("\xef\xbb\xbf")) ini.erase(0, 3);
    GameDef g = game_parse("", ini);
    g.id = pack_id(g, path);
    bool dos = g.get("dos") == "1";
    if (dos && g.exe.empty()) g.exe = "C:\\";
    if (g.exe.empty() && cfg.exe.empty()) fatal("%s: game.ini has no exe=", path.c_str());
    if (g.title.empty()) g.title = g.id;
    if (g.status.empty()) g.status = "playable";
    if (find("registry.tsv") && !text("registry.tsv", registry)) fatal("%s: cannot read registry.tsv", path.c_str());
    g_pack = true;

    if (cfg.iso.empty() && dos && !g.get("doscd").empty()) {
        std::string c = g.get("doscd"); std::replace(c.begin(), c.end(), '\\', '/');
        Node* n = find(to_guest(c));
        if (n && n->dir) g.opt["doscd"] = to_guest(c);   // a folder served as the CD
        else cfg.iso = find_disc(c);
    } else if (cfg.iso.empty()) cfg.iso = find_disc(g.disc);
    g.disc.clear();  // never fall back to a disc outside the package
    g_game = g;

    bool home = w98_is_root(root);
    std::string base = home ? root + "/saves/packages" : std::string(getenv("HOME") ?: ".") + "/Library/Application Support/w98/saves";
    if (cfg.savedir.empty()) cfg.savedir = base + "/" + g.id;
    if (!home && shotdir == root + "/shots") {
        cfg.root = std::string(getenv("HOME") ?: ".") + "/Library/Application Support/w98/data";
        shotdir = cfg.root.substr(0, cfg.root.rfind('/')) + "/shots";
    }
    mkdirs(cfg.savedir);
    logf("package %s: %zu entries", path.c_str(), arc.entries().size());
}

const std::string& pack_registry() { return registry; }

void pack_close() {
    handles.clear();
    for (auto& n : nodes) if (n.blob && n.blob->fd >= 0) close(n.blob->fd);
    nodes.clear(); cached = 0;
    arc.close();
    g_pack = false;
}

std::string pack_path(const std::string& rel) { return ROOT + rel; }
bool pack_inside(const std::string& p) { return inside(p.c_str()); }

bool pack_disc_file(const std::string& dir, const std::string& name, std::string& out) {
    if (!inside(dir.c_str())) return false;
    std::string n = name;
    std::replace(n.begin(), n.end(), '\\', '/');
    std::string base = n.substr(n.rfind('/') + 1);
    for (std::string c : {dir + n, dir + base, dir + to_guest(base)})
        if (Node* f = lookup(c.c_str()); f && !f->dir) { out = c; return true; }
    out = dir + base;
    return true;
}

bool pio_stat(const std::string& p, struct stat& st) {
    if (!inside(p.c_str())) return stat(p.c_str(), &st) == 0;
    Node* n = lookup(p.c_str());
    if (!n) return false;
    fill(n, st); return true;
}
int pio_open(const char* p, int flags, int mode) {
    if (!inside(p)) return open(p, flags, mode);
    if (flags & (O_WRONLY | O_RDWR)) { errno = EROFS; return -1; }
    return new_handle(lookup(p));
}
ssize_t pio_pread(int fd, void* b, size_t n, off_t off) {
    if (fd < FD0) return pread(fd, b, n, off);
    Handle* h = handle(fd);
    return h ? pread_node(h->n, b, n, off) : -1;
}
ssize_t pio_read(int fd, void* b, size_t n) {
    if (fd < FD0) return read(fd, b, n);
    Handle* h = handle(fd);
    if (!h) return -1;
    ssize_t r = pread_node(h->n, b, n, h->pos);
    if (r > 0) h->pos += r;
    return r;
}
off_t pio_seek(int fd, off_t off, int wh) {
    if (fd < FD0) return lseek(fd, off, wh);
    Handle* h = handle(fd);
    if (!h) return -1;
    s64 n = wh == SEEK_SET ? off : wh == SEEK_CUR ? h->pos + off : s64(h->n->e->size) + off;
    if (n < 0) { errno = EINVAL; return -1; }
    return h->pos = n;
}
int pio_fstat(int fd, struct stat* st) {
    if (fd < FD0) return fstat(fd, st);
    Handle* h = handle(fd);
    if (!h) return -1;
    fill(h->n, *st); return 0;
}
int pio_dup(int fd) {
    if (fd < FD0) return dup(fd);
    Handle* h = handle(fd);
    if (!h) return -1;
    s64 pos = h->pos; int d = new_handle(h->n);
    if (d >= 0) handle(d)->pos = pos;
    return d;
}
int pio_close(int fd) {
    if (fd < FD0) return close(fd);
    Handle* h = handle(fd);
    if (!h) return -1;
    if (h->n->blob) h->n->blob->refs--;
    handles[fd - FD0].reset();
    trim_cache();
    return 0;
}
std::vector<std::string> pio_list(const std::string& dir) {
    std::vector<std::string> v;
    if (inside(dir.c_str())) {
        if (Node* n = lookup(dir.c_str()); n && n->dir) for (auto* k : n->kids) v.push_back(k->name);
    } else if (DIR* d = opendir(dir.c_str())) {
        while (auto* e = readdir(d)) v.push_back(e->d_name);
        closedir(d);
    }
    return v;
}

PioStream::PioStream(const std::string& path, std::ios::openmode) : std::istream(nullptr) {
    rdbuf(&buf_);
    struct stat st;
    int fd = pio_open(path.c_str(), O_RDONLY);
    if (fd < 0) { setstate(failbit); return; }
    std::string s;
    if (!pio_fstat(fd, &st) && S_ISREG(st.st_mode) && st.st_size < (64 << 20)) {
        s.resize(st.st_size);
        if (!s.empty() && pio_pread(fd, s.data(), s.size(), 0) != ssize_t(s.size())) s.clear();
    }
    pio_close(fd);
    buf_.str(s);
}
