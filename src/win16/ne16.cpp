// NE (16-bit executable) loader, module table, resources and task startup.
#include "core16.h"

using namespace k16;

namespace k16 {
std::vector<Mod16*> mods;
static std::vector<std::function<void(u16, bool)>>& hooks() { static std::vector<std::function<void(u16, bool)>> h; return h; }
static std::vector<std::string> loading;

namespace {
struct Img {
    const std::vector<u8>& d;
    u8 B(u32 o) const { return o < d.size() ? d[o] : 0; }
    u16 W(u32 o) const { u16 v = 0; if (u64(o) + 2 <= d.size()) memcpy(&v, &d[o], 2); return v; }
    u32 D(u32 o) const { u32 v = 0; if (u64(o) + 4 <= d.size()) memcpy(&v, &d[o], 4); return v; }
    std::string P(u32 o) const { u32 n = B(o); if (u64(o) + 1 + n > d.size()) return ""; return std::string((const char*)&d[o + 1], n); }
};
u32 db(Mod16* m) { return lin16(mkseg(m->hmod, 0)); }
std::string base_of(const std::string& p) { size_t s = p.find_last_of("\\/:"); return s == p.npos ? p : p.substr(s + 1); }
std::string dir_of(const std::string& p) { size_t s = p.rfind('\\'); return s == p.npos ? "" : p.substr(0, s + 1); }
bool has_path(const std::string& p) { return p.find_first_of("\\/:") != p.npos; }
bool has_ext(const std::string& p) { return base_of(p).find('.') != std::string::npos; }
}

std::string find_file16(const std::string& n) {
    VEntry e;
    auto ok = [&](const std::string& p) { return vfs_stat(p, e) && !e.dir; };
    if (n.empty()) return "";
    if (has_path(n)) return ok(n) ? vfs_full(n) : "";
    std::vector<std::string> dirs;
    for (auto it = loading.rbegin(); it != loading.rend(); ++it) dirs.push_back(*it);
    if (g_exe) dirs.push_back(dir_of(g_exe->path));
    dirs.push_back(vfs_cwd() + "\\");
    dirs.push_back("C:\\WINDOWS\\SYSTEM\\"); dirs.push_back("C:\\WINDOWS\\");
    for (auto& d : split_str(k_env_get("PATH"), ';')) if (!d.empty()) dirs.push_back(d + "\\");
    for (auto& d : dirs) if (!d.empty() && ok(d + n)) return vfs_full(d + n);
    return "";
}

static const std::set<std::string> core_mods = {"KERNEL", "USER", "GDI", "KEYBOARD", "SYSTEM", "SOUND", "DISPLAY", "MOUSE", "COMM",
    "MMSYSTEM", "TOOLHELP", "WIN87EM", "SHELL", "COMMDLG", "LZEXPAND", "VER", "DDEML", "MSVIDEO", "STRESS"};

static Mod16* builtin_mod(const std::string& n) {
    for (auto* m : mods) if (m->builtin && m->name == n) return m;
    auto* m = new Mod16; m->name = n; m->builtin = true; m->inited = m->attached = true; m->flags = 0x8001; m->expver = 0x400; m->refs = 1;
    static const std::map<std::string, std::string> files = {{"KERNEL", "KRNL386.EXE"}, {"USER", "USER.EXE"}, {"GDI", "GDI.EXE"},
        {"KEYBOARD", "KEYBOARD.DRV"}, {"SYSTEM", "SYSTEM.DRV"}, {"SOUND", "MMSOUND.DRV"}, {"DISPLAY", "DISPLAY.DRV"}, {"MOUSE", "MOUSE.DRV"}, {"COMM", "COMM.DRV"}};
    auto f = files.find(n);
    m->path = "C:\\WINDOWS\\SYSTEM\\" + (f != files.end() ? f->second : n + ".DLL");
    m->hmod = m->hinst = galloc16(0x400, 0);
    GBlock* b = gblock(m->hmod); b->owner = m->hmod; b->kind = 3;
    u32 d = b->base;
    w16(d, 0x454e); w16(d + 2, 1); w16(d + 0xc, 0x8001); w16(d + 0x22, 0x40); w16(d + 0x26, 0x60); w16(d + 0x28, 0x80);
    w16(d + 0x2a, 0x80); w16(d + 4, 0x90); w16(d + 0xa, 0x100); w16(d + 0x3e, 0x400); w8(d + 0x36, 2);
    w8(d + 0x60, n.size()); memcpy(gptr(d + 0x61), n.data(), n.size());
    w8(d + 0x100, 136); w8(d + 0x101, 1); gstrcpy(d + 0x108, m->path, 128);
    mods.push_back(m);
    return m;
}

Mod16* mod_of(u16 h) {
    if (h < 32) return nullptr;
    if (task.htask && ((h | 1) == task.htask || (h | 1) == task.psp)) return task.exe;
    GBlock* b = gblock(h); if (!b) return nullptr;
    for (auto* m : mods) if (m->hmod == b->owner || m->hmod == b->sel) return m;
    return nullptr;
}
Mod16* mod_by_name(const std::string& n0) {
    std::string b = upper(base_of(n0));
    for (auto* m : mods) if (m->name == b) return m;
    for (auto* m : mods) if (upper(base_of(m->path)) == b) return m;
    std::string c = canon_mod(b);
    for (auto* m : mods) if (m->builtin && m->name == c) return m;
    if (core_mods.count(c) || (builtin_known(c) && builtin_has_impl(c))) return builtin_mod(c);
    return nullptr;
}

u32 mod_entry(Mod16* m, int ord) {
    if (!m) return 0;
    if (m->builtin) return api16_addr(m->name.c_str(), ord);
    if (ord <= 0 || ord >= int(m->entries.size()) || !m->entries[ord].used) return 0;
    auto& e = m->entries[ord];
    if (e.seg == 0xfe) return mkseg(0xffff, e.off);
    if (!e.seg || e.seg > m->segs.size()) return 0;
    return mkseg(m->segs[e.seg - 1].sel, e.off);
}
u32 mod_export(Mod16* m, const std::string& n) {
    if (!m) return 0;
    if (n.size() > 1 && n[0] == '#') return mod_entry(m, atoi(n.c_str() + 1));
    if (m->builtin) return api16_addr(m->name.c_str(), 0, n.c_str());
    auto it = m->names.find(upper(n));
    return it == m->names.end() ? 0 : mod_entry(m, it->second);
}

void mod_patch_prologs(Mod16* m, int sn) {
    if (!m->autodata || m->autodata > m->segs.size()) return;
    NeSeg& s = m->segs[sn - 1];
    u16 dg = m->segs[m->autodata - 1].sel;
    if ((s.flags & 1) || !s.sel || !dg) return;
    u32 base = lin16(mkseg(s.sel, 0)), lim = gmem_size(s.sel);
    for (auto& e : m->entries) {
        if (!e.used || e.seg != sn || e.off + 3u > lim) continue;
        u32 f = base + e.off;
        if (r8(f + 2) != 0x90) continue;
        if (r16(f) == 0x581e) w16(f, 0xd88c);
        if (r16(f) != 0xd88c) continue;
        if (e.flags & 2) { w8(f, 0xb8); w16(f + 1, dg); }
        else if ((m->flags & 2) && (e.flags & 1)) w16(f, 0x9090);
    }
}

static void sync_seg(Mod16* m, int i) {
    u32 d = db(m), e = d + r16(d + 0x22) + 10 * i;
    w16(e + 4, m->segs[i].flags); w16(e + 8, m->segs[i].sel);
}

static bool relocate(Mod16* m, int si, u32 at) {
    Img I{m->file};
    NeSeg& s = m->segs[si];
    u32 base = lin16(mkseg(s.sel, 0)), lim = gmem_size(s.sel);
    u32 impt = m->ne + I.W(m->ne + 0x2a);
    int n = I.W(at);
    for (int k = 0; k < n; k++) {
        u32 r = at + 2 + 8 * k;
        u8 type = I.B(r) & 0x7f, fl = I.B(r + 1);
        u16 off = I.W(r + 2), t1 = I.W(r + 4), t2 = I.W(r + 6);
        u32 addr = 0;
        switch (fl & 3) {
        case 0:
            if ((t1 & 0xff) == 0xff) addr = mod_entry(m, t2);
            else if ((t1 & 0xff) && (t1 & 0xff) <= m->segs.size()) addr = mkseg(m->segs[(t1 & 0xff) - 1].sel, t2);
            break;
        case 1: case 2: {
            Mod16* d = t1 && t1 <= m->deps.size() ? m->deps[t1 - 1] : nullptr;
            if (!d) break;
            std::string nm = (fl & 3) == 2 ? I.P(impt + t2) : "";
            if (d->builtin) {
                addr = builtin_import(d->name, (fl & 3) == 1 ? t2 : 0, nm);
                if (d->name == "KERNEL" && ((fl & 3) == 1 ? t2 == 91 : upper(nm) == "INITTASK")) m->inittask = true;
            }
            else {
                addr = (fl & 3) == 1 ? mod_entry(d, t2) : mod_export(d, nm);
                if (!addr) {
                    logf("win16: %s imports missing %s.%s", m->name.c_str(), d->name.c_str(), nm.empty() ? std::to_string(t2).c_str() : nm.c_str());
                    addr = builtin_import("?" + d->name, (fl & 3) == 1 ? t2 : 0, nm);
                }
            }
            break;
        }
        case 3: continue;  // floating point emulator fixups: real x87 code stays in place
        }
        bool add = fl & 4;
        for (int guard = 0; guard < 0x8000; guard++) {
            if (off + 1u >= lim && type != 0) break;
            u32 p = base + off;
            u16 next = r16(p);
            switch (type) {
            case 0: w8(p, add ? r8(p) + addr : addr); break;
            case 2: w16(p, addr >> 16); break;
            case 3: w16(p, add ? r16(p) + addr : addr); w16(p + 2, addr >> 16); break;
            case 5: w16(p, add ? r16(p) + addr : addr); break;
            case 11: w32(p, (add ? r32(p) : 0) + (addr & 0xffff)); w16(p + 4, addr >> 16); break;
            case 13: w32(p, (add ? r32(p) : 0) + (addr & 0xffff)); break;
            default: logf("win16: %s unknown relocation type %d", m->name.c_str(), type); return false;
            }
            if (add || next == 0xffff || next == off) break;
            off = next;
        }
    }
    return true;
}

static void load_seg(Mod16* m, int i) {
    NeSeg& s = m->segs[i];
    Img I{m->file};
    if (s.filepos) {
        u32 pos = u32(s.filepos) << m->align, len = s.size ? s.size : 0x10000;
        u32 base = lin16(mkseg(s.sel, 0)), cap = gmem_size(s.sel);
        u32 avail = pos < m->file.size() ? std::min<u32>(len, m->file.size() - pos) : 0;
        if (s.flags & 8) {  // iterated
            u32 o = 0, q = pos;
            while (q + 4 <= pos + avail) {
                u32 rep = I.W(q), l = I.W(q + 2); q += 4;
                if (!l || q + l > pos + avail) break;
                while (rep-- && o + l <= cap) { memcpy(gptr(base + o), &m->file[q], l); o += l; }
                q += l;
            }
        } else if (avail) memcpy(gptr(base), &m->file[pos], std::min(avail, cap));
        s.flags |= 4;
        mod_patch_prologs(m, i + 1);
        if (s.flags & 0x100) relocate(m, i, pos + len);
    }
    s.flags |= 4;
    sync_seg(m, i);
}

static NeId ne_id(const Img& I, u32 tab, u16 v) {
    NeId r; if (v & 0x8000) r.id = v & 0x7fff; else r.s = upper(I.P(tab + v)); return r;
}

static Mod16* build(std::vector<u8>&& file, const std::string& path) {
    auto* m = new Mod16; m->file = std::move(file); m->path = upper(path);
    Img I{m->file};
    u32 ne = m->ne = I.D(0x3c);
    auto H = [&](u32 o) { return I.W(ne + o); };
    m->flags = H(0xc); m->autodata = H(0xe); m->heap = H(0x10); m->stack = H(0x12);
    m->csip = I.D(ne + 0x14); m->sssp = I.D(ne + 0x18);
    m->align = H(0x32) ? H(0x32) : 9; m->expver = H(0x3e);
    if (!m->lib() && m->stack < 0x1400) m->stack = 0x1400;
    int nseg = H(0x1c), nmod = H(0x1e);
    u32 segt = H(0x22), rsrc = H(0x24), rest = H(0x26), modt = H(0x28), impt = H(0x2a), entt = H(4), entl = H(6);
    for (int i = 0; i < nseg; i++) {
        u32 o = ne + segt + 8 * i;
        m->segs.push_back({I.W(o), I.W(o + 2), u16(I.W(o + 4) & ~6), I.W(o + 6), 0});
    }
    auto names = [&](u32 o, std::string& first) {
        for (int k = 0; I.B(o); k++) {
            std::string s = I.P(o); o += 1 + I.B(o);
            if (!k) first = s; else m->names.emplace(upper(s), I.W(o));
            o += 2;
        }
    };
    names(ne + rest, m->name); m->name = upper(m->name);
    u32 nrl = H(0x20), nro = I.D(ne + 0x2c);
    if (nrl) names(nro, m->desc);
    // entry table
    m->entries.resize(1);
    for (u32 o = ne + entt; I.B(o) && o < ne + entt + std::max<u32>(entl, 1) + 0x10000 && m->entries.size() < 0x10000;) {
        int cnt = I.B(o); u8 ty = I.B(o + 1); o += 2;
        for (int k = 0; k < cnt; k++) {
            NeEntry e;
            if (ty == 0xff) { e = {I.B(o + 3), I.B(o), I.W(o + 4), true}; o += 6; }
            else if (ty) { e = {ty, I.B(o), I.W(o + 1), true}; o += 3; }
            m->entries.push_back(e);
        }
    }
    // In-memory module database in the layout Windows uses; some programs read it directly.
    u32 rlen = rest > rsrc ? rest - rsrc : 0, nlen = modt > rest ? modt - rest : 0, ilen = entt > impt ? entt - impt : 0;
    u32 total = 0x40 + 10 * nseg + rlen + nlen + 2 * nmod + ilen + 16 + 11 * m->entries.size() + 300;
    m->hmod = galloc16(std::min<u32>(total, 0xfff0), 0);
    if (!m->hmod) { delete m; return nullptr; }
    gblock(m->hmod)->owner = m->hmod; gblock(m->hmod)->kind = 3;
    u32 d = db(m);
    memcpy(gptr(d), &m->file[ne], 0x40);
    w16(d + 2, 1); w16(d + 6, 0); w16(d + 8, 0); w16(d + 0x12, m->stack); w16(d + 0x32, m->align); w32(d + 0x38, 0);
    u32 o = 0x40;
    auto copy = [&](u32 src, u32 n) { if (n && ne + src + n <= m->file.size() && o + n < 0xfff0) memcpy(gptr(d + o), &m->file[ne + src], n); };
    w16(d + 0x22, o);
    for (int i = 0; i < nseg; i++, o += 10) memcpy(gptr(d + o), &m->file[ne + segt + 8 * i], 8);
    if (m->autodata) w16(d + 8, 0x40 + 10 * (m->autodata - 1));
    w16(d + 0x24, rlen ? o : 0);
    if (rlen) {
        copy(rsrc, rlen);
        u32 tab = ne + rsrc, q = tab + 2; int sh = I.W(tab);
        while (q + 8 <= tab + rlen && I.W(q)) {
            NeType t; t.id = ne_id(I, tab, I.W(q)); t.h = o + (q - tab);
            int cnt = I.W(q + 2), ti = m->types.size();
            w32(d + t.h + 4, res_defhandler());
            m->types.push_back(t);
            q += 8;
            for (int k = 0; k < cnt; k++, q += 12) {
                NeRes r; r.type = ti; r.off = u32(I.W(q)) << sh; r.size = u32(I.W(q + 2)) << sh; r.flags = I.W(q + 4);
                r.name = ne_id(I, tab, I.W(q + 6)); r.h = o + (q - tab);
                if (r.off >= m->file.size()) r.size = 0; else r.size = std::min<u32>(r.size, m->file.size() - r.off);
                w32(d + r.h + 8, 0);
                m->res.push_back(r);
            }
        }
        o += rlen;
    }
    w16(d + 0x26, o); copy(rest, nlen); o += nlen;
    w16(d + 0x28, o); o += 2 * nmod;
    w16(d + 0x2a, o); copy(impt, ilen); o += ilen;
    w16(d + 4, o);
    {
        u32 prev = 0;
        for (size_t i = 1; i < m->entries.size();) {
            if (!m->entries[i].used) { i++; continue; }
            size_t j = i; while (j < m->entries.size() && m->entries[j].used) j++;
            if (o + 6 + 5 * (j - i) + 300 > 0xfff0) break;
            if (prev) w16(d + prev + 4, o);
            prev = o; w16(d + o, i - 1); w16(d + o + 2, j - 1); o += 6;
            for (; i < j; i++, o += 5) { auto& e = m->entries[i]; w8(d + o, e.seg); w8(d + o + 1, e.flags); w8(d + o + 2, e.seg); w16(d + o + 3, e.off); }
        }
        if (!prev) o += 6;
    }
    w16(d + 0xa, o); w8(d + o, 8 + m->path.size()); w8(d + o + 1, 1); gstrcpy(d + o + 8, m->path, 256);
    if (nrl && nro + nrl <= m->file.size()) {
        m->nrnames = galloc16(nrl + 1, 0, m->hmod);
        memcpy(gptr(lin16(mkseg(m->nrnames, 0))), &m->file[nro], nrl);
        w16(d + 0x3a, m->nrnames);
    }
    m->refs = 1;
    mods.push_back(m);
    return m;
}

static void destroy(Mod16* m) {
    std::erase(mods, m);
    for (auto& r : m->res) if (r.lin) gfree(r.lin);
    for (GBlock* b : gblocks()) if (b->owner == m->hmod || b->sel == m->hmod) gmem_free(b->sel);
    delete m;
}

static bool self_load(Mod16* m) {
    load_seg(m, 0);
    u32 h = lin16(mkseg(m->segs[0].sel, 0));
    if (r16(h) != 0x3041) { logf("win16: %s has an unknown self-loader", m->name.c_str()); return false; }
    logf("win16: %s is self-loading", m->name.c_str());
    w32(h + 0x10, api16_addr("KERNEL", 668)); w32(h + 0x14, api16_addr("KERNEL", 667)); w32(h + 0x24, api16_addr("KERNEL", 403));
    u16 f = file_open16(m->path, 0);
    call16(r32(h + 4), "ww", {m->hmod, f});
    u32 d = db(m);
    for (size_t i = 0; i < m->segs.size(); i++) {
        u32 e = d + 0x40 + 10 * i;
        if (i && !r16(e + 8)) w16(e + 8, call16(r32(h + 8), "www", {m->hmod, f, u32(i + 1)}));
        m->segs[i].sel = r16(e + 8) ? r16(e + 8) | 1 : 0;
        m->segs[i].flags = r16(e + 4) | 6;
        if (GBlock* b = gblock(m->segs[i].sel)) b->owner = m->hmod;
    }
    file_close16(f);
    return true;
}

Mod16* mod_load16(const std::string& n0, u16* err, bool exe) {
    u16 dummy; if (!err) err = &dummy;
    *err = 2;
    std::string n = trim(n0);
    if (n.empty()) return nullptr;
    std::string c = canon_mod(n);
    if (!exe) {
        if (core_mods.count(c)) return builtin_mod(c);
        std::string b = upper(base_of(n));
        for (auto* m : mods) {
            std::string mb = upper(base_of(m->path));
            if (mb == b || (!has_ext(b) && (m->name == b || mb == b + ".DLL")) || (m->builtin && m->name == c)) {
                if (has_path(n) && !m->builtin && upper(vfs_full(n)) != m->path) continue;
                m->refs++; w16(db(m) + 2, m->refs); return m;
            }
        }
        if (builtin_has_impl(c)) return builtin_mod(c);
    }
    std::string f = n;
    if (!exe && !has_ext(f)) f += ".DLL";
    else if (!f.empty() && f.back() == '.') f.pop_back();
    std::string path = find_file16(f);
    if (path.empty() && !exe && !has_ext(n)) for (auto x : {".DRV", ".EXE"}) if (!(path = find_file16(n + x)).empty()) break;
    std::vector<u8> file;
    if (path.empty() || !vfs_load(path, file)) {
        if (!exe && builtin_known(c)) return builtin_mod(c);
        logf("win16: cannot find module %s", n.c_str());
        return nullptr;
    }
    Img I{file};
    u32 ne = I.D(0x3c);
    if (I.W(0) != 0x5a4d || u64(ne) + 0x40 > file.size() || I.W(ne) != 0x454e) {
        if (!exe && builtin_known(c)) return builtin_mod(c);
        *err = I.D(ne) == 0x4550 ? 21 : 11;
        logf("win16: %s is not an NE module", path.c_str());
        return nullptr;
    }
    Mod16* m = build(std::move(file), path);
    if (!m) { *err = 8; return nullptr; }
    Img J{m->file};
    bool self = (m->flags & 0x800) && !m->segs.empty();
    for (size_t i = 0; i < m->segs.size(); i++) {
        if (self && i) break;
        NeSeg& s = m->segs[i];
        u32 sz = s.minsize ? s.minsize : 0x10000;
        if (s.filepos && !(s.flags & 8)) sz = std::max<u32>(sz, s.size ? s.size : 0x10000);
        if (i + 1 == (m->sssp >> 16)) sz += m->stack;
        bool dg = i + 1 == m->autodata;
        if (dg) sz += m->heap;
        sz = std::min<u32>(sz, 0x10000);
        bool code = !(s.flags & 1);
        s.sel = galloc16(sz, (s.flags & 0x10) ? 2 : 0, m->hmod, code, dg ? 0x10000 : 0);
        if (!s.sel) { destroy(m); *err = 8; return nullptr; }
        if (dg) gblock(s.sel)->kind = 2;
        if (s.flags & 0x2000) seg_get(s.sel)->big = true;
        s.flags |= 2; sync_seg(m, i);
    }
    m->hinst = m->autodata && m->autodata <= m->segs.size() && !self ? m->segs[m->autodata - 1].sel : m->hmod;
    loading.push_back(dir_of(m->path));
    int nmod = J.W(m->ne + 0x1e);
    for (int i = 0; i < nmod; i++) {
        std::string dn = J.P(m->ne + J.W(m->ne + 0x2a) + J.W(m->ne + J.W(m->ne + 0x28) + 2 * i));
        u16 e2;
        Mod16* d = nullptr;
        for (auto* o : mods) if (o->name == upper(dn)) { d = o; d->refs++; break; }
        if (!d) d = mod_load16(dn, &e2);
        if (!d) {
            logf("win16: %s needs %s", m->name.c_str(), dn.c_str());
            if (!cfg.lenient) { loading.pop_back(); destroy(m); *err = 2; return nullptr; }
            d = builtin_mod(canon_mod(dn));
        }
        m->deps.push_back(d);
        w16(db(m) + r16(db(m) + 0x28) + 2 * i, d->hmod);
    }
    loading.pop_back();
    if (self) {
        if (!self_load(m)) { destroy(m); *err = 11; return nullptr; }
        if (m->autodata && m->autodata <= m->segs.size()) m->hinst = m->segs[m->autodata - 1].sel;
    } else for (size_t i = 0; i < m->segs.size(); i++) load_seg(m, i);
    m->refs = 1;
    logf("loaded %s (%s) hmod=%04x hinst=%04x, %zu segments", m->path.c_str(), m->name.c_str(), m->hmod, m->hinst, m->segs.size());
    for (size_t i = 0; i < m->segs.size(); i++) TRACE("  %s.%zu = %04x @%08x", m->name.c_str(), i + 1, m->segs[i].sel, lin16(mkseg(m->segs[i].sel, 0)));
    *err = 0;
    return m;
}

static void attach(Mod16* m, u32 reason) {
    if (!m->lib() || m->builtin || m->expver < 0x400) return;
    u32 ep = mod_export(m, "DllEntryPoint"); if (!ep) return;
    u16 ds = m->autodata ? m->hinst : 0, heap = ds ? m->heap : 0;
    Cpu16 r; r.s[S_DS] = r.s[S_ES] = ds;
    u16 w[8] = {0, 0, 0, heap, ds, m->hinst, u16(reason), u16(reason >> 16)};
    call16_regs(ep, r, w, 8);
}
static void init_one(Mod16* m, std::vector<Mod16*>& order) {
    if (m->inited) return;
    m->inited = true;
    for (auto* d : m->deps) init_one(d, order);
    if (!m->lib()) return;
    u32 cs = m->csip >> 16;
    if (cs && cs <= m->segs.size()) {
        u16 ds = m->autodata ? m->hinst : 0;
        Cpu16 r; r.r[ECX] = ds ? m->heap : 0; r.r[EDI] = m->hinst; r.s[S_DS] = r.s[S_ES] = ds;
        call16_regs(mkseg(m->segs[cs - 1].sel, m->csip), r);
        TRACE("win16: LibMain %s = %x", m->name.c_str(), r.r[EAX] & 0xffff);
        if (!(r.r[EAX] & 0xffff)) logf("win16: LibMain of %s returned 0", m->name.c_str());
    }
    order.push_back(m);
}
void mod_init16(Mod16* m) {
    std::vector<Mod16*> order;
    init_one(m, order);
    for (auto* d : order) {
        d->attached = true;
        attach(d, 1);
        for (auto& h : hooks()) h(d->hinst, true);
    }
}
void mod_free16(Mod16* m) {
    if (!m || m->builtin || m == task.exe) return;
    if (--m->refs > 0) { w16(db(m) + 2, m->refs); return; }
    if (m->attached) {
        for (auto& h : hooks()) h(m->hinst, false);
        attach(m, 0);
        if (u32 wep = mod_export(m, "WEP")) call16(wep, "w", {0});
    }
    TRACE("win16: unloaded %s", m->name.c_str());
    auto deps = m->deps;
    destroy(m);
    for (auto* d : deps) if (std::find(mods.begin(), mods.end(), d) != mods.end()) mod_free16(d);
}

// ---------------- resources ----------------
u32 res_defhandler() { return api16_addr("KERNEL", 456); }
static NeId want_id(u32 v) {
    NeId r;
    if (v < 0x10000) { r.id = v & 0x7fff; return r; }
    std::string s = gstr(v);
    if (!s.empty() && s[0] == '#') r.id = atoi(s.c_str() + 1) & 0x7fff; else r.s = upper(s);
    return r;
}
static bool same(const NeId& a, const NeId& b) { return a.id == b.id && a.s == b.s; }
NeRes* res_lookup(Mod16* m, u32 type, u32 name) {
    if (!m) return nullptr;
    NeId t = want_id(type), n = want_id(name);
    if (!t.s.empty() || !n.s.empty()) {  // Windows 3.0 name table
        Img I{m->file};
        for (auto& r : m->res) if (m->types[r.type].id.id == 15) {
            for (u32 o = r.off; o + 6 < r.off + r.size && I.W(o) > 6; o += I.W(o)) {
                u16 ti = I.W(o + 2), ni = I.W(o + 4);
                std::string ts = (const char*)&m->file[o + 6];
                std::string ns = o + 7 + ts.size() < m->file.size() ? (const char*)&m->file[o + 7 + ts.size()] : "";
                bool tok = ti & 0x8000 ? !t.s.empty() && upper(ts) == t.s : t.s.empty() && t.id == ti;
                bool nok = ni & 0x8000 ? !n.s.empty() && upper(ns) == n.s : n.s.empty() && n.id == ni;
                if (tok && nok) { t = {u16(ti & 0x7fff), ""}; n = {u16(ni & 0x7fff), ""}; break; }
            }
        }
    }
    for (auto& r : m->res) if (same(m->types[r.type].id, t) && same(r.name, n)) return &r;
    return nullptr;
}
NeRes* res_by_handle(Mod16* m, u16 h) {
    if (!m || !h) return nullptr;
    for (auto& r : m->res) if (r.h == h) return &r;
    return nullptr;
}
u16 res_defload(Mod16* m, NeRes* r, u16 mem) {
    u16 h = mem && gblock(mem) ? gmem_realloc(mem, std::max<u32>(r->size, 1), 2) : galloc16(std::max<u32>(r->size, 1), 2, m->hmod);
    if (h && r->size) memcpy(gptr(lin16(mkseg(h, 0))), &m->file[r->off], r->size);
    return h;
}
u16 res_load(Mod16* m, NeRes* r) {
    if (!r) return 0;
    u32 d = db(m);
    if (!r->mem || !gblock(r->mem)) {
        u32 hd = r32(d + m->types[r->type].h + 4);
        r->refs = 0;
        r->mem = hd && hd != res_defhandler() ? u16(call16(hd, "www", {0, m->hmod, r->h})) : res_defload(m, r, 0);
        if (GBlock* b = gblock(r->mem)) b->owner = m->hmod;
    }
    if (r->mem) { r->refs++; w16(d + r->h + 8, r->mem); w16(d + r->h + 10, r->refs); w16(d + r->h + 4, r->flags | 4); }
    return r->mem;
}

// ---------------- task ----------------
void task_create(Mod16* exe, const std::string& args) {
    task.exe = exe;
    task.htask = galloc16(0x200, 0, exe ? exe->hmod : 0);
    u32 t = lin16(mkseg(task.htask, 0)), p = t + 0x100;
    task.psp = gwrap16(p, 0x100, exe ? exe->hmod : 0);
    task.hinst = exe ? exe->hinst : 0;
    task.expver = exe ? exe->expver : 0x400;
    // environment
    std::string env;
    for (u32 e = k32("GetEnvironmentStrings", {}); e && r8(e); e += strlen(gstr(e)) + 1) { env += gstr(e); env += '\0'; }
    if (env.empty()) env += '\0';
    env += '\0'; env += '\1'; env += '\0';
    env += exe ? exe->path : upper(vfs_full(cfg.exe)); env += '\0';
    task.env = galloc16(env.size() + 16, 0, exe ? exe->hmod : 0);
    memcpy(gptr(lin16(mkseg(task.env, 0))), env.data(), env.size());
    w16(t + 0xc, task.htask); w16(t + 0x14, 0x37f); w16(t + 0x16, exe ? 0 : 0x10); w16(t + 0x1a, task.expver);
    w16(t + 0x1c, task.hinst); w16(t + 0x1e, exe ? exe->hmod : 0); w16(t + 0x60, task.psp);
    task.dta = mkseg(task.psp, 0x80); w32(t + 0x62, task.dta);
    std::string cwd = vfs_cwd();
    w8(t + 0x66, (toupper(cwd[0]) - 'A') | 0x80); gstrcpy(t + 0x67, cwd.substr(2), 65);
    w16(t + 0xa8, task.cmdshow);
    std::string nm = exe ? exe->name : canon_mod(cfg.exe);
    memcpy(gptr(t + 0xf2), nm.data(), std::min<size_t>(nm.size(), 8));
    w16(t + 0xfa, 0x4454);
    w16(p, 0x20cd); w16(p + 2, 0xa000); w8(p + 5, 0x9a); w32(p + 6, api16_addr("KERNEL", 102));
    memset(gptr(p + 0x18), 0xff, 20);
    w16(p + 0x2c, task.env); w16(p + 0x32, 20); w32(p + 0x34, mkseg(task.psp, 0x18));
    w8(p + 0x50, 0xcd); w8(p + 0x51, 0x21); w8(p + 0x52, 0xcb);
    std::string a = args.substr(0, 126);
    w8(p + 0x80, a.size()); memcpy(gptr(p + 0x81), a.data(), a.size());
    if (u32 th = builtin_var("KERNEL", 332)) {
        w16(th + 4, mods.empty() ? 0 : mods[0]->hmod); w16(th + 8, task.psp); w16(th + 0xa, task.psp);
        w16(th + 0xe, task.htask); w16(th + 0x10, task.htask);
    }
}
void task_exit(u32 code) {
    logf("win16: task exit %d", code);
    k_exit_process(code);
    quit(code);
}
}  // namespace k16

