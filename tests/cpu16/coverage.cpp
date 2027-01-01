// Recursive-descent coverage over real NE code. Every reached instruction is executed once by
// the interpreter in a sandbox. Usage: coverage [-v] files...
#include "harness.h"
#include <set>
#ifdef HAVE_CAPSTONE
#include <capstone/capstone.h>
static csh h; static cs_insn* ci;
#endif
int cpu16_probe(Cpu16* c, int* partial);
static int partial;

constexpr u32 CB = 0x100000, DB = 0x200000;
static u16 cs, ds;
static Cpu fpu;
static bool verbose;
static long total = 0, nbad = 0, nmism = 0, n32 = 0, nfpu = 0;
static std::map<int, int> ints;

static std::vector<u8> d;
static u32 W(size_t o) { return o + 2 <= d.size() ? d[o] | d[o + 1] << 8 : 0; }
static u32 L(size_t o) { return W(o) | W(o + 2) << 16; }

static bool is_pre(u8 b) { return b == 0x26 || b == 0x2E || b == 0x36 || b == 0x3E || (b >= 0x64 && b <= 0x67) || b == 0xF0 || b == 0xF2 || b == 0xF3; }

static int probe(u32 ip, Cpu16& c) {
    c = Cpu16{}; c.fpu = &fpu;
    for (int i = 0; i < 6; i++) c.s[i] = ds;
    c.s[S_CS] = cs; c.eip = ip;
    for (int i = 0; i < 8; i++) c.r[i] = 0x100;
    c.r[ESP] = 0x8000; c.r[ECX] = 3; c.r[EDX] = 0;
    return cpu16_probe(&c, &partial);
}

