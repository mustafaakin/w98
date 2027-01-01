// dplayx.dll: DirectPlay 1-4 and DirectPlay Lobby 1-3 as a local, single-player implementation.
#include "k32.h"
#include <array>
#define DP(n, c) KAPI("dplayx.dll", n, c)

constexpr u32 dperr(u32 c) { return 0x88770000 | c; }
enum : u32 {
    E_SMALL = dperr(30), E_NOCAPS = dperr(160), E_BADPLAYER = dperr(150), E_BADGROUP = dperr(155), E_NOCONN = dperr(170),
    E_NOMSG = dperr(190), E_NOSESS = dperr(220), E_UNAVAIL = dperr(250), E_NOTLOBBIED = dperr(1070), E_UNKNOWNAPP = dperr(1050),
};
static const char* G_TCP = "36e95ee0-8577-11cf-960c-0080c7534e82";
static const char* G_IPX = "685bc400-9d2c-11cf-a9cd-00aa006886e3";
static const char* G_TOTAL = "1318f560-912c-11d0-9daa-00a0c90a43cb";
static const char* G_SP = "07d916c0-e0af-11cf-9c4e-00a0c905425e";
static const char* G_INET = "c4a54da0-e0af-11cf-9c4e-00a0c905425e";
static const char* G_INETW = "e63232a0-9dbf-11d0-9cc1-00a0c905425e";
struct SP { const char* guid; const char* name; };
static const SP sps[] = {{G_TCP, "Internet TCP/IP Connection For DirectPlay"}, {G_IPX, "IPX Connection For DirectPlay"}};

static std::string blob(u32 p, u32 n) { return p && n ? std::string((char*)gptr(p), n) : ""; }
static std::string gs(u32 p, bool w) { return w ? wtoa(p) : std::string(gstr(p)); }
static std::string enc(const std::string& s, bool w) {
    if (!w) return s + '\0';
    wstr x = widen(s); x += u'\0'; return std::string((char*)x.data(), x.size() * 2);
}
static u32 genc(const std::string& s, bool w) { return w ? adupw(s) : gstrdup(s); }
static u32 out_blob(const std::string& b, u32 buf, u32 psz) {
    if (!psz) return E_INVALIDARG_;
    u32 cap = r32(psz); w32(psz, b.size());
    if (b.empty()) return 0;
    if (!buf || cap < b.size()) return E_SMALL;
    memcpy(gptr(buf), b.data(), b.size()); return 0;
}
static void put32(std::string& b, u32 o, u32 v) { memcpy(&b[o], &v, 4); }
// Build a struct followed by strings whose pointers are patched in.
static u32 out_struct(std::string b, std::vector<std::pair<u32, std::string>> strs, bool w, u32 buf, u32 psz) {
    for (auto& [o, s] : strs) { put32(b, o, buf + b.size()); b += enc(s, w); }
    return out_blob(b, buf, psz);
}

// ---- addresses ----
static std::string chunk(u32 g, const std::string& d) { u32 n = d.size(); return blob(g, 16) + std::string((char*)&n, 4) + d; }
static std::string address(std::vector<std::pair<u32, std::string>> el) {
    std::string body; for (auto& [g, d] : el) body += chunk(g, d);
    u32 total = body.size() + 24;
    return chunk(k_guid(G_TOTAL), std::string((char*)&total, 4)) + body;
}

// ---- session state ----
struct Ent { u32 id; bool group; std::string sn, ln, data, local; u32 ev = 0, flags = 0, parent = 0, owner = 0; std::set<u32> members; };
struct Msg_ { u32 from, to; std::string d; };
struct DPlay {
    int refs = 1; u32 v1 = 0, va = 0, vw = 0;
    bool open = false; u8 desc[80] = {}; std::string sname, spass, sp = blob(k_guid(G_TCP), 16);
    std::map<u32, Ent> ents; u32 next = 0x1000; std::deque<Msg_> q;
};
static std::vector<std::unique_ptr<DPlay>> plays;
static DPlay& P(const Args& a) { return *plays[com_id(a[0])]; }
static bool W(const Args& a) { return r32(a[0] + 12) == 1; }
static Ent* ent(const Args& a, int i = 1) { auto& m = P(a).ents; auto it = m.find(a[i]); return it == m.end() ? nullptr : &it->second; }

