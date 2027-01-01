#include "core.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fstream>
#include <sstream>
#include <set>
#include "pack/pack.h"
#include "pack/deps.h"

// ---------- disc ----------
struct IsoNode { std::string name; bool dir; u32 lba, size; std::vector<IsoNode> kids; };
struct Track { u32 start, len; bool audio; int fd; s64 foff; int ss; };  // foff: file offset of `start`
static int isofd = -1;
static int secsize = 2048, secoff = 0;
static IsoNode isoroot;
static std::vector<Track> tracks;
static std::string isolabel;
static u32 isoserial;

static void iso_read(u32 lba, u32 off, void* out, u32 n) {
    if (secsize == 2048) { pio_pread(isofd, out, n, (off_t)lba * 2048 + off); return; }
    u8* o = (u8*)out;
    while (n) {
        u32 s = lba + off / 2048, so = off % 2048, k = std::min(n, 2048 - so);
        pio_pread(isofd, o, k, (off_t)s * secsize + secoff + so);
        o += k; off += k; n -= k;
    }
}
static void iso_walk(IsoNode& d, bool joliet, int depth) {
    std::vector<u8> b(d.size);
    iso_read(d.lba, 0, b.data(), d.size);
    for (u32 i = 0; i < d.size;) {
        u8 l = b[i];
        if (!l) { i = (i / 2048 + 1) * 2048; continue; }
        u8* e = &b[i]; i += l;
        u8 nl = e[32];
        if (nl == 1 && e[33] <= 1) continue;
        if (e[25] & 4) continue;  // associated file (Mac resource fork) shares the real file's name
        IsoNode n;
        memcpy(&n.lba, e + 2, 4); memcpy(&n.size, e + 10, 4);
        n.dir = e[25] & 2;
        if (joliet) for (int k = 0; k + 1 < nl; k += 2) n.name += (char)e[34 + k];
        else n.name.assign((char*)e + 33, nl);
        auto sc = n.name.find(';'); if (sc != std::string::npos) n.name.resize(sc);
        if (!n.name.empty() && n.name.back() == '.') n.name.pop_back();
        if (n.dir && depth < 16) iso_walk(n, joliet, depth + 1);
        d.kids.push_back(std::move(n));
    }
}
static int open_img(const std::string& p, u64& size) {
    int fd = pio_open(p.c_str(), O_RDONLY);
    if (fd < 0) fatal("cannot open disc %s", p.c_str());
    struct stat st; pio_fstat(fd, &st); size = st.st_size; return fd;
}
static std::string ci_path(const std::string& dir, const std::string& name) {
    struct stat st; std::string p = dir + name;
    if (pack_disc_file(dir, name, p)) return p;
    if (!stat(p.c_str(), &st)) return p;
    if (DIR* d = opendir(dir.empty() ? "." : dir.c_str())) {
        while (auto* e = readdir(d)) if (lower(e->d_name) == lower(name)) { p = dir + e->d_name; break; }
        closedir(d);
    }
    return p;
}
static void iso_open(const std::string& path) {
    std::string dir = path.substr(0, path.rfind('/') + 1), lp = lower(path);
    u64 fsz = 0;
    if (lp.ends_with(".cue")) {
        PioStream f(path); if (!f) fatal("cannot open disc %s", path.c_str());
        std::string line; int fd = -1; u32 fbase = 0, fsecs = 0, gap = 0; int ss = 2352; bool first = true;
        auto finish = [&] {
            for (size_t i = 0; i < tracks.size(); i++) if (tracks[i].fd == fd && !tracks[i].len)
                tracks[i].len = (i + 1 < tracks.size() && tracks[i + 1].fd == fd ? tracks[i + 1].start : fbase + gap + fsecs) - tracks[i].start;
        };
        auto msf = [](const std::string& t) { int m = 0, s = 0, f = 0; sscanf(t.c_str(), "%d:%d:%d", &m, &s, &f); return u32((m * 60 + s) * 75 + f); };
        while (std::getline(f, line)) {
            std::istringstream s(line); std::string k; s >> k;
            if (k == "FILE") {
                if (fd >= 0) { finish(); fbase += fsecs + gap; gap = 0; }
                auto a = line.find('"'), b = line.rfind('"'); std::string n;
                if (a != line.npos && b > a) n = line.substr(a + 1, b - a - 1); else s >> n;
                fd = open_img(n[0] == '/' && !pack_inside(dir) ? n : ci_path(dir, n), fsz);
            } else if (k == "TRACK") {
                std::string n, m; s >> n >> m;
                ss = m.ends_with("2048") ? 2048 : 2352; fsecs = fsz / ss;
                if (first) { isofd = fd; secsize = ss; secoff = ss == 2048 ? 0 : m.starts_with("MODE2") ? 24 : 16; first = false; }
                tracks.push_back({0, 0, m == "AUDIO", fd, 0, ss});
            } else if (k == "PREGAP") { std::string t; s >> t; gap += msf(t); }
            else if (k == "INDEX") {
                int idx; std::string t; s >> idx >> t;
                if (idx == 1) { u32 o = msf(t); tracks.back().start = fbase + gap + o; tracks.back().foff = (s64)o * ss; }
            }
        }
        finish();
    } else if (lp.ends_with(".mds")) {
        PioStream f(path, std::ios::binary); std::vector<u8> d((std::istreambuf_iterator<char>(f)), {});
        if (d.size() < 0x58) fatal("bad mds %s", path.c_str());
        auto D = [&](u32 o) { u32 v; memcpy(&v, &d[o], 4); return v; };
        isofd = open_img(ci_path(dir, path.substr(dir.size(), path.size() - dir.size() - 4) + ".mdf"), fsz);
        u32 so = D(0x50), n = d[so + 0xa], to = D(so + 0x14); bool first = true;
        for (u32 i = 0; i < n; i++) {
            u32 b = to + i * 80; u8 mode = d[b], pt = d[b + 4];
            if (pt > 99) continue;
            u16 ss; memcpy(&ss, &d[b + 0x10], 2); u64 off; memcpy(&off, &d[b + 0x28], 8);
            u32 ex = D(b + 0xc);
            if (first) { secsize = ss; secoff = ss == 2048 ? 0 : (mode & 0xf) == 0xb || (mode & 0xf) == 0xc ? 24 : 16; first = false; }
            tracks.push_back({D(b + 0x24), D(ex + 4), (mode & 0xf) == 9, isofd, (s64)off, ss});
        }
    } else {
        isofd = open_img(path, fsz);
        u8 h[16] = {}; pio_pread(isofd, h, 16, 0);
        if (h[0] == 0 && h[1] == 0xff && h[10] == 0xff) { secsize = 2352; secoff = h[15] == 2 ? 24 : 16; }
        tracks.push_back({0, u32(fsz / secsize), false, isofd, 0, secsize});
    }
    u8 vd[2048], use[2048]; bool joliet = false;
    iso_read(16, 0, vd, 2048);
    if (memcmp(vd + 1, "CD001", 5)) fatal("not an ISO9660 image");
    memcpy(use, vd, 2048);
    isolabel.assign((char*)vd + 40, 32);
    while (!isolabel.empty() && isolabel.back() == ' ') isolabel.pop_back();
    for (int i = 0; i < 2048; i += 4) isoserial += (u32(vd[i]) << 24) | (vd[i + 1] << 16) | (vd[i + 2] << 8) | vd[i + 3];
    for (int s = 17; s < 32; s++) {
        iso_read(s, 0, vd, 2048);
        if (vd[0] == 255) break;
        if (vd[0] == 2 && vd[88] == '%') { memcpy(use, vd, 2048); joliet = true; }
    }
    if (joliet) {  // Windows CDFS reports the Joliet volume label, which keeps its mixed case
        std::string jl;
        for (int k = 40; k < 72 && (use[k] || use[k + 1]); k += 2) jl += (char)use[k + 1];
        while (!jl.empty() && jl.back() == ' ') jl.pop_back();
        if (!jl.empty()) isolabel = jl;
    }
    memcpy(&isoroot.lba, use + 158, 4); memcpy(&isoroot.size, use + 166, 4);
    isoroot.dir = true;
    iso_walk(isoroot, joliet, 0);
    logf("disc '%s' mounted as E: (%zu tracks)", isolabel.c_str(), tracks.size());
}
bool cd_present() { return isofd >= 0; }
std::string cd_label() { return isolabel; }
u32 cd_serial() { return isoserial; }
int cd_tracks() { return tracks.size(); }
bool cd_track(int n, u32& s, u32& l, bool& a) {
    if (n < 1 || n > (int)tracks.size()) return false;
    s = tracks[n - 1].start; l = tracks[n - 1].len; a = tracks[n - 1].audio; return true;
}
bool cd_read_audio(u32 lba, u32 count, void* out) {
    u8* o = (u8*)out; memset(o, 0, (size_t)count * 2352);
    while (count) {
        const Track* t = nullptr;
        for (auto& x : tracks) if (lba >= x.start && lba < x.start + x.len) t = &x;
        u32 n = 1;
        if (t) {
            n = std::min(count, t->start + t->len - lba);
            if (t->audio) for (u32 i = 0; i < n; i += t->ss == 2352 ? n : 1)
                pio_pread(t->fd, o + i * 2352, t->ss == 2352 ? (size_t)n * 2352 : 2352, t->foff + (s64)(lba - t->start + i) * t->ss);
        }
        o += n * 2352; lba += n; count -= n;
    }
    return true;
}
// Late mounting and sector access for the DOS MSCDEX driver (src/dos/dcd.cpp).
bool cd_mount(const std::string& path) {
    if (isofd >= 0) return true;
    struct stat st;
    if (!pio_stat(path, st)) return false;
    iso_open(path);
    return isofd >= 0;
}
void cd_read_data(u32 lba, u32 off, void* out, u32 n) {
    memset(out, 0, n);
    if (isofd >= 0) iso_read(lba, off, out, n);
}
// One 2352-byte sector. Returns false when the image only holds 2048-byte sectors (data then sits at +16).
bool cd_read_raw(u32 lba, void* out) {
    u8* o = (u8*)out; memset(o, 0, 2352);
    for (auto& t : tracks) if (lba >= t.start && lba < t.start + t.len) {
        if (t.ss >= 2352) { pio_pread(t.fd, o, 2352, t.foff + (s64)(lba - t.start) * t.ss); return true; }
        pio_pread(t.fd, o + 16, 2048, t.foff + (s64)(lba - t.start) * t.ss); return false;
    }
    return false;
}

