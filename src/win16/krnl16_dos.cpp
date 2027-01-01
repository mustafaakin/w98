// DOS3Call and the software interrupts 16-bit programs use: 21h, 2Fh, 31h, 1Ah and friends.
#include "core16.h"
#include <ctime>
using namespace k16;

namespace {
struct Rg {
    Cpu16* c;
    u16 operator[](int r) const { return c->r[r]; }
    void set(int r, u32 v) { setreg16(c, r, v); }
    u8 lo(int r) const { return c->r[r]; }
    u8 hi(int r) const { return c->r[r] >> 8; }
    void slo(int r, u32 v) { c->r[r] = (c->r[r] & ~0xffu) | (v & 0xff); }
    void shi(int r, u32 v) { c->r[r] = (c->r[r] & ~0xff00u) | (v & 0xff) << 8; }
    void cf(bool on) { c->eflags = on ? c->eflags | 1 : c->eflags & ~1u; }
    u32 ptr(int s, int r) const { return lin16(mkseg(c->s[s], c->r[r])); }
    std::string str(int s, int r) const { return gstr(ptr(s, r)); }
    void pair(int h, int l, u32 v) { set(h, v >> 16); set(l, v); }
    u32 get2(int h, int l) const { return u32((*this)[h]) << 16 | (*this)[l]; }
};

u32 vec[256], exc[32], rvec[256];
u16 vecseg;
u32 lasterr;
std::map<char, std::string> cwds;

bool handle(Cpu16* c, u8 n);

void unhandled(Rg& r, u8 n) {
    static std::set<u32> seen;
    if (seen.insert(n << 16 | r[EAX]).second) logf("win16: unhandled int %02x ax=%04x bx=%04x cx=%04x dx=%04x", n, r[EAX], r[EBX], r[ECX], r[EDX]);
}
void fail(Rg& r, u32 e) { lasterr = e ? e : 1; r.set(EAX, lasterr); r.cf(true); }
void ok(Rg& r) { r.cf(false); }
char curdrive() { return toupper(vfs_cwd()[0]); }
bool drive_ok(char d) { return d == 'C' || d == 'D' || (d == 'E' && cd_present()); }
char drv(int n) { return n ? 'A' + n - 1 : curdrive(); }
std::string cwd_of(char d) { if (d == curdrive()) return vfs_cwd(); auto i = cwds.find(d); return i == cwds.end() ? std::string(1, d) + ":\\" : i->second; }
std::string label(char d) { return d == 'E' ? cd_label() : d == 'D' ? "GAMES" : "W98"; }
tm now_tm() { time_t t = time(nullptr); tm m; gmtime_r(&t, &m); return m; }

// ---- find first/next ----
struct Find { std::vector<VEntry> v; size_t i = 0; std::string dir; std::vector<u8> attr; };
std::map<u16, Find> finds; u16 findnext = 1;
bool wild(const char* p, const char* s) {
    for (; *p; p++, s++) {
        if (*p == '*') { while (p[1] == '*') p++; if (!p[1]) return true; for (; *s; s++) if (wild(p + 1, s)) return true; return wild(p + 1, s); }
        if (*p == '?') { if (!*s) { while (*p == '?') p++; return !*p || wild(p, s); } continue; }
        if (!*s || toupper((u8)*p) != toupper((u8)*s)) return false;
    }
    return !*s;
}
bool dos_match(std::string pat, const std::string& n) {
    if (pat == "*.*" || pat == "*") return true;
    if (pat.size() > 2 && pat.ends_with(".*")) { std::string b = pat.substr(0, pat.size() - 2); if (n.find('.') == n.npos && wild(b.c_str(), n.c_str())) return true; }
    if (pat.ends_with(".")) return n.find('.') == n.npos && wild(pat.substr(0, pat.size() - 1).c_str(), n.c_str());
    return wild(pat.c_str(), n.c_str());
}
u16 find_start(const std::string& spec, u8 attr, bool lfn, u32& err) {
    std::string f = vfs_full(spec);
    size_t s = f.rfind('\\');
    Find F; F.dir = f.substr(0, s + 1); std::string pat = f.substr(s + 1);
    if (!spec.empty() && spec.back() == '.' && !pat.ends_with(".")) pat += '.';
    VEntry de;
    if (!vfs_stat(F.dir, de) || !de.dir) { err = 3; return 0; }
    if ((attr & 8) && !lfn) {
        std::string l = upper(label(f[0]));
        if (!l.empty()) { if (l.size() > 8) l = l.substr(0, 8) + "." + l.substr(8, 3); F.v.push_back({l, false, 0, de.mtime}); F.attr.push_back(8); }
    }
    if (attr != 8) {
        if ((attr & 0x10) && F.dir.size() > 3) for (auto d : {".", ".."}) if (dos_match(pat, d)) { F.v.push_back({d, true, 0, de.mtime}); F.attr.push_back(0x10); }
        for (auto& e : vfs_list(F.dir)) {
            if (e.dir && !(attr & 0x10)) continue;
            if (dos_match(pat, short_name(e.name)) || (lfn && dos_match(pat, e.name))) { F.v.push_back(e); F.attr.push_back(dos_attr(F.dir, e)); }
        }
    }
    if (F.v.empty()) { err = 18; return 0; }
    u16 id = findnext++; if (findnext > 0x7fff) findnext = 1;
    if (finds.size() > 256) finds.erase(finds.begin());
    finds[id] = std::move(F); return id;
}
bool find_fill(u16 id, u32 dta) {
    auto it = finds.find(id); if (it == finds.end() || !dta) return false;
    Find& F = it->second;
    if (F.i >= F.v.size()) { finds.erase(it); return false; }
    auto& e = F.v[F.i]; u8 at = F.attr[F.i++];
    w8(dta, F.dir[0] - 'A' + 1); w16(dta + 0xd, 0x9831); w16(dta + 0xf, id);
    w8(dta + 0x15, at); w32(dta + 0x16, dos_time(e.mtime)); w32(dta + 0x1a, e.size);
    memset(gptr(dta + 0x1e), 0, 13);
    gstrcpy(dta + 0x1e, at == 8 ? e.name : short_name(e.name), 13);
    return true;
}
bool lfn_fill(u16 id, u32 o, bool dos) {
    auto it = finds.find(id); if (it == finds.end() || !o) return false;
    Find& F = it->second;
    if (F.i >= F.v.size()) return false;
    auto& e = F.v[F.i];
    memset(gptr(o), 0, 318);
    w32(o, F.attr[F.i++]);
    for (int k = 0; k < 3; k++) wr<u64>(o + 4 + 8 * k, dos ? dos_time(e.mtime) : ft_from_unix(e.mtime));
    w32(o + 0x20, e.size); gstrcpy(o + 0x2c, e.name, 260);
    std::string sn = short_name(e.name); if (sn != e.name) gstrcpy(o + 0x130, sn, 14);
    return true;
}

void ext_open(Rg& r, const std::string& p) {
    VEntry e; bool ex = vfs_stat(p, e);
    u16 act = r[EDX], h = 0xffff, res = 1;
    if (ex) {
        if ((act & 15) == 0) return fail(r, 80);
        if ((act & 15) == 2) { h = file_create16(p); res = 3; } else h = file_open16(p, r[EBX]);
    } else {
        if (!(act & 0x10)) return fail(r, 2);
        h = file_create16(p); res = 2;
    }
    if (h == 0xffff) return fail(r, cur->last_error);
    r.set(EAX, h); r.set(ECX, res);
}
bool chdir16(const std::string& p) {
    VEntry e; std::string f = vfs_full(p);
    if (!vfs_stat(f, e) || !e.dir) return false;
    if (f[0] == curdrive()) vfs_chdir(f); else cwds[f[0]] = f;
    return true;
}
void file_or_fail(Rg& r, u16 h) { if (h == 0xffff) fail(r, cur->last_error); else r.set(EAX, h); }
void bool_or_fail(Rg& r, bool b, u32 e) { if (!b) fail(r, e); }

void ioctl(Rg& r) {
    u16 bx = r[EBX];
    switch (r.lo(EAX)) {
    case 0:
        if (hfile32(bx) != 0xffffffff) { std::string p = k_handle_path(hfile32(bx)); r.set(EDX, p.empty() ? 2 : p[0] - 'A'); }
        else if (bx < 5) r.set(EDX, bx < 3 ? 0x80d3 : 0x80c0);
        else return fail(r, 6);
        r.set(EAX, r[EDX]); return;
    case 1: return;
    case 6: { VFile* f = handle_file(hfile32(bx)); r.slo(EAX, f && vfs_seek(f, 0, 1) < vfs_size(f) ? 0xff : 0); return; }
    case 7: r.slo(EAX, 0xff); return;
    case 8: { char d = drv(r.lo(EBX)); if (!drive_ok(d)) return fail(r, 15); r.set(EAX, d == 'E' ? 0 : 1); return; }
    case 9: { char d = drv(r.lo(EBX)); if (!drive_ok(d)) return fail(r, 15); r.set(EDX, d == 'E' ? 0x1000 : 0x0800); return; }
    case 0xa: r.set(EDX, 0); return;
    case 0xb: return;
    case 0xd:
        if (r.lo(ECX) == 0x66) {
            char d = drv(r.lo(EBX)); u32 o = r.ptr(S_DS, EDX); if (!o) return fail(r, 1);
            w16(o, 0); w32(o + 2, d == 'E' ? cd_serial() : 0x383b1dfc);
            char l[12]; snprintf(l, sizeof l, "%-11s", label(d).c_str()); memcpy(gptr(o + 6), l, 11);
            memcpy(gptr(o + 17), d == 'E' ? "CDROM   " : "FAT16   ", 8); return;
        }
        if (r.lo(ECX) == 0x4a || r.lo(ECX) == 0x6a || r.lo(ECX) == 0x4b || r.lo(ECX) == 0x6b) return;
        break;
    case 0xe: r.slo(EAX, 0); return;
    case 0xf: return;
    }
    unhandled(r, 0x21); fail(r, 1);
}

void lfn(Rg& r) {
    u32 err = 0;
    switch (r.lo(EAX)) {
    case 0x39: return bool_or_fail(r, vfs_mkdir(r.str(S_DS, EDX)), 5);
    case 0x3a: return bool_or_fail(r, vfs_rmdir(r.str(S_DS, EDX)), 5);
    case 0x3b: return bool_or_fail(r, chdir16(r.str(S_DS, EDX)), 3);
    case 0x41: return bool_or_fail(r, vfs_delete(r.str(S_DS, EDX)), 2);
    case 0x43: {
        std::string p = r.str(S_DS, EDX); VEntry e;
        if (!vfs_stat(p, e)) return fail(r, 2);
        switch (r.lo(EBX)) {
        case 0: r.set(ECX, dos_attr(p, e)); return;
        case 2: r.pair(EDX, EAX, e.size); return;
        case 4: case 6: case 8: { u32 t = dos_time(e.mtime); r.set(ECX, t); r.set(EDI, t >> 16); r.set(ESI, 0); return; }
        default: return;
        }
    }
    case 0x47: { char d = drv(r.lo(EDX)); if (!drive_ok(d)) return fail(r, 15); gstrcpy(r.ptr(S_DS, ESI), cwd_of(d).substr(3), 260); return; }
    case 0x4e: {
        u16 id = find_start(r.str(S_DS, EDX), r.lo(ECX), true, err); if (!id) return fail(r, err);
        lfn_fill(id, r.ptr(S_ES, EDI), r[ESI] == 1); r.set(EAX, id); r.set(ECX, 0); return;
    }
    case 0x4f: if (!lfn_fill(r[EBX], r.ptr(S_ES, EDI), r[ESI] == 1)) return fail(r, 18); r.set(ECX, 0); return;
    case 0xa1: finds.erase(r[EBX]); return;
    case 0x56: return bool_or_fail(r, vfs_move(r.str(S_DS, EDX), r.str(S_ES, EDI)), 5);
    case 0x60: gstrcpy(r.ptr(S_ES, EDI), vfs_full(r.str(S_DS, ESI)), 261); return;
    case 0x6c: return ext_open(r, r.str(S_DS, ESI));
    case 0xa0: r.set(EBX, 0x4006); r.set(ECX, 255); r.set(EDX, 260); if (r[ECX]) gstrcpy(r.ptr(S_ES, EDI), "FAT", 8); return;
    case 0xa6: {
        GBuf b(52); if (!k32("GetFileInformationByHandle", {hfile32(r[EBX]), b})) return fail(r, 6);
        if (u32 o = r.ptr(S_DS, EDX)) memcpy(gptr(o), gptr(b), 52); return;
    }
    }
    unhandled(r, 0x21); r.set(EAX, 0x7100); r.cf(true);
}

void int21(Rg& r) {
    u8 ah = r.hi(EAX), al = r.lo(EAX);
    static bool tr = getenv("W98_TRACE16") != nullptr;
    if (cfg.trace || tr) logf("int21 ax=%04x bx=%04x cx=%04x dx=%04x", r[EAX], r[EBX], r[ECX], r[EDX]);
    ok(r);
    switch (ah) {
    case 0x00: task_exit(0);
    case 0x02: case 0x06: if (ah == 6 && r.lo(EDX) == 0xff) { r.slo(EAX, 0); r.c->eflags |= 0x40; } return;
    case 0x01: case 0x07: case 0x08: r.slo(EAX, 13); return;
    case 0x09: { u32 p = r.ptr(S_DS, EDX); std::string s; while (p && r8(p) != '$' && s.size() < 1024) s += r8(p++); logf("dos: %s", s.c_str()); r.slo(EAX, '$'); return; }
    case 0x0b: r.slo(EAX, 0); return;
    case 0x0c: r.slo(EAX, 0); return;
    case 0x0d: return;
    case 0x0e: {
        char d = 'A' + r.lo(EDX);
        if (drive_ok(d) && d != curdrive()) { std::string n = cwd_of(d); cwds[curdrive()] = vfs_cwd(); vfs_chdir(n); }
        r.slo(EAX, 26); return;
    }
    case 0x19: r.slo(EAX, curdrive() - 'A'); return;
    case 0x1a: task.dta = mkseg(r.c->s[S_DS], r[EDX]); return;
    case 0x25: vec[al] = mkseg(r.c->s[S_DS], r[EDX]); return;
    case 0x2a: { tm m = now_tm(); r.set(ECX, m.tm_year + 1900); r.set(EDX, (m.tm_mon + 1) << 8 | m.tm_mday); r.slo(EAX, m.tm_wday); return; }
    case 0x2b: case 0x2d: r.slo(EAX, 0); return;
    case 0x2c: { tm m = now_tm(); r.set(ECX, m.tm_hour << 8 | m.tm_min); r.set(EDX, m.tm_sec << 8 | (now_ms() / 10) % 100); spin_check(20000); return; }
    case 0x2e: return;
    case 0x2f: r.c->s[S_ES] = task.dta >> 16; r.set(EBX, task.dta); return;
    case 0x30: { u32 v = version16() >> 16; r.set(EAX, (v & 0xff) << 8 | v >> 8); r.set(EBX, al == 1 ? 0 : 0xff00); r.set(ECX, 0); return; }
    case 0x33:
        switch (al) {
        case 0: case 2: r.slo(EDX, 0); return;
        case 1: return;
        case 5: r.slo(EDX, 3); return;
        case 6: { u32 v = version16() >> 16; r.set(EBX, (v & 0xff) << 8 | v >> 8); r.set(EDX, 0x1000); return; }
        }
        r.slo(EAX, 0xff); return;
    case 0x35: { u32 v = vec[al] ? vec[al] : int_vector_default(al); r.c->s[S_ES] = v >> 16; r.set(EBX, v); return; }
    case 0x36: {
        char d = drv(r.lo(EDX));
        if (!drive_ok(d)) { r.set(EAX, 0xffff); return; }
        if (d == 'E') { r.set(EAX, 1); r.set(EBX, 0); r.set(ECX, 2048); r.set(EDX, 0xffff); }
        else { r.set(EAX, 64); r.set(EBX, 20000); r.set(ECX, 512); r.set(EDX, 40000); }
        return;
    }
    case 0x37: r.slo(EDX, '/'); r.slo(EAX, 0); return;
    case 0x38: {
        u32 o = r.ptr(S_DS, EDX); if (!o || r[EDX] == 0xffff) return;
        memset(gptr(o), 0, 34); w8(o + 2, '$'); w8(o + 7, ','); w8(o + 9, '.'); w8(o + 0xb, '-'); w8(o + 0xd, ':'); w8(o + 0x10, 2);
        w32(o + 0x12, int_vector_default(0x23)); w8(o + 0x16, ',');
        r.set(EBX, 1); r.set(EAX, 1); return;
    }
    case 0x39: return bool_or_fail(r, vfs_mkdir(r.str(S_DS, EDX)), 5);
    case 0x3a: return bool_or_fail(r, vfs_rmdir(r.str(S_DS, EDX)), 5);
    case 0x3b: return bool_or_fail(r, chdir16(r.str(S_DS, EDX)), 3);
    case 0x3c: return file_or_fail(r, file_create16(r.str(S_DS, EDX)));
    case 0x3d: TRACE("dos open %s", r.str(S_DS, EDX).c_str()); return file_or_fail(r, file_open16(r.str(S_DS, EDX), al));
    case 0x3e: return bool_or_fail(r, !file_close16(r[EBX]), 6);
    case 0x3f: { s32 n = file_read16(r[EBX], r.ptr(S_DS, EDX), r[ECX]); if (n < 0) return fail(r, cur->last_error); r.set(EAX, n); return; }
    case 0x40: { s32 n = file_write16(r[EBX], r.ptr(S_DS, EDX), r[ECX]); if (n < 0) return fail(r, cur->last_error); r.set(EAX, n); return; }
    case 0x41: return bool_or_fail(r, vfs_delete(r.str(S_DS, EDX)), 2);
    case 0x42: { s32 n = file_seek16(r[EBX], r.get2(ECX, EDX), al); if (n == -1) return fail(r, cur->last_error); r.pair(EDX, EAX, n); return; }
    case 0x43: {
        std::string p = r.str(S_DS, EDX); VEntry e;
        if (p.empty() || !vfs_stat(p, e)) return fail(r, 2);
        if (al == 0) { r.set(ECX, dos_attr(p, e)); r.set(EAX, r[ECX]); }
        return;
    }
    case 0x44: return ioctl(r);
    case 0x45: return file_or_fail(r, file_dup16(r[EBX]));
    case 0x46: return bool_or_fail(r, file_dup16(r[EBX], r[ECX]) != 0xffff, 6);
    case 0x47: { char d = drv(r.lo(EDX)); if (!drive_ok(d)) return fail(r, 15); gstrcpy(r.ptr(S_DS, ESI), upper(cwd_of(d).substr(3)), 64); r.set(EAX, 0x100); return; }
    case 0x48: {
        u32 h = dos_galloc(u32(r[EBX]) << 4);
        if (!h) { r.set(EBX, dos_avail() >> 4); return fail(r, 8); }
        r.set(EAX, h); return;
    }
    case 0x49: dos_gfree(r.c->s[S_ES]); r.c->s[S_ES] = 0; return;
    case 0x4a: return;
    case 0x4b: { GStr g(r.str(S_DS, EDX)); logf("dos exec %s", gstr(g)); return bool_or_fail(r, k32("WinExec", {g, 1}) >= 32, 2); }
    case 0x4c: task_exit(al);
    case 0x4d: r.set(EAX, 0); return;
    case 0x4e: { u32 err; u16 id = find_start(r.str(S_DS, EDX), r.lo(ECX), false, err); if (!id) return fail(r, err); find_fill(id, lin16(task.dta)); r.set(EAX, 0); return; }
    case 0x4f: { u32 d = lin16(task.dta); if (!d || r16(d + 0xd) != 0x9831 || !find_fill(r16(d + 0xf), d)) return fail(r, 18); r.set(EAX, 0); return; }
    case 0x50: return;
    case 0x51: case 0x62: r.set(EBX, task.psp); return;
    case 0x54: r.slo(EAX, 0); return;
    case 0x56: return bool_or_fail(r, vfs_move(r.str(S_DS, EDX), r.str(S_ES, EDI)), 5);
    case 0x57: {
        u32 h = hfile32(r[EBX]); if (h == 0xffffffff) return fail(r, 6);
        std::string p = k_handle_path(h); VEntry e{};
        if (al & 1) { vfs_set_mtime(p, unix_time(r[EDX], r[ECX])); return; }
        vfs_stat(p, e); r.pair(EDX, ECX, dos_time(e.mtime)); return;
    }
    case 0x58: r.set(EAX, 0); return;
    case 0x59: r.set(EAX, lasterr); r.set(EBX, 0x0d04); r.shi(ECX, 1); return;
    case 0x5a: {
        u32 p = r.ptr(S_DS, EDX); std::string d = gstr(p);
        if (!d.empty() && d.back() != '\\') d += '\\';
        for (int i = 0; i < 100; i++) {
            char b[16]; snprintf(b, sizeof b, "T%07X", (now_ms() + i * 7919) & 0xfffffff);
            u16 h = file_create16(d + b, true);
            if (h != 0xffff) { gstrcpy(p, d + b, d.size() + 10); r.set(EAX, h); return; }
        }
        return fail(r, 5);
    }
    case 0x5b: return file_or_fail(r, file_create16(r.str(S_DS, EDX), true));
    case 0x5c: return;
    case 0x5d: if (al == 6) { static u16 sda; if (!sda) sda = galloc16(0x800, 0); r.c->s[S_DS] = sda; r.set(ESI, 0); r.set(ECX, 0x80); r.set(EDX, 0x1a); return; } break;
    case 0x5e: if (al == 0) { gstrcpy(r.ptr(S_DS, EDX), "W98            ", 16); r.set(ECX, 0x100); return; } break;
    case 0x60: gstrcpy(r.ptr(S_ES, EDI), upper(vfs_full(r.str(S_DS, ESI))), 128); return;
    case 0x65:
        if (al == 0x20) { r.slo(EDX, toupper(r.lo(EDX))); return; }
        if (al == 0x21 || al == 0x22) { u32 p = r.ptr(S_DS, EDX); for (u32 i = 0; p && (al == 0x21 ? i < r[ECX] : r8(p + i) != 0); i++) w8(p + i, toupper(r8(p + i))); return; }
        break;
    case 0x66: if (al == 1) { r.set(EBX, 437); r.set(EDX, 437); } return;
    case 0x67: case 0x68: case 0x6a: return;
    case 0x69: if (al == 0) { r.set(ECX, 0x0866); r.set(EAX, 0x440d); ioctl(r); r.set(EAX, 0); return; } break;
    case 0x6c: return ext_open(r, r.str(S_DS, ESI));
    case 0x71: return lfn(r);
    case 0xdc: r.slo(EAX, 0); return;
    }
    unhandled(r, 0x21); fail(r, 1);
}

void int2f(Rg& r) {
    u8 ah = r.hi(EAX), al = r.lo(EAX);
    switch (ah) {
    case 0x10: if (!al) r.slo(EAX, 0xff); return;
    case 0x15:
        if (!cd_present()) { if (!al) r.set(EBX, 0); return; }
        switch (al) {
        case 0x00: r.set(EBX, 1); r.set(ECX, 4); return;
        case 0x0b: r.set(EAX, r[ECX] == 4 ? 0x5ad8 : 0); r.set(EBX, 0xadad); return;
        case 0x0c: r.set(EBX, 0x0217); return;
        case 0x0d: if (u32 o = r.ptr(S_ES, EBX)) w8(o, 4); return;
        }
        break;
    case 0x16:
        switch (al) {
        case 0x00: r.set(EAX, (version16() & 0xffff) == 0x0a03 ? 0x0a03 : 0x0a04); return;
        case 0x0a: r.set(EAX, 0); r.set(EBX, (version16() & 0xffff) == 0x0a03 ? 0x030a : 0x040a); r.set(ECX, 3); return;
        case 0x80: case 0x89: sched_yield(); r.slo(EAX, 0); return;
        case 0x81: case 0x82: return;
        case 0x83: r.set(EBX, 1); return;
        case 0x84: r.c->s[S_ES] = 0; r.set(EDI, 0); return;  // no VxD entry points
        case 0x86: r.set(EAX, 0); return;
        case 0x87: r.set(EAX, 0); r.set(EBX, 1); r.slo(ECX, 4); r.set(EDX, 0x005a); r.set(ESI, 0); return;
        case 0x8e: case 0x8f: r.slo(EAX, 0); return;
        }
        break;
    case 0x43: r.slo(EAX, 0); return;
    case 0x4a: if (al == 0x10) return; break;
    case 0x11: case 0x12: case 0x1a: case 0x45: case 0x4b: case 0x7a: case 0xb7: case 0xb8: case 0xd7: case 0xfb: case 0xfe: return;
    }
    unhandled(r, 0x2f);
}

void get_desc(Seg16* s, u32 o) {
    u32 b = lin_to_dos(s->base), l = s->limit; u8 g = s->big ? 0x40 : 0;
    if (l > 0xfffff) { l >>= 12; g |= 0x80; }
    w16(o, l); w16(o + 2, b); w8(o + 4, b >> 16); w8(o + 5, s->code ? 0xfb : 0xf3); w8(o + 6, g | (l >> 16 & 15)); w8(o + 7, b >> 24);
}
void set_desc(Seg16* s, u32 o) {
    u32 l = r16(o) | (r8(o + 6) & 15) << 16; if (r8(o + 6) & 0x80) l = l << 12 | 0xfff;
    s->base = dos_to_lin(r16(o + 2) | r8(o + 4) << 16 | u32(r8(o + 7)) << 24);
    s->limit = l; s->code = r8(o + 5) & 8; s->big = r8(o + 6) & 0x40;
}
std::set<u32> dpmimem;

void int31(Rg& r) {
    u16 ax = r[EAX]; ok(r);
    auto err = [&](u16 e) { r.set(EAX, e); r.cf(true); };
    Seg16* s = seg_get(r[EBX]);
    switch (ax) {
    case 0x0000: { u16 n = seg_alloc_n(std::max<int>(r[ECX], 1)); if (!n) return err(0x8011); r.set(EAX, n); return; }
    case 0x0001:
        if (!s) return err(0x8022);
        for (int i : {S_ES, S_DS, S_FS, S_GS}) if ((r.c->s[i] | 1) == (r[EBX] | 1)) r.c->s[i] = 0;
        if (!gblock(r[EBX])) seg_free_one(r[EBX]);
        return;
    case 0x0002: { static std::map<u16, u16> m; u16& v = m[r[EBX]]; if (!v) v = seg_alloc(dosmem() + (u32(r[EBX]) << 4), 0x10000); r.set(EAX, v); return; }
    case 0x0003: r.set(EAX, 8); return;
    case 0x0006: if (!s) return err(0x8022); r.pair(ECX, EDX, lin_to_dos(s->base)); return;
    case 0x0007: if (!s) return err(0x8022); s->base = dos_to_lin(r.get2(ECX, EDX)); return;
    case 0x0008: if (!s) return err(0x8022); s->limit = r.get2(ECX, EDX); if (s->limit > 0xfffff) s->limit |= 0xfff; return;
    case 0x0009: if (!s) return err(0x8022); s->code = r[ECX] & 8; s->big = r[ECX] & 0x4000; return;
    case 0x000a: { if (!s) return err(0x8022); u16 n = seg_alloc_n(1); if (!n) return err(0x8011); *seg_get(n) = *s; seg_get(n)->code = false; r.set(EAX, n); return; }
    case 0x000b: if (!s || !r.ptr(S_ES, EDI)) return err(0x8022); get_desc(s, r.ptr(S_ES, EDI)); return;
    case 0x000c: if (!s || !r.ptr(S_ES, EDI)) return err(0x8022); set_desc(s, r.ptr(S_ES, EDI)); return;
    case 0x0100: { u32 h = dos_galloc(u32(r[EBX]) << 4); if (!h) { r.set(EBX, dos_avail() >> 4); return err(8); } r.pair(EAX, EDX, h); return; }
    case 0x0101: if (!dos_gfree(r[EDX])) return err(9); return;
    case 0x0200: r.pair(ECX, EDX, rvec[r.lo(EBX)]); return;
    case 0x0201: rvec[r.lo(EBX)] = r.get2(ECX, EDX); return;
    case 0x0202: r.pair(ECX, EDX, exc[r.lo(EBX) & 31] ? exc[r.lo(EBX) & 31] : int_vector_default(0x23)); return;
    case 0x0203: exc[r.lo(EBX) & 31] = r.get2(ECX, EDX); return;
    case 0x0204: r.pair(ECX, EDX, vec[r.lo(EBX)] ? vec[r.lo(EBX)] : int_vector_default(r.lo(EBX))); return;
    case 0x0205: vec[r.lo(EBX)] = r.get2(ECX, EDX); return;
    case 0x0300: {
        // Simulated real-mode interrupt: serve the register-only services.
        u32 o = r.ptr(S_ES, EDI); u8 n = r.lo(EBX); if (!o) return err(0x8021);
        Cpu16 t; const int map[8] = {EDI, ESI, EBP, -1, EBX, EDX, ECX, EAX};
        for (int i = 0; i < 8; i++) if (map[i] >= 0) t.r[map[i]] = r32(o + 4 * i);
        t.eflags = r16(o + 0x20);
        u8 ah = t.r[EAX] >> 8;
        bool safe = n == 0x1a || n == 0x11 || n == 0x12 || (n == 0x2f && !(ah == 0x15 && (t.r[EAX] & 0xff) == 0xd)) ||
                    (n == 0x21 && (ah == 0x30 || ah == 0x2a || ah == 0x2c || ah == 0x19 || ah == 0x36 || ah == 0x33 || ah == 0x44));
        if (!safe) { logf("win16: DPMI real-mode int %02x ax=%04x unsupported", n, t.r[EAX] & 0xffff); return err(0x8001); }
        handle(&t, n);
        for (int i = 0; i < 8; i++) if (map[i] >= 0) w32(o + 4 * i, t.r[map[i]]);
        w16(o + 0x20, t.eflags); return;
    }
    case 0x0400: r.set(EAX, 0x005a); r.set(EBX, 5); r.slo(ECX, 4); r.set(EDX, 0x0870); return;
    case 0x0500: {
        u32 o = r.ptr(S_ES, EDI); if (!o) return err(0x8021);
        u32 v[12] = {64 << 20, 16384, 16384, 32768, 32768, 16384, 32768, 16384, 16384, ~0u, ~0u, ~0u};
        memcpy(gptr(o), v, 48); return;
    }
    case 0x0501: { u32 p = galloc(r.get2(EBX, ECX)); if (!p) return err(0x8013); dpmimem.insert(p); r.pair(EBX, ECX, p); r.pair(ESI, EDI, p); return; }
    case 0x0502: { u32 p = r.get2(ESI, EDI); if (!dpmimem.erase(p)) return err(0x8023); gfree(p); return; }
    case 0x0503: { u32 p = r.get2(ESI, EDI); if (!dpmimem.erase(p)) return err(0x8023); u32 q = grealloc(p, r.get2(EBX, ECX)); if (!q) { dpmimem.insert(p); return err(0x8013); } dpmimem.insert(q); r.pair(EBX, ECX, q); r.pair(ESI, EDI, q); return; }
    case 0x0600: case 0x0601: case 0x0602: case 0x0603: case 0x0702: case 0x0703: return;
    case 0x0604: r.pair(EBX, ECX, 4096); return;
    case 0x0900: case 0x0901: case 0x0902: r.slo(EAX, 1); return;
    case 0x0e00: r.set(EAX, 0x4d); return;
    }
    unhandled(r, 0x31); err(0x8001);
}

u8 bcd(int v) { return (v / 10) << 4 | v % 10; }
void int1a(Rg& r) {
    tm m = now_tm();
    switch (r.hi(EAX)) {
    case 0: {
        u32 ms = ((m.tm_hour * 60 + m.tm_min) * 60 + m.tm_sec) * 1000 + now_ms() % 1000;
        r.pair(ECX, EDX, u64(ms) * 182065 / 10000000); r.slo(EAX, 0); spin_check(20000); return;
    }
    case 1: return;
    case 2: r.set(ECX, bcd(m.tm_hour) << 8 | bcd(m.tm_min)); r.set(EDX, bcd(m.tm_sec) << 8); ok(r); return;
    case 4: r.set(ECX, bcd((m.tm_year + 1900) / 100) << 8 | bcd(m.tm_year % 100)); r.set(EDX, bcd(m.tm_mon + 1) << 8 | bcd(m.tm_mday)); ok(r); return;
    }
    unhandled(r, 0x1a); r.cf(true);
}

bool handle(Cpu16* c, u8 n) {
    Rg r{c};
    switch (n) {
    case 0x21: int21(r); return true;
    case 0x2f: int2f(r); return true;
    case 0x31: int31(r); return true;
    case 0x1a: int1a(r); return true;
    case 0x20: task_exit(0);
    case 0x11: r.set(EAX, 0x27); return true;
    case 0x12: r.set(EAX, 640); return true;
    case 0x10:
        if (r.hi(EAX) == 0x0f) { r.set(EAX, 0x5003); r.shi(EBX, 0); }
        else if (r.hi(EAX) == 0x12 && r.lo(EBX) == 0x10) { r.set(EBX, 3); r.set(ECX, 9); }
        else if (r[EAX] == 0x1a00) { r.slo(EAX, 0x1a); r.set(EBX, 8); }
        else if (r[EAX] == 0x4f00) r.set(EAX, 0x0100);
        else unhandled(r, n);
        return true;
    case 0x15:
        if (r.hi(EAX) == 0x88) { r.set(EAX, 0xfc00); ok(r); return true; }
        if (r.hi(EAX) == 0x86) { sched_sleep(r.get2(ECX, EDX) / 1000); ok(r); return true; }
        r.shi(EAX, 0x86); r.cf(true); return true;
    case 0x16:
        if ((r.hi(EAX) & 0xf) == 1) c->eflags |= 0x40;
        else if ((r.hi(EAX) & 0xf) == 2) r.slo(EAX, 0);
        else r.set(EAX, 0x1c0d);
        return true;
    case 0x25: case 0x26: r.set(EAX, 0x8002); r.cf(true); return true;
    case 0x33: r.set(EAX, 0); r.set(EBX, 0); return true;
    case 0x03: logf("win16: int 3 at %04x:%04x", c->s[S_CS], c->eip); return true;
    case 0x04: case 0x1c: case 0x23: case 0x24: case 0x28: case 0x2a: return true;
    case 0x41: if (r[EAX] == 0x4f) r.set(EAX, 0); return true;  // no debugger
    case 0x5c: r.slo(EAX, 0xfb); return true;
    }
    return false;
}
}  // namespace

