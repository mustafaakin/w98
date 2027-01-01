#include "audio.h"
#include <cctype>

using namespace aud;

namespace {

enum : u32 { E_NOTFOUND = 257, E_NOMEM = 258, E_CANTOPEN = 259, E_CANTREAD = 261, E_CANTWRITE = 262, E_CANTSEEK = 263,
             E_CANTEXPAND = 264, E_CHUNKNOTFOUND = 265, E_UNBUFFERED = 266 };
enum : u32 { F_CREATE = 0x1000, F_ALLOCBUF = 0x10000, F_DIRTY = 0x10000000 };
constexpr u32 RIFF = fourcc("RIFF"), LIST = fourcc("LIST"), FCC_MEM = fourcc("MEM "), FCC_DOS = fourcc("DOS ");
constexpr u32 DEFBUF = 8192;

struct MM {
    u32 h = 0, flags = 0, fcc = FCC_DOS, proc = 0, ginfo = 0;
    u32 adw[3] = {};
    VFile* f = nullptr;
    bool ownf = true, mem = false, ownbuf = false, dirty = false;
    u32 buf = 0, cap = 0;
    u32 off = 0;    // file offset of buf[0]
    u32 valid = 0;  // bytes held in buf
    u32 pos = 0;    // logical position
};
std::map<u32, std::unique_ptr<MM>> files;
u32 next_h = 0x6D00;
std::map<u32, u32> procs;  // installed I/O procedures

MM* get(u32 h) { auto it = files.find(h); return it == files.end() ? nullptr : it->second.get(); }

void store(MM& m, u32 p) {
    memset(MEM + p, 0, 72);
    w32(p, (m.flags & ~F_DIRTY) | (m.dirty ? F_DIRTY : 0));
    w32(p + 4, m.fcc); w32(p + 8, m.proc);
    w32(p + 20, m.cap); w32(p + 24, m.buf);
    w32(p + 28, m.buf + (m.pos - m.off));
    w32(p + 32, m.buf + (m.mem ? m.cap : m.valid));
    w32(p + 36, m.buf + m.cap);
    w32(p + 40, m.off);
    w32(p + 44, m.mem ? m.cap : m.off + m.valid);
    for (int i = 0; i < 3; i++) w32(p + 48 + 4 * i, m.adw[i]);
    w32(p + 68, m.h);
}
s32 ioproc(MM& m, u32 msg, u32 a, u32 b) {
    store(m, m.ginfo);
    s32 r = (s32)guest_call(m.proc, {m.ginfo, msg, a, b});
    for (int i = 0; i < 3; i++) m.adw[i] = r32(m.ginfo + 48 + 4 * i);
    return r;
}
s64 raw_read(MM& m, u32 at, void* d, u32 n) {
    if (m.f) { vfs_seek(m.f, at, 0); return std::max<s64>(0, vfs_read(m.f, d, n)); }
    u32 g = (u8*)d >= MEM && (u8*)d < MEM + (1ull << 32) ? u32((u8*)d - MEM) : 0;
    u32 tmp = g ? g : galloc(n);
    ioproc(m, 2, at, 0);
    s32 r = ioproc(m, 0, tmp, n);
    if (!g) { if (r > 0) memcpy(d, MEM + tmp, std::min<u32>(r, n)); gfree(tmp); }
    return std::clamp<s32>(r, 0, n);
}
s64 raw_write(MM& m, u32 at, const void* d, u32 n) {
    if (m.f) { vfs_seek(m.f, at, 0); return vfs_write(m.f, d, n); }
    u32 tmp = galloc(n);
    memcpy(MEM + tmp, d, n);
    ioproc(m, 2, at, 0);
    s32 r = ioproc(m, 1, tmp, n);
    gfree(tmp);
    return r;
}
s64 raw_size(MM& m) { return m.f ? vfs_size(m.f) : ioproc(m, 2, 0, 2); }

bool flush(MM& m) {
    if (m.mem || !m.dirty) return true;
    m.dirty = false;
    return !m.valid || raw_write(m, m.off, MEM + m.buf, m.valid) == m.valid;
}
void drop(MM& m) { flush(m); m.off = m.pos; m.valid = 0; }
bool inside(MM& m) { return m.pos >= m.off && m.pos - m.off <= m.valid; }
bool ensure_buf(MM& m) {
    if (m.buf) return true;
    m.buf = galloc(DEFBUF);
    if (!m.buf) return false;
    m.cap = DEFBUF; m.ownbuf = true; m.flags |= F_ALLOCBUF;
    m.off = m.pos; m.valid = 0;
    return true;
}
void fill(MM& m) {
    drop(m);
    m.valid = (u32)raw_read(m, m.off, MEM + m.buf, m.cap);
}
bool expand(MM& m, u32 need) {
    if (need <= m.cap) return true;
    if (!m.ownbuf || !m.adw[0]) return false;
    u32 n = m.cap + ((need - m.cap + m.adw[0] - 1) / m.adw[0]) * m.adw[0];
    u32 b = grealloc(m.buf, n);
    if (!b) return false;
    m.buf = b; m.cap = n;
    return true;
}

s32 rd_(MM& m, void* d, u32 n) {
    u8* o = (u8*)d;
    if (m.mem) {
        u32 k = m.pos < m.cap ? std::min(n, m.cap - m.pos) : 0;
        if (k) memmove(o, MEM + m.buf + m.pos, k);
        m.pos += k;
        return k;
    }
    u32 done = 0;
    while (done < n) {
        if (!inside(m)) drop(m);
        u32 avail = m.valid - (m.pos - m.off);
        if (avail) {
            u32 k = std::min(avail, n - done);
            memmove(o + done, MEM + m.buf + (m.pos - m.off), k);
            m.pos += k; done += k;
            continue;
        }
        if (!m.buf || n - done >= m.cap) {
            drop(m);
            u32 k = (u32)raw_read(m, m.pos, o + done, n - done);
            m.pos += k; done += k;
            m.off = m.pos;
            break;
        }
        fill(m);
        if (!m.valid) break;
    }
    return done;
}
s32 wr_(MM& m, const void* d, u32 n) {
    if (m.mem) {
        if (!expand(m, m.pos + n)) n = m.pos < m.cap ? m.cap - m.pos : 0;
        if (n) memmove(MEM + m.buf + m.pos, d, n);
        m.pos += n; m.dirty = true;
        return n;
    }
    if (!flush(m)) return -1;
    s64 k = n ? raw_write(m, m.pos, d, n) : 0;
    if (k > 0) m.pos += (u32)k;
    m.off = m.pos; m.valid = 0;
    return (s32)k;
}
s32 seek_(MM& m, s64 off, int wh) {
    s64 base = wh == 0 ? 0 : wh == 1 ? m.pos : m.mem ? m.cap : (flush(m), raw_size(m));
    s64 p = base + off;
    if (wh < 0 || wh > 2 || p < 0 || p > 0x7FFFFFFF) return -1;
    if (m.mem && p > m.cap) return -1;
    m.pos = (u32)p;
    if (!m.mem && !inside(m)) drop(m);
    return (s32)p;
}
void load(MM& m, u32 p) {
    u32 next = r32(p + 28);
    if (!m.buf || next < m.buf || next - m.buf > m.cap) return;
    m.pos = m.off + (next - m.buf);
    if (r32(p) & F_DIRTY) {
        m.dirty = true;
        if (!m.mem) m.valid = std::max(m.valid, m.pos - m.off);
    }
}

u32 open_(u32 name, u32 info, u32 fl) {
    auto fail = [&](u32 e) -> u32 { if (info) w32(info + 12, e); return 0; };
    auto up = std::make_unique<MM>();
    MM& m = *up;
    m.h = next_h += 4;
    m.flags = fl;
    u32 cch = 0, pbuf = 0, fcc = 0;
    if (info) {
        fcc = r32(info + 4); m.proc = r32(info + 8);
        cch = r32(info + 20); pbuf = r32(info + 24);
        for (int i = 0; i < 3; i++) m.adw[i] = r32(info + 48 + 4 * i);
        w32(info + 12, 0);
    }
    std::string path = gok(name) ? gstr(name) : "";
    if (!m.proc && !procs.empty()) {
        u32 want = fcc;
        if (!want) if (auto plus = path.find('+'); plus != std::string::npos) {
            auto dot = path.rfind('.', plus);
            if (dot != std::string::npos) for (int i = 0; i < 4; i++) want |= u32(dot + 1 + i < plus ? toupper((u8)path[dot + 1 + i]) : ' ') << (8 * i);
        }
        if (auto it = procs.find(want); want && it != procs.end()) { fcc = want; m.proc = it->second; }
    }
    if (fl & 0x100) {  // MMIO_PARSE
        if (gok(name) && path.size() < 128 && api_find("kernel32.dll", "GetFullPathNameA")) {
            u32 t = galloc(260);
            u32 n = call_api("kernel32.dll", "GetFullPathNameA", {name, 260, t, 0});
            if (n && n < 128) gstrcpy(name, gstr(t), 128);
            gfree(t);
        }
        return 1;
    }
    if (fl & 0x4000) {         // MMIO_EXIST
        VFile* f = vfs_open(path);
        if (!f) return fail(E_NOTFOUND);
        vfs_close(f);
        return 1;
    }
    if (fl & 0x200) {          // MMIO_DELETE
        bool ok;
        u32 r = call_api("kernel32.dll", "DeleteFileA", {name}, &ok);
        return r ? 1 : fail(E_NOTFOUND);
    }
    if (fcc == FCC_MEM || (!name && !m.proc && !fcc && (pbuf || cch))) {
        m.mem = true; m.fcc = FCC_MEM; m.proc = 0;
        if (pbuf) { m.buf = pbuf; m.cap = cch; }
        else {
            m.cap = cch ? cch : DEFBUF;
            m.buf = galloc(m.cap);
            if (!m.buf) return fail(E_NOMEM);
            m.ownbuf = true; m.flags |= F_ALLOCBUF;
        }
    } else {
        if (m.proc) {
            m.fcc = fcc;
            m.ginfo = galloc(72);
            if (s32 r = ioproc(m, 3, name, 0)) { gfree(m.ginfo); return fail(r); }
        } else if (!name) {
            m.f = handle_file(m.adw[0]);
            m.ownf = false;
            if (!m.f) return fail(E_CANTOPEN);
            m.pos = m.off = (u32)std::max<s64>(0, vfs_seek(m.f, 0, 1));
        } else {
            bool c = fl & F_CREATE, w = (fl & 3) || c;
            m.f = vfs_open(path, w, c, c);
            if (!m.f) return fail(c ? E_CANTOPEN : E_NOTFOUND);
        }
        if (pbuf && cch) { m.buf = pbuf; m.cap = cch; }
        else if ((fl & F_ALLOCBUF) || cch) {
            m.cap = cch ? cch : DEFBUF;
            m.buf = galloc(m.cap);
            if (!m.buf) { if (m.f && m.ownf) vfs_close(m.f); return fail(E_NOMEM); }
            m.ownbuf = true; m.flags |= F_ALLOCBUF;
        }
    }
    u32 h = m.h;
    files[h] = std::move(up);
    return h;
}

struct Ck { u32 id, size, type, off, flags; };

}  // namespace