// ---------------- public ----------------
u32 res16(u16 hinst, u32 type, u32 name, u32* size) {
    Mod16* m = hinst ? mod_of(hinst) : task.exe;
    NeRes* r = res_lookup(m, type, name);
    if (!r) { if (size) *size = 0; return 0; }
    u32 hd = r32(db(m) + m->types[r->type].h + 4);
    if (hd && hd != res_defhandler()) {
        u16 h = r->mem && gblock(r->mem) ? r->mem : res_load(m, r);
        if (size) *size = gmem_size(h);
        return h ? lin16(mkseg(h, 0)) : 0;
    }
    if (!r->lin) { r->lin = galloc(r->size + 16); if (r->size) memcpy(gptr(r->lin), &m->file[r->off], r->size); }
    if (size) *size = r->size;
    return r->lin;
}
bool w16_is_ne(const std::string& path) {
    VFile* f = vfs_open(path); if (!f) return false;
    u8 h[64] = {}; u16 sig = 0; u32 o;
    if (vfs_read(f, h, 64) == 64 && h[0] == 'M' && h[1] == 'Z') {
        memcpy(&o, h + 60, 4);
        if (o >= 0x40 && o < vfs_size(f) && vfs_seek(f, o, 0) == o) vfs_read(f, &sig, 2);
    }
    vfs_close(f);
    return sig == 0x454e;
}
u16 w16_load(const std::string& name) {
    w16_init();
    u16 err; Mod16* m = mod_load16(name, &err);
    if (!m) return err;
    mod_init16(m);
    return m->hinst;
}
void w16_free(u16 h) { mod_free16(mod_of(h)); }
u16 w16_module(const std::string& n) { w16_init(); Mod16* m = mod_by_name(n); return m ? m->hmod : 0; }
u16 w16_module_of(u16 h) { Mod16* m = mod_of(h); return m ? m->hmod : 0; }
u16 w16_instance(u16 h) { Mod16* m = mod_of(h); return m ? m->hinst : 0; }
u32 w16_proc(u16 h, const char* n) { return mod_export(h ? mod_of(h) : task.exe, n ? n : ""); }
u32 w16_proc_ord(u16 h, int o) { return mod_entry(h ? mod_of(h) : task.exe, o); }
std::string w16_module_path(u16 h) { Mod16* m = h ? mod_of(h) : task.exe; return m ? m->path : ""; }
u16 w16_seg(u16 h, int n) { Mod16* m = mod_of(h); return m && n >= 1 && n <= int(m->segs.size()) ? m->segs[n - 1].sel : 0; }
void w16_on_module(std::function<void(u16, bool)> fn) { hooks().push_back(std::move(fn)); }

