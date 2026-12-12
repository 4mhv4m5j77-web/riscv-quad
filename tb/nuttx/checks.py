"""Each function starts at a fresh prompt. Docstrings name the commands it covers."""
import re

from .terminal import PROMPT


def boot(t):
    t.step(clocks=250_000)
    expected = ["NuttShell (NSH) NuttX-12.8.0", PROMPT]
    assert [r for r in t.rows if r] == expected and t.line(PROMPT), "expected only the banner and prompt"
    quiet_tasks(t)


def ps_lines(t, pids=()):
    # Rejoin lines that wrapped in column 80 before reading ps's CPU and COMMAND.
    table = t.cmd(" ".join(["ps", *sorted(pids)]))
    return re.sub(r"(?m)^(.{80})\n", r"\1", table).splitlines()


def ps_pids(t, command, pids=()):
    return {line.split()[0] for line in ps_lines(t, pids) if line.endswith(" " + command)}


def quiet_tasks(t, shells=1):
    tasks = ps_lines(t)
    assert tasks[0].split()[:4] == ["PID", "GROUP", "CPU", "PRI"], tasks[0]
    idle = [(line.split()[2], line.split()[-2]) for line in tasks[1:] if line.endswith(" IDLE")]
    assert sorted(idle) == [(str(h), f"CPU{h}") for h in range(4)], f"wrong idle tasks: {idle}"
    assert sum(" hpwork" in r for r in tasks) == 1 and sum(" nsh" in r for r in tasks) == shells, tasks
    assert len(tasks[1:]) == 5 + shells, f"unexpected surviving tasks: {tasks[1:]}"


def echo(t):
    """echo"""
    for i in range(1, 8):
        t.edit("echo hi"[i-1], "echo hi"[:i])
    enter(t, "hi")


def enter(t, reply):
    row = t.row
    t.step("\r")
    assert t.answer(row) == reply, f"expected edited command to print {reply!r}"


def editing(t):
    t.edit("echo acdx\x7f", "echo acd")
    t.edit("\x1b[D" * 3, "echo acd", 5)
    t.edit("\x1b[C", "echo acd", 6)
    t.edit("b", "echo abcd", 7)
    enter(t, "abcd")
    t.edit("echo keep old", "echo keep old")
    t.edit("\x01", "echo keep old", 0)
    t.edit("\x05", "echo keep old")
    t.edit("\x1b[D" * 4 + "\x0b", "echo keep")
    enter(t, "keep")
    t.edit("bad command", "bad command")
    t.edit("\x15", "")
    t.edit("echo third", "echo third")
    enter(t, "third")
    for key, word in [("A", "third"), ("A", "keep"), ("A", "abcd"), ("B", "keep"), ("B", "third")]:
        t.edit("\x1b[" + key, "echo " + word)
    enter(t, "third")


def stopped(t, name, burst=False, budget=4_000_000, shells=1):
    assert not t.prompt(), f"expected {name} running before Ctrl-C"
    t.step("\x03e" if burst else "\x03")
    t.until(lambda: t.prompt("e" if burst else ""), f"prompt after interrupting {name}", budget)
    if burst:
        t.edit("cho alive", "echo alive")
        enter(t, "alive")
    else:
        t.cmd("echo alive", "alive")
    quiet_tasks(t, shells)


def interrupt_sleep(t):
    """sleep ps"""
    t.start("sleep 100")
    t.step(clocks=200_000)
    stopped(t, "sleep")


def interrupt_burst(t):
    t.start("sleep 100")
    t.step(clocks=280_000)
    stopped(t, "sleep", burst=True)


def interrupt_wrap(t):
    t.start("sleep 100")  # 10 bytes including Enter
    # Once awake, the shell drains the padding in one command instead of editing 4041 keys.
    t.step("hexdump /dev/console count=4041 > /dev/null\r" + "." * 4040 + "\r")
    # Ctrl-C fills slot 4095 and the next frame wraps to slot 0.
    stopped(t, "sleep at the ring end", burst=True, budget=48_000_000)


def interrupt_nsh(t):
    t.cmd("nsh", r"\n?NuttShell \(NSH\) NuttX-12\.8\.0")
    t.cmd("cd /tmp", "")
    t.start("sleep 100")
    t.step(clocks=200_000)
    stopped(t, "nsh", shells=2)
    t.cmd("pwd", "/tmp")  # Only the inner shell changed directory.


