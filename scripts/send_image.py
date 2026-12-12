#!/usr/bin/env python3
"""Send a program to the boot loader on the board, then show what the program prints.

    python3 scripts/send_image.py build/mnist_mt.img --port /dev/ttyUSB1

Needs pyserial. The loader's protocol is described in docs/uart-loader.md. With --record FILE, every byte the board sends
from the moment the port opens goes into FILE, unchanged.

Opening the port resets an Arty board, so give the loader a moment to start; this script waits for its start message.
"""
import argparse
import struct
import sys
import time
import zlib

START_MESSAGE = b"riscv-quad uart-loader v2\n"

# Frame types, and the replies to them
HEADER, DATA, STATUS, LAUNCH = 1, 2, 3, 4
ACK, NAK, STATUS_REPLY = 0x06, 0x15, 0x52
BUSY, VERIFIED, FAILED = 0x42, 0x06, 0x15

DATA_PER_FRAME = 1024
TRIES = 3
REPLY_SECONDS = 0.5


def frame(kind, seq, payload=b""):
    body = struct.pack("<BBH", kind, seq, len(payload)) + payload
    return b"\xa5" + body + struct.pack("<I", zlib.crc32(body))


class Board:
    def __init__(self, line, record=None):
        self.line = line        # a serial port: read(n) waits a little and returns what came, write(bytes) sends
        self.record = record

    def read(self):
        data = self.line.read(256)
        if data and self.record:
            self.record.write(data)
            self.record.flush()
        return data

    def wait_for(self, wanted, seconds):
        """Read until one of the byte strings in `wanted` has come. Returns it, or None if the time runs out."""
        got, end = b"", time.monotonic() + seconds
        while time.monotonic() < end:
            got += self.read()
            for w in wanted:
                if w in got:
                    return w
        return None

    def exchange(self, kind, seq, payload, replies):
        """Send one frame and return the reply. A lost or rejected frame is sent again."""
        for _ in range(TRIES):
            self.read()         # drop anything left over from an earlier frame
            self.line.write(frame(kind, seq, payload))
            reply = self.wait_for(replies, REPLY_SECONDS)
            if reply is not None and reply[0] != NAK:
                return reply
        raise SystemExit(f"send_image: the board did not accept frame type {kind}, number {seq}")

    def load(self, image):
        header, program = image[:20], image[20:]
        self.exchange(HEADER, 0, header, [bytes([ACK, 0]), bytes([NAK, 0])])
        seq = 0
        for at in range(0, len(program), DATA_PER_FRAME):
            seq = (seq + 1) % 256
            self.exchange(DATA, seq, program[at:at + DATA_PER_FRAME], [bytes([ACK, seq]), bytes([NAK, seq])])

        # The loader now checks the whole program and writes it out of the cache to memory.
        answers = {bytes([STATUS_REPLY, s]): s for s in (BUSY, VERIFIED, FAILED)}
        end = time.monotonic() + 5 + len(program) * 8e-6
        status = BUSY
        while status == BUSY and time.monotonic() < end:
            status = answers[self.exchange(STATUS, seq, b"", list(answers))]
            time.sleep(0.1)
        if status != VERIFIED:
            raise SystemExit("send_image: the program did not arrive intact")
        self.exchange(LAUNCH, seq, b"", [bytes([ACK, seq]), bytes([NAK, seq])])


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image", help="a file made by mkimage.py")
    ap.add_argument("--port", required=True, help="the board's serial port; /dev/serial/by-id/... names stay the same")
    ap.add_argument("--until", help="stop when the program has printed this text")
    ap.add_argument("--quiet", type=float, default=10, help="stop after this many silent seconds (default 10)")
    ap.add_argument("--record", help="also write everything the board sends to this file")
    args = ap.parse_args()

    import serial   # pyserial
    image = open(args.image, "rb").read()
    board = Board(serial.Serial(args.port, 115200, timeout=0.05), open(args.record, "wb") if args.record else None)
    if not board.wait_for([START_MESSAGE], 5):
        print("send_image: no start message from the loader; trying anyway", file=sys.stderr)
    board.load(image)

    shown, last = b"", time.monotonic()
    while time.monotonic() - last < args.quiet:
        data = board.read()
        if data:
            last = time.monotonic()
            shown += data
            sys.stdout.buffer.write(data)
            sys.stdout.flush()
            if args.until and args.until.encode() in shown:
                return 0
    if args.until:
        print(f"send_image: the program never printed {args.until!r}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
