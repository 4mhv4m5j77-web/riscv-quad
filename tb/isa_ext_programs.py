"""Assemble bit-operation decode and forwarding cases and record their instruction addresses."""
import os
import json
from pathlib import Path
import subprocess
OUT = Path('build/isa_ext/programs')

def legal(w):
    op = w & 127
    f3 = w >> 12 & 7
    f7 = w >> 25
    imm = w >> 20
    if op == 0x13:
        if f3 == 1:
            return imm < 32 or imm in (0x600, 0x601, 0x602, 0x604, 0x605)
        if f3 == 5:
            return imm < 32 or 0x400 <= imm <= 0x41f or 0x600 <= imm <= 0x61f or (imm in (0x287, 0x698))
        return True
    if op != 0x33:
        return False
    return f7 in (0, 1) or (f7 == 32 and f3 in (0, 4, 5, 6, 7)) or (f7 == 16 and f3 in (2, 4, 6)) \
        or (f7 == 5 and f3 in (4, 5, 6, 7)) or (f7 == 48 and f3 in (1, 5)) \
        or (f7 == 4 and f3 == 4 and (w >> 20 & 31 == 0))

def r(f7, f3, rs2=2):
    return f7 << 25 | rs2 << 20 | 1 << 15 | f3 << 12 | 3 << 7 | 0x33

def i(imm, f3):
    return imm << 20 | 1 << 15 | f3 << 12 | 3 << 7 | 0x13

def sweep():
    words = [r(f7, f3, 0 if (f7, f3) == (4, 4) else 2) for f7 in range(128) for f3 in range(8)]
    words += [r(4, 4, n) for n in range(1, 32)]
    words += [i(imm, f3) for f3 in (1, 5) for imm in range(4096)]
    assert len(words) == 9247 and len(set(words)) == 9247
    return words

def representative():
    pairs = [(16, 2), (16, 4), (16, 6), (32, 7), (32, 6), (32, 4), (5, 6), (5, 7), (5, 4), (5, 5),
        (48, 1), (48, 5)]
    v = [r(*p) for p in pairs] + [r(4, 4, 0)] \
        + [i(x, 1) for x in (0x600, 0x601, 0x602, 0x604, 0x605)] + [i(x, 5) for x in (0x61f, 0x287, 0x698)]
    v += [r(f7, f3) for f7, f3 in [(36, 1), (36, 5), (52, 1), (20, 1), (5, 1), (5, 2), (5, 3), (4, 4),
        (4, 7), (20, 2), (20, 4), (7, 5), (7, 7)]]
    v += [i(x, f3) for x, f3 in [(0x480, 1), (0x480, 5), (0x680, 1), (0x280, 1), (0x287, 1),
        (0x698, 1), (0x687, 5), (0x08f, 1), (0x08f, 5), (0x6b8, 5), (0x620, 5), (0x603, 1), (0x288, 5),
        (0x699, 5)]]
    v += [r(f7, f3) | 8 for f7, f3 in [(0, 0), (32, 0), (0, 1), (0, 5), (32, 5), (48, 1), (48, 5),
        (4, 0), (16, 2), (16, 4), (16, 6)]]
    v += [i(imm, f3) | 8 for imm, f3 in [(0, 0), (31, 1), (31, 5), (0x41f, 5), (0x600, 1), (0x601, 1),
        (0x602, 1), (0x61f, 5), (0x09f, 1)]]
    v += [0x100f]
    v += [i(x, f3) for x, f3 in [(0, 1), (31, 1), (0, 5), (31, 5), (0x400, 5), (0x41f, 5)]]
    return v
HEAD = '''#include "common.inc"
.option arch, +m, +a, +zicsr, +zba, +zbb
.option norvc
.section .text.start,"ax"
.global _start
_start:
'''

