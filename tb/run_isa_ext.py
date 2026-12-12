"""Match expected retirements, traps, stalls and forwarding stages to sampled pipeline events."""
from collections import Counter
import json
import os
from pathlib import Path
import subprocess
import sys

FIELDS = ('cycle hart advance pd id vx px ix vm pm im vw pw iw sx sm trap cause squash '
          'dj loaduse a b bx fn commit pc inst wen rd data vd mret').split()
OUT = Path('build/isa_ext')
PROGS = OUT / 'programs'


def need(ok, why):
    if not ok:
        raise ValueError(why)


def events(path):
    with path.open() as source:
        for line in source:
            values = list(map(int, line.split()))
            need(len(values) == len(FIELDS), 'event field count')
            yield dict(zip(FIELDS, values))


def check_control(rows, symbols, commits, traps, harts, require_stages):
    squashed = ['squashed_redirect', 'squashed_trap', 'squashed_mret']
    retired = ['held_b', 'older_b', 'resumed_b', 'b_before_jal', 'zero_no_forward', 'competing_writer']
    inbound = [label for label in symbols if label.startswith('inbound_')]
    mul_div = {symbols[k] for k in inbound if k.startswith(('inbound_mul', 'inbound_div'))}
    loads = {symbols[k] for k in inbound if k.startswith('inbound_load')}
    counts = Counter()
    for hart in range(harts):
        for label in retired + inbound:
            need(commits[hart, symbols[label]] == 1, f'hart {hart}: expected one retirement at {label}')
        for label in squashed:
            need(commits[hart, symbols[label]] == 0, f'hart {hart}: retired {label}')
        need(traps[hart, symbols['ctrl_illegal']] == 1, f'hart {hart}: expected illegal trap')
    for e in rows:
        if e['vx'] and e['px'] == symbols['held_b'] and e['sx'] and e['sm']:
            need(e['bx'] and e['fn'] == 17 and e['a'] == 17 and e['b'] == 9, 'held operands changed')
            counts['held_X_behind_M'] += 1
        for label in squashed:
            if e['vd'] and e['pd'] == symbols[label] and e['squash']:
                counts[label] += 1
        if e['trap'] and any(e['v' + s] and e['p' + s] == symbols['older_b'] for s in 'mw'):
            counts['older_B_survives_trap'] += 1
        if e['vx'] and e['px'] == symbols['b_before_jal'] and e['dj']:
            counts['B_X_younger_jal_D'] += 1
        if (e['vd'] and e['sx'] and e['vx'] and e['ix'] & 127 == 0x33 and e['ix'] >> 25 == 1
                and e['pd'] in mul_div):
            counts['md_stall'] += 1
        if e['loaduse'] and e['vd'] and e['pd'] in loads:
            counts['load_use_stall'] += 1
    if require_stages:
        for label in squashed + ['held_X_behind_M', 'older_B_survives_trap', 'B_X_younger_jal_D',
                                 'load_use_stall', 'md_stall']:
            need(counts[label], f'missing control case {label}')


def run_program(p, top, config):
    name = p['name']
    event_file = OUT / f'{top}-{name}-{config}.events'
    executable = 'quad' if top == 'quad_delay' else top
    cmd = [f'build/obj_{executable}/run']
    if top == 'core':
        cmd += ['--bin', str(PROGS / (name + '.bin'))]
        cmd += ['--fixed-latency', '1'] if config == 'fixed' else ['--random', '--seed', '2']
    else:
        cmd += ['--elf', str(PROGS / (name + '.elf'))]
        if top == 'quad_delay':
            cmd += ['--inj-seed', '0xdeadbeef']
    env = dict(os.environ, ISA_EXT_EVENTS=str(event_file))
    if p['kind'] == 'control' and top == 'core':
        env['ISA_EXT_SLOW_DATA'] = '1'
    event_file.unlink(missing_ok=True)
    subprocess.run(cmd, env=env, check=True, timeout=120)
    rows = list(events(event_file))
    need(rows, f'{name}: empty RTL events')
    harts = 4 if top.startswith('quad') else 1
    commits = Counter((e['hart'], e['pc']) for e in rows if e['commit'])
    traps = Counter((e['hart'], e['px']) for e in rows if e['trap'])
    require_stages = config == 'fixed' and top != 'quad_delay'
    if p['kind'] in ('decode', 'representative'):
        need(all(e['cause'] == 2 for e in rows if e['trap']), 'unexpected trap cause')
    for case in p['cases']:
        for hart in range(harts):
            if p['kind'] in ('decode', 'representative', 'alias'):
                key = hart, case['pc']
                legal = case.get('legal', True)
                need(commits[key] == int(legal), f'{name}: unexpected retirement count at {key}')
                need(traps[key] == int(not legal), f'{name}: unexpected trap count at {key}')
            elif p['kind'] == 'matrix':
                producer, consumer = case['ppc'], case['cpc']
                need(commits[hart, producer] == commits[hart, consumer] == 1, 'missing matrix retirement')
                advances = [e for e in rows if e['hart'] == hart and e['advance'] and e['pd'] == consumer]
                need(len(advances) == 1, f'{name}: consumer did not advance once')
                e = advances[0]
                stage = next((s for s in 'xmw' if e['v' + s] and e['p' + s] == producer), 'rf')
                if require_stages:
                    wanted = 'xmw'[case['distance'] - 1]
                    need(stage == wanted, f'hart {hart}: {case} used {stage}, expected {wanted}')
    if p['kind'] == 'control':
        check_control(rows, p['symbols'], commits, traps, harts, require_stages)
    event_file.unlink()


def configurations(program):
    if program.get('quad'):
        return [('quad', 'fixed'), ('quad_delay', 'random')]
    runs = [('core', 'fixed')]
    if program['kind'] != 'decode':
        runs.append(('soc', 'fixed'))
    if program['kind'] == 'matrix':
        runs.append(('core', 'random'))
    return runs


if __name__ == '__main__':
    name, top, config = sys.argv[1:]
    manifest = json.loads((PROGS / 'manifest.json').read_text())
    run_program(next(p for p in manifest if p['name'] == name), top, config)
