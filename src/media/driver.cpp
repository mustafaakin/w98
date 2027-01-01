// winmm installable drivers (OpenDriver & co.), used to host native codec DLLs.
#include "media.h"
#include <sstream>

using namespace med;

namespace {
struct Mod { Module* m = nullptr; u32 proc = 0; int refs = 0; };
struct Inst { u32 h, id, proc, mod; std::string key; };
std::map<std::string, Mod> mods;
std::map<u32, Inst> insts;
u32 next_h = 0x7000;

std::string trim(std::string s) {
    while (!s.empty() && isspace((u8)s.back())) s.pop_back();
    size_t i = 0; while (i < s.size() && isspace((u8)s[i])) i++;
    return s.substr(i);
}
bool is_pe(const std::string& path) {
    VFile* f = vfs_open(path);
    if (!f) return false;
    u8 h[64] = {}; u32 sig = 0;
    if (vfs_read(f, h, 64) == 64 && h[0] == 'M' && h[1] == 'Z') { vfs_seek(f, ld<u32>(h + 60), 0); vfs_read(f, &sig, 4); }
    vfs_close(f);
    return sig == 0x4550;
}
std::string find_dll(const std::string& n) {
    if (n.find_first_of("\\/:") != std::string::npos) return is_pe(n) ? n : "";
    for (std::string d : {std::string("C:\\WINDOWS\\SYSTEM\\"), std::string("")}) if (is_pe(d + n)) return d + n;
    return "";
}
}  // namespace

namespace med {
std::string drv_lookup(const std::string& alias, const std::string& section) {
    std::string key = lower(alias), sec = lower(section.empty() ? "drivers32" : section), res;
    std::vector<u8> f;
    if (vfs_load("C:\\WINDOWS\\SYSTEM.INI", f)) {
        std::istringstream in(std::string(f.begin(), f.end()));
        std::string line, cur_;
        while (std::getline(in, line)) {
            line = trim(line);
            if (line.empty() || line[0] == ';') continue;
            if (line[0] == '[') { cur_ = lower(line.substr(1, line.find(']') - 1)); continue; }
            auto eq = line.find('=');
            if (cur_ == sec && eq != std::string::npos && lower(trim(line.substr(0, eq))) == key) { res = trim(line.substr(eq + 1)); break; }
        }
    }
    if (res.empty()) res = reg_get_str("HKLM\\Software\\Microsoft\\Windows NT\\CurrentVersion\\" + sec, alias);
    if (!res.empty() && !find_dll(res).empty()) return res;
    // The shipped system.ini names some files that are absent or have other names.
    static const std::map<std::string, std::string> known = {
        {"vidc.cvid", "iccvid.dll"}, {"vidc.iv31", "ir32_32.dll"}, {"vidc.iv32", "ir32_32.dll"},
        {"vidc.iv41", "ir41_32.dll"}, {"vidc.iv50", "ir50_32.dll"},
        {"msacm.imaadpcm", "imaadp32.acm"}, {"msacm.msadpcm", "msadp32.acm"}};
    if (sec == "drivers32") if (auto it = known.find(key); it != known.end() && !find_dll(it->second).empty()) return it->second;
    return "";
}

u32 drv_open(const std::string& name, const std::string& section, u32 param, u32 proc) {
    Inst in{next_h += 4, 0, proc, 0, ""};
    u32 desc = 0;
    if (!proc) {
        std::string file = drv_lookup(name, section);
        std::string alias = file.empty() ? "" : name;
        if (file.empty()) file = name;
        std::string path = find_dll(file);
        if (path.empty()) { TRACE("OpenDriver: %s not available", name.c_str()); return 0; }
        in.key = lower(path);
        Mod& m = mods[in.key];
        if (!m.m) {
            Module* mod = mod_load(path);
            u32 p = mod ? mod_proc(mod, "DriverProc") : 0;
            if (!p) { mods.erase(in.key); return 0; }
            m.m = mod; m.proc = p;
        }
        in.proc = m.proc; in.mod = m.m->base;
        if (!m.refs++) {
            if (!guest_call(in.proc, {0, in.h, 1, 0, 0})) { mods[in.key].refs = 0; return 0; }
            guest_call(in.proc, {0, in.h, 2, 0, 0});
        }
        if (!alias.empty()) {
            desc = galloc(20);
            w32(desc, 20); w32(desc + 8, gwstr(section.empty() ? "drivers32" : section)); w32(desc + 12, gwstr(alias));
        }
    } else {
        in.key = "fn" + std::to_string(proc);
        Mod& m = mods[in.key];
        m.proc = proc;
        if (!m.refs++) { guest_call(proc, {0, in.h, 1, 0, 0}); guest_call(proc, {0, in.h, 2, 0, 0}); }
    }
    insts[in.h] = in;
    u32 id = guest_call(in.proc, {0, in.h, 3, desc, param});
    if (desc) { gfree(r32(desc + 8)); gfree(r32(desc + 12)); gfree(desc); }
    if (!id) {
        insts.erase(in.h);
        if (!--mods[in.key].refs) { guest_call(in.proc, {0, in.h, 5, 0, 0}); guest_call(in.proc, {0, in.h, 6, 0, 0}); }
        return 0;
    }
    insts[in.h].id = id;
    return in.h;
}
u32 drv_send(u32 h, u32 msg, u32 a, u32 b) {
    auto it = insts.find(h);
    if (it == insts.end() || msg == 1 || msg == 3 || msg == 4 || msg == 6) return 0;
    return guest_call(it->second.proc, {it->second.id, h, msg, a, b});
}
u32 drv_close(u32 h, u32 a, u32 b) {
    auto it = insts.find(h);
    if (it == insts.end()) return 0;
    Inst in = it->second;
    u32 r = guest_call(in.proc, {in.id, h, 4, a, b});
    insts.erase(h);
    if (!--mods[in.key].refs) { guest_call(in.proc, {0, h, 5, 0, 0}); guest_call(in.proc, {0, h, 6, 0, 0}); }
    return r ? r : 1;
}
}  // namespace med

static u32 mod_of(u32 h) { auto it = insts.find(h); return it == insts.end() ? 0 : it->second.mod; }
#define W(n, c) API("winmm.dll", n, c)
W(OpenDriver, 3) { return gok(a[0]) ? drv_open(wstr(a[0]), wstr(a[1]), a[2]) : 0; }
W(OpenDriverA, 3) { return gok(a[0]) ? drv_open(gstr(a[0]), gok(a[1]) ? gstr(a[1]) : "", a[2]) : 0; }
W(DrvOpen, 3) { return api_OpenDriver(a); }
W(DrvOpenA, 3) { return api_OpenDriverA(a); }
W(CloseDriver, 3) { return drv_close(a[0], a[1], a[2]); }
W(DrvClose, 3) { return drv_close(a[0], a[1], a[2]); }
W(SendDriverMessage, 4) { return drv_send(a[0], a[1], a[2], a[3]); }
W(DrvSendMessage, 4) { return drv_send(a[0], a[1], a[2], a[3]); }
W(GetDriverModuleHandle, 1) { return mod_of(a[0]); }
W(DrvGetModuleHandle, 1) { return mod_of(a[0]); }
W(GetDriverFlags, 1) { return 0; }
W(DrvDefDriverProc, 5) { return call_api("winmm.dll", "DefDriverProc", {a[0], a[1], a[2], a[3], a[4]}); }
