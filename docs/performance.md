# How fast is it?

## The digit reader

The program is `fw/mnist_mt.c` on four cores and `fw/mnist_st.c` on one. Both read the same 16 pictures with the same network,
and neither is written for speed.

| | Simulated | On the board | at 65 MHz |
|---|---|---|---|
| this chip, four cores | 5,187,941 | 5,352,081 | 82 ms |
| this chip, one core working, three waiting | 20,531,812 | 21,685,657 | 334 ms |
| the one-core version (`rtl/soc/soc_single.v`) | 10,476,033 | never built | |

These are clock cycles for the computing, without the printing. To repeat the simulated ones: `make speed`. All three have the
same memory there, a simulated one that is faster than the board's. The ones from the board are the middle one of three runs
on 17 December 2026, on this version of the chip and boot loader; the [recordings](recordings/2026-12-17/) have all six.

**Four cores are four times as fast as one core of the same chip. But one core of this chip takes twice as long as the one-core
version, so four cores are only twice as fast as that.** We think most of that is the way to the data cache. In the one-core
version the cache sits next to the core. In this chip every load and store goes around a ring to get there, and the core waits.

## Single instructions

In clock cycles, when the code and the data are in the caches. Core 0 runs alone; the other three stay off the rings. To
repeat this: `make latency`. It is simulated, but the memory's speed plays no part in it.

| Instruction | Cycles |
|---|---|
| add, and most others | 1 |
| branch not taken / taken | 1 / 3 |
| jump | 2 |
| multiply | 3 to 11, depending on the second operand |
| divide | 34 |
| load, from bank 0 / 1 / 2 / 3 | 3 / 5 / 7 / 5 |
| store, to bank 0 / 1 / 2 / 3 | 5 / 7 / 9 / 7 |
| `amoadd.w`, in bank 0 / 2 | 6 / 10 |
| device register, read | 2 |

Bank 0 is at core 0's own stop on the ring, banks 1 and 3 are one stop away and bank 2 is two. A load costs one more if the next
instruction needs its result.
