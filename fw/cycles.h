// cycles.h - read the cycle counter. This core has only the machine-mode counters mcycle and
// mcycleh, not the user-mode cycle and cycleh.
#ifndef FW_CYCLES_H
#define FW_CYCLES_H

static inline unsigned int rdcycle(void)
{
    unsigned int c;
    __asm__ volatile("csrr %0, mcycle" : "=r"(c));
    return c;
}

static inline unsigned int rdcycleh(void)
{
    unsigned int c;
    __asm__ volatile("csrr %0, mcycleh" : "=r"(c));
    return c;
}

// The high half is read twice, in case the low half wraps around in between.
static inline unsigned long long rdcycle64(void)
{
    unsigned int hi, lo, hi2;
    do {
        hi  = rdcycleh();
        lo  = rdcycle();
        hi2 = rdcycleh();
    } while (hi != hi2);
    return ((unsigned long long)hi << 32) | lo;
}

// For timing a piece of code: the compiler may not move memory accesses across this read.
static inline unsigned long long rdcycle64_fenced(void)
{
    unsigned long long t;
    __asm__ volatile("" ::: "memory");
    t = rdcycle64();
    __asm__ volatile("" ::: "memory");
    return t;
}

#endif
