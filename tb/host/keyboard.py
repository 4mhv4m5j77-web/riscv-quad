"""Use the public simulator with pipe input or a terminal in canonical mode."""
import os
import select
import subprocess
import sys
import termios
from contextlib import ExitStack


def expect(fd, wanted):
    got = b""
    while len(got) < len(wanted) and select.select([fd], [], [], 10)[0]:
        chunk = os.read(fd, len(wanted) - len(got))
        if not chunk:
            break
        got += chunk
    if got != wanted:
        raise ValueError(f"expected {wanted!r} from the chip, got {got!r}")


def main(mode):
    with ExitStack() as stack:
        if mode == "pty":
            keys, stdin = os.openpty()
            stack.callback(os.close, keys)
            stack.callback(os.close, stdin)
            settings = termios.tcgetattr(stdin)
            settings[3] |= termios.ICANON | termios.ECHO
            settings[3] &= ~termios.ISIG  # Restoring common defaults would change this terminal.
            termios.tcsetattr(stdin, termios.TCSANOW, settings)
            before = termios.tcgetattr(stdin)
            stdout = stdin
        else:
            stdin = stdout = subprocess.PIPE
        cmd = ["build/sim", "--keyboard", "build/keyboard.elf"]
        proc = subprocess.Popen(cmd, stdin=stdin, stdout=stdout)
        try:
            if mode == "pipe":
                keys = proc.stdin.fileno()
            display = keys if mode == "pty" else proc.stdout.fileno()
            expect(display, b">")
            os.write(keys, b"aZbc")
            expect(display, b"AzBC")
            if proc.poll() is not None:
                raise ValueError("simulator quit before Ctrl-]")
            os.write(keys, b"\x1d")
            if proc.wait(timeout=10) != 0:
                raise ValueError(f"Ctrl-] returned exit code {proc.returncode}")
            if mode == "pty" and termios.tcgetattr(stdin) != before:
                raise ValueError("terminal settings changed after Ctrl-]")
        finally:
            proc.kill()
            proc.wait()


if __name__ == "__main__":
    main(sys.argv[1])
