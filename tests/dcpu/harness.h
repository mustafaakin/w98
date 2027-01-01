// Standalone harness for the DOS CPU.
#pragma once
#include "dos/dos.h"
#include "cpu/internal.h"
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <sys/mman.h>

u8* MEM;
struct FatalErr { std::string msg; };
static bool g_expect_fatal = false;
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

static u8 vram[0x20000];
static u32 io_last_port, io_last_val, io_count;
static std::function<void(u16)> on_cb;
namespace dos {
u8* RAM; u32 RAM_SIZE = 16 << 20;
u32 io_in(u16 p, int) { io_last_port = p; io_count++; return 0x5A; }
void io_out(u16 p, u32 v, int) { io_last_port = p; io_last_val = v; io_count++; }
u32 vga_rd(u32 a, int n) { u32 v = 0; memcpy(&v, vram + (a - 0xA0000), n); return v; }
void vga_wr(u32 a, u32 v, int n) { memcpy(vram + (a - 0xA0000), &v, n); }
void host_cb(u16 id) { if (on_cb) on_cb(id); else cpu_stop(); }
}

static void mem_init() {
    dos::RAM = (u8*)calloc(1, dos::RAM_SIZE + 4096);
    MEM = (u8*)mmap(nullptr, 1ull << 30, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE | MAP_NORESERVE, -1, 0);
}

struct Asm {
    std::vector<u8> b;
    template <class... T> Asm& operator()(T... x) { (b.push_back((u8)x), ...); return *this; }
    Asm& d8(u32 v) { b.push_back((u8)v); return *this; }
    Asm& d16(u32 v) { d16_(v); return *this; }
    void d16_(u32 v) { d8(v); d8(v >> 8); }
    Asm& d32(u32 v) { d16(v); return d16(v >> 16); }
    Asm& d64(u64 v) { d32((u32)v); return d32((u32)(v >> 32)); }
    Asm& cb(int id = 0) { return (*this)(0x0F, 0xFF).d16(id); }
    void put(u32 a) { memcpy(dos::RAM + a, b.data(), b.size()); }
    u32 here() { return b.size(); }
};