def interrupt_sh(t):
    t.start('sh -c "sleep 100"')
    t.step(clocks=200_000)
    stopped(t, "sh -c")


def interrupt_cat(t):
    t.start("cat")
    t.step("reading\r")
    t.until(lambda: t.rows[-3:] == ["reading", "reading", ""], "terminal echo and cat's copy")
    stopped(t, "cat")


def interrupt_print(t):
    t.cmd("help > /tmp/a", "")
    t.cmd("cat /tmp/a /tmp/a /tmp/a /tmp/a > /tmp/b", "")
    t.cmd("echo FINISHED >> /tmp/b", "")
    listing = t.cmd("ls -l /tmp")
    assert re.search(r"\s[2-9]\d{3} b$", listing, re.M), "expected a multi-kilobyte file"
    row = t.start("cat /tmp/b")
    t.until(lambda: any("help usage:" in r for r in t.rows[row+1:]), "cat printing the file")
    stopped(t, "cat")
    assert "FINISHED" not in "\n".join(t.rows[row+1:]), "expected cat to stop before EOF"


def interrupt_mnist(t):
    for background in (False, True):
        row = t.start("mnist dense" + (" > /tmp/m &" if background else ""))
        if background:
            job = t.answer(row)
            pid = re.fullmatch(r"mnist \[(\d+):\d+\]", job)[1]
            t.edit("kill " + pid, "kill " + pid)
        four_dense_workers(t)
        # Enter on "kill" still has to reach NSH before it can send the signal.
        t.watch("nxsig_tcbdispatch")
        t.step("\r" if background else "\x03")
        t.until(lambda: t.harts, "signal dispatch", 300_000, step=2_000)
        t.watch("mnist_dense")  # One entry per image, on any hart.
        t.step(clocks=780_000)  # One in-flight image plus thread teardown.
        t.until(t.prompt, "visible shell prompt after cancellation", 240_000, step=20_000)
        assert not t.harts, f"another dense image started after cancellation on hart mask {t.harts:#x}"
        quiet_tasks(t)
        t.cmd("echo alive", "alive")
        result = t.cmd("cat /tmp/m") if background else "\n".join(t.rows[row:])
        assert "4 cores" not in result, "cancelled dense pass reported a four-core result"


def interrupt_start(t):
    for delay in range(0, 240_001, 16_000):
        row = t.start("mnist sparse")
        # The first "sp" on an output line marks the one-core result going out on the UART.
        t.until(lambda: t.rows[t.row].startswith("sp"), "start of one-core sparse result", step=4_000)
        t.step(clocks=delay)
        t.step("\x03")
        t.until(t.prompt, f"prompt after Ctrl-C at startup delay {delay}", 3_000_000, step=60_000)
        assert not any("4 cores" in r for r in t.rows[row+1:]), f"sparse pass completed at delay {delay}"
    quiet_tasks(t)
    t.cmd("echo alive", "alive")


def interrupt_remote(t):
    t.cmd("cd /tmp", "")
    t.cmd("echo sample > d", "")
    t.cmd("truncate -s 163840 d", "")
    t.cmd("mnist > m &", r"mnist \[\d+:\d+\]")
    t.start("cp d /dev/null")
    t.step(clocks=200_000)
    t.watch("copy_data")
    # Only cp calls copy_data in this workload. Interrupt a nonzero hart in
    # its copy loop, then verify it never returns to the normal cp exit path.
    for _ in range(300):
        t.step(clocks=10_000)
        if t.harts & 0xe:
            break
    assert t.harts & 0xe and not t.prompt(), f"expected cp running off core 0, mask {t.harts:#x}"
    hart = t.harts.bit_length() - 1
    t.watch("cp_main")
    t.step("\x03")
    t.until(lambda: t.prompt(), f"prompt after Ctrl-C on cp running on CPU{hart}", 4_000_000)
    assert not t.harts, "cp returned from copy_data normally"
    t.cmd("echo alive", "alive")
    assert "cp d /dev/null" not in t.cmd("ps"), "cp survived Ctrl-C"


def interrupt_top(t):
    """top"""
    t.step("top\r")  # top clears the command line when it takes over the screen
    t.until(lambda: "use Ctrl+c' to quit" in t.rows, "top display")
    fields = ("PID GROUP", "CPU COMMAND", "CPU0 IDLE", "nsh_main")
    assert all(s in t.screen() for s in fields), "expected CPU and task table"
    stopped(t, "top")


