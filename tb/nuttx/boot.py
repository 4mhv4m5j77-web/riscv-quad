"""Send the board image to the loader, then run two commands through the same UART."""
from pathlib import Path
import struct

from .checks import mnist_result, quiet_tasks
from .terminal import PROMPT, Console

from tb.boot.serial import Line, sender


class BoardTerminal(Console):
    def __init__(self, line):
        self.serial = line
        super().__init__()
        self.clock = line.cycles

    def step(self, text="", clocks=0):
        if text:
            self.serial.write(text.encode("ascii"))
        if clocks:
            self.serial.command(f"r{clocks}")
        self.clock = self.serial.cycles
        output = bytes(self.serial.rx)
        for byte in output:
            self.display(chr(byte))
        self.serial.rx.clear()
        return bool(output)


def main():
    path = Path("build/nuttx.img")
    image = path.read_bytes()
    assert image[20:] == Path("build/nuttx/nuttx.bin").read_bytes(), "serial and preloaded images differ"
    line = Line("build/obj_nuttx_boot/run")
    try:
        line.expect(sender.START_MESSAGE, 2)
        line.command(f"watch {path}")
        sender.Board(line).load(image)
        line.command("check-memory")
        line.command("allow-launch")
        print(f"Image verified at cycle {line.cycles}", flush=True)
        term = BoardTerminal(line)
        try:
            term.until(lambda: term.line(PROMPT), "boot prompt after launch", line.hz + 12_000_000)
            base, entry = struct.unpack_from("<II", image, 8)
            first, = struct.unpack_from("<I", image, 20 + entry - base)
            assert line.first == [(entry, first)] * 4, f"first DDR instructions: {line.first}"
            quiet_tasks(term)
            result = term.cmd("mnist sparse")
            mnist_result(result, "sparse")
        finally:
            print("\n".join(term.rows))
    finally:
        line.close()


if __name__ == "__main__":
    main()
