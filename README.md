# riscv-quad: a four-core RISC-V chip

A small computer chip with four RISC-V cores, written from scratch in plain Verilog. It runs on a Digilent Arty A7-100T, a
hobbyist FPGA board, at 65 MHz. You don't need the board to try it: it also runs in simulation, with free tools.

## Try it

On Ubuntu 24.04:

    sudo apt install git make g++ python3 verilator iverilog gcc-riscv64-unknown-elf
    git clone https://github.com/4mhv4m5j77-web/riscv-quad.git
    cd riscv-quad
    make hello

That builds a simulator of the whole chip, down to its serial port, and runs a small program on it. (Only the DDR3 memory is
simplified.) After a minute you should see each core say hello:

    hello from core 0
    hello from core 3
    hello from core 2
    hello from core 1
    all four cores are done

Then:

    make mnist      # the four cores read 16 handwritten digits
    make test       # check the chip
    make nuttx-sim  # type at an operating system (it takes a few more downloads: nuttx/README.md)
    make help       # what else there is

To run a program of your own, put it in `fw/mine.c`, then `make build/mine.elf build/sim` and `build/sim build/mine.elf`.
`fw/hello.c` is a good start. To run it on a real board, see [docs/board.md](docs/board.md).

## What is in it

- **Four cores,** 32-bit and in-order, with five pipeline stages. They run the RV32IMA instructions with Zicsr, Zba and Zbb.
- **Caches.** Each core has its own 4 KB for instructions; all four share 16 KB for data.
- **Ring networks** between the cores, the data cache and the memory.
- **256 MB of DDR3 memory**, through Xilinx's memory controller, and a serial port.
- **A boot loader** that takes programs over the serial port.
- **An operating system:** [NuttX](nuttx/README.md), on all four cores.

[docs/architecture.md](docs/architecture.md) explains how it all works. The chip itself, in `rtl/`, is about 4,000 lines of Verilog,
not counting comments.

## Before you are impressed

- **The digits are chosen.** `make mnist` gets all 16 right because we picked 16 that it gets right. On the whole test set of
  10,000 it gets 96%.
- **Four cores read the digits four times as fast as one, but that one is slow.** A core waits a lot for the shared data cache. A
  simpler chip with a single core is twice as fast as one core of this one. [docs/performance.md](docs/performance.md) has the
  numbers.
- **It has bugs.** [docs/known-problems.md](docs/known-problems.md) lists all we know of. The worst, crash text after a reset, is
  fixed: on the board, 20 resets at different moments each gave a clean start ([docs/recordings](docs/recordings/), with the old
  crash text in [before-interrupts](docs/recordings/before-interrupts/)).
- **This version has run on one board, once.** One session of a few minutes, all of it recorded, on 17 December 2026; the
  version before it ran the same session on 11 December, and the older recordings are of the chip before interrupts
  ([docs/recordings](docs/recordings/README.md)). Everything else here is simulation.
- **AI wrote most of it.** Most of this code, its tests and its documentation were written by AI agents (Anthropic's Claude and
  OpenAI's Codex), under Eli's direction. [docs/how-it-was-made.md](docs/how-it-was-made.md) says how: who did what, how each
  change was checked, and what the checking caught and missed.

## How it is tested

Most tests run a program on the simulated chip and on a separate model of it, written in C++, side by side. Every instruction must
do the same on both, and memory must be the same at the end. [docs/testing.md](docs/testing.md) says what is tested, and what
isn't.

## How it was made

AI agents wrote it over five months, from July to December 2026, with Eli directing. Claude wrote the chip, its programs and
the documents. Codex wrote the model of the chip and every test, and never the chip. The models changed along the way; the last
reviews were by Claude Fable 5.2 and Codex on gpt-6.3-astra. By the end, every change went through the same checks:

- the chip runs each test program side by side with the model, and the first difference stops it;
- Codex and a second Claude, starting fresh, review the change separately, and a serious finding stops it until both agree it is
  fixed, or Eli decides;
- the whole suite runs before anything is merged, and bugs put in on purpose show whether the tests notice;
- Eli decides what to build and when the board is used, and from December signed every change to the chip.

These rules grew over the five months, most of them out of a mistake, and much of the time went into them. The checks caught a
lot, and missed some things too. [docs/how-it-was-made.md](docs/how-it-was-made.md) has how the rules grew, which models did
what, examples with dates, and what an audit found before this copy was published.

## Where things are

| | |
|---|---|
| `rtl/` | the chip |
| `fw/` | programs that run on it: the boot loader, the digit reader, and others |
| `nuttx/` | what NuttX needs to run on it |
| `sim/` | the simulator that `make hello` uses |
| `model/`, `tb/` | the C++ model, and the tests |
| `scripts/`, `constraints/` | building for the board and sending programs to it |
| `docs/` | how it works, and what doesn't |

MIT licence. [NOTICE](NOTICE) lists the parts that came from others, and what inspired it.