def paste(t):
    answers = [f"item{i:03}" for i in range(42)]
    commands = ["echo " + word for word in answers]
    row = t.row
    t.step("\r".join(commands) + "\r")  # 504 bytes, no inter-command pauses
    t.until(lambda: t.rows[t.row-1] == answers[-1] and t.line(PROMPT), "all paste replies", 160_000_000)
    t.step(clocks=250_000)
    expected = [s for pair in zip([PROMPT+c for c in commands], answers) for s in pair]
    assert t.line(PROMPT) and t.rows[row:t.row] == expected, "missing, repeated or reordered paste reply"


def write_file(t, path, data):
    row = t.start("cat > " + path)
    t.step(clocks=150_000)
    t.step(data)
    lines = data.splitlines()
    last = row + len(lines)
    t.until(lambda: t.row > last and t.rows[last] == lines[-1], "last pasted line echoed")
    t.step(clocks=200_000)
    t.step("\x03")
    t.answer(row)


def paste_file(t):
    lines = [f"{i:03}" + chr(65 + i % 26) * 36 for i in range(100)]
    write_file(t, "/tmp/p", "\n".join(lines) + "\n")  # 100 x 40 bytes
    assert re.search(r"\s4000 p$", t.cmd("ls -l /tmp"), re.M), "expected a 4000-byte file"
    row = t.start("cat /tmp/p")
    assert t.answer(row, 32_000_000) == "\n".join(lines), "expected all 100 pasted lines byte for byte"


def typeahead(t):
    row = t.start("mnist sparse")
    t.until(lambda: any("not the accuracy." in r for r in t.rows), "mnist calculation")
    t.step("echo queued\r")
    t.until(lambda: t.rows[t.row-1] == "queued" and t.line(PROMPT), "queued command after mnist")
    replies = "\n".join(t.rows[row+1:t.row])
    assert re.search(r"sparse +[\d.]+ times as fast\nnsh> echo queued\nqueued$", replies), \
        "expected mnist result before queued command"


def four_dense_workers(t):
    t.watch("mnist_dense")
    t.until(lambda: t.harts & 0xe, "a secondary hart in mnist_dense")
    t.harts = 0  # Discard the single-core pass. Each worker still has more images.
    t.until(lambda: t.harts == 15, "all four harts retiring mnist_dense in the parallel pass")


def mnist(t):
    """mnist"""
    row = t.start("mnist")
    four_dense_workers(t)
    result = t.answer(row)
    print(result)
    for mode, minimum in [("dense", 3), ("sparse", 2.5)]:
        mnist_result(result, mode, minimum)


def mnist_result(result, mode, minimum=None):
    timing = rf"^{mode} +(1 core|4 cores) +(\d+) cycles +(\d+)\.(\d{{3}}) ms +all 160 outputs right$"
    rows = re.findall(timing, result, re.M)
    assert [r[0] for r in rows] == ["1 core", "4 cores"], f"incomplete {mode} results: {result}"
    times = []
    for _, cycles, ms, fraction in rows:
        cycles = int(cycles)
        assert cycles > 0 and cycles // 65 == int(ms) * 1000 + int(fraction), f"{mode} time at 65 MHz"
        times.append(cycles)
    one, four = times
    if minimum is not None:
        assert one >= minimum * four, f"{mode} speed-up {one/four:.3f} below {minimum}"
    speed = one * 100 // four
    printed = re.findall(rf"^{mode} +([\d.]+) times as fast$", result, re.M)
    assert printed == [f"{speed//100}.{speed%100:02}"], result


def load(t):
    t.cmd("cd /tmp", "")
    # Each shell repeatedly starts and joins a short-lived child. Check both
    # the four live job IDs and actual child execution while editing the line.
    repeats = 24
    write_file(t, "work", "hello\n" * repeats)
    write_file(t, "jobs", "".join(f"sh work >> m{i} &\n" for i in range(4)))
    result = t.cmd("source jobs")
    pids = set(re.findall(r"sh \[(\d+):\d+\]", result))
    assert len(pids) == 4, f"expected four background job IDs: {result}"
    t.until(lambda: ps_pids(t, "sh work", pids) == pids, "all four scripts live together")
    t.watch("hello_main")
    t.edit("echo 01345" + "\x1b[D" * 3 + "2", "echo 012345", 8)
    enter(t, "012345")
    assert t.harts, "no background hello ran while typing"
    t.until(lambda: not ps_pids(t, "sh work", pids), "all four scripts to exit", 100_000_000)
    outputs = [t.cmd(f"cat m{i}").splitlines() for i in range(4)]
    t.cmd("echo done", "done")
    for i, lines in enumerate(outputs):
        assert lines == ["Hello, World!!"] * repeats, (
            f"expected {repeats} hello lines in m{i}, got {lines!r}")


