// ole32: bind context, running object table and simple monikers (needed by DirectShow).
#include "k32.h"
#define O(n, c) KAPI("ole32.dll", n, c)

static const u32 MK_UNAVAIL = 0x800401e3, MK_SYNTAX = 0x800401e4;
struct Mon { u32 kind; std::string name, delim; u32 left = 0, right = 0; };
static std::vector<Mon> mons;
static Mon& MN(const Args& a) { return mons[com_id(a[0])]; }
static u32 new_mon(Mon m);
static u32 vt_mon;

static u32 empty_enum() {
    static u32 vt = k_vtable("IEnum", {IUNK, M(Next, 3, { if (a[3]) w32(a[3], 0); return 1; }), MRET(Skip, 1, 1), MOK(Reset, 0),
        M(Clone, 1, { w32(a[1], a[0]); return 0; })});
    return k_obj(vt, 0);
}
static std::map<u32, std::pair<std::string, u32>> rot;
static u32 rot_next = 1;
static std::string mon_name(u32 m) {
    if (r32(m) == vt_mon) return mons[com_id(m)].name;
    GBuf s(4); if (k_com(m, 20, {0, 0, s}) || !r32(s)) return "";
    std::string r = wtoa(r32(s)); gfree(r32(s)); return r;
}
static u32 rot_obj() {
    static u32 o;
    if (!o) o = k_obj(k_vtable("IRunningObjectTable", {IUNK,
        M(Register, 4, { k_com(a[2], 1, {}); rot[rot_next] = {mon_name(a[3]), a[2]}; w32(a[4], rot_next++); return 0; }),
        M(Revoke, 1, { auto it = rot.find(a[1]); if (it == rot.end()) return E_INVALIDARG_; u32 u = it->second.second; rot.erase(it); k_com(u, 2, {}); return 0; }),
        M(IsRunning, 1, { std::string n = mon_name(a[1]); for (auto& [k, v] : rot) if (v.first == n) return 0; return 1; }),
        M(GetObject, 2, { std::string n = mon_name(a[1]); for (auto& [k, v] : rot) if (v.first == n) { k_com(v.second, 1, {}); w32(a[2], v.second); return 0; } w32(a[2], 0); return MK_UNAVAIL; }),
        MOK(NoteChangeTime, 2), MRET(GetTimeOfLastChange, 2, MK_UNAVAIL),
        M(EnumRunning, 1, { w32(a[1], empty_enum()); return 0; })}), 0);
    return o;
}
O(GetRunningObjectTable, 2) { w32(a[1], rot_obj()); return 0; }

