# How the chip works

```
   core 0          core 1          core 2          core 3         each: 5-stage, in order, one instruction at a time
   |    |          |    |          |    |          |    |
 I-cache |       I-cache |       I-cache |       I-cache |        4 KB each, private
   |    +------+---|----+------+---|----+------+---|----+----> devices: UART, timers, control registers
   |           |   |           |   |           |   |
   |        CacheNet: a ring that takes each request to the right bank
   |           |               |               |
   |        bank 0          bank 1          bank 2          bank 3      one 16 KB data cache, shared by all cores
   |           |               |               |               |
 MemNet-I   MemNet-D: two more rings, whole cache lines
   |           |
   +-----------+---- arbiter ---- 16 KB boot RAM
                             \--- DDR3 controller ---- 256 MB on the board
```

The top-level module is `rtl/soc/soc_mcore.v`; `rtl/soc/soc_top_mcore.v` wraps it for the board.

## The cores

Each core (`rtl/core/core.v`) runs RV32IMA with Zicsr, Zba and Zbb, in machine mode only. There are no compressed
instructions, no floating point, and no user mode.

Five stages: fetch, decode, execute, memory, write-back. Results are forwarded to the decode stage from the three stages
after it, so simple instructions run back to back, one per cycle. There is no branch prediction: a jump costs one extra cycle
and a taken branch two. A multiplication takes 3 to 11 cycles and a division 34.

A load or store holds up the core until its answer is back from the data cache, which on this chip is a trip around a ring:
3 to 7 cycles for a load and 5 to 9 for a store, when the data is in the cache and nobody else is in the way. This is the
chip's main weakness: see [performance.md](performance.md).

Every fault is found by the execute stage, so a trap is exact: nothing younger has changed anything. `mtval` always reads 0.

## Memory

| Address | Size | What |
|---|---|---|
| `0x00000000` | 16 KB | boot RAM: the boot loader, and the stacks |
| `0x40000000` | 256 MB | DDR3 |
| `0xF0000000` | 4 KB | devices; never cached, and no instructions or atomics |

Anything else traps in the core, so the rings and the memory never see a bad address.

**Caches.** Two ways, 16-byte lines, write-back, least recently used line replaced. A cache handles one request at a time;
a miss blocks it until the line has come. The four data-cache banks split memory by address bits 5 and 4. Each word has
one bank, so the data caches need no coherence protocol. The instruction caches do not watch for writes: a program that
changes code must get it out of the data cache first, and there is no instruction for that (`fence.i` traps).

**Order.** A core has at most one memory request outstanding and no store buffer, and there is one copy of each word. So the
cores see each other's reads and writes in program order (sequential consistency), and `fence` does nothing.

**Atomics.** A bank carries out an atomic operation in one go, with nothing in between. For `lr`/`sc`, each bank remembers
which core reserved which line; a write to that line by another core cancels the reservation. The core itself cancels its
reservation when it stores anywhere, which the RISC-V rules allow.

**Rings.** Each ring has four stops. A message takes the shorter way round to its stop, and requests and answers have separate
rings. Why they should not jam: each core or cache has at most one request outstanding, so at most four messages are on a ring,
and each queue on it holds four. So a full queue means that nothing is left waiting for it. This is an argument, not a proof.

## Devices

All registers are 32 bits. Addresses in the device area that are not listed read 0 and ignore writes.

| Address | Name | |
|---|---|---|
| `0xF0000000` | UART data | write: send a byte; it is lost if the send buffer is full. Read: next received byte, or 0 |
| `0xF0000004` | UART status | bit 0: send buffer full. Bit 1: nothing received. Bit 2: all sent. Bit 3: received bytes were lost |
| `0xF0000008` | UART interrupt enable | bit 0: want one while a received byte waits. Bit 1: while the send buffer is empty |
| `0xF000000C` | UART interrupt state | the same two bits: which is true now. Read-only |
| `0xF0000100` | version | 4 |
| `0xF0000104` | number of cores | 4 |
| `0xF0000108` | exit | writing here ends a simulation |
| `0xF0000110` - `11C` | instructions run, per core | wraps at 2^32 |
| `0xF0000180` | LEDs | bits 0 to 3 |
| `0xF0000184` | memory ready | bit 0: the DDR3 controller has finished its start-up |
| `0xF0000200` + 8 x core | alarm | 64 bits: that core's timer interrupt is wanted while the time is at or past this |
| `0xF0000280`, `284` | time | 64 bits: counts clock cycles from reset. Can be written |
| `0xF0000300` + 4 x core | software interrupt | bit 0: that core's software interrupt is wanted. Any core can set or clear it |

## Interrupts

| Kind | Bit in `mie`, `mip` | `mcause` | Wanted while |
|---|---|---|---|
| external | 11 | `0x8000000B` | the UART asks; all four cores see it |
| software | 3 | `0x80000003` | the core's software interrupt register is 1 |
| timer | 7 | `0x80000007` | the time has reached the core's alarm |

A core takes an interrupt that is wanted when its `mie` bit and `mstatus.MIE` are on; if there are several, the first in this
table. It stays wanted until the program does something about it: reads the byte, clears the register, moves the alarm. The
registers are not where most RISC-V chips have them.

An interrupt comes between two instructions. The decode stage holds the next instruction until the older ones are done, so a load
or store that has begun always ends, and happens once. `mepc` is the address of the instruction that waited. `mret` also cancels
the core's reservation, in case the interrupt came between an `lr` and its `sc`. `wfi` does nothing.

The one-core version that `make speed` runs never gets an interrupt; its UART has no interrupt registers, and both read 0.

## Reset

All four cores start at address 0. Core 0 runs the [boot loader](uart-loader.md). Cores 1 to 3 wait, without touching memory, for
core 0 to send them a software interrupt; then they clear it and jump to the address that core 0 has left in boot RAM. A reset
clears the interrupt registers, but not the memory, so nothing left over from before the reset can start a core.