def compile_program(name, body, quad=False):
    text = HEAD
    if quad:
        text = '#include "mcore4_common.inc"\n' + text + '  MCORE4_RELEASE\n  mv s11,a0\n'
    text += body
    if quad:
        text += '  mv a0,s11\n  MCORE4_FINISH\n_fail: MCORE4_FAIL\n  MCORE4_SHARED_BSS\n'
    else:
        text += '  PASS\n  FAIL\n'
    text += '''\n.section .text.start,"ax"
.balign 4
trap_handler:
  csrr t0,mcause
  li t1,2
  bne t0,t1,_fail
  csrr t0,mepc
  bne t0,s8,_fail
  csrr t1,mtval
  bnez t1,_fail
  li t1,0x13579bdf
  bne x3,t1,_fail
  beqz s7,_fail
  addi s7,s7,-1
  addi t0,t0,4
  csrw mepc,t0
  mret
'''
    p = OUT / name
    p.with_suffix('.S').write_text(text)
    subprocess.run([os.environ['CROSS'] + 'gcc', '-march=rv32ima_zicsr_zba_zbb', '-mabi=ilp32',
        '-nostdlib', '-mno-relax', '-I', 'tb/asm', '-T',
        'tb/asm/link_soc.ld' if quad else 'tb/asm/link.ld', str(p.with_suffix('.S')), '-o',
        str(p.with_suffix('.elf'))], check=True)
    if not quad:
        subprocess.run([os.environ['CROSS'] + 'objcopy', '-O', 'binary', str(p.with_suffix('.elf')),
            str(p.with_suffix('.bin'))], check=True)
    syms = subprocess.check_output([os.environ['CROSS'] + 'nm', '-n', str(p.with_suffix('.elf'))], text=True)
    symbols = {line.split()[2]: int(line.split()[0], 16)
        for line in syms.splitlines() if len(line.split()) == 3}
    return symbols

def decode_body(words):
    s = '  la t0,trap_handler\n  csrw mtvec,t0\n'
    for n, w in enumerate(words):
        s += ('  li x1,0x8001807f\n  li x2,31\n  li x3,0x13579bdf\n'
              f'  la s8,case_{n}\n  li s7,{int(not legal(w))}\n'
              f'case_{n}: .word 0x{w:08x}\n  bnez s7,_fail\n')
    return s
CONSUMERS = [('alu', 1), ('alu', 2), ('taken', 1), ('taken', 2), ('untaken', 1), ('untaken', 2),
    ('b', 1), ('b', 2), ('jalr', 1), ('load', 1), ('store_addr', 1), ('store_data', 2), ('sc_addr', 1),
    ('sc_data', 2), ('amo_addr', 1), ('amo_data', 2), ('csr', 1), ('mul', 1), ('mul', 2), ('div', 1),
    ('div', 2)]

def matrix_case(n, producer, consumer, port, distance):
    c = consumer
    setup = '  li s3,3\n  li a4,24\n'
    if c in ('taken', 'untaken'):
        setup += '  li s3,24\n'
    if c in ('load', 'store_addr', 'sc_addr', 'amo_addr'):
        setup += '  mv a4,s4\n'
    if c == 'jalr':
        setup += f'  la a4,target_{n}\n'
    if c.startswith('sc'):
        setup += '  lr.w t4,(s4)\n'
    setup += '  mv s1,a4\n  li s2,-1\n'
    if producer == 'op':
        setup += '  andi s2,a4,1\n  srli s1,a4,1\n'
    if producer == 'rori':
        setup += '  slli s1,a4,8\n  srli s2,a4,24\n  or s1,s1,s2\n'
    op = {'op': 'sh1add t0,s1,s2', 'unary': 'sext.h t0,s1', 'rori': 'rori t0,s1,8',
        'minmax': 'max t0,s1,s2'}[producer]
    setup += f'  .balign 16\nproducer_{n}: {op}\n' + '  nop\n' * (distance - 1)
    x, y = ('t0', 's3') if port == 1 else ('s3', 't0')
    cons = {'alu': f'add t2,{x},{y}', 'b': f'andn t2,{x},{y}', 'load': 'lw t2,0(t0)',
        'store_addr': 'sw s3,0(t0)', 'store_data': 'sw t0,0(s4)', 'sc_addr': 'sc.w t2,s3,(t0)',
        'sc_data': 'sc.w t2,t0,(s4)', 'amo_addr': 'amoadd.w t2,s3,(t0)',
        'amo_data': 'amoadd.w t2,t0,(s4)', 'csr': 'csrw mscratch,t0', 'mul': f'mul t2,{x},{y}',
        'div': f'divu t2,{x},{y}'}
    if c == 'jalr':
        text = f'jalr t2,0(t0)\n  j _fail\ntarget_{n}: nop'
    elif c == 'taken':
        text = f'beq {x},{y},target_{n}\n  j _fail\ntarget_{n}: nop'
    elif c == 'untaken':
        text = f'bne {x},{y},_fail'
    else:
        text = cons[c]
    setup += f'consumer_{n}: {text}\n'
    setup += '  bne t0,a4,_fail\n'
    return setup