def help_list(t):
    """help ?"""
    help_text = t.cmd("help")
    assert t.cmd("?") == help_text, "expected ? to list the same commands as help"
    usage, table = help_text.split("\n", 1)
    assert "help usage:" in usage, "expected help usage followed by commands"
    commands, apps = table.split("Builtin Apps:")
    assert {"cat", "cp", "mv", "sleep"} <= set(apps.split()), "missing file or sleep command in Builtin Apps"
    listed = set((commands + apps).split())
    omitted = set("break exit watch wait dd usleep exec mb mh mw xd date timedatectl dmesg reboot "
                  "poweroff pidof mkrd losetup losmart lomtd".split())
    assert not listed & omitted, f"expected omitted commands absent: {listed & omitted}"
    covered = {cmd for check in CHECKS for cmd in (check.__doc__ or "").split()}
    assert listed == covered, f"untested commands {listed-covered}, missing commands {covered-listed}"


def sleep_time(t):
    """sleep uptime"""
    row = t.start("sleep 1")
    start = t.clock
    assert t.answer(row, 67_000_000) == "", "expected sleep to finish silently"
    assert abs(t.clock - start - 65_000_000) < 650_000, "expected one second of simulated clocks"
    t.cmd("uptime", r"00:00:01 up +0:00, load average: \d+\.\d+, \d+\.\d+, \d+\.\d+")


def system(t):
    """free uname fdinfo hello time sh nsh"""
    usage = t.cmd("free")
    m = re.search(r"^\s*(\d+)\s+\d+[^\n]* Umem$", usage, re.M)
    assert m and 255 << 20 <= int(m[1]) <= 256 << 20, "expected 255 to 256 MiB total heap"
    t.cmd("uname -a", r"NuttX 12\.8\.0 .* risc-v arty-a7")
    shell_pid, = ps_pids(t, "nsh_main")
    assert "/dev/console" in t.cmd("fdinfo " + shell_pid), "expected shell console descriptor"
    t.cmd("hello", "Hello, World!!")
    t.cmd('time "echo timed"', r"timed\n\n\d+\.\d{4} sec")
    for shell in ("sh", "nsh"):
        t.cmd(f'{shell} -c "echo child"', r"(?:\n?NuttShell \(NSH\) NuttX-12\.8\.0\n)?child")


def jobs(t):
    """kill pkill"""
    for killer in ("kill", "pkill"):
        job = t.cmd("sleep 100 &", r"sleep \[\d+:\d+\]")
        pid = re.search(r"\[(\d+)", job)[1]
        assert ps_pids(t, "sleep 100") == {pid}, f"expected background sleep with PID {pid}"
        t.cmd(killer + " " + (pid if killer == "kill" else "sleep"), "")
        assert "sleep" not in t.cmd("ps"), f"expected {killer} to remove sleep"


def background_stack(t):
    row = t.start("time ps &")
    t.until(lambda: any(re.fullmatch(r"\d+\.\d{4} sec", r) for r in t.rows[row+1:]),
            "time ps & to finish and print elapsed time", 6_000_000)
    tasks = "\n".join(t.rows[row+1:])
    fields = ("PID GROUP", "CPU0 IDLE", "nsh_main", "sh -c time")
    assert all(s in tasks for s in fields), "expected background ps table"
    t.cmd("echo alive", "alive")


def same_file(t, op):
    t.cmd("cd /tmp", "")
    t.cmd("echo kept > a", "")
    message = t.cmd(f"{op} a .")
    data = t.cmd("cat a")
    assert data == "kept", f"{op} a .: expected a to contain 'kept', got {data!r}"
    assert "same file" in message, f"expected {op} to diagnose the same file, got {message!r}"
    t.cmd(f"{op} missing a", rf"{op}: missing: No such file or directory")
    t.cmd("mkdir d", "")
    t.cmd(f"{op} a d", "")
    t.cmd("cat d/a", "kept")


