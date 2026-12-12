"""Run one case on the image built by make nuttx."""
import sys

from .checks import CHECKS, boot
from .host import HOST
from .terminal import BUILD, PROMPT, Terminal


def main(name):
    image = BUILD / "nuttx"
    for check in HOST:
        if name == check.__name__:
            return check(image)
    late = -1
    if name.startswith("boot_late_"):
        late = int(name[-1])
        check = boot
    else:
        check = next(c for c in CHECKS if c.__name__ == name)
    t = Terminal(image, late)
    try:
        if late >= 0:
            # The delayed core is still in the boot RAM loop. Check where its peers wait.
            t.step(clocks=2_000_000)
            t.watch("up_cpu_start" if late else "mcore_cpu_boot")
            t.step(clocks=50_000)
            expected = 1 if late else 0xe
            assert t.harts == expected, f"waiting hart mask {t.harts:#x}, expected {expected:#x}"
        t.until(lambda: t.line(PROMPT), "boot prompt", 24_000_000 if late >= 0 else 5_000_000)
        check(t)
    except Exception:
        print(t.screen())
        raise
    finally:
        t.proc.stdin.close()
        if t.proc.wait():
            raise RuntimeError("serial simulator failed")


if __name__ == "__main__":
    main(sys.argv[1])
