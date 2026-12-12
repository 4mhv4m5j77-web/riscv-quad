// mnist_st.c - recognise 16 handwritten digits on one core.
//
// A 784-64-10 neural network in integer arithmetic, with 8-bit weights. The weights and the
// pictures are in generated/mnist_data.h, written by scripts/train_mnist.py.
//
// Prints a "pred=<digit>" line for each picture, then "msum=<8 hex digits>", a checksum of all
// the network's outputs and answers, then "MNIST-ST DONE". With -DPERF it also prints
// "perf cyc=<16 hex digits>", the clock cycles spent computing (not printing or checksumming).
#include "uart.h"
#include "generated/mnist_data.h"

// A write here ends a simulation.
#define SIM_EXIT_R (*(volatile unsigned int *)0xF0000108u)

#ifdef PERF
#include "cycles.h"
#endif

// One step of the FNV-1a hash.
static inline unsigned int fnv_byte(unsigned int h, unsigned char b)
{
    h ^= (unsigned int)b;
    h *= 16777619u;
    return h;
}

int main(void)
{
    unsigned char pred[MNIST_NUM_IMAGES];
    unsigned int msum = 2166136261u;
    unsigned int m, c, i, j;
#ifdef PERF
    unsigned long long perf_cyc = 0;
#endif

    for (m = 0; m < MNIST_NUM_IMAGES; m++) {
        const unsigned char *x = &mnist_images[m * MNIST_IN];
        unsigned char h[MNIST_HID];
        int y[MNIST_OUT];
        int acc1[MNIST_HID];
        int acc2[MNIST_OUT];
#ifdef PERF
        unsigned long long perf_t0 = rdcycle64_fenced();
#endif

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
        pred[m] = (unsigned char)best;
#ifdef PERF
        perf_cyc += rdcycle64_fenced() - perf_t0;
#endif

        // Checksum the outputs, lowest byte first.
        for (c = 0; c < MNIST_OUT; c++) {
            unsigned int uy = (unsigned int)y[c];
            msum = fnv_byte(msum, (unsigned char)(uy & 0xFFu));
            msum = fnv_byte(msum, (unsigned char)((uy >> 8) & 0xFFu));
            msum = fnv_byte(msum, (unsigned char)((uy >> 16) & 0xFFu));
            msum = fnv_byte(msum, (unsigned char)((uy >> 24) & 0xFFu));
        }

        uart_puts("pred=");
        uart_putc((char)('0' + pred[m]));
        uart_putc('\n');
    }

    // Then the answers.
    for (m = 0; m < MNIST_NUM_IMAGES; m++)
        msum = fnv_byte(msum, pred[m]);

    uart_puts("msum=");
    uart_puthex32(msum);
    uart_putc('\n');
    uart_puts("MNIST-ST DONE\n");
#ifdef PERF
    uart_puts("perf cyc=");
    uart_puthex32((unsigned int)(perf_cyc >> 32));
    uart_puthex32((unsigned int)perf_cyc);
    uart_putc('\n');
#endif

#ifndef BOARD
    SIM_EXIT_R = 0u;
#endif
    for (;;)
        ;
}
