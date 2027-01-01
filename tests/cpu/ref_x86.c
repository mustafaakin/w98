// Native x86 reference executor, built with -arch x86_64 and run under Rosetta.
#include "proto.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <setjmp.h>
#include <unistd.h>
#include <sys/mman.h>

struct St {
    uint64_t r[8];     // 0
    uint64_t flags;    // 64
    uint64_t host_sp;  // 72
    uint64_t code;     // 80
    uint16_t fcw;      // 88
} st;

void run_native(void);
void native_exit(void);

__asm__(
    ".text\n.globl _run_native\n.globl _native_exit\n"
    "_run_native:\n"
    "push %rbp\npush %rbx\npush %r12\npush %r13\npush %r14\npush %r15\n"
    "mov %rsp, _st+72(%rip)\n"
    "fninit\nfldcw _st+88(%rip)\n"
    "pushq _st+64(%rip)\npopfq\n"
    "mov _st+0(%rip), %rax\nmov _st+8(%rip), %rcx\nmov _st+16(%rip), %rdx\nmov _st+24(%rip), %rbx\n"
    "mov _st+32(%rip), %rsp\nmov _st+40(%rip), %rbp\nmov _st+48(%rip), %rsi\nmov _st+56(%rip), %rdi\n"
    "jmp *_st+80(%rip)\n"
    "_native_exit:\n"
    "mov %rax, _st+0(%rip)\nmov %rcx, _st+8(%rip)\nmov %rdx, _st+16(%rip)\nmov %rbx, _st+24(%rip)\n"
    "mov %rsp, _st+32(%rip)\nmov %rbp, _st+40(%rip)\nmov %rsi, _st+48(%rip)\nmov %rdi, _st+56(%rip)\n"
    "mov _st+72(%rip), %rsp\n"
    "pushfq\npopq _st+64(%rip)\ncld\nfninit\n"
    "pop %r15\npop %r14\npop %r13\npop %r12\npop %rbx\npop %rbp\nret\n");

static sigjmp_buf jb;
static void onsig(int s) { siglongjmp(jb, s); }

static int rdall(void* b, size_t n) {
    char* p = b;
    while (n) { ssize_t k = read(0, p, n); if (k <= 0) return 0; p += k; n -= k; }
    return 1;
}
static void wrall(const void* b, size_t n) {
    const char* p = b;
    while (n) { ssize_t k = write(1, p, n); if (k <= 0) exit(1); p += k; n -= k; }
}

int main(void) {
    void* mem = mmap((void*)(uintptr_t)T_MEM, T_MEMSZ, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_ANON | MAP_PRIVATE, -1, 0);
    // Rotate through fresh code slots; rewriting one address makes Rosetta slow down.
    const size_t ARENA = 64 << 20;
    uint8_t* arena = mmap(0, ARENA, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (mem == MAP_FAILED || arena == MAP_FAILED) { fprintf(stderr, "ref: mmap failed\n"); return 1; }
    size_t pos = 0;
    stack_t ss = {.ss_sp = malloc(1 << 16), .ss_size = 1 << 16};
    sigaltstack(&ss, 0);
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = onsig;
    sa.sa_flags = SA_ONSTACK | SA_NODEFER;
    sigaction(SIGSEGV, &sa, 0); sigaction(SIGBUS, &sa, 0); sigaction(SIGFPE, &sa, 0); sigaction(SIGILL, &sa, 0);
    static struct TCase tc;
    static struct TResult tr;
    while (rdall(&tc, sizeof tc)) {
        if (pos + 1024 > ARENA) {
            munmap(arena, ARENA);
            arena = mmap(0, ARENA, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_ANON | MAP_PRIVATE, -1, 0);
            pos = 0;
        }
        uint8_t* code = arena + pos;
        pos += (tc.len + 32 + 15) & ~15u;
        st.code = (uintptr_t)code;
        memcpy(mem, tc.mem, T_MEMSZ);
        memcpy(code, tc.code, tc.len);
        uint8_t* e = code + tc.len;
        // jmp *0(%rip); .quad native_exit
        e[0] = 0xFF; e[1] = 0x25; memset(e + 2, 0, 4);
        uint64_t x = (uintptr_t)native_exit;
        memcpy(e + 6, &x, 8);
        for (int i = 0; i < 8; i++) st.r[i] = tc.r[i];
        st.flags = (tc.flags & 0xCD5) | 0x202;
        st.fcw = tc.fcw;
        memset(&tr, 0, 40);
        int s = sigsetjmp(jb, 0);
        if (!s) {
            run_native();
            for (int i = 0; i < 8; i++) tr.r[i] = (uint32_t)st.r[i];
            tr.flags = (uint32_t)st.flags;
            memcpy(tr.mem, mem, T_MEMSZ);
        } else {
            tr.status = s;
            __asm__ volatile("cld; fninit");
        }
        wrall(&tr, sizeof tr);
    }
    return 0;
}
