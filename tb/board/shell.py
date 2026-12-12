"""The bytes printed by the configured NuttShell and its command-line editor."""
import re

from protocol import launched, reset
from wire import exact, require, signature

PROMPT = b'\x1b[2Knsh> \x1b[?25l\x1b[K\x1b[?25h'
BOOT = b'\r\nNuttShell (NSH) NuttX-12.8.0\r\n' + PROMPT
CLOCK_MHZ = 65
MNIST_OUTPUTS = 160
SLEEP_TOLERANCE_MS = 48
COMMANDS = (b'ps', b'mnist', b'sleep 1')
TITLE = (b'  PID GROUP CPU PRI POLICY   TYPE    NPX STATE    EVENT     SIGMASK            '
         b'STACK    USED FILLED    CPU COMMAND')
INTRO = (b'16 digits, picked as ones this network gets right: this checks the arithmetic,\r\n'
         b'not the accuracy.\r\n')


def interact(w):
    # A prompt tells the driver when to type. Replay checks every byte before and after it.
    w.until(lambda: w.raw.endswith(PROMPT), 6)
    for cmd in COMMANDS:
        start = len(w.raw)
        w.write(cmd + b'\r')
        w.until(lambda: len(w.raw) > start and w.raw.endswith(PROMPT), 8)
    w.collect(w.now() + 0.15)


def echo(cmd):
    parts = []
    for n, key in enumerate(cmd, 1):
        parts.extend((bytes([key]), b'\x1b[?25l', f'\x1b[{n}D'.encode(), b'\x1b[K', cmd[:n], b'\x1b[?25h'))
    return b''.join(parts) + b'\r\n'


def ps(body):
    title, *rows, empty = body.split(b'\r\n')
    exact(title, TITLE)
    require(not empty and len(rows) == 6, 'expected four idle tasks, hpwork and nsh')
    for pid, row in enumerate(rows):
        if pid < 4:
            cpu, pri, task = f'{pid:3}', 0, 'Kthread'
            states, event, name = ('Assigned', 'Running'), '', f'CPU{pid} IDLE'
        elif pid == 4:
            cpu, pri, task = '---', 224, 'Kthread'
            states, event, name = ('Waiting',), 'Semaphore', r'hpwork 0x4[0-9a-f]{7} 0x4[0-9a-f]{7}'
        else:
            cpu, pri, task = r'  [0-3]', 100, 'Task'
            states, event, name = ('Running',), '', 'nsh_main'
        state = '(?:' + '|'.join(f'{s:<8}' for s in states) + ')'
        group = 5 if pid == 5 else 0
        lead = f'{pid:5} {group:5} {cpu} {pri:3} FIFO     {task:7}   - {state} {event:9} '
        pattern = (lead + '0' * 16 + r' ([0-9]{7}) ([0-9]{7}) ([ 0-9]{3}\.[0-9]%[ !]) '
                   + r'( *[0-9]{1,3}\.[0-9]%) ' + name)
        m = re.fullmatch(pattern, row.decode('ascii'))
        require(m, f'wrong ps row {pid}: {row!r}')
        size, used = map(int, m.group(1, 2))
        require(0 < used <= size, 'invalid ps stack size')
        filled = 1000 * used // size
        require(m[3] == f'{filled//10:3}.{filled%10}%' + ('!' if filled >= 800 else ' '),
                'invalid ps stack percentage')
        load = m[4].strip()
        require(float(load[:-1]) <= 100 and m[4] == load.rjust(5), 'invalid ps CPU percentage')


def mnist(body):
    exact(body[:len(INTRO)], INTRO)
    rows = body[len(INTRO):].split(b'\r\n')
    require(len(rows) == 7 and not rows[-1], 'expected four MNIST results and two speed-ups')
    speeds = {}
    for mode in ('dense', 'sparse'):
        cycles = []
        for cores in (1, 4):
            line = rows.pop(0)
            m = re.fullmatch(rb'[a-z]+ +[14] cores? +([0-9]{1,20}) cycles .*', line)
            require(m and int(m[1]) > 0, f'missing {mode} {cores}-core cycle count')
            ticks = int(m[1])
            us = ticks // CLOCK_MHZ
            noun = 'core ' if cores == 1 else 'cores'
            wanted = (f'{mode:<6}  {cores} {noun} {ticks:10} cycles  {us//1000:5}.{us%1000:03} ms'
                      f'  all {MNIST_OUTPUTS} outputs right')
            exact(line, wanted.encode())
            cycles.append(ticks)
        hundredths = cycles[0] * 100 // cycles[1]
        speed = f'{hundredths//100}.{hundredths%100:02}'
        exact(rows.pop(0), f'{mode:<6}  {speed} times as fast'.encode())
        speeds[mode] = speed
    return speeds


def command(trace, cmd, speeds):
    span = trace.wrote(cmd + b'\r')
    data = span.data
    prefix = echo(cmd)
    exact(data[:len(prefix)], prefix)
    exact(data[-len(PROMPT):], PROMPT)
    body = data[len(prefix):-len(PROMPT)]
    if cmd == b'ps':
        ps(body)
    elif cmd == b'mnist':
        speeds.update(mnist(body))
    else:
        exact(body, b'')
        arrived = trace.received(span.offset + len(data))
        elapsed = arrived - span.time
        tolerance = SLEEP_TOLERANCE_MS / 1000
        require(1 - tolerance <= elapsed <= 1 + tolerance, f'sleep 1 took {elapsed:.3f} seconds')
        require(trace.spans[-1].time - arrived >= 0.14, 'short quiet interval after final prompt')


def judge(trace, image, speeds, failures):
    try:
        reset(trace)
    except ValueError as exc:
        failures.append(f'nuttx reset {exc}')
    try:
        launch = launched(trace, image)
        exact(launch.data[2:], BOOT)
    except ValueError as exc:
        failures.append(f'nuttx boot {exc}')
        # Still judge the commands independently when a loader exchange failed.
        first = signature(COMMANDS[0] + b'\r')
        while trace.index < len(trace.spans) - 1 and trace.spans[trace.index].event != first:
            trace.index += 1
    for cmd in COMMANDS:
        try:
            command(trace, cmd, speeds)
        except ValueError as exc:
            failures.append(f'nuttx {cmd.decode()} {exc}')