static void make_ifaces(u32 id);
static u32 new_play() { plays.push_back(std::make_unique<DPlay>()); u32 id = plays.size() - 1; make_ifaces(id); return id; }
static u32 iface_for(DPlay& p, u32 iid) {
    switch (r32(iid)) {
    case 0: case 0x5454e9a0: return p.v1;
    case 0x2b74f7c0: case 0x133efe40: case 0x0ab1c530: return p.vw;
    case 0x9d460580: case 0x133efe41: case 0x0ab1c531: return p.va;
    }
    return 0;
}
static u32 qi(const Args& a) {
    u32 o = iface_for(P(a), a[1]); w32(a[2], o);
    if (!o) { logf("dplay: QI %s unsupported", guid_str(a[1]).c_str()); return E_NOINTERFACE_; }
    P(a).refs++; return 0;
}
static u32 addref(const Args& a) { return ++P(a).refs; }
static u32 release(const Args& a) { auto& p = P(a); if (p.refs > 0) p.refs--; return p.refs; }

static u32 nplayers(DPlay& p) { u32 n = 0; for (auto& [i, e] : p.ents) n += !e.group; return n; }
static u32 caps(DPlay& p, u32 c) {
    if (!c) return E_INVALIDARG_;
    u32 v[10] = {40, 0x40u | 0x20 | 0x10000 | (p.open ? 2u : 0u), 65536, 0, 64, 100000, 5, 65536, 20, 500};
    u32 n = r32(c); if (n < 8 || n > 40) n = 40;
    memcpy(gptr(c + 4), v + 1, n - 4); return 0;
}
static void read_desc(DPlay& p, u32 d, bool w) {
    memcpy(p.desc, gptr(d), 80); p.sname = gs(r32(d + 48), w); p.spass = gs(r32(d + 52), w);
}
static u32 open2(DPlay& p, u32 d, u32 fl, bool w) {
    if (!d) return E_INVALIDARG_;
    if (!(fl & 2)) return E_NOSESS;
    read_desc(p, d, w);
    GBuf g(16); guid_random(g); memcpy(p.desc + 8, gptr(g), 16);
    p.open = true; p.ents.clear(); p.q.clear(); return 0;
}
static u32 close_(const Args& a) { auto& p = P(a); p.open = false; p.ents.clear(); p.q.clear(); return 0; }
static Ent& mk(DPlay& p, bool group, u32 out) {
    u32 id = p.next++; Ent& e = p.ents[id]; e.id = id; e.group = group; if (out) w32(out, id); return e;
}
static void setname(Ent& e, u32 n, bool w) { if (n) { e.sn = gs(r32(n + 8), w); e.ln = gs(r32(n + 12), w); } }
static u32 getname(const Args& a) {
    Ent* e = ent(a); if (!e) return E_BADPLAYER;
    std::string b(16, 0); put32(b, 0, 16);
    return out_struct(b, {{8, e->sn}, {12, e->ln}}, W(a), a[2], a[3]);
}
static u32 getdata(const Args& a) { Ent* e = ent(a); if (!e) return E_BADPLAYER; return out_blob(a[4] & 1 ? e->local : e->data, a[2], a[3]); }
static u32 setdata(const Args& a) { Ent* e = ent(a); if (!e) return E_BADPLAYER; (a[4] & 1 ? e->local : e->data) = blob(a[2], a[3]); return 0; }
static u32 setname2(const Args& a) { Ent* e = ent(a); if (!e) return E_BADPLAYER; setname(*e, a[2], W(a)); return 0; }
static u32 destroy(const Args& a) {
    auto& p = P(a); if (!p.ents.erase(a[1])) return E_BADPLAYER;
    for (auto& [i, e] : p.ents) e.members.erase(a[1]);
    return 0;
}
static u32 addmem(const Args& a) { Ent* g = ent(a); if (!g) return E_BADGROUP; g->members.insert(a[2]); return 0; }
static u32 delmem(const Args& a) { Ent* g = ent(a); if (!g) return E_BADGROUP; g->members.erase(a[2]); return 0; }
static u32 mkgroup(const Args& a, int o, u32 parent) {
    Ent& e = mk(P(a), true, a[o]); setname(e, a[o + 1], W(a)); e.data = blob(a[o + 2], a[o + 3]); e.flags = a[o + 4]; e.parent = parent; return 0;
}
static u32 enum2(const Args& a, std::function<bool(Ent&)> f, u32 cb, u32 ctx, u32 fl) {
    if (fl & 0x90) return 0;  // remote or other session
    std::vector<Ent> v; for (auto& [i, e] : P(a).ents) if (f(e)) v.push_back(e);
    for (auto& e : v) {
        GBuf n(16); u32 s = genc(e.sn, W(a)), l = genc(e.ln, W(a));
        w32(n, 16); w32(n + 8, s); w32(n + 12, l);
        u32 r = guest_call(cb, {e.id, e.group ? 0u : 1u, n, 8 | (e.flags & 0x300), ctx});
        gfree(s); gfree(l); if (!r) break;
    }
    return 0;
}
static u32 enum1(const Args& a, std::function<bool(Ent&)> f) {
    std::vector<Ent> v; for (auto& [i, e] : P(a).ents) if (f(e)) v.push_back(e);
    for (auto& e : v) { GStr s(e.sn), l(e.ln); if (!guest_call(a[2], {e.id, s, l, 8, a[3]})) break; }
    return 0;
}
static u32 send(DPlay& p, u32 from, u32 to, const std::string& d) {
    auto post = [&](Ent& e) { p.q.push_back({from, e.id, d}); if (e.ev) event_set(e.ev); };
    if (!to) { for (auto& [i, e] : p.ents) if (!e.group && i != from) post(e); return 0; }
    auto it = p.ents.find(to); if (it == p.ents.end()) return E_BADPLAYER;
    if (it->second.group) { for (u32 m : it->second.members) if (m != from && p.ents.count(m)) post(p.ents[m]); }
    else post(it->second);
    return 0;
}
static u32 recv_(const Args& a) {
    auto& q = P(a).q; u32 fl = a[3];
    for (auto it = q.begin(); it != q.end(); ++it) {
        if ((fl & 2) && a[2] && it->to != r32(a[2])) continue;
        if ((fl & 4) && a[1] && it->from != r32(a[1])) continue;
        if (u32 r = out_blob(it->d, a[4], a[5])) return r;
        if (a[1]) w32(a[1], it->from); if (a[2]) w32(a[2], it->to);
        if (!(fl & 8)) q.erase(it);
        return 0;
    }
    return E_NOMSG;
}
static u32 msgcount(const Args& a) { u32 n = 0; for (auto& m : P(a).q) n += !a[1] || m.to == a[1]; w32(a[2], n); return 0; }
static std::string myaddr(DPlay& p) {
    GBuf g(16); memcpy(gptr(g), p.sp.data(), 16);
    return address({{k_guid(G_SP), p.sp}, {k_guid(G_INET), std::string("127.0.0.1", 10)}});
}
static u32 str1(const std::string& s, u32 b, u32 psz) { return psz ? out_blob(s + '\0', b, psz) : 0; }

