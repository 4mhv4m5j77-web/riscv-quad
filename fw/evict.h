// evict.h - empty the D-cache by reading a block of other addresses (see evict.c).
#ifndef FW_EVICT_H
#define FW_EVICT_H

// Read up to `words` words of the span at base, from *cursor on (start it at 0). Returns nonzero
// when the whole span has been read; then every dirty line outside the span is in memory. In
// steps, so that the loader can serve the UART in between. The span must not overlap the data
// that has to reach memory.
unsigned int evict_span_step(unsigned int base, unsigned int *cursor,
                             unsigned int words);

// Choose a span that does not overlap the image: the top of the 32 MiB at 0x40000000, or else
// the bottom. An image is at most 16 MiB, so it cannot reach both.
unsigned int evict_pick_span(unsigned int img_base, unsigned int img_len);

#endif
