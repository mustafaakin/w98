// Win16 installable drivers (DrvOpen and friends).
#include "mm16.h"

using namespace x16;
using namespace mm16;

namespace {
struct Drv { u32 proc = 0, id = 0; u16 mod = 0; };
std::map<u16, Drv> drvs;
u16 next_h = 0x6f01;

u32 dcall(u32 proc, u32 id, u16 h, u32 msg, u32 a, u32 b) { return cb16(proc, "lwwll", id, h, msg, a, b); }
int refs(u32 proc) { int n = 0; for (auto& [h, d] : drvs) n += d.proc == proc; return n; }

u16 open_inst(u32 proc, u16 mod, const std::string& args, u32 param) {
    u16 h = next_h; next_h = next_h >= 0x6ffd ? 0x6f01 : next_h + 4;
    bool first = !refs(proc);
    if (first) {
        if (!dcall(proc, 0, h, 1, 0, 0)) return 0;
        dcall(proc, 0, h, 2, 0, 0);
    }
    drvs[h] = {proc, 0, mod};
    u32 id = dcall(proc, 0, h, 3, args.empty() ? 0 : tmp16_str(args).seg, param);
    if (!id) {
        drvs.erase(h);
        if (first) { dcall(proc, 0, h, 5, 0, 0); dcall(proc, 0, h, 6, 0, 0); }
        return 0;
    }
    drvs[h].id = id;
    return h;
}
u16 try_open(std::string spec, u32 param) {
    std::string args;
    if (auto sp = spec.find(' '); sp != std::string::npos) {
        args = spec.substr(sp); spec.resize(sp);
        args.erase(0, args.find_first_not_of(' '));
    }
    if (spec.empty()) return 0;
    u16 mod = w16_load(spec);
    if (mod < 32) return 0;
    u32 proc = w16_proc(mod, "DRIVERPROC");
    u16 h = proc ? open_inst(proc, mod, args, param) : 0;
    if (!h) w16_free(mod);
    return h;
}
}  // namespace

namespace mm16 {
u16 drv_open16(const std::string& name, const std::string& section, u32 param) {
    if (name.empty()) return 0;
    if (section.empty()) if (u16 h = try_open(name, param)) return h;
    Str s(section.empty() ? "drivers" : section), k(name), e(""), f("system.ini");
    Buf o(256);
    if (!call("kernel32.dll", "GetPrivateProfileStringA", s.p, k.p, e.p, o.p, 256, f.p)) return 0;
    return try_open(gstr(o), param);
}
u16 drv_open_fn16(u32 proc, u32 param) { return lin16(proc) ? open_inst(proc, 0, "", param) : 0; }
bool drv_is16(u16 h) { return drvs.count(h) != 0; }
u32 drv_send16(u16 h, u32 msg, u32 a, u32 b) {
    auto it = drvs.find(h);
    if (it == drvs.end()) return 0;
    Drv d = it->second;
    return dcall(d.proc, d.id, h, msg, a, b);
}
u32 drv_close16(u16 h, u32 a, u32 b) {
    auto it = drvs.find(h);
    if (it == drvs.end()) return 0;
    Drv d = it->second;
    u32 r = dcall(d.proc, d.id, h, 4, a, b);
    drvs.erase(h);
    if (!refs(d.proc)) { dcall(d.proc, 0, h, 5, 0, 0); dcall(d.proc, 0, h, 6, 0, 0); }
    if (d.mod) w16_free(d.mod);
    return r ? r : 1;
}
u16 drv_module16(u16 h) { auto it = drvs.find(h); return it == drvs.end() ? 0 : it->second.mod; }
u32 def_driver(u32 id, u32 h, u32 msg, u32 a, u32 b) { return M("DefDriverProc", id, h, msg, a, b); }
}  // namespace mm16

MM16(1100, DrvOpen, "ppl") { return drv_open16(gstr(a[0]), gstr(a[1]), a[2]); }
MM16(1101, DrvClose, "wll") { return drv_close16(a[0], a[1], a[2]); }
MM16(1102, DrvSendMessage, "wwll") { return drv_send16(a[0], a[1], a[2], a[3]); }
MM16(1103, DrvGetModuleHandle, "w") { return drv_module16(a[0]); }
MM16(1104, DrvDefDriverProc, "lwwll") { return def_driver(a[0], a[1], a[2], a[3], a[4]); }
MM16(6, DriverProc, "lwwll") { return def_driver(a[0], a[1], a[2], a[3], a[4]); }
