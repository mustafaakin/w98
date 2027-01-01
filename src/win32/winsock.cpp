// wsock32 / ws2_32: an offline stack. Sockets exist, UDP loopback works in-process, nothing leaves.
#include "k32.h"
#define WS(n, c) KAPI_AS("wsock32.dll", #n, ws_##n, c)

enum : u32 { WOULDBLOCK = 10035, NOTSOCK = 10038, INVAL = 10022, NOTCONN = 10057, CONNREFUSED = 10061, UNREACH = 10051, ADDRINUSE = 10048, HOSTNF = 11001, FAULT = 10014, AFNOSUP = 10047 };
static u32 fail(u32 e) { set_last_error(e); return -1; }
static const u32 LOOP = 0x0100007f;

struct Dgram { u32 ip; u16 port; std::string d; };
struct Sock { u32 type, proto; bool nb = false, bound = false, listening = false; u32 ip = 0; u16 port = 0; u32 rip = 0; u16 rport = 0; bool conn = false;
    u32 hwnd = 0, msg = 0, mask = 0, ev = 0, evmask = 0, pending = 0, timeout = 0; std::deque<Dgram> q; std::map<u32, u32> opt; };
static std::map<u32, Sock> socks;
static u32 nexts = 0x100; static u16 nextport = 49152;
static Sock* S(u32 h) { auto it = socks.find(h); return it == socks.end() ? nullptr : &it->second; }
#define SOCK(i) Sock* s = S(a[i]); if (!s) return fail(NOTSOCK)

static void notify(u32 h, Sock& s, u32 ev, u32 err = 0) {
    if (s.hwnd && (s.mask & ev)) post_message(s.hwnd, s.msg, h, ev | err << 16);
    if (s.ev && (s.evmask & ev)) { s.pending |= ev; event_set(s.ev); }
}
static void put_addr(u32 p, u32 pl, u32 ip, u16 port) {
    if (!p) return;
    memset(gptr(p), 0, 16); w16(p, 2); w16(p + 2, port); w32(p + 4, ip); if (pl) w32(pl, 16);
}
static void autobind(Sock& s) { if (!s.bound) { s.bound = true; s.port = __builtin_bswap16(nextport++); } }

WS(WSAStartup, 2) {
    u32 p = a[1]; if (!p) return FAULT;
    memset(gptr(p), 0, 400); w16(p, a[0] & 0xffff ? a[0] : 0x101); w16(p + 2, 0x202);
    gstrcpy(p + 4, "WinSock 2.0", 257); gstrcpy(p + 261, "Running", 129); w16(p + 390, 32767); w16(p + 392, 65467); return 0;
}
WS(WSACleanup, 0) { return 0; }
WS(WSAGetLastError, 0) { return cur->last_error; }
WS(WSASetLastError, 1) { cur->last_error = a[0]; return 0; }

