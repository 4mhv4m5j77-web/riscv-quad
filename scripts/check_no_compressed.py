#!/usr/bin/env python3
"""check_no_compressed.py PROGRAM.elf - fail if a program contains 16-bit ("compressed") instructions.

The cores don't have them, but a compiler's own libraries may. In a program without them the lowest two bits of every
word of code are 1. (Zeros at the end of a section are padding.)
"""
import struct
import sys

PROGBITS, EXECUTABLE = 1, 4

elf = open(sys.argv[1], "rb").read()
if elf[:6] != b"\x7fELF\x01\x01":
    sys.exit(f"{sys.argv[1]} is not a 32-bit little-endian ELF file")
table, = struct.unpack_from("<I", elf, 0x20)
entry_size, count = struct.unpack_from("<2H", elf, 0x2E)

bad = 0
for i in range(count):
    _, kind, flags, address, offset, size = struct.unpack_from("<6I", elf, table + i * entry_size)
    if kind != PROGBITS or not flags & EXECUTABLE:
        continue
    if offset + size > len(elf):
        sys.exit(f"{sys.argv[1]} is cut short")
    if size % 4:
        print(f"{sys.argv[1]}: the code at 0x{address:08x} is {size} bytes long, not a multiple of 4", file=sys.stderr)
        bad += 1
    code = elf[offset:offset + size - size % 4].rstrip(b"\0")
    for at in range(0, len(code), 4):
        word = int.from_bytes(code[at:at + 4], "little")
        if word & 3 != 3:
            print(f"{sys.argv[1]}: 16-bit instruction at 0x{address + at:08x}", file=sys.stderr)
            bad += 1
sys.exit(1 if bad else 0)
