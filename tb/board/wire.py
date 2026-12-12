"""One reader records every byte, including reads inside the public image sender."""
from bisect import bisect_left
from dataclasses import dataclass
from hashlib import sha256
import json
import math


def signature(data):
    return sha256(data).hexdigest()


class Wire:
    def __init__(self, port, clock, directory):
        self.port = port
        self.now = clock.monotonic
        self.deadline = self.now() + 19 * 60
        self.directory = directory
        self.file = None

    def start(self, name):
        self.name = name
        self.file = (self.directory / (name + '.bin')).open('xb')
        self.raw = bytearray()
        self.events = []
        self.errors = []
        self.mark('begin')

    def finish(self):
        self.mark('end')
        self.file.close()
        events = ',\n'.join(json.dumps(row) for row in self.events)
        text = '{\n"events": [\n' + events + '\n],\n"errors": ' + json.dumps(self.errors) + '\n}\n'
        (self.directory / (self.name + '.json')).write_text(text)

    def mark(self, event):
        self.events.append([event, self.now(), len(self.raw)])

    def read(self, count):
        if self.now() >= self.deadline:
            raise TimeoutError('session time limit')
        data = self.port.read(count)
        if data:
            self.file.write(data)
            self.file.flush()
            self.raw.extend(data)
            self.mark('rx')
        return data

    def write(self, data):
        self.mark(signature(data))
        sent = self.port.write(data)
        if sent != len(data):
            raise OSError(f'short write ({sent} of {len(data)})')

    def collect(self, until):
        while self.now() < until:
            self.read(256)

    def until(self, condition, seconds):
        end = self.now() + seconds
        while not condition() and self.now() < end:
            self.read(256)
        return condition()

    def pulse(self):
        self.mark('drop')
        self.port.lines(False)
        try:
            self.collect(self.now() + 0.050)
        finally:
            self.mark('raise')
            self.port.lines(True)
        self.collect(self.now() + 0.12)


def require(test, message):
    if not test:
        raise ValueError(message)


def exact(got, wanted):
    if got != wanted:
        pos = next((i for i, (x, y) in enumerate(zip(got, wanted)) if x != y), min(len(got), len(wanted)))
        raise ValueError(f'byte {pos}: expected {wanted[pos:pos+24]!r}, got {got[pos:pos+24]!r}')


@dataclass
class Span:
    event: str
    time: float
    offset: int
    data: bytes


class Trace:
    """Bytes after each host action, with the time each read returned."""
    def __init__(self, raw, events):
        require(events and events[0][0] == 'begin' and events[0][2] == 0, 'missing start of recording')
        require(events[-1][0] == 'end' and events[-1][2] == len(raw), 'incomplete recording')
        self.spans = []
        self.reads = []
        pos, stamp = 0, -1
        for kind, t, end in events:
            require(math.isfinite(t) and t >= stamp, 'invalid event time')
            if kind == 'rx':
                require(pos < end <= len(raw), 'invalid read offset')
                self.reads.append((end, t))
            else:
                require(end == pos, 'unrecorded bytes')
                if self.spans:
                    prev = self.spans[-1]
                    prev.data = raw[prev.offset:end]
                self.spans.append(Span(kind, t, end, b''))
            pos, stamp = end, t
        self.index = 0
        exact(self.take('begin').data, b'')

    def take(self, kind):
        require(self.index < len(self.spans) and self.spans[self.index].event == kind,
                'missing or unexpected host action: ' + kind[:16])
        result = self.spans[self.index]
        self.index += 1
        return result

    def wrote(self, data):
        try:
            return self.take(signature(data))
        except ValueError as exc:
            raise ValueError(f'expected write of {len(data)} bytes starting {data[:5]!r}') from exc

    def received(self, end):
        return self.reads[bisect_left(self.reads, (end,))][1]

    def done(self):
        self.take('end')
        require(self.index == len(self.spans), 'events after end')
