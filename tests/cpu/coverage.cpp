// Recursive-descent decode coverage over real PE binaries.
// Usage: coverage [-v] [-q] file_or_dir...   Directories are scanned for PE files.
// Optionally cross-checks instruction lengths with capstone (-DHAVE_CAPSTONE).
#include "harness.h"
#include "cpu/internal.h"
#include <cctype>
#include <filesystem>
#include <map>
#include <set>
#ifdef HAVE_CAPSTONE
#include <capstone/capstone.h>
#endif

static u32 U32(const std::vector<u8>& d, size_t o) { u32 v = 0; if (o + 4 <= d.size()) memcpy(&v, &d[o], 4); return v; }
static u16 U16(const std::vector<u8>& d, size_t o) { u16 v = 0; if (o + 2 <= d.size()) memcpy(&v, &d[o], 2); return v; }

static bool verbose = false, quiet = false;
static long g_count = 0, g_bad = 0, g_mism = 0, g_files = 0, g_simd = 0;
struct Agg { long n = 0; std::set<std::string> files; std::string ex; };
static std::map<std::string, Agg> g_agg, g_odd;
#ifdef HAVE_CAPSTONE
static csh h;
static cs_insn* ci;
static bool cs1(u32 pc) { const u8* p = MEM + pc; size_t sz = 16; u64 ad = pc; return cs_disasm_iter(h, &p, &sz, &ad, ci); }
static std::string dis(u32 pc) { return cs1(pc) ? std::string(ci->mnemonic) + " " + ci->op_str : "(invalid)"; }
#else
static std::string dis(u32) { return ""; }
#endif

static bool is_pe(const std::string& f) {
    FILE* fp = fopen(f.c_str(), "rb");
    if (!fp) return false;
    u8 b[64]; bool ok = false;
    if (fread(b, 1, 64, fp) == 64 && b[0] == 'M' && b[1] == 'Z') {
        u32 o; memcpy(&o, b + 60, 4);
        if (o < 0x100000 && !fseek(fp, o, SEEK_SET) && fread(b, 1, 4, fp) == 4) ok = !memcmp(b, "PE\0\0", 4);
    }
    fclose(fp);
    return ok;
}

// Encodings the length decoder accepts but the interpreter rejects.
static bool supported(const x86::Insn& in) {
    u32 o = in.op; int r = in.reg; u8 m = in.modrm;
    switch (o) {
    case 0x62: case 0x8D: case 0xC4: case 0xC5: case 0x1B2: case 0x1B4: case 0x1B5: return in.mem;
    case 0x8C: return r <= 5;
    case 0x8E: return r <= 5 && r != 1;
    case 0x8F: case 0xC6: case 0xC7: return r == 0;
    case 0xFE: return r < 2;
    case 0xFF: return r != 7 && (in.mem || (r != 3 && r != 5));
    case 0x1BA: return r >= 4;
    case 0x1C7: return r == 1 && in.mem;
    case 0x171: case 0x172: return !in.mem && (r == 2 || r == 4 || r == 6);
    case 0x173: return !in.mem && (r == 2 || r == 6);
    }
    if (o >= 0xD8 && o <= 0xDF) {
        if (in.mem) {
            static const u8 ok[8] = {0xFF, 0xFD, 0xFF, 0xAD, 0xFF, 0xDD, 0xFF, 0xFD};
            return (ok[o - 0xD8] >> r) & 1;
        }
        switch (o) {
        case 0xD9:
            if (r < 2 || r == 3 || m >= 0xF0) return true;
            return m == 0xD0 || m == 0xE0 || m == 0xE1 || m == 0xE4 || m == 0xE5 || (m >= 0xE8 && m <= 0xEE);
        case 0xDA: return r < 4 || m == 0xE9;
        case 0xDB: return r == 4 ? m <= 0xE4 : r < 7;
        case 0xDD: return r < 6;
        case 0xDE: return r != 3 || m == 0xD9;
        case 0xDF: return r < 4 || m == 0xE0 || r == 5 || r == 6;
        }
    }
    return true;
}