static void scan(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) { printf("coverage: %s missing, skipped\n", path); return; }
    d.clear(); u8 buf[65536]; size_t k;
    while ((k = fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + k);
    fclose(f);
    u32 ne = L(0x3c);
    if (W(ne) != 0x454E) return;
    u32 nseg = W(ne + 0x1c), segt = ne + W(ne + 0x22), shift = W(ne + 0x32), ent = ne + W(ne + 4);
    std::vector<std::set<u32>> seeds(nseg + 2);
    std::vector<std::pair<u32, u32>> etab(1);
    if (W(ne + 0x16) && W(ne + 0x16) <= nseg) seeds[W(ne + 0x16)].insert(W(ne + 0x14));
    for (u32 p = ent; p < d.size() && d[p];) {
        u32 n = d[p], t = d[p + 1]; p += 2;
        for (u32 i = 0; i < n; i++) {
            if (!t) { etab.push_back({0, 0}); continue; }
            u32 s = t == 0xFF ? d[p + 3] : t, o = t == 0xFF ? W(p + 4) : W(p + 1);
            p += t == 0xFF ? 6 : 3;
            etab.push_back({s, o});
            if (s && s <= nseg) seeds[s].insert(o);
        }
    }
    struct Seg { u32 off, len, fl; std::vector<u8> img; };
    std::vector<Seg> segs(nseg + 1);
    for (u32 i = 1; i <= nseg; i++) {
        u32 e = segt + 8 * (i - 1); Seg& s = segs[i];
        s.off = W(e) << shift; s.len = W(e + 2) ? W(e + 2) : 0x10000; s.fl = W(e + 4);
        s.img.assign(0x10020, 0);
        if (!s.off || s.off + s.len > d.size()) { s.len = 0; continue; }
        memcpy(s.img.data(), &d[s.off], s.len);
        if (!(s.fl & 0x100)) continue;
        u32 r = s.off + s.len, n = W(r);
        for (u32 j = 0; j < n; j++) {
            u32 q = r + 2 + 8 * j; if (q + 8 > d.size()) break;
            u32 st = d[q] & 15, ft = d[q + 1], so = W(q + 2), a = W(q + 4), b = W(q + 6);
            if ((ft & 3) == 3) continue;
            std::pair<u32, u32> tgt{0, 0};
            if ((ft & 3) == 0) {
                if ((a & 0xFF) == 0xFF) { if (b < etab.size()) tgt = etab[b]; } else tgt = {a & 0xFF, b};
                if (tgt.first && tgt.first <= nseg && (st == 3 || st == 5)) seeds[tgt.first].insert(tgt.second);
            }
            for (int g = 0; g < 20000 && so < 0xFFFC; g++) {
                u32 nx = s.img[so] | s.img[so + 1] << 8;
                if (st == 3) { s.img[so] = 0; s.img[so + 1] = 0; s.img[so + 2] = trap16_sel; s.img[so + 3] = trap16_sel >> 8; }
                else if (st == 2) { s.img[so] = ds; s.img[so + 1] = ds >> 8; }
                if ((ft & 4) || nx == 0xFFFF) break;
                so = nx;
            }
        }
    }
    long cnt = 0, bad = 0, mism = 0;
    for (u32 i = 1; i <= nseg; i++) {
        Seg& s = segs[i];
        if ((s.fl & 1) || !s.len || (s.fl & 8)) continue;
        bool big = s.fl & 0x2000;
        seg_get(cs)->big = big;
#ifdef HAVE_CAPSTONE
        cs_option(h, CS_OPT_MODE, big ? CS_MODE_32 : CS_MODE_16);
#endif
        std::vector<u8> seen(0x10000);
        std::vector<u32> work(seeds[i].begin(), seeds[i].end());
        // Common prologues.
        for (u32 o = 0; o + 4 < s.len; o++) {
            u8* p = &s.img[o];
            if ((p[0] == 0x1E && p[1] == 0x58 && p[2] == 0x90 && p[3] == 0x45) || (p[0] == 0x8C && p[1] == 0xD8 && p[2] == 0x90 && p[3] == 0x45) ||
                (p[0] == 0x45 && p[1] == 0x55 && p[2] == 0x8B && p[3] == 0xEC) || (p[0] == 0x55 && p[1] == 0x8B && p[2] == 0xEC && o && (p[-1] == 0xC3 || p[-1] == 0xCB || p[-1] == 0x90 || p[-1] == 0)))
                work.push_back(o);
        }
        memcpy(MEM + CB, s.img.data(), s.img.size());
        auto w16i = [&](u32 o) { return (u32)(s.img[o & 0xFFFF] | s.img[(o + 1) & 0xFFFF] << 8); };
        while (!work.empty()) {
            u32 pc = work.back(), from = pc; work.pop_back();
            while (pc < s.len && !seen[pc]) {
                seen[pc] = 1;
                u32 q = pc; bool o32 = big;
                while (q < pc + 6 && is_pre(s.img[q])) { if (s.img[q] == 0x66) o32 = !big; q++; }
                u8 op = s.img[q], m = s.img[q + 1];
                Cpu16 c; int len = probe(pc, c);
                if (len == -1 || len == -6) {  // divide or bound fault: retry with other operands
                    c = Cpu16{}; c.fpu = &fpu; for (int z = 0; z < 6; z++) c.s[z] = ds; c.s[S_CS] = cs; c.eip = pc;
                    for (int z = 0; z < 8; z++) c.r[z] = 0x7FFF; c.r[EAX] = c.r[EDX] = 0; c.r[ESP] = 0x8000;
                    memset(MEM + DB, 0x7F, 0x10000);
                    len = cpu16_probe(&c, &partial);
                    memset(MEM + DB, 0, 0x10000);
                    if (len == -1 || len == -6) len = 0;
                }
                if (len == -14 || len == -13) len = 0;  // segment fault from sandbox state
                char hx[64] = ""; for (int z = 0; z < 8; z++) snprintf(hx + 2 * z, 3, "%02x", s.img[pc + z]);
#ifdef HAVE_CAPSTONE
                const u8* cp = &s.img[pc]; size_t csz = 16; u64 ad = pc;
                bool cok = cs_disasm_iter(h, &cp, &csz, &ad, ci);
                if (len == 0 && cok) len = ci->size;
                else if (len > 0 && cok && ci->size != len) { if (mism++ < 5) printf("  length mismatch %s %u:%04x %s (%d vs %d %s)\n", path, i, pc, hx, len, ci->size, ci->mnemonic); }
#endif
                if (len == 0) len = partial;
                if (len <= 0) {
                    bad++;
                    if (verbose || bad < 4) printf("  undecodable %s %u:%04x (from %04x) %s vec %d\n", path, i, pc, from, hx, -1 - len);
                    break;
                }
                cnt++;
                if (o32 != big) n32++;
                if (op >= 0xD8 && op <= 0xDF) nfpu++;
                if (op == 0xCD) ints[m]++;
                memcpy(MEM + CB + pc, &s.img[pc], 16);
                u32 nx = pc + len;
                u32 rel = o32 ? (w16i(nx - 4) | w16i(nx - 2) << 16) : w16i(nx - 2);
                u32 mask = big ? ~0u : 0xFFFF;
                if ((op >= 0x70 && op <= 0x7F) || op == 0xEB || (op >= 0xE0 && op <= 0xE3)) work.push_back((nx + (s8)m) & mask);
                if (op == 0xE8 || op == 0xE9 || (op == 0x0F && (m & 0xF0) == 0x80)) work.push_back((nx + rel) & mask);
                if (op == 0xFF && !big && q > pc && s.img[q - 1] == 0x2E && m == 0xA7) {  // jmp cs:[bx+table]
                    u32 t = w16i(q + 2);
                    for (int z = 0; z < 128 && t + 2 * z < s.len; z++) {
                        u32 v = w16i(t + 2 * z);
                        if (v >= s.len || (v > pc ? v - pc : pc - v) > 0x2000 || seen[t + 2 * z]) break;
                        work.push_back(v);
                    }
                }
                if (op == 0xE9 || op == 0xEB || op == 0xEA || op == 0xC3 || op == 0xC2 || op == 0xCA || op == 0xCB || op == 0xCF || op == 0xCC ||
                    (op == 0xFF && ((m >> 3) & 7) >= 4 && ((m >> 3) & 7) <= 5)) break;
                pc = nx;
            }
        }
    }
    seg_get(cs)->big = false;
    const char* nm = strrchr(path, '/') ? strrchr(path, '/') + 1 : path;
    printf("coverage %-14s %7ld instructions, %ld undecodable, %ld length mismatches\n", nm, cnt, bad, mism);
    total += cnt; nbad += bad; nmism += mism;
}

int main(int argc, char** argv) {
    mem_init();
    cs = seg_alloc(CB, 0x10000, true); ds = seg_alloc(DB, 0x10000);
    cpu_init(&fpu);
    cpu16_int = [](Cpu16*, u8) { return true; };
#ifdef HAVE_CAPSTONE
    cs_open(CS_ARCH_X86, CS_MODE_16, &h); ci = cs_malloc(h);
#endif
    for (int i = 1; i < argc; i++) { if (!strcmp(argv[i], "-v")) verbose = true; else scan(argv[i]); }
    printf("coverage total: %ld instructions (%ld with 0x66, %ld x87), %ld undecodable, %ld length mismatches\n", total, n32, nfpu, nbad, nmism);
    if (!ints.empty()) { printf("  interrupts:"); for (auto& [n, k] : ints) printf(" %02x(%d)", n, k); printf("\n"); }
    return nmism != 0;
}
