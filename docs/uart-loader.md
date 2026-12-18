# The boot loader

After a reset, core 0 runs a small program from boot RAM (`fw/loader.c`) that waits for an application on the serial port,
checks it, and starts it on all four cores. `scripts/send_image.py` is the sending side.

The line runs at 115200 baud, 8 data bits, no parity, 1 stop bit: about 11 KB per second. All numbers are little-endian.
Checksums are CRC-32 as in zlib.

## The image

`scripts/mkimage.py` puts a 20-byte header in front of the program:

| Bytes | Field | Rules |
|---|---|---|
| 0-3 | magic | `0x524D4331`, which is "1CMR" on the wire |
| 4-7 | length of the program | 1 byte to 16 MiB |
| 8-11 | load address | the program must fit between `0x40000000` and `0x50000000` (DDR3) |
| 12-15 | entry point | a multiple of 4, inside the program |
| 16-19 | checksum | over the first 16 header bytes, then the program |

## Frames

The sender talks in frames, and waits for the answer to each one before sending the next:

| Bytes | Field |
|---|---|
| 1 | `0xA5` |
| 1 | type: 1 header, 2 data, 3 status, 4 launch |
| 1 | sequence number: 0 for the header, then 1, 2, 3 ... 255, 0 ... for data; status and launch repeat the last one |
| 2 | payload length: 20 for the header, 1 to 1024 for data, 0 for the others |
| 0-1024 | payload |
| 4 | checksum over everything after the `0xA5` |

Answers are two bytes:

| Answer | Meaning |
|---|---|
| `06` and the sequence number | accepted |
| `15` and the sequence number | the frame's checksum was wrong; send it again |
| `52 42` | status: still checking the program |
| `52 06` | status: the program is complete and correct |
| `52 15` | status: the program's checksum is wrong |

The sender tries each frame three times and waits half a second each time. A data frame that arrives twice is accepted twice
and stored once.

## Loading and starting

1. Header, then data frames until the length in the header is reached.
2. The loader reads the whole program back and compares its checksum. Then it pushes the program out of the data cache by
   reading 16 KiB of other memory, because the instruction caches fetch from memory and the chip has no instruction that
   flushes a cache. It does this a piece at a time, and between pieces it reads the serial line again once 10 ms have
   passed. A piece is not interrupted: in simulation at 65 MHz the longest gap was about 6 ms, at a much slower clock it is
   longer. When the program is good, it leaves the number of clock cycles since the header in boot RAM
   (`__boot_loadcyc_lo` and `_hi`).
3. The sender asks for the status until the answer is "complete and correct", then sends launch.
4. The loader answers, waits for one second of silence, and all four cores jump to the entry point.

A new header starts over, at any point before step 4.

## When something goes wrong

| What happens | What the loader does |
|---|---|
| a frame with a wrong checksum | answers `15`; nothing else changes |
| a frame that stops halfway (100 ms without a byte), or with an impossible type or length | ignores everything until the line has been silent for 100 ms; the load can then go on |
| a data, status or launch frame out of turn during a load | prints `RSN=gap` and forgets the load |
| more data than the header said | prints `RSN=ovr` and forgets the load |
| a header whose sequence number is not 0 | before a load, ignores it; during one, prints `RSN=gap` and forgets the load |
| a header with a wrong magic number, program length, load address or start address, during a load or before one | prints `RSN=hdr` and forgets the load (the program's checksum is checked only at the end) |
| anything of the two above after the whole program has come | ignores it |
| two seconds in the middle of a load without the start of a new frame | prints `RSN=idle` and forgets the load |
| two seconds of silence after the check | forgets the load without a word |
| bytes lost because its 2 KiB receive buffer overflowed | prints `RSN=ovf` and ignores everything until the next reset |
