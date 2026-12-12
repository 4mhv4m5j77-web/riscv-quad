#!/usr/bin/env python3
"""Record an Arty UART session, or judge an existing session with no board attached."""
import argparse
import array
import fcntl
import json
from pathlib import Path
from statistics import median
import sys
import termios
import time

from plan import KINDS, PROGRAMS, ROOT, SAMPLE, steps
from protocol import (ack, bare_recording, check_image, launched, partial_frames, partial_tail,
                      program, reset, sender, transfer)
import shell
from wire import Trace, Wire, require, signature


def prepare(directory, images, sim):
    directory.mkdir(parents=True, exist_ok=True)
    names = {'inputs', 'session.json'}
    for label, *_ in steps(sim):
        names.update((label + '.bin', label + '.json'))
    for entry in directory.iterdir():
        require(entry.name not in names, f'recording already exists: {entry}')
    folder = directory / 'inputs'
    folder.mkdir()
    expected = {}
    programs = {}
    for name in (['serial-print'] if sim else [*PROGRAMS, 'nuttx']):
        data = (images / (name + '.img')).read_bytes()
        check_image(data)
        programs[name] = data
        (folder / (name + '.img')).write_bytes(data)
        if name != 'nuttx':
            pattern = SAMPLE
            if not sim:
                pattern = (ROOT / 'docs/recordings' / PROGRAMS[name] / 'expected.txt').read_bytes()
            require(pattern, 'empty program pattern')
            expected[name] = pattern
            (folder / (name + '.txt')).write_bytes(pattern)
    source = 'simulator' if sim else 'board'
    (directory / 'session.json').write_text(json.dumps({'source': source}) + '\n')
    return programs, expected