API("winmm.dll", mmioOpenA, 3) { return open_(a[0], gok(a[1]) ? a[1] : 0, a[2]); }

API("winmm.dll", mmioClose, 2) {
    MM* m = get(a[0]);
    if (!m) return MM_INVALHANDLE;
    bool ok = flush(*m);
    if (m->proc) { ioproc(*m, 4, a[1], 0); gfree(m->ginfo); }
    if (m->f) {
        if (m->ownf) vfs_close(m->f); else vfs_seek(m->f, m->pos, 0);
    }
    if (m->ownbuf) gfree(m->buf);
    files.erase(a[0]);
    return ok ? 0 : E_CANTWRITE;
}
API("winmm.dll", mmioRead, 3) {
    MM* m = get(a[0]);
    if (!m || a.i(2) < 0) return u32(-1);
    if (!a[2]) return 0;
    if (!gok(a[1])) return u32(-1);
    return rd_(*m, MEM + a[1], a[2]);
}
API("winmm.dll", mmioWrite, 3) {
    MM* m = get(a[0]);
    if (!m || a.i(2) < 0) return u32(-1);
    if (!a[2]) return 0;
    if (!gok(a[1])) return u32(-1);
    return wr_(*m, MEM + a[1], a[2]);
}
API("winmm.dll", mmioSeek, 3) {
    MM* m = get(a[0]);
    return m ? u32(seek_(*m, a.i(1), a.i(2))) : u32(-1);
}
API("winmm.dll", mmioFlush, 2) {
    MM* m = get(a[0]);
    if (!m) return MM_INVALHANDLE;
    if (!flush(*m)) return E_CANTWRITE;
    if ((a[1] & 0x10) && !m->mem) drop(*m);
    return 0;
}
API("winmm.dll", mmioGetInfo, 3) {
    MM* m = get(a[0]);
    if (!m) return MM_INVALHANDLE;
    if (!gok(a[1])) return MM_INVALPARAM;
    if (!m->mem && !ensure_buf(*m)) return E_NOMEM;
    store(*m, a[1]);
    return 0;
}
API("winmm.dll", mmioSetInfo, 3) {
    MM* m = get(a[0]);
    if (!m) return MM_INVALHANDLE;
    if (!gok(a[1])) return MM_INVALPARAM;
    load(*m, a[1]);
    return 0;
}
API("winmm.dll", mmioAdvance, 3) {
    MM* m = get(a[0]);
    if (!m) return MM_INVALHANDLE;
    if (!m->mem && !ensure_buf(*m)) return E_NOMEM;
    u32 info = gok(a[1]) ? a[1] : 0;
    bool write = (a[2] & 3) == 1;
    if (info) {
        load(*m, info);
        // Some writers forget MMIO_DIRTY.
        if (write && !m->mem && m->pos > m->off) { m->dirty = true; m->valid = std::max(m->valid, m->pos - m->off); }
    }
    u32 r = 0;
    if (m->mem) {
        if (write && m->pos >= m->cap && !expand(*m, m->cap + 1)) r = E_CANTEXPAND;
    } else {
        if (!flush(*m)) r = E_CANTWRITE;
        if (write) drop(*m); else fill(*m);
    }
    if (info) store(*m, info);
    return r;
}
API("winmm.dll", mmioSetBuffer, 4) {
    MM* m = get(a[0]);
    if (!m) return MM_INVALHANDLE;
    if (m->mem) return E_CANTWRITE;
    if (!flush(*m)) return E_CANTWRITE;
    if (m->ownbuf) gfree(m->buf);
    m->buf = 0; m->cap = 0; m->ownbuf = false; m->off = m->pos; m->valid = 0;
    m->flags &= ~F_ALLOCBUF;
    if (a[2]) {
        m->buf = a[1] ? a[1] : galloc(a[2]);
        if (!m->buf) return E_NOMEM;
        m->cap = a[2]; m->ownbuf = !a[1];
        if (m->ownbuf) m->flags |= F_ALLOCBUF;
    }
    return 0;
}

