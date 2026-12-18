# NuttX on the chip

[Apache NuttX](https://nuttx.apache.org) 12.8.0, a small operating system like Unix, on all four cores. You don't need the board:
the simulator will do.

    make nuttx-sim

After a few seconds there is a prompt. `help` lists the commands; `ps` shows which program is on which core. Ctrl-] leaves.

## What it needs

Kconfiglib, which NuttX's build uses, and NuttX's source, which is not in this repository (for the board, also `screen`):

    sudo apt install python3-kconfiglib
    mkdir nuttx-src
    git clone --depth 1 -b nuttx-12.8.0 https://github.com/apache/nuttx nuttx-src/nuttx
    git clone --depth 1 -b nuttx-12.8.0 https://github.com/apache/nuttx-apps nuttx-src/apps
    git -C nuttx-src/nuttx archive --prefix=nuttx/ -o ../nuttx.tar HEAD
    git -C nuttx-src/apps archive --prefix=apps/ -o ../apps.tar HEAD

## What to know

- **The simulation is slow:** hundreds of times slower than the chip, so `sleep 1` takes minutes. Its memory is faster than the board's,
  and so is its serial port when NuttX prints. What you type arrives no faster than on the board.
- **`mnist` reads 16 digits,** on one core and then on four, and checks the results. The 16 were chosen because the network
  gets them right. In simulation four cores are 3.6 times as fast as one on the dense network, 2.9 times on the sparse one. On the
  board it was 2.98 and 2.46 times (17 December 2026, one session): the four cores share one memory,
  and the board's is slower.
- **Files are in memory,** in `/tmp`. Switch off or reset, and they are gone, and so is NuttX: load it again.
- **There is no network, and no date:** the clock starts at 1 January 2018 every time.
- **Idle cores don't sleep.** They go round in a loop, because the chip has no way to wait.
- **Ctrl-C stops programs** (the last lines of `help`) and `top`, but not what the shell does itself.
- **A program keeps its core until it ends or waits,** unless one that matters more needs it. `mnist` uses all four, so it waits for a
  busy program in the background.
- **Nothing protects programs from each other.** One that crashes takes the system with it.

What is rough, mostly in NuttX itself:

- Some odd commands take the console away until a reset: `top > file`, `hexdump /dev/console`, and `kill` with the shell's own
  number.
- The line editor knows the arrow keys, Backspace, Ctrl-A, E, K and U. Tab, Insert and Page Up garble the line. Forward Delete
  garbles only what you see: the command itself comes out right. The editor drops what does not fit in 74 characters. GNU
  `screen` keeps Ctrl-A for itself: press Ctrl-A, then `a`. And inside it Home and End garble the line too.
- Pasting: in simulation, 4,000 characters into `cat > file` arrived whole, and so did 42 commands at once. Bigger pastes have not been
  tried.
- Scripts can branch (`if`) but not loop. To keep what a whole script prints, use `sh script >> file`: with `>`, each program in it
  starts at the top of the file again.
- There are no pipes, and `cp` and `mv` take one file at a time.

## On the board

Build the chip and program the board as [docs/board.md](../docs/board.md) says. Then:

    make nuttx
    port=/dev/ttyUSB1
    stty -F $port 115200 raw -echo -hupcl
    python3 scripts/send_image.py build/nuttx.img --port $port --until 'nsh> '
    screen $port 115200

The `stty` line matters. On this board, opening the serial port after it was closed resets the chip, and NuttX would be gone.
`-hupcl` prevents that.

These exact commands have not been run on a board. The board session in [docs/recordings](../docs/recordings/) loaded NuttX with
the same sender code and typed `ps`, `mnist` and `sleep 1`, but over one connection held open throughout; the commands above
open the port three times.

## How it is made

NuttX is unchanged. `build.sh` puts these beside it:

| | |
|---|---|
| `port/chip/` | the chip: start-up, interrupts, timer, serial port |
| `port/board/` | the board: where things go in memory, and which parts of NuttX to build |
| `apps/` | programs: `mnist`, and our own `cat`, `cp`, `mv` and `sleep` |

Ours replace the shell's because Ctrl-C cannot stop those, and its `cp file .` and `mv file .` lose the file. Two of NuttX's own
files are left out, because they can lose an interrupt from one core to another: `port/chip/mcore_cpustart.c` and `mcore_smpcall.c`
take their place.

`port/` follows NuttX's code, and is under its licence, Apache 2.0 (`port/LICENSE`). `apps/` is under this repository's, MIT.
