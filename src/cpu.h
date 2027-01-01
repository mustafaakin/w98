// x86-32 guest CPU. Implemented by src/cpu/*.
#pragma once
#include <cstdint>
#include <cstring>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t s8;
typedef int16_t s16;
typedef int32_t s32;
typedef int64_t s64;

// Base of the 4 GiB guest address space (allocated by the runtime, fully RW except the first 64 KiB).
extern u8* MEM;

template <class T> static inline T rd(u32 a) { T v; memcpy(&v, MEM + a, sizeof v); return v; }
template <class T> static inline void wr(u32 a, T v) { memcpy(MEM + a, &v, sizeof v); }
static inline u8 r8(u32 a) { return MEM[a]; }
static inline u16 r16(u32 a) { return rd<u16>(a); }
static inline u32 r32(u32 a) { return rd<u32>(a); }
static inline float rf(u32 a) { return rd<float>(a); }
static inline void w8(u32 a, u8 v) { MEM[a] = v; }
static inline void w16(u32 a, u16 v) { wr<u16>(a, v); }
static inline void w32(u32 a, u32 v) { wr<u32>(a, v); }

enum { EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI };

// Executing an address in [TRAP_BASE, TRAP_BASE + 4*TRAP_COUNT) makes cpu_run return the index.
constexpr u32 TRAP_BASE = 0xF0000000;
constexpr u32 TRAP_COUNT = 0x8000;

struct Cpu {
    u32 r[8];
    u32 eip;
    u32 fsbase;
    alignas(16) u8 priv[1024];  // backend-private state (flags, x87, mmx)
};

enum { CPU_BUDGET = -1 };  // cpu_run return when the budget ran out

void cpu_global_init(bool use_jit);
void cpu_init(Cpu* c);  // zero state, default flags and x87 control word
// Run guest code. Returns trap index (c->eip == trap address) or CPU_BUDGET.
// budget is an approximate instruction count. Reentrant (nested calls on the same Cpu)
// and safe to interleave across several Cpu instances on one host thread.
int cpu_run(Cpu* c, s64 budget);
void cpu_invalidate(u32 addr, u32 len);  // drop translated code in range
u64 cpu_icount();                        // approximate total guest instructions executed
const char* cpu_backend();

// Optional guest exception delivery. Called synchronously from inside cpu_run with the full
// guest state in *c. `code` is a Win32 exception code (below), `addr` the address of the
// faulting instruction (EXCEPTION_RECORD.ExceptionAddress). c->eip holds the resume address:
// equal to addr, except for `into` where it is the following instruction.
// Return true after redirecting c (registers, eip, flags); execution continues at c->eip.
// If the hook is null or returns false, the CPU calls fatal() as before (leave *c unchanged).
// The hook may redirect c->eip to a trap address to continue in an API handler.
enum : u32 {
    CPU_EXC_BREAKPOINT = 0x80000003,       // int3, int 3
    CPU_EXC_ACCESS_VIOLATION = 0xC0000005, // int n (other than 3 and 4)
    CPU_EXC_ILLEGAL_INSN = 0xC000001D,     // ud2, unsupported SSE/3DNow! opcodes
    CPU_EXC_ARRAY_BOUNDS = 0xC000008C,     // bound
    CPU_EXC_INT_DIVIDE_BY_ZERO = 0xC0000094,  // div/idiv by zero or quotient overflow, aam 0
    CPU_EXC_INT_OVERFLOW = 0xC0000095,     // into, int 4
};
extern bool (*cpu_exception_hook)(Cpu* c, u32 code, u32 addr);
// Valid during the hook: the interrupt vector for int n / int3 / into, otherwise 0.
extern u32 cpu_exception_info;

// Provided by the runtime.
[[noreturn]] void fatal(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