def cp_self(t):
    same_file(t, "cp")
    t.cmd("cat a", "kept")


def mv_self(t):
    same_file(t, "mv")
    t.cmd("ls", r"/tmp:\n +d/")
    t.cmd("echo older > a", "")
    t.cmd("mv d/a a", "")
    t.cmd("cat a", "kept")
    t.cmd("ls d", "/tmp/d:")


def mv_inside(t):
    t.cmd("cd /tmp", "")
    t.cmd("mkdir d", "")
    t.cmd("echo kept > d/a", "")
    message = t.cmd("mv d d/x")
    t.cmd("ls", r"/tmp:\n +d/")
    t.cmd("ls d", r"/tmp/d:\n +a")
    t.cmd("cat d/a", "kept")
    assert "inside" in message, f"expected mv to diagnose a destination inside d, got {message!r}"


def files(t):
    """mkdir cd pwd ls printf cat cp cmp mv truncate hexdump rm rmdir"""
    t.cmd("mkdir /tmp/d", "")
    t.cmd("cd /tmp/d", "")
    t.cmd("pwd", "/tmp/d")
    t.cmd("echo old > a", "")
    t.cmd("printf ABC > a", "")
    t.cmd("echo D >> a", "")
    t.cmd("cat a", "ABCD")
    t.cmd("cp a b", "")
    t.cmd("cmp a b", "")
    t.cmd("mv b c", "")
    t.cmd("truncate -s 2 c", "")
    assert "41 42" in t.cmd("hexdump c"), "expected hex bytes of AB"
    t.cmd("cmp a c", r"files differ: byte \d+")
    t.cmd("rm a", "")
    t.cmd("ls", r"/tmp/d:\n +c")
    t.cmd("rm c", "")
    t.cmd("cd ..", "")
    t.cmd("rmdir d", "")
    t.cmd("ls", "/tmp:")
    t.cmd("cat /tmp/missing", "cat: /tmp/missing: No such file or directory")


def mounts(t):
    """mount umount df"""
    t.cmd("mount", r"  /proc type procfs\n  /tmp type tmpfs")
    t.cmd("df", r"(?s).*Available Mounted on\n.* /proc\n\s*512\s+\d+\s+\d+\s+\d+ /tmp")
    t.cmd("mkdir /mnt", "")
    t.cmd("mount -t tmpfs /mnt", "")
    assert "/mnt type tmpfs" in t.cmd("mount"), "expected mounted tmpfs"
    t.cmd("umount /mnt", "")
    assert "/mnt" not in t.cmd("mount"), "expected /mnt unmounted"


def shell(t):
    """basename dirname alias unalias set env unset expr"""
    t.cmd("basename /tmp/a.c .c", "a")
    t.cmd("dirname /tmp/a.c", "/tmp")
    t.cmd("expr 6 + 7", "13")
    t.cmd("set COLOR amber", "")
    assert "COLOR=amber" in t.cmd("env"), "expected COLOR=amber"
    t.cmd("echo $COLOR", "amber")
    t.cmd("unset COLOR", "")
    assert "COLOR=" not in t.cmd("env"), "expected COLOR removed"
    t.cmd("alias say=echo", "")
    t.cmd("say aliased", "aliased")
    t.cmd("unalias say", "")
    t.cmd("say", "nsh: say: command not found")


def script(t):
    """source . true false test ["""
    data = """if true
then
  if test -d /tmp
  then
    echo directory
  fi
fi
if false
then
  echo wrong
else
  if [ -f /tmp/s ]
  then
    echo file
  fi
fi
"""
    write_file(t, "/tmp/s", data)
    for cmd in ("source", "."):
        t.cmd(cmd + " /tmp/s", "directory\nfile")


CHECKS = [load, interrupt_start, paste_file, sleep_time, interrupt_wrap, interrupt_mnist, paste,
          interrupt_remote, files, script, interrupt_print, system, shell, jobs, mounts, editing,
          mnist, help_list, interrupt_sleep, interrupt_cat, interrupt_top, interrupt_burst, typeahead,
          echo, boot, interrupt_nsh, interrupt_sh, background_stack, cp_self, mv_self, mv_inside]