namespace k16 {
// Default handlers live in a code segment: int n; iret. Programs chain to them.
u32 int_vector_default(u8 n) {
    if (!vecseg) {
        vecseg = galloc16(0x400, 0, 0, true);
        u32 b = lin16(mkseg(vecseg, 0));
        for (int i = 0; i < 256; i++) {
            u32 p = b + 4 * i;
            if (i == 0x23 || i == 0x24 || i == 0x1c || i < 8) { w8(p, 0xcf); continue; }
            w8(p, 0xcd); w8(p + 1, i); w8(p + 2, 0xcf);
        }
    }
    return mkseg(vecseg, 4 * n);
}
bool int16(Cpu16* c, u8 n) {
    if (vecseg && c->s[S_CS] == vecseg) {
        // Chained call: return status flags through the iret frame.
        bool h = handle(c, n);
        u32 f = stack_lin(c) + 4;
        w16(f, (r16(f) & ~0x8d5) | (c->eflags & 0x8d5));
        return h || n >= 8;
    }
    if (u32 v = vec[n]; v && (v >> 16) != vecseg && n != 0x21 && n != 0x2f && n != 0x31 && seg_get(v >> 16)) {
        if (n == 0) ONCE("win16: divide error delivered to the program's handler");
        push16(c, c->eflags); push16(c, c->s[S_CS]); push16(c, c->eip);
        c->s[S_CS] = v >> 16; c->eip = v & 0xffff; return true;
    }
    if (n < 8 && n != 3 && n != 4) return false;
    if (handle(c, n)) return true;
    Rg r{c}; unhandled(r, n);
    return cfg.lenient;
}
}

K16(102, DOS3Call, "!") { Rg r{a.c}; int21(r); return 0; }
K16(103, NetBIOSCall, "!") { Rg r{a.c}; r.slo(EAX, 0xfb); return 0; }