static void scan(const std::string& path) {
    FILE* f = fopen(path.c_str(), "rb");
    if (!f) { printf("coverage: %s missing, skipped\n", path.c_str()); return; }
    std::vector<u8> d; static u8 buf[65536]; size_t k;
    while ((k = fread(buf, 1, sizeof buf, f)) > 0) d.insert(d.end(), buf, buf + k);
    fclose(f);
    const std::string& name = path;
    u32 pe = U32(d, 0x3c);
    if (U32(d, pe) != 0x4550 || U16(d, pe + 4) != 0x14c) { if (!quiet) printf("coverage: %s not i386 PE, skipped\n", path.c_str()); return; }
    u32 ns = U16(d, pe + 6), opt = pe + 24, base = U32(d, opt + 28), ep = U32(d, opt + 16), isz = U32(d, opt + 56);
    u32 sec = opt + U16(d, pe + 20);
    if (base < 0x10000 || isz > 0x20000000 || (u64)base + isz > 0xF0000000ull) { printf("coverage: %s odd layout, skipped\n", path.c_str()); return; }
    memset(MEM + base, 0, isz + 0x1000);
    std::vector<std::pair<u32, u32>> code;
    for (u32 i = 0; i < ns; i++) {
        u32 s = sec + 40 * i, vs = U32(d, s + 8), va = U32(d, s + 12), rs = U32(d, s + 16), ro = U32(d, s + 20), ch = U32(d, s + 36);
        u32 len = (vs && vs < rs) ? vs : rs;
        if ((u64)ro + len > d.size()) len = ro < d.size() ? d.size() - ro : 0;
        if (va >= isz) continue;
        if (len > isz - va) len = isz - va;
        if (!len) continue;
        memcpy(MEM + base + va, &d[ro], len);
        if (ch & 0x20000020) code.push_back({base + va, base + va + len});
    }
    auto incode = [&](u32 a) { for (auto& c : code) if (a >= c.first && a < c.second) return true; return false; };
    auto inimg = [&](u32 a, u32 n) { return a >= base && (u64)a + n <= (u64)base + isz; };
    std::vector<u8> seen(isz + 1);
    std::vector<u32> work;
    if (ep) work.push_back(base + ep);
    u32 ed = U32(d, opt + 96);
    if (ed && inimg(base + ed, 40)) {
        u32 n = r32(base + ed + 20), fa = r32(base + ed + 28);
        if (n < 100000 && inimg(base + fa, 4 * n)) for (u32 i = 0; i < n; i++) work.push_back(base + r32(base + fa + 4 * i));
    }
    auto prolog = [&](u32 v) { u8 b0 = MEM[v]; return b0 == 0x55 || b0 == 0x56 || b0 == 0x8B || b0 == 0x83 || b0 == 0x53 || b0 == 0xA1 || b0 == 0x6A; };
    for (u32 a = base + 0x1000; inimg(a, 8); a += 4) {
        if (incode(a)) continue;
        u32 v = r32(a), w = r32(a + 4);
        if (incode(v) && incode(w) && prolog(v)) work.push_back(v);
    }
    // Delphi and Borland keep VMTs in the code section: accept pointers to `push ebp; mov ebp,esp`.
    for (auto& c : code) for (u32 a = (c.first + 3) & ~3u; a + 4 <= c.second; a += 4) {
        u32 v = r32(a);
        if (incode(v) && MEM[v] == 0x55 && (MEM[v + 1] == 0x8B || MEM[v + 1] == 0x89) && MEM[v + 2] == (MEM[v + 1] == 0x8B ? 0xEC : 0xE5)) work.push_back(v);
    }
    std::map<std::string, std::pair<int, u32>> bad;
    int count = 0, mism = 0, simd = 0;
    auto note = [&](std::map<std::string, Agg>& m, const std::string& key, u32 pc, u32 from) {
        auto& e = m[key]; e.n++; e.files.insert(name);
        char t[64]; snprintf(t, sizeof t, " @%08x (from %08x) ", pc, from);
        if (e.ex.empty()) e.ex = name + t + hex(MEM + pc, 10) + " " + dis(pc);
    };
    while (!work.empty()) {
        u32 pc = work.back(), from = pc; work.pop_back();
        while (incode(pc) && !seen[pc - base]) {
            seen[pc - base] = 1;
            x86::Insn in;
            if (!x86::decode(pc, in) || !supported(in)) {
                u32 q = pc; while (q < pc + 4 && (MEM[q] == 0x66 || MEM[q] == 0xF2 || MEM[q] == 0xF3)) q++;
                u8 o2 = MEM[q + 1];
                // SSE / 3DNow! paths are optional: CPUID does not advertise them.
                bool is_simd = MEM[q] == 0x0F && ((o2 >= 0x0E && o2 <= 0x17) || (o2 >= 0x28 && o2 <= 0x2F) ||
                    (o2 >= 0x50 && o2 <= 0x7F) || (o2 >= 0xC2 && o2 <= 0xC6) || o2 >= 0xD0 || o2 == 0xAE || o2 == 0x38 || o2 == 0x3A);
                int kl = (q - pc) + (MEM[q] == 0x0F ? 2 : 1) + (in.ok ? 1 : 0);
                std::string key = hex(MEM + pc, kl);
                if (is_simd) { simd++; note(g_odd, "simd", pc, from); break; }
                auto& e = bad[key];
                if (!e.first++) e.second = pc;
                note(g_agg, key, pc, from);
                if (verbose) printf("  BAD %s @%08x from %08x %s | %s\n", name.c_str(), pc, from, hex(MEM + pc, 12).c_str(), dis(pc).c_str());
                break;
            }
            count++;
#ifdef HAVE_CAPSTONE
            if (cs1(pc) && ci->size != in.len) {
                if (mism++ < 5) printf("  length mismatch %s at %08x: %s (%d vs %d %s)\n", name.c_str(), pc, hex(MEM + pc, 8).c_str(), in.len, ci->size, ci->mnemonic);
            }
#endif
            u32 o = in.op, nx = pc + in.len;
            // ins/outs without rep is almost always ASCII data in the code section.
            if (o >= 0x6C && o <= 0x6F && !in.rep) break;
            if (verbose) {
                char t[32]; t[0] = 0;
                if (o == 0xCD) snprintf(t, sizeof t, "int %02x", in.imm);
                else if (o >= 0xE4 && o <= 0xE7) snprintf(t, sizeof t, "io %02x %02x", o, in.imm);
                else if ((o >= 0xEC && o <= 0xEF) || o == 0xFA || o == 0xFB || o == 0xF1 || o == 0x63 || o == 0x62 || o == 0x9A || o == 0xEA || o == 0xCF || o == 0xCA || o == 0xCB || o == 0xCE || o == 0xD6 || o == 0x82 || (o >= 0x6C && o <= 0x6F) || o == 0xC4 || o == 0xC5 || (o >= 0x100 && o < 0x140 && o != 0x131) || o == 0x1B2 || o == 0x1B4 || o == 0x1B5 || (o == 0xFF && (in.reg == 3 || in.reg == 5)) || (o == 0xC8 && in.imm2))
                    snprintf(t, sizeof t, "op %03x", o);
                else if (in.a16) snprintf(t, sizeof t, "a16");
                else if (in.o16 && x86::is_branch(in)) snprintf(t, sizeof t, "o16 br %03x", o);
                else if (in.seg == 0x65) snprintf(t, sizeof t, "gs");
                else if (in.rep && !(o >= 0xA4 && o <= 0xAF) && o != 0x90) snprintf(t, sizeof t, "rep %03x", o);
                if (*t) note(g_odd, t, pc, from);
            }
            if (o == 0xE8 || o == 0xE9 || (o >= 0x180 && o <= 0x18F)) work.push_back(nx + in.imm);
            if ((o >= 0x70 && o <= 0x7F) || o == 0xEB || (o >= 0xE0 && o <= 0xE3)) work.push_back(nx + (s8)in.imm);
            if (o == 0xFF && in.reg == 4 && in.mem && in.index >= 0 && in.scale == 2) {
                u32 t = in.disp;
                if (inimg(t, 1024))
                    for (int i = 0; i < 256 && incode(r32(t + 4 * i)); i++) work.push_back(r32(t + 4 * i));
            }
            if (o == 0x68 && incode(in.imm) && MEM[in.imm] == 0xE9) work.push_back(in.imm);  // Delphi except handler
            if ((o == 0x68 || (o >= 0xB8 && o <= 0xBF) || o == 0xC7) && incode(in.imm)) {
                u8 b0 = MEM[in.imm];
                if (b0 == 0x55 || b0 == 0x53 || b0 == 0x56 || b0 == 0x83 || b0 == 0x8B || b0 == 0x51 || b0 == 0x6A) work.push_back(in.imm);
            }
            if (o == 0xE9 || o == 0xEB || o == 0xC3 || o == 0xC2 || o == 0xCA || o == 0xCB || o == 0xCC || o == 0xCF || o == 0xEA || (o == 0xFF && (in.reg == 4 || in.reg == 5))) break;
            pc = nx;
        }
    }
    if (!count && quiet) return;
    int nb = 0; for (auto& b : bad) nb += b.second.first;
    g_count += count; g_bad += nb; g_mism += mism; g_files++; g_simd += simd;
    if (!quiet) {
        printf("coverage %-16s %7d instructions decoded, %d undecodable, %d length mismatches\n", strrchr(path.c_str(), '/') ? strrchr(path.c_str(), '/') + 1 : path.c_str(), count, nb, mism);
        for (auto& b : bad) printf("    %s x%d e.g. %08x: %s %s\n", b.first.c_str(), b.second.first, b.second.second, hex(MEM + b.second.second, 8).c_str(), dis(b.second.second).c_str());
    }
}

