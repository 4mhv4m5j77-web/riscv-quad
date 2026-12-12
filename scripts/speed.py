#!/usr/bin/env python3
"""Compare four cores with one: how many clock cycles the digit reader takes in simulation. `make speed` runs this.

All three runs have the same memory, a simulated one that is faster than the board's. The programs count their own
cycles, for the computing without the printing.
"""
import re
import subprocess

RUNS = [("this chip, four cores", "build/sim", "build/mnist_mt.timed.elf"),
        ("this chip, one core working, three waiting", "build/sim", "build/mnist_st.timed.elf"),
        ("the one-core version", "build/sim_one_core", "build/mnist_st.timed.elf")]

for name, simulator, program in RUNS:
    output = subprocess.run([simulator, program], capture_output=True, text=True, check=True).stdout
    cycles = int(re.search(r"perf cyc=([0-9a-f]{16})", output)[1], 16)
    print(f"{cycles:12,}  {name}", flush=True)
