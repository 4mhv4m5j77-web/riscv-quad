"""An 80 by 24 terminal with scrollback, driven in simulated clocks."""
import os
import re
import subprocess
from pathlib import Path

BUILD = Path(__file__).resolve().parents[2] / "build"

PROMPT = "nsh> "


class Console:
    def __init__(self):
        self.rows = [""]
        self.row = self.col = self.top = self.clock = 0
        self.escape = ""
        self.visible = True
        self.wrap = False

    def screen(self):
        return "\n".join(self.rows[self.top:]) + f"\n(cursor {self.row-self.top+1},{self.col+1})"

    def down(self):
        self.row += 1
        self.top = max(self.top, self.row - 23)
        if self.row == len(self.rows):
            self.rows.append("")

    def display(self, c):
        line = self.rows[self.row]
        if self.escape:
            self.escape += c
            if re.fullmatch(r"\x1b\[\??[0-9;]*", self.escape):
                return
            seq, self.escape = self.escape, ""
            if seq in ("\x1b[?25h", "\x1b[?25l"):
                self.visible = c == "h"
                return
            self.wrap = False
            if seq == "\x1b[K":
                self.rows[self.row] = line[:self.col]
            elif seq == "\x1b[2K":
                self.rows[self.row] = ""
            elif seq == "\x1b[2J":
                self.rows[self.top:] = [""] * (len(self.rows) - self.top)
            elif seq == "\x1b[1;1H":
                self.row, self.col = self.top, 0
            elif re.fullmatch(r"\x1b\[\d+[CD]", seq):
                n = int(seq[2:-1]) or 1
                self.col = max(0, min(79, self.col + (n if c == "C" else -n)))
            else:
                raise ValueError(f"unexpected terminal sequence {seq!r}")
        elif c == "\x1b":
            self.escape = c
        elif c == "\r":
            self.col = 0
            self.wrap = False
        elif c == "\n":
            self.down()
            self.wrap = False
        elif c == "\b":
            self.col = max(0, self.col - 1)
            self.wrap = False
        elif " " <= c <= "~":
            if self.wrap:  # printing in column 80 defers wrap until the next printable byte
                self.down()
                self.col = 0
                line = self.rows[self.row]
            self.rows[self.row] = line.ljust(self.col)[:self.col] + c + line[self.col + 1:]
            self.wrap = self.col == 79
            if not self.wrap:
                self.col += 1
        elif c != "\a":
            raise ValueError(f"unexpected terminal byte {ord(c):#x}")

    def until(self, condition, expected, budget=16_000_000, step=120_000):
        end = self.clock + budget
        while not condition():
            if self.clock >= end:
                raise ValueError(f"expected {expected}")
            self.step(clocks=step)

    def line(self, text, cursor=None):
        column = len(text) if cursor is None else cursor
        return (not self.escape and self.visible and
                self.rows[self.row] == text and self.col == column)

    def prompt(self, typed=""):
        # CLE erases the line at its current column. A program can finish
        # (or be interrupted) partway across that line.
        line = self.rows[self.row]
        return line.lstrip(" ") == PROMPT + typed and self.line(line)

    def edit(self, keys, text, cursor=None):
        self.step(keys)
        # Wait for the editor's redraw and final relative cursor move to settle.
        column = len(text) if cursor is None else cursor
        self.until(lambda: self.line(PROMPT + text, len(PROMPT) + column)
                   and not self.step(clocks=130_000),
                   f"{PROMPT + text!r} with cursor in column {len(PROMPT)+column+1}")

    def start(self, command):
        row = self.row
        expected = self.rows[row] + command
        self.step(command + "\r")
        self.until(lambda: self.row > row, f"Enter after {command!r}")
        if self.rows[row] != expected:
            raise ValueError(f"expected command line {expected!r}")
        return row

    def answer(self, row, budget=20_000_000):
        self.until(lambda: self.row > row and self.prompt(), "shell prompt", budget)
        return "\n".join(self.rows[row+1:self.row])

    def cmd(self, command, pattern=None):
        result = self.answer(self.start(command))
        if pattern is not None and not re.fullmatch(pattern, result):
            raise ValueError(f"{command!r}: expected {pattern!r}, got {result!r}")
        return result


class Terminal(Console):
    def __init__(self, out, late):
        super().__init__()
        self.elf = out / "nuttx.elf"
        self.pc = (0, 0)
        self.harts = 0
        self.proc = subprocess.Popen([BUILD / "obj_nuttx/run", out / "nuttx.bin", str(late)], cwd=BUILD,
                                     stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.frame_clocks = int(self.proc.stdout.readline())

    def watch(self, function):
        symbols = subprocess.check_output([os.environ["CROSS"] + "nm", "-S", self.elf], text=True)
        m = re.search(rf"^(\w+) (\w+) [tT] {function}$", symbols, re.M)
        assert m, f"missing ELF function {function}"
        start, size = (int(x, 16) for x in m.groups())
        self.pc = (start, start + size)
        self.harts = 0

    def step(self, text="", clocks=0):
        data = text.encode("ascii")
        clocks += self.frame_clocks * len(data)
        self.proc.stdin.write(f"{clocks} {len(data)} {self.pc[0]} {self.pc[1]}\n".encode() + data)
        self.proc.stdin.flush()
        count = self.proc.stdout.readline()
        if not re.fullmatch(rb"\d+ \d+\n", count):
            raise ValueError(f"expected serial frames, simulator returned {count!r}")
        size, mask = map(int, count.split())
        self.harts |= mask
        output = self.proc.stdout.read(size)
        if len(output) != size:
            raise ValueError("short reply from simulator")
        for byte in output:
            self.display(chr(byte))
        self.clock += clocks
        return bool(output)