static u32 mk_sock(u32 af, u32 type, u32 proto) {
    if (af != 2 && af != 0) return fail(AFNOSUP);
    u32 h = nexts += 4; Sock& s = socks[h]; s.type = type ? type : 1; s.proto = proto; return h;
}
WS(socket, 3) { return mk_sock(a[0], a[1], a[2]); }
WS(WSASocketA, 6) { return mk_sock(a[0], a[1], a[2]); }
WS(WSASocketW, 6) { return mk_sock(a[0], a[1], a[2]); }
WS(closesocket, 1) { return socks.erase(a[0]) ? 0 : fail(NOTSOCK); }
WS(bind, 3) {
    SOCK(0); if (!a[1]) return fail(FAULT);
    u16 port = r16(a[1] + 2);
    if (port) for (auto& [h, o] : socks) if (h != a[0] && o.bound && o.port == port && o.type == s->type && !s->opt[4]) return fail(ADDRINUSE);
    s->ip = r32(a[1] + 4); s->port = port; s->bound = true;
    if (!port) s->port = __builtin_bswap16(nextport++);
    return 0;
}
WS(listen, 2) { SOCK(0); autobind(*s); s->listening = true; return 0; }
static u32 block(u32 h, Sock* s) {
    if (s->nb) return fail(WOULDBLOCK);
    u32 t = s->timeout ? s->timeout : 0xffffffff;
    sched_wait([h] { Sock* x = S(h); return !x || !x->q.empty(); }, t);
    if (!S(h)) return fail(10004);
    return S(h)->q.empty() ? fail(10060) : 0;
}
WS(accept, 3) { SOCK(0); if (!s->listening) return fail(INVAL); return block(a[0], s); }
static u32 do_connect(u32 h, u32 ad) {
    Sock* s = S(h); if (!s) return fail(NOTSOCK);
    if (!ad) return fail(FAULT);
    autobind(*s);
    if (s->type == 2) { s->rip = r32(ad + 4); s->rport = r16(ad + 2); s->conn = true; return 0; }
    if (s->nb && ((s->mask | s->evmask) & 0x10)) { notify(h, *s, 0x10, CONNREFUSED); return fail(WOULDBLOCK); }
    return fail(CONNREFUSED);
}
WS(connect, 3) { return do_connect(a[0], a[1]); }
WS(WSAConnect, 7) { return do_connect(a[0], a[1]); }
static u32 do_send(u32 h, const std::string& d, u32 ip, u16 port) {
    Sock* s = S(h); if (!s) return fail(NOTSOCK);
    if (s->type != 2) return fail(NOTCONN);
    autobind(*s);
    if ((ip & 0xff) == 127 || ip == 0) for (auto& [k, o] : socks) if (o.type == 2 && o.bound && o.port == port) {
        if (o.q.size() < 256) o.q.push_back({LOOP, s->port, d});
        notify(k, o, 1); break;
    }
    return d.size();
}
static std::string str_(u32 p, u32 n) { return std::string((char*)gptr(p), n); }
WS(send, 4) { SOCK(0); if (!s->conn) return fail(NOTCONN); return do_send(a[0], str_(a[1], a[2]), s->rip, s->rport); }
WS(sendto, 6) {
    SOCK(0);
    if (!a[4]) return s->conn ? do_send(a[0], str_(a[1], a[2]), s->rip, s->rport) : fail(NOTCONN);
    return do_send(a[0], str_(a[1], a[2]), r32(a[4] + 4), r16(a[4] + 2));
}
static u32 do_recv(u32 h, u32 buf, u32 n, u32 fl, u32 from, u32 flen) {
    Sock* s = S(h); if (!s) return fail(NOTSOCK);
    if (s->type != 2) return fail(NOTCONN);
    if (s->q.empty()) { if (block(h, s)) return -1; s = S(h); }
    Dgram& d = s->q.front(); u32 k = std::min<u32>(n, d.d.size());
    memcpy(gptr(buf), d.d.data(), k); put_addr(from, flen, d.ip, d.port);
    if (!(fl & 2)) s->q.pop_front();
    if (!s->q.empty()) notify(h, *s, 1);
    return k;
}
WS(recv, 4) { return do_recv(a[0], a[1], a[2], a[3], 0, 0); }
WS(recvfrom, 6) { return do_recv(a[0], a[1], a[2], a[3], a[4], a[5]); }
static std::string gather(u32 b, u32 n) { std::string d; for (u32 i = 0; i < n; i++) d += str_(r32(b + 8 * i + 4), r32(b + 8 * i)); return d; }
WS(WSASend, 7) { SOCK(0); if (!s->conn) return fail(NOTCONN); u32 r = do_send(a[0], gather(a[1], a[2]), s->rip, s->rport); if (r != ~0u && a[3]) w32(a[3], r); return r == ~0u ? r : 0; }
WS(WSASendTo, 9) { SOCK(0); u32 r = do_send(a[0], gather(a[1], a[2]), a[5] ? r32(a[5] + 4) : s->rip, a[5] ? r16(a[5] + 2) : s->rport); if (r != ~0u && a[3]) w32(a[3], r); return r == ~0u ? r : 0; }
WS(shutdown, 2) { SOCK(0); return 0; }
WS(getsockname, 3) { SOCK(0); if (!s->bound) return fail(INVAL); put_addr(a[1], a[2], s->ip, s->port); return 0; }
WS(getpeername, 3) { SOCK(0); if (!s->conn) return fail(NOTCONN); put_addr(a[1], a[2], s->rip, s->rport); return 0; }
WS(setsockopt, 5) {
    SOCK(0); u32 v = a[3] && a[4] >= 4 ? r32(a[3]) : a[3] && a[4] ? r8(a[3]) : 0;
    s->opt[a[2]] = v; if (a[2] == 0x1006) s->timeout = v; return 0;
}
WS(getsockopt, 5) {
    SOCK(0); u32 v = s->opt.count(a[2]) ? s->opt[a[2]] : 0;
    if (a[2] == 0x1008) v = s->type;
    if ((a[2] == 0x1001 || a[2] == 0x1002) && !v) v = 8192;
    if (a[2] == 0x2003 && !v) v = 65507;
    if (a[3]) { if (a[4] && r32(a[4]) < 4) w8(a[3], v); else { w32(a[3], v); if (a[4]) w32(a[4], 4); } }
    return 0;
}
static u32 ioctl_(Sock* s, u32 cmd, u32 in, u32 out) {
    if (cmd == 0x8004667e) { s->nb = r32(in) != 0; return 0; }
    if (cmd == 0x4004667f) { w32(out, s->q.empty() ? 0 : s->q.front().d.size()); return 0; }
    if (cmd == 0x40047307) { w32(out, 1); return 0; }
    return 0;
}
WS(ioctlsocket, 3) { SOCK(0); return ioctl_(s, a[1], a[2], a[2]); }
WS(WSAIoctl, 9) {
    SOCK(0); if (a[7]) w32(a[7], 0);
    if (a[1] == 0x8004667e || a[1] == 0x4004667f) { if (a[7] && a[5]) w32(a[7], 4); return ioctl_(s, a[1], a[3], a[5]); }
    if (a[1] == 0x4004747f) return fail(INVAL);  // SIO_GET_INTERFACE_LIST
    return 0;
}