def last_launch(wire, image):
    seq = ((len(image) - 21) // sender.DATA_PER_FRAME + 1) % 256
    key = signature(sender.frame(sender.LAUNCH, seq))
    for event, t, pos in reversed(wire.events):
        if event == key:
            return t, pos + 2
    raise ValueError('sender returned without a launch frame')


def attempt(wire, action):
    try:
        action()
    except (SystemExit, ValueError, OSError) as exc:
        wire.errors.append(str(exc))


def run_step(w, kind, image, pattern, index, delays):
    if kind == 'open':
        w.mark('open')
        w.collect(w.now() + 0.12)
        return
    board = sender.Board(w)
    if kind in ('program', 'start', 'nuttx'):
        w.pulse()
    if kind == 'start':
        return
    if kind == 'transfer':
        def send_part():
            for frame, seq, payload in partial_frames(image, index):
                board.exchange(frame, seq, payload, [ack(seq)])
            w.write(partial_tail(image, index))
        attempt(w, send_part)
    if kind in ('program', 'recovery', 'printing', 'running', 'nuttx'):
        attempt(w, lambda: board.load(image))
    if kind in ('program', 'recovery'):
        # Keep reading on short or corrupt output. The last read can contain an extra byte.
        if not w.errors:
            tx, pos = last_launch(w, image)
            w.until(lambda: len(w.raw) >= pos + len(pattern), 5)
            # Use the time the first part of the atomics output reached this host.
            stamp = next((t for e, t, at in w.events if e == 'rx' and at >= pos + 60), None)
            if stamp is not None:
                delays.append(stamp - tx)
        else:
            w.collect(w.now() + 5)
        w.collect(w.now() + 0.15)
    if kind == 'running' and not w.errors:
        _, pos = last_launch(w, image)
        w.until(lambda: len(w.raw) >= pos + 7, 4)
        w.collect(w.now() + 0.003 * index)
    if kind == 'printing' and not w.errors:
        tx, _ = last_launch(w, image)
        # Put the raise inside the line, using this board's earlier full run.
        delay = median(delays) if delays else 1.020
        w.collect(tx + delay + (index - 3) * 0.001 - 0.050)
    if kind == 'idle':
        w.collect(w.now() + 0.006 * index)
    if kind in KINDS:
        w.pulse()
    if kind == 'nuttx':
        shell.interact(w)


def record(port, clock, out, programs, expected, sim=False):
    wire = Wire(port, clock, out)
    delays = {name: [] for name in programs}
    for label, kind, name, index in steps(sim):
        wire.start(label)
        try:
            if wire.now() >= wire.deadline:
                raise TimeoutError('session time limit')
            run_step(wire, kind, programs.get(name), expected.get(name), index, delays.get(name))
        except (OSError, ValueError, SystemExit) as exc:
            wire.errors.append(str(exc))
        finally:
            wire.finish()
    return judge(out)


def judge(out):
    manifest = json.loads((out / 'session.json').read_text())
    if 'open_error' in manifest:
        return 'FAIL board-session: open port ' + manifest['open_error']
    source = manifest['source']
    require(source in ('board', 'simulator'), 'unknown source')
    sim = source == 'simulator'
    folder = out / 'inputs'
    counts = dict.fromkeys(KINDS, 0)
    passed = 0
    speeds = {}
    failures = []
    ready = False
    first = last = None
    for label, kind, name, index in steps(sim):
        try:
            info = json.loads((out / (label + '.json')).read_text())
            raw = (out / (label + '.bin')).read_bytes()
            trace = Trace(raw, info['events'])
            begin, end = trace.spans[0].time, trace.spans[-1].time
            require(last is None or begin >= last, 'recordings overlap or are out of order')
            first = begin if first is None else first
            last = end
            require(end - first < 20 * 60, 'session exceeded 20 minutes')
            if info['errors']:
                failures.append(label + ' ' + ', '.join(info['errors']))
            if kind == 'open':
                trace.take('open')  # May include an unsolicited boot when the port was opened.
            if name:
                image = (folder / (name + '.img')).read_bytes()
                check_image(image)
                if name != 'nuttx':
                    expected = (folder / (name + '.txt')).read_bytes()
                    require(expected, 'missing program pattern')
            if kind in ('program', 'start'):
                reset(trace)
            if kind in ('program', 'recovery'):
                launch = launched(trace, image)
                if kind == 'program':
                    bare_recording(raw, expected, len(image))
                else:
                    program(launch.data[2:], expected)
                require(trace.spans[-1].time - trace.received(launch.offset + len(launch.data)) >= 0.14,
                        'short quiet interval after program')
            if kind in KINDS:
                require(ready or kind != 'idle', 'no preceding idle loader')
                if kind in ('printing', 'running'):
                    launch = launched(trace, image)
                    observed = reset(trace, expected, launch)
                else:
                    if kind == 'transfer':
                        sent = transfer(trace, image, index)
                        require(trace.spans[trace.index + 1].time - sent < 0.100, 'partial frame timed out')
                    reset(trace)
                    observed = kind
            if kind == 'nuttx':
                shell.judge(trace, image, speeds, failures)
            trace.done()
            if kind in KINDS and not info['errors']:
                counts[observed] = counts.get(observed, 0) + 1
            ready = kind in (*KINDS, 'start')
            if kind == 'program' and not info['errors']:
                passed += 1
        except (OSError, ValueError, KeyError, TypeError, IndexError) as exc:
            failures.append(f'{label} {exc}')
            ready = False
    for kind in KINDS:
        if not counts[kind]:
            failures.append('no observed ' + kind + ' reset')
    result = [source, f'programs={passed}', f'resets={sum(counts.values())}',
              *(f'{k}={v}' for k, v in counts.items()),
              *(f'{k}={v}x' for k, v in speeds.items()), *failures]
    return ('FAIL' if failures else 'PASS') + ' board-session: ' + ', '.join(result)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument('--port')
    group.add_argument('--rejudge', type=Path)
    parser.add_argument('--images', type=Path)
    parser.add_argument('--out', type=Path)
    args = parser.parse_args()
    if args.rejudge and (args.images or args.out):
        parser.error('--rejudge takes only the recording directory')
    if args.port and not (args.images and args.out):
        parser.error('--port needs --images and --out')
    try:
        if args.rejudge:
            result = judge(args.rejudge)
        else:
            import serial

            class Port(serial.Serial):
                def lines(self, high):
                    bits = array.array('i', [termios.TIOCM_DTR | termios.TIOCM_RTS])
                    fcntl.ioctl(self.fileno(), termios.TIOCMBIS if high else termios.TIOCMBIC, bits)

            images, patterns = prepare(args.out, args.images, False)
            try:
                port = Port(args.port, 115200, timeout=0.002, write_timeout=1, exclusive=True)
            except OSError as exc:
                info = {'source': 'board', 'open_error': str(exc)}
                (args.out / 'session.json').write_text(json.dumps(info) + '\n')
                result = judge(args.out)
            else:
                with port:
                    result = record(port, time, args.out, images, patterns)
    except (OSError, ValueError, KeyError, TypeError) as exc:
        result = f'FAIL board-session: {exc}'
    print(result)
    return not result.startswith('PASS ')


if __name__ == '__main__':
    sys.exit(main())
