// Native QuickTime for Windows 2.x. Installs often lack parts of it (typically CMGR32.DLL);
// recover them from the QT32.EXE installer on the game's disc.
#include "media.h"

extern bool (*g_mod_fallback)(const std::string& name, std::vector<u8>& out, std::string& path);
using namespace med;

namespace {
// Microsoft SZDD (LZEXPAND) decompression.
bool unszdd(const u8* d, size_t n, std::vector<u8>& out) {
    if (n < 14) return false;
    u32 len = ld<u32>(d + 10);
    if (!len || len > (8 << 20)) return false;
    u8 w[4096]; memset(w, ' ', sizeof w);
    u32 p = 4096 - 16; size_t i = 14;
    out.clear(); out.reserve(len);
    auto put = [&](u8 c) { out.push_back(c); w[p] = c; p = (p + 1) & 4095; };
    while (out.size() < len && i < n) {
        u8 f = d[i++];
        for (int b = 0; b < 8 && out.size() < len && i < n; b++) {
            if (f >> b & 1) put(d[i++]);
            else {
                if (i + 1 >= n) return false;
                u32 s = d[i] | (d[i + 1] & 0xF0) << 4, k = (d[i + 1] & 15) + 3; i += 2;
                while (k-- && out.size() < len) put(w[s++ & 4095]);
            }
        }
    }
    return out.size() == len;
}
std::string export_name(const std::vector<u8>& d) {
    auto D = [&](size_t o) { return o + 4 <= d.size() ? ld<u32>(&d[o]) : 0u; };
    auto W = [&](size_t o) { return o + 2 <= d.size() ? ld<u16>(&d[o]) : u16(0); };
    if (W(0) != 0x5A4D) return "";
    u32 pe = D(0x3c);
    if (pe > d.size() || D(pe) != 0x4550) return "";
    u32 opt = pe + 24, ns = W(pe + 6), sec = opt + W(pe + 20);
    auto off = [&](u32 r) -> u32 {
        for (u32 i = 0; i < ns; i++) {
            u32 s = sec + 40 * i, va = D(s + 12), sz = std::max(D(s + 8), D(s + 16));
            if (r >= va && r - va < sz) return r - va + D(s + 20);
        }
        return 0;
    };
    u32 e = off(D(opt + 96));
    if (!e) return "";
    u32 o = off(D(size_t(e) + 12));
    std::string s;
    while (o && o < d.size() && d[o] && s.size() < 64) s += char(d[o++]);
    return lower(s);
}
std::string find_installer(const std::string& dir, int depth) {
    auto l = vfs_list(dir);
    for (auto& e : l) if (!e.dir && lower(e.name) == "qt32.exe") return dir + e.name;
    if (depth) for (auto& e : l) if (e.dir) { std::string r = find_installer(dir + e.name + "\\", depth - 1); if (!r.empty()) return r; }
    return "";
}
bool is_component(const std::string& n) {
    return n == "cmgr32.dll" || n == "qtim32.dll" || (n.size() > 4 && n.compare(n.size() - 4, 4, ".qtc") == 0);
}
// Unpacks every missing QuickTime component into the per-game overlay, so the installer is read once
// and the component manager finds the .QTC files when it lists the system directory.
void install_missing() {
    std::string inst = cd_present() ? find_installer("E:\\", 3) : "";
    if (inst.empty() && g_exe) inst = find_installer(g_exe->path.substr(0, g_exe->path.rfind('\\') + 1), 2);
    if (inst.empty()) inst = find_installer("C:\\", 2);
    std::vector<u8> f, out;
    if (inst.empty() || !vfs_load(inst, f)) return;
    static const u8 sig[8] = {'S', 'Z', 'D', 'D', 0x88, 0xF0, 0x27, 0x33};
    int n = 0;
    for (size_t i = 0; i + 14 < f.size(); i++) {
        if (f[i] != 'S' || memcmp(&f[i], sig, 8) || ld<u32>(&f[i + 10]) > (2 << 20)) continue;
        if (!unszdd(&f[i], f.size() - i, out)) continue;
        std::string name = export_name(out);
        if (!is_component(name)) continue;
        std::string dst = "C:\\WINDOWS\\SYSTEM\\" + name;
        VEntry e;
        if (vfs_stat(dst, e)) continue;
        if (VFile* o = vfs_open(dst, true, true, true)) { vfs_write(o, out.data(), u32(out.size())); vfs_close(o); n++; }
    }
    logf("quicktime: installed %d missing components from %s", n, inst.c_str());
}
bool fallback(const std::string& name, std::vector<u8>& out, std::string& path) {
    if (!is_component(name)) return false;
    static bool tried;
    if (tried) return false;
    tried = true;
    install_missing();
    path = "C:\\WINDOWS\\SYSTEM\\" + name;
    return vfs_load(path, out);
}
struct Reg { Reg() { g_mod_fallback = fallback; } } reg;
}  // namespace