static std::vector<u32> fdget(u32 p) { std::vector<u32> v; if (p) for (u32 i = 0; i < std::min<u32>(r32(p), 1024); i++) v.push_back(r32(p + 4 + 4 * i)); return v; }
static void fdput(u32 p, const std::vector<u32>& v) { if (!p) return; w32(p, v.size()); for (size_t i = 0; i < v.size(); i++) w32(p + 4 + 4 * i, v[i]); }
WS(__WSAFDIsSet, 2) { for (u32 h : fdget(a[1])) if (h == a[0]) return 1; return 0; }
WS(select, 5) {
    auto r = fdget(a[1]), w = fdget(a[2]);
    if (r.empty() && w.empty() && fdget(a[3]).empty() && !a[4]) return fail(INVAL);
    u32 ms = a[4] ? r32(a[4]) * 1000 + r32(a[4] + 4) / 1000 : 0xffffffff;
    std::vector<u32> rr, ww;
    for (u32 h : w) if (Sock* s = S(h); s && s->type == 2) ww.push_back(h);
    auto chk = [&] { rr.clear(); for (u32 h : r) if (Sock* s = S(h); s && !s->q.empty()) rr.push_back(h); return !rr.empty() || !ww.empty(); };
    if (!sched_wait(chk, ms) && !ms) sched_yield();
    fdput(a[1], rr); fdput(a[2], ww); fdput(a[3], {});
    return rr.size() + ww.size();
}
WS(WSAAsyncSelect, 4) {
    SOCK(0); s->hwnd = a[1]; s->msg = a[2]; s->mask = a[3]; s->nb = true;
    if (s->type == 2) { if (!s->q.empty()) notify(a[0], *s, 1); notify(a[0], *s, 2); }
    return 0;
}
WS(WSAEventSelect, 3) { SOCK(0); s->ev = a[1]; s->evmask = a[2]; s->nb = true; if (s->type == 2) { if (!s->q.empty()) notify(a[0], *s, 1); notify(a[0], *s, 2); } return 0; }
WS(WSAEnumNetworkEvents, 3) { SOCK(0); memset(gptr(a[2]), 0, 44); w32(a[2], s->pending); s->pending = 0; if (a[1]) k_call("ResetEvent", {a[1]}); return 0; }
WS(WSACreateEvent, 0) { return k_call("CreateEventA", {0, 1, 0, 0}); }
WS(WSACloseEvent, 1) { return k_call("CloseHandle", {a[0]}); }
WS(WSASetEvent, 1) { return k_call("SetEvent", {a[0]}); }
WS(WSAResetEvent, 1) { return k_call("ResetEvent", {a[0]}); }
WS(WSAWaitForMultipleEvents, 5) { return k_call("WaitForMultipleObjectsEx", {a[0], a[1], a[2], a[3], a[4]}); }

WS(htons, 1) { return __builtin_bswap16(a[0]); }
WS(ntohs, 1) { return __builtin_bswap16(a[0]); }
WS(htonl, 1) { return __builtin_bswap32(a[0]); }
WS(ntohl, 1) { return __builtin_bswap32(a[0]); }

