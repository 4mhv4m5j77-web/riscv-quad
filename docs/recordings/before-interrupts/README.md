# Recordings of the board, before the interrupts

Nine runs on an Arty A7-100T at 65 MHz: what the board sent over its serial line, as it was recorded, byte for byte. They are of
the chip as it was before it had interrupts, and before the start-up was changed to fix the crash text described below.

| Folder | Program | Date |
|---|---|---|
| `mnist-four-cores` | `fw/mnist_mt.c` | 27 September 2026 |
| `mnist-one-core` | `fw/mnist_st.c`: one core works, three wait | 27 September 2026 |
| `atomics` | `fw/atomics_mt.c` | 14 October 2026 |

Each run is two files. `boot-N.txt` is from the reset to the boot loader's start message, and `program-N.txt` is what the program
printed. A different script recorded each, so there is a gap between them: what the loader answered while it received
the program is not here.

**All nine start badly.** Seven start with the word PANIC, scrambled because several cores print it at once, and in the other
two the beginning of the start message is missing. Cores 1 to 3 waited for a flag in memory, which a reset did not clear, so
after a reset they could start too early. So by the rules of `scripts/check_recording.py`, which reads all of a recording, every one of them fails:

    python3 scripts/check_recording.py docs/recordings/before-interrupts/mnist-four-cores/expected.txt \
        docs/recordings/before-interrupts/mnist-four-cores/boot-1.txt \
        docs/recordings/before-interrupts/mnist-four-cores/program-1.txt

When they were made, our own check looked only at what the program printed, and called them passed. What the programs
printed is right in all nine.

`expected.txt` in each folder is what the program should print. A `?` is any character, for times that differ from run to run.

## The chip and the programs

They were made with an earlier version of this repository, from before the interrupts, built with version 15.2.0 of
`riscv-none-elf-gcc`. That version is not part of this repository's history, so these runs cannot be rebuilt from it.

`atomics_mt.c` has been changed since: its last phase now uses better numbers. That is why its `amo` line here is
different from what it prints today. The October version had `0x80000000`, `0x7fffffff`, `0xffffffff` and `0x00000001` there.
