// atomics_mt.c - test of the atomic instructions on four cores.
//
// All four cores run five phases:
//   1. A lock made with amoswap. Each core takes it 16 times to add 1 to a shared counter.
//   2. An lr.w/sc.w loop. Each core adds 1 to a shared word 16 times.
//   3. 28 cases in which one core writes between another core's lr.w and sc.w. If it writes the
//      same word, the sc.w must fail; if it writes others, the sc.w must succeed.
//   4. A core's own store or AMO between its lr.w and sc.w must make the sc.w fail; a load must
//      not. (RISC-V would allow either outcome. This is what this core is built to do.)
//   5. The other seven AMOs, each done by all four cores on one word.
// Then core 0 prints the results, which do not depend on timing.
//
// With -DBOARD it prints one more line, "obs", with timings and retry counts that vary from run
// to run. They are for information only.
//
// An lr.w and its sc.w are always in one asm block. Otherwise the compiler could put a store
// between them.
#include "bthread.h"
#include "uart.h"
#include <stdint.h>

// A write here ends a simulation.
#define SIM_EXIT_R (*(volatile unsigned int *)0xF0000108u)

#define LOCK_ITERS   16u
#define LRSC_ITERS   16u
#define N_CASES      28u
#define N_SHAPES     7u
#define ATTEMPT_CAP  64u

// ---- shared memory: 32 KiB, aligned to 8 KiB, so that the low 13 bits of an offset are also
// those of the address. The D-cache is two-way, with the bank in address bits [5:4] and the set
// in bits [12:6]: words that are 0x2000 apart compete for the same two lines.
//   0x0000   X, the word that a case of phase 3 is about; one line per case
//   0x1800   Y and Z, phase 4's words; one line each per core
//   0x1c00   everything else
//   0x2000   three more blocks of 0x2000, used to push X out of the D-cache. W's write times
//            are at 0x3e00.
#define ARENA_BYTES  0x8000u
static volatile uint32_t arena[ARENA_BYTES / 4u]
    __attribute__((section(".ddr_shared"), aligned(0x2000)));
#define AW(off)        (arena[(off) / 4u])
#define AP(off)        (&arena[(off) / 4u])
#define X_OFF(c)       (0x10u * (c))
#define Y_OFF(h)       (0x1800u + 0x10u * (h))
#define Z_OFF(h)       (0x1A00u + 0x10u * (h))
#define CTL_LOCK       0x1C00u
#define CTL_OWNER      0x1C10u
#define CTL_COUNT      0x1C20u
#define CTL_LRSC       0x1C30u
#define CTL_ARRIVED    0x1C40u
#define CTL_READY      0x1C50u
#define CTL_FLAG       0x1C60u
#define CTL_DONECASE   0x1C70u
#define CTL_VIOL(h)    (0x1D00u + 0x10u * (h))   // phase 1: times the lock failed
#define CTL_WVIOL(h)   (0x1D40u + 0x10u * (h))   // phase 3: results that should be impossible
#define CTL_SCFAIL(h)  (0x1D80u + 0x10u * (h))   // obs: failed sc.w in phase 2
#define CTL_SPIN(h)    (0x1DC0u + 0x10u * (h))   // obs: failed tries for the lock
#define CTL_RETRY(h)   (0x1E00u + 0x10u * (h))   // phase 3: attempts repeated
#define CTL_OK(s)      (0x1E40u + 0x10u * (s))   // phase 3: cases passed, per kind of write
#define CTL_OWNRES(h)  (0x1EC0u + 0x10u * (h))   // phase 4: result bits
#define CTL_GATEW      0x1F00u                   // phase 3: when W may write, see there
#define CTL_LIVE(h)    (0x1F10u + 0x10u * (h))   // obs: 1 if the instruction counters work
#define CTL_AMO(op)    (0x1F50u + 0x10u * (op))  // phase 5: the words
#define N_AMO_OPS      7u
#define CTL_DUMMY(h)   (0x1C80u + 0x10u * (h))   // phase 3: W's trial run writes here
#define CTL_WLAT(h)    (0x3E00u + 0x40u * (h))   // obs: shortest and longest write time, per kind

