"""Exercise the real loader and sender through the four-core chip's UART pins."""
from pathlib import Path
import os
import subprocess
import struct
import sys
import zlib

from serial import Line, sender as s

sys.path.insert(0, str(Path('tb/host').resolve()))
import output


def ack(seq):
    return bytes([6, seq])


def packet(payload):
    header = struct.pack('<4I', 0x524d4331, len(payload), 0x40000000, 0x40000000)
    return header + struct.pack('<I', zlib.crc32(header + payload)) + payload


def exchange(line, kind, seq, data, reply):
    line.write(s.frame(kind, seq, data))
    line.expect(reply)


def status(line, seq, wanted):
    for _ in range(120):
        line.write(s.frame(s.STATUS, seq))
        line.expect(b'R')
        limit = line.monotonic() + 0.5
        final = line.read(1)
        while not final:
            if line.monotonic() >= limit:
                raise ValueError('missing status byte')
            final = line.read(1)
        if final == wanted:
            return
        if final != b'B':
            raise ValueError(f'wrong status {final.hex()}')
        line.sleep(0.02)
    raise ValueError('verification timed out')


def invalid_headers(line, header, data):
    fields = list(struct.unpack('<5I', header))
    for i, value in [(0, 0), (1, 0), (1, 0x1000001), (2, 0x3ffffffc), (2, 0x4ffffffc),
                     (2, 0xfffffff0), (3, 0x3ffffffc), (3, 0x40000001), (3, 0x40000040)]:
        bad = fields.copy()
        bad[i] = value
        exchange(line, s.HEADER, 0, struct.pack('<5I', *bad), b'RSN=hdr\n')
        line.quiet(0.15)
        line.write(s.frame(s.DATA, 1, data))
        line.quiet(0.05)
        exchange(line, s.HEADER, 0, header, ack(0))


def load_old(line):
    old = packet(b'\x6f\0\0\0' * 256)
    exchange(line, s.HEADER, 0, old[:20], ack(0))
    exchange(line, s.DATA, 1, old[20:], ack(1))
    status(line, 1, b'\x06')


def long_post(line):
    symbols = subprocess.check_output([os.environ['CROSS'] + 'nm', 'build/loader.elf'], text=True)
    words = {row.split()[-1]: int(row.split()[0], 16) for row in symbols.splitlines()
             if '__boot_' in row}
    lo = words['__boot_loadcyc_lo']
    if lo != words['__boot_entry'] + 4 or words['__boot_loadcyc_hi'] != lo + 4:
        raise ValueError('unexpected boot word layout')
    data = bytes(range(256)) * 128
    line.quiet(0.002)  # Counting from reset would include this delay.
    before = line.cycles
    exchange(line, s.HEADER, 0, packet(data)[:20], ack(0))
    after = line.cycles
    for seq, at in enumerate(range(0, len(data), s.DATA_PER_FRAME), 1):
        exchange(line, s.DATA, seq, data[at:at + s.DATA_PER_FRAME], ack(seq))
    # Ask during the CRC sweep. The loader must handle input before it finishes.
    line.write(s.frame(s.STATUS, seq))
    line.command(f'post {lo} {before} {after}')
    line.expect(b'RB')
    exchange(line, s.STATUS, seq, b'', b'R\x06')


def finish(line, image, name):
    stop = line.cycles + 80000000
    while line.exit < 0 and line.cycles < stop:
        line.command('r50000')
    if line.exit != 0:
        raise ValueError(f'{name} exit {line.exit}, tail {line.rx[-160:]!r}')
    line.command('r20000')
    entry, = struct.unpack_from('<I', image, 12)
    base, = struct.unpack_from('<I', image, 8)
    first, = struct.unpack_from('<I', image, 20 + entry - base)
    if line.first != [(entry, first)] * 4:
        raise ValueError(f'first DDR instructions: {line.first}, expected {(entry, first)}')
    data = bytes(line.rx)
    print(data.decode('ascii'))
    if name == 'hello':
        output.hello(data)
    elif name == 'mnist_mt':
        output.mnist(data, True)
    line.rx.clear()


