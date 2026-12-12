"""Check the old boot and program bytes together, also identifying the bad startup in each."""
import sys

from plan import PROGRAMS, ROOT
from protocol import START, bare_recording, program
from wire import require


sys.path.insert(0, str(ROOT / 'tb/host'))
from output import historical_recordings


def main():
    for name, folder in PROGRAMS.items():
        size = (ROOT / 'build' / (name + '.img')).stat().st_size
        path = historical_recordings() / folder
        expected = (path / 'expected.txt').read_bytes()
        for i in range(1, 4):
            boot = (path / f'boot-{i}.txt').read_bytes()
            text = (path / f'program-{i}.txt').read_bytes()
            program(text, expected)
            require(boot[:len(START)] != START, 'expected corrupt historical startup')
            try:
                # The old recorders did not save frame replies. Each already fails at its first byte.
                bare_recording(boot + text, expected, size)
            except ValueError as exc:
                require(str(exc).startswith('byte 0:'), 'expected failure at the first byte')
                print(f'rejected {folder}/{i}: {exc}')
            else:
                raise ValueError('accepted old boot and program')


if __name__ == '__main__':
    main()