#define GATE_MARGIN    64u                       // instructions, see phase 3

// The number of instructions core h has completed, readable by every core. The reference model
// does not have these counters; run on its own, it reads 0.
#define CC(h)          (*(volatile uint32_t *)(0xF0000110u + 4u * (h)))

// ---- the atomic instructions
static inline uint32_t amoswap_aq(volatile uint32_t *p, uint32_t v)
{
    uint32_t r;
    __asm__ volatile("amoswap.w.aq %0, %2, (%1)" : "=&r"(r) : "r"(p), "r"(v) : "memory");
    return r;
}
static inline void amoswap_rl(volatile uint32_t *p, uint32_t v)
{
    uint32_t r;
    __asm__ volatile("amoswap.w.rl %0, %2, (%1)" : "=&r"(r) : "r"(p), "r"(v) : "memory");
    (void)r;
}
static inline uint32_t amoadd(volatile uint32_t *p, uint32_t v)
{
    uint32_t r;
    __asm__ volatile("amoadd.w %0, %2, (%1)" : "=&r"(r) : "r"(p), "r"(v) : "memory");
    return r;
}
#define AMO_OP(name, mnemonic) \
static inline uint32_t name(volatile uint32_t *p, uint32_t v) \
{ \
    uint32_t r; \
    __asm__ volatile(mnemonic " %0, %2, (%1)" : "=&r"(r) : "r"(p), "r"(v) : "memory"); \
    return r; \
}
AMO_OP(amoxor,  "amoxor.w")
AMO_OP(amoor,   "amoor.w")
AMO_OP(amoand,  "amoand.w")
AMO_OP(amomin,  "amomin.w")
AMO_OP(amomax,  "amomax.w")
AMO_OP(amominu, "amominu.w")
AMO_OP(amomaxu, "amomaxu.w")
// Two writes that also measure their own time in clock cycles. There is nothing but the write
// between the two counter reads.
static inline void store_lat(volatile uint32_t *p, uint32_t v, uint32_t *lat)
{
    uint32_t c0, c1;
    __asm__ volatile("csrr %0, mcycle\n\tsw %3, 0(%2)\n\tcsrr %1, mcycle"
                     : "=&r"(c0), "=&r"(c1) : "r"(p), "r"(v) : "memory");
    *lat = c1 - c0;
}
static inline uint32_t amoswap_lat(volatile uint32_t *p, uint32_t v, uint32_t *lat)
{
    uint32_t r, c0, c1;
    __asm__ volatile("csrr %1, mcycle\n\tamoswap.w %0, %4, (%3)\n\tcsrr %2, mcycle"
                     : "=&r"(r), "=&r"(c0), "=&r"(c1) : "r"(p), "r"(v) : "memory");
    *lat = c1 - c0;
    return r;
}
// phase 2: try to add 1. Returns what sc.w returned; 0 means it worked.
static inline uint32_t lrsc_inc(volatile uint32_t *p)
{
    uint32_t v, r;
    __asm__ volatile("lr.w %0, (%2)\n\taddi %0, %0, 1\n\tsc.w %1, %0, (%2)"
                     : "=&r"(v), "=&r"(r) : "r"(p) : "memory");
    return r;
}
// phase 3, core L: announce the attempt, lr.w X, wait for the go-ahead, sc.w X.
static inline void publish_lr_wait_sc(volatile uint32_t *ready, uint32_t e,
                                      volatile uint32_t *x, volatile uint32_t *flag,
                                      uint32_t vl, uint32_t *v_out, uint32_t *r_out)
{
    uint32_t v, r, t;
    __asm__ volatile("sw %[e], 0(%[ready])\n\t"
                     "lr.w %[v], (%[x])\n\t"
                     "1:\n\t"
                     "lw %[t], 0(%[flag])\n\t"
                     "bne %[t], %[e], 1b\n\t"
                     "sc.w %[r], %[vl], (%[x])"
                     : [v] "=&r"(v), [r] "=&r"(r), [t] "=&r"(t)
                     : [ready] "r"(ready), [e] "r"(e), [x] "r"(x), [flag] "r"(flag), [vl] "r"(vl)
                     : "memory");
    *v_out = v;
    *r_out = r;
}
// phase 3, core W writing with an sc.w of its own. In the second one, X is pushed out of the
// D-cache between W's lr.w and sc.w.
static inline uint32_t lr_sc_hit(volatile uint32_t *x, uint32_t vb, uint32_t *lat)
{
    uint32_t v, r, t0, t1;
    __asm__ volatile("lr.w %0, (%4)\n\t"
                     "csrr %2, mcycle\n\t"
                     "sc.w %1, %5, (%4)\n\t"
                     "csrr %3, mcycle"
                     : "=&r"(v), "=&r"(r), "=&r"(t0), "=&r"(t1) : "r"(x), "r"(vb) : "memory");
    *lat = t1 - t0;
    return r;
}
static inline uint32_t lr_evict_sc(volatile uint32_t *x, uint32_t vb, uint32_t *lat)
{
    volatile uint32_t *t1 = x + 0x800u, *t2 = x + 0x1000u, *t3 = x + 0x1800u;
    uint32_t v, r, t, c0, c1;
    __asm__ volatile("lr.w %0, (%5)\n\t"
                     "lw %2, 0(%7)\n\t"
                     "lw %2, 0(%8)\n\t"
                     "lw %2, 0(%9)\n\t"
                     "csrr %3, mcycle\n\t"
                     "sc.w %1, %6, (%5)\n\t"
                     "csrr %4, mcycle"
                     : "=&r"(v), "=&r"(r), "=&r"(t), "=&r"(c0), "=&r"(c1)
                     : "r"(x), "r"(vb), "r"(t1), "r"(t2), "r"(t3) : "memory");
    *lat = c1 - c0;
    return r;
}
// push X out of the D-cache
static inline void evict_x(volatile uint32_t *x)
{
    volatile uint32_t *t1 = x + 0x800u, *t2 = x + 0x1000u, *t3 = x + 0x1800u;
    uint32_t t;
    __asm__ volatile("lw %0, 0(%1)\n\tlw %0, 0(%2)\n\tlw %0, 0(%3)"
                     : "=&r"(t) : "r"(t1), "r"(t2), "r"(t3) : "memory");
}
// phase 3, core W writing words other than X: three that push X out of the D-cache, and one in
// the same bank but another set. None of them may break L's reservation; one would if the cache
// compared too few address bits.
static inline void control_writes(volatile uint32_t *x, uint32_t vb)
{
    volatile uint32_t *t1 = x + 0x800u, *t2 = x + 0x1000u, *t3 = x + 0x1800u, *o = x + 0x400u;
    __asm__ volatile("sw %0, 0(%1)\n\tsw %0, 0(%2)\n\tsw %0, 0(%3)\n\tsw %0, 0(%4)"
                     : : "r"(vb), "r"(t1), "r"(t2), "r"(t3), "r"(o) : "memory");
}
// phase 4: a store, an AMO or a load of Z between lr.w and sc.w of Y
static inline uint32_t own_store_sc(volatile uint32_t *y, volatile uint32_t *z, uint32_t vl)
{
    uint32_t v, r, one = 1u;
    __asm__ volatile("lr.w %0, (%2)\n\tsw %4, 0(%3)\n\tsc.w %1, %5, (%2)"
                     : "=&r"(v), "=&r"(r) : "r"(y), "r"(z), "r"(one), "r"(vl) : "memory");
    return r;
}
static inline uint32_t own_amo_sc(volatile uint32_t *y, volatile uint32_t *z, uint32_t vl)
{
    uint32_t v, r, t, one = 1u;
    __asm__ volatile("lr.w %0, (%3)\n\tamoadd.w %2, %5, (%4)\n\tsc.w %1, %6, (%3)"
                     : "=&r"(v), "=&r"(r), "=&r"(t) : "r"(y), "r"(z), "r"(one), "r"(vl) : "memory");
    return r;
}
static inline uint32_t own_load_sc(volatile uint32_t *y, volatile uint32_t *z, uint32_t vl)
{
    uint32_t v, r, t;
    __asm__ volatile("lr.w %0, (%3)\n\tlw %2, 0(%4)\n\tsc.w %1, %5, (%3)"
                     : "=&r"(v), "=&r"(r), "=&r"(t) : "r"(y), "r"(z), "r"(vl) : "memory");
    return r;
}

