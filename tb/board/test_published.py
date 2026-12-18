"""Compare both board sessions with the published numbers and program inputs."""
from hashlib import sha256
import os
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
import time

from plan import PROGRAMS, ROOT
from protocol import START, check_image
from shell import CLOCK_MHZ, MNIST_OUTPUTS, SLEEP_TOLERANCE_MS
from wire import require

RECORDS = Path('docs/recordings')
SESSION = RECORDS / '2026-12-17'
EARLIER = RECORDS / '2026-12-11'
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


def rejudge(session):
    # The programming tools saved this banner separately from the session.
    path = session / 'after-programming.bin'
    require(path.read_bytes() == START, f'{path}: expected exactly one loader start message')
    cmd = [sys.executable, '-B', ROOT / 'tb/board/session.py', '--rejudge', session]
    result = subprocess.run(cmd, stdout=subprocess.PIPE, text=True)
    require(result.returncode == 0, f'{session}: {result.stdout}')
    verdict = result.stdout.removesuffix('\n')
    return verdict, dict(field.split('=') for field in verdict.split(', ')[1:])


def report():
    verdict, fields = rejudge(SESSION)
    quoted(README, r'^    python3 tb/board/session\.py --rejudge (\S+)$', str(SESSION))
    quoted(README, r'^    (PASS board-session: board, .+)$', verdict)
    for doc in (README, Path('README.md'), Path('docs/board.md'), Path('docs/testing.md')):
        quoted(doc, r'\b(\d+) resets\b', fields['resets'])

    fast, slow = cycles('mnist_mt'), cycles('mnist_st')
    perf = Path('docs/performance.md')
    quoted(perf, r'\[recordings\]\(recordings/([^/]+)/\)', SESSION.name)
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

    # The README gives the earlier verdict as the same line with only dense changed.
    earlier, old = rejudge(EARLIER)
    quoted(README, r'`--rejudge ([^`]+)`', str(EARLIER))
    quoted(README, r'the line above with `dense=([\d.]+x)`', old['dense'])
    quoted(README, r'measured ([\d.]+) times on the dense network', old['dense'].removesuffix('x'))
    expected = verdict.replace("dense=" + fields['dense'], "dense=" + old['dense'])
    require(earlier == expected, f'{EARLIER}: expected {expected}, found {earlier}')


def patterns():
    for session in (SESSION, EARLIER):
        for name, folder in PROGRAMS.items():
            path = session / 'inputs' / (name + '.txt')
            expected = RECORDS / folder / 'expected.txt'
            require(path.read_bytes() == expected.read_bytes(), f'{path} differs from {expected}')


def check_images(session, hashes):
    for name, digest in hashes.items():
        path = session / 'inputs' / (name + '.img')
        require(sha256(path.read_bytes()).hexdigest() == digest, f'{path}: SHA-256 mismatch')


def images():
    # Check the saved images independently of the frame hashes in the session logs.
    check_images(SESSION, {
        'atomics_mt': '7864069abe70e49ab80dc326e80993b9fd5c14c560def783b027d3cf87ceec6f',
        'mnist_mt': '34ea3f0ee87e51edc449fc7c81d69340b2edca2704f5e3f665725758639fe63d',
        'mnist_st': 'c78fe494c2097cdab5770994b0d40b94bf52692e85185ddd3750627c567edc92',
        'nuttx': 'f90ae92871ef22402d0a6e339bb6a86f5b287b287b57273d1b63953bf53d7e1e',
    })
    check_images(EARLIER, {
        'atomics_mt': '093f4ea1cbb8c0b475dfa5903bad5765bb2e07e97c92244567c0036713bd03b3',
        'mnist_mt': '1871bf6a57430eacdc56ed086d74d20b7ff0f8816ce7ca8966aade5ad0eecbde',
        'mnist_st': '5400d9a2cfa8f0623878beb67610e357fefabc0b9ba88a8450248f99146840c3',
        'nuttx': 'b19b203dff429c2b878d18c7b242024a9993ffa7cc81d770e35e52239de07645',
    })


def require_recorded_compiler():
    gcc = os.environ.get('CROSS', 'riscv64-unknown-elf-') + 'gcc'
    version = subprocess.check_output([gcc, '--version'], text=True).splitlines()[0]
    if not re.fullmatch(r'riscv64-unknown-elf-gcc \([^()]*ubuntu[^()]*\) 13\.2\.\d+', version):
        print(f'image comparison needs Ubuntu riscv64-unknown-elf-gcc 13.2, found {version}')
        sys.exit(77)


def bare_metal():
    require_recorded_compiler()
    for name in PROGRAMS:
        path = SESSION / 'inputs' / (name + '.img')
        built = Path('build') / path.name
        require(path.read_bytes() == built.read_bytes(), f'{path} differs from {built}')


def nuttx():
    require_recorded_compiler()
    saved = (SESSION / 'inputs/nuttx.img').read_bytes()
    built = Path('build/nuttx.img').read_bytes()
    # nuttx/build.sh dates the image with the last commit under nuttx/. The CRC covers that date.
    epoch = subprocess.check_output(['git', '-C', ROOT / 'nuttx', 'log', '-1', '--format=%ct', '--', '.'],
                                    text=True)
    date = time.strftime('%b %e %Y %T', time.gmtime(int(epoch.strip() or 0))).encode('ascii')
    recorded = b'Dec 17 2026 18:56:53'
    require(saved.count(recorded) == 1, 'expected one build date in the recorded NuttX image')
    expected = saved.replace(recorded, date)
    check_image(saved)
    check_image(built)
    require(built[:16] == expected[:16] and built[20:] == expected[20:],
            'build/nuttx.img differs from the recording with the expected build date')


if __name__ == '__main__':
    checks = {'report': report, 'patterns': patterns, 'images': images, 'bare-metal': bare_metal,
              'nuttx': nuttx}
    checks[sys.argv[1]]()
