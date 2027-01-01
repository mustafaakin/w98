// IDirect3DDevice v1 execute buffers and matrix handles.
#include "d3d.h"

namespace d3d {

std::vector<Mat> matrices(1);

void set_matrix(Dev* d, u32 h, const Mat& m) {
    matrices[h] = m;
    for (int i = 1; i <= 3; i++) if (d->math[i] == h) d->s.xf[i] = m;
}

static bool mh(u32 h) { return h && h < matrices.size(); }

u32 execute(Dev* d, EBuf* e, VpObj* v) {
    if (v) { d->vp = v; vp_activate(d, v); }
    u32 base = e->mem, vbase = base + e->data[1];
    u32 p = base + e->data[3], end = base + e->size;
    if (e->data[4] && e->data[3] + e->data[4] <= e->size) end = p + e->data[4];
    u32& status = e->data[7];
    bool dbg = dumping();
    if (dbg) logf("exec size=%u voff=%u nv=%u ioff=%u ilen=%u status=%x vp=%u,%u,%u,%u kind=%d", e->size, e->data[1], e->data[2], e->data[3], e->data[4], status,
                  d->s.vp.x, d->s.vp.y, d->s.vp.w, d->s.vp.h, v ? v->kind : -1);
    std::vector<u16> idx;
    auto need = [&](u32 n) { if (e->pv.size() < n) e->pv.resize(n); if (e->scr.size() < n) e->scr.resize(n); };
    auto flush = [&](u32 prim, int per) {
        // Split runs by coordinate space.
        size_t i = 0;
        while (i < idx.size()) {
            bool r = e->scr[idx[i]]; size_t j = i;
            while (j < idx.size() && bool(e->scr[idx[j]]) == r) j += per;
            draw_pv(d, prim, e->pv.data(), u32(e->pv.size()), &idx[i], u32(j - i), r);
            i = j;
        }
        idx.clear();
    };
    int guard = 1 << 20;
    while (p + 4 <= end && guard--) {
        u32 ins = p; u8 op = r8(p), sz = r8(p + 1); u32 n = r16(p + 2);
        p += 4;
        if (dbg) logf("  op %u sz=%u n=%u [%x %x %x %x]", op, sz, n, r32(p), r32(p + 4), r32(p + 8), r32(p + 12));
        if (op == 11) break;
        if (u64(p) + u64(sz) * n > end) break;
        u32 q = p; p += sz * n;
        switch (op) {
        case 1:
            for (u32 i = 0; i < n; i++, q += sz) {
                u32 c = r16(q), f = r16(q + 2);
                for (u32 k = 0; k < c && f + k < e->pv.size(); k++) idx.push_back(f + k);
            }
            flush(1, 1); break;
        case 2: case 3: {
            int per = op == 2 ? 2 : 3;
            for (u32 i = 0; i < n; i++, q += sz) {
                u16 t[3] = {r16(q), r16(q + 2), per == 3 ? r16(q + 4) : u16(0)};
                if (t[0] >= e->pv.size() || t[1] >= e->pv.size() || t[2] >= e->pv.size()) continue;
                idx.insert(idx.end(), t, t + per);
            }
            flush(op == 2 ? 2 : 4, per); break;
        }
        case 4:
            for (u32 i = 0; i < n; i++, q += sz) if (mh(r32(q)) && mh(r32(q + 4))) set_matrix(d, r32(q), matrices[r32(q + 4)]);
            break;
        case 5:
            for (u32 i = 0; i < n; i++, q += sz)
                if (mh(r32(q)) && mh(r32(q + 4)) && mh(r32(q + 8))) set_matrix(d, r32(q), mul(matrices[r32(q + 4)], matrices[r32(q + 8)]));
            break;
        case 6:
            for (u32 i = 0; i < n; i++, q += sz) {
                u32 k = r32(q), h = r32(q + 4);
                if (k >= 1 && k <= 3 && mh(h)) { d->math[k] = h; d->s.xf[k] = matrices[h]; }
            }
            break;
        case 7: for (u32 i = 0; i < n; i++, q += sz) set_ls(d, r32(q), r32(q + 4)); break;
        case 8:
            for (u32 i = 0; i < n; i++, q += sz) {
                u32 k = r32(q), val = r32(q + 4);
                if (k > 256 && k < 512) d->lock[k - 256] = val != 0;
                else if (k < 256 && !d->lock[k]) set_rs(d, k, val);
            }
            break;
        case 9:
            for (u32 i = 0; i < n; i++, q += sz) {
                u32 fl = r32(q), src = r16(q + 4), dst = r16(q + 6), cnt = r32(q + 8);
                u32 avail = vbase - base < e->size ? (e->size - (vbase - base)) / 32 : 0;
                if (src >= avail) continue;
                cnt = std::min({cnt, avail - src, 65536 - dst});
                need(dst + cnt);
                if (!cnt) continue;
                u32 mode = fl & 7;
                Src s; src_fvf(s, mode == 0 ? 0x112 : mode == 1 ? 0x1e2 : 0x1c4, MEM + vbase);
                std::vector<PV> keep;
                if (fl & 0x10) keep.assign(e->pv.begin() + dst, e->pv.begin() + dst + cnt);
                process(d, s, src, cnt, &e->pv[dst], mode == 0 && d->ls[1]);
                d->stats[4] += cnt;
                for (u32 k = 0; k < cnt; k++) {
                    PV& o = e->pv[dst + k];
                    e->scr[dst + k] = mode == 2;
                    if (fl & 0x10) { o.col = keep[k].col; o.spec = keep[k].spec; }
                    if (mode != 2) {
                        u32 cc = clip_code(o.c);
                        status = (status | cc) & ((cc << 12) | ~0xfff000u);
                        if ((fl & 8) && !(cc & 16)) {
                            float sc[4]; to_screen(d, o, sc);
                            s32* x = (s32*)&e->data[8];
                            x[0] = std::min<s32>(x[0], s32(sc[0])); x[1] = std::min<s32>(x[1], s32(sc[1]));
                            x[2] = std::max<s32>(x[2], s32(ceilf(sc[0]))); x[3] = std::max<s32>(x[3], s32(ceilf(sc[1])));
                        }
                    }
                }
            }
            break;
        case 10:
            for (u32 i = 0; i < n; i++, q += sz) {
                Surf *a = at(texhandles, r32(q)), *b = at(texhandles, r32(q + 4));
                if (a && b) tex_load(a, b);
            }
            break;
        case 12:
            for (u32 i = 0; i < n; i++, q += sz) {
                bool hit = (status & r32(q)) == r32(q + 4);
                if (r32(q + 8)) hit = !hit;
                if (hit) {
                    u32 off = r32(q + 12);
                    if (!off) return 0;
                    p = ins + off; break;
                }
            }
            break;
        case 13: break;
        case 14:
            for (u32 i = 0; i < n; i++, q += sz) {
                u32 fl = r32(q);
                if (fl & 1) status = r32(q + 4);
                if (fl & 2) memcpy(&e->data[8], gptr(q + 8), 16);
            }
            break;
        default: ONCE("d3d: unknown execute opcode %d", op); return 0;
        }
    }
    return 0;
}

}  // namespace d3d