def generate():
    OUT.mkdir(parents=True, exist_ok=True)
    manifest = []
    words = sweep()
    for batch in range(0, len(words), 128):
        v = words[batch:batch + 128]
        name = f'decode_{batch // 128:03}'
        syms = compile_program(name, decode_body(v))
        manifest.append(dict(name=name, kind='decode',
            cases=[dict(pc=syms[f'case_{n}'], word=w, legal=legal(w)) for n, w in enumerate(v)]))
    for quad in (False, True):
        v = representative()
        name = 'representative' + ('_quad' if quad else '')
        syms = compile_program(name, decode_body(v), quad)
        manifest.append(dict(name=name, kind='representative', quad=quad,
            cases=[dict(pc=syms[f'case_{n}'], word=w, legal=legal(w)) for n, w in enumerate(v)]))
    cases = [(p, c, port, d) for p in ('op', 'unary', 'rori', 'minmax') for c, port in CONSUMERS
        for d in (1, 2, 3)]
    for quad in (False, True):
        for start in range(0, len(cases), 24):
            subset = cases[start:start + 24]
            name = f'matrix_{start // 24:02}' + ('_quad' if quad else '')
            body = ('  csrr s10,mhartid\n  slli s4,s10,7\n  addi s4,s4,0\n'
                    '  li t0,0x3800\n  add s4,s4,t0\n  sw zero,0(s4)\n')
            for n, args in enumerate(subset):
                body += matrix_case(n, *args)
            syms = compile_program(name, body, quad)
            manifest.append(dict(name=name, kind='matrix', quad=quad,
                cases=[dict(producer=p, consumer=c, port=port, distance=d, ppc=syms[f'producer_{n}'],
                cpc=syms[f'consumer_{n}']) for n, (p, c, port, d) in enumerate(subset)]))
    for quad in (False, True):
        name = 'control' + ('_quad' if quad else '')
        syms = compile_program(name, '#include "bext_control.inc"\n', quad)
        manifest.append(dict(name=name, kind='control', quad=quad, cases=[], symbols=syms))
    bv = representative()[:21]
    body = ''
    for n, w in enumerate(bv):
        for rd, r1, r2 in [(0, 1, 2), (1, 1, 2), (2, 1, 2), (1, 1, 1), (3, 0, 2), (3, 1, 0)]:
            ww = w & ~(31 << 7 | 31 << 15) | rd << 7 | r1 << 15
            if w & 127 == 0x33 and (w >> 25, w >> 12 & 7) != (4, 4):
                ww = ww & ~(31 << 20) | r2 << 20
            body += f'  li x1,0x8001807f\n  li x2,31\nalias_{n}_{rd}_{r1}_{r2}: .word 0x{ww:08x}\n'
    for quad in (False, True):
        name = 'aliases' + ('_quad' if quad else '')
        syms = compile_program(name, body, quad)
        manifest.append(dict(name=name, kind='alias', quad=quad,
            cases=[dict(pc=v) for k, v in syms.items() if k.startswith('alias_')]))
    (OUT / 'manifest.json').write_text(json.dumps(manifest, indent=2) + '\n')
    print(f'PASS isa-ext-programs sweep={len(words)} matrix={len(cases)} batches={len(manifest)}')
if __name__ == '__main__':
    generate()
