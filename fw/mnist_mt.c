// mnist_mt.c - recognise 16 handwritten digits on four cores.
//
// The same network, pictures and output as mnist_st.c, except for the last line, "MNIST-MT
// DONE". Each core takes four pictures and puts its results in shared memory; core 0 waits for
// all of them and prints. The msum line must come out the same as in mnist_st.c.
//
// With -DPERF it also prints "perf cyc=<16 hex digits>", the clock cycles from starting the
// cores until the last one is done.
#include "bthread.h"
#include "uart.h"
#include "generated/mnist_data.h"

#if (MNIST_NUM_IMAGES % BTHREAD_NUM_HARTS) != 0
#error "mnist-mt block sharding requires MNIST_NUM_IMAGES divisible by BTHREAD_NUM_HARTS"
#endif
#define IMAGES_PER_HART (MNIST_NUM_IMAGES / BTHREAD_NUM_HARTS)

// A write here ends a simulation.
#define SIM_EXIT_R (*(volatile unsigned int *)0xF0000108u)

#ifdef PERF
#include "cycles.h"
#endif

// Results: the ten outputs and the answer for each picture. volatile, so that the compiler
// really stores them and reads them back.
volatile int y_shared[MNIST_NUM_IMAGES][MNIST_OUT]
    __attribute__((section(".ddr_shared")));
volatile unsigned char pred_shared[MNIST_NUM_IMAGES]
    __attribute__((section(".ddr_shared")));

// One step of the FNV-1a hash.
static inline unsigned int fnv_byte(unsigned int h, unsigned char b)
{
    h ^= (unsigned int)b;
    h *= 16777619u;
    return h;
}

// Recognise picture m. The same code as in mnist_st.c.
static void infer_image(unsigned int m)
{
    const unsigned char *x = &mnist_images[m * MNIST_IN];
    unsigned char h[MNIST_HID];
    int acc1[MNIST_HID];
    int acc2[MNIST_OUT];
    int y[MNIST_OUT];
    unsigned int i, j, c;

    // Hidden layer. The outer loop is over the inputs, so that W1 is read in memory order.
    for (j = 0; j < MNIST_HID; j++)
        acc1[j] = 0;
    for (i = 0; i < MNIST_IN; i++) {
        int xi = (int)x[i];
        const signed char *w1row = &W1[i * MNIST_HID];
        for (j = 0; j < MNIST_HID; j++)
            acc1[j] += xi * (int)w1row[j];
    }
    for (j = 0; j < MNIST_HID; j++) {
        // negative becomes 0, then scale to 0..255: times M1 / 2^S1, rounded
        int z1 = acc1[j] + b1_fold[j];
        unsigned int h_pre = (z1 <= 0) ? 0u : (unsigned int)z1;
        unsigned long long t = (unsigned long long)h_pre * (unsigned long long)MNIST_M1
                              + (1ull << (MNIST_S1 - 1));
        t >>= MNIST_S1;
        h[j] = (unsigned char)(t > 255u ? 255u : t);
    }

    // Output layer, not scaled.
    for (c = 0; c < MNIST_OUT; c++)
        acc2[c] = 0;
    for (j = 0; j < MNIST_HID; j++) {
        int hj = (int)h[j];
        const signed char *w2row = &W2[j * MNIST_OUT];
        for (c = 0; c < MNIST_OUT; c++)
            acc2[c] += hj * (int)w2row[c];
    }
    for (c = 0; c < MNIST_OUT; c++)
        y[c] = acc2[c] + b2[c];

    // The answer is the largest output; the first one wins a tie.
    unsigned int best = 0;
    for (c = 1; c < MNIST_OUT; c++)
        if (y[c] > y[best]) best = c;

    for (c = 0; c < MNIST_OUT; c++)
        y_shared[m][c] = y[c];
    pred_shared[m] = (unsigned char)best;
}

static void mnist_mt_worker(int hartid)
{
    unsigned int base = (unsigned int)hartid * IMAGES_PER_HART;
    unsigned int m;
    for (m = base; m < base + IMAGES_PER_HART; m++)
        infer_image(m);
}

int main(void)
{
    unsigned int m, c;
#ifdef PERF
    unsigned long long perf_t0, perf_cyc;
#endif

#ifdef PERF
    perf_t0 = rdcycle64_fenced();
#endif
    bthread_run(mnist_mt_worker);
#ifdef PERF
    perf_cyc = rdcycle64_fenced() - perf_t0;
#endif

    // Checksum all the outputs, lowest byte first, then all the answers.
    unsigned int msum = 2166136261u;
    for (m = 0; m < MNIST_NUM_IMAGES; m++) {
        for (c = 0; c < MNIST_OUT; c++) {
            unsigned int uy = (unsigned int)y_shared[m][c];
            msum = fnv_byte(msum, (unsigned char)(uy & 0xFFu));
            msum = fnv_byte(msum, (unsigned char)((uy >> 8) & 0xFFu));
            msum = fnv_byte(msum, (unsigned char)((uy >> 16) & 0xFFu));
            msum = fnv_byte(msum, (unsigned char)((uy >> 24) & 0xFFu));
        }
    }
    for (m = 0; m < MNIST_NUM_IMAGES; m++)
        msum = fnv_byte(msum, pred_shared[m]);

    for (m = 0; m < MNIST_NUM_IMAGES; m++) {
        uart_puts("pred=");
        uart_putc((char)('0' + pred_shared[m]));
        uart_putc('\n');
    }
    uart_puts("msum=");
    uart_puthex32(msum);
    uart_putc('\n');
    uart_puts("MNIST-MT DONE\n");
#ifdef PERF
    uart_puts("perf cyc=");
    uart_puthex32((unsigned int)(perf_cyc >> 32));
    uart_puthex32((unsigned int)perf_cyc);
    uart_putc('\n');
#endif

    SIM_EXIT_R = 0u;
    for (;;)
        ;
}