// ---------- paths ----------
static std::string cwd = "D:\\";
static std::set<std::string> whiteouts;
const std::string& vfs_cwd() { return cwd; }
void vfs_chdir(const std::string& p) { cwd = vfs_full(p); }

std::string vfs_full(const std::string& in) {
    std::string p = in;
    for (auto& c : p) if (c == '/') c = '\\';
    if (p.rfind("\\\\?\\", 0) == 0) p = p.substr(4);
    std::string full;
    if (p.size() >= 2 && p[1] == ':') {
        char d = toupper(p[0]);
        if (p.size() > 2 && p[2] == '\\') full = p;
        else full = (d == cwd[0] ? cwd : std::string(1, d) + ":\\") + "\\" + p.substr(2);
    } else if (!p.empty() && p[0] == '\\') full = cwd.substr(0, 2) + p;
    else full = cwd + "\\" + p;
    std::vector<std::string> parts; std::string cur_;
    for (size_t i = 2; i <= full.size(); i++) {
        if (i == full.size() || full[i] == '\\') {
            if (cur_ == "..") { if (!parts.empty()) parts.pop_back(); }
            else if (!cur_.empty() && cur_ != ".") {
                while (cur_.size() > 1 && cur_.back() == ' ') cur_.pop_back();
                if (cur_.size() > 1 && cur_.back() == '.') cur_.pop_back();
                parts.push_back(cur_);
            }
            cur_.clear();
        } else cur_ += full[i];
    }
    std::string r; r += (char)toupper(full[0]); r += ":\\";
    for (size_t i = 0; i < parts.size(); i++) { if (i) r += '\\'; r += parts[i]; }
    return r;
}
static std::string rel(const std::string& full) {
    std::string r = full.substr(0, 1) + full.substr(2);
    for (auto& c : r) if (c == '\\') c = '/';
    if (r.back() == '/') r.pop_back();
    return r;
}
static bool hstat(const std::string& p, struct stat& st) { return pio_stat(p, st); }
// iOS volumes are case-sensitive: resolve each component against the real directory listing.
static bool case_sensitive;
static std::unordered_map<std::string, std::unordered_map<std::string, std::string>> dircache;
static std::string resolve_ci(const std::string& base, const std::string& r) {
    std::string out = base;
    if (!case_sensitive) return out + "/" + r;
    struct stat st;
    if (hstat(base + "/" + r, st)) return base + "/" + r;
    for (size_t i = 0; i <= r.size();) {
        size_t j = r.find('/', i); if (j == r.npos) j = r.size();
        std::string part = r.substr(i, j - i);
        auto it = dircache.find(out);
        if (it == dircache.end()) {
            auto& m = dircache[out];
            if (DIR* d = opendir(out.c_str())) { while (auto* e = readdir(d)) m[lower(e->d_name)] = e->d_name; closedir(d); }
            it = dircache.find(out);
        }
        auto f = it->second.find(lower(part));
        if (f == it->second.end()) return out + "/" + r.substr(i);
        out += "/" + f->second; i = j + 1;
    }
    return out;
}
static std::string lowerp(const std::string& f) { return g_pack ? pack_path(rel(f)) : resolve_ci(cfg.root, rel(f)); }
static std::string upperp(const std::string& f) { return resolve_ci(cfg.savedir, rel(f)); }
static void mkdirs(const std::string& p) {
    for (size_t i = 1; i <= p.size(); i++)
        if (i == p.size() || p[i] == '/') mkdir(p.substr(0, i).c_str(), 0755);
}
static void mkparent(const std::string& p) { mkdirs(p.substr(0, p.rfind('/'))); }
static IsoNode* iso_find(const std::string& f) {
    if (isofd < 0) return nullptr;
    IsoNode* n = &isoroot; size_t i = 3;
    while (i < f.size()) {
        size_t j = f.find('\\', i); if (j == std::string::npos) j = f.size();
        std::string part = lower(f.substr(i, j - i)); IsoNode* nx = nullptr;
        for (auto& k : n->kids) if (lower(k.name) == part) { nx = &k; break; }
        if (!nx) return nullptr;
        n = nx; i = j + 1;
    }
    return n;
}
static std::string host_find(const std::string& f) {
    struct stat st;
    if (whiteouts.count(lower(f))) return "";
    std::string u = upperp(f); if (hstat(u, st)) return u;
    std::string l = lowerp(f); if (hstat(l, st)) return l;
    return "";
}
void vfs_init() {
    deps_init();
    mkdirs(cfg.savedir + "/C/WINDOWS/TEMP");
    mkdirs(cfg.savedir + "/C/WINDOWS/SYSTEM");
    mkdirs(cfg.savedir + "/D");
    struct stat st; case_sensitive = !hstat(cfg.savedir + "/d", st) || getenv("W98_CI");
    if (!cfg.iso.empty()) iso_open(cfg.iso);
}
// The DOS null device, reachable from any directory.
bool vfs_is_nul(const std::string& p) {
    std::string n = lower(p.substr(p.find_last_of("\\/:") == p.npos ? 0 : p.find_last_of("\\/") + 1));
    if (n.size() > 2 && n[1] == ':') n = n.substr(2);
    while (!n.empty() && (n.back() == ':' || n.back() == ' ')) n.pop_back();
    return n == "nul";
}
static bool vfs_stat_(const std::string& p, VEntry& e);
bool vfs_stat(const std::string& p, VEntry& e) {
    bool ok = vfs_stat_(p, e);
    if (g_deps) deps_file(!ok ? "missing" : e.dir ? "dir" : "stat", vfs_full(p));
    return ok;
}
static bool vfs_stat_(const std::string& p, VEntry& e) {
    std::string f = vfs_full(p);
    e.name = f.substr(f.rfind('\\') + 1);
    if (vfs_is_nul(p)) { e.dir = false; e.size = 0; e.mtime = 900000000; return true; }
    if (f[0] == 'E') {
        auto* n = iso_find(f); if (!n) return false;
        e.name = n->name; e.dir = n->dir; e.size = n->dir ? 0 : n->size; e.mtime = 900000000; return true;
    }
    if (f[0] != 'C' && f[0] != 'D') return false;
    std::string h = host_find(f); struct stat st;
    if (h.empty() || !hstat(h, st)) return false;
    e.dir = S_ISDIR(st.st_mode); e.size = e.dir ? 0 : st.st_size; e.mtime = st.st_mtime; return true;
}
std::vector<VEntry> vfs_list(const std::string& dir) {
    std::string f = vfs_full(dir); std::vector<VEntry> out;
    if (f[0] == 'E') {
        if (auto* n = iso_find(f)) for (auto& k : n->kids) out.push_back({k.name, k.dir, k.dir ? 0 : k.size, 900000000});
        return out;
    }
    std::set<std::string> seen;
    DEPS_FILE("list", f); DepsQuiet q;
    for (auto& h : {upperp(f), lowerp(f)}) {
        for (auto& n : pio_list(h)) {
            if (n[0] == '.') continue;
            if (!seen.insert(lower(n)).second) continue;
            VEntry e; if (vfs_stat(f + "\\" + n, e)) { e.name = n; out.push_back(e); }
        }
    }
    return out;
}

