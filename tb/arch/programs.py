"""Build the upstream cases selected by this chip's ISA and alignment rules."""
import os
from pathlib import Path
import re
import subprocess

SUITE = Path('third_party/riscv-arch-test/riscv-test-suite')
ARCH = Path('tb/arch')
ISA = 'RV32IMAZicsr_Zba_Zbb'
MARCH = {'RV32I': 'rv32i', 'RV32IM': 'rv32im', 'RV32IA': 'rv32ia', 'RV32I_Zicsr': 'rv32i_zicsr',
         'RV32IZba': 'rv32i_zba', 'RV32IZbb': 'rv32i_zbb'}


def programs():
    files = sorted((SUITE / 'rv32i_m').glob('*/src/*.S'))
    if len(files) != 92 or len({p.stem for p in files}) != 92:
        raise ValueError('expected 92 distinct architecture programs')
    return files + [ARCH / 'machine-interrupt-enables.S']


def upstream_flags(src):
    source = src.read_text()
    defines = set()
    # RVTEST_CASE is a conjunction. Combine definitions only from clauses this machine satisfies.
    for clause in re.findall(r'RVTEST_CASE\(\d+,\s*"//([^"]+)"', source):
        active = True
        names = []
        for term in filter(None, map(str.strip, clause.split(';'))):
            if m := re.fullmatch(r'check ISA:=regex\((.+)\)', term):
                active &= bool(re.fullmatch(m[1], ISA))
            elif m := re.fullmatch(r'check hw_data_misaligned_support:=(True|False)', term):
                active &= m[1] == 'False'
            elif m := re.fullmatch(r'def (\w+)=True', term):
                names.append(m[1])
            else:
                raise ValueError(term)
        if active:
            defines.update(names)
    if 'TEST_CASE_1' not in defines:
        raise ValueError(f'{src} has no active test body')
    # RVTEST_ISA lists alternative assembly targets. Exactly one is supported here.
    choices = re.search(r'RVTEST_ISA\("([^"]+)"\)', source)[1].split(',')
    march, = [MARCH[item] for item in choices if item in MARCH]
    return march, sorted(defines)


def build(src):
    march, defines = ('rv32i_zicsr', []) if src.parent == ARCH else upstream_flags(src)
    elf = Path('build/arch') / (src.stem + '.elf')
    elf.parent.mkdir(exist_ok=True, parents=True)
    cmd = [os.environ.get('CROSS', 'riscv64-unknown-elf-') + 'gcc', '-march=' + march,
           '-mabi=ilp32', '-mno-relax', '-nostdlib', '-static', '-mcmodel=medany',
           '-DXLEN=32', *['-D' + d for d in defines], '-I', ARCH, '-I', SUITE / 'env',
           '-T', ARCH / 'link.ld', src, '-o', elf]
    subprocess.run(cmd, check=True)
    return elf


def symbols(elf):
    nm = os.environ.get('CROSS', 'riscv64-unknown-elf-') + 'nm'
    listing = subprocess.check_output([nm, elf], text=True)
    return {v[2]: int(v[0], 16) for line in listing.splitlines() if len(v := line.split()) == 3}


def signature(path):
    words = path.read_text().split()
    if not words or any(not re.fullmatch('[0-9a-fA-F]{8}', w) for w in words):
        raise ValueError(f'empty or malformed signature in {path}')
    return [w.lower() for w in words]
