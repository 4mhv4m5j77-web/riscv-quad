// bthread.c - run one function on all four cores and wait for them to finish.
//
// Cores 1 to 3 wait in the startup code (crt0.S, or crt0_app.S for a loaded program) for a software
// interrupt, then jump to __boot_entry with their hart id in a0.
//
// No fences are needed: each core has at most one memory request outstanding and all four share
// one data cache, so memory operations are already seen in program order.
#include "bthread.h"
#include <stdint.h>

// Core h's software interrupt request.
#define MSIP(h) (*(volatile uint32_t *)(0xF0000300u + 4u * (h)))

// Defined in the linker script.
extern volatile uint32_t __boot_entry;

// done[h] is 1 when core h has finished. done[0] is not used.
struct bthread_ctrl {
    void (*volatile worker_fn)(int);
    volatile uint32_t done[BTHREAD_NUM_HARTS];
};
struct bthread_ctrl __bthread_ctrl __attribute__((section(".ddr_shared")));

// Where cores 1 to 3 start. They get here by a jump, not a call, so this must not return.
static void __attribute__((noreturn)) bthread_worker_entry(int hartid)
{
    __bthread_ctrl.worker_fn(hartid);
    __bthread_ctrl.done[hartid] = 1u;
    for (;;)
        __asm__ volatile("wfi");
}

void bthread_run(void (*fn)(int hartid))
{
    // Everything must be in place before the other cores start. A reset does not clear memory, so
    // done[] can hold the ones of an earlier run.
    __bthread_ctrl.worker_fn = fn;
    __boot_entry = (uint32_t)(uintptr_t)&bthread_worker_entry;
    for (int h = 1; h < BTHREAD_NUM_HARTS; h++)
        __bthread_ctrl.done[h] = 0u;
    for (unsigned h = 1; h < BTHREAD_NUM_HARTS; h++)
        MSIP(h) = 1u;

    fn(0);

    // A core sets its done[] after storing its results, so they are visible from here on.
    for (int h = 1; h < BTHREAD_NUM_HARTS; h++)
        while (__bthread_ctrl.done[h] == 0u)
            ;
}
