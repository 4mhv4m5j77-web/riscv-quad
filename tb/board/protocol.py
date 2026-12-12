"""Compare both sides of the stop-and-wait loader protocol, in order."""
from pathlib import Path
import struct
import sys
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'scripts'))
import send_image as sender
from wire import exact, require

START = sender.START_MESSAGE


def check_image(image):
    require(len(image) > 20, 'short image')
    magic, size, base, entry, crc = struct.unpack('<5I', image[:20])
    require(magic == 0x524d4331 and size == len(image) - 20 and size <= 16 << 20, 'invalid image length')
    require(0x40000000 <= base <= entry < base + size <= 0x50000000 and entry % 4 == 0,
            'invalid image address')
    require(zlib.crc32(image[20:], zlib.crc32(image[:16])) == crc, 'invalid image checksum')


def ack(seq):
    return bytes((sender.ACK, seq))


def header(trace, image):
    exact(trace.wrote(sender.frame(sender.HEADER, 0, image[:20])).data, ack(0))


def launched(trace, image):
    header(trace, image)
    n = sender.DATA_PER_FRAME
    seq = 0
    for at in range(20, len(image), n):
        seq = (seq + 1) % 256
        exact(trace.wrote(sender.frame(sender.DATA, seq, image[at:at+n])).data, ack(seq))
    poll = sender.frame(sender.STATUS, seq)
    while True:
        reply = trace.wrote(poll).data
        if reply != b'RB':
            exact(reply, b'R\x06')
            break
    launch = trace.wrote(sender.frame(sender.LAUNCH, seq))
    exact(launch.data[:2], ack(seq))
    return launch


def partial_frames(image, index):
    # One accepted data frame, then part of the next, still inside the 100 ms byte timeout.
    size = 24 + 9 * index
    yield sender.HEADER, 0, image[:20]
    yield sender.DATA, 1, image[20:20+size]


def partial_tail(image, index):
    size = 24 + 9 * index
    data = image[20+size:20+size+128]
    frame = sender.frame(sender.DATA, 2, data)
    count = 7 + index * 3
    require(count < 5 + len(data), 'partial frame needs a longer image')
    return frame[:count]


def transfer(trace, image, index):
    for kind, seq, data in partial_frames(image, index):
        exact(trace.wrote(sender.frame(kind, seq, data)).data, ack(seq))
    part = trace.wrote(partial_tail(image, index))
    exact(part.data, b'')
    return part.time


def program(got, expected):
    for pos, (byte, wanted) in enumerate(zip(got, expected)):
        if wanted != ord('?') and byte != wanted:
            want, found = expected[pos:pos+20], got[pos:pos+20]
            raise ValueError(f'program byte {pos}: expected {want!r}, got {found!r}')
    require(len(got) == len(expected), f'program length {len(got)}, expected {len(expected)}')


def reset(trace, expected=None, launch=None):
    low = trace.take('drop')
    high = trace.take('raise')
    require(0.049 <= high.time - low.time <= 0.098, 'reset low time')
    require(high.data.endswith(START), 'missing or damaged loader start at reset')
    end = high.offset + len(high.data)
    require(0 <= trace.received(end) - high.time <= 0.068, 'late loader start after raise')
    require(trace.spans[trace.index].time - high.time >= 0.115, 'short observation after reset')
    late = high.data[:-len(START)]
    if expected is None:
        exact(low.data + late, b'')
        return
    require(high.time - launch.time >= 0.952, 'cut before the launch delay expired')
    before = launch.data[2:] + low.data
    # A complete byte read before the raise can never be the damaged cut byte.
    program(before, expected[:len(before)])
    prefix = before + late
    require(0 < len(prefix) <= len(expected), 'missing or overlong program prefix')
    require(prefix[:1] == expected[:1], 'no recognizable program output before cut')
    if late:
        program(prefix[:-1], expected[:len(prefix)-1])
    if len(prefix) == len(expected) and (prefix[-1] == expected[-1] or expected[-1] == ord('?')):
        program(prefix, expected)
        return 'finished'
    return 'running' if prefix.endswith(b'\n') and expected[len(prefix)-1] == 10 else 'printing'


def bare_recording(raw, expected, size):
    """RX alone: one banner, all frame ACKs, status polls, launch ACK, entire program."""
    exact(raw[:len(START)], START)
    frames = (size - 20 + sender.DATA_PER_FRAME - 1) // sender.DATA_PER_FRAME
    answers = b''.join(ack(i % 256) for i in range(frames + 1))
    pos = len(START)
    exact(raw[pos:pos + len(answers)], answers)
    pos += len(answers)
    while raw.startswith(b'RB', pos):
        pos += 2
    exact(raw[pos:pos+4], b'R\x06' + ack(frames % 256))
    program(raw[pos+4:], expected)
