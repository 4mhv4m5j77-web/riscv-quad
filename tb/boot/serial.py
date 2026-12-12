"""A serial line whose reads, writes and timeouts advance the simulated chip."""
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path('scripts').resolve()))
import send_image as sender


class Line:
    def __init__(self, executable):
        self.proc = subprocess.Popen([executable], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.rx = bytearray()
        self.modem_high = True
        self.command('r1')
        sender.time = self

    def command(self, command):
        self.proc.stdin.write(command + '\n')
        self.proc.stdin.flush()
        reply = self.proc.stdout.readline().split()
        if len(reply) not in (7, 8):
            raise RuntimeError(f'simulator stopped at {command[:20]!r}: {reply}')
        self.cycles, self.hz, self.exit = map(int, reply[:3])
        self.first = [tuple(int(i, 16) for i in pair.split('/')) for pair in reply[3:7]]
        if len(reply) == 8:
            self.rx.extend(bytes.fromhex(reply[7]))

    def close(self):
        self.proc.stdin.close()
        if self.proc.wait(timeout=5):
            raise RuntimeError('serial simulator failed')

    def lines(self, high):
        # The adapter resets the chip when DTR and RTS rise together.
        if high and not self.modem_high:
            self.command('reset')
        self.modem_high = high

    def monotonic(self):
        return self.cycles / self.hz

    def sleep(self, seconds):
        self.command('r' + str(round(seconds * self.hz)))

    def write(self, data):
        self.command('w' + data.hex())
        return len(data)

    def read(self, count):
        self.command('r1' if self.rx else 'r2048')
        data = bytes(self.rx[:count])
        del self.rx[:count]
        return data

    def expect(self, wanted, seconds=0.5):
        got = b''
        end = self.monotonic() + seconds
        while len(got) < len(wanted) and self.monotonic() < end:
            got += self.read(len(wanted) - len(got))
        if got != wanted:
            raise ValueError(f'at cycle {self.cycles}: expected {wanted!r}, received {got!r}')

    def quiet(self, seconds):
        self.sleep(seconds)
        if self.rx:
            raise ValueError(f'unexpected serial output {self.rx!r}')
