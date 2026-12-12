#!/usr/bin/env python3
"""Run Sail on every selected ELF and write their reference signatures together."""
from pathlib import Path
import subprocess
import sys

sys.dont_write_bytecode = True
from programs import ARCH, build, programs, signature, symbols


def main(sail, output=ARCH / 'signatures.txt'):
    lines = ['# Sail signatures, in increasing address order.']
    for src in programs():
        elf = build(src)
        sig = elf.with_suffix('.sail')
        sig.unlink(missing_ok=True)
        sym = symbols(elf)
        stop = hex(sym['signature_dump'])
        # Sail writes a signature even on an instruction limit. Stop just after the tohost store.
        with elf.with_suffix('.sail.log').open('w') as log:
            subprocess.run([sail, '--config', ARCH / 'sail.json', '--stop-at-pc', stop,
                            '--signature-granularity', '4', '--test-signature', sig, elf],
                           stdout=log, stderr=subprocess.STDOUT, check=True, timeout=60)
        lines.append('[' + src.stem + ']')
        words = signature(sig)
        if 4 * len(words) != sym['end_signature'] - sym['begin_signature']:
            raise ValueError(f'{src} has the wrong number of signature words')
        lines.extend(' '.join(words[i:i + 12]) for i in range(0, len(words), 12))
    Path(output).write_text('\n'.join(lines) + '\n')


if __name__ == '__main__':
    main(*sys.argv[1:])
