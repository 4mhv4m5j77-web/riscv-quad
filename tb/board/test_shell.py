"""Replay shell replies from the NuttX serial simulator with known host times."""
from shell import COMMANDS, PROMPT, command, echo
from wire import Trace, require, signature

# The raw ps columns are wider than the simulated terminal.
PS = (
    b'  PID GROUP CPU PRI POLICY   TYPE    NPX STATE    EVENT     SIGMASK            '
    b'STACK    USED FILLED    CPU COMMAND\r\n'
    b'    0     0   0   0 FIFO     Kthread   - Running            0000000000000000 '
    b'0004080 0000596  14.6%  25.0% CPU0 IDLE\r\n'
    b'    1     0   1   0 FIFO     Kthread   - Assigned           0000000000000000 '
    b'0004080 0000340   8.3%  12.5% CPU1 IDLE\r\n'
    b'    2     0   2   0 FIFO     Kthread   - Running            0000000000000000 '
    b'0004080 0000212   5.1%  25.0% CPU2 IDLE\r\n'
    b'    3     0   3   0 FIFO     Kthread   - Running            0000000000000000 '
    b'0004080 0000212   5.1%  25.0% CPU3 IDLE\r\n'
    b'    4     0 --- 224 FIFO     Kthread   - Waiting  Semaphore 0000000000000000 '
    b'0001976 0000276  13.9%   0.0% hpwork 0x4004387c 0x400438b0\r\n'
    b'    5     5   0 100 FIFO     Task      - Running            0000000000000000 '
    b'0008144 0001684  20.6%   7.1% nsh_main\r\n'
)
MNIST = (
    b'16 digits, picked as ones this network gets right: this checks the arithmetic,\r\n'
    b'not the accuracy.\r\n'
    b'dense   1 core     9054454 cycles    139.299 ms  all 160 outputs right\r\n'
    b'dense   4 cores    2543622 cycles     39.132 ms  all 160 outputs right\r\n'
    b'dense   3.55 times as fast\r\n'
    b'sparse  1 core     3308653 cycles     50.902 ms  all 160 outputs right\r\n'
    b'sparse  4 cores    1146326 cycles     17.635 ms  all 160 outputs right\r\n'
    b'sparse  2.88 times as fast\r\n'
)


def check(cmd, reply, duration):
    end = len(reply)
    trace = Trace(reply, [('begin', 0, 0), (signature(cmd + b'\r'), 0, 0),
                          ('rx', duration, end), ('end', duration + 0.15, end)])
    speeds = {}
    command(trace, cmd, speeds)
    trace.done()
    return speeds


def main():
    ps, mnist, sleep = [echo(cmd) + body + PROMPT for cmd, body in zip(COMMANDS, (PS, MNIST, b''))]
    check(b'ps', ps, 0.1)
    require(check(b'mnist', mnist, 0.3) == {'dense': '3.55', 'sparse': '2.88'}, 'wrong speed-ups')
    check(b'sleep 1', sleep, 1.002)
    for cmd, data, seconds in (
        (b'ps', ps.replace(b'CPU2 IDLE', b'CPU3 IDLE'), 0.1),
        (b'ps', b'NIC' + ps, 0.1),
        (b'mnist', mnist.replace(b'160', b'159', 1), 0.3),
        (b'mnist', mnist.replace(b'39.132', b'39.133'), 0.3),
        (b'mnist', mnist.replace(b'2.88', b'2.89'), 0.3),
        (b'sleep 1', sleep, 0.94),
        (b'sleep 1', sleep, 1.06),
        (b'sleep 1', sleep + b'I', 1.002),
    ):
        try:
            check(cmd, data, seconds)
        except ValueError as exc:
            print(f'rejected {cmd.decode()}: {exc}')
        else:
            raise ValueError(f'accepted corrupt {cmd!r} reply or time')


if __name__ == '__main__':
    main()
