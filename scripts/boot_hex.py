#!/usr/bin/env python3
"""boot_hex.py IN.bin OUT.hex - make the boot RAM's starting contents from a program.

The boot RAM is 1024 lines of 16 bytes. The output has one line of hex digits for each, as Verilog's $readmemh wants
it: the highest byte first.
"""
import sys

LINES = 1024

data = open(sys.argv[1], "rb").read()
if len(data) > LINES * 16:
    sys.exit(f"{sys.argv[1]} is {len(data)} bytes; the boot RAM holds {LINES * 16}")
data = data.ljust(LINES * 16, b"\0")
with open(sys.argv[2], "w") as f:
    for i in range(0, len(data), 16):
        f.write(data[i:i + 16][::-1].hex() + "\n")
