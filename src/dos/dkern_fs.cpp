// Drives, path canonicalization, 8.3 names and the copy-on-write host drive.
#include "dkern.h"
#include "pack/pack.h"
#include <dirent.h>
#include <fcntl.h>
#include <fstream>
#include <regex>
#include <sys/stat.h>
#include <unistd.h>

extern std::set<std::string>* g_vfs_seen;
extern void (*g_vfs_watch)(const std::string& path);
void dos_file_seen(const std::string& path);
__attribute__((weak)) void dos_file_seen(const std::string&) {}  // overridden by the iOS bridge

namespace dos {

int cur_drive = 2;
static std::shared_ptr<DDrive> drives[26];
static std::string cwds[26];

void drive_mount(int d, std::shared_ptr<DDrive> drv) {
    if (d < 0 || d >= 26) return;
    drives[d] = std::move(drv); cwds[d].clear();
    cds_sync();
}
DDrive* drive_get(int d) { return d >= 0 && d < 26 ? drives[d].get() : nullptr; }
std::string drive_cwd(int d) { return d >= 0 && d < 26 ? cwds[d] : ""; }

void dos_datetime(s64 t, u16& date, u16& time) {
    time_t tt = t; tm m; local_tm(&tt, &m);
    int y = std::clamp(m.tm_year - 80, 0, 127);
    date = y << 9 | (m.tm_mon + 1) << 5 | m.tm_mday;
    time = m.tm_hour << 11 | m.tm_min << 5 | m.tm_sec / 2;
}

std::string dir_of(const std::string& p) { size_t i = p.rfind('\\'); return i == p.npos ? "" : p.substr(0, i); }
std::string base_of(const std::string& p) { size_t i = p.rfind('\\'); return i == p.npos ? p : p.substr(i + 1); }
std::string join(const std::string& a, const std::string& b) { return a.empty() ? b : b.empty() ? a : a + "\\" + b; }

std::string to_fcb(const std::string& n, bool wild) {
    std::string f(11, ' ');
    if (n == "." || n == "..") { f.replace(0, n.size(), n); return f; }
    size_t dot = n.find('.');
    auto fill = [&](const std::string& s, int at, int len) {
        for (int i = 0; i < len && i < int(s.size()); i++) {
            if (s[i] == '*') { for (; i < len; i++) f[at + i] = '?'; break; }
            f[at + i] = toupper((u8)s[i]);
        }
    };
    fill(n.substr(0, dot), 0, 8);
    if (dot != n.npos) fill(n.substr(dot + 1), 8, 3);
    return f;
}
std::string from_fcb(const std::string& f) {
    auto tr = [](std::string s) { while (!s.empty() && (s.back() == ' ' || !s.back())) s.pop_back(); return s; };
    std::string a = tr(f.substr(0, 8)), b = tr(f.substr(8, 3));
    return b.empty() ? a : a + "." + b;
}
bool fcb_match(const std::string& pat, const std::string& name) {
    for (int i = 0; i < 11; i++) if (pat[i] != '?' && pat[i] != name[i]) return false;
    return true;
}
static std::string short83(const std::string& n) {
    if (n.find_first_of("*?") != n.npos) return upper(n);
    return from_fcb(to_fcb(n));
}

bool canon(const std::string& in, DPath& out) {
    std::string s = in;
    for (auto& c : s) if (c == '/') c = '\\';
    while (!s.empty() && s[0] == ' ') s.erase(0, 1);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    int d = cur_drive;
    if (s.size() >= 2 && s[1] == ':') { d = toupper((u8)s[0]) - 'A'; s = s.substr(2); }
    if (!drive_get(d)) return false;
    std::vector<std::string> parts;
    if (s.empty() || s[0] != '\\') parts = split_str(cwds[d], '\\');
    for (auto& c : split_str(s, '\\')) {
        if (c.empty() || c == ".") continue;
        if (c == "..") { if (!parts.empty()) parts.pop_back(); continue; }
        parts.push_back(short83(c));
    }
    out.d = d; out.p.clear();
    for (auto& c : parts) out.p = join(out.p, c);
    return true;
}

void fs_note(const DPath& p) {
    if (g_vfs_watch) g_vfs_watch(p.full());
    dos_file_seen(p.full());
    if (g_vfs_seen) g_vfs_seen->insert(lower(p.full()));
}

static bool isdir(int d, const std::string& p) { DEntry e; return p.empty() || (drive_get(d)->stat(p, e) && (e.attr & DA_DIR)); }
int fs_stat(const DPath& p, DEntry& e) {
    DDrive* d = drive_get(p.d);
    if (!d) return 15;
    if (p.p.empty()) { e = DEntry{}; e.attr = DA_DIR; return 0; }
    if (d->stat(p.p, e)) return 0;
    return isdir(p.d, dir_of(p.p)) ? 2 : 3;
}
bool drive_chdir(int d, const std::string& path) {
    DPath p;
    if (!drive_get(d)) return false;
    std::string s = path;
    if (!(s.size() > 1 && s[1] == ':')) s = std::string(1, char('A' + d)) + ":" + s;
    if (!canon(s, p) || !isdir(p.d, p.p)) return false;
    cwds[p.d] = p.p; cds_sync();
    return true;
}
int fs_remove(const DPath& p) {
    DEntry e; if (int r = fs_stat(p, e)) return r;
    if (e.attr & DA_DIR) return 5;
    DDrive* d = drive_get(p.d);
    return !d->readonly && d->remove(p.p) ? 0 : 5;
}
int fs_mkdir(const DPath& p) {
    DEntry e; DDrive* d = drive_get(p.d);
    int r = fs_stat(p, e);
    if (!r) return 5;
    if (r != 2) return r;
    return !d->readonly && d->mkdir(p.p) ? 0 : 5;
}
int fs_rmdir(const DPath& p) {
    DEntry e; DDrive* d = drive_get(p.d);
    if (fs_stat(p, e) || !(e.attr & DA_DIR)) return 3;
    if (p.p.empty()) return 5;
    if (cwds[p.d] == p.p) return 16;
    if (d->readonly || !d->list(p.p).empty()) return 5;
    return d->rmdir(p.p) ? 0 : 5;
}
int fs_rename(const DPath& a, const DPath& b) {
    DEntry e; if (int r = fs_stat(a, e)) return r;
    if (a.d != b.d) return 17;
    int r = fs_stat(b, e);
    if (!r) return 5;
    if (r != 2) return r;
    DDrive* d = drive_get(a.d);
    return !d->readonly && d->rename(a.p, b.p) ? 0 : 5;
}
bool fs_load(const DPath& p, std::vector<u8>& out) {
    DDrive* d = drive_get(p.d);
    if (!d) return false;
    fs_note(p);
    auto f = d->open(p.p, false, false, false);
    if (!f) return false;
    out.resize(f->size());
    s32 n = out.empty() ? 0 : f->read(out.data(), out.size());
    out.resize(std::max(n, 0));
    return n >= 0;
}
bool dos_load(const std::string& path, std::vector<u8>& out) { DPath p; return canon(path, p) && fs_load(p, out); }
bool fs_save(const DPath& p, const std::vector<u8>& data, bool append) {
    DDrive* d = drive_get(p.d);
    if (!d || d->readonly) return false;
    auto f = d->open(p.p, true, true, !append);
    if (!f) return false;
    if (append) f->seek(0, 2);
    return data.empty() || f->write(data.data(), data.size()) == s32(data.size());
}

std::vector<DEntry> find_all(const DPath& pat, u8 attr) {
    std::vector<DEntry> out;
    DDrive* d = drive_get(pat.d);
    if (!d) return out;
    std::string dir = dir_of(pat.p), name = base_of(pat.p);
    if (attr & DA_LABEL) {
        std::string l = d->label();
        if (!l.empty()) {
            DEntry e; e.attr = DA_LABEL;
            std::string f = l; f.resize(11, ' ');
            e.name = from_fcb(f); out.push_back(e);
        }
        if (attr == DA_LABEL) return out;
    }
    if (!isdir(pat.d, dir)) return out;
    std::string m = to_fcb(name, true);
    std::vector<DEntry> all;
    if (!dir.empty()) { DEntry e; d->stat(dir, e); e.name = "."; all.push_back(e); e.name = ".."; all.push_back(e); }
    for (auto& e : d->list(dir)) all.push_back(e);
    for (auto& e : all) {
        if ((e.attr & (DA_HIDDEN | DA_SYS | DA_DIR)) & ~attr) continue;
        if (fcb_match(m, to_fcb(e.name))) out.push_back(e);
    }
    return out;
}

// ---------------- host drive ----------------
struct HFile : DFile {
    int fd; bool w;
    HFile(int f, bool wr) : fd(f), w(wr) {}
    ~HFile() { pio_close(fd); }
    s32 read(void* b, u32 n) override { return pio_read(fd, b, n); }
    s32 write(const void* b, u32 n) override { return w ? ::write(fd, b, n) : -1; }
    s64 seek(s64 o, int wh) override { return pio_seek(fd, o, wh); }
    u32 size() override { struct stat st; return pio_fstat(fd, &st) ? 0 : u32(st.st_size); }
    bool trunc() override { return w && !ftruncate(fd, lseek(fd, 0, SEEK_CUR)); }
};

static void mkdirs(const std::string& p) {
    for (size_t i = 1; i <= p.size(); i++) if (i == p.size() || p[i] == '/') ::mkdir(p.substr(0, i).c_str(), 0755);
}
static bool copyfile(const std::string& a, const std::string& b) {
    int i = pio_open(a.c_str(), O_RDONLY); if (i < 0) return false;
    int o = ::open(b.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (o < 0) { pio_close(i); return false; }
    char buf[65536]; ssize_t n;
    while ((n = pio_read(i, buf, sizeof buf)) > 0) if (::write(o, buf, n) != n) break;
    pio_close(i); close(o);
    return n == 0;
}
static bool valid83(const std::string& n) {
    size_t dot = n.find('.');
    size_t b = dot == n.npos ? n.size() : dot, e = dot == n.npos ? 0 : n.size() - dot - 1;
    if (!b || b > 8 || e > 3 || (dot != n.npos && (!e || n.find('.', dot + 1) != n.npos))) return false;
    for (u8 c : n) if (c <= ' ' || strchr("\"*+,/:;<=>?[\\]|", c)) return false;
    return true;
}

struct HEnt { std::string host; bool upper; DEntry e; };
struct HDrive : DDrive {
    std::string lo, up;
    std::set<std::string> gone;  // whiteouts of lower entries
    std::map<std::string, u8> attrs;
    std::map<std::string, std::string> alias;  // lower-layer path -> host file served in its place
    std::unordered_map<std::string, std::map<std::string, HEnt>> cache;

    HDrive(std::string l, std::string u, bool ro) : lo(l), up(u) {
        readonly = ro;
        if (up.empty()) { up = lo; lo.clear(); }
        else {
            mkdirs(up);
            std::ifstream f(up + "/.whiteout"); std::string s;
            while (std::getline(f, s)) if (!s.empty()) gone.insert(s);
        }
    }
    void save_gone() { if (lo.empty()) return; std::ofstream f(up + "/.whiteout"); for (auto& g : gone) f << g << "\n"; }
    bool hidden(const std::string& p) {
        for (auto& g : gone) if (p == g || (p.size() > g.size() && p.compare(0, g.size(), g) == 0 && p[g.size()] == '\\')) return true;
        return false;
    }
    static std::vector<std::string> rd(const std::string& d) {
        std::vector<std::string> v;
        for (auto& n : pio_list(d)) if (!n.empty() && n[0] != '.') v.push_back(std::move(n));
        std::sort(v.begin(), v.end());
        return v;
    }
    void scan(const std::string& host, const std::string& dir, bool upper_, std::map<std::string, HEnt>& m) {
        auto names = rd(host);
        std::vector<std::pair<std::string, std::string>> todo;
        std::set<std::string> used;
        for (auto& n : names) if (valid83(n)) { used.insert(upper(n)); todo.push_back({upper(n), n}); }
        for (auto& n : names) if (!valid83(n)) {
            size_t dot = n.rfind('.');
            auto clean = [](std::string s) { std::string o; for (u8 c : s) if (c > ' ' && !strchr("\"*+,./:;<=>?[\\]|", c)) o += char(toupper(c)); return o; };
            std::string b = clean(n.substr(0, dot)), e = dot == n.npos ? "" : clean(n.substr(dot + 1)).substr(0, 3);
            if (b.empty()) b = "X";
            std::string s;
            for (int i = 1; i < 1000; i++) {
                std::string t = "~" + std::to_string(i);
                s = b.substr(0, 8 - t.size()) + t + (e.empty() ? "" : "." + e);
                if (!used.count(s)) break;
            }
            used.insert(s); todo.push_back({s, n});
        }
        if (!upper_) for (auto& [a, src] : alias) if (dir_of(a) == dir && !used.count(base_of(a))) todo.push_back({base_of(a), ""});
        for (auto& [s, n] : todo) {
            std::string dp = join(dir, s);
            if (!upper_ && hidden(dp)) continue;
            HEnt h{host + "/" + n, upper_, {}};
            if (!upper_ && !alias.empty()) if (auto a = alias.find(dp); a != alias.end()) h.host = a->second;
            struct stat st; if (!pio_stat(h.host, st)) continue;
            bool isd = S_ISDIR(st.st_mode);
            h.e.name = s; h.e.attr = isd ? DA_DIR : DA_ARCH; h.e.size = isd ? 0 : u32(st.st_size);
            dos_datetime(st.st_mtime, h.e.date, h.e.time);
            auto a = attrs.find(dp); if (a != attrs.end()) h.e.attr = (h.e.attr & DA_DIR) | (a->second & 0x27);
            m[s] = h;
        }
    }
    // Host directories backing a DOS directory.
    std::string updir(const std::string& dir) {
        if (dir.empty()) return up;
        if (!lo.empty()) { std::string r = up + "/" + dir; std::replace(r.begin(), r.end(), '\\', '/'); return r; }
        HEnt* e = find(dir); return e ? e->host : "";
    }
    std::string lodir(const std::string& dir) {
        if (lo.empty()) return "";
        if (dir.empty()) return lo;
        if (hidden(dir)) return "";
        HEnt* e = find(dir);
        if (!e) return "";
        if (!e->upper) return e->host;
        // Both layers exist: walk the lower one.
        std::string h = lo, acc;
        for (auto& c : split_str(dir, '\\')) {
            std::map<std::string, HEnt> m; scan(h, acc, false, m);
            auto i = m.find(c); if (i == m.end()) return "";
            h = i->second.host; acc = join(acc, c);
        }
        return h;
    }
    std::map<std::string, HEnt>& ents(const std::string& dir) {
        auto i = cache.find(dir);
        if (i != cache.end()) return i->second;
        std::map<std::string, HEnt> m;
        std::string l = lodir(dir), u = updir(dir);
        if (!l.empty()) scan(l, dir, false, m);
        if (!u.empty()) scan(u, dir, true, m);
        return cache[dir] = std::move(m);
    }
    HEnt* find(const std::string& p) {
        std::string d = dir_of(p);
        if (!d.empty()) { HEnt* e = find(d); if (!e || !(e->e.attr & DA_DIR)) return nullptr; }
        auto& m = ents(d);
        auto i = m.find(base_of(p));
        return i == m.end() ? nullptr : &i->second;
    }
    void refresh(HEnt& h) {
        struct stat st;
        if (h.upper && !(h.e.attr & DA_DIR) && !::stat(h.host.c_str(), &st)) { h.e.size = st.st_size; dos_datetime(st.st_mtime, h.e.date, h.e.time); }
    }
    bool stat(const std::string& p, DEntry& e) override {
        if (p.empty()) { e = DEntry{}; e.attr = DA_DIR; return true; }
        HEnt* h = find(p); if (!h) return false;
        refresh(*h); e = h->e; return true;
    }
    std::vector<DEntry> list(const std::string& dir) override {
        std::vector<DEntry> v;
        for (auto& [k, h] : ents(dir)) { refresh(h); v.push_back(h.e); }
        return v;
    }
    std::string target(const std::string& p) { std::string d = updir(dir_of(p)); mkdirs(d); return d + "/" + base_of(p); }
    std::shared_ptr<DFile> open(const std::string& p, bool w, bool create, bool tr) override {
        HEnt* h = find(p);
        if (h && (h->e.attr & DA_DIR)) return nullptr;
        if (!h && !create) return nullptr;
        if ((w || create || tr) && readonly) return nullptr;
        std::string host;
        if (h) host = h->host;
        if (!h || ((w || tr) && !h->upper)) {
            std::string t = target(p);
            if (h && !tr && !copyfile(host, t)) return nullptr;
            host = t; cache.clear();
            if (!h) create = true;
        }
        int fl = w || tr || create ? O_RDWR : O_RDONLY;
        if (create) fl |= O_CREAT;
        if (tr) fl |= O_TRUNC;
        int fd = pio_open(host.c_str(), fl, 0644);
        if (fd < 0) return nullptr;
        auto f = std::make_shared<HFile>(fd, fl != O_RDONLY);
        struct stat st; pio_fstat(fd, &st); dos_datetime(st.st_mtime, f->date, f->time);
        return f;
    }
    void bury(const std::string& p) {
        if (lo.empty()) return;
        gone.insert(p); save_gone();
    }
    bool remove(const std::string& p) override {
        HEnt* h = find(p); if (!h || readonly) return false;
        if (h->upper && unlink(h->host.c_str())) return false;
        bury(p); attrs.erase(p); cache.clear(); return true;
    }
    bool mkdir(const std::string& p) override {
        if (readonly || find(p)) return false;
        bool r = !::mkdir(target(p).c_str(), 0755); cache.clear(); return r;
    }
    bool rmdir(const std::string& p) override {
        HEnt* h = find(p); if (!h || readonly) return false;
        if (h->upper && ::rmdir(h->host.c_str())) return false;
        bury(p); cache.clear(); return true;
    }
    bool copytree(const std::string& a, const std::string& b) {
        HEnt* h = find(a); if (!h) return false;
        HEnt c = *h;
        if (!(c.e.attr & DA_DIR)) { bool r = copyfile(c.host, target(b)); cache.clear(); return r; }
        if (!mkdir(b)) return false;
        for (auto& e : list(a)) if (!copytree(join(a, e.name), join(b, e.name))) return false;
        return true;
    }
    bool rename(const std::string& a, const std::string& b) override {
        HEnt* h = find(a); if (!h || readonly) return false;
        if (lo.empty()) { std::string s = h->host; bool r = !::rename(s.c_str(), target(b).c_str()); cache.clear(); return r; }
        HEnt c = *h;
        if (!copytree(a, b)) return false;
        if (c.upper) { if (c.e.attr & DA_DIR) wipe(c.host); else unlink(c.host.c_str()); }
        bury(a); cache.clear(); return true;
    }
    static void wipe(const std::string& d) {
        for (auto& n : rd(d)) { std::string p = d + "/" + n; struct stat st; if (!lstat(p.c_str(), &st) && S_ISDIR(st.st_mode)) wipe(p); else unlink(p.c_str()); }
        unlink((d + "/.DS_Store").c_str());
        ::rmdir(d.c_str());
    }
    bool setattr(const std::string& p, u8 a) override { if (readonly || !find(p)) return false; attrs[p] = a; cache.clear(); return true; }
    std::string label() override { return "W98 DOS"; }
    void space(u16& spc, u16& fr, u16& bps, u16& tot) override { spc = 32; bps = 512; tot = 0x7fff; fr = readonly ? 0 : 0x6000; }
};
std::shared_ptr<DDrive> drive_host(const std::string& dir, const std::string& overlay, bool ro) { return std::make_shared<HDrive>(dir, overlay, ro); }

// ---------------- CD through the VFS ----------------
struct VCdFile : DFile {
    VFile* f;
    explicit VCdFile(VFile* v) : f(v) {}
    ~VCdFile() { vfs_close(f); }
    s32 read(void* b, u32 n) override { return vfs_read(f, b, n); }
    s64 seek(s64 o, int w) override { return vfs_seek(f, o, w); }
    u32 size() override { return vfs_size(f); }
};
struct VCd : DDrive {
    VCd() { cdrom = removable = readonly = true; }
    static std::string v(const std::string& p) { return "E:\\" + p; }
    static DEntry conv(const VEntry& x) {
        DEntry e; e.name = upper(base_of(x.name));
        if (!e.name.empty() && e.name.back() == '.') e.name.pop_back();
        e.attr = x.dir ? DA_DIR : DA_RO; e.size = x.size; dos_datetime(x.mtime, e.date, e.time); return e;
    }
    bool stat(const std::string& p, DEntry& e) override {
        if (p.empty()) { e = DEntry{}; e.attr = DA_DIR; return true; }
        VEntry x; if (!vfs_stat(v(p), x)) return false;
        e = conv(x); e.name = base_of(p); return true;
    }
    std::vector<DEntry> list(const std::string& d) override {
        std::vector<DEntry> o;
        for (auto& x : vfs_list(v(d))) { DEntry e = conv(x); if (!e.name.empty() && e.name != "." && e.name != "..") o.push_back(e); }
        return o;
    }
    std::shared_ptr<DFile> open(const std::string& p, bool w, bool c, bool t) override {
        if (c || t) return nullptr;
        VFile* f = vfs_open(v(p)); if (!f) return nullptr;
        auto r = std::make_shared<VCdFile>(f); DEntry e; if (stat(p, e)) { r->date = e.date; r->time = e.time; } return r;
    }
    std::string label() override { return cd_label(); }
    u32 serial() override { return cd_serial(); }
    void space(u16& spc, u16& fr, u16& bps, u16& tot) override { spc = 1; fr = 0; bps = 2048; tot = 0xffff; }
};

void fs_init() {
    std::string r = g_game.get("dosroot");
    if (g_pack) {  // always inside the package
        std::replace(r.begin(), r.end(), '\\', '/');
        r = pack_path(r.empty() ? "dos" : r);
    } else if (r.empty() || r[0] != '/') r = cfg.root + "/" + r;
    struct stat st;
    if (!pio_stat(r, st) || !S_ISDIR(st.st_mode)) fatal("dos: dosroot %s not found", r.c_str());
    auto c = std::make_shared<HDrive>(r, cfg.savedir + "/dos", false);
    drive_mount(2, c);
    cur_drive = 2;
    // dosalias.N=name|source serves another installed file under `name`. Writes still go to the overlay.
    for (auto& [k, v] : g_game.opt) {
        if (!k.starts_with("dosalias.")) continue;
        auto f = split_str(v, '|'); DPath a, b;
        if (f.size() != 2 || !canon(f[0], a) || !canon(f[1], b) || a.d != 2 || b.d != 2) fatal("dos: bad %s", k.c_str());
        std::map<std::string, HEnt> m;
        std::string d = c->lodir(dir_of(b.p));
        if (!d.empty()) c->scan(d, dir_of(b.p), false, m);
        auto i = m.find(base_of(b.p));
        if (i == m.end() || (i->second.e.attr & DA_DIR)) continue;  // other installs keep their own file
        c->alias[a.p] = i->second.host;
        c->cache.clear();
    }
    // dosseed.N=path|hexbytes writes a config file into the overlay on the first launch.
    std::string mark = cfg.savedir + "/dosseeded";
    if (stat(mark.c_str(), &st)) {
        bool any = false;
        for (auto& [k, v] : g_game.opt) {
            if (!k.starts_with("dosseed.")) continue;
            size_t bar = v.find('|'); DPath p;
            std::string name = v.substr(0, bar); size_t at = name.find('@');
            if (bar == v.npos || !canon(name.substr(0, at), p)) { logf("dos: bad %s", k.c_str()); continue; }
            std::vector<u8> b;
            for (size_t i = bar + 1; i + 1 < v.size(); i += 2) b.push_back(strtoul(v.substr(i, 2).c_str(), nullptr, 16));
            if (at != v.npos) {  // path@hexoffset|hexbytes patches part of an existing file
                size_t o = strtoul(name.c_str() + at + 1, nullptr, 16); std::vector<u8> f;
                if (!fs_load(p, f) || o > f.size() || b.size() > f.size() - o) { logf("dos: bad %s", k.c_str()); continue; }
                memcpy(f.data() + o, b.data(), b.size()); b.swap(f);
            }
            any |= fs_save(p, b);
        }
        // dossub.N=path|regex|replacement rewrites matching lines of a text config in the overlay.
        for (auto& [k, v] : g_game.opt) {
            if (!k.starts_with("dossub.")) continue;
            auto f = split_str(v, '|'); DPath p; std::vector<u8> b;
            if (f.size() != 3 || !canon(f[0], p) || !fs_load(p, b)) { logf("dos: bad %s", k.c_str()); continue; }
            try {
                std::regex re(f[1]); std::string in(b.begin(), b.end()), out;
                for (size_t i = 0; i < in.size();) {
                    size_t e = in.find_first_of("\r\n", i); if (e == in.npos) e = in.size();
                    out += std::regex_replace(in.substr(i, e - i), re, f[2]);
                    if (e < in.size()) out += in[e];
                    i = e + 1;
                }
                any |= fs_save(p, std::vector<u8>(out.begin(), out.end()));
            } catch (std::regex_error&) { logf("dos: bad %s", k.c_str()); }
        }
        if (any) std::ofstream(mark) << "1\n";
    }
}
void fs_mount_cd() {
    int d = cd_drive();
    if (d >= 0 && d < 26 && !drive_get(d)) { drive_mount(d, std::make_shared<VCd>()); logf("dos: CD-ROM %c: (%s)", 'A' + d, cd_label().c_str()); }
}

}  // namespace dos
