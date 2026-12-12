"""The fixed lists also tell replay which recordings must exist."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROGRAMS = {'mnist_mt': 'mnist-four-cores', 'mnist_st': 'mnist-one-core', 'atomics_mt': 'atomics'}
SAMPLE = b'running\n' + b'0123456789abcdef' * 80 + b'\ndone\n'
KINDS = ('idle', 'transfer', 'running', 'printing')


def steps(sim):
    yield 'port-open', 'open', None, 0
    names = ['serial-print'] if sim else list(PROGRAMS)
    for name in names:
        for i in range(1, 2 if sim else 4):
            yield f'{name}-{i}', 'program', name, i
    yield 'reset-start', 'start', None, 0
    for i in range(1, 3 if sim else 6):
        for kind in KINDS:
            name = 'mnist_st' if kind == 'running' else 'atomics_mt'
            yield f'reset-{i}-{kind}', kind, 'serial-print' if sim else name, i
    yield 'recovery', 'recovery', names[0], 0
    if not sim:
        yield 'nuttx', 'nuttx', 'nuttx', 0
