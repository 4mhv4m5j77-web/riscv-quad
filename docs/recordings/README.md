# Recordings of the board

One session on an Arty A7-100T at 65 MHz, on 17 December 2026, in [2026-12-17](2026-12-17/): every byte the board sent over its
serial line, as it came. The chip was built with Vivado 2025.2 and Ubuntu's `riscv64-unknown-elf-gcc` 13.2 from the `rtl/`,
`fw/` and `constraints/` in this repository; the bitstream's SHA-256 sum was
`ecb841c146578ef6c2b484c8d9f7975995ee41546969202f7167a819417d576b`. The programs it was sent are in `2026-12-17/inputs/`.
`make` builds the same bare-metal programs from this repository; NuttX's image carries the date of the last change to
`nuttx/`, so the one `make nuttx` builds now differs from the recorded one in that date and in the image's checksums over it.

    python3 tb/board/session.py --rejudge docs/recordings/2026-12-17

checks every byte of the session again and prints the verdict the board run printed (`after-programming.bin` is not part
of it; the tests check that file apart):

    PASS board-session: board, programs=9, resets=20, idle=5, transfer=5, running=5, printing=5, dense=2.98x, sparse=2.46x

## What is in it

| Files | What happened |
|---|---|
| `after-programming.bin` | just after the FPGA was programmed: the boot loader's start message, and nothing else |
| `port-open` | the session opens the serial port |
| `mnist_mt-1` to `-3`, `mnist_st-1` to `-3`, `atomics_mt-1` to `-3` | a reset, then each program sent to the boot loader and run, three times |
| `reset-start` | one reset to begin the resets below |
| `reset-1-idle` to `reset-5-printing` | 20 resets: while the loader waits, while it receives a program, while a program computes, while it prints |
| `recovery` | after the last reset, the four-core digit reader once more |
| `nuttx` | NuttX sent to the loader; then `ps`, `mnist` and `sleep 1` typed at it |

Each `.bin` file is what the board sent, from the reset on. Its `.json` file says when each piece arrived, when the reset lines
went down and up, and a digest of everything the session sent. `after-programming.bin` was captured by the board tools while
they programmed the FPGA, not by the session.

What it showed:

- **A clean start every time.** Each reset gave exactly one start message. A program that was printing stopped mid-line, as it
  should; the old crash text in [before-interrupts](before-interrupts/) did not come back.
- **The programs printed exactly what `expected.txt` says**, the loader's replies included. The four-core digit reader took
  5,352,081 clock cycles (the middle of three runs) and the one-core one 21,685,657: four cores were 4.1 times as fast.
- **NuttX ran on all four cores.** `mnist` got all 160 outputs right each time; four cores were 2.98 times as fast as one on the
  dense network and 2.46 times on the sparse one. `sleep 1` took one second by the computer's clock, to within 48 ms.

What it does not show: it is one board and one session of three minutes, and one measurement of each speed; the earlier session
below measured 2.65 times on the dense network. The serial line shows what a program printed, not which instruction the chip
was running when it was reset. And the files do not say which bitstream was on the board; the SHA-256 sum above is the one the
board tools checked before programming it.

## The patterns

`expected.txt` in `mnist-four-cores`, `mnist-one-core` and `atomics` is what `fw/mnist_mt.c`, `fw/mnist_st.c` and
`fw/atomics_mt.c` should print. A `?` is any character, for times and counts that differ from run to run. To record a session of
your own, see [docs/board.md](../board.md).

## The earlier session

[2026-12-11](2026-12-11/) is the same session on 11 December 2026, on an earlier version of the chip and boot loader: its
interrupt code was a separate rewrite of the same design, and its bitstream's SHA-256 sum was
`c5a72df5ef4be4466df1dc0492bca96cf1ba4aaecfd383c0f46e84940d43614f`. Its verdict, from `--rejudge docs/recordings/2026-12-11`, is
the line above with `dense=2.65x`. Visible differences from today's version: there, the one-core chip had UART interrupt
registers; today's loader times itself, also reads the serial line once 10 ms have passed in the middle of its check of a
program, and records how long a load took. The start-up code has changed since, so `make` no longer builds its programs.
