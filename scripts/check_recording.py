#!/usr/bin/env python3
"""Check a recording of what the board sent over its serial line.

    python3 scripts/check_recording.py EXPECTED RECORDING [RECORDING ...]

Several files are read as one recording, in the order given. It must be exactly this, from the first byte to the last:

    the loader's start message, once or more; the loader's two-byte replies; the text in the file EXPECTED

Anything else fails: crash text anywhere, noise before the start message, or one wrong letter in the program's output.
In EXPECTED, a '?' stands for any one character, for numbers that differ from run to run.
"""
import re
import sys

START_MESSAGE = b"riscv-quad uart-loader v2\n"


def problem(recording, expected):
    """Returns what is wrong with the recording, or None."""
    if re.search(rb"P+A+N+I+C+", recording):
        return "crash text: the recording contains PANIC"
    at = 0
    while recording.startswith(START_MESSAGE, at):
        at += len(START_MESSAGE)
    if at == 0:
        first = recording.find(START_MESSAGE)
        if first < 0:
            return "the loader's start message is missing"
        return f"{first} bytes before the loader's start message: {recording[:first]!r}"
    # Loader replies: 06 or 15 and a frame number, or 52 ('R') and a status
    replies = re.compile(rb"(?:[\x06\x15][\x00-\xff]|R[B\x06\x15])*", re.DOTALL).match(recording, at)
    program = recording[replies.end():]
    pattern = b".".join(re.escape(part) for part in expected.split(b"?"))
    if re.fullmatch(pattern, program, re.DOTALL):
        return None
    for i, (a, b) in enumerate(zip(program, expected)):
        if a != b and b != ord("?"):
            return f"the program's output differs at byte {i}: expected {expected[i:i + 20]!r}, got {program[i:i + 20]!r}"
    return f"the program's output is {len(program)} bytes long, expected {len(expected)}"


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    expected = open(sys.argv[1], "rb").read()
    recording = b"".join(open(name, "rb").read() for name in sys.argv[2:])
    wrong = problem(recording, expected)
    print(f"FAIL: {wrong}" if wrong else "PASS")
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
