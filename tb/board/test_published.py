"""Compare the December board session with the published numbers and program inputs."""
import os
from pathlib import Path
import re
from statistics import median
import subprocess
import sys

from plan import PROGRAMS, ROOT
from protocol import START
from shell import CLOCK_MHZ, MNIST_OUTPUTS, SLEEP_TOLERANCE_MS
from wire import require

RECORDS = Path('docs/recordings')
SESSION = RECORDS / '2026-12-11'
README = RECORDS / 'README.md'


def quoted(path, pattern, *expected):
    found = [m.groups() for m in re.finditer(pattern, path.read_text(), re.MULTILINE)]
    require(found == [expected], f'{path}: expected {expected}, found {found}')


def cycles(name):
    counts = []
    for i in range(1, 4):
        path = SESSION / f'{name}-{i}.bin'
        match = re.search(rb'\nperf cyc=([0-9a-f]{16})\n\Z', path.read_bytes())
        require(match, f'{path}: missing final cycle count')
        counts.append(int(match[1], 16))
    return median(counts)


def report():
    path = SESSION / 'after-programming.bin'
    require(path.read_bytes() == START, f'{path}: expected exactly one loader start message')
    cmd = [sys.executable, '-B', ROOT / 'tb/board/session.py', '--rejudge', SESSION]
    result = subprocess.run(cmd, stdout=subprocess.PIPE, text=True)
    require(result.returncode == 0, result.stdout)
    verdict = result.stdout.removesuffix('\n')
    quoted(README, r'^    (PASS board-session: board, .+)$', verdict)
    fields = dict(field.split('=') for field in verdict.split(', ')[1:])
    for doc in (README, Path('README.md'), Path('docs/board.md'), Path('docs/testing.md')):
        quoted(doc, r'\b(\d+) resets\b', fields['resets'])

    fast, slow = cycles('mnist_mt'), cycles('mnist_st')
    perf = Path('docs/performance.md')
    quoted(perf, r'^\|\s*\| Simulated \| On the board \| at (\d+) MHz \|$', str(CLOCK_MHZ))
    for label, count in [('four cores', fast), ('one core working, three waiting', slow)]:
        quoted(perf, rf'^\| this chip, {label} \| [\d,]+ \| ([\d,]+) \| (\d+) ms \|$',
               f'{count:,}', str(round(count / (CLOCK_MHZ * 1000))))
    quoted(README, r'([\d,]+) clock cycles .*?one-core one ([\d,]+): four cores were ([\d.]+) times',
           f'{fast:,}', f'{slow:,}', f'{slow / fast:.1f}')

    quoted(README, r'got all (\d+) outputs right each time', str(MNIST_OUTPUTS))
    quoted(README, r'`sleep 1` took one second .*?within (\d+) ms', str(SLEEP_TOLERANCE_MS))
    speeds = [fields[mode].removesuffix('x') for mode in ('dense', 'sparse')]
    quoted(README, r'([\d.]+) times as fast as one on the\s+dense network and ([\d.]+) times on the sparse',
           *speeds)
    quoted(Path('nuttx/README.md'), r'board it was ([\d.]+) and ([\d.]+) times', *speeds)


def patterns():
    for name, folder in PROGRAMS.items():
        path = SESSION / 'inputs' / (name + '.txt')
        expected = RECORDS / folder / 'expected.txt'
        require(path.read_bytes() == expected.read_bytes(), f'{path} differs from {expected}')


def images():
    gcc = os.environ['CROSS'] + 'gcc'
    version = subprocess.check_output([gcc, '--version'], text=True).splitlines()[0]
    if not re.fullmatch(r'riscv64-unknown-elf-gcc \([^()]*ubuntu[^()]*\) 13\.2\.\d+', version):
        print(f'image comparison needs Ubuntu riscv64-unknown-elf-gcc 13.2, found {version}')
        sys.exit(77)
    for name in PROGRAMS:
        path = SESSION / 'inputs' / (name + '.img')
        built = Path('build') / path.name
        require(path.read_bytes() == built.read_bytes(), f'{path} differs from {built}')


if __name__ == '__main__':
    {'report': report, 'patterns': patterns, 'images': images}[sys.argv[1]]()
