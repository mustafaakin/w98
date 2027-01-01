// MSCDEX 2.23 (int 2Fh AH=15h), a CD-ROM device driver and an ISO 9660 drive.
#include "dmem.h"
#include "audio/audio.h"
#include "pack/pack.h"
#include "pack/deps.h"
#include <cctype>
#include <sys/stat.h>

bool cd_mount(const std::string& path);
void cd_read_data(u32 lba, u32 off, void* out, u32 n);
bool cd_read_raw(u32 lba, void* out);

namespace dos {
namespace {

template <class T> T ld(const void* p) { T v; memcpy(&v, p, sizeof v); return v; }
template <class T> void st(void* p, T v) { memcpy(p, &v, sizeof v); }
u8 bcd8(int v) { return (v / 10) << 4 | v % 10; }

int drive = -1;
u32 hdr_far;
u16 pref = 0x100;
u8 pvd[2048];
std::string vol_label;

// ---------------- ISO 9660 ----------------
struct Node {
    std::string name, isoname;
    u32 lba = 0, size = 0;
    u8 flags = 0;
    u16 date = 0x2821, time = 0;
    std::vector<u8> rec;
    std::vector<Node> kids;
    bool loaded = false;
    bool dir() const { return flags & 2; }
};
Node root;

Node parse(const u8* e) {
    Node n;
    n.rec.assign(e, e + e[0]);
    n.lba = ld<u32>(e + 2) + e[1]; n.size = ld<u32>(e + 10); n.flags = e[25];
    int y = e[18] + 1900;
    if (y >= 1980 && y < 2108 && e[19] >= 1 && e[19] <= 12 && e[20] >= 1) {
        n.date = (y - 1980) << 9 | e[19] << 5 | e[20];
        n.time = e[21] << 11 | e[22] << 5 | e[23] / 2;
    }
    n.isoname.assign((const char*)e + 33, std::min<int>(e[32], e[0] - 33));
    std::string s = n.isoname;
    size_t k = s.find(';'); if (k != s.npos) s.resize(k);
    for (auto& c : s) c = toupper((u8)c);
    // Fold into 8.3 the way MSCDEX does.
    k = s.rfind('.');
    std::string b = s.substr(0, k), x = k == s.npos ? "" : s.substr(k + 1);
    if (b.size() > 8) b.resize(8);
    if (x.size() > 3) x.resize(3);
    n.name = x.empty() ? b : b + "." + x;
    return n;
}
void load(Node& d) {
    if (d.loaded || !d.dir()) return;
    d.loaded = true;
    u32 sz = std::min<u32>(d.size, 16 << 20);
    std::vector<u8> b(sz + 256);
    cd_read_data(d.lba, 0, b.data(), sz);
    for (u32 i = 0; i < sz;) {
        u8 l = b[i];
        if (!l) { i = (i / 2048 + 1) * 2048; continue; }
        if (l < 34 || i + l > sz) break;
        const u8* e = &b[i]; i += l;
        if ((e[32] == 1 && e[33] <= 1) || (e[25] & 4)) continue;
        Node n = parse(e);
        if (n.name.empty()) continue;
        d.kids.push_back(std::move(n));
    }
}
Node* lookup(const std::string& path) {
    Node* n = &root;
    for (size_t i = 0; i < path.size();) {
        size_t j = path.find_first_of("\\/", i); if (j == path.npos) j = path.size();
        std::string part = path.substr(i, j - i); i = j + 1;
        if (part.empty() || part == ".") continue;
        for (auto& c : part) c = toupper((u8)c);
        size_t k = part.find(';'); if (k != part.npos) part.resize(k);
        while (part.size() > 1 && part.back() == '.') part.pop_back();
        load(*n);
        Node* nx = nullptr;
        for (auto& c : n->kids) if (c.name == part) { nx = &c; break; }
        if (!nx) return nullptr;
        n = nx;
    }
    return n;
}
DEntry entry(const Node& n) {
    DEntry e; e.name = n.name; e.attr = (n.dir() ? DA_DIR : DA_RO) | (n.flags & 1 ? DA_HIDDEN : 0);
    e.size = n.dir() ? 0 : n.size; e.time = n.time; e.date = n.date; return e;
}
struct CdFile : DFile {
    u32 lba, len; s64 pos = 0;
    s32 read(void* b, u32 n) override {
        if (pos >= len) return 0;
        n = std::min<u32>(n, len - pos);
        cd_read_data(lba, pos, b, n); pos += n; return n;
    }
    s64 seek(s64 o, int wh) override {
        s64 p = wh == 0 ? o : wh == 1 ? pos + o : s64(len) + o;
        if (p < 0) return -1;
        return pos = p;
    }
    u32 size() override { return len; }
};
u32 disc_end();
struct CdDrive : DDrive {
    CdDrive() { cdrom = removable = readonly = true; }
    bool stat(const std::string& p, DEntry& e) override {
        Node* n = lookup(p);
        if (g_deps) deps_file(!n ? "missing" : n->dir() ? "dir" : "stat", "E:\\" + p);
        if (!n) return false;
        e = entry(*n); return true;
    }
    std::vector<DEntry> list(const std::string& d) override {
        std::vector<DEntry> v; Node* n = lookup(d);
        if (n && n->dir()) { load(*n); for (auto& k : n->kids) v.push_back(entry(k)); }
        return v;
    }
    std::shared_ptr<DFile> open(const std::string& p, bool, bool create, bool trunc) override {
        std::string f = "E:\\" + p;
        Node* n = lookup(p);
        if (!n || n->dir() || create || trunc) { if (!n) DEPS_FILE("missing", f); return nullptr; }
        DEPS_FILE("read", f);
        auto c = std::make_shared<CdFile>();
        c->lba = n->lba; c->len = n->size; c->time = n->time; c->date = n->date;
        return c;
    }
    std::string label() override { return vol_label; }
    u32 serial() override { return cd_serial(); }
    void space(u16& spc, u16& freec, u16& bps, u16& total) override {
        spc = 1; freec = 0; bps = 2048; total = std::min<u32>(disc_end(), 0xffff);
    }
};

// ---------------- tracks and audio ----------------
struct Trk { u32 start, len; bool audio; };
std::vector<Trk> toc;
u32 disc_end() { return toc.empty() ? 0 : toc.back().start + toc.back().len; }
int track_at(u32 lba) { int i = 0; while (i + 1 < (int)toc.size() && toc[i + 1].start <= lba) i++; return i; }
u32 redbook(u32 lba) { u32 a = lba + 150; return (a % 75) | (a / 75 % 60) << 8 | (a / 4500) << 16; }
u32 from_rb(u32 v) { u32 a = (v >> 16 & 255) * 4500 + (v >> 8 & 255) * 75 + (v & 255); return a < 150 ? 0 : a - 150; }
u32 addr_in(u8 mode, u32 v) { return mode ? from_rb(v) : v; }
u8 ctrl(int t) { return toc[t].audio ? 0x01 : 0x41; }

enum { STOP, PLAY, PAUSE };
struct Audio {
    aud::VoiceP v;
    int mode = STOP;
    u32 from = 0, to = 0, fed = 0, base = 0, head = 0;
    u8 ch[4] = {0, 1, 2, 3}, vol[4] = {255, 255, 255, 255};
    float gl = 1, gr = 1;
    bool locked = false;
};
Audio& A = *new Audio;

void apply_gain() {
    if (!A.v) return;
    aud::MixLock g(aud::mix_mutex());
    A.v->gl = A.gl * A.vol[0] / 255.f; A.v->gr = A.gr * A.vol[1] / 255.f;
}
u32 cur_pos() {
    if (A.mode != PLAY) return A.head;
    aud::MixLock g(aud::mix_mutex());
    return std::min<u32>(A.to, A.base + u32(u64(A.v->pos(now_us())) / 588));
}
void pump() {
    if (A.mode != PLAY) return;
    static u8 buf[20 * 2352];
    u64 t = now_us();
    for (;;) {
        u64 p, end;
        { aud::MixLock g(aud::mix_mutex()); p = u64(A.v->pos(t)); end = A.v->end; A.v->trim(t); }
        if (A.fed >= A.to) {
            if (p >= end) { A.mode = STOP; A.head = A.to; }
            return;
        }
        if (end > p && end - p > aud::RATE) return;
        u32 n = std::min<u32>(20, A.to - A.fed);
        cd_read_audio(A.fed, n, buf); A.fed += n;
        if (A.ch[0] != 0 || A.ch[1] != 1) {
            s16* s = (s16*)buf;
            for (u32 i = 0; i < n * 588; i++) {
                s16 in[4] = {s[i * 2], s[i * 2 + 1], 0, 0};
                s[i * 2] = in[A.ch[0] & 3]; s[i * 2 + 1] = in[A.ch[1] & 3];
            }
        }
        aud::MixLock g(aud::mix_mutex());
        A.v->append(buf, n * 2352, t);
    }
}
void halt(int mode) {
    if (A.mode == PLAY) A.head = cur_pos();
    if (A.v) { aud::MixLock g(aud::mix_mutex()); A.v->clear(now_us()); }
    A.mode = mode;
}
void start(u32 at) {
    if (!A.v) { A.v = aud::voice_new(aud::Fmt{44100, 2, 16, false}, aud::BUS_CD); A.v->stream = true; apply_gain(); }
    { aud::MixLock g(aud::mix_mutex()); A.v->clear(now_us()); }
    A.base = A.fed = at; A.mode = PLAY;
    pump();
}

// ---------------- device driver ----------------
void raw_sector(u32 lba, u8* o) {
    if (cd_read_raw(lba, o)) return;
    if (!toc.empty() && toc[track_at(lba)].audio) { memset(o, 0, 2352); return; }
    memset(o + 1, 0xff, 10);
    u32 a = lba + 150; o[12] = bcd8(a / 4500); o[13] = bcd8(a / 75 % 60); o[14] = bcd8(a % 75); o[15] = 1;
}
bool read_sectors(u32 lba, u32 n, u32 dst, bool raw) {
    if (u64(lba) + n > disc_end()) return false;
    if (!n) return true;
    if (!raw && toc[track_at(lba)].audio) return false;
    if (A.mode == PLAY) halt(STOP);
    u32 ss = raw ? 2352 : 2048;
    std::vector<u8> b(size_t(n) * ss);
    if (raw) for (u32 i = 0; i < n; i++) raw_sector(lba + i, &b[i * ss]);
    else cd_read_data(lba, 0, b.data(), n * ss);
    phys_write(dst, b.data(), n * ss);
    A.head = lba + n;
    return true;
}

// Returns 0 or a device error code + 0x100.
#define DERR(e) (0x100 | (e))
int ioctl_in(u32 p, u16 n) {
    u8 c = m8(p);
    DTRACE("cd ioctl in %02x", c);
    switch (c) {
    case 0: s32w(p + 1, hdr_far); return 0;
    case 1: { u32 h = cur_pos(); s32w(p + 2, m8(p + 1) ? redbook(h) : h); return 0; }
    case 4: for (int i = 0; i < 4; i++) { s8w(p + 1 + i * 2, A.ch[i]); s8w(p + 2 + i * 2, A.vol[i]); } return 0;
    case 5: s8w(p + 1, 0); return 0;
    case 6: s32w(p + 1, (A.locked ? 0 : 2) | 4 | 0x10 | 0x80 | 0x100 | 0x200 | (A.mode == PLAY ? 0x400 : 0)); return 0;
    case 7: if (m8(p + 1) > 1) return DERR(3); s16w(p + 2, m8(p + 1) ? 2352 : 2048); return 0;
    case 8: s32w(p + 1, disc_end()); return 0;
    case 9: s8w(p + 1, 1); return 0;
    case 10: s8w(p + 1, 1); s8w(p + 2, toc.size()); s32w(p + 3, redbook(disc_end())); return 0;
    case 11: {
        int t = m8(p + 1);
        if (t < 1 || t > (int)toc.size()) return DERR(8);
        s32w(p + 2, redbook(toc[t - 1].start)); s8w(p + 6, ctrl(t - 1) & 0xf0); return 0;
    }
    case 12: {
        u32 h = cur_pos(); int t = track_at(h);
        u32 r = h >= toc[t].start ? h - toc[t].start : 0, a = h + 150;
        u8 q[10] = {ctrl(t), bcd8(t + 1), 1, u8(r / 4500), u8(r / 75 % 60), u8(r % 75), 0, u8(a / 4500), u8(a / 75 % 60), u8(a % 75)};
        phys_write(p + 1, q, 10); return 0;
    }
    case 13: {
        u32 cnt = std::min<u32>(m32(p + 9), 600);
        std::vector<u8> z(cnt * 96); phys_write(farlin(m32(p + 5)), z.data(), z.size()); return 0;
    }
    case 14: { u8 z[10] = {}; phys_write(p + 1, z, 10); return 0; }
    case 15:
        s16w(p + 1, A.mode == PAUSE);
        if (A.mode == STOP) { s32w(p + 3, 0); s32w(p + 7, 0); }
        else { s32w(p + 3, redbook(A.mode == PAUSE ? A.head : A.from)); s32w(p + 7, redbook(A.to)); }
        return 0;
    }
    (void)n;
    return DERR(3);
}
int ioctl_out(u32 p) {
    u8 c = m8(p);
    DTRACE("cd ioctl out %02x", c);
    switch (c) {
    case 0: halt(STOP); return 0;
    case 1: A.locked = m8(p + 1) != 0; return 0;
    case 2: halt(STOP); for (int i = 0; i < 4; i++) { A.ch[i] = i; A.vol[i] = 255; } apply_gain(); return 0;
    case 3: for (int i = 0; i < 4; i++) { A.ch[i] = m8(p + 1 + i * 2); A.vol[i] = m8(p + 2 + i * 2); } apply_gain(); return 0;
    case 4: case 5: return 0;
    }
    return DERR(3);
}

void request(u32 r) {
    pump();
    u8 cmd = m8(r + 2); int e = 0;
    DTRACE("cd request %02x", cmd);
    switch (cmd) {
    case 0: s8w(r + 0xd, 1); break;
    case 3: e = ioctl_in(farlin(m32(r + 0xe)), m16(r + 0x12)); break;
    case 7: case 13: case 14: case 0x82: break;
    case 12: e = ioctl_out(farlin(m32(r + 0xe))); break;
    case 0x80: {
        u8 mode = m8(r + 0xd), rm = m8(r + 0x18);
        if (mode > 1 || rm > 1) { e = DERR(0xc); break; }
        if (!read_sectors(addr_in(mode, m32(r + 0x14)), m16(r + 0x12), farlin(m32(r + 0xe)), rm)) e = DERR(8);
        break;
    }
    case 0x83: {
        u32 a = addr_in(m8(r + 0xd), m32(r + 0x14));
        if (a > disc_end()) { e = DERR(8); break; }
        halt(STOP); A.head = a; break;
    }
    case 0x84: {
        u8 mode = m8(r + 0xd);
        u32 a = addr_in(mode, m32(r + 0xe)), n = m32(r + 0x12);
        if (mode > 1 || a >= disc_end()) { e = DERR(8); break; }
        if (!toc[track_at(a)].audio) {
            // A start inside the pregap of the first audio track is common.
            int t = track_at(a);
            if (t + 1 < (int)toc.size() && toc[t + 1].audio && toc[t + 1].start - a <= 150) a = toc[t + 1].start;
            else { e = DERR(0xc); break; }
        }
        halt(STOP);
        if (!n) { A.head = a; break; }
        A.from = a; A.to = std::min<u64>(u64(a) + n, disc_end());
        if (dmem_trace || dos_trace) logf("cd: play track %d (%u sectors)", track_at(a) + 1, A.to - a);
        start(a); break;
    }
    case 0x85:
        if (A.mode == PLAY) halt(PAUSE);
        else { A.mode = STOP; A.from = A.to = 0; }
        break;
    case 0x88:
        if (A.mode != PAUSE) { e = DERR(0xc); break; }
        start(A.head); break;
    default:
        if (dos_trace) logf("cd: unknown request %02x", cmd);
        e = DERR(3);
    }
    s16w(r + 3, (e ? 0x8100 | (e & 0xff) : 0x100) | (A.mode == PLAY ? 0x200 : 0));
}

// ---------------- MSCDEX ----------------
void put_name(u32 dst, int off) {
    std::string s((char*)pvd + off, 37);
    while (!s.empty() && (s.back() == ' ' || !s.back())) s.pop_back();
    phys_write(dst, s.c_str(), s.size() + 1);
}
bool int2f() {
    if (C.ah() != 0x15) return false;
    u8 fn = C.al(); u32 b = C.at(ES, C.bx());
    DTRACE("mscdex 15%02x bx=%04x cx=%04x dx=%04x", fn, C.bx(), C.cx(), C.dx());
    auto ok = [] { C.flag(CF, false); return true; };
    auto err = [](u16 e) { C.w(EAX, e); C.flag(CF, true); return true; };
    switch (fn) {
    case 0x00: C.w(EBX, 1); C.w(ECX, drive); return true;
    case 0x01: s8w(b, 0); s32w(b + 1, hdr_far); return ok();
    case 0x02: case 0x03: case 0x04:
        if (C.cx() != drive) return err(15);
        put_name(b, 702 + (fn - 2) * 37); return ok();
    case 0x05: {
        if (C.cx() != drive) return err(15);
        u8 v[2048]; cd_read_data(16 + C.dx(), 0, v, 2048);
        phys_write(b, v, 2048);
        C.w(EAX, v[0] == 1 || v[0] == 0xff ? v[0] : 0); return ok();
    }
    case 0x06: case 0x07: return true;
    case 0x08:
        if (C.cx() != drive) return err(15);
        if (!read_sectors(u32(C.si()) << 16 | C.di(), C.dx(), b, false)) return err(21);
        return ok();
    case 0x0b: C.w(EBX, 0xadad); C.w(EAX, C.cx() == drive ? 0x5ad8 : 0); return true;
    case 0x0c: C.w(EBX, 0x0217); return true;
    case 0x0d: s8w(b, drive); return ok();
    case 0x0e:
        if (C.cx() != drive) return err(15);
        if (C.bx() == 0) { C.w(EDX, pref); return ok(); }
        if (C.bx() == 1) { pref = C.dx(); return ok(); }
        return err(1);
    case 0x0f: {
        if (C.cl() != drive) return err(15);
        std::string p = phys_str(b, 128);
        if (p.size() >= 2 && p[1] == ':') p = p.substr(2);
        else if (!p.empty() && p[0] != '\\' && p[0] != '/') p = drive_cwd(drive) + "\\" + p;
        Node* n = lookup(p);
        if (!n) return err(2);
        u32 o = lin(C.si(), C.di());
        if (!(C.ch() & 1)) phys_write(o, n->rec.data(), n->rec.size());
        else {
            u8 c[0x41] = {}; const u8* e = n->rec.data();
            c[0] = e[1]; st<u32>(c + 1, ld<u32>(e + 2)); st<u16>(c + 5, 2048); st<u32>(c + 7, n->size);
            memcpy(c + 0xb, e + 18, 7); c[0x12] = e[25]; c[0x13] = e[26]; c[0x14] = e[27]; st<u16>(c + 0x15, ld<u16>(e + 28));
            std::string nm = n->isoname; int ver = 1;
            size_t k = nm.find(';'); if (k != nm.npos) { ver = atoi(nm.c_str() + k + 1); nm.resize(k); }
            if (nm.size() > 37) nm.resize(37);
            c[0x17] = nm.size(); memcpy(c + 0x18, nm.data(), nm.size()); st<u16>(c + 0x3e, ver);
            phys_write(o, c, sizeof c);
        }
        C.w(EAX, 1); return ok();
    }
    case 0x10:
        if (C.cx() != drive) return err(15);
        s8w(b + 1, 0); request(b); return ok();
    }
    return false;
}

std::string resolve(const std::string& rel) {
    if (g_pack) { std::string r = rel; std::replace(r.begin(), r.end(), '\\', '/'); return pack_path(r); }
    if (!rel.empty() && rel[0] == '/') return rel;
    std::string out = cfg.root; struct stat s;
    if (pio_stat(out + "/" + rel, s)) return out + "/" + rel;
    for (auto& part : split_str(rel, '/')) {
        std::string hit = part;
        for (auto& n : pio_list(out)) if (lower(n) == lower(part)) { hit = n; break; }
        out += "/" + hit;
    }
    return out;
}

}  // namespace

int cd_drive() { return drive; }
void cd_audio_gain(float l, float r) { A.gl = l; A.gr = r; apply_gain(); }
bool dmem_ioctl(u32 hdr, bool write, u32 buf, u16 n) {
    if (!hdr_far || hdr != hdr_far) return true;
    pump();
    return !(write ? ioctl_out(buf) : ioctl_in(buf, n));
}

void mscdex_init() {
    dmem_setup();
    std::string img = g_game.get("doscd");
    if (img.empty() && !cd_present()) return;
    if (!cd_present()) {
        std::string path = resolve(img);
        struct stat s;
        if (!g_pack) {  // doscd=<dir>/cd also finds <dir>/cd.iso or an image inside that folder
            std::string i = w98_disc(path.substr(0, path.rfind('/')), path.substr(path.rfind('/') + 1));
            if (pio_stat(i, s)) path = i;
        }
        if (pio_stat(path, s) && S_ISDIR(s.st_mode)) {
            auto d = drive_host(path, "", true);
            if (!d) return;
            d->cdrom = d->removable = d->readonly = true;
            drive_mount(3, d);
            logf("cd: directory %s mounted as D: without MSCDEX", path.c_str());
            return;
        }
        if (!cd_mount(path)) { logf("cd: cannot open %s", path.c_str()); return; }
    }
    for (int i = 1; i <= cd_tracks(); i++) { Trk t; cd_track(i, t.start, t.len, t.audio); toc.push_back(t); }
    cd_read_data(16, 0, pvd, 2048);
    vol_label.assign((char*)pvd + 40, 32);
    while (!vol_label.empty() && (vol_label.back() == ' ' || !vol_label.back())) vol_label.pop_back();
    if (vol_label.size() > 11) vol_label.resize(11);
    root = parse(pvd + 156); root.name.clear(); root.isoname.clear(); root.flags = 2;

    drive = 3;
    std::string dl = g_game.get("cdletter");
    if (!dl.empty() && isalpha((u8)dl[0])) drive = toupper((u8)dl[0]) - 'A';
    while (drive < 25 && drive_get(drive)) drive++;
    drive_mount(drive, std::make_shared<CdDrive>());

    // Device header with working strategy and interrupt entries.
    u16 seg = dmem_low(0x40); u32 b = u32(seg) << 4;
    std::string name = g_game.get("cddev", "MSCD001");
    u32 dev = dos_device_add(name.c_str(), 0xc800);
    s32w(b, dev ? m32(dev) : 0xffffffff); s16w(b + 4, 0xc800); s16w(b + 6, 0x20); s16w(b + 8, 0x28);
    memset(P(b + 10), ' ', 8); memcpy(P(b + 10), name.data(), std::min<size_t>(8, name.size()));
    s8w(b + 0x14, drive + 1); s8w(b + 0x15, 1);
    static u32 pending;
    s8w(cb_code(b + 0x20, cb_new("cd strategy", [] { pending = C.at(ES, C.bx()); })), 0xcb);
    s8w(cb_code(b + 0x28, cb_new("cd interrupt", [] { if (pending) request(pending); })), 0xcb);
    hdr_far = farp(seg, 0);
    dmem_add_device(name.c_str(), hdr_far);

    int_chain(0x2f, "mscdex", int2f);
    on_frame(pump);
    logf("cd: MSCDEX drive %c: '%s', %zu tracks", 'A' + drive, vol_label.c_str(), toc.size());
}

}  // namespace dos
