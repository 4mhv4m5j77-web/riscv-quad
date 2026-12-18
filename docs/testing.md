# How the chip is tested

    make test           # 273 tests, about 7 minutes on 4 cores
    make test-full      # 1,200 tests, about 35 minutes on 4 cores
    make test-nuttx     # 40 tests of NuttX, about 14 minutes on 4 cores; needs the download in nuttx/README.md

Each test prints one line. If one fails, the last line says which, and where its log is.

## The main idea

`model/` is a second version of the chip: a C++ program that does what the RISC-V manual says, one instruction at a time, with
no pipeline, caches or rings. A test runs the same program on both, side by side, and stops at the first difference in:

- every instruction that each core completes: its address, the instruction, and the value it writes;
- on the four-core chip, every operation of the shared data cache, in the order the chip did them;
- all of memory, at the end, including what is still in the caches.

When four cores use the same memory, the answer depends on who comes first. So the model does memory operations in the order the
chip did them, and then everything has to match.

A few values depend on timing, so the model cannot know them: the clock, the serial port's status, and the count of instructions.
Each test works those out from what the chip is seen doing, or allows only what is possible. An interrupt's moment depends on
timing too: the test looks at which stages of the pipeline are busy, predicts in which cycle the interrupt must come and which
kind, and then the chip has to agree.

## What each target runs

| Target | What it tests |
|---|---|
| `lint` | Verilator's warnings, all on, for ten versions of the chip and its cache. None are left; `rtl/lint_waivers.vlt` lists those that are switched off, and why. |
| `test-model` | the model by itself |
| `test-units` | the parts by themselves: multiplier, divider, bit instructions, cache, rings, device bus, timer, software interrupts, serial port, DDR3 bridge |
| `test-core` | one core against the model, also with interrupts at awkward and at random moments |
| `test-quad` | the four-core chip against the model: locks, message passing, atomics, conflicts in the cache, cores that interrupt each other; once as it is, once with random delays in the networks and the memory |
| `test-single` | the one-core version, with two cache sizes, against the model |
| `test-programs` | the digit reader and the atomics program, and what they print |
| `test-bitmanip` | every form of the Zba and Zbb instructions, next to every kind of neighbour |
| `test-arch` | RISC-V International's test programs, on the model and on the one-core version, caches and all. The right answers are from Sail, the official model of RISC-V. |
| `test-ddr` | programs on the board's memory path, with its second clock at different speeds |
| `test-boot` | the boot loader, over the serial line, from `scripts/send_image.py` to a running program; and what happens when something goes wrong on the way. Also that the board's top level comes out of reset and starts, and that the four cores start right when one of them is slow. |
| `test-reset` | a reset while the chip sends its start message, receives a program, starts it or runs it; afterwards a new program must run right. Memory keeps what was in it, as on the board. |
| `test-random` | random programs for one core, with traps, and for four cores that all use the same few lines of the cache and interrupt each other. `make test-random SEEDS=100 FIRST=1000` runs more. |
| `test-icarus` | a few programs in another simulator, Icarus Verilog |
| `test-scripts` | the Python scripts, the board recordings and every board number the documents quote from them, the simulator's keyboard (letters arrive no faster than on the board, and 256 of them wait in its receive buffer), and the instruction times in [performance.md](performance.md) |
| `test-nuttx` | [NuttX](../nuttx/README.md) on the four-core chip: start-up, the shell, line editing, pasting, Ctrl-C, files, timers, many programs at once, and `mnist`, whose 160 results are compared with a separate calculation in Python. Once, NuttX comes through the boot loader over the serial line, on the board's memory path; there the serial line runs at 8 clock cycles a bit instead of 564, to save time. |

`make test` runs the first five of these, `test-arch`, `test-icarus` and most of `test-scripts`. `test-nuttx` runs only by itself,
because NuttX's source is not in this repository.

## Would the tests notice a bug?

`make check-tests` (about 16 minutes on 4 cores) puts 45 bugs into copies of the chip and the boot loader, one at a time: a wrong sign in
the divider, an atomic operation that compares the wrong way, a ring that loses a message. For each, a test must fail. They
are all in `tb/mutations.py`. We picked them, so this shows that these 45 are noticed, and no more.

## What is not tested

- **The board, mostly.** All of this is simulation. What has run on a real board is one session in [recordings](recordings/):
  the three programs, 20 resets and NuttX, nothing more, on this version of the chip and boot loader (and, before it, the
  same session on an earlier version).
- **The real DDR3 memory.** Simulation puts an array of memory in place of Xilinx's controller and the memory chips.
- **Clock crossings.** Simulation cannot show the flip-flop trouble that [known-problems.md](known-problems.md) describes.
- **That the rings can't jam.** The tests have not seen them jam in the way the chip uses them. With more messages than the
  chip ever sends, they do.
- **Every program.** Random programs find what nobody thought of, but there are always more. `make test-full` runs 256 of
  them, 512 times (128 seeds, each a one-core program, run on the core and on the one-core chip, and a four-core program, run
  at two memory delays), and on this version they found no difference.
- **All orders of events.** Four cores can get in each other's way in more ways than any test can try.
- **The time an interrupt can take.** The tests predict it, but do not say how long it can be when memory is slow.
- **Traps, only by what follows.** The chip does not report a trap as such; tests see where it goes next and what the handler
  reads.
- **`lr` and `sc` against the official model.** RISC-V International's tests leave them out, so only our own model checks them.
