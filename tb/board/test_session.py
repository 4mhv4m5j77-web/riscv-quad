"""Exercise capture and replay through the loader's RX and TX pins."""
from contextlib import closing
import json
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory

from session import ROOT, judge, prepare, record, sender
from protocol import START, bare_recording
from wire import require

sys.path.insert(0, str(ROOT))
from tb.boot.serial import Line


class BoardLine(Line):
    def write(self, data):
        if data[0:2] == bytes([0xa5, sender.LAUNCH]):
            self.command('allow-launch')
        return super().write(data)


def corrupt(raw, expected, size):
    at = raw.index(b'running\n')
    examples = {
        'changed byte': raw[:at] + b'R' + raw[at+1:],
        'dropped byte': raw[:at-1] + raw[at:],
        'two start messages': START + raw,
        'scrambled start': b'PCNIAA' + raw,
        'missing program line': raw[:at] + raw[at+8:],
        'extra byte at end': raw + b'x',
    }
    bare_recording(raw, expected, size)
    for name, broken in examples.items():
        try:
            bare_recording(broken, expected, size)
        except ValueError as exc:
            print(f'rejected {name}: {exc}')
        else:
            raise ValueError(f'accepted {name}')


def cut_bytes(out):
    # Let the USB read containing the banner also deliver the last two bytes sent before reset.
    file = out / 'reset-1-printing.json'
    original = file.read_text()
    info = json.loads(original)
    events = info['events']
    high = next(i for i, event in enumerate(events) if event[0] == 'raise')
    end = events[high][2]
    require(events[high-1][0] == 'rx' and end - events[high-2][2] > 2, 'expected a burst before reset')
    events[high-1][2] -= 2
    events[high][2] -= 2
    file.write_text(json.dumps(info))
    path = file.with_suffix('.bin')
    raw = path.read_bytes()
    for changes, good in (((), True), ((1,), True), ((2, 1), False), ((3,), False)):
        changed = bytearray(raw)
        for offset in changes:
            changed[end-offset] ^= 128
        path.write_bytes(changed)
        result = judge(out)
        require(result.startswith('PASS ') == good, f'wrong verdict for cut bytes {changes}: {result}')
    path.write_bytes(raw)
    file.write_text(original)
    print('checked USB delivery across the raise and damage to the final byte')


def main(out):
    images, patterns = prepare(out, Path('build'), True)
    with closing(BoardLine('build/obj_boot/run')) as line:
        line.command('watch build/serial-print.img')
        result = record(line, line, out, images, patterns, sim=True)
    print(result, flush=True)
    require(result.startswith('PASS '), result)
    cmd = [sys.executable, '-B', 'tb/board/session.py', '--rejudge', str(out)]
    require(subprocess.check_output(cmd, text=True).splitlines() == [result], 'live and replay differ')
    raw = (out / 'serial-print-1.bin').read_bytes()
    folder = out / 'inputs'
    corrupt(raw, (folder / 'serial-print.txt').read_bytes(), (folder / 'serial-print.img').stat().st_size)
    cut_bytes(out)
    file = out / 'reset-1-idle.json'
    original = file.read_text()
    for elapsed, reason in ((0.055, None), (0.080, 'late loader start after raise')):
        info = json.loads(original)
        events = info['events']
        high = next(e[1] for e in events if e[0] == 'raise')
        for event in events:
            if event[0] == 'rx':
                event[1] = high + elapsed
        file.write_text(json.dumps(info))
        result = judge(out)
        require(reason in result if reason else result.startswith('PASS '), result)
    info = json.loads(original)
    low, high = [e for e in info['events'] if e[0] in ('drop', 'raise')]
    low[1] = high[1] - 0.001
    file.write_text(json.dumps(info))
    require('reset-1-idle reset low time' in judge(out), 'accepted a 1 ms reset pulse')
    file.write_text(original)
    print('checked pulse length and banner arrival time measured from the raise')


if __name__ == '__main__':
    with TemporaryDirectory(dir='build') as directory:
        main(Path(directory))
