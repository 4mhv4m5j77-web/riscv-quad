"""Expected program output on the simulator and the board."""
from pathlib import Path
import re


def historical_recordings():
    root = Path(__file__).resolve().parents[2] / 'docs/recordings'
    archive = root / 'before-interrupts'
    return archive if archive.is_dir() else root


def hello(text):
    lines = text.splitlines(keepends=True)
    cores = [f'hello from core {i}\n'.encode() for i in range(4)]
    if sorted(lines[:-1]) != cores or lines[-1:] != [b'all four cores are done\n']:
        raise ValueError(f'unexpected hello output {text!r}')


def mnist(text, board):
    expected = Path('docs/recordings/mnist-four-cores/expected.txt').read_bytes()
    prefix, perf = expected.split(b'perf cyc=')
    if board:
        match = re.fullmatch(re.escape(prefix) + rb'perf cyc=([0-9a-f]{16})\n', text)
        if not match or int(match[1], 16) == 0:
            raise ValueError(f'unexpected board MNIST output {text!r}')
    elif text != prefix:
        raise ValueError(f'unexpected MNIST output {text!r}')
