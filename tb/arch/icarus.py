"""Compare every Icarus commit with the model through the program's final store."""
import os
from pathlib import Path
import subprocess
import sys

elf = Path(sys.argv[1])
cross = os.environ['CROSS']
symbols = subprocess.check_output([cross + 'nm', elf], text=True).splitlines()
pc, = [row.split()[0] for row in symbols if row.endswith(' _pass_store')]
binary = elf.with_suffix('.bin')
subprocess.run([cross + 'objcopy', '-O', 'binary', elf, binary], check=True)
data = binary.read_bytes()
if not 0 < len(data) <= 16384:
    raise ValueError('program must fit in boot RAM')
data = data.ljust(16384, b'\0')
image = elf.with_suffix('.hex')
image.write_text(''.join(data[i:i+4][::-1].hex() + '\n' for i in range(0, len(data), 4)))
actual, expected = (elf.with_suffix('.' + k) for k in ('icarus', 'model'))
subprocess.run(['vvp', 'build/core-icarus', f'+hex={image}', f'+trace={actual}', f'+pass={pc}'], check=True)
cmd = ['build/model-cli', '--num-harts', '1', '--elf', elf, '--max-insns', '100000', '--trace', expected]
# The assembly tests store 1 for success. The model CLI returns 1 for a nonzero exit store.
if subprocess.run(cmd).returncode != 1:
    raise ValueError('unexpected model exit')
want, got = expected.read_text().splitlines(), actual.read_text().splitlines()
if not want or f'pc=0x{pc} ' not in want[-1] or len(want) != len(got):
    raise ValueError(f'incomplete retirement trace: model {len(want)}, core {len(got)}')
for i, (a, b) in enumerate(zip(want, got)):
    if a != b:
        raise ValueError(f'commit {i}: model {a!r}, core {b!r}')
