// Wire format shared between the arm64 test driver and the x86_64 reference helper.
#pragma once
#include <stdint.h>

#define T_MEM 0x10000000u   // data window
#define T_MEMSZ 0x1000u
#define T_CODE 0x20000000u  // code location (same in both so nothing depends on it, but keep it tidy)
#define T_MAXCODE 512

struct TCase {
    uint32_t r[8];
    uint32_t flags;
    uint32_t len;
    uint32_t fcw;
    uint32_t pad;
    uint8_t code[T_MAXCODE];
    uint8_t mem[T_MEMSZ];
};

struct TResult {
    uint32_t r[8];
    uint32_t flags;
    uint32_t status;  // 0 ok, else signal
    uint8_t mem[T_MEMSZ];
};
