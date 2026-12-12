"""Build a seeded instruction stream. The test log counts instructions at RTL retirement."""
from collections import Counter
import os
import random
import re
import subprocess
import sys

BINARY = ('add sub sll slt sltu xor srl sra or and mul mulh mulhsu mulhu div divu rem remu '
          'sh1add sh2add sh3add andn orn xnor max maxu min minu rol ror').split()
UNARY = 'clz ctz cpop sext.b sext.h zext.h orc.b rev8'.split()
IMM = 'addi slti sltiu xori ori andi'.split()
SHIFT = 'slli srli srai rori'.split()
BRANCH = 'beq bne blt bge bltu bgeu'.split()
LOAD = 'lw lb lbu lh lhu'.split()
STORE = 'sw sh sb'.split()
AMO = ['amo' + op + '.w' for op in 'swap add xor and or min max minu maxu'.split()]
CSR = 'csrrw csrrs csrrc csrrwi csrrsi csrrci'.split()


def emit(*rows):
    for row in rows:
        print('  ' + row)


def mem_op(rng, op, dest, value, addr):
    if op in LOAD + STORE:
        size = {'b': 1, 'h': 2, 'w': 4}[op[1]]
        lane = rng.randrange(0, 4, size)
        reg = dest if op in LOAD else value
        emit(f'{op} {reg}, {lane}({addr})')
    elif op == 'lr/sc':
        emit(f'lr.w {dest}, ({addr})', f'xor {dest}, {dest}, {value}', f'sc.w {dest}, {dest}, ({addr})')
    else:
        emit(f'{op} {dest}, {value}, ({addr})')


def single(rng):
    emit('#include "common.inc"', '#include "trap_common.inc"', '.option arch,+zba,+zbb',
         '.section .text.start,"ax"', '.global _start', '_start:', 'INSTALL_TRAP_HANDLER',
         'li a7, 0', 'li a6, 0x888', 'csrw mie, a6', 'csrsi mstatus, 8')
    regs = [f's{i}' for i in range(5, 12)]
    for reg in regs:
        emit(f'li {reg}, {rng.getrandbits(32)}')
    last = regs[-1]
    memory = LOAD + STORE + AMO + ['lr/sc']
    faults = {'illegal': (2, '.word 0xffffffff'), 'misaligned-load': (4, 'lw t2, 1(s4)'),
              'misaligned-store': (6, 'sh t2, 1(s4)'), 'forbidden-load': (5, 'lw t2, 0(t3)'),
              'forbidden-store': (7, 'sw t2, 0(t3)'), 'ecall': (11, 'ecall'), 'ebreak': (3, 'ebreak')}
    ops = (BINARY + IMM + SHIFT + UNARY + BRANCH + memory + CSR + list(faults)
           + ['jump', 'loop', 'lui', 'auipc', 'wfi', 'fence']) * 2
    rng.shuffle(ops)
    emit('la s4, words', 'li t3, 0x50000000')
    # Three dirty tags in a two-way set guarantee replacement before the mixed accesses.
    for tag in rng.sample(range(3), 3):
        emit(f'li t0, {tag * 2048}', 'add t0, t0, s4', f'sw {last}, 0(t0)')
    for op in ops:
        dest, other = rng.sample(regs, 2)
        if op in BINARY:
            emit(f'{op} {dest}, {last}, {other}')
        elif op in UNARY:
            emit(f'{op} {dest}, {last}')
        elif op in IMM + SHIFT:
            imm = rng.randrange(32) if op in SHIFT else rng.randrange(-2048, 2048)
            emit(f'{op} {dest}, {last}, {imm}')
        elif op in BRANCH:
            emit(f'mv {dest}, {last}', f'{op} {last}, {other}, 1f', f'xori {dest}, {last}, -1', '1:')
        elif op in memory:
            off = rng.randrange(3)*2048 + rng.randrange(8)*4
            emit(f'li t1, {off}', 'add t1, t1, s4')
            mem_op(rng, op, dest, last, 't1')
            if op in STORE:
                emit(f'lw {dest}, 0(t1)')
        elif op in CSR:
            value = rng.randrange(32) if op.endswith('i') else last
            emit(f'{op} {dest}, mscratch, {value}')
        elif op == 'loop':
            emit(f'li t1, {rng.randrange(2, 6)}', f'mv {dest}, {last}', '1:',
                 f'add {dest}, {dest}, {other}', 'addi t1, t1, -1', 'bnez t1, 1b')
        elif op in faults:
            cause, fault = faults[op]
            emit(f'li s0, {cause}', 'la s1, 1f', 'la s2, 2f', '1:', fault, 'j _fail', '2:')
            continue
        elif op == 'jump':
            emit('jal t1, 1f', 'j 2f', '1:', f'xor {dest}, {last}, t1', 'jalr zero, 0(t1)', '2:')
        elif op in ('lui', 'auipc'):
            emit(f'{op} {dest}, {rng.randrange(1 << 20)}')
        else:
            emit(op)
            continue
        last = dest
    emit('csrci mstatus, 8', 'PASS', 'FAIL', 'STANDARD_TRAP_HANDLER 1',
         '.section .data,"aw"', '.balign 16', 'words: .space 4128')


