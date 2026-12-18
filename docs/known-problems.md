# Known problems

## Things that can go wrong

**Clock crossing with one flip-flop too few.** The FIFOs between the chip's clock and the DDR3 controller's (`rtl/mem/afifo.v`)
pass their pointers through one synchronizing flip-flop before using them, where two are the rule. Vivado reports these paths as
critical, and the build accepts them. We have not seen it fail, but it can, rarely and at random.

**A reset of the DDR3 side alone loses data or hangs the chip.** If the DDR3 controller loses its clock while the chip runs,
whatever is between the two is dropped: writes that the chip thinks are done, or a read, whose answer it then waits for forever.
A normal reset resets both sides.

**The DDR3 controller gets a write's address and data separately.** Xilinx's guide may limit how late the data can come, and
the code does not check. We have not looked into it.

**The rings could jam, for all we have proved.** There is an argument that they can't (in [architecture.md](architecture.md)), and no
test has seen it. An earlier version of this project said it was proved. That proof could not have found a jam, so the
claim is withdrawn.

**Letters can get lost on the way out.** The UART drops a byte when its send buffer is full. Programs must check first, as
`fw/uart.c` does.

**A core that uses too much stack overwrites another's.** Each core has 1 KB for its stack, and nothing checks.

## Things that are missing

- **A `wfi` that waits.** It does nothing, so a core with no work has to run a loop.
- **`fence.i`.** It traps. The instruction caches do not notice new code; the boot loader works around that.
- **Some standard registers.** `mstatush`, `mconfigptr`, `mcountinhibit` and the `mhpm` counters do not exist; using them
  traps. `mtval` always reads 0.
- **An exact instruction count.** `minstret` can read up to two too low, because it misses instructions that are still on
  their way through the pipeline. Writing it is just as inexact, so its upper half can also be one too high if the lower half
  wraps around at that moment.

## Things we have not tried

- The board commands in [board.md](board.md) and [nuttx/README.md](../nuttx/README.md) as typed: `send_image.py` on its own,
  `stty`, then `screen`, each opening the port again. The board sessions used the same sending code (`tb/board/protocol.py`)
  but held one connection open throughout.
- Programming the board with anything but Vivado.

## Gaps in the tests

- **`make test-nuttx` needs a git clone.** It compares the NuttX image it builds with the recorded one, allowing for the build
  date, which `nuttx/build.sh` takes from git; in a copy without git history the date is 0 and the comparison fails.

Found by the outside reads of 17 and 18 December; not fixed yet.

- **The forwarding matrix of the Zba and Zbb instructions** writes `mscratch` from a forwarded value but never reads it back
  (`tb/isa_ext_programs.py`), so a wrong value forwarded only to that CSR write would pass. Its producers are four sample
  instructions; the sweep over every instruction is a separate test.
- **The reset-button test** presses the button during power-up, so a chip whose button is not connected would still pass it
  (`tb/boot/board.cpp`). No deliberate bug disconnects the button.
- **Replaying a board session** does not look at what the board sent when the port was opened, and the `?` in a pattern
  accepts any character, also where only hexadecimal digits belong (`tb/board/session.py`, `tb/board/protocol.py`).
- **A board session's verdict** counts all 20 resets but requires only one in each of the four moments; a session whose cuts
  mostly landed after a program finished could pass. The recorded sessions have five in each.
- **The loader's retry timing:** a frame cut off halfway is dropped after 100 ms without a byte, and then the loader waits
  for 100 ms of silence before it listens again, so a retry sent in between is lost ([uart-loader.md](uart-loader.md)). No
  test sends a retry near either boundary.
