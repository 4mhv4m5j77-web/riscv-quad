import os
import re
import subprocess
import sys
import tarfile
from pathlib import Path

from .terminal import BUILD

TB = Path(__file__).resolve().parent
ROOT = TB.parents[1]


def image(out):
    tool = os.environ["CROSS"] + "objdump"
    dump = subprocess.check_output([tool, "-dtz", "-M", "no-aliases", out / "nuttx.elf"], text=True)
    legal = set("""lui auipc jal jalr beq bne blt bge bltu bgeu lb lh lw lbu lhu sb sh sw
        addi slti sltiu xori ori andi slli srli srai add sub sll slt sltu xor srl sra or and
        mul mulh mulhsu mulhu div divu rem remu fence ecall ebreak wfi mret
        csrrw csrrs csrrc csrrwi csrrsi csrrci""".split())
    # Implemented machine CSRs (csr_file.v): status/ISA,
    # interrupt enables and levels, trap state, 64-bit counters and hart IDs.
    csrs = {0x300, 0x301, 0x304, 0x305, 0x340, 0x341, 0x342, 0x343, 0x344,
            0xb00, 0xb02, 0xb80, 0xb82, 0xf11, 0xf12, 0xf13, 0xf14}
    sizes = {int(addr, 16): int(size, 16) for addr, size in
             re.findall(r"^([0-9a-f]+)\s+\w+\s+F\s+\S+\s+([0-9a-f]+)", dump, re.M)}
    blocks = re.split(r"^([0-9a-f]+) <[^>]+>:\n", dump, flags=re.M)
    assert len(blocks) > 1 and "file format elf32-littleriscv" in dump, "expected RV32 executable code"
    bounds = {sym: int(addr, 16) for addr, sym in
              re.findall(r"^(\w+) +g +\*ABS\*\s+\w+ (_[se]text)$", dump, re.M)}
    pc = bounds["_stext"]
    for start, body in zip(blocks[1::2], blocks[2::2]):
        code = re.findall(r"^ *([0-9a-f]+):[ \t]+([0-9a-f]+)[ \t]+(\S+)", body, re.M)
        for addr, word, _ in code:
            assert int(addr, 16) == pc, f"missing disassembly at {pc:#x}"
            pc += len(word) // 2
        # ld zero-fills alignment gaps between routines. Assembly labels can
        # lack a size, so trim only a trailing run of zeros after their code.
        end = int(start, 16) + sizes.get(int(start, 16), 0)
        while len(code) > 1 and int(code[-1][1], 16) == 0 and int(code[-1][0], 16) >= end:
            code.pop()
        for addr, word, op in code:
            amo = re.fullmatch(r"(lr|sc|amo(add|swap|xor|or|and|min|max|minu|maxu))\.w(\.(aq|rl|aqrl))?", op)
            valid = int(addr, 16) % 4 == 0 and len(word) == 8 and (op in legal or amo)
            assert valid, f"{addr}: expected RV32IMA/Zicsr, got {word} {op}"
            if op.startswith("csr"):
                csr = int(word, 16) >> 20
                assert csr in csrs, f"{addr}: CSR {csr:#x} absent from csr_file.v"
                writes = op.startswith("csrrw") or (int(word, 16) >> 15) & 31
                assert csr >> 10 != 3 or not writes, f"{addr}: write to read-only CSR {csr:#x}"
    assert pc == bounds["_etext"], f"disassembly ended at {pc:#x}"


def host_mnist(out):
    app = ROOT / "nuttx/apps/mnist"
    sys.path.insert(0, str(app / "tools"))
    import reference
    data = reference.parse_header(ROOT / "fw/generated/mnist_data.h")
    header = out / "tree/apps/external/mnist/mnist_data.h"
    exe = BUILD / "mnist-host"
    subprocess.run(["cc", "-O2", "-I", header.parent, "-I", app, TB / "logits.c",
                    app / "mnist_infer.c", "-o", exe], check=True)
    preds, logits, _ = reference.infer(data)
    assert preds == data["labels"], "the network misclassified a selected digit"
    expected = [[p] + row for p, row in zip(preds, logits)]
    rows = subprocess.check_output([exe], text=True).splitlines()
    assert len(rows) == 2 * len(expected), "expected dense and sparse results for every image"
    for i, (line, want) in enumerate(zip(rows, expected * 2)):
        got = list(map(int, line.split()))
        assert got == want, f"inference {i}: expected {want}, got {got}"


def sources(out):
    tree = out / "tree"
    archives = Path(os.environ.get("NUTTX_SRC") or "nuttx-src")
    for name in ("nuttx.tar", "apps.tar"):
        with tarfile.open(archives / name) as tar:
            for member in tar:
                path = tree / member.name
                if member.issym():
                    assert path.is_symlink() and os.readlink(path) == member.linkname, \
                        f"expected {path} to link to {member.linkname}"
                elif member.isfile():
                    assert path.is_file() and not path.is_symlink(), f"expected regular file {path}"
                    assert (path.stat().st_mode ^ member.mode) & 0o111 == 0, f"changed mode: {path}"
                    assert path.read_bytes() == tar.extractfile(member).read(), f"changed file: {path}"


HOST = [image, host_mnist, sources]