def recover(line, board, image, fault):
    attempts = []
    replies = bytearray()
    write, read = line.write, line.read

    def send(data):
        if data[1:3] == bytes([s.DATA, 1]):
            attempts.append(data)
            if len(attempts) == 1:
                if fault == 'damaged':
                    data = data[:5] + bytes([data[5] ^ 1]) + data[6:]
                if fault == 'cut-short':
                    data = data[:17]
        write(data)

    def receive(n):
        data = read(n)
        if len(attempts) == 1:
            replies.extend(data)
            if fault == 'lost-reply':
                return b''
        return data

    line.read, line.write = receive, send
    board.load(image)
    expected = {'lost-reply': ack(1), 'damaged': b'\x15\x01', 'cut-short': b''}[fault]
    if len(attempts) != 2 or attempts[0] != attempts[1] or replies != expected:
        raise ValueError(f'{fault}: {len(attempts)} attempts, replies {replies!r}')


def reset_case(line, moment):
    image = Path('build/hello.img').read_bytes()
    if moment == 'retained':
        line.command('retained')
        symbols = subprocess.check_output([os.environ['CROSS'] + 'nm', 'build/retained.elf'], text=True)
        addr, = [row.split()[0] for row in symbols.splitlines() if row.endswith(' __bthread_ctrl')]
        for run in range(2):
            line.command('r300000')
            if line.exit != 0:
                raise ValueError(f'FAIL workers on boot RAM run {run + 1}, exit {line.exit}')
            line.command('marks ' + addr)
            if run == 0:
                line.command('reset')
        return
    if moment == 'banner':
        line.command('until banner')
    else:
        line.expect(s.START_MESSAGE, 2)
        if moment == 'transfer':
            exchange(line, s.HEADER, 0, image[:20], ack(0))
            line.write(s.frame(s.DATA, 1, image[20:])[:117])
        else:
            previous = 'mnist_mt' if moment in ('running', 'finished') else 'hello'
            if moment == 'running':
                syms = subprocess.check_output([os.environ['CROSS'] + 'nm', '-S',
                                                'build/mnist_mt.board.elf'],
                                               text=True)
                functions = {row.split()[-1]: row.split()[:2] for row in syms.splitlines()}
                # Depending on the compiler, the image loop can be inlined into the worker.
                addr, size = functions.get('infer_image', functions['mnist_mt_worker'])
                line.command(f'worker {addr} {size}')
            old = Path(f'build/{previous}.img').read_bytes()
            line.command(f'watch build/{previous}.img')
            s.Board(line).load(old)
            line.command('check-memory')
            line.command('allow-launch')
            if moment == 'finished':
                finish(line, old, previous)
            else:
                line.command('until ' + moment)
    line.command('reset')
    line.rx.clear()
    line.expect(s.START_MESSAGE, 2)
    line.command('watch build/hello.img')
    s.Board(line).load(image)
    line.command('check-memory')
    line.command('allow-launch')
    finish(line, image, 'hello')