static u32 vt1, vt2;
static void build() {
    if (vt1) return;
    vt1 = k_vtable("IDirectPlay", {
        {"QueryInterface", 2, qi}, {"AddRef", 0, addref}, {"Release", 0, release},
        {"AddPlayerToGroup", 2, addmem}, {"Close", 0, close_},
        M(CreatePlayer, 4, { Ent& e = mk(P(a), false, a[1]); e.sn = gstr(a[2]); e.ln = gstr(a[3]);
            if (a[4]) { e.ev = k_call("CreateEventA", {0, 0, 0, 0}); w32(a[4], e.ev); } return 0; }),
        M(CreateGroup, 3, { Ent& e = mk(P(a), true, a[1]); e.sn = gstr(a[2]); e.ln = gstr(a[3]); return 0; }),
        {"DeletePlayerFromGroup", 2, delmem}, {"DestroyPlayer", 1, destroy}, {"DestroyGroup", 1, destroy},
        MOK(EnableNewPlayers, 1),
        M(EnumGroupPlayers, 4, { Ent* g = ent(a); if (!g) return E_BADGROUP; auto m = g->members; return enum1(a, [&](Ent& e) { return m.count(e.id) > 0; }); }),
        M(EnumGroups, 4, { return enum1(a, [](Ent& e) { return e.group; }); }),
        M(EnumPlayers, 4, { return enum1(a, [](Ent& e) { return !e.group; }); }),
        M(EnumSessions, 5, { GBuf t(4); w32(t, a[2]); if (a[3]) guest_call(a[3], {0, a[4], t, 1}); return 0; }),
        M(GetCaps, 1, { return caps(P(a), a[1]); }),
        {"GetMessageCount", 2, msgcount},
        M(GetPlayerCaps, 2, { return caps(P(a), a[2]); }),
        M(GetPlayerName, 5, { Ent* e = ent(a); if (!e) return E_BADPLAYER; u32 r = str1(e->sn, a[2], a[3]), s = str1(e->ln, a[4], a[5]); return r ? r : s; }),
        M(Initialize, 1, { if (a[1]) P(a).sp = blob(a[1], 16); return 0; }),
        M(Open, 1, { auto& p = P(a); if (!a[1]) return E_INVALIDARG_; if (!(r32(a[1] + 32) & 2)) return E_NOSESS;
            p.open = true; p.sname = gstr(a[1] + 36); memcpy(p.desc + 40, gptr(a[1] + 24), 4); p.ents.clear(); return 0; }),
        {"Receive", 5, recv_}, MOK(SaveSession, 1),
        M(Send, 5, { return send(P(a), a[1], a[2], blob(a[4], a[5])); }),
        M(SetPlayerName, 3, { Ent* e = ent(a); if (!e) return E_BADPLAYER; e->sn = gstr(a[2]); e->ln = gstr(a[3]); return 0; }),
    });
    vt2 = k_vtable("IDirectPlay4", {
        {"QueryInterface", 2, qi}, {"AddRef", 0, addref}, {"Release", 0, release},
        {"AddPlayerToGroup", 2, addmem}, {"Close", 0, close_},
        M(CreateGroup, 5, { return mkgroup(a, 1, 0); }),
        M(CreatePlayer, 6, { Ent& e = mk(P(a), false, a[1]); setname(e, a[2], W(a)); e.ev = a[3]; e.data = blob(a[4], a[5]); e.flags = a[6]; return 0; }),
        {"DeletePlayerFromGroup", 2, delmem}, {"DestroyGroup", 1, destroy}, {"DestroyPlayer", 1, destroy},
        M(EnumGroupPlayers, 5, { Ent* g = ent(a); if (!g) return E_BADGROUP; auto m = g->members; return enum2(a, [&](Ent& e) { return m.count(e.id) > 0; }, a[3], a[4], a[5]); }),
        M(EnumGroups, 4, { return enum2(a, [](Ent& e) { return e.group && !e.parent; }, a[2], a[3], a[4]); }),
        M(EnumPlayers, 4, { bool g = a[4] & 0x20; return enum2(a, [g](Ent& e) { return g || !e.group; }, a[2], a[3], a[4]); }),
        M(EnumSessions, 5, {
            if (a[5] & 0x30) return 0;  // async or stop
            GBuf t(4); w32(t, a[2]);
            for (int i = 0; i < 4 && a[3] && guest_call(a[3], {0, t, 1, a[4]}); i++) sched_sleep(10);
            return 0; }),
        M(GetCaps, 2, { return caps(P(a), a[1]); }),
        {"GetGroupData", 4, getdata}, {"GetGroupName", 3, getname}, {"GetMessageCount", 2, msgcount},
        M(GetPlayerAddress, 3, { return out_blob(myaddr(P(a)), a[2], a[3]); }),
        M(GetPlayerCaps, 3, { return caps(P(a), a[2]); }),
        {"GetPlayerData", 4, getdata}, {"GetPlayerName", 3, getname},
        M(GetSessionDesc, 2, { auto& p = P(a); if (!p.open) return E_NOCONN;
            std::string b((char*)p.desc, 80); put32(b, 0, 80); put32(b, 44, nplayers(p)); put32(b, 52, 0);
            return out_struct(b, {{48, p.sname}}, W(a), a[1], a[2]); }),
        M(Initialize, 1, { if (a[1]) P(a).sp = blob(a[1], 16); return 0; }),
        M(Open, 2, { return open2(P(a), a[1], a[2], W(a)); }),
        {"Receive", 5, recv_},
        M(Send, 5, { return send(P(a), a[1], a[2], blob(a[4], a[5])); }),
        {"SetGroupData", 4, setdata}, {"SetGroupName", 3, setname2}, {"SetPlayerData", 4, setdata}, {"SetPlayerName", 3, setname2},
        M(SetSessionDesc, 2, { auto& p = P(a); if (!a[1]) return E_INVALIDARG_; u8 g[16]; memcpy(g, p.desc + 8, 16); read_desc(p, a[1], W(a)); memcpy(p.desc + 8, g, 16); return 0; }),
        {"AddGroupToGroup", 2, addmem},
        M(CreateGroupInGroup, 6, { return mkgroup(a, 2, a[1]); }),
        {"DeleteGroupFromGroup", 2, delmem},
        M(EnumConnections, 4, {
            if (a[4] && !(a[4] & 1)) return 0;
            for (auto& s : sps) {
                std::string ad = address({{k_guid(G_SP), blob(k_guid(s.guid), 16)}});
                GBuf c(ad.size()), n(16); memcpy(gptr(c), ad.data(), ad.size());
                u32 nm = genc(s.name, W(a)); w32(n, 16); w32(n + 8, nm);
                u32 r = guest_call(a[2], {k_guid(s.guid), c, (u32)ad.size(), n, 1, a[3]});
                gfree(nm); if (!r) break;
            }
            return 0; }),
        M(EnumGroupsInGroup, 5, { u32 par = a[1]; return enum2(a, [par](Ent& e) { return e.group && e.parent == par; }, a[3], a[4], a[5]); }),
        MRET(GetGroupConnectionSettings, 4, E_UNAVAIL),
        MOK(InitializeConnection, 2),
        M(SecureOpen, 4, { return open2(P(a), a[1], a[2], W(a)); }),
        MOK(SendChatMessage, 4), MOK(SetGroupConnectionSettings, 3), MOK(StartSession, 2),
        M(GetGroupFlags, 2, { Ent* e = ent(a); if (!e) return E_BADGROUP; w32(a[2], e->flags | 8); return 0; }),
        M(GetGroupParent, 2, { Ent* e = ent(a); if (!e) return E_BADGROUP; w32(a[2], e->parent); return 0; }),
        MRET(GetPlayerAccount, 4, E_NOTIMPL_),
        M(GetPlayerFlags, 2, { Ent* e = ent(a); if (!e) return E_BADPLAYER; w32(a[2], e->flags | 8); return 0; }),
        M(GetGroupOwner, 2, { Ent* e = ent(a); if (!e) return E_BADGROUP; w32(a[2], e->owner); return 0; }),
        M(SetGroupOwner, 2, { Ent* e = ent(a); if (!e) return E_BADGROUP; e->owner = a[2]; return 0; }),
        M(SendEx, 9, { if (a[9]) w32(a[9], 0); return send(P(a), a[1], a[2], blob(a[4], a[5])); }),
        M(GetMessageQueue, 5, { u32 n = 0, b = 0; if (a[3] & 2) for (auto& m : P(a).q) { n++; b += m.d.size(); }
            if (a[4]) w32(a[4], n); if (a[5]) w32(a[5], b); return 0; }),
        MOK(CancelMessage, 2), MOK(CancelPriority, 3),
    });
}
static void make_ifaces(u32 id) {
    build(); auto& p = *plays[id];
    p.v1 = k_obj(vt1, id, 0); p.va = k_obj(vt2, id, 0); p.vw = k_obj(vt2, id, 1);
}

