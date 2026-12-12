#!/usr/bin/env python3
"""mkimage.py IN.bin OUT.img - put the boot loader's header in front of a program.

The header is five 32-bit numbers, lowest byte first: the magic number, the program's length, the address to load it
at, the address to start it at, and a CRC-32 of the first four followed by the program. See docs/uart-loader.md.
"""
import argparse
import struct
import sys
import zlib

MAGIC = 0x524D4331                          # "RMC1"
LONGEST = 16 * 1024 * 1024
DDR_START, DDR_END = 0x40000000, 0x50000000


def main():
    number = lambda s: int(s, 0)
    ap = argparse.ArgumentParser()
    ap.add_argument("infile")
    ap.add_argument("outfile")
    ap.add_argument("--base", type=number, default=DDR_START, help="where to load it (default 0x40000000)")
    ap.add_argument("--entry", type=number, help="where to start it (default: where it is loaded)")
    args = ap.parse_args()

    program = open(args.infile, "rb").read()
    base, end = args.base, args.base + len(program)
    entry = base if args.entry is None else args.entry
    if not 1 <= len(program) <= LONGEST:
        sys.exit(f"{args.infile} is {len(program)} bytes; it must be 1 to {LONGEST}")
    if base < DDR_START or end > DDR_END:
        sys.exit("the program does not fit in DDR3 memory there")
    if entry % 4 or not base <= entry < end:
        sys.exit("the start address must be inside the program and a multiple of 4")

    header = struct.pack("<4I", MAGIC, len(program), base, entry)
    crc = zlib.crc32(program, zlib.crc32(header))
    with open(args.outfile, "wb") as f:
        f.write(header + struct.pack("<I", crc) + program)


if __name__ == "__main__":
    main()
