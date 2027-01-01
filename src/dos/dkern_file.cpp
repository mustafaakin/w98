// int 21h file services: handles, FCBs, find first/next, directories, IOCTL.
#include "dkern.h"

namespace dos {

std::vector<std::shared_ptr<OFile>> sft;
u32 dta;
u32 sft_addr();
static const int NSFT = 100;

static u32 jft(u16 p) { return far2lin(m32(lin(p, 0x34))); }
static int jftn(u16 p) { return m16(lin(p, 0x32)); }

static void sft_sync(int i) {
    u32 a = sft_addr() + 6 + i * 0x3b;
    memset(RAM + a, 0, 0x3b);
    if (i >= int(sft.size()) || !sft[i]) return;
    OFile& f = *sft[i];
    s16w(a, f.refs); s16w(a + 2, f.mode);
    if (f.dev == D_FILE) {
        s8w(a + 4, DA_ARCH); s16w(a + 5, 0x40 | f.path.d);
        s16w(a + 0xd, f.f->time); s16w(a + 0xf, f.f->date);
        s32w(a + 0x11, f.f->size()); s32w(a + 0x15, u32(f.f->seek(0, 1)));
        memcpy(RAM + a + 0x20, to_fcb(base_of(f.path.p)).data(), 11);
    } else {
        u32 h = f.devhdr ? f.devhdr : dev_header(f.dev);
        s16w(a + 5, 0xc0 | (m16(far2lin(h) + 4) & 0x3f)); s32w(a + 7, h);
        std::string n = f.name; n.resize(11, ' '); memcpy(RAM + a + 0x20, n.data(), 11);
    }
    s16w(a + 0x31, f.psp);
}
static int sft_add(std::shared_ptr<OFile> f) {
    for (int i = 0; i < NSFT; i++) if (!sft[i]) { sft[i] = std::move(f); sft_sync(i); return i; }
    return -1;
}
static void sft_drop(int i) {
    if (i < 0 || i >= NSFT || !sft[i]) return;
    if (--sft[i]->refs <= 0) sft[i].reset();
    sft_sync(i);
}
static int jft_free(u16 p) { for (int i = 0; i < jftn(p); i++) if (m8(jft(p) + i) == 0xff) return i; return -1; }
static int sidx(int h) { if (h < 0 || h >= jftn(psp)) return -1; int i = m8(jft(psp) + h); return i < NSFT && sft[i] ? i : -1; }
OFile* k_file(int h) { int i = sidx(h); return i < 0 ? nullptr : sft[i].get(); }

static std::shared_ptr<OFile> mkdev(Dev d, const std::string& n, u32 hdr = 0) {
    auto f = std::make_shared<OFile>(); f->dev = d; f->name = n; f->mode = 2; f->psp = psp; f->devhdr = hdr; return f;
}
static std::shared_ptr<OFile> device(const std::string& path) {
    std::string s = upper(path);
    size_t k = s.find_last_of("\\/"); if (k != s.npos) s = s.substr(k + 1);
    else if (s.size() > 2 && s[1] == ':') s = s.substr(2);
    if (!s.empty() && s.back() == ':') s.pop_back();
    s = s.substr(0, s.find('.'));
    while (!s.empty() && s.back() == ' ') s.pop_back();
    if (s == "CON") return mkdev(D_CON, s);
    if (s == "NUL") return mkdev(D_NUL, s);
    if (s == "AUX" || (s.size() == 4 && s.starts_with("COM") && isdigit((u8)s[3]))) return mkdev(D_AUX, s);
    if (s == "PRN" || (s.size() == 4 && s.starts_with("LPT") && isdigit((u8)s[3]))) return mkdev(D_PRN, s);
    if (s == "CLOCK$") return mkdev(D_CLOCK, s);
    if (u32 h = dmem_device(s.c_str())) return mkdev(D_EXT, s, h);
    return nullptr;
}

static int open_file(const std::string& path, int mode, bool create, bool excl, bool tr, std::shared_ptr<OFile>& out) {
    if (auto d = device(path)) { out = d; out->mode = mode; return 0; }
    DPath p;
    if (!canon(path, p)) return 3;
    fs_note(p);
    if (p.p.find_first_of("*?") != p.p.npos) return 2;
    DDrive* d = drive_get(p.d);
    DEntry e; int r = fs_stat(p, e);
    if (r == 3) return 3;
    if (!r && (e.attr & DA_DIR)) return 5;
    if (!r && excl) return 80;
    if (r && !create) return 2;
    bool w = (mode & 7) != 0 || create;
    if (d->readonly) { if (create) return 5; w = false; }
    if (!r && (e.attr & DA_RO) && w && !d->readonly) return 5;
    auto f = d->open(p.p, w, create, tr);
    if (!f) return create ? 5 : 2;
    out = std::make_shared<OFile>();
    out->f = f; out->path = p; out->mode = mode; out->psp = psp; out->name = base_of(p.p);
    return 0;
}
static int bind(std::shared_ptr<OFile> f, int& h) {
    h = jft_free(psp); if (h < 0) return 4;
    int i = sft_add(std::move(f)); if (i < 0) return 4;
    s8w(jft(psp) + h, i);
    return 0;
}
int k_open(const std::string& path, int mode, bool create, bool excl, u8 attr, int& h) {
    std::shared_ptr<OFile> f;
    int r = open_file(path, mode, create, excl, create, f);
    KTRACE("  %s %s -> %d", create ? "create" : "open", path.c_str(), r);
    return r ? r : bind(f, h);
}
int k_close(int h) {
    int i = sidx(h); if (i < 0) return 6;
    s8w(jft(psp) + h, 0xff); sft_drop(i); return 0;
}
int k_dup(int h, int to, int& out) {
    int i = sidx(h); if (i < 0) return 6;
    if (to < 0) { to = jft_free(psp); if (to < 0) return 4; }
    else { if (to >= jftn(psp)) return 6; if (to == h) { out = to; return 0; } k_close(to); }
    s8w(jft(psp) + to, i); sft[i]->refs++; sft_sync(i); out = to; return 0;
}
void k_inherit(u16 parent, u16 child) {
    for (int i = 0; i < 20; i++) {
        u8 s = i < jftn(parent) ? m8(jft(parent) + i) : 0xff;
        if (s < NSFT && sft[s] && !(sft[s]->mode & 0x80)) { s8w(lin(child, 0x18 + i), s); sft[s]->refs++; sft_sync(s); }
        else s8w(lin(child, 0x18 + i), 0xff);
    }
}
void k_close_all(u16 p) {
    for (int i = 0; i < jftn(p) && i < 256; i++) { u8 s = m8(jft(p) + i); if (s != 0xff) { s8w(jft(p) + i, 0xff); sft_drop(s); } }
}

static std::string conbuf;
int k_read(OFile* f, u8* b, u32 n, u32& got) {
    got = 0;
    switch (f->dev) {
    case D_FILE: {
        if ((f->mode & 7) == 1) return 5;
        s32 r = f->f->read(b, n); if (r < 0) return 5;
        got = r; return 0;
    }
    case D_CON:
        if (f->raw) { if (n) { b[0] = con_in(true); got = 1; } return 0; }
        if (conbuf.empty()) { conbuf = con_line(127) + "\r\n"; con_out(10); }
        got = std::min<u32>(n, conbuf.size()); memcpy(b, conbuf.data(), got); conbuf.erase(0, got);
        return 0;
    case D_CLOCK: {
        if (n < 6) return 0;
        int ms; time_t t = rtc_now(&ms); tm m; local_tm(&t, &m);
        u16 days = u16((t + m.tm_gmtoff) / 86400 - 3652);
        b[0] = days; b[1] = days >> 8; b[2] = m.tm_min; b[3] = m.tm_hour; b[4] = ms / 10; b[5] = m.tm_sec; got = 6; return 0;
    }
    default: return 0;
    }
}
int k_write(OFile* f, const u8* b, u32 n, u32& put) {
    put = n;
    switch (f->dev) {
    case D_FILE: {
        if ((f->mode & 7) == 0 && !f->raw) { put = 0; return 5; }
        if (!n) { f->f->trunc(); return 0; }
        s32 r = f->f->write(b, n); if (r < 0) { put = 0; return 5; }
        put = r; return 0;
    }
    case D_CON: for (u32 i = 0; i < n; i++) con_out(b[i]); return 0;
    default: return 0;
    }
}

// ---------------- find ----------------
struct Search { std::vector<DEntry> v; size_t i = 0; int d = 0; };
static std::map<u16, Search> searches;
static u16 search_id;
static u16 search_new(const DPath& p, u8 attr) {
    search_id = search_id % 4000 + 1;
    searches[search_id] = {find_all(p, attr), 0, p.d};
    return search_id;
}
static bool search_next(u16 id, DEntry& e) {
    auto i = searches.find(id);
    if (i == searches.end() || i->second.i >= i->second.v.size()) return false;
    e = i->second.v[i->second.i++]; return true;
}
static void fill_dta(const DEntry& e) {
    u32 a = far2lin(dta);
    p8(a + 0x15, e.attr); p16(a + 0x16, e.time); p16(a + 0x18, e.date); p32(a + 0x1a, e.size);
    char n[13] = {}; strncpy(n, e.name.c_str(), 12); gwrite(a + 0x1e, n, 13);
}

// ---------------- FCB ----------------
struct Fcb { u32 a; bool ext; u8 attr; };
static Fcb fcb_at(u32 a) { return g8(a) == 0xff ? Fcb{a + 7, true, g8(a + 6)} : Fcb{a, false, 0}; }
static std::string fcb_name(u32 a) { char b[11]; gread(a + 1, b, 11); return std::string(b, 11); }
static int fcb_drive(u32 a) { u8 d = g8(a); return d ? d - 1 : cur_drive; }
static bool fcb_path(u32 a, DPath& p) {
    int d = fcb_drive(a); if (!drive_get(d)) return false;
    p.d = d; p.p = join(drive_cwd(d), from_fcb(fcb_name(a))); return true;
}
static std::map<int, int> fcb_open;  // sft index -> generation
static OFile* fcb_file(u32 a) {
    int i = g8(a + 0x18);
    return fcb_open.count(i) && sft[i] ? sft[i].get() : nullptr;
}
static void fcb_fill(u32 a, OFile* f) {
    p8(a, (f->dev == D_FILE ? f->path.d : cur_drive) + 1);
    p16(a + 0xc, 0); p16(a + 0xe, 128);
    p32(a + 0x10, f->f ? f->f->size() : 0);
    p16(a + 0x14, f->f ? f->f->date : 0x2821); p16(a + 0x16, f->f ? f->f->time : 0);
}
static int fcb_bind(u32 a, std::shared_ptr<OFile> f) {
    if (fcb_open.size() > 40) { int o = fcb_open.begin()->first; fcb_open.erase(o); sft_drop(o); }
    fcb_fill(a, f.get());
    int i = sft_add(std::move(f)); if (i < 0) return -1;
    fcb_open[i] = 1; p8(a + 0x18, i);
    return i;
}
static u32 fcb_rec(u32 a) { u32 r = g16(a + 0xe); return r ? r : 128; }
static u32 fcb_rand(u32 a) { return fcb_rec(a) < 64 ? g32(a + 0x21) : g32(a + 0x21) & 0xffffff; }
static void fcb_setrand(u32 a, u32 v) { if (fcb_rec(a) < 64) p32(a + 0x21, v); else { p16(a + 0x21, v); p8(a + 0x23, v >> 16); } }
static u32 fcb_seq(u32 a) { return g16(a + 0xc) * 128u + g8(a + 0x20); }
static void fcb_setseq(u32 a, u32 v) { p16(a + 0xc, v / 128); p8(a + 0x20, v % 128); }

// Returns DOS FCB status; `cnt` in/out records.
static u8 fcb_io(u32 a, OFile* f, u32 rec, u32& cnt, bool wr) {
    u32 rs = fcb_rec(a), n = rs * cnt, got = 0, at = far2lin(dta);
    std::vector<u8> b(n);
    if (f->f) f->f->seek(s64(rec) * rs, 0);
    if (wr) {
        gread(at, b.data(), n);
        if (k_write(f, b.data(), n, got)) { cnt = 0; return 1; }
        if (f->f) p32(a + 0x10, f->f->size());
        cnt = got / rs; return got < n ? 1 : 0;
    }
    if (k_read(f, b.data(), n, got) || !got) { cnt = 0; return 1; }
    u32 full = got / rs;
    u8 st = got < n ? 1 : 0;
    if (got % rs) { full++; std::fill(b.begin() + got, b.end(), 0); st = 3; }
    gwrite(at, b.data(), full * rs);
    cnt = full; return st;
}
static void fcb_found(Fcb& f, u32 src, const DEntry& e, int d) {
    u32 o = far2lin(dta);
    if (f.ext) { u8 h[7]; gread(src, h, 7); gwrite(o, h, 7); o += 7; }
    u8 r[33] = {};
    r[0] = d + 1;
    std::string n = to_fcb(e.name);
    memcpy(r + 1, n.data(), 11); r[12] = e.attr;
    memcpy(r + 23, &e.time, 2); memcpy(r + 25, &e.date, 2); memcpy(r + 29, &e.size, 4);
    gwrite(o, r, 33);
}

void fcb_parse(u32 s, u32 f, u8 ctl, u32& end) {
    auto sep = [](u8 c) { return c && strchr(":.;,=+", c); };
    auto term = [&](u8 c) { return c <= ' ' || sep(c) || strchr("/\"[]<>|", c); };
    u8 res = 0;
    while (g8(s) == ' ' || g8(s) == 9) s++;
    if ((ctl & 1) && sep(g8(s))) { s++; while (g8(s) == ' ' || g8(s) == 9) s++; }
    if (g8(s) && g8(s + 1) == ':') {
        int d = toupper(g8(s)) - 'A';
        if (!drive_get(d)) res = 0xff;
        p8(f, d + 1); s += 2;
    } else if (!(ctl & 2)) p8(f, 0);
    auto part = [&](u32 o, int len, bool keep) {
        if (term(g8(s))) { if (!keep) for (int i = 0; i < len; i++) p8(o + i, ' '); return; }
        int i = 0;
        while (!term(g8(s))) {
            u8 c = toupper(g8(s++));
            if (c == '*') { for (; i < len; i++) p8(o + i, '?'); if (!res) res = 1; }
            else { if (c == '?' && !res) res = 1; if (i < len) p8(o + i++, c); }
        }
        for (; i < len; i++) p8(o + i, ' ');
    };
    part(f + 1, 8, ctl & 4);
    if (g8(s) == '.') { s++; part(f + 9, 3, ctl & 8); }
    else if (!(ctl & 8)) for (int i = 0; i < 3; i++) p8(f + 9 + i, ' ');
    end = s; AL(res);
}

static bool fcb_call(u8 fn) {
    u32 src = dsdx();
    if (fn == 0x29) { u32 e; fcb_parse(C.at(DS, C.si()), C.at(ES, C.di()), C.al(), e); SI(e - C.s[DS].base); return true; }
    Fcb F = fcb_at(src); u32 a = F.a;
    DPath p;
    switch (fn) {
    case 0x0f: case 0x16: {
        std::string nm = from_fcb(fcb_name(a));
        std::shared_ptr<OFile> f = device(nm);
        if (!f) {
            if (!fcb_path(a, p) || open_file(p.full(), 2, fn == 0x16, false, fn == 0x16, f)) { AL(0xff); return true; }
        }
        AL(fcb_bind(a, f) < 0 ? 0xff : 0); return true;
    }
    case 0x10: {
        int i = g8(a + 0x18);
        if (fcb_open.erase(i)) sft_drop(i);
        AL(0); return true;
    }
    case 0x11: {
        if (!fcb_path(a, p)) { AL(0xff); return true; }
        u16 id = search_new(p, F.attr); DEntry e;
        if (!search_next(id, e)) { AL(0xff); return true; }
        p16(a + 0x1c, id); fcb_found(F, src, e, p.d); AL(0); return true;
    }
    case 0x12: {
        u16 id = g16(a + 0x1c); DEntry e;
        if (!search_next(id, e)) { AL(0xff); return true; }
        fcb_found(F, src, e, searches[id].d); AL(0); return true;
    }
    case 0x13: {
        if (!fcb_path(a, p)) { AL(0xff); return true; }
        bool any = false;
        for (auto& e : find_all(p, 0)) if (!fs_remove({p.d, join(dir_of(p.p), e.name)})) any = true;
        AL(any ? 0 : 0xff); return true;
    }
    case 0x17: {
        if (!fcb_path(a, p)) { AL(0xff); return true; }
        std::string to = fcb_name(a + 0x10); bool any = false;
        for (auto& e : find_all(p, 0)) {
            std::string o = to_fcb(e.name), n = to;
            for (int i = 0; i < 11; i++) if (n[i] == '?') n[i] = o[i];
            if (!fs_rename({p.d, join(dir_of(p.p), e.name)}, {p.d, join(dir_of(p.p), from_fcb(n))})) any = true;
        }
        AL(any ? 0 : 0xff); return true;
    }
    case 0x23: {
        DEntry e;
        if (!fcb_path(a, p) || fs_stat(p, e)) { AL(0xff); return true; }
        u32 rs = fcb_rec(a); fcb_setrand(a, (e.size + rs - 1) / rs); AL(0); return true;
    }
    case 0x24: fcb_setrand(a, fcb_seq(a)); return true;
    }
    OFile* f = fcb_file(a);
    if (!f) { AL(1); if (fn == 0x27 || fn == 0x28) CX(0); return true; }
    u32 cnt = 1, rec;
    switch (fn) {
    case 0x14: case 0x15: rec = fcb_seq(a); AL(fcb_io(a, f, rec, cnt, fn == 0x15)); fcb_setseq(a, rec + cnt); return true;
    case 0x21: case 0x22: rec = fcb_rand(a); fcb_setseq(a, rec); AL(fcb_io(a, f, rec, cnt, fn == 0x22)); return true;
    case 0x27: case 0x28:
        rec = fcb_rand(a); cnt = C.cx();
        AL(fcb_io(a, f, rec, cnt, fn == 0x28)); CX(cnt);
        fcb_setrand(a, rec + cnt); fcb_setseq(a, rec + cnt); return true;
    }
    return false;
}

// ---------------- IOCTL ----------------
static void ioctl() {
    u8 fn = C.al();
    auto drv = [&](u8 n) { int d = n ? n - 1 : cur_drive; if (!drive_get(d)) { err(15); return -1; } return d; };
    OFile* f = k_file(C.bx());
    if ((fn <= 3 || fn == 6 || fn == 7 || fn == 0x0a || fn == 0x0c || fn == 0x10) && !f) { err(6); return; }
    switch (fn) {
    case 0x00:
        if (f->dev == D_FILE) DX(f->path.d);
        else {
            u16 at = m16(far2lin(f->devhdr ? f->devhdr : dev_header(f->dev)) + 4);
            u16 v = 0x80 | (at & 0x1f) | (at & 0x4000) | (f->raw ? 0x20 : 0);
            if (f->dev != D_NUL) v |= 0x40;
            DX(v);
        }
        AX(C.dx()); ok(); return;
    case 0x01: if (C.dh()) { err(0x0d); return; } if (f->dev != D_FILE) f->raw = C.dl() & 0x20; ok(); return;
    case 0x02: case 0x03:
        if (f->dev == D_EXT) { if (dmem_ioctl(f->devhdr, fn == 3, dsdx(), C.cx())) { AX(C.cx()); ok(); } else err(0x1f); } else err(1);
        return;
    case 0x04: case 0x05: if (drv(C.bl()) >= 0) err(1); return;
    case 0x06:
        if (f->dev == D_FILE) AL(f->f->seek(0, 1) < f->f->size() ? 0xff : 0);
        else if (f->dev == D_CON) AL(con_avail() ? 0xff : 0);
        else AL(f->dev == D_NUL ? 0 : 0xff);
        ok(); return;
    case 0x07: AL(0xff); ok(); return;
    case 0x08: { int d = drv(C.bl()); if (d < 0) return; if (drive_get(d)->cdrom) { err(0x0f); return; } AX(drive_get(d)->removable ? 0 : 1); ok(); return; }
    case 0x09: { int d = drv(C.bl()); if (d < 0) return; DX(drive_get(d)->cdrom ? 0x1000 : 0x0800); ok(); return; }
    case 0x0a: DX(f->dev == D_FILE && drive_get(f->path.d)->cdrom ? 0x8000 : 0); ok(); return;
    case 0x0b: ok(); return;
    case 0x0d: {
        int d = drv(C.bl()); if (d < 0) return;
        DDrive* D = drive_get(d); u32 a = dsdx();
        u16 spc, fr, bps, tot; D->space(spc, fr, bps, tot);
        switch (C.cl()) {
        case 0x60: {
            u8 b[0x20] = {};
            b[1] = 5; b[2] = 1; b[4] = 0xff; b[5] = 3;
            u8 bpb[] = {0, 2, u8(spc), 1, 0, 2, 0, 2, 0, 0, 0xf8, 0x80, 0, 63, 0, 16, 0, 63, 0, 0, 0};
            memcpy(b + 7, bpb, sizeof bpb);
            u32 total = u32(tot) * spc; memcpy(b + 0x1c, &total, 4);
            gwrite(a, b, sizeof b); ok(); return;
        }
        case 0x66: {
            u8 b[25] = {}; u32 s = D->serial(); memcpy(b + 2, &s, 4);
            std::string l = D->label(); if (l.empty()) l = "NO NAME"; l.resize(11, ' ');
            memcpy(b + 6, l.data(), 11); memcpy(b + 17, "FAT16   ", 8);
            gwrite(a, b, 25); ok(); return;
        }
        case 0x40: case 0x46: case 0x47: case 0x67: if (C.cl() == 0x67) p8(a + 1, 1); ok(); return;
        case 0x68: p8(a, 1); p8(a + 1, 2); ok(); return;
        }
        err(1); return;
    }
    case 0x0e: case 0x0f: if (drv(C.bl()) >= 0) { AL(0); ok(); } return;
    case 0x11: if (drv(C.bl()) >= 0) ok(); return;
    }
    err(1);
}

// ---------------- dispatch ----------------
#define TRY(x) do { int r_ = (x); if (r_) { err(r_); return true; } } while (0)

bool int21_file(u8 fn) {
    DPath p, q; DEntry e; int h;
    auto path = [&](DPath& o, u32 a) { std::string s = gstrz(a, 128); KTRACE("  path %s", s.c_str()); if (!canon(s, o)) { err(3); return false; } return true; };
    switch (fn) {
    case 0x0d: return true;
    case 0x0e: {
        if (drive_get(C.dl())) { cur_drive = C.dl(); cds_sync(); }
        int n = 5; for (int i = 5; i < 26; i++) if (drive_get(i)) n = i + 1;
        AL(n); return true;
    }
    case 0x0f: case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
    case 0x21: case 0x22: case 0x23: case 0x24: case 0x27: case 0x28: case 0x29: return fcb_call(fn);
    case 0x19: AL(cur_drive); return true;
    case 0x1a: dta = mkfar(C.s[DS].sel, C.dx()); return true;
    case 0x2f: setseg(ES, dta >> 16); BX(dta); return true;
    case 0x36: {
        int d = C.dl() ? C.dl() - 1 : cur_drive;
        DDrive* D = drive_get(d);
        if (!D) { AX(0xffff); return true; }
        u16 spc, fr, bps, tot; D->space(spc, fr, bps, tot);
        AX(spc); BX(fr); CX(bps); DX(tot); return true;
    }
    case 0x39: if (!path(p, dsdx())) return true; TRY(fs_mkdir(p)); ok(); return true;
    case 0x3a: if (!path(p, dsdx())) return true; TRY(fs_rmdir(p)); ok(); return true;
    case 0x3b: if (!path(p, dsdx())) return true; if (!drive_chdir(p.d, "\\" + p.p)) err(3); else ok(); return true;
    case 0x3c: TRY(k_open(gstrz(dsdx(), 128), 2, true, false, C.cl(), h)); AX(h); ok(); return true;
    case 0x3d: TRY(k_open(gstrz(dsdx(), 128), C.al(), false, false, 0, h)); AX(h); ok(); return true;
    case 0x3e: TRY(k_close(C.bx())); ok(); return true;
    case 0x3f: {
        OFile* f = k_file(C.bx()); if (!f) { err(6); return true; }
        std::vector<u8> b(C.cx()); u32 got;
        TRY(k_read(f, b.data(), b.size(), got));
        gwrite(dsdx(), b.data(), got); sft_sync(sidx(C.bx()));
        AX(got); ok(); return true;
    }
    case 0x40: {
        OFile* f = k_file(C.bx()); if (!f) { err(6); return true; }
        std::vector<u8> b(C.cx()); u32 put;
        gread(dsdx(), b.data(), b.size());
        TRY(k_write(f, b.data(), b.size(), put)); sft_sync(sidx(C.bx()));
        AX(put); ok(); return true;
    }
    case 0x41: if (!path(p, dsdx())) return true; TRY(fs_remove(p)); ok(); return true;
    case 0x42: {
        OFile* f = k_file(C.bx()); if (!f) { err(6); return true; }
        if (C.al() > 2) { err(1); return true; }
        s32 off = s32(u32(C.cx()) << 16 | C.dx());
        if (f->dev != D_FILE) { AX(0); DX(0); ok(); return true; }
        s64 r = f->f->seek(C.al() ? s64(off) : s64(u32(off)), C.al());
        if (r < 0) { err(0x19); return true; }
        sft_sync(sidx(C.bx()));
        AX(r); DX(r >> 16); ok(); return true;
    }
    case 0x43: {
        if (!path(p, dsdx())) return true;
        TRY(fs_stat(p, e));
        if (C.al() == 0) { CX(e.attr); AX(e.attr); ok(); }
        else if (C.al() == 1) { if (drive_get(p.d)->setattr(p.p, C.cl())) ok(); else err(5); }
        else err(1);
        return true;
    }
    case 0x44: ioctl(); return true;
    case 0x45: TRY(k_dup(C.bx(), -1, h)); AX(h); ok(); return true;
    case 0x46: TRY(k_dup(C.bx(), C.cx(), h)); ok(); return true;
    case 0x47: {
        int d = C.dl() ? C.dl() - 1 : cur_drive;
        if (!drive_get(d)) { err(15); return true; }
        gputz(C.at(DS, C.si()), drive_cwd(d)); AX(0x100); ok(); return true;
    }
    case 0x4e: {
        std::string s = gstrz(dsdx(), 128);
        KTRACE("  find %s attr %02x", s.c_str(), C.cl());
        if (!canon(s, p)) { err(3); return true; }
        if (p.p.empty() && !(C.cl() & DA_LABEL)) { err(3); return true; }
        if (C.cl() != DA_LABEL && !dir_of(p.p).empty() && fs_stat({p.d, dir_of(p.p)}, e)) { err(3); return true; }
        u16 id = search_new(p, C.cl());
        u32 a = far2lin(dta);
        p8(a, p.d + 1); gwrite(a + 1, to_fcb(base_of(p.p)).data(), 11); p8(a + 0xc, C.cl()); p16(a + 0xd, id);
        if (!search_next(id, e)) { err(18); return true; }
        fill_dta(e); AX(0); ok(); return true;
    }
    case 0x4f:
        if (!search_next(g16(far2lin(dta) + 0xd), e)) { err(18); return true; }
        fill_dta(e); AX(0); ok(); return true;
    case 0x56: if (!path(p, dsdx()) || !path(q, C.at(ES, C.di()))) return true; TRY(fs_rename(p, q)); ok(); return true;
    case 0x57: {
        OFile* f = k_file(C.bx()); if (!f) { err(6); return true; }
        if (C.al() == 0) { CX(f->f ? f->f->time : 0); DX(f->f ? f->f->date : 0x2821); ok(); }
        else if (C.al() == 1) { if (f->f) { f->f->time = C.cx(); f->f->date = C.dx(); } ok(); }
        else err(1);
        return true;
    }
    case 0x5a: {
        std::string s = gstrz(dsdx(), 128);
        if (!s.empty() && s.back() != '\\' && s.back() != '/') s += '\\';
        for (int i = 0; i < 100; i++) {
            char n[10]; snprintf(n, sizeof n, "T%07X", (unsigned)(arc4random() & 0xfffffff));
            int r = k_open(s + n, 2, true, true, 0, h);
            if (r == 80) continue;
            TRY(r); gputz(dsdx(), s + n); AX(h); ok(); return true;
        }
        err(5); return true;
    }
    case 0x5b: TRY(k_open(gstrz(dsdx(), 128), 2, true, true, C.cl(), h)); AX(h); ok(); return true;
    case 0x5c: if (!k_file(C.bx())) err(6); else ok(); return true;
    case 0x60: {
        std::string s = gstrz(C.at(DS, C.si()), 128);
        if (auto d = device(s)) { DPath t; canon(s, t); gputz(C.at(ES, C.di()), std::string(1, char('A' + std::max(t.d, 0))) + ":/" + d->name); ok(); return true; }
        if (!canon(s, p)) { err(3); return true; }
        gputz(C.at(ES, C.di()), p.full()); ok(); return true;
    }
    case 0x67: {
        int n = C.bx();
        if (n <= jftn(psp)) { ok(); return true; }
        n = std::min(n, 254);
        u16 seg = dos_alloc((n + 15) / 16); if (!seg) { err(8); return true; }
        memset(RAM + lin(seg, 0), 0xff, n); memcpy(RAM + lin(seg, 0), RAM + jft(psp), jftn(psp));
        s16w(lin(psp, 0x32), n); s32w(lin(psp, 0x34), mkfar(seg, 0)); ok(); return true;
    }
    case 0x68: case 0x6a: if (!k_file(C.bx())) err(6); else ok(); return true;
    case 0x69: {
        int d = C.bl() ? C.bl() - 1 : cur_drive;
        DDrive* D = drive_get(d); if (!D) { err(15); return true; }
        if (C.al() == 0) {
            u8 b[25] = {}; u32 s = D->serial(); memcpy(b + 2, &s, 4);
            std::string l = D->label(); if (l.empty()) l = "NO NAME"; l.resize(11, ' ');
            memcpy(b + 6, l.data(), 11); memcpy(b + 17, "FAT16   ", 8); gwrite(dsdx(), b, 25);
        }
        ok(); return true;
    }
    case 0x6c: {
        std::string s = gstrz(C.at(DS, C.si()), 128);
        u8 act = C.dl(); std::shared_ptr<OFile> f; int how = 1;
        bool exists = bool(device(s)) || (canon(s, p) && !fs_stat(p, e));
        if (exists) {
            if ((act & 15) == 0) { err(80); return true; }
            bool rep = (act & 15) == 2; how = rep ? 3 : 1;
            TRY(open_file(s, C.bl(), rep, false, rep, f));
        } else {
            if (!(act & 0x10)) { TRY(open_file(s, C.bl(), false, false, false, f)); }
            else { how = 2; TRY(open_file(s, C.bl(), true, false, true, f)); }
        }
        TRY(bind(f, h)); AX(h); CX(how); ok(); return true;
    }
    }
    return false;
}

void files_init() {
    sft.assign(NSFT, nullptr);
    sft_add(mkdev(D_AUX, "AUX")); sft_add(mkdev(D_CON, "CON")); sft_add(mkdev(D_PRN, "PRN"));
    const u8 t[5] = {1, 1, 1, 0, 2};
    sft[1]->refs = 3;
    for (int i = 0; i < 5; i++) s8w(lin(psp, 0x18 + i), t[i]);
    for (int i = 0; i < 3; i++) { sft[i]->refs += 100; sft_sync(i); }
}

}  // namespace dos