struct VFile { int fd = -1; IsoNode* iso = nullptr; s64 pos = 0; bool w = false; std::string lazy; bool nul = false; };

static void copy_up(const std::string& f) {
    struct stat st; std::string u = upperp(f);
    if (hstat(u, st)) return;
    mkparent(u);
    int a = pio_open(lowerp(f).c_str(), O_RDONLY), b = open(u.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    char buf[65536]; ssize_t n;
    while (a >= 0 && (n = pio_read(a, buf, sizeof buf)) > 0) write(b, buf, n);
    if (a >= 0) pio_close(a); close(b);
}
// Large archives opened read-write are copied into the overlay only when something is written.
static std::set<VFile*> lazy_files;
static void settle(const std::string& f) {
    if (lazy_files.empty()) return;
    std::string k = lower(f);
    for (auto it = lazy_files.begin(); it != lazy_files.end();) {
        VFile* v = *it;
        if (lower(v->lazy) != k) { ++it; continue; }
        copy_up(v->lazy); dircache.clear();
        int fd = open(upperp(v->lazy).c_str(), O_RDWR);
        if (fd >= 0) { pio_close(v->fd); v->fd = fd; } else v->w = false;
        v->lazy.clear(); it = lazy_files.erase(it);
    }
}
// Files opened so far, recorded only while a script uses `waitfile`.
std::set<std::string>* g_vfs_seen;
void (*g_vfs_watch)(const std::string& path);  // src/gl/padmap.cpp: per-scene gamepad mappings
VFile* vfs_open(const std::string& p, bool w, bool create, bool trunc) {
    std::string f = vfs_full(p);
    if (g_vfs_watch) g_vfs_watch(f);
    if (g_vfs_seen) g_vfs_seen->insert(lower(f));
    if (vfs_is_nul(p)) { auto* v = new VFile; v->nul = v->w = true; return v; }
    if (f[0] == 'E') {
        auto* n = iso_find(f);
        if (!n || n->dir || create || w) return nullptr;
        DEPS_FILE("read", f);
        auto* v = new VFile; v->iso = n; return v;
    }
    if (f[0] != 'C' && f[0] != 'D') return nullptr;
    std::string h = host_find(f); struct stat st;
    if (!h.empty() && hstat(h, st) && S_ISDIR(st.st_mode)) return nullptr;
    DEPS_FILE(h.empty() ? (create ? "create" : "missing") : trunc ? "replace" : w ? "write" : "read", f);
    if (h.empty()) {
        if (!create) return nullptr;
        VEntry e; if (!vfs_stat(f.substr(0, f.rfind('\\') + 1), e)) return nullptr;
        h = upperp(f); mkparent(h); whiteouts.erase(lower(f));
        w = true;
    } else if (w && !trunc && st.st_size >= (8 << 20) && h == lowerp(f)) {
        int fd = pio_open(h.c_str(), O_RDONLY);
        if (fd < 0) return nullptr;
        auto* v = new VFile; v->fd = fd; v->w = true; v->lazy = f; lazy_files.insert(v); return v;
    } else if (w || trunc) {
        settle(f);
        if (trunc) { h = upperp(f); mkparent(h); } else { copy_up(f); h = upperp(f); }
        w = true;
    }
    if (w) dircache.clear();
    int fd = pio_open(h.c_str(), w ? (O_RDWR | O_CREAT | (trunc ? O_TRUNC : 0)) : O_RDONLY, 0644);
    if (fd < 0) return nullptr;
    auto* v = new VFile; v->fd = fd; v->w = w; return v;
}
VFile* vfs_dup(VFile* f) { auto* v = new VFile(*f); if (f->fd >= 0) v->fd = pio_dup(f->fd); if (!v->lazy.empty()) lazy_files.insert(v); return v; }
s64 vfs_size(VFile* f) { if (f->nul) return 0; if (f->iso) return f->iso->size; struct stat st; pio_fstat(f->fd, &st); return st.st_size; }
static s64 vfs_read_(VFile* f, void* b, u32 n);
s64 vfs_read(VFile* f, void* b, u32 n) {
    s64 r = vfs_read_(f, b, n);
    u8* p = (u8*)b;
    if (r > 0 && p >= MEM && p < MEM + (1ull << 31)) cpu_invalidate(u32(p - MEM), u32(r));
    return r;
}
static s64 vfs_read_(VFile* f, void* b, u32 n) {
    if (f->nul) return 0;
    if (f->iso) {
        s64 left = (s64)f->iso->size - f->pos; if (left <= 0) return 0;
        if (n > left) n = left;
        iso_read(f->iso->lba, f->pos, b, n); f->pos += n; return n;
    }
    ssize_t r = pio_pread(f->fd, b, n, f->pos); if (r < 0) return 0; f->pos += r; return r;
}
s64 vfs_write(VFile* f, const void* b, u32 n) {
    if (f->nul) return n;
    if (!f->lazy.empty()) settle(std::string(f->lazy));
    if (!f->w) return -1;
    ssize_t r = pwrite(f->fd, b, n, f->pos); if (r < 0) return -1; f->pos += r; return r;
}
s64 vfs_seek(VFile* f, s64 o, int wh) {
    s64 n = wh == 0 ? o : wh == 1 ? f->pos + o : vfs_size(f) + o;
    if (n < 0) return -1; return f->pos = n;
}
void vfs_trunc(VFile* f) { if (f->nul) return; if (!f->lazy.empty()) settle(std::string(f->lazy)); if (f->w) ftruncate(f->fd, f->pos); }
void vfs_close(VFile* f) { if (!f) return; if (!f->lazy.empty()) lazy_files.erase(f); if (f->fd >= 0) pio_close(f->fd); delete f; }
bool vfs_load(const std::string& p, std::vector<u8>& out) {
    VFile* f = vfs_open(p); if (!f) return false;
    if (g_deps) deps_file("load", vfs_full(p));
    out.resize(vfs_size(f)); vfs_read(f, out.data(), out.size()); vfs_close(f); return true;
}
bool vfs_mkdir(const std::string& p) {
    std::string f = vfs_full(p); VEntry e;
    if (vfs_stat(f, e) || f[0] == 'E') return false;
    whiteouts.erase(lower(f)); mkdirs(upperp(f)); dircache.clear(); return true;
}
bool vfs_delete(const std::string& p) {
    if (vfs_is_nul(p)) return false;
    std::string f = vfs_full(p); VEntry e;
    if (f[0] == 'E' || !vfs_stat(f, e)) return false;
    DEPS_FILE("delete", f);
    settle(f);
    unlink(upperp(f).c_str()); dircache.clear();
    struct stat st; if (hstat(lowerp(f), st)) whiteouts.insert(lower(f));
    return true;
}
bool vfs_move(const std::string& a, const std::string& b) {
    if (vfs_is_nul(a) || vfs_is_nul(b)) return false;
    std::string fa = vfs_full(a), fb = vfs_full(b); VEntry e;
    if (!vfs_stat(fa, e) || vfs_stat(fb, e)) return false;
    settle(fa); copy_up(fa); mkparent(upperp(fb));
    rename(upperp(fa).c_str(), upperp(fb).c_str()); dircache.clear();
    whiteouts.erase(lower(fb));
    struct stat st; if (hstat(lowerp(fa), st)) whiteouts.insert(lower(fa));
    return true;
}
bool vfs_rmdir(const std::string& p) {
    std::string f = vfs_full(p); VEntry e;
    if (f[0] == 'E' || f.size() <= 3 || !vfs_stat(f, e) || !e.dir || !vfs_list(f).empty()) return false;
    rmdir(upperp(f).c_str()); dircache.clear();
    struct stat st; if (hstat(lowerp(f), st)) whiteouts.insert(lower(f));
    return true;
}
#include <utime.h>
void vfs_set_mtime(const std::string& p, u64 t) {
    std::string f = vfs_full(p); struct stat st; std::string u = upperp(f);
    if (f[0] == 'E' || !hstat(u, st)) return;
    utimbuf b{(time_t)t, (time_t)t}; utime(u.c_str(), &b);
}
