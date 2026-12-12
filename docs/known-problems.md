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

- `scripts/send_image.py` has been rewritten since the last time a program was sent to a board.
- Programming the board with anything but Vivado.
