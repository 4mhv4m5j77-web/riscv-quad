// evict.c - empty the D-cache by reading a block of other addresses (a "span").
//
// The chip has no cache-flush instruction, and instruction fetches do not look in the D-cache.
// So before a loaded program can run, the loader must get it out of the D-cache and into DDR3.
// The cache is two-way with LRU replacement, so reading two new lines in a set pushes out both
// old ones. Other cores may use the cache meanwhile: a line that nobody uses either goes at
// the first read or is the least recently used one after it, and then goes at the next miss.
//
// The four-core chip's D-cache is four banks of 4 KiB, and 16 KiB of consecutive addresses holds
// two lines for every set of every bank: build with -DEVICT_BANKED for it. Without it the span is
// 4 KiB, enough for the one-core chip's single bank.
#include "evict.h"

#define ARENA_LO  0x40000000u
#define ARENA_HI  0x42000000u   /* 32 MiB, the size of the simulated DDR3 */
#ifdef EVICT_BANKED
#define SPAN_SIZE 0x4000u
#else
#define SPAN_SIZE 0x1000u
#endif
#define SPAN_WORDS (SPAN_SIZE / 4u)

unsigned int evict_span_step(unsigned int base, unsigned int *cursor,
                             unsigned int words)
{
    volatile unsigned int *p = (volatile unsigned int *)base;
    unsigned int i = *cursor, end = i + words, sink = 0;
    if (end > SPAN_WORDS) end = SPAN_WORDS;
    while (i < end) {
        sink += p[i];
        i++;
    }
    (void)sink;
    *cursor = i;
    return i >= SPAN_WORDS;
}

unsigned int evict_pick_span(unsigned int img_base, unsigned int img_len)
{
    unsigned int cand = ARENA_HI - SPAN_SIZE;
    unsigned int img_end = img_base + img_len;          /* first byte after the image */
    if ((cand + SPAN_SIZE <= img_base) || (cand >= img_end))
        return cand;
    return ARENA_LO;
}