// Wait until all four cores have got here; k counts the calls.
static void barrier(uint32_t k)
{
    amoadd(AP(CTL_ARRIVED), 1u);
    while (AW(CTL_ARRIVED) < BTHREAD_NUM_HARTS * k)
        ;
}

static void atomics_worker(int hartid)
{
    const uint32_t h = (uint32_t)hartid;
    uint32_t i, k = 0;

    // ---- phase 1: the holder writes its name in CTL_OWNER, where no other core may be
    {
        uint32_t viol = 0, spins = 0;
        for (i = 0; i < LOCK_ITERS; i++) {
            while (amoswap_aq(AP(CTL_LOCK), 1u) != 0u)
                spins++;
            if (AW(CTL_OWNER) != 0u) viol++;
            AW(CTL_OWNER) = h + 1u;
            AW(CTL_COUNT) = AW(CTL_COUNT) + 1u;
            if (AW(CTL_OWNER) != h + 1u) viol++;
            AW(CTL_OWNER) = 0u;
            amoswap_rl(AP(CTL_LOCK), 0u);
        }
        AW(CTL_VIOL(h)) = viol;
        AW(CTL_SPIN(h)) = spins;
    }
    barrier(++k);

    // ---- phase 2
    {
        uint32_t fails = 0;
        for (i = 0; i < LRSC_ITERS; i++)
            while (lrsc_inc(AP(CTL_LRSC)) != 0u)
                fails++;
        AW(CTL_SCFAIL(h)) = fails;
    }
    barrier(++k);

    // ---- phase 3: in each case core L does lr.w and sc.w on X, and core W writes in between.
    // There are seven kinds of write (shape_name), each with every core as L once. "miss" means
    // that X is pushed out of the D-cache first.
    //
    // L announces the attempt in CTL_READY, does its lr.w, and waits for CTL_FLAG. W waits for
    // CTL_READY, writes, and sets CTL_FLAG. But W must not write before L's lr.w. So L first
    // puts its own instruction count plus GATE_MARGIN in CTL_GATEW, and W does not write until
    // L's count is that high. L's lr.w is only a few instructions away, so by then L is past it
    // and waiting. The model on its own has no such count, but there the cores take turns one
    // instruction at a time, and L's lr.w comes first anyway.
    //
    // If W's write came first after all, L sees it in what lr.w read, and tries again.
    {
        uint32_t c, retries = 0, wviol = 0, live;
        uint32_t smin[6], smax[6];
        for (c = 0; c < 6u; c++) { smin[c] = 0xffffffffu; smax[c] = 0u; }
        {   // do the instruction counters work?
            uint32_t a = CC(h), b;
            __asm__ volatile("nop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop\n\tnop" ::: "memory");
            b = CC(h);
            live = (b != a) ? 1u : 0u;
            AW(CTL_LIVE(h)) = live;
        }
        for (c = 0; c < N_CASES; c++) {
            const uint32_t L = c & 3u, s = c >> 2;
            const uint32_t W = (L + 1u + (s % 3u)) & 3u;
            volatile uint32_t *x = AP(X_OFF(c));
            const uint32_t v0 = 0x5a5a0000u | c;
            const uint32_t vl = 0xa0000000u | L;
            if (h == L) {
                uint32_t e, ok = 0;
                for (e = 1; e <= ATTEMPT_CAP; e++) {
                    const uint32_t tag = (c << 8) | e;          // names this attempt
                    const uint32_t vb = 0xb0000000u | (W << 8) | e;
                    uint32_t v, r;
                    AW(CTL_GATEW) = CC(L) + GATE_MARGIN;
                    *x = v0;
                    publish_lr_wait_sc(AP(CTL_READY), tag, x, AP(CTL_FLAG), vl, &v, &r);
                    if (v == v0) {                              // the lr.w came first
                        if (s == 6u) ok = (r == 0u && *x == vl) ? 1u : 0u;
                        else         ok = (r == 1u && *x == vb) ? 1u : 0u;
                        break;
                    }
                    // W's write came first. Then lr.w must have read W's value, and nothing
                    // has happened since to make the sc.w fail.
                    if (v != vb) wviol++;
                    if (r != 0u || *x != vl) wviol++;
                    retries++;
                }
                AW(CTL_OK(s)) = AW(CTL_OK(s)) + ok;
                AW(CTL_DONECASE) = c + 1u;
            } else if (h == W) {
                uint32_t want = (c << 8) | 1u;
                for (;;) {
                    uint32_t r;
                    while ((r = AW(CTL_READY)) != want && AW(CTL_DONECASE) != c + 1u)
                        ;
                    if (AW(CTL_DONECASE) == c + 1u) break;
                    if (live) {                                 // wait for L's lr.w
                        const uint32_t g = AW(CTL_GATEW);
                        while ((int32_t)(CC(L) - g) < 0)
                            ;
                    }
                    {
                        const uint32_t e = r & 0xffu;
                        const uint32_t vb = 0xb0000000u | (W << 8) | e;
                        // Do it twice, first on a word nobody uses. That brings the code into
                        // the I-cache, so that fetching it is not part of the time for X.
                        volatile uint32_t *d = AP(CTL_DUMMY(h));
                        uint32_t lat = 0, pass;
                        if (s == 3u || s == 4u) evict_x(x);
                        for (pass = 0; pass < 2u; pass++) {
                            volatile uint32_t *t = pass ? x : d;
                            if (s == 0u || s == 3u) {                       // store
                                store_lat(t, vb, &lat);
                            } else if (s == 1u || s == 4u) {                // AMO
                                if (amoswap_lat(t, vb, &lat) != v0 && pass) wviol++;
                            } else if (s == 2u) {                           // sc.w
                                if (lr_sc_hit(t, vb, &lat) != 0u && pass) wviol++;
                            } else if (s == 5u) {                           // sc.w miss
                                if (lr_evict_sc(t, vb, &lat) != 0u && pass) wviol++;
                            }
                        }
                        if (s < 6u) {
                            if (lat < smin[s]) smin[s] = lat;
                            if (lat > smax[s]) smax[s] = lat;
                        } else {                                            // other words
                            control_writes(x, vb);
                        }
                    }
                    AW(CTL_FLAG) = r;
                    want = r + 1u;
                }
            }
            barrier(++k);
        }
        AW(CTL_RETRY(h)) = retries;
        AW(CTL_WVIOL(h)) = wviol;
        for (c = 0; c < 6u; c++) { AW(CTL_WLAT(h) + 4u * c) = smin[c]; AW(CTL_WLAT(h) + 24u + 4u * c) = smax[c]; }
    }

    // ---- phase 4
    {
        volatile uint32_t *y = AP(Y_OFF(h)), *z = AP(Z_OFF(h));
        const uint32_t v0 = 0x5a5a1000u | h, vl = 0xa0001000u | h;
        uint32_t r, res = 0;
        *y = v0; r = own_store_sc(y, z, vl);
        if (r == 1u && *y == v0) res |= 1u;
        *y = v0; r = own_amo_sc(y, z, vl);
        if (r == 1u && *y == v0) res |= 2u;
        *y = v0; r = own_load_sc(y, z, vl);
        if (r == 0u && *y == vl) res |= 4u;
        AW(CTL_OWNRES(h)) = res;
    }
    barrier(++k);

    // ---- phase 5: the result does not depend on which core comes first. The four numbers are
    // chosen so that each operation, and plain addition, gives a different result.
    {
        const uint32_t kv = (h == 0u) ? 0x8000f713u : (h == 1u) ? 0x7000fb25u : (h == 2u) ? 0xc000fd49u : 0x3000fe81u;
        (void)amoxor (AP(CTL_AMO(0)), kv);
        (void)amoor  (AP(CTL_AMO(1)), kv);
        (void)amoand (AP(CTL_AMO(2)), kv);
        (void)amomin (AP(CTL_AMO(3)), kv);
        (void)amomax (AP(CTL_AMO(4)), kv);
        (void)amominu(AP(CTL_AMO(5)), kv);
        (void)amomaxu(AP(CTL_AMO(6)), kv);
    }
    barrier(++k);
}

