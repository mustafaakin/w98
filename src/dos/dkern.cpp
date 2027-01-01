// DOS kernel: MCB memory, processes, loader, console and int 21h/2Fh dispatch.
#include "dkern.h"

extern std::string* g_out_tap;

namespace dos {

u16 psp, last_err;
u8 dos_major = 5, dos_minor = 0;
static const u16 KSEG = 0x80;
static u32 kptr = 0x800, kend = 0x800;
static u32 lol, sda, cds, sfta, dpb, media, country, upcase, scratch;
static u32 devs[8];
static u16 first_mcb, root_psp;
static u8 strategy, umblink, verify, brk;
static u16 retcode;
static std::vector<std::function<void(u16)>> exit_fns;
static u32 shell_ret;

void ok() { carry(false); }
void err(u16 e) { last_err = e; AX(e); carry(true); }
u32 kdata(u32 n) {
    u32 a = kptr; kptr = (kptr + n + 1) & ~1u;
    if (kptr > kend) fatal("dos: out of kernel data");
    memset(RAM + a, 0, n); return a;
}
u32 kfar(u32 a) { return mkfar(KSEG, a - (KSEG << 4)); }
u32 sft_addr() { return sfta; }
u32 lol_addr() { return lol; }
u32 dev_header(Dev d) { return kfar(devs[d] ? devs[d] : devs[D_NUL]); }
u16 dos_psp() { return psp; }
void dos_on_exit(std::function<void(u16)> fn) { exit_fns.push_back(std::move(fn)); }

// ---------------- MCB ----------------
static inline u8 mtype(u16 m) { return m8(lin(m, 0)); }
static inline u16 mown(u16 m) { return m16(lin(m, 1)); }
static inline u16 msize(u16 m) { return m16(lin(m, 3)); }
static inline u16 mnext(u16 m) { return m + msize(m) + 1; }
static void mset(u16 m, u8 t, u16 o, u16 s) { s8w(lin(m, 0), t); s16w(lin(m, 1), o); s16w(lin(m, 3), s); }
static bool mvalid(u16 m) { return mtype(m) == 'M' || mtype(m) == 'Z'; }
static void mcoalesce(u16 m) {
    while (mtype(m) == 'M' && mvalid(mnext(m)) && !mown(mnext(m))) {
        u16 n = mnext(m); mset(m, mtype(n), mown(m), msize(m) + msize(n) + 1);
    }
}
static void msplit(u16 m, u16 n) {
    u16 s = msize(m);
    if (s <= n) return;
    u16 r = m + n + 1;
    memset(RAM + lin(r, 0), 0, 16);
    mset(r, mtype(m), 0, s - n - 1);
    mset(m, 'M', mown(m), n);
    mcoalesce(r);
}
u16 mcb_alloc(u16 n, u16 owner, u16* largest) {
    u16 best = 0, big = 0;
    for (u16 m = first_mcb; mvalid(m); m = mnext(m)) {
        if (!mown(m)) {
            mcoalesce(m);
            u16 s = msize(m);
            big = std::max(big, s);
            if (s >= n) {
                int st = strategy & 3;
                if (!best || st == 2 || (st == 1 && s < msize(best))) best = m;
            }
        }
        if (mtype(m) == 'Z') break;
    }
    if (largest) *largest = big;
    if (!best) return 0;
    if ((strategy & 3) == 2 && msize(best) > n) { msplit(best, msize(best) - n - 1); best = mnext(best); }
    else msplit(best, n);
    s16w(lin(best, 1), owner);
    memset(RAM + lin(best, 8), 0, 8);
    return best + 1;
}
void mcb_name(u16 seg, const std::string& n) { memset(RAM + lin(seg - 1, 8), 0, 8); memcpy(RAM + lin(seg - 1, 8), n.data(), std::min<size_t>(8, n.size())); }
u16 dos_alloc(u16 n, u16* l) { return mcb_alloc(n, psp, l); }
bool dos_free(u16 seg) {
    u16 m = seg - 1;
    if (seg <= first_mcb || !mvalid(m)) return false;
    s16w(lin(m, 1), 0); mcoalesce(m); return true;
}
bool dos_resize(u16 seg, u16 n, u16* l) {
    u16 m = seg - 1;
    if (l) *l = 0;
    if (seg <= first_mcb || !mvalid(m)) return false;
    mcoalesce(m);
    if (l) *l = msize(m);
    if (n > msize(m)) return false;
    msplit(m, n); return true;
}
u32 dos_data_alloc(u32 bytes) {
    u16 s = mcb_alloc((bytes + 15) / 16, 8);
    if (!s) return 0;
    mcb_name(s, "SD");
    memset(RAM + lin(s, 0), 0, bytes);
    return lin(s, 0);
}
u32 dos_device_add(const char* name, u16 attr) {
    u32 a = kdata(18);
    s32w(a, m32(devs[D_NUL])); s32w(devs[D_NUL], kfar(a));
    s16w(a + 4, attr); s16w(a + 6, m16(devs[D_NUL] + 6)); s16w(a + 8, m16(devs[D_NUL] + 8));
    std::string n = name; n.resize(8, ' '); memcpy(RAM + a + 10, n.data(), 8);
    return a;
}

// ---------------- console ----------------
static std::string conlog;
static int con_ext = -1;
static void video(u16 ax, u16 bx = 0, u16 cx = 0, u16 dx = 0) {
    DCpu s = C; AX(ax); BX(bx); CX(cx); DX(dx);
    if (int_is_default(0x10) || (C.cr0 & 1)) vga_int10(); else call_int(0x10);
    C = s;
}
void con_out(u8 c) {
    if (g_out_tap) g_out_tap->push_back(c);
    if (c == '\n' || conlog.size() > 200) { if (!conlog.empty() && (cfg.headless || dos_trace)) logf("con: %s", conlog.c_str()); conlog.clear(); }
    else if (c >= 32 || c == 9) conlog += char(c);
    video(0x0e00 | c, 7);
}
void con_puts(const std::string& s) { for (char c : s) { if (c == '\n') con_out('\r'); con_out(c); } }
void con_cls() { video(0x0600, 0x0700, 0, (m8(0x484) << 8) | (m16(0x44a) - 1)); video(0x0200, m8(0x462) << 8); }
static bool con_redirected(int h) { OFile* f = k_file(h); return f && f->dev != D_CON; }
static void out1(u8 c) { if (con_redirected(1)) { u32 n; k_write(k_file(1), &c, 1, n); } else con_out(c); }
bool con_avail() { u16 k; return con_ext >= 0 || kbd_peek(k, false); }
int con_in(bool wait) {
    if (con_ext >= 0) { int c = con_ext; con_ext = -1; return c; }
    u16 k;
    if (!kbd_peek(k, false)) {
        if (!wait) return -1;
        if (!int_is_default(0x28)) call_int_safe(0x28);
    }
    if (int_is_default(0x16) || (C.cr0 & 1)) k = kbd_get(false);
    else { DCpu s = C; AH(0); call_int(0x16); k = C.ax(); C = s; }
    if (!(k & 0xff)) { con_ext = k >> 8; return 0; }
    return k & 0xff;
}
static int in0() { if (con_redirected(0)) { u8 c = 0x1a; u32 n; k_read(k_file(0), &c, 1, n); return c; } return con_in(true); }
std::string con_line(int max) {
    std::string s;
    for (;;) {
        int c = con_in(true);
        if (c == 13) { con_out(13); return s; }
        if (c == 0) { con_in(true); continue; }
        if (c == 8) { if (!s.empty()) { s.pop_back(); con_out(8); con_out(' '); con_out(8); } continue; }
        if (c == 27) { while (!s.empty()) { s.pop_back(); con_out(8); con_out(' '); con_out(8); } continue; }
        if (int(s.size()) < max) { s += char(c); con_out(c); }
    }
}

// ---------------- processes ----------------
struct Proc { u16 psp, parent; DCpu ctx; u32 dta; bool shell; };
static std::vector<Proc> procs;
static bool shell_done;

static void set_psp(u16 p) { psp = p; s16w(sda + 0x10, p); }
static void make_psp(u16 p, u16 top, u16 parent) {
    u32 a = lin(p, 0);
    memset(RAM + a, 0, 256);
    rom_put(a, {0xcd, 0x20});
    s16w(a + 2, top);
    rom_put(a + 5, {0x9a, 0xf0, 0xfe, 0x1d, 0xf0});
    s32w(a + 0xa, m32(0x22 * 4)); s32w(a + 0xe, m32(0x23 * 4)); s32w(a + 0x12, m32(0x24 * 4));
    s16w(a + 0x16, parent);
    memset(RAM + a + 0x18, 0xff, 20);
    s16w(a + 0x32, 20); s32w(a + 0x34, mkfar(p, 0x18));
    s32w(a + 0x38, 0xffffffff);
    s16w(a + 0x40, dos_major | dos_minor << 8);
    rom_put(a + 0x50, {0xcd, 0x21, 0xcb});
    memset(RAM + a + 0x5d, ' ', 11); memset(RAM + a + 0x6d, ' ', 11);
    s8w(a + 0x81, 13);
}

struct Image { u16 cs, ip, ss, sp, psp; u16 ax; };

// Load an executable. pb is the linear address of an EXEC parameter block or 0.
static int load(const std::string& path, int mode, u32 pb, const std::string& args, Image& im) {
    DPath p; std::vector<u8> f;
    if (!canon(path, p)) return 3;
    DEntry e;
    if (int r = fs_stat(p, e)) { fs_note(p); return r; }
    if (e.attr & DA_DIR) return 5;
    if (!fs_load(p, f)) return 2;
    auto w = [&](u32 o) -> u32 { return o + 1 < f.size() ? f[o] | f[o + 1] << 8 : 0; };
    bool mz = f.size() >= 0x1c && (w(0) == 0x5a4d || w(0) == 0x4d5a);
    u32 hdr = 0, len = f.size();
    if (mz) {
        hdr = w(8) * 16;
        u32 pages = w(4), last = w(2);
        u32 total = pages * 512; if (last) total = total - 512 + last;
        total = std::min<u32>(total, f.size());
        if (hdr > total) return 11;
        len = total - hdr;
    } else if (len > 0xff00) return 11;
    auto place = [&](u16 seg, u16 reloc) {
        u32 a = lin(seg, 0);
        memcpy(RAM + a, f.data() + hdr, len);
        if (mz) for (u32 i = 0, n = w(6), r = w(0x18); i < n; i++, r += 4) {
            u32 t = a + (w(r + 2) << 4) + w(r);
            if (t < 0xa0000) s16w(t, m16(t) + reloc);
        }
        cpu_mem_changed(a, len);
    };
    if (mode == 3) { place(g16(pb), g16(pb + 2)); return 0; }

    // environment
    std::string envb;
    u16 penv = pb ? g16(pb) : 0;
    if (!pb) envb = env_block();
    else {
        if (!penv) penv = m16(lin(psp, 0x2c));
        if (penv) {
            u32 a = lin(penv, 0), i = 0;
            while (i < 0x7f00 && (m8(a + i) || m8(a + i + 1))) i++;
            envb.assign((char*)RAM + a, i ? i + 1 : 0);
            if (envb.empty()) envb.push_back(0);
        }
    }
    u16 envseg = 0;
    if (!envb.empty()) {
        envb.push_back(0); envb.push_back(1); envb.push_back(0); envb += p.full(); envb.push_back(0);
        envseg = mcb_alloc((envb.size() + 15) / 16, 8);
        if (!envseg) return 8;
        memcpy(RAM + lin(envseg, 0), envb.data(), envb.size());
    }
    // EXEPACK stubs fail when loaded inside the first 64K, so push such programs above it (like LOADFIX).
    u16 pad = 0;
    if (mz && memmem(f.data(), f.size(), "Packed file is corrupt", 22)) {
        u16 probe = mcb_alloc(1, 8);
        if (probe) {
            dos_free(probe);
            if (probe < 0x1000) pad = mcb_alloc(0x1000 - probe, 8);
        }
    }
    u16 big; mcb_alloc(0xffff, psp, &big);
    u32 need, want;
    if (mz) {
        u32 img = (len + 15) / 16 + 16;
        need = img + w(0xa); want = img + std::max(w(0xc), w(0xa));
    } else { need = (len + 0x200 + 15) / 16; want = 0xffff; }
    if (big < need && pad) { dos_free(pad); pad = 0; mcb_alloc(0xffff, psp, &big); }
    if (big < need) { if (envseg) dos_free(envseg); return 8; }
    u16 n = std::min<u32>(want, big);
    u16 cp = mcb_alloc(n, 8);
    s16w(lin(cp - 1, 1), cp);
    if (envseg) s16w(lin(envseg - 1, 1), cp);
    if (pad) s16w(lin(pad - 1, 1), cp);
    std::string nm = base_of(p.p); mcb_name(cp, nm.substr(0, nm.find('.')));
    make_psp(cp, cp + n, psp);
    s16w(lin(cp, 0x2c), envseg);
    k_inherit(psp, cp);
    u32 a = lin(cp, 0);
    if (pb) {
        u32 t = far2lin(g32(pb + 2)); u8 tl = std::min<u8>(g8(t), 126);
        s8w(a + 0x80, tl); gread(t + 1, RAM + a + 0x81, tl); s8w(a + 0x81 + tl, 13);
        gread(far2lin(g32(pb + 6)), RAM + a + 0x5c, 16);
        gread(far2lin(g32(pb + 10)), RAM + a + 0x6c, 12);
    } else {
        std::string t = args.empty() ? "" : " " + args; t = t.substr(0, 126);
        s8w(a + 0x80, t.size()); memcpy(RAM + a + 0x81, t.data(), t.size()); s8w(a + 0x81 + t.size(), 13);
        u32 save = C.r[EAX], e1;
        fcb_parse(a + 0x81, a + 0x5c, 1, e1); fcb_parse(e1, a + 0x6c, 1, e1);
        C.r[EAX] = save;
    }
    auto bad = [&](u32 o) { u8 d = m8(a + o); return d && !drive_get(d - 1) ? 0xff : 0; };
    im.ax = bad(0x5c) | bad(0x6c) << 8;
    im.psp = cp;
    if (mz) {
        u16 seg = cp + 0x10;
        place(seg, seg);
        im.ss = seg + w(0xe); im.sp = w(0x10); im.ip = w(0x14); im.cs = seg + w(0x16);
    } else {
        place(cp + 0x10, 0);
        im.cs = im.ss = cp; im.ip = 0x100;
        im.sp = n >= 0x1000 ? 0xfffe : u16(n * 16 - 2);
        s16w(lin(cp, im.sp), 0);
    }
    return 0;
}

static void enter(const Image& im, bool shell) {
    Proc pr{im.psp, psp, C, dta, shell};
    u32 ret = shell ? shell_ret : m32(C.at(SS, C.sp()));
    s32w(0x22 * 4, ret); s32w(lin(im.psp, 0xa), ret);
    s32w(lin(psp, 0x2e), mkfar(C.s[SS].sel, C.sp()));
    procs.push_back(pr);
    set_psp(im.psp);
    dta = mkfar(im.psp, 0x80);
    memset(C.r, 0, sizeof C.r);
    AX(im.ax); CX(0xff); DX(im.psp); SI(im.ip); DI(im.sp); C.w(EBP, 0x91c);
    for (int s : {DS, ES}) cpu_set_real_seg(s, im.psp);
    cpu_set_real_seg(FS, 0); cpu_set_real_seg(GS, 0);
    cpu_set_real_seg(SS, im.ss); C.r[ESP] = im.sp;
    cpu_set_real_seg(CS, im.cs); C.eip = im.ip;
    C.fl = 0x202; C.halted = false;
    int_redirected();
}

static void terminate(u8 code, int type, u16 keep = 0) {
    u16 p = psp;
    retcode = type << 8 | code;
    if (type != 3) { dpmi_proc_exit(p); for (auto& f : exit_fns) f(p); }
    // Find the frame of this process (a program may have switched PSPs).
    int k = int(procs.size()) - 1;
    while (k >= 0 && procs[k].psp != p) k--;
    u32 a = lin(p, 0);
    u32 ret = m32(a + 0xa);
    s32w(0x22 * 4, ret); s32w(0x23 * 4, m32(a + 0xe)); s32w(0x24 * 4, m32(a + 0x12));
    if (type == 3) dos_resize(p, std::max<u16>(keep, 6));
    else {
        k_close_all(p);
        for (u16 m = first_mcb; mvalid(m); m = mnext(m)) { if (mown(m) == p) s16w(lin(m, 1), 0); if (mtype(m) == 'Z') break; }
    }
    if (k < 0) {
        // PSP made by hand (fn 26h/55h): return through its terminate address.
        u16 parent = m16(a + 0x16);
        if (parent == p || !parent) { logf("dos: root process exited"); quit(code); }
        set_psp(parent);
        u32 ss = m32(lin(parent, 0x2e));
        cpu_set_real_seg(SS, ss >> 16); C.r[ESP] = ss & 0xffff;
        cpu_set_real_seg(CS, ret >> 16); C.eip = ret & 0xffff;
        C.fl = 0x202; int_redirected(); return;
    }
    Proc pr = procs[k];
    procs.resize(k);
    set_psp(pr.parent);
    dta = pr.dta;
    Cpu* fpu = C.fpu;
    C = pr.ctx; C.fpu = fpu;
    int_redirected();
    if (pr.shell) { shell_done = true; cpu_stop(); return; }
    u32 sp = C.at(SS, C.sp());
    u16 fl = m16(sp + 4) & ~CF;
    s16w(sp + 4, fl);
    if (m32(sp) != ret) {  // custom terminate address: jump there directly
        C.w(ESP, C.sp() + 6); C.fl = fl;
        cpu_set_real_seg(CS, ret >> 16); C.eip = ret & 0xffff;
    }
    cpu_stop();
}

int k_exec(const std::string& path, const std::string& args) {
    Image im{};
    int r = load(path, 0, 0, args, im);
    if (r) { logf("dos: cannot run %s (error %d)", path.c_str(), r); return -r; }
    logf("dos: exec %s %s", path.c_str(), args.c_str());
    size_t depth = procs.size();
    shell_done = false;
    enter(im, true);
    mach_run([&] { return procs.size() <= depth; });
    logf("dos: %s exited with %d%s", path.c_str(), retcode & 0xff, retcode >> 8 == 3 ? " (resident)" : "");
    return retcode & 0xff;
}

// ---------------- structures ----------------
void cds_sync() {
    if (!cds) return;
    for (int d = 0; d < 26; d++) {
        u32 a = cds + d * 0x58;
        DDrive* D = drive_get(d);
        memset(RAM + a, 0, 0x58);
        if (!D) continue;
        std::string s = std::string(1, char('A' + d)) + ":\\" + drive_cwd(d);
        memcpy(RAM + a, s.data(), std::min<size_t>(s.size(), 66));
        s16w(a + 0x43, D->cdrom ? 0xc000 : 0x4000);
        s32w(a + 0x45, D->cdrom ? 0 : kfar(dpb));
        s16w(a + 0x4f, 2);
        s32w(a + 0x52, 0xffffffff);
    }
}

static tm now_tm(int* ms = nullptr) { time_t t = rtc_now(ms); tm m; local_tm(&t, &m); return m; }
static void sync_ticks(const tm& m) { s32w(0x46c, u32((m.tm_hour * 3600 + m.tm_min * 60 + m.tm_sec) * 1193182.0 / 65536.0)); }

static void int21() {
    u8 fn = C.ah();
    s32w(sda + 0xc, dta);
    if (int21_file(fn)) { s32w(sda + 0xc, dta); s16w(sda + 4, last_err); return; }
    switch (fn) {
    case 0x00: terminate(0, 0); return;
    case 0x01: { int c = in0(); AL(c); out1(c); return; }
    case 0x02: out1(C.dl()); AL(C.dl() == 9 ? ' ' : C.dl()); return;
    case 0x03: AL(0); return;
    case 0x04: case 0x05: return;
    case 0x06:
        if (C.dl() == 0xff) { int c = con_in(false); AL(c < 0 ? 0 : c); C.flag(ZF, c < 0); }
        else { out1(C.dl()); AL(C.dl()); }
        return;
    case 0x07: case 0x08: AL(in0()); return;
    case 0x09: for (u32 a = dsdx(), i = 0; i < 65536; i++) { u8 c = g8(a + i); if (c == '$') break; out1(c); } AL('$'); return;
    case 0x0a: {
        u32 a = dsdx(); int max = g8(a);
        if (!max) return;
        std::string s = con_line(max - 1);
        p8(a + 1, s.size()); gwrite(a + 2, s.data(), s.size()); p8(a + 2 + s.size(), 13); return;
    }
    case 0x0b:
        if (!con_avail() && !int_is_default(0x28)) call_int_safe(0x28);
        AL(con_avail() ? 0xff : 0); return;
    case 0x0c: {
        kbd_flush(); con_ext = -1;
        u8 f = C.al();
        if (f == 1 || f == 6 || f == 7 || f == 8 || f == 0xa) { AH(f); int21(); }
        else AL(0);
        return;
    }
    case 0x18: case 0x1d: case 0x1e: case 0x20: case 0x61: case 0x6b: AL(0); return;
    case 0x1b: case 0x1c: AL(32); CX(512); DX(0x7fff); setseg(DS, KSEG); BX(kfar(media)); return;
    case 0x1f: case 0x32: {
        int d = fn == 0x1f || !C.dl() ? cur_drive : C.dl() - 1;
        DDrive* D = drive_get(d);
        if (!D || D->cdrom) { AL(0xff); return; }
        s8w(dpb, d); s8w(dpb + 1, d);
        setseg(DS, KSEG); BX(kfar(dpb)); AL(0); return;
    }
    case 0x25: s32w(C.al() * 4, mkfar(C.s[DS].sel, C.dx())); return;
    case 0x26: memcpy(RAM + lin(C.dx(), 0), RAM + lin(psp, 0), 256); return;
    case 0x2a: { tm m = now_tm(); CX(m.tm_year + 1900); DH(m.tm_mon + 1); DL(m.tm_mday); AL(m.tm_wday); return; }
    case 0x2b: {
        tm m = now_tm();
        if (C.cx() < 1980 || C.cx() > 2099 || !C.dh() || C.dh() > 12 || !C.dl() || C.dl() > 31) { AL(0xff); return; }
        m.tm_year = C.cx() - 1900; m.tm_mon = C.dh() - 1; m.tm_mday = C.dl(); m.tm_isdst = -1; rtc_set(mktime(&m)); AL(0); return;
    }
    case 0x2c: { int ms; tm m = now_tm(&ms); CH(m.tm_hour); CL(m.tm_min); DH(m.tm_sec); DL(ms / 10); return; }
    case 0x2d: {
        tm m = now_tm();
        if (C.ch() > 23 || C.cl() > 59 || C.dh() > 59) { AL(0xff); return; }
        m.tm_hour = C.ch(); m.tm_min = C.cl(); m.tm_sec = C.dh(); m.tm_isdst = -1; rtc_set(mktime(&m)); sync_ticks(m); AL(0); return;
    }
    case 0x2e: verify = C.al() & 1; return;
    case 0x30: {
        u16 v = m16(lin(psp, 0x40));
        AX(v ? v : dos_major | dos_minor << 8);
        BH(0xff); BL(0); CX(0); return;
    }
    case 0x31: terminate(C.al(), 3, C.dx()); return;
    case 0x33:
        switch (C.al()) {
        case 0: DL(brk); return;
        case 1: brk = C.dl() & 1; return;
        case 2: { u8 o = brk; brk = C.dl() & 1; DL(o); return; }
        case 5: DL(3); return;
        case 6: BX(dos_major | dos_minor << 8); DX(0); return;
        }
        AL(0xff); return;
    case 0x34: setseg(ES, KSEG); BX(kfar(sda + 1)); return;
    case 0x35: { u32 v = m32(C.al() * 4); setseg(ES, v >> 16); BX(v); return; }
    case 0x37: if (C.al() == 0) { DL('/'); AL(0); } else if (C.al() == 1) AL(0); else AL(0xff); return;
    case 0x38:
        if (C.dx() == 0xffff) { ok(); return; }
        gwrite(dsdx(), RAM + country, 34); BX(1); AX(1); ok(); return;
    case 0x48: { u16 big, s = dos_alloc(C.bx(), &big); if (s) { AX(s); ok(); } else { BX(big); err(8); } return; }
    case 0x49: if (dos_free(C.s[ES].sel)) ok(); else err(9); return;
    case 0x4a: {
        u16 seg = C.s[ES].sel, big;
        if (dos_resize(seg, C.bx(), &big)) { if (seg == psp) s16w(lin(psp, 2), seg + C.bx()); AX(seg); ok(); }
        else if (!big && !mvalid(seg - 1)) err(9);
        else { BX(big); err(8); }
        return;
    }
    case 0x4b: {
        std::string path = gstrz(dsdx(), 128);
        u8 mode = C.al(); u32 pb = C.at(ES, C.bx());
        KTRACE("  exec %s mode %d", path.c_str(), mode);
        if (mode == 5) { ok(); return; }
        if (mode != 0 && mode != 1 && mode != 3) { err(1); return; }
        std::string b = upper(base_of(path));
        if (mode == 0 && (b == "COMMAND.COM" || b == "COMMAND")) {
            DPath p; DEntry e;
            if (!canon(path, p) || fs_stat(p, e)) {
                u32 t = far2lin(g32(pb + 2)); std::string tail(g8(t), 0); gread(t + 1, tail.data(), tail.size());
                size_t k = upper(tail).find("/C");
                DCpu s = C;
                if (k != tail.npos) { shell_line(tail.substr(k + 2)); retcode = shell_errorlevel(); } else retcode = 0;
                Cpu* fpu = C.fpu; C = s; C.fpu = fpu; ok(); return;
            }
        }
        Image im{};
        if (int r = load(path, mode, pb, "", im)) { err(r); return; }
        if (mode == 3) { ok(); return; }
        if (mode == 1) {
            p16(pb + 0xe, im.sp - 2); p16(pb + 0x10, im.ss); p16(pb + 0x12, im.ip); p16(pb + 0x14, im.cs);
            s16w(lin(im.ss, im.sp - 2), im.ax);
            u32 ret = m32(C.at(SS, C.sp()));
            s32w(0x22 * 4, ret); s32w(lin(im.psp, 0xa), ret);
            s32w(lin(psp, 0x2e), mkfar(C.s[SS].sel, C.sp()));
            procs.push_back({im.psp, psp, C, dta, false});
            set_psp(im.psp); dta = mkfar(im.psp, 0x80);
            ok(); return;
        }
        logf("dos: exec %s", path.c_str());
        enter(im, false); return;
    }
    case 0x4c: terminate(C.al(), 0); return;
    case 0x4d: AX(retcode); retcode = 0; ok(); return;
    case 0x50: set_psp(C.bx()); return;
    case 0x51: case 0x62: BX(psp); ok(); return;
    case 0x52: setseg(ES, KSEG); BX(kfar(lol)); return;
    case 0x54: AL(verify); return;
    case 0x55: {
        u16 c = C.dx(); make_psp(c, C.si(), psp);
        s16w(lin(c, 0x2c), m16(lin(psp, 0x2c)));
        k_inherit(psp, c);
        s32w(lin(psp, 0x2e), mkfar(C.s[SS].sel, C.sp()));
        set_psp(c); return;
    }
    case 0x58:
        switch (C.al()) {
        case 0: AX(strategy); ok(); return;
        case 1: strategy = C.bl(); ok(); return;
        case 2: AL(umblink); ok(); return;
        case 3: umblink = C.bl() & 1; ok(); return;
        }
        err(1); return;
    case 0x59: AX(last_err); BH(last_err == 8 ? 1 : last_err == 5 ? 3 : 8); BL(4); CH(last_err == 8 ? 5 : 2); ok(); return;
    case 0x5d:
        if (C.al() == 6) { setseg(DS, KSEG); SI(kfar(sda)); CX(0x80); DX(0x1a); ok(); }
        else if (C.al() == 0x0a) ok();
        else err(1);
        return;
    case 0x5e: if (C.al() == 0) { gputz(dsdx(), "W98            "); CX(0); ok(); } else err(1); return;
    case 0x5f: err(C.al() == 2 ? 18 : 1); return;
    case 0x63: if (C.al() == 0) { setseg(DS, KSEG); SI(kfar(scratch)); AL(0); ok(); } else err(1); return;
    case 0x65: {
        u32 a = C.at(ES, C.di());
        switch (C.al()) {
        case 1: {
            u8 b[41] = {1, 38, 0, 1, 0, 0xb5, 1}; memcpy(b + 7, RAM + country, 34);
            u16 n = std::min<u16>(C.cx(), 41); gwrite(a, b, n); CX(n); ok(); return;
        }
        case 2: case 4: p8(a, C.al()); p32(a + 1, kfar(upcase)); CX(5); ok(); return;
        case 6: p8(a, 6); p32(a + 1, kfar(upcase + 130)); CX(5); ok(); return;
        case 7: p8(a, 7); p32(a + 1, kfar(scratch)); CX(5); ok(); return;
        case 0x20: DL(toupper(C.dl())); ok(); return;
        case 0x21: for (u32 i = 0; i < C.cx(); i++) p8(dsdx() + i, toupper(g8(dsdx() + i))); ok(); return;
        case 0x22: for (u32 i = dsdx(); g8(i); i++) p8(i, toupper(g8(i))); ok(); return;
        case 0x23: AX(toupper(C.dl()) == 'Y' ? 1 : toupper(C.dl()) == 'N' ? 0 : 2); ok(); return;
        }
        err(1); return;
    }
    case 0x66: if (C.al() == 1) { BX(437); DX(437); } ok(); return;
    case 0x71: AX(0x7100); carry(true); return;  // no long filenames
    case 0x73: AX(0x7300); carry(true); return;
    }
    static bool seen[256];
    if (!seen[fn] && fn < 0x80) { seen[fn] = true; logf("dos: unhandled int 21h ax=%04x", C.ax()); }
    AL(0); carry(true);
}

static void int2f() {
    switch (C.ax()) {
    case 0x1600: AL(0); return;          // no Windows
    case 0x1680: AL(0); emu_idle(200000); return;
    case 0x1687: return;                 // no DPMI unless dpmi* answers
    case 0x4300: AL(0); return;
    case 0x4680: AL(0x80); return;
    case 0x4a01: BX(0); setseg(ES, 0xffff); DI(0xffff); return;
    case 0x4a02: setseg(ES, 0xffff); DI(0xffff); return;
    case 0x4a11: return;
    case 0xb700: AL(0); return;
    case 0x1200: AL(0xff); return;
    case 0x1203: setseg(DS, KSEG); return;
    case 0x1213: { u8 c = g8(C.at(SS, C.sp() + 6)); AL(toupper(c)); return; }
    case 0x122e: return;
    case 0x1300: return;
    case 0xae00: AL(0); return;
    }
}

static void absdisk(bool wr) {
    // int 25h/26h return with the flags still on the stack.
    DDrive* D = drive_get(C.al());
    if (!D || D->cdrom) { AX(0x0201); carry(true); }
    else if (wr) { AX(0x0300); carry(true); }
    else {
        u32 n = C.cx(), buf = C.at(DS, C.bx()), sec = C.dx();
        if (n == 0xffff) { sec = g32(buf); n = g16(buf + 4); buf = far2lin(g32(buf + 6)); }
        std::vector<u8> b(512);
        for (u32 i = 0; i < n && i < 128; i++) {
            std::fill(b.begin(), b.end(), 0);
            if (sec + i == 0) {
                static const u8 bs[] = {0xeb, 0x3c, 0x90, 'M', 'S', 'D', 'O', 'S', '5', '.', '0', 0, 2, 32, 1, 0, 2, 0, 2, 0, 0, 0xf8, 0x80, 0, 63, 0, 16, 0, 63, 0, 0, 0, 0, 0, 0x10, 0};
                memcpy(b.data(), bs, sizeof bs); b[0x24] = 0x80; b[0x26] = 0x29;
                u32 s = D->serial(); memcpy(&b[0x27], &s, 4); memcpy(&b[0x2b], "W98 DOS    FAT16   ", 19);
                b[510] = 0x55; b[511] = 0xaa;
            } else if (sec + i == 1 || sec + i == 129) { b[0] = 0xf8; b[1] = b[2] = b[3] = 0xff; }
            gwrite(buf + i * 512, b.data(), 512);
        }
        carry(false);
    }
    // The stub ends in RETF; restore IF from the pushed flags.
    u16 fl = g16(C.at(SS, C.sp() + 4));
    C.flag(IF, fl & IF);
}

void dos_init() {
    std::string v = g_game.get("dosver", "5.0");
    int ma = 5, mi = 0; sscanf(v.c_str(), "%d.%d", &ma, &mi); dos_major = ma; dos_minor = mi;
    kptr = KSEG << 4; kend = kptr + 0x3000;
    memset(RAM + 0x500, 0, 0x300);
    lol = kdata(0x80) + 0x10;
    sda = kdata(0x80);
    cds = kdata(26 * 0x58);
    sfta = kdata(6 + 100 * 0x3b);
    dpb = kdata(0x40);
    media = kdata(2); s8w(media, 0xf8);
    country = kdata(34);
    upcase = kdata(130 + 258);
    scratch = kdata(16);
    u32 stub = kdata(4); rom_put(stub, {0xcb, 0xcb, 0xcb, 0xcb});
    u16 so = kfar(stub);

    // device chain: NUL -> CON -> AUX -> PRN -> CLOCK$ -> block
    struct { Dev d; const char* n; u16 at; } dl[] = {{D_NUL, "NUL     ", 0x8004}, {D_CON, "CON     ", 0x8013}, {D_AUX, "AUX     ", 0x8000}, {D_PRN, "PRN     ", 0xa0c0}, {D_CLOCK, "CLOCK$  ", 0x8008}};
    u32 prev = 0;
    for (auto& d : dl) {
        u32 a = d.d == D_NUL ? lol + 0x22 : kdata(18);
        devs[d.d] = a;
        s32w(a, 0xffffffff); s16w(a + 4, d.at); s16w(a + 6, so); s16w(a + 8, so); memcpy(RAM + a + 10, d.n, 8);
        if (prev) s32w(prev, kfar(a));
        prev = a;
    }
    u32 blk = kdata(18); s32w(prev, kfar(blk)); s32w(blk, 0xffffffff); s16w(blk + 4, 0x08c2); s16w(blk + 6, so); s16w(blk + 8, so); s8w(blk + 10, 3);

    s8w(dpb, 2); s8w(dpb + 1, 2); s16w(dpb + 2, 512); s8w(dpb + 4, 31); s8w(dpb + 5, 5); s16w(dpb + 6, 1); s8w(dpb + 8, 2);
    s16w(dpb + 9, 512); s16w(dpb + 0xb, 289); s16w(dpb + 0xd, 0x7fff); s16w(dpb + 0xf, 128); s16w(dpb + 0x11, 257);
    s32w(dpb + 0x13, kfar(blk)); s8w(dpb + 0x17, 0xf8); s32w(dpb + 0x19, 0xffffffff); s16w(dpb + 0x1f, 0x6000);

    s32w(sfta, 0xffffffff); s16w(sfta + 4, 100);
    rom_put(country, {0, 0, '$', 0, 0, 0, 0, ',', 0, '.', 0, '-', 0, ':', 0, 0, 2, 0});
    s32w(country + 0x12, kfar(stub)); s8w(country + 0x16, ',');
    s16w(upcase, 128); for (int i = 0; i < 128; i++) s8w(upcase + 2 + i, 128 + i);
    s16w(upcase + 130, 256); for (int i = 0; i < 256; i++) s8w(upcase + 132 + i, i);

    first_mcb = (kend >> 4);
    mset(first_mcb, 'Z', 0, 0xa000 - first_mcb - 1);
    s16w(lol - 2, first_mcb);
    s32w(lol, kfar(dpb)); s32w(lol + 4, kfar(sfta)); s32w(lol + 8, kfar(devs[D_CLOCK])); s32w(lol + 0xc, kfar(devs[D_CON]));
    s16w(lol + 0x10, 512); s32w(lol + 0x12, 0xffffffff); s32w(lol + 0x16, kfar(cds)); s32w(lol + 0x1a, 0xffffffff);
    s8w(lol + 0x20, 3); s8w(lol + 0x21, 26);
    s16w(lol + 0x3f, 20); s16w(lol + 0x41, 20); s8w(lol + 0x43, 3); s8w(lol + 0x44, 1); s16w(lol + 0x45, 1024);

    root_psp = mcb_alloc(0x80, 8);
    s16w(lin(root_psp - 1, 1), root_psp); mcb_name(root_psp, "COMMAND");
    u16 renv = mcb_alloc(0x40, root_psp);
    make_psp(root_psp, 0xa000, root_psp);
    s16w(lin(root_psp, 0x2c), renv);
    set_psp(root_psp);
    dta = mkfar(root_psp, 0x80);

    env = {{"COMSPEC", "C:\\COMMAND.COM"}, {"PATH", "C:\\"}, {"PROMPT", "$P$G"}, {"BLASTER", "A220 I7 D1 H5 T6"}};
    std::string eb = env_block(); memcpy(RAM + lin(renv, 0), eb.data(), std::min<size_t>(eb.size(), 0x3f0));

    fs_init();
    files_init();

    // CP/M style entry at F01D:FEF0 aliases 0000:00C0.
    int_hook(0x20, "int20", [] { terminate(0, 0); });
    int_hook(0x21, "int21", int21);
    int_hook(0x23, "int23", [] { carry(false); });
    int_hook(0x24, "int24", [] { AL(3); });
    for (int i = 0; i < 2; i++) {
        u32 a = rom_alloc(8);
        s8w(cb_code(a, cb_new(i ? "int26" : "int25", [i] { stat_int(0x25 + i, 0); if (trace_on(0x25 + i, C.ax())) trace_int(0x25 + i, ""); absdisk(i); })), 0xcb);
        int_raw(0x25 + i, romfar(a), [i] { absdisk(i); });
    }
    int_hook(0x27, "int27", [] { terminate(0, 3, (C.dx() + 15) / 16); });
    int_hook(0x28, "int28", [] {});
    int_hook(0x29, "int29", [] { con_out(C.al()); });
    int_hook(0x2e, "int2e", [] {
        u32 a = C.at(DS, C.si()); std::string s(g8(a), 0); gread(a + 1, s.data(), s.size());
        s = s.substr(0, s.find('\r'));
        DCpu sv = C; shell_line(s); Cpu* fpu = C.fpu; C = sv; C.fpu = fpu; AX(shell_errorlevel());
    });
    int_hook(0x2f, "int2f", int2f);
    s32w(lin(root_psp, 0xe), m32(0x23 * 4)); s32w(lin(root_psp, 0x12), m32(0x24 * 4));

    u32 r = rom_alloc(8);
    s8w(cb_code(r, cb_new("shellret", [] { terminate(0, 0); })), 0xf4);
    shell_ret = romfar(r);
    // int 22h for the root
    s32w(0x22 * 4, shell_ret);

    cpu_set_real_seg(SS, root_psp); C.r[ESP] = 0x7fe;
    cpu_set_real_seg(DS, root_psp); cpu_set_real_seg(ES, root_psp);
    cpu_set_real_seg(CS, 0xf000); C.eip = r & 0xffff;
    C.fl = 0x202;
}

void shell_run(const std::vector<std::string>& lines);
void dos_boot() {
    fs_mount_cd();
    // Replace placeholder headers with the working ones dmem/dcd registered.
    for (u32 link = devs[D_NUL], n = 0; n < 64; n++) {
        u32 h = m32(link); if ((h & 0xffff) == 0xffff) break;
        u32 a = far2lin(h);
        if (m16(a + 4) & 0x8000) {
            std::string nm((char*)RAM + a + 10, 8);
            u32 r = dmem_device(nm.c_str());
            if (r && r != h) { s32w(far2lin(r), m32(a)); s32w(link, r); a = far2lin(r); }
        }
        link = a;
    }
    std::string run = g_game.get("dosrun");
    auto lines = split_str(run, '|');
    if (!cfg.args.empty() && !lines.empty()) lines.back() += " " + cfg.args;
    shell_run(lines);
    if (!conlog.empty()) logf("con: %s", conlog.c_str());
    quit(shell_errorlevel());
}

}  // namespace dos