int main(int argc, char** argv) {
    mem_init();
#ifdef HAVE_CAPSTONE
    cs_open(CS_ARCH_X86, CS_MODE_32, &h);
    ci = cs_malloc(h);
#endif
    namespace fs = std::filesystem;
    for (int ai = 1; ai < argc; ai++) {
        std::string a = argv[ai];
        if (a == "-v") { verbose = true; continue; }
        if (a == "-q") { quiet = true; continue; }
        std::error_code ec;
        if (fs::is_directory(a, ec)) {
            static const std::set<std::string> skip = {".wav", ".bmp", ".png", ".pcx", ".tga", ".smk", ".avi", ".bik", ".mp3", ".txt", ".htm", ".ini"};
            std::vector<std::string> files;
            for (auto& e : fs::recursive_directory_iterator(a, fs::directory_options::skip_permission_denied, ec)) {
                if (!e.is_regular_file(ec)) continue;
                std::string ext = e.path().extension().string();
                for (auto& ch : ext) ch = tolower((u8)ch);
                if (!skip.count(ext) && is_pe(e.path().string())) files.push_back(e.path().string());
            }
            std::sort(files.begin(), files.end());
            for (auto& f : files) scan(f);
        } else scan(a);
    }
    auto dump = [](const char* t, std::map<std::string, Agg>& m) {
        if (m.empty()) return;
        printf("%s:\n", t);
        for (auto& [k, e] : m) printf("  %-12s x%-6ld in %3zu files  e.g. %s\n", k.c_str(), e.n, e.files.size(), e.ex.c_str());
    };
    if (verbose) dump("undecodable", g_agg);
    if (verbose) dump("notable", g_odd);
    if (g_files > 1) printf("coverage total: %ld files, %ld instructions decoded, %ld undecodable, %ld optional SIMD paths, %ld length mismatches\n", g_files, g_count, g_bad, g_simd, g_mism);
    return g_mism ? 1 : 0;
}
