# Running it on a board

You need a Digilent Arty A7-100T and Vivado (we used 2025.2; the free edition knows this FPGA). The smaller Arty A7-35T won't do: the
chip does not fit.

## Build

With Vivado on your path:

    make bitstream

This makes `build/soc_top_mcore.bit`. The first time, it also has Vivado generate Xilinx's DDR3 memory controller, which
may not be redistributed and so is not in this repository. The build stops if the chip misses its timing at 65 MHz.

With Vivado 2025.2 it took us about 12 minutes. Vivado reported a peak of 4.1 GB of memory, but the processes it starts used
up to 10 GB between them, so allow that much. The slowest path has 0.38 ns to spare, of 15.4, and the hold time is met by
0.013 ns, so a small change to the chip can make it miss. The chip fills 70% of the FPGA: 44,668 of its 63,400 lookup tables.

## Program

Open Vivado's Hardware Manager, connect to the board, and choose Program Device with that file. The program is gone when
the power goes; nothing here writes to the board's flash memory. openFPGALoader should work too, but we have not tried it.

When it has started, the LED called LD5 is on: the DDR3 memory is ready.

## Send it a program

The board's USB cable is also a serial line, usually `/dev/ttyUSB1`. You need pyserial (`sudo apt install python3-serial`).

On Ubuntu you also have to be in the group that may use serial ports: `sudo usermod -aG dialout $USER`, then log out and in again.

    make build/mnist_mt.img
    python3 scripts/send_image.py build/mnist_mt.img --port /dev/ttyUSB1

The other programs are `hello`, `mnist_st` (one core), `atomics_mt` (a test of the atomic instructions) and `latency`.

**Note:** the board session in [recordings](recordings/) sent all its programs with this script's code for the loader's
protocol, but the command line around it has not been run on a board. If it goes wrong, [uart-loader.md](uart-loader.md)
describes what the board expects, and [known-problems.md](known-problems.md) what else it might be.

## Record a session

    make build/mnist_mt.img build/mnist_st.img build/atomics_mt.img nuttx
    python3 tb/board/session.py --port /dev/ttyUSB1 --images build --out my-session

This is what made the [recordings](recordings/): the three programs three times each, 20 resets at different moments, and NuttX
(`make nuttx` needs the download in [nuttx/README.md](../nuttx/README.md)).
It takes about three minutes and prints `PASS board-session: ...` or `FAIL board-session: ...` with what went wrong.
`python3 tb/board/session.py --rejudge my-session` checks the saved files again.