static bool parse_ip(const char* s, u32& out) {
    u32 part[4]; int n = 0;
    while (*s == ' ') s++;
    if (!*s) { out = 0; return true; }
    for (;;) {
        if (!isdigit((u8)*s) || n == 4) return false;
        char* e; part[n++] = strtoul(s, &e, 0); s = e;
        if (*s == '.') { s++; continue; }
        break;
    }
    while (*s == ' ') s++;
    if (*s) return false;
    u32 v = 0;
    for (int i = 0; i < n - 1; i++) { if (part[i] > 255) return false; v |= part[i] << (24 - 8 * i); }
    int bits = 8 * (5 - n);
    if (bits < 32 && part[n - 1] >> bits) return false;
    out = __builtin_bswap32(v | part[n - 1]); return true;
}
WS(inet_addr, 1) { u32 v; return a[0] && parse_ip(gstr(a[0]), v) ? v : -1; }
static std::string ipstr(u32 v) { char b[20]; snprintf(b, sizeof b, "%u.%u.%u.%u", v & 255, v >> 8 & 255, v >> 16 & 255, v >> 24); return b; }
WS(inet_ntoa, 1) { static u32 b = galloc(32); gstrcpy(b, ipstr(a[0]), 32); return b; }
WS(gethostname, 2) { if (a.i(1) < 4) return fail(FAULT); gstrcpy(a[0], "W98", a[1]); return 0; }

// hostent: name, aliases, type(2), len(2), addr_list
static u32 hostent_(u32 b, const std::string& n, u32 ip) {
    memset(gptr(b), 0, 128);
    w32(b, b + 32); w32(b + 4, b + 16); w16(b + 8, 2); w16(b + 10, 4); w32(b + 12, b + 20);
    w32(b + 20, b + 28); w32(b + 28, ip); gstrcpy(b + 32, n, 96); return b;
}
static bool lookup(const std::string& n, std::string& name, u32& ip) {
    std::string l = lower(n);
    if (l.empty() || l == "w98") { name = "W98"; ip = LOOP; return true; }
    if (l == "localhost") { name = "localhost"; ip = LOOP; return true; }
    if (parse_ip(n.c_str(), ip)) { name = n; return true; }
    return false;
}
static u32 hbuf() { static u32 b = galloc(128); return b; }
WS(gethostbyname, 1) { std::string n; u32 ip; if (!lookup(gstr(a[0]), n, ip)) return k_err(HOSTNF); return hostent_(hbuf(), n, ip); }
WS(gethostbyaddr, 3) { u32 ip = r32(a[0]); if ((ip & 255) != 127) return k_err(HOSTNF); return hostent_(hbuf(), "W98", ip); }
static u32 areq = 1;
WS(WSAAsyncGetHostByName, 5) {
    std::string n; u32 ip, h = areq++;
    if (lookup(gstr(a[2]), n, ip) && a[4] >= 128) { hostent_(a[3], n, ip); post_message(a[0], a[1], h, 128); }
    else post_message(a[0], a[1], h, HOSTNF << 16);
    return h;
}
WS(WSAAsyncGetHostByAddr, 7) {
    u32 ip = r32(a[2]), h = areq++;
    if ((ip & 255) == 127 && a[6] >= 128) { hostent_(a[5], "W98", ip); post_message(a[0], a[1], h, 128); }
    else post_message(a[0], a[1], h, HOSTNF << 16);
    return h;
}
static u32 proto_(const char* n, u32 num) {
    static u32 b = galloc(64); memset(gptr(b), 0, 64);
    w32(b, b + 16); w32(b + 4, b + 12); w16(b + 8, num); gstrcpy(b + 16, n, 16); return b;
}
WS(getprotobyname, 1) { std::string n = lower(gstr(a[0])); return n == "tcp" ? proto_("tcp", 6) : n == "udp" ? proto_("udp", 17) : k_err(11004); }
WS(getprotobynumber, 1) { return a[0] == 6 ? proto_("tcp", 6) : a[0] == 17 ? proto_("udp", 17) : k_err(11004); }
WS(getservbyname, 2) {
    static const std::map<std::string, int> m = {{"http", 80}, {"ftp", 21}, {"telnet", 23}, {"smtp", 25}, {"https", 443}, {"echo", 7}};
    auto it = m.find(lower(gstr(a[0]))); if (it == m.end()) return k_err(11004);
    static u32 b = galloc(64); memset(gptr(b), 0, 64);
    w32(b, b + 24); w32(b + 4, b + 16); w16(b + 8, __builtin_bswap16(it->second)); w32(b + 12, b + 40);
    gstrcpy(b + 24, it->first, 16); gstrcpy(b + 40, a[1] ? gstr(a[1]) : "tcp", 16); return b;
}
KSTUBS(ws, "wsock32.dll", {"WSACancelAsyncRequest", 1, 0}, {"getservbyport", 2, 0, 11004}, {"WSAIsBlocking", 0, 0}, {"WSACancelBlockingCall", 0, 0},
    {"WSASetBlockingHook", 1, 0}, {"WSAUnhookBlockingHook", 0, 0}, {"WSAEnumProtocolsA", 3, 0xffffffff, 10045}, {"EnumProtocolsA", 3, 0xffffffff, 10045});
