// Translation of DOS and BIOS services issued directly from protected mode (Windows-style DPMI).
#include "dpmi.h"
#include <cstdlib>

namespace dos {
namespace dpmi {

namespace {
constexpr u32 XSZ = 0x4000, XDTA = 0x3f00, XMAX = 0x3e00;
int mode = -1;

u16 xseg() {
    if (!cl->xbuf) {
        cl->xbuf = dos_alloc(XSZ / 16);
        if (!cl->xbuf) fatal("dpmi: no conventional memory for translation");
        s16w(lin(cl->xbuf - 1, 1), cl->psp);
    }
    return cl->xbuf;
}
u32 xb(u32 o = 0) { return lin(xseg(), o); }

RmRegs regs() {
    RmRegs r; memcpy(r.r, C.r, 32); r.fl = C.fl | IF; r.ds = r.es = xseg(); return r;
}
void back(const RmRegs& r) {
    for (int i = 0; i < 8; i++) if (i != ESP) C.r[i] = r.r[i];
    C.fl = (C.fl & ~STATUS_FLAGS) | (r.fl & STATUS_FLAGS);
}
bool call(u8 v, RmRegs& r) { if (!rm_call(v, r)) return false; back(r); return true; }
void w16r(RmRegs& r, int i, u32 v) { r.r[i] = (r.r[i] & 0xffff0000) | (v & 0xffff); }

u32 str_in(u32 src, u32 o = 0, u32 max = 260) {
    std::string s = phys_str(src, max - 1);
    memcpy(P(xb(o)), s.c_str(), s.size() + 1);
    return s.size();
}
void fail(u16 e) { C.w(EAX, e); C.flag(CF, true); }
void ok() { C.flag(CF, false); }

// Generic: copy `n` bytes in, call with the pointer register(s) aimed at the buffer, copy out.
bool bufcall(u8 v, int seg, int reg, u32 n, bool in, bool out) {
    RmRegs r = regs(); u32 p = ptr(seg, reg);
    n = std::min(n, XMAX);
    if (in) phys_read(p, P(xb()), n); else memset(P(xb()), 0, n);
    w16r(r, reg, 0);
    if (!call(v, r)) return true;
    if (out) phys_write(p, P(xb()), n);
    setoff(reg, p - C.s[seg].base);
    return true;
}
bool strcall(int reg = EDX) {
    RmRegs r = regs(); u32 keep = C.r[reg];
    str_in(ptr(DS, reg)); w16r(r, reg, 0);
    if (call(0x21, r)) C.r[reg] = keep;
    return true;
}

void set_dta() {
    RmRegs r = regs(); r.r[EAX] = 0x1a00; r.r[EDX] = XDTA; rm_call(0x21, r);
}
u32 dta() { return sel_base(cl->dta.sel) + cl->dta.off; }

bool rw(bool write) {
    u32 n = C.cx(), p = ptr(DS, EDX), done = 0;
    u32 keep = C.r[EDX], kc = C.r[ECX], ka = C.r[EAX];
    do {
        u32 k = std::min(n - done, XMAX);
        RmRegs r = regs(); r.r[EAX] = ka; w16r(r, ECX, k); w16r(r, EDX, 0);
        if (write) phys_read(p + done, P(xb()), k);
        if (!call(0x21, r)) return true;
        if (r.fl & CF) break;
        u32 got = r.r[EAX] & 0xffff;
        if (!write) phys_write(p + done, P(xb()), got);
        done += got;
        C.w(EAX, done);
        if (got < k) break;
    } while (done < n);
    C.r[EDX] = keep; C.r[ECX] = kc;
    return true;
}

bool exec() {
    u32 pb = ptr(ES, EBX);
    int w = cl->b32 ? 4 : 2;
    auto fp = [&](int i, u16& sel) -> u32 {
        u32 a = pb + 2 + i * (w + 2);
        u32 o = w == 4 ? m32(a) : m16(a); sel = m16(a + w);
        return sel_valid(sel) ? sel_base(sel) + o : 0;
    };
    RmRegs r = regs();
    str_in(ptr(DS, EDX), 0);
    u32 b = xb(0x200);
    memset(P(b), 0, 0x200);
    u16 env = m16(pb);
    s16w(b, env && sel_valid(env) ? sel_base(env) >> 4 : 0);
    const u32 dst[3] = {0x220, 0x2c0, 0x300}, len[3] = {128, 37, 37};
    for (int i = 0; i < 3; i++) {
        u16 s; u32 src = fp(i, s);
        if (src) phys_read(src, P(xb(dst[i])), len[i]);
        else if (!i) s8w(xb(dst[i]) + 1, 13);
        s32w(b + 2 + i * 4, farp(xseg(), dst[i]));
    }
    w16r(r, EDX, 0); w16r(r, EBX, 0x200);
    // The environment in our PSP is a selector while we run.
    u32 e = lin(cl->psp, 0x2c); u16 ev = m16(e);
    if (cl->env_seg && ev == cl->env_sel) s16w(e, cl->env_seg);
    u32 kd = C.r[EDX], kb = C.r[EBX];
    Client* me = cl;
    if (!call(0x21, r)) return true;
    if (cl == me && me->env_seg && m16(e) == me->env_seg) s16w(e, ev);
    C.r[EDX] = kd; C.r[EBX] = kb;
    return true;
}

bool int21() {
    u8 ah = C.ah(), al = C.al();
    switch (ah) {
    case 0x09: {
        u32 p = ptr(DS, EDX), n = 0; u8 c;
        do { phys_read(p + n, &c, 1); s8w(xb(n), c); n++; } while (c != '$' && n < XMAX - 1);
        s8w(xb(n), '$');
        RmRegs r = regs(); w16r(r, EDX, 0); u32 k = C.r[EDX];
        if (call(0x21, r)) C.r[EDX] = k;
        return true;
    }
    case 0x0a: return bufcall(0x21, DS, EDX, 258, true, true);
    case 0x0c: if (al == 0x0a) return bufcall(0x21, DS, EDX, 258, true, true); return false;
    case 0x0f: case 0x10: case 0x11: case 0x12: case 0x13: case 0x14: case 0x15: case 0x16: case 0x17:
    case 0x21: case 0x22: case 0x23: case 0x24: case 0x27: case 0x28:
        if (ah == 0x11 || ah == 0x12 || ah == 0x14 || ah == 0x15 || ah == 0x21 || ah == 0x22) {
            set_dta(); phys_read(dta(), P(xb(XDTA)), 128);
            bufcall(0x21, DS, EDX, 44, true, true);
            if (C.cr0 & 1) phys_write(dta(), P(xb(XDTA)), 128);
            return true;
        }
        return bufcall(0x21, DS, EDX, 44, true, true);
    case 0x1a: cl->dta = {C.s[DS].sel, off(EDX)}; cl->dta_set = true; return true;
    case 0x2f: set_seg_safe(ES, cl->dta.sel); setoff(EBX, cl->dta.off); return true;
    case 0x25: set_vec(al, {C.s[DS].sel, off(EDX)}); return true;
    case 0x35: { Far f = get_vec(al); cpu_set_seg(ES, f.sel); setoff(EBX, f.off); return true; }
    case 0x29: {
        RmRegs r = regs(); u32 s = ptr(DS, ESI), d = ptr(ES, EDI);
        phys_read(s, P(xb()), 128); s8w(xb(128), 0); phys_read(d, P(xb(0x100)), 37);
        w16r(r, ESI, 0); w16r(r, EDI, 0x100);
        u32 ks = off(ESI), kd = off(EDI);
        if (!call(0x21, r)) return true;
        phys_write(d, P(xb(0x100)), 37);
        setoff(ESI, ks + (r.r[ESI] & 0xffff)); setoff(EDI, kd);
        return true;
    }
    case 0x38: if (al == 0xff || C.dx() == 0xffff) return false; return bufcall(0x21, DS, EDX, 34, false, true);
    case 0x39: case 0x3a: case 0x3b: case 0x3c: case 0x3d: case 0x41: case 0x43: case 0x5b: return strcall();
    case 0x3f: return rw(false);
    case 0x40: return rw(true);
    case 0x44:
        switch (al) {
        case 2: case 4: return bufcall(0x21, DS, EDX, C.cx(), true, true);
        case 3: case 5: return bufcall(0x21, DS, EDX, C.cx(), true, false);
        case 0xc: case 0xd: return bufcall(0x21, DS, EDX, 128, true, true);
        }
        return false;
    case 0x47: return bufcall(0x21, DS, ESI, 64, false, true);
    case 0x48: {
        u16 s, big = 0;
        if (C.bx() == 0xffff) { dos_alloc(0xffff, &big); C.w(EBX, big); fail(8); return true; }
        if (!dos_block(C.bx(), &s, &big)) { C.w(EBX, big); fail(8); return true; }
        C.w(EAX, s); ok(); return true;
    }
    case 0x49: {
        u16 s = C.s[ES].sel;
        if (dos_find(s)) { dos_unblock(s); ok(); return true; }
        if (sel_valid(s) && sel_base(s) < 0x100000 && dos_free(sel_base(s) >> 4)) {
            if ((s | 3) == (cl->env_sel | 3)) { cl->env_seg = 0; s16w(lin(cl->psp, 0x2c), 0); }
            ok(); return true;
        }
        fail(9); return true;
    }
    case 0x4a: {
        u16 s = C.s[ES].sel, big = 0; bool r;
        if (dos_find(s)) r = dos_reblock(s, C.bx(), &big);
        else if (sel_valid(s) && sel_base(s) < 0x100000) r = dos_resize(sel_base(s) >> 4, C.bx(), &big);
        else { fail(9); return true; }
        if (r) ok(); else { C.w(EBX, big); fail(8); }
        return true;
    }
    case 0x4b: if (al == 0) return exec(); fail(1); return true;
    case 0x4e: case 0x4f: {
        set_dta();
        phys_read(dta(), P(xb(XDTA)), 43);
        RmRegs r = regs(); u32 k = C.r[EDX];
        if (ah == 0x4e) { str_in(ptr(DS, EDX)); w16r(r, EDX, 0); }
        if (!call(0x21, r)) return true;
        C.r[EDX] = k;
        if (!(r.fl & CF)) phys_write(dta(), P(xb(XDTA)), 43);
        return true;
    }
    case 0x50: {
        RmRegs r = regs();
        if (sel_valid(C.bx())) { w16r(r, EBX, sel_base(C.bx()) >> 4); cl->psp_map[r.r[EBX] & 0xffff] = C.bx(); }
        u32 k = C.r[EBX]; if (call(0x21, r)) C.r[EBX] = k;
        return true;
    }
    case 0x51: case 0x62: {
        RmRegs r = regs();
        if (!call(0x21, r)) return true;
        u16 p = r.r[EBX];
        u16 s = p == cl->psp ? cl->psp_sel : 0;
        if (!s && cl->psp_map.count(p)) { s = cl->psp_map[p]; if (!sel_valid(s) || sel_base(s) != u32(p) << 4) s = 0; }
        C.w(EBX, s ? s : sel_for_seg(p));
        return true;
    }
    case 0x34: { RmRegs r = regs(); if (call(0x21, r)) set_seg_safe(ES, sel_for_seg(r.es)); return true; }
    case 0x5d:
        if (al == 6 || al == 0xb) { RmRegs r = regs(); if (call(0x21, r) && !(r.fl & CF)) set_seg_safe(DS, sel_for_seg(r.ds)); return true; }
        return false;
    case 0x52: case 0x1f: case 0x32: {
        RmRegs r = regs();
        if (!call(0x21, r)) return true;
        if (ah == 0x52) set_seg_safe(ES, sel_for_seg(r.es)); else set_seg_safe(DS, sel_for_seg(r.ds));
        return true;
    }
    case 0x1b: case 0x1c: {
        RmRegs r = regs();
        if (!call(0x21, r)) return true;
        set_seg_safe(DS, sel_for_seg(r.ds)); return true;
    }
    case 0x56: {
        RmRegs r = regs(); u32 kd = C.r[EDX], kf = C.r[EDI];
        str_in(ptr(DS, EDX), 0); str_in(ptr(ES, EDI), 0x200);
        w16r(r, EDX, 0); w16r(r, EDI, 0x200);
        if (call(0x21, r)) { C.r[EDX] = kd; C.r[EDI] = kf; }
        return true;
    }
    case 0x5a: {
        RmRegs r = regs(); u32 p = ptr(DS, EDX), k = C.r[EDX];
        u32 n = str_in(p); memset(P(xb(n)), 0, 16);
        w16r(r, EDX, 0);
        if (!call(0x21, r)) return true;
        C.r[EDX] = k;
        if (!(r.fl & CF)) phys_write(p, P(xb()), strlen((char*)P(xb())) + 1);
        return true;
    }
    case 0x60: {
        RmRegs r = regs(); u32 d = ptr(ES, EDI), ks = C.r[ESI], kf = C.r[EDI];
        str_in(ptr(DS, ESI)); w16r(r, ESI, 0); w16r(r, EDI, 0x200);
        if (!call(0x21, r)) return true;
        C.r[ESI] = ks; C.r[EDI] = kf;
        if (!(r.fl & CF)) phys_write(d, P(xb(0x200)), strlen((char*)P(xb(0x200))) + 1);
        return true;
    }
    case 0x63: if (al == 0) { RmRegs r = regs(); if (call(0x21, r)) set_seg_safe(DS, sel_for_seg(r.ds)); return true; } return false;
    case 0x65: if (al == 1 || (al >= 2 && al <= 7)) return bufcall(0x21, ES, EDI, std::min<u32>(C.cx(), 64), false, true); return false;
    case 0x69: return bufcall(0x21, DS, EDX, 25, true, true);
    case 0x6c: return strcall(ESI);
    case 0x71: fail(0x7100); return true;
    }
    return false;
}

bool int10() {
    u8 ah = C.ah(), al = C.al();
    switch (ah) {
    case 0x10:
        if (al == 0x02) return bufcall(0x10, ES, EDX, 17, true, false);
        if (al == 0x09) return bufcall(0x10, ES, EDX, 17, false, true);
        if (al == 0x12) return bufcall(0x10, ES, EDX, C.cx() * 3, true, false);
        if (al == 0x17) return bufcall(0x10, ES, EDX, C.cx() * 3, false, true);
        return false;
    case 0x11:
        if (al == 0x30) { RmRegs r = regs(); if (call(0x10, r)) set_seg_safe(ES, sel_for_seg(r.es)); return true; }
        if ((al & 0xef) == 0) return bufcall(0x10, ES, EBP, C.cx() * C.bh(), true, false);
        return false;
    case 0x13: return bufcall(0x10, ES, EBP, C.cx() * (al & 2 ? 2 : 1), true, false);
    case 0x1b: {
        u32 p = ptr(ES, EDI);
        bufcall(0x10, ES, EDI, 64, false, true);
        u32 f = m32(xb());
        if (f && (C.cr0 & 1)) s16w(p + 2, sel_for_seg(f >> 16));
        return true;
    }
    case 0x4f:
        switch (al) {
        case 0: {
            u32 p = ptr(ES, EDI);
            bufcall(0x10, ES, EDI, 512, true, true);
            if (!(C.cr0 & 1) || C.ax() != 0x4f) return true;
            for (int o : {6, 14, 22, 26, 30}) {
                if (o > 14 && m16(xb(4)) < 0x200) break;
                u32 f = m32(xb(o)); if (!f) continue;
                u32 a = farlin(f);
                u16 s = a >= xb() && a < xb(512) ? 0 : sel_for_seg(f >> 16);
                if (s) s16w(p + o + 2, s);
                else { s16w(p + o, (f & 0xffff) + off(EDI)); s16w(p + o + 2, C.s[ES].sel); }
            }
            return true;
        }
        case 1: return bufcall(0x10, ES, EDI, 256, true, true);
        case 9: return bufcall(0x10, ES, EDI, C.cx() * 4, true, C.bl() == 1);
        }
        return false;
    }
    return false;
}

bool int33() {
    switch (C.ax()) {
    case 0x09: return bufcall(0x33, ES, EDX, 64, true, false);
    case 0x16: return bufcall(0x33, ES, EDX, C.bx(), false, true);
    case 0x17: return bufcall(0x33, ES, EDX, C.bx(), true, false);
    case 0x0c: case 0x14: {
        static Far prev; static u16 pmask;
        RmRegs r = regs(); u32 k = C.r[EDX]; u16 fn = C.ax(), mask = C.cx();
        Far f{C.s[ES].sel, off(EDX)}, old = prev; u16 om = pmask;
        r.r[EAX] = 0x0c;
        u32 t = mask ? mouse_bridge(f) : 0;
        r.es = t >> 16; r.r[EDX] = t & 0xffff;
        prev = mask ? f : Far{}; pmask = mask;
        if (!call(0x33, r)) return true;
        C.r[EDX] = k;
        if (fn == 0x14) { C.w(ECX, om); set_seg_safe(ES, old.sel); setoff(EDX, old.off); }
        return true;
    }
    }
    return false;
}
}  // namespace

bool xlate_on() {
    if (mode < 0) mode = g_game.num_opt("dpmixlate", 2);
    return mode == 1 || (mode == 2 && !cl->b32);
}
void xlate_end(Client* c) { if (c->xbuf) { dos_free(c->xbuf); c->xbuf = 0; } }

bool xlate(u8 v) {
    switch (v) {
    case 0x21: return int21();
    case 0x10: return int10();
    case 0x33: return int33();
    case 0x15:
        if (C.ah() == 0x87) return bufcall(0x15, ES, ESI, 48, true, false);
        if (C.ah() == 0xc0) { RmRegs r = regs(); if (call(0x15, r) && !(r.fl & CF)) set_seg_safe(ES, sel_for_seg(r.es)); return true; }
        return false;
    case 0x1a: if (C.ah() == 0xb1 && C.al() == 0x0e) return bufcall(0x1a, ES, EDI, 256, true, true); return false;
    case 0x25: case 0x26: fail(0x8002); return true;
    case 0x2f:
        if (C.ah() == 0x15) switch (C.al()) {
            case 1: return bufcall(0x2f, ES, EBX, 5, false, true);
            case 2: case 3: case 4: return bufcall(0x2f, ES, EBX, 38, false, true);
            case 5: return bufcall(0x2f, ES, EBX, 2048, false, true);
            case 0xd: return bufcall(0x2f, ES, EBX, 1, false, true);
            }
        return false;
    }
    return false;
}

}  // namespace dpmi
}  // namespace dos
