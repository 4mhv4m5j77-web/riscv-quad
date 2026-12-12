// latency.c - measure how many clock cycles instructions take. docs/performance.md shows the results.
//
// Runs each instruction 64 times in a row, twice, and times the second time, when the code is in the I-cache and the
// data in the D-cache. Core 0 does it alone; the other three run an empty loop, which does not touch the rings.
#include "bthread.h"
#include "uart.h"

#define SIM_EXIT (*(volatile unsigned int *)0xF0000108u)

static unsigned int data[16] __attribute__((aligned(64))); // one 16-byte line in each of the four banks

// Print the average time of `code`, which may use a0 and a1 (inputs) and t0 (scratch), in tenths of a cycle.
#define TIME(name, code, in0, in1)                                                                     \
    do {                                                                                               \
        register unsigned int x __asm__("a0") = (unsigned int)(in0);                                   \
        register unsigned int y __asm__("a1") = (unsigned int)(in1);                                   \
        unsigned int start, end, n, tenths = 0;                                                        \
        volatile unsigned int pass; /* volatile, or the compiler makes two copies of the code */       \
        for (pass = 0; pass < 2; pass++) {                                                             \
            __asm__ volatile("csrr %0, mcycle\n .rept 64\n" code "\n .endr\n csrr %1, mcycle"          \
                             : "=&r"(start), "=&r"(end) : "r"(x), "r"(y) : "t0", "memory");            \
            n = end - start - 1;                                                                       \
            tenths = (n * 10 + 32) / 64;                                                               \
        }                                                                                              \
        uart_printf("%s %d.%d\n", name, (int)(tenths / 10), (int)(tenths % 10));                       \
    } while (0)

static void measure(int core)
{
    while (core != 0)
        ;
    TIME("add", "add t0, a0, a1", 1, 2);
    TIME("mul by 0", "mul t0, a0, a1", 12345, 0);
    TIME("mul by 0x12345678", "mul t0, a0, a1", 12345, 0x12345678);
    TIME("div", "div t0, a0, a1", 12345, 3);
    TIME("jump", "j 1f\n1:", 0, 0);
    TIME("branch, taken", "beq a0, a1, 1f\n1:", 0, 0);
    TIME("branch, not taken", "bne a0, a1, 1f\n1:", 0, 0);
    TIME("load, bank 0", "lw t0, 0(a0)", &data[0], 0);
    TIME("load, bank 1", "lw t0, 0(a0)", &data[4], 0);
    TIME("load, bank 2", "lw t0, 0(a0)", &data[8], 0);
    TIME("load, bank 3", "lw t0, 0(a0)", &data[12], 0);
    TIME("load, bank 0, and use it", "lw t0, 0(a0)\n add t0, t0, t0", &data[0], 0);
    TIME("store, bank 0", "sw a1, 0(a0)", &data[0], 0);
    TIME("store, bank 1", "sw a1, 0(a0)", &data[4], 0);
    TIME("store, bank 2", "sw a1, 0(a0)", &data[8], 0);
    TIME("store, bank 3", "sw a1, 0(a0)", &data[12], 0);
    TIME("amoadd.w, bank 0", "amoadd.w t0, a1, (a0)", &data[0], 0);
    TIME("amoadd.w, bank 2", "amoadd.w t0, a1, (a0)", &data[8], 0);
    TIME("device read", "lw t0, 0(a0)", 0xF0000104u, 0);
    SIM_EXIT = 0;
}

int main(void)
{
    bthread_run(measure);
    for (;;)
        ;
}