// ---- lobby ----
struct Lobby { int refs = 1; u32 va, vw; bool have = false; std::string conn; };
static std::vector<Lobby> lobbies;
static u32 vtl;
static Lobby& Lb(const Args& a) { return lobbies[com_id(a[0])]; }
static u32 liface(Lobby& l, u32 iid) {
    switch (r32(iid)) {
    case 0: case 0xaf465c71: case 0x0194c220: case 0x2db72490: return l.vw;
    case 0x26c66a70: case 0x1bb4af80: case 0x2db72491: return l.va;
    }
    return 0;
}
static u32 new_lobby() {
    if (!vtl) vtl = k_vtable("IDirectPlayLobby3", {
        M(QueryInterface, 2, { u32 o = liface(Lb(a), a[1]); w32(a[2], o); if (!o) return E_NOINTERFACE_; Lb(a).refs++; return 0; }),
        M(AddRef, 0, { return ++Lb(a).refs; }),
        M(Release, 0, { auto& l = Lb(a); if (l.refs > 0) l.refs--; return l.refs; }),
        M(Connect, 3, { if (a[2]) w32(a[2], 0); return E_NOTLOBBIED; }),
        M(CreateAddress, 6, {
            std::vector<std::pair<u32, std::string>> el{{k_guid(G_SP), blob(a[1], 16)}};
            if (a[3] || a[4]) el.push_back({a[2], blob(a[3], a[4])});
            return out_blob(address(el), a[5], a[6]); }),
        M(EnumAddress, 4, {
            for (u32 o = 0; o + 20 <= a[3];) {
                u32 c = a[2] + o, n = r32(c + 16);
                if (o + 20 + n > a[3]) break;
                if (!guest_call(a[1], {c, n, c + 20, a[4]})) break;
                o += 20 + n;
            }
            return 0; }),
        M(EnumAddressTypes, 4, { if (guid_eq(a[2], k_guid(G_TCP))) guest_call(a[1], {k_guid(W(a) ? G_INETW : G_INET), a[3], 0}); return 0; }),
        MOK(EnumLocalApplications, 3),
        M(GetConnectionSettings, 3, {
            auto& l = Lb(a); if (!l.have) return E_NOTLOBBIED;
            std::string b = l.conn; put32(b, 8, a[2] + 40); put32(b, 12, a[2] + 120);
            return out_blob(b, a[2], a[3]); }),
        MRET(ReceiveLobbyMessage, 5, E_NOMSG),
        MRET(RunApplication, 4, E_UNKNOWNAPP),
        MRET(SendLobbyMessage, 4, E_NOTLOBBIED),
        M(SetConnectionSettings, 3, {
            auto& l = Lb(a); u32 c = a[3]; if (!c) return E_INVALIDARG_;
            l.conn = blob(c, 40) + (r32(c + 8) ? blob(r32(c + 8), 80) : std::string(80, 0)) + std::string(16, 0);
            put32(l.conn, 40 + 48, 0); put32(l.conn, 40 + 52, 0); put32(l.conn, 120, 16); put32(l.conn, 32, 0); put32(l.conn, 36, 0);
            l.have = true; return 0; }),
        MOK(SetLobbyMessageEvent, 3),
        M(CreateCompoundAddress, 4, {
            std::vector<std::pair<u32, std::string>> el;
            for (u32 i = 0; i < a[2]; i++) { u32 e = a[1] + 24 * i; el.push_back({e, blob(r32(e + 20), r32(e + 16))}); }
            return out_blob(address(el), a[3], a[4]); }),
        M(ConnectEx, 4, { if (a[3]) w32(a[3], 0); return E_NOTLOBBIED; }),
        MOK(RegisterApplication, 2), MOK(UnregisterApplication, 2), MOK(WaitForConnectionSettings, 1),
    });
    u32 id = lobbies.size(); Lobby l; l.va = k_obj(vtl, id, 0); l.vw = k_obj(vtl, id, 1); lobbies.push_back(l); return id;
}