bool w16_main() {
    std::string opt = g_game.get("win16");
    if (opt == "0") return false;
    bool ne = w16_is_ne(cfg.exe);
    if (!ne) {
        if (opt == "1") w16_init();  // 32-bit program that wants the 16-bit side ready
        return false;
    }
    task.pure = true;
    // Stand-in for Win32 code that looks at g_exe.
    auto* g = new Module;
    g->path = vfs_full(cfg.exe); g->name = lower(base_of(g->path));
    g->base = vm_alloc(0, 0x10000); g->size = 0x1000; g->inited = true;
    w16(g->base, 0x5a4d); w32(g->base + 0x3c, 0x80); w32(g->base + 0x80, 0x4550);
    w16(g->base + 0x80 + 24, 0x10b); w16(g->base + 0x80 + 24 + 48, 4);
    g_exe = g;
    w16_init();
    u16 err; Mod16* m = mod_load16(cfg.exe, &err, true);
    if (!m) fatal("cannot load %s (win16 error %d)", cfg.exe.c_str(), err);
    task_create(m, cfg.args);
    Ctx16* x = task.main = ctx();
    Cpu16* c = &x->c;
    u32 ss = m->sssp >> 16, cs = m->csip >> 16;
    if (!cs || cs > m->segs.size()) fatal("%s has no entry point", cfg.exe.c_str());
    if (!ss || ss > m->segs.size()) ss = m->autodata;
    if (!ss) fatal("%s has no stack", cfg.exe.c_str());
    u32 sp = m->sssp & 0xffff;
    if (!sp) sp = m->segs[ss - 1].minsize + m->stack;
    if (sp > 0xfffe) sp = 0xfffe;
    sp &= ~1u;
    c->s[S_SS] = m->segs[ss - 1].sel; c->r[ESP] = sp;
    c->s[S_DS] = m->hinst; c->s[S_ES] = task.psp;
    c->r[EBX] = m->stack; c->r[ECX] = m->heap; c->r[EDI] = m->hinst;
    u32 d = lin16(mkseg(c->s[S_SS], 0));
    w16(d + 0xa, (sp > m->stack ? sp - m->stack : 0) + 150); w16(d + 0xc, sp); w16(d + 0xe, sp);
    if (!m->inittask) mod_init16(m);
    c->s[S_CS] = m->segs[cs - 1].sel; c->eip = m->csip & 0xffff;
    run16(x);
    task_exit(c->r[EAX] & 0xff);
}
