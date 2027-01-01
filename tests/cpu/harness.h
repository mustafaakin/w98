// Shared test harness: guest memory, runtime stubs, code emission helpers.
#pragma once
#include "cpu.h"
#include "proto.h"
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>
#include <sys/mman.h>

u8* MEM;
static bool g_expect_fatal = false;
struct FatalErr { std::string msg; };
void fatal(const char* fmt, ...) {
    char b[1024];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    if (g_expect_fatal) throw FatalErr{b};
    fprintf(stderr, "FATAL: %s\n", b);
    exit(1);
}
void logf(const char* fmt, ...) {
    va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap);
    fputc('\n', stderr);
}

static void mem_init() {
    void* m = mmap(nullptr, (1ull << 32) + 0x10000, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
    if (m == MAP_FAILED) { perror("mmap"); exit(1); }
    MEM = (u8*)m;
    mprotect(MEM, 0x10000, PROT_NONE);
}

struct Asm {
    std::vector<u8> b;
    template <class... T> Asm& operator()(T... x) { (b.push_back((u8)x), ...); return *this; }
    Asm& d8(u32 v) { b.push_back((u8)v); return *this; }
    Asm& d16(u32 v) { d8(v); return d8(v >> 8); }
    Asm& d32(u32 v) { d16(v); return d16(v >> 16); }
    Asm& d64(u64 v) { d32((u32)v); return d32((u32)(v >> 32)); }
    void put(u32 a) { memcpy(MEM + a, b.data(), b.size()); cpu_invalidate(a, (u32)b.size()); }
};

static std::string hex(const u8* p, size_t n) {
    std::string s; char t[4];
    for (size_t i = 0; i < n; i++) { snprintf(t, 4, "%02x", p[i]); s += t; }
    return s;
}

// Side area for state transfer.
constexpr u32 SIDE = 0x30000000, SETUP = 0x1FFFF000, STACK = 0x30008000;

static void build_setup() {
    Asm a;
    a(0xDB, 0xE3);                    // fninit
    a(0xD9, 0x2D).d32(SIDE + 0x40);   // fldcw
    a(0xBC).d32(STACK);
    a(0xFF, 0x35).d32(SIDE + 0x20);   // push [flags]
    a(0x9D);
    for (int i = 0; i < 8; i++) a(0x8B, 0x05 | i << 3).d32(SIDE + 4 * i);
    u32 end = SETUP + a.b.size() + 5;
    a(0xE9).d32(T_CODE - end);
    a.put(SETUP);
}

static void run_case(Cpu* c, const TCase& t, TResult& o, const std::vector<u8>* alt = nullptr) {
    const u8* code = alt ? alt->data() : t.code;
    u32 len = alt ? (u32)alt->size() : t.len;
    memcpy(MEM + T_MEM, t.mem, T_MEMSZ);
    for (int i = 0; i < 8; i++) w32(SIDE + 4 * i, t.r[i]);
    w32(SIDE + 0x20, t.flags | 0x202);
    w32(SIDE + 0x40, t.fcw);
    memcpy(MEM + T_CODE, code, len);
    Asm a;
    for (int i = 0; i < 8; i++) a(0x89, 0x05 | i << 3).d32(SIDE + 0x80 + 4 * i);
    a(0xBC).d32(STACK);
    a(0x9C, 0x8F, 0x05).d32(SIDE + 0xA0);
    a(0xFC);
    u32 end = T_CODE + len + a.b.size() + 5;
    a(0xE9).d32(TRAP_BASE - end);
    memcpy(MEM + T_CODE + len, a.b.data(), a.b.size());
    cpu_invalidate(T_CODE, len + a.b.size());
    cpu_init(c);
    c->eip = SETUP;
    int r;
    while ((r = cpu_run(c, 1000000)) == CPU_BUDGET) {}
    memset(&o, 0, 40);
    if (r != 0) o.status = 99;
    for (int i = 0; i < 8; i++) o.r[i] = r32(SIDE + 0x80 + 4 * i);
    o.flags = r32(SIDE + 0xA0);
    memcpy(o.mem, MEM + T_MEM, T_MEMSZ);
}
