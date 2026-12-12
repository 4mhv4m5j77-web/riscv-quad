"""Check model exit status, signatures, trap traces and the last executed instruction."""
from pathlib import Path
import subprocess
import sys

# Image, arguments, status, signature, trace length, first trace record and diagnostic.
cases = {
    'signature': ('elf_smoke', [], 0, '11223344', 8, '', ''),
    'hart-default': ('num_harts', [], 0, '00000001', 7, '', ''),
    'hart-one': ('num_harts', ['--num-harts', '1'], 0, '00000001', 7, '', ''),
    'hart-four': ('num_harts', ['--num-harts', '4'], 0, '00000004', 25, '', ''),
    'too-many-harts': ('num_harts', ['--num-harts', '5'], 3, '', 0, '', ''),
    'exit-byte': ('sim_exit_byte', [], 0, '', 3, '', ''),
    'exit-half': ('sim_exit_half', [], 0, '', 3, '', ''),
    'instruction-limit': ('elf_smoke', ['--max-insns', '7'], 2, '', 7, '', 'max-insns exceeded'),
    'elf-entry': ('entry_multiseg', [], 0, '55667788', 8, 'hart0 pc=0x40001000 ', ''),
    'illegal-word': ('verbatim_illegal', ['--max-insns', '1'], 2, '', 1,
                     'hart0 trap pc=0x40000000 cause=2', ''),
    'bad-halt-address': ('elf_smoke', ['--halt-addr', '0x10000'], 3, '', 0, '', 'halt address outside'),
    'bad-signature': ('elf_smoke', ['--sig-begin', '0x10000', '--sig-end', '0x10004'],
                      3, '', 8, '', 'bad or missing signature range'),
    'trap-loop': ('trap_loop', ['--max-insns', '7'], 2, '', 7, 'hart0 trap pc=0x40000000 cause=2',
                  'max-insns exceeded, pc=0x00000000'),
    'tohost': ('tohost', ['--halt-tohost'], 0, '', 4, '', ''),
}


def run(name):
    image, args, status, signature, length, first, diagnostic = cases[name]
    directory = Path('build/model-images')
    trace = directory / (name + '.trace')
    sig = directory / (name + '.sig')
    trace.unlink(missing_ok=True)
    sig.unlink(missing_ok=True)
    cmd = ['build/model-cli', '--elf', directory / (image + '.elf'), '--trace', trace, '--max-insns', '100']
    if signature or name == 'bad-signature':
        cmd += ['--sig', sig]
    result = subprocess.run(cmd + args, stderr=subprocess.PIPE, text=True, timeout=20)
    if result.returncode != status or diagnostic not in result.stderr:
        raise ValueError(f'{name} returned {result.returncode}, stderr {result.stderr!r}')
    if signature and sig.read_text().splitlines() != [signature]:
        raise ValueError(f'{name} signature differs from {signature}')
    lines = trace.read_text().splitlines() if trace.exists() else []
    if len(lines) != length or (first and not lines[0].startswith(first)):
        raise ValueError(f'{name} unexpected trace in {trace} ({len(lines)} instructions)')
    if name == 'trap-loop' and lines[1:] != ['hart0 trap pc=0x00000000 cause=2'] * 6:
        raise ValueError(f'wrong trap vector or cause in {trace}')


if __name__ == '__main__':
    run(sys.argv[1])