def quad(rng):
    emit('#include "mcore4_common.inc"', '.section .text.start,"ax"', '.global _start', '_start:',
         'MCORE4_RELEASE', 'la s0, words', 'la t0, irq', 'csrw mtvec, t0',
         'slli t0, a0, 2', 'li s3, 0xf0000300', 'add s4, s3, t0', 'li s5, 1',
         'csrwi mie, 8', 'csrsi mstatus, 8')
    for hart in range(4):
        emit(f'li t0, {hart}', f'beq a0, t0, hart{hart}')
    for hart in range(4):
        emit(f'hart{hart}:', f'li s1, {rng.getrandbits(32)}')
        # All harts touch the same three tags in each bank, in different orders.
        for tag, bank in rng.sample([(t, b) for t in range(3) for b in range(4)], 12):
            emit(f'li t0, {8192*tag + bank*16}', 'add t0, t0, s0', 'sw s1, 0(t0)')
        ops = AMO + LOAD + STORE + ['lr/sc'] * 4
        rng.shuffle(ops)
        targets = rng.sample(range(len(ops)), 4)
        for index, op in enumerate(ops):
            if index in targets:
                emit(f'sw s5, {4 * rng.randrange(4)}(s3)')
            off = rng.randrange(3)*8192 + rng.randrange(4)*16
            emit(f'li t0, {off}', 'add t0, t0, s0')
            mem_op(rng, op, 's2', 's1', 't0')
            if op not in STORE:
                emit('xor s1, s1, s2')
            emit(f'addi s1, s1, {rng.randrange(-2048, 2048)}')
        emit('j finish')
    emit('finish:', 'MCORE4_FINISH', 'irq:', 'sw zero, 0(s4)', 'mret', 'MCORE4_SHARED_BSS',
         '.balign 64', 'words: .space 16448')


def print_counts(elf, path, log):
    cmd = [os.environ['CROSS'] + 'objdump', '-d', '-M', 'no-aliases', elf]
    listing = subprocess.check_output(cmd, text=True)
    names = {int(pc, 16): op for pc, op in re.findall(r'^\s*([a-f0-9]+):\s+[a-f0-9]+\s+(\S+)',
                                                       listing, re.MULTILINE)}
    counts = Counter()
    report = path.read_text()
    for pc, n in re.findall(r'^pc-count (\d+) (\d+)$', report, re.MULTILINE):
        if int(pc) not in names:
            raise ValueError(f'retired PC {int(pc):#x} missing from {elf}')
        counts[names[int(pc)]] += int(n)
    total = re.search(r'\bcommits=(\d+)', report)
    if not total or sum(counts.values()) != int(total[1]):
        raise ValueError(f'incomplete retirement counts for {elf}')
    required = LOAD + STORE + AMO + ['lr.w', 'sc.w']
    if elf.stem.startswith('random_'):
        required += BINARY + IMM + SHIFT + UNARY + BRANCH + CSR + ['lui', 'auipc', 'jal', 'jalr',
                                                                  'fence', 'mret', 'wfi']
        traps = dict(re.findall(r'^handler mcause=(\d+) count=(\d+)$', report, re.MULTILINE))
        faults = {k: v for k, v in traps.items() if int(k) < 2**31}
        if faults != {str(cause): '2' for cause in (2, 3, 4, 5, 6, 7, 11)}:
            raise ValueError(f'trap handler counts differ for {elf}: {traps}')
    if elf.stem.startswith('shared_') and not re.search(r'\binterrupts=[1-9]\d*', report):
        raise ValueError(f'{elf} finished without a software interrupt')
    missing = sorted(set(required) - counts.keys())
    if missing:
        raise ValueError(f'{elf} did not retire {missing}')
    for op, n in sorted(counts.items()):
        print(f'retired {op} {n}', file=log)


if __name__ == '__main__':
    rng = random.Random(int(sys.argv[1]))
    (quad if sys.argv[2:] == ['quad'] else single)(rng)
