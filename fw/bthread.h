// bthread.h - run one function on all four cores and wait for them to finish.
#ifndef FW_BTHREAD_H
#define FW_BTHREAD_H

#define BTHREAD_NUM_HARTS 4

// Run fn(hart id) on every core; return when all have finished. Call it on core 0, and only
// once: cores 1 to 3 do not go back to waiting, so a second call would run fn on core 0 only.
void bthread_run(void (*fn)(int hartid));

#endif
