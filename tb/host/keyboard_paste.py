"""Check a single write to the simulator's keyboard pipe from inside the chip."""
import subprocess
import sys

from keyboard import expect


def run(case, sim):
    if case == "spacing":
        letters = b"abcdefghijklmnop"
        keys = b"P" + letters
    elif case == "buffer":
        letters = b"".join(f"{i:02x}".encode() for i in range(128))
        keys = b"B" + letters
    else:
        raise ValueError(f"unknown keyboard case {case!r}")
    limit = 2_400_000
    cmd = [sim, "--keyboard", "--max-cycles", str(limit), "build/asm/keyboard_paste.elf"]
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            expect(proc.stdout.fileno(), b">")
            reply, _ = proc.communicate(keys, timeout=45)
        finally:
            proc.kill()
        if proc.returncode != 0:
            raise ValueError(f"simulator exited with status {proc.returncode}")

    if case == "spacing":
        if reply[:-4] != letters:
            raise ValueError(f"expected all 16 letters followed by a cycle count, got {reply!r}")
        minimum = int.from_bytes(reply[-4:], "little")
        print(f"Smallest lower bound across 15 adjacent pairs: {minimum} clocks.")
        if minimum * (len(letters) - 1) > limit:
            raise ValueError("reported gaps exceed the length of the simulation")
        if minimum < 5640:
            raise ValueError("expected every gap to be at least 5640 clocks")
    elif reply != letters:
        offset = next((i for i, (a, b) in enumerate(zip(reply, letters)) if a != b),
                      min(len(reply), len(letters)))
        raise ValueError(f"read {len(reply)} of 256 expected bytes, first difference at offset {offset}")
    else:
        print("Read all 256 bytes in order after waiting 1600000 clocks.")


if __name__ == "__main__":
    run(*sys.argv[1:])
