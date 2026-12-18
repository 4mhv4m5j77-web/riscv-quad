"""Run each case once and keep its build and simulator diagnostics together."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import json
import os
import shlex
from run_isa_ext import configurations
from model.cli import cases as model_cases
import subprocess
import sys
from time import monotonic

PYTHON = [sys.executable, "-B"]
core = """bypass_matrix branch_matrix jal_jalr memory immediates_specials
    random_17 random_91 random_313 md_matrix md_random trap_illegal trap_ecall_ebreak
    trap_misaligned_data trap_misaligned_fetch trap_access_data trap_access_fetch zicsr_semantics
    trap_handler_flows amo_matrix lrsc_paths atomic_phantom atomic_negatives""".split()
single = """soc_stress soc_atomics_negative soc_cache_trap_flow soc_ctrl_reads soc_periph_packed
    addr_boundary addr_boundary_neg""".split()
quad = """mcore4_message_passing mcore4_crossbank_alias mcore4_amoswap_lock mcore4_lrsc_liveness
    mcore4_lrsc_negatives mcore4_lrsc_supersession mcore4_sc_eviction mcore4_amo_store_atomicity
    ipi timer_lrsc mcore4_atomic_faults mcore4_lrsc_storemiss_amo mcore4_lrsc_storemiss_sc
    mcore4_lrsc_storemiss_banks
    mcore4_lrsc_storemiss_traffic mcore4_decode_boundaries device_to_device device_to_cache
    mcore_banking_stress counter_reads sc_discard""".split()


def cases(group, target):
    if group == 'lint':
        for shape in ('single quad quad-delay board cache-default cache-small cache-direct cache-bank '
                      'cache-one-way cache-one-way-bank').split():
            yield shape, ['lint-' + shape], []
    if group == 'test-model':
        illegal = 'build/model-images/verbatim_illegal.elf'
        yield 'instruction-model', ['build/model-model_smoke', illegal], ['build/model-model_smoke', illegal]
        for case, (image, *_) in model_cases.items():
            yield case, ['build/model-cli', f'build/model-images/{image}.elf'], [
                sys.executable, '-B', 'tb/model/cli.py', case]
        yield 'bit-operations', ['build/model-bext_smoke'], ['build/model-bext_smoke']
    if group == 'test-units':
        units = ('msip mtimer mul_iter div_rest bext ring cachenet memnet arbiter mem_arbiter '
                 'adapter fifo uart ddr')
        for name in units.split():
            yield simulation(name)
        for name in ('uart_irq_0', 'uart_irq_1'):
            yield simulation(name)
        for shape in ('default', 'small', 'direct', 'bank'):
            yield simulation('cache_' + shape, args=['--config', shape])
    if group == 'test-core':
        image = 'build/asm/interrupts.bin'
        yield simulation('core', 'interrupts', image, ['--bin', image])
        for seed in range(1, 9):
            image = f'build/asm/random_{seed}.bin'
            yield simulation('core', f'interrupts-{seed}', image,
                             ['--bin', image, '--random', '--random-irqs', '--seed', str(seed)])
        image = 'build/asm/bad_mtvec.bin'
        yield simulation('core', 'bad-mtvec', image, ['--bin', image, '--bad-mtvec'])
        for prog in core:
            image = f'build/asm/{prog}.bin'
            delays = [('fixed', ['--fixed-latency', '1']), ('random', ['--random', '--seed', '2'])]
            for delay, flags in delays:
                yield simulation('core', prog + '-' + delay, image, ['--bin', image, *flags])
        image = 'build/asm/zicsr_semantics.bin'
        yield simulation('hart2', 'hart2', image, ['--bin', image, '--fixed-latency', '2', '--hart-id', '2'])
        image = 'build/asm/redirect.bin'
        yield simulation('redirect', 'redirect', image, [image])
    if group == 'test-single':
        for shape in ['soc', 'soc_small']:
            for prog in [p for p in core if p != 'atomic_phantom'] + single:
                directory = 'sparse' if prog in single else 'asm'
                image = f'build/{directory}/{prog}.elf'
                for seed in ('0', '19'):
                    yield simulation(shape, f'{shape}-{prog}-{seed}', image,
                                     ['--elf', image, '--seed', seed])
    if group in ('test-quad', 'test-programs'):
        if group == 'test-quad':
            image = 'build/sparse/uart_interrupts.elf'
            yield simulation('quad_uart', 'serial-interrupts', image, ['--elf', image, '--serial-input'])
        firmware = group == 'test-programs'
        for prog in (['mnist_mt', 'atomics_mt'] if firmware else quad):
            image = f'build/{prog}.elf' if firmware else f'build/sparse/{prog}.elf'
            flags = []
            if prog == 'mcore4_lrsc_liveness':
                flags = ['--constrained-sc-loop']
            if prog == 'mcore4_lrsc_supersession':
                flags = ['--local-sc-only']
            if prog.startswith('device_to_'):
                flags = ['--handoff', prog.removeprefix('device_to_')]
            if firmware:
                fixture = 'build/atomics_mt.txt' if prog == 'atomics_mt' else f'tb/fixtures/{prog}.txt'
                flags = ['--exit-hart', '0', '--sim-exit-code', '0', '--max-cycles', '100000000',
                         '--uart-golden', fixture]
            for seed in ('0', '0xdeadbeef'):
                bench = 'quad_uart' if firmware else 'quad'
                name, deps, cmd = simulation(bench, prog + '-' + seed, image,
                                             ['--elf', image, '--inj-seed', seed, *flags])
                yield name, deps + ([fixture] if firmware else []), cmd
        if firmware:
            image = 'build/mnist_st.elf'
            yield simulation('soc_uart', 'mnist_st', image, ['--elf', image, '--sim-exit-code', '0',
                             '--max-cycles', '100000000', '--uart-golden', 'tb/fixtures/mnist_st.txt'])
    if group == 'test-random':
        count = int(os.environ.get('SEEDS', '128'))
        first = int(os.environ.get('FIRST', '1'))
        if count < 1 or first < 0:
            raise ValueError('SEEDS must be positive and FIRST nonnegative')
        for seed in range(first, first + count):
            delay = str(1 + seed % 0xfffffffe)
            elf = f'build/asm/random_{seed}.elf'
            binary = elf[:-3] + 'bin'
            yield simulation('core', f'core-{seed}', binary, ['--bin', binary, '--random', '--random-irqs',
                                                               '--seed', delay])
            yield simulation('soc', f'soc-{seed}', elf, ['--elf', elf, '--seed', delay])
            elf = f'build/sparse/shared_{seed}.elf'
            for inj in ('0', delay):
                yield simulation('quad', f'quad-{seed}-delay-{inj}', elf, ['--elf', elf, '--inj-seed', inj])
    if group == 'test-bitmanip':
        manifest = json.loads(Path('build/isa_ext/programs/manifest.json').read_text())
        for p in manifest:
            for top, mode in configurations(p):
                name = p['name']
                binary = 'quad' if top == 'quad_delay' else top
                yield f'{top}-{name}-{mode}', [f'build/obj_{binary}/run'], [
                    sys.executable, '-B', 'tb/run_isa_ext.py', name, top, mode]

    if group == 'test-arch':
        from arch.programs import programs
        for src in programs():
            cmd = [*PYTHON, 'tb/arch/check.py', src.stem]
            yield src.stem, ['build/obj_arch/run', 'build/model-cli'], cmd
    elif group == 'test-icarus':
        for name in ['bypass_matrix', 'branch_matrix', 'memory', 'md_matrix']:
            elf = f'build/asm/{name}.elf'
            yield name, ['build/model-cli', 'build/core-icarus', elf], [*PYTHON, 'tb/arch/icarus.py', elf]
    elif group == 'test-ddr':
        for name in [p for p in core if p != 'atomic_phantom'] + single:
            folder = 'asm' if name in core else 'sparse'
            elf = f'build/{folder}/{name}.elf'
            # soc_ctrl_reads checks the UART shim's zero status word.
            top = 'ddr_shim' if name == 'soc_ctrl_reads' else 'ddr_single'
            exe = f'build/obj_{top}/run'
            for c, u, phase in [(13, 12, 0), (13, 12, 6), (4, 3, 1), (4, 5, 2)]:
                yield f'{name}-{c}to{u}-p{phase}', [exe, elf], [exe, elf, str(c), str(u), str(phase)]
        exe = 'build/obj_ddr_single/run'
        elf = 'build/bridge-range.elf'
        yield 'address-range', [exe, elf], [exe, elf, '4', '5', '2']
        yield 'late-ready', [exe, 'build/ready.elf'], [exe, 'build/ready.elf', '4', '5', '2']
        for name in ['mcore4_message_passing', 'mcore4_amoswap_lock', 'mcore4_crossbank_alias']:
            elf = f'build/sparse/{name}.elf'
            exe = 'build/obj_ddr_quad/run'
            yield name, [exe, elf], [exe, elf, '4', '5', '1']
        exe = 'build/obj_no_ddr/run'
        yield 'never-ready', [exe, 'build/hello.img'], [*PYTHON, 'tb/boot/check.py', 'never-ready', exe]
    elif group in ('test-boot', 'test-reset'):
        if group == 'test-boot':
            yield simulation('board', 'reset-button')
            exe = 'build/obj_post/run'
            yield 'long-post', [exe], [*PYTHON, 'tb/boot/check.py', 'long-post', exe]
            for hart in range(4):
                for point in range(3):
                    image = f'build/sparse/start_{hart}_{point}.elf'
                    yield simulation('quad', f'start-{hart}-{point}', image, ['--elf', image])
        names = ('hello overwrite damaged cut-short lost-reply duplicate restart bad-type bad-length gap '
                 'overrun invalid-header idle verified-idle invalid-after-check bad-checksum '
                 'overflow sequence-wrap mnist_mt').split()
        if group == 'test-reset':
            for moment in ('finished', 'running', 'launch', 'transfer', 'banner', 'retained'):
                deps = ['build/obj_boot/run', 'build/hello.img']
                if moment in ('finished', 'running'):
                    deps.append('build/mnist_mt.img')
                if moment == 'retained':
                    deps.append('build/retained.bin')
                yield moment, deps, [*PYTHON, 'tb/boot/check.py', 'reset-' + moment]
            return
        for name in names:
            image = 'build/mnist_mt.img' if name == 'mnist_mt' else 'build/hello.img'
            yield name, ['build/obj_boot/run', image], [*PYTHON, 'tb/boot/check.py', name]
    elif group == 'test-nuttx':
        from nuttx.checks import CHECKS
        from nuttx.host import HOST
        if not __debug__:
            raise ValueError('test-nuttx requires Python assertions')
        yield 'rebuilt-images', [], [*PYTHON, 'tb/board/test_published.py', 'nuttx']
        yield 'serial-boot', [], [*PYTHON, '-m', 'tb.nuttx.boot']
        names = [c.__name__ for c in CHECKS + HOST] + [f'boot_late_{h}' for h in range(4)]
        for name in names:
            yield name, [], [*PYTHON, '-m', 'tb.nuttx.run', name]
    elif group == 'test-scripts':
        yield 'board-session', ['build/obj_boot/run', 'build/serial-print.img'], [
            *PYTHON, 'tb/board/test_session.py']
        for name in ('report', 'patterns', 'images'):
            yield 'recorded-' + name, [], [*PYTHON, 'tb/board/test_published.py', name]
        images = [f'build/{name}.img' for name in ('atomics_mt', 'mnist_mt', 'mnist_st')]
        yield 'rebuilt-images', ['-B', *images], [*PYTHON, 'tb/board/test_published.py', 'bare-metal']
        yield 'board-recordings', images, [*PYTHON, 'tb/board/test_recordings.py']
        yield 'board-shell', [], [*PYTHON, 'tb/board/test_shell.py']
        for mode in ('pipe', 'pty'):
            cmd = [*PYTHON, 'tb/host/keyboard.py', mode]
            yield 'keyboard-' + mode, ['build/sim', 'build/keyboard.elf'], cmd
        for mode in ('spacing', 'buffer'):
            cmd = [*PYTHON, 'tb/host/keyboard_paste.py', mode, 'build/sim']
            yield 'keyboard-' + mode, ['build/sim', 'build/asm/keyboard_paste.elf'], cmd
        yield 'address-range', ['build/sim', 'build/ddr-range.elf'], [
            *PYTHON, 'tb/host/scripts.py', 'address-range']
        yield 'latency', ['build/sim', 'build/latency.elf'], [*PYTHON, 'tb/host/scripts.py', 'latency']
        names = 'image boot-hex instructions invalid-elf-section recording crash-text tools'.split()
        names += [f'record-{s}-{n}' for s in ('atomics', 'mnist-one-core', 'mnist-four-cores')
                  for n in range(1, 4)]
        demos = {'hello': 'hello', 'atomics-history': 'atomics_mt'}
        if target != 'test':
            demos['mnist'] = 'mnist_mt'
        for name in names + list(demos):
            deps = []
            if name in demos:
                deps = ['build/sim', f'build/{demos[name]}.elf']
            yield name, deps, [*PYTHON, 'tb/host/scripts.py', name]


def simulation(top, name=None, image=None, args=()):
    exe = f'build/obj_{top}/run'
    return name or top, [exe] + ([image] if image else []), [exe, *args]


def run_case(make, jobs, deps, cmd, log, env):
    if deps:
        build = [make, '--no-print-directory', '-s', 'JOBS=' + jobs, *deps]
        print(shlex.join(build), file=log, flush=True)
        subprocess.run(build, stdout=log, stderr=subprocess.STDOUT, check=True)
    if cmd:
        print(shlex.join(cmd), file=log, flush=True)
        subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, check=True, timeout=1200, env=env)


def logged_case(task, group, logs, make, jobs):
    name, deps, cmd = task
    path = logs / f'{group}-{name}.log'
    with path.open('w') as log:
        started = monotonic()
        try:
            env = None
            if group == 'test-random':
                env = dict(os.environ, TEST_INSTRUCTION_COUNTS='1')
            run_case(make, jobs, deps, cmd, log, env)
            if env:
                from random_program import print_counts
                log.flush()
                print_counts(Path(deps[-1]).with_suffix('.elf'), path, log)
        except (OSError, ValueError, subprocess.SubprocessError) as err:
            if (name == 'rebuilt-images' and isinstance(err, subprocess.CalledProcessError)
                    and err.cmd == cmd and err.returncode == 77):
                print(f'SKIP {group} {name}: {path.read_text().splitlines()[-1]}', flush=True)
                return 'skipped'
            print(err, file=log)
            print(f'FAIL {group} {name} ({path})', flush=True)
            return str(path)
        finally:
            if group == 'test-nuttx':
                print(f'{monotonic() - started:.1f} seconds', file=log)
    print(f'PASS {group} {name}', flush=True)


def main(target, make, jobs, *groups):
    jobs = str(max(1, min(8, int(jobs))))
    logs = Path('build/logs')
    logs.mkdir(parents=True, exist_ok=True)
    failed = []
    passed = skipped = 0
    for group in groups if target in ('test', 'test-full') else [target]:
        path = logs / f'{group}-inventory.log'
        try:
            if group == 'test-nuttx':
                files = ['build/nuttx/nuttx.elf', 'build/nuttx/nuttx.bin',
                         'build/nuttx/tree/apps/external/mnist/mnist_data.h']
                # make nuttx names only the .img. Rebuild it if a test input has gone missing.
                rebuild = [] if all(Path(f).is_file() for f in files) else ['-W', 'nuttx/build.sh']
                deps = ['-j' + jobs, *rebuild, 'build/nuttx.img', 'build/obj_nuttx/run',
                        'build/obj_nuttx_boot/run']
                with path.open('w') as log:
                    run_case(make, jobs, deps, [], log, None)
            if group == 'test-bitmanip':
                with path.open('w') as log:
                    run_case(make, jobs, [], [*PYTHON, 'tb/isa_ext_programs.py'], log, None)
            tasks = list(cases(group, target))
            if not tasks:
                raise ValueError(f'{group} has no cases')
        except (OSError, ValueError, subprocess.SubprocessError) as err:
            with path.open('a') as log:
                print(err, file=log)
            failed.append(str(path))
            continue
        # NuttX cases have private simulator processes and share read-only build products.
        workers = int(jobs) if group == 'test-nuttx' else 1
        with ThreadPoolExecutor(max_workers=workers) as pool:
            for result in pool.map(lambda task: logged_case(task, group, logs, make, jobs), tasks):
                if result == 'skipped':
                    skipped += 1
                elif result:
                    failed.append(result)
                else:
                    passed += 1
    summary = f'{target}: {passed} passed'
    if skipped:
        summary += f', {skipped} skipped'
    if failed:
        summary += ', failed ' + ', '.join(failed)
    elif not skipped:
        summary += ', all passed'
    print(summary, flush=True)
    return bool(failed)


if __name__ == '__main__':
    sys.exit(main(*sys.argv[1:]))