def run(line, name):
    if name.startswith('reset-'):
        return reset_case(line, name[6:])
    line.expect(s.START_MESSAGE, 2)
    if name == 'long-post':
        return long_post(line)
    board = s.Board(line)
    program = 'mnist_mt' if name == 'mnist_mt' else 'hello'
    image = Path(f'build/{program}.img').read_bytes()
    if name in ('hello', 'mnist_mt', 'overwrite'):
        if name == 'overwrite':
            load_old(line)
        line.command('watch build/' + program + '.img')
        board.load(image)
        line.command('check-memory')
        if name == 'overwrite':
            seq = (len(image) - 20 + 1023) // 1024
            for repeat in (True, False):
                line.quiet(0.85)
                if any(pc for pc, _ in line.first):
                    raise ValueError('a core started before one second of silence')
                if repeat:
                    exchange(line, s.LAUNCH, seq, b'', ack(seq))
        line.command('allow-launch')
        finish(line, image, program)
        return
    if name == 'invalid-after-check':
        line.command('watch build/hello.img')
        exchange(line, s.HEADER, 0, image[:20], ack(0))
        seq = 0
        for at in range(20, len(image), s.DATA_PER_FRAME):
            seq = (seq + 1) % 256
            exchange(line, s.DATA, seq, image[at:at + s.DATA_PER_FRAME], ack(seq))
        status(line, seq, b'\x06')
        line.command('check-memory')
        wrong = (seq + 1) % 256
        for kind, number, data in [(s.HEADER, 0, bytes(20)), (s.DATA, wrong, b'!'),
                                   (s.STATUS, wrong, b''), (s.LAUNCH, wrong, b'')]:
            line.write(s.frame(kind, number, data))
            line.quiet(0.15)
        exchange(line, s.STATUS, seq, b'', b'R\x06')
        exchange(line, s.LAUNCH, seq, b'', ack(seq))
        line.command('allow-launch')
        finish(line, image, 'hello')
        return
    if name in ('damaged', 'cut-short', 'lost-reply'):
        recover(line, board, image, name)
        return
    if name == 'never-ready':
        line.expect(b'calib=TIMEOUT\n', 3)
        line.write(s.frame(s.HEADER, 0, image[:20]))
        line.quiet(0.2)
        return
    # A small transfer makes duplicate writes and an abandoned prefix visible in the final CRC.
    data = b'\x6f\0\0\0' * 16 if name == 'bad-checksum' else bytes(range(64))
    header = packet(data)[:20]
    exchange(line, s.HEADER, 0, header, ack(0))
    if name == 'sequence-wrap':
        data = bytes(range(256)) + b'!'
        exchange(line, s.HEADER, 0, packet(data)[:20], ack(0))
        for n, byte in enumerate(data, 1):
            exchange(line, s.DATA, n % 256, bytes([byte]), ack(n % 256))
        status(line, 1, b'\x06')
    elif name == 'invalid-header':
        invalid_headers(line, header, data)
    elif name == 'bad-checksum':
        # Change the header CRC so the payload itself is still executable.
        broken = header[:16] + bytes([header[16] ^ 1]) + header[17:]
        exchange(line, s.HEADER, 0, broken, ack(0))
        exchange(line, s.DATA, 1, data, ack(1))
        status(line, 1, b'\x15')
        line.write(s.frame(s.LAUNCH, 1))
        line.quiet(1.1)
        if any(pc for pc, _ in line.first):
            raise ValueError('a core executed the rejected image')
    elif name == 'verified-idle':
        exchange(line, s.DATA, 1, data, ack(1))
        status(line, 1, b'\x06')
        line.quiet(1.7)
        exchange(line, s.STATUS, 1, b'', b'R\x06')
        line.quiet(2.1)
        line.write(s.frame(s.STATUS, 1))
        line.quiet(0.15)
        exchange(line, s.HEADER, 0, header, ack(0))
    elif name in ('duplicate', 'restart', 'bad-type', 'bad-length'):
        exchange(line, s.DATA, 1, data[:16], ack(1))
        if name == 'duplicate':
            exchange(line, s.DATA, 1, data[:16], ack(1))
        elif name == 'restart':
            data = data[::-1]
            exchange(line, s.HEADER, 0, packet(data)[:20], ack(0))
            exchange(line, s.DATA, 1, data[:16], ack(1))
        else:
            line.write(b'\xa5\xff' if name == 'bad-type' else b'\xa5\x02\x02\x01\x04')
            line.write(s.frame(s.DATA, 2, data[16:]))
            line.quiet(0.15)
        exchange(line, s.DATA, 2, data[16:], ack(2))
        status(line, 2, b'\x06')
    else:
        if name == 'idle':
            line.expect(b'RSN=idle\n', 2.2)
        elif name == 'overflow':
            # Ignore flow control and send full data frames while the CPU checks CRCs and stores bytes.
            block = bytes(range(256)) * 4
            exchange(line, s.HEADER, 0, packet(block * 32)[:20], ack(0))
            line.write(b''.join(s.frame(s.DATA, i, block) for i in range(1, 33)))
            line.sleep(0.2)
            replies = bytes(line.rx)
            line.rx.clear()
            seq = 1
            while replies.startswith(ack(seq)):
                replies = replies[2:]
                seq += 1
            if replies != b'RSN=ovf\n':
                raise ValueError(f'after {seq-1} accepted frames, expected overflow, got {replies!r}')
        else:
            kind, seq, payload = {
                'gap': (s.DATA, 2, data), 'overrun': (s.DATA, 1, data + b'!')}[name]
            reason = {'gap': 'gap', 'overrun': 'ovr'}[name]
            exchange(line, kind, seq, payload, f'RSN={reason}\n'.encode())
        line.quiet(0.15)
        line.write(s.frame(s.DATA, 1, data))
        line.quiet(0.15)
        if name == 'overflow':
            line.write(s.frame(s.HEADER, 0, header))
            line.quiet(0.15)
            line.command('reset')
            line.expect(s.START_MESSAGE, 2)
        exchange(line, s.HEADER, 0, header, ack(0))


if __name__ == '__main__':
    serial = Line(sys.argv[2] if len(sys.argv) == 3 else 'build/obj_boot/run')
    try:
        run(serial, sys.argv[1])
    finally:
        serial.close()
