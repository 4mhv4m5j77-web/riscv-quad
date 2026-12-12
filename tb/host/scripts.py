"""Exercise the host commands, the saved serial recordings and program output."""
from functools import reduce
import operator
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import zlib

from output import hello, historical_recordings, mnist

WORK = Path('build/host')
WORK.mkdir(exist_ok=True)
RECORDS = historical_recordings()
START = b'riscv-quad uart-loader v2\n'


def run(cmd, rc=0, **kw):
    result = subprocess.run(cmd, capture_output=True, **kw)
    if result.returncode != rc:
        raise ValueError(f'{cmd}: exit {result.returncode}, expected {rc}\n'
                         f'{result.stdout!r}\n{result.stderr!r}')
    return result.stdout


def script(name, *args, rc=0):
    return run([sys.executable, 'scripts/' + name + '.py', *args], rc)


def images():
    source, image = WORK / 'program.bin', WORK / 'program.img'
    data = bytes(range(19))
    source.write_bytes(data)
    args = ('--base', '0x4fffffed', '--entry', '0x4ffffff0')
    script('mkimage', source, image, *args)
    body = struct.pack('<4I', 0x524d4331, 19, 0x4fffffed, 0x4ffffff0)
    if image.read_bytes() != body + struct.pack('<I', zlib.crc32(body + data)) + data:
        raise ValueError('incorrect header, checksum or payload')
    for flag, value in [('--entry', '0x40000001'), ('--entry', '0x40000014'),
                        ('--base', '0x3ffffffc'), ('--base', '0x4ffffff0')]:
        script('mkimage', source, image, flag, value, rc=1)
    for size in [0, 16*1024*1024+1]:
        with source.open('wb') as f:
            f.truncate(size)
        script('mkimage', source, image, rc=1)


def boot_hex():
    source, hexfile = WORK / 'rom.bin', WORK / 'rom.hex'
    for size in (19, 16384, 16385):
        data = (bytes(range(256)) * 65)[:size]
        source.write_bytes(data)
        script('boot_hex', source, hexfile, rc=int(size > 16384))
        if size <= 16384:
            lines = hexfile.read_text().splitlines()
            if len(lines) != 1024 or any(not re.fullmatch('[0-9a-f]{32}', x) for x in lines):
                raise ValueError('invalid boot RAM geometry')
            if b''.join(bytes.fromhex(x)[::-1] for x in lines) != data.ljust(16384, b'\0'):
                raise ValueError('boot RAM contents differ')


def compressed(malformed):
    elf = WORK / 'code.elf'
    cross = os.environ['CROSS']
    for name, insn in [('plain', '.option norvc\naddi a0,zero,1'), ('short', 'c.nop\nc.nop')]:
        src = WORK / 'code.S'
        src.write_text('.text\n.globl _start\n_start:\n' + insn + '\n')
        run([cross + 'gcc', '-march=rv32ic', '-mabi=ilp32', '-nostdlib', src, '-o', elf])
        if malformed:
            data = bytearray(elf.read_bytes())
            table, = struct.unpack_from('<I', data, 32)
            size, count = struct.unpack_from('<HH', data, 46)
            for i in range(count):
                at = table + i*size
                if struct.unpack_from('<I', data, at + 8)[0] & 4:
                    struct.pack_into('<I', data, at + 16, len(data) + 100)
            elf.write_bytes(data)
            script('check_no_compressed', elf, rc=1)
            return
        script('check_no_compressed', elf, rc=int(name == 'short'))
    elf.write_bytes(b'not an ELF')
    script('check_no_compressed', elf, rc=1)


def recordings(folder, index):
    root = RECORDS / folder
    exp, boot, app = root / 'expected.txt', root / f'boot-{index}.txt', root / f'program-{index}.txt'
    # These nine recordings used the previous loader. Preserve all bytes around its banner.
    old = b'riscv-mcore uart-loader v1\n'
    prefix = boot.read_bytes()
    if folder == 'atomics' and index in ('2', '3'):
        if prefix.split(old, 1)[0] not in (b'v1\n', b'loader v1\n'):
            raise ValueError('expected a truncated banner')
    elif b'trap' not in prefix or not prefix.lstrip().startswith(b'P'):
        raise ValueError('expected interleaved crash output')
    if old not in prefix:
        raise ValueError('missing complete start message')
    if not re.fullmatch(b'[0-9a-f]'.join(map(re.escape, exp.read_bytes().split(b'?'))), app.read_bytes()):
        raise ValueError('program output differs from the saved expectation')
    sys.path.insert(0, str(Path('scripts').resolve()))
    import check_recording
    from unittest.mock import patch
    with patch.object(check_recording, 'START_MESSAGE', old):
        result = check_recording.problem(prefix + app.read_bytes(), exp.read_bytes())
        if not result or 'before the loader' not in result:
            raise ValueError(result)
        if problem := check_recording.problem(old + app.read_bytes(), exp.read_bytes()):
            raise ValueError(problem)


def amo_line(values):
    signed = lambda v: v if v < 0x80000000 else v - 2**32
    result = [reduce(operator.xor, values), reduce(operator.or_, values), reduce(operator.and_, values),
              min(values, key=signed), max(values, key=signed), min(values), max(values)]
    names = ('xor', 'or', 'and', 'min', 'max', 'minu', 'maxu')
    return ('amo ' + ' '.join(f'{key}={v:08x}' for key, v in zip(names, result)) + '\n').encode()