API("winmm.dll", mmioDescend, 4) {
    MM* m = get(a[0]);
    if (!m) return MM_INVALHANDLE;
    if (!gok(a[1])) return MM_INVALPARAM;
    Ck ck = rd<Ck>(a[1]);
    u32 fl = a[3] & 0x70;
    u32 want = fl == 0x10 ? ck.id : ck.type;
    u64 limit = 0xFFFFFFFFull;
    if (gok(a[2])) { Ck par = rd<Ck>(a[2]); limit = u64(par.off) + par.size; }
    u32 start = m->pos;
    for (;;) {
        u32 hdr[2];
        if (u64(m->pos) + 8 > limit || rd_(*m, hdr, 8) != 8) break;
        Ck c{hdr[0], hdr[1], 0, m->pos, 0};
        if (c.id == RIFF || c.id == LIST) {
            if (rd_(*m, &c.type, 4) != 4) break;
        }
        bool hit = !fl || (fl == 0x10 && c.id == want) || (fl == 0x20 && c.id == RIFF && c.type == want) ||
                   (fl == 0x40 && c.id == LIST && c.type == want);
        if (hit) { wr<Ck>(a[1], c); return 0; }
        u64 nx = u64(c.off) + c.size + (c.size & 1);
        if (nx >= limit || seek_(*m, nx, 0) < 0) break;
    }
    seek_(*m, start, 0);
    return E_CHUNKNOTFOUND;
}
API("winmm.dll", mmioCreateChunk, 3) {
    MM* m = get(a[0]);
    if (!m) return MM_INVALHANDLE;
    if (!gok(a[1])) return MM_INVALPARAM;
    Ck c = rd<Ck>(a[1]);
    if (a[2] & 0x20) c.id = RIFF;
    if (a[2] & 0x40) c.id = LIST;
    c.off = m->pos + 8;
    c.flags = F_DIRTY;
    u32 n = (c.id == RIFF || c.id == LIST) ? 12 : 8;
    if (wr_(*m, &c, n) != (s32)n) return E_CANTWRITE;
    wr<Ck>(a[1], c);
    return 0;
}
API("winmm.dll", mmioAscend, 3) {
    MM* m = get(a[0]);
    if (!m) return MM_INVALHANDLE;
    if (!gok(a[1])) return MM_INVALPARAM;
    Ck c = rd<Ck>(a[1]);
    if (c.flags & F_DIRTY) {
        c.size = m->pos - c.off;
        if (c.size & 1) { u8 z = 0; wr_(*m, &z, 1); }
        if (seek_(*m, c.off - 4, 0) < 0) return E_CANTSEEK;
        if (wr_(*m, &c.size, 4) != 4) return E_CANTWRITE;
        c.flags &= ~F_DIRTY;
        wr<Ck>(a[1], c);
    }
    s64 end = s64(c.off) + c.size + (c.size & 1);
    if (m->mem && end > m->cap) end = m->cap;
    return seek_(*m, end, 0) < 0 ? E_CANTSEEK : 0;
}
API("winmm.dll", mmioStringToFOURCCA, 2) {
    const char* s = gstr(a[0]);
    u32 r = 0;
    for (int i = 0; i < 4; i++) {
        u8 c = *s ? (u8)*s++ : ' ';
        if (a[1] & 0x10) c = toupper(c);
        r |= u32(c) << (8 * i);
    }
    return r;
}
API("winmm.dll", mmioInstallIOProcA, 3) {
    u32 fcc = a[0], proc = a[1], fl = a[2];
    if (fl & 0x40000) { auto it = procs.find(fcc); return it == procs.end() ? 0 : it->second; }
    if (fl & 0x20000) { auto it = procs.find(fcc); if (it == procs.end()) return 0; u32 p = it->second; procs.erase(it); return p; }
    if (!proc) return 0;
    procs[fcc] = proc;
    return proc;
}
API("winmm.dll", mmioSendMessage, 4) {
    MM* m = get(a[0]);
    if (!m || !m->proc || a[1] < 0x8000) return 0;
    return ioproc(*m, a[1], a[2], a[3]);
}
API("winmm.dll", mmioRenameA, 4) {
    if (!gok(a[0]) || !gok(a[1])) return E_NOTFOUND;
    return call_api("kernel32.dll", "MoveFileA", {a[0], a[1]}) ? 0 : E_NOTFOUND;
}
API("winmm.dll", mmioOpenW, 3) {
    u32 n = gok(a[0]) ? gstrdup(wstr(a[0])) : 0;
    u32 r = open_(n, gok(a[1]) ? a[1] : 0, a[2]);
    if (n) gfree(n);
    return r;
}
API("winmm.dll", mmioStringToFOURCCW, 2) {
    std::string s = wstr(a[0]);
    u32 r = 0;
    for (int i = 0; i < 4; i++) {
        u8 c = i < (int)s.size() ? u8(s[i]) : ' ';
        if (a[1] & 0x10) c = toupper(c);
        r |= u32(c) << (8 * i);
    }
    return r;
}
