"""Compare the reference model and the chip separately with Sail's saved words."""
import os
from pathlib import Path
import subprocess
import sys

from programs import ARCH, build, programs, signature, symbols


def main(name):
    rows = {}
    for line in (ARCH / 'signatures.txt').read_text().splitlines()[1:]:
        if line.startswith('[') and line.endswith(']'):
            key = line[1:-1]
            if key in rows:
                raise ValueError(f'duplicate signature {key}')
            rows[key] = []
        else:
            rows[key].extend(line.split())
    files = {p.stem: p for p in programs()}
    if rows.keys() != files.keys() or not all(rows.values()):
        raise ValueError('missing program or Sail signature')
    elf = build(files[name])
    cross = os.environ['CROSS']
    sym = symbols(elf)
    begin, end = (sym[s] for s in ('begin_signature', 'end_signature'))
    expected = rows[name]
    if end - begin != len(expected) * 4:
        raise ValueError(f'{name} signature spans {end-begin} bytes, Sail has {len(expected)} words')
    binary = elf.with_suffix('.bin')
    subprocess.run([cross + 'objcopy', '-O', 'binary', elf, binary], check=True)
    for machine in ['model', 'chip']:
        path = elf.with_suffix('.' + machine)
        path.unlink(missing_ok=True)
        if machine == 'model':
            subprocess.run(['build/model-cli', '--num-harts', '1', '--elf', elf, '--halt-tohost',
                            '--max-insns', '2000000', '--sig', path], check=True)
        else:
            with path.open('w') as f:
                subprocess.run(['build/obj_arch/run', binary, *[format(sym[s], 'x') for s in
                                ('rvtest_entry_point', 'signature_read', 'tohost')], str(len(expected))],
                               stdout=f, check=True)
        actual = signature(path)
        if actual != expected:
            for i, (a, b) in enumerate(zip(actual, expected)):
                if a != b:
                    raise ValueError(f'{machine} at {begin+4*i:#x} read {a}, Sail has {b}')
            raise ValueError(f'{machine} wrote {len(actual)} words, expected {len(expected)}')


if __name__ == '__main__':
    main(*sys.argv[1:])