def atomics_history():
    doc = (RECORDS / 'README.md').read_text()
    old = [int(v, 16) for v in re.findall(r'`0x([0-9a-f]{8})`', doc)]
    if len(old) != 4:
        raise ValueError('expected four recorded AMO operands in the README')
    previous = amo_line(old)
    reference = (RECORDS / 'atomics/expected.txt').read_bytes().split(b'obs scfail=')[0]
    current = amo_line([0x8000f713, 0x7000fb25, 0xc000fd49, 0x3000fe81])
    if reference.count(previous) != 1 or previous == current:
        raise ValueError('recorded AMO results disagree with the historical inputs')
    actual = run(['build/sim', 'build/atomics_mt.elf'])
    if actual != reference.replace(previous, current):
        raise ValueError(f'current atomic program output {actual!r}')


def recording_cli(crash):
    exp, recording = WORK / 'expected', WORK / 'recording'
    exp.write_bytes(b'value=?????\n')
    if crash:
        recording.write_bytes(START + b'value=PANIC\n')
        script('check_recording', exp, recording, rc=1)
        return
    good = START * 2 + b'\x06\xa5\x15\xffRB' + b'value=12345\n'
    for data in [good, good + b'!', good[1:], good[:-1], good.replace(b'RB', b'R?')]:
        recording.write_bytes(data)
        script('check_recording', exp, recording, rc=int(data != good))


def address_range():
    cmd = ['build/sim', '--max-cycles', '100000', 'build/ddr-range.elf']
    result = subprocess.run(cmd)
    if result.returncode == 37:
        raise ValueError('FAIL DDR read returned the value from another address')
    result.check_returncode()


def latency():
    section = Path('docs/performance.md').read_text().split('## Single instructions')[1]
    table = section.split('|---|---|', 1)[1].strip().split('\n\n', 1)[0]
    cycles = {}
    for row in table.splitlines():
        label, cell = (part.strip() for part in row.strip('|').split('|'))
        if label in cycles:
            raise ValueError(f'duplicate latency table label: {label}')
        cycles[label] = list(map(int, re.findall(r'\d+', cell)))
    short_mul, long_mul = cycles['multiply']
    untaken, taken = cycles['branch not taken / taken']
    add = cycles['add, and most others'][0]
    expected = {'add': add, 'mul by 0': short_mul, 'mul by 0x12345678': long_mul,
                'div': cycles['divide'][0], 'jump': cycles['jump'][0],
                'branch, taken': taken, 'branch, not taken': untaken,
                'device read': cycles['device register, read'][0]}
    for op, label, banks in [('load', 'load, from bank 0 / 1 / 2 / 3', range(4)),
                             ('store', 'store, to bank 0 / 1 / 2 / 3', range(4)),
                             ('amoadd.w', '`amoadd.w`, in bank 0 / 2', [0, 2])]:
        for bank, cost in zip(banks, cycles[label], strict=True):
            expected[f'{op}, bank {bank}'] = cost
    # The dependent add costs one cycle plus the load-use stall described below the table.
    expected['load, bank 0, and use it'] = expected['load, bank 0'] + add + 1
    for line in run(['build/sim', 'build/latency.elf']).decode().splitlines():
        label, value = line.rsplit(' ', 1)
        cost = expected.pop(label, None)
        if cost is None or value != f'{cost}.0':
            raise ValueError(f'FAIL latency for {label}: got {value}, expected {cost}')
    if expected:
        raise ValueError(f'FAIL missing latency measurements: {", ".join(expected)}')


def main(case):
    if case in ['hello', 'mnist']:
        data = run(['make', '--no-print-directory', '-s', 'JOBS=' + os.environ.get('JOBS', '4'), case])
        if case == 'hello':
            hello(data)
        else:
            footer = (b'These 16 pictures were chosen: they are ones the network reads correctly.\n'
                      b'Over all 10,000 test pictures it gets 96% right.\n')
            if not data.endswith(footer):
                raise ValueError(f'missing MNIST footer: {data[-160:]!r}')
            mnist(data[:-len(footer)], False)
    elif case == 'atomics-history':
        atomics_history()
    elif case == 'tools':
        cmd = ['sh', 'scripts/check_tools.sh']
        verilator = os.environ.get('VERILATOR', 'verilator')
        run([*cmd, verilator, os.environ['CROSS']])
        run([*cmd, 'missing-verilator', os.environ['CROSS']], 1)
        run([*cmd, verilator, 'missing-cross-'], 1)
    elif case.startswith('record-'):
        folder, number = case[7:].rsplit('-', 1)
        recordings(folder, number)
    else:
        cases = {
            'address-range': address_range,
            'latency': latency,
            'image': images,
            'boot-hex': boot_hex,
            'instructions': lambda: compressed(False),
            'invalid-elf-section': lambda: compressed(True),
            'recording': lambda: recording_cli(False),
            'crash-text': lambda: recording_cli(True),
        }
        cases[case]()


if __name__ == '__main__':
    main(*sys.argv[1:])