static u32 dp_enum(u32 cb, u32 ctx, bool w) {
    if (!cb) return E_INVALIDARG_;
    for (auto& s : sps) { u32 n = genc(s.name, w); u32 r = guest_call(cb, {k_guid(s.guid), n, 6, 0, ctx}); gfree(n); if (!r) break; }
    return 0;
}
DP(DirectPlayCreate, 3) {
    if (!a[1]) return E_INVALIDARG_;
    auto& p = *plays[new_play()]; if (a[0]) p.sp = blob(a[0], 16);
    w32(a[1], p.v1); return 0;
}
DP(DirectPlayEnumerateA, 2) { return dp_enum(a[0], a[1], false); }
DP(DirectPlayEnumerate, 2) { return dp_enum(a[0], a[1], false); }
DP(DirectPlayEnumerateW, 2) { return dp_enum(a[0], a[1], true); }
DP(DirectPlayLobbyCreateA, 5) { if (!a[1]) return E_INVALIDARG_; w32(a[1], lobbies[new_lobby()].va); return 0; }
DP(DirectPlayLobbyCreateW, 5) { if (!a[1]) return E_INVALIDARG_; w32(a[1], lobbies[new_lobby()].vw); return 0; }

static struct Reg {
    Reg() {
        com_register("d1eb6d20-8923-11d0-9d97-00a0c90a43cb", [](u32 iid, u32 out) -> u32 {
            u32 o = iface_for(*plays[new_play()], iid); w32(out, o); return o ? 0 : E_NOINTERFACE_;
        });
        com_register("2fe8f810-b2a5-11d0-a787-0000f803abfc", [](u32 iid, u32 out) -> u32 {
            u32 o = liface(lobbies[new_lobby()], iid); w32(out, o); return o ? 0 : E_NOINTERFACE_;
        });
    }
} reg_;