static u32 new_mon(Mon m) {
    if (!vt_mon) vt_mon = k_vtable("IMoniker", {IUNK,
        M(GetClassID, 1, { memcpy(gptr(a[1]), gptr(k_guid(MN(a).kind == 2 ? "00000303-0000-0000-c000-000000000046" : "00000304-0000-0000-c000-000000000046")), 16); return 0; }),
        MRET(IsDirty, 0, 1), MRET(Load, 1, E_NOTIMPL_), MRET(Save, 2, E_NOTIMPL_),
        M(GetSizeMax, 1, { wr<u64>(a[1], 64 + 2 * MN(a).name.size()); return 0; }),
        M(BindToObject, 4, { for (auto& [k, v] : rot) if (v.first == MN(a).name) return k_com(v.second, 0, {a[3], a[4]}); w32(a[4], 0); return MK_UNAVAIL; }),
        MRET(BindToStorage, 4, E_NOTIMPL_),
        M(Reduce, 4, { if (a[3]) w32(a[3], 0); w32(a[4], a[0]); k_addref(a); return 0x401e2; }),
        M(ComposeWith, 3, { if (r32(a[1]) != vt_mon) return MK_SYNTAX; Mon c{1, MN(a).name + mons[com_id(a[1])].name, "", a[0], a[1]}; w32(a[3], new_mon(c)); return 0; }),
        M(Enum, 2, { w32(a[2], 0); return 0; }),
        M(IsEqual, 1, { return r32(a[1]) == vt_mon && !strcasecmp(mons[com_id(a[1])].name.c_str(), MN(a).name.c_str()) ? 0 : 1; }),
        M(Hash, 1, { w32(a[1], std::hash<std::string>()(lower(MN(a).name))); return 0; }),
        M(IsRunning, 3, { for (auto& [k, v] : rot) if (v.first == MN(a).name) return 0; return 1; }),
        MRET(GetTimeOfLastChange, 3, MK_UNAVAIL), MRET(Inverse, 1, E_NOTIMPL_), MRET(CommonPrefixWith, 2, E_NOTIMPL_), MRET(RelativePathTo, 2, E_NOTIMPL_),
        M(GetDisplayName, 3, { w32(a[3], adupw(MN(a).name)); return 0; }),
        MRET(ParseDisplayName, 5, MK_SYNTAX),
        M(IsSystemMoniker, 1, { w32(a[1], MN(a).kind); return 0; })});
    mons.push_back(m); return k_obj(vt_mon, mons.size() - 1);
}
O(CreateFileMoniker, 2) { w32(a[1], new_mon({2, wtoa(a[0]), ""})); return 0; }
O(CreateItemMoniker, 3) { w32(a[2], new_mon({4, wtoa(a[0]) + wtoa(a[1]), wtoa(a[0])})); return 0; }
O(CreateGenericComposite, 3) {
    if (!a[0]) { w32(a[2], a[1]); if (a[1]) k_com(a[1], 1, {}); return 0; }
    if (!a[1]) { w32(a[2], a[0]); k_com(a[0], 1, {}); return 0; }
    k_com(a[0], 1, {}); k_com(a[1], 1, {});
    w32(a[2], new_mon({1, mon_name(a[0]) + mon_name(a[1]), "", a[0], a[1]})); return 0;
}
O(MkParseDisplayName, 4) {
    std::string n = wtoa(a[1]); VEntry e;
    if (!vfs_stat(n, e)) { w32(a[2], 0); w32(a[3], 0); return MK_SYNTAX; }
    w32(a[2], n.size()); w32(a[3], new_mon({2, n, ""})); return 0;
}

struct BCtx { std::map<std::string, u32> params; std::vector<u32> bound; u8 opts[16] = {16, 0, 0, 0, 0, 0, 0, 0, 2}; };
static std::vector<BCtx*> ctxs;
static BCtx& BC(const Args& a) { return *ctxs[com_id(a[0])]; }
O(CreateBindCtx, 2) {
    static u32 vt = k_vtable("IBindCtx", {IUNK,
        M(RegisterObjectBound, 1, { k_com(a[1], 1, {}); BC(a).bound.push_back(a[1]); return 0; }),
        M(RevokeObjectBound, 1, { auto& b = BC(a).bound; auto it = std::find(b.begin(), b.end(), a[1]); if (it == b.end()) return 0x800401e8; b.erase(it); k_com(a[1], 2, {}); return 0; }),
        M(ReleaseBoundObjects, 0, { auto b = std::move(BC(a).bound); BC(a).bound.clear(); for (u32 o : b) k_com(o, 2, {}); return 0; }),
        M(SetBindOptions, 1, { memcpy(BC(a).opts + 4, gptr(a[1] + 4), 12); return 0; }),
        M(GetBindOptions, 1, { memcpy(gptr(a[1] + 4), BC(a).opts + 4, 12); return 0; }),
        M(GetRunningObjectTable, 1, { w32(a[1], rot_obj()); return 0; }),
        M(RegisterObjectParam, 2, { if (a[2]) k_com(a[2], 1, {}); BC(a).params[wtoa(a[1])] = a[2]; return 0; }),
        M(GetObjectParam, 2, { auto& p = BC(a).params; auto it = p.find(wtoa(a[1])); if (it == p.end() || !it->second) { w32(a[2], 0); return E_FAIL_; } k_com(it->second, 1, {}); w32(a[2], it->second); return 0; }),
        M(EnumObjectParam, 1, { w32(a[1], 0); return E_NOTIMPL_; }),
        M(RevokeObjectParam, 1, { auto& p = BC(a).params; auto it = p.find(wtoa(a[1])); if (it == p.end()) return E_FAIL_; u32 o = it->second; p.erase(it); if (o) k_com(o, 2, {}); return 0; })});
    ctxs.push_back(new BCtx); w32(a[1], k_obj(vt, ctxs.size() - 1)); return 0;
}
