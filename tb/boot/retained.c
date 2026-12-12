// Run from boot RAM twice. The result slots are cleared by crt0 on each start.
#include "bthread.h"
#include <stdint.h>

static volatile unsigned results[4];
static void worker(int hart) {
    if (hart)
        for (unsigned i = 0; i < 2000; ++i) __asm__ volatile("nop");
    results[hart] = 1;
}

int main(void) {
    bthread_run(worker);
    unsigned ok = results[0] & results[1] & results[2] & results[3];
    // Evict both lines of bthread's control block so the next run sees the old done marks in DDR.
    for (unsigned i = 0; i < 64; i += 4) {
        (void)*(volatile unsigned *)(0x40002000 + i);
        (void)*(volatile unsigned *)(0x40004000 + i);
    }
    *(volatile unsigned *)0xf0000108 = ok ? 0 : 1;
    for (;;) {}
}