static const char *const shape_name[N_SHAPES] = {
    "store-hit", "amo-hit", "sc-hit", "store-miss", "amo-miss", "sc-miss", "write-ctl"};
static const char *const amo_name[N_AMO_OPS] = {"xor", "or", "and", "min", "max", "minu", "maxu"};

int main(void)
{
    uint32_t h, s, k, viol = 0, wviol = 0, retry = 0, gate = 0, own[3] = {0u, 0u, 0u};

    AW(CTL_AMO(2)) = 0xffffffffu;                   // start values for and, minu;
    AW(CTL_AMO(5)) = 0xffffffffu;                   // the others start at 0
    bthread_run(atomics_worker);

    for (h = 0; h < BTHREAD_NUM_HARTS; h++) {
        viol  += AW(CTL_VIOL(h));
        wviol += AW(CTL_WVIOL(h));
        retry += AW(CTL_RETRY(h));
        gate  += AW(CTL_LIVE(h));
        for (k = 0; k < 3u; k++)
            own[k] += (AW(CTL_OWNRES(h)) >> k) & 1u;
    }
    // ---- the results
    uart_puts("lock count=");  uart_puthex32(AW(CTL_COUNT));
    uart_puts(" viol=");       uart_puthex32(viol);        uart_putc('\n');
    uart_puts("lrsc count=");  uart_puthex32(AW(CTL_LRSC)); uart_putc('\n');
    uart_puts("dir");
    for (s = 0; s < N_SHAPES; s++) {
        uart_putc(' '); uart_puts(shape_name[s]); uart_putc('=');
        uart_puthex32(AW(CTL_OK(s)));
    }
    uart_puts(" wviol=");      uart_puthex32(wviol);
    uart_puts(" retry=");      uart_puthex32(retry);       uart_putc('\n');
    uart_puts("own store=");   uart_puthex32(own[0]);
    uart_puts(" amo=");        uart_puthex32(own[1]);
    uart_puts(" ctl=");        uart_puthex32(own[2]);      uart_putc('\n');
    uart_puts("amo");
    for (k = 0; k < N_AMO_OPS; k++) {
        uart_putc(' '); uart_puts(amo_name[k]); uart_putc('=');
        uart_puthex32(AW(CTL_AMO(k)));
    }
    uart_putc('\n');
    uart_puts("ATOMICS-MT DONE\n");
#ifdef BOARD
    // ---- for information
    uart_puts("obs scfail=");
    for (h = 0; h < BTHREAD_NUM_HARTS; h++) { if (h) uart_putc(','); uart_puthex32(AW(CTL_SCFAIL(h))); }
    uart_puts(" lockspin=");
    for (h = 0; h < BTHREAD_NUM_HARTS; h++) { if (h) uart_putc(','); uart_puthex32(AW(CTL_SPIN(h))); }
    uart_puts(" gate=");       uart_puthex32(gate);
    {   // shortest and longest write time, per kind of write
        static const char *const lat_name[6] = {"sh", "ah", "sch", "sm", "am", "scm"};
        uart_puts(" wlat");
        for (s = 0; s < 6u; s++) {
            uint32_t mn = 0xffffffffu, mx = 0;
            for (h = 0; h < BTHREAD_NUM_HARTS; h++) {
                if (AW(CTL_WLAT(h) + 4u * s) < mn)        mn = AW(CTL_WLAT(h) + 4u * s);
                if (AW(CTL_WLAT(h) + 24u + 4u * s) > mx)  mx = AW(CTL_WLAT(h) + 24u + 4u * s);
            }
            uart_putc(' '); uart_puts(lat_name[s]); uart_putc('=');
            uart_puthex32(mn); uart_puts(".."); uart_puthex32(mx);
        }
    }
    uart_putc('\n');
#endif
    SIM_EXIT_R = 0u;
    for (;;)
        ;
}
