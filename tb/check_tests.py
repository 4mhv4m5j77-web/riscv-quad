"""Require a passing original and a behavioral failure from each edited design."""
from pathlib import Path
import subprocess
import sys
import tempfile

from mutations import BUGS
from tests import cases


def stage(work, source, before, after):
    text = source.read_text()
    edits = [(before, after)] if isinstance(before, str) else zip(before, after, strict=True)
    for old, new in edits:
        if text.count(old) != 1 or old == new:
            raise ValueError(f'{source} needs exactly one match for {old!r} and a different replacement')
        text = text.replace(old, new)
    for name in ('Makefile', 'fw', 'rtl', 'tb', 'scripts', 'sim', 'model', 'docs'):
        path = Path(name)
        if path == source or path in source.parents:
            continue
        (work / path).symlink_to(path.resolve())
    for parent in reversed(source.parents):
        if parent == Path('.'):
            continue
        (work / parent).mkdir()
        for child in parent.iterdir():
            if child != source and child not in source.parents:
                (work / child).symlink_to(child.resolve())
    (work / source).write_text(text)


def run(make, jobs, deps, cmd, cwd, log):
    subprocess.run([make, '-s', '--no-print-directory', 'JOBS=' + jobs, *deps],
                   cwd=cwd, check=True, stdout=log, stderr=subprocess.STDOUT)
    log.flush()
    start = log.tell()
    result = subprocess.run(cmd, cwd=cwd, stdout=log, stderr=subprocess.STDOUT, timeout=240)
    log.seek(start)
    return result.returncode, log.read()


def main(make, jobs):
    jobs = str(max(1, min(8, int(jobs))))
    out = Path('build/check-tests')
    out.mkdir(exist_ok=True, parents=True)
    passed = set()
    failed = []
    for index, (file, before, after, test, description) in enumerate(BUGS, 1):
        group, name = test.split('/')
        path = out / f'{index:02d}-{name}.log'
        try:
            task, = [(deps, cmd) for case, deps, cmd in cases(group, group) if case == name]
            with path.open('w+') as log, tempfile.TemporaryDirectory(dir=out) as tmp:
                print(f'{description}\n{file}\n- {before}\n+ {after}\n{test}', file=log, flush=True)
                stage(Path(tmp), Path(file), before, after)
                if test not in passed:
                    code, _ = run(make, jobs, *task, '.', log)
                    if code:
                        raise ValueError('original design failed the selected case')
                    passed.add(test)
                code, output = run(make, jobs, *task, tmp, log)
                if code == 0:
                    raise ValueError('test passed with the deliberate bug')
                markers = ('DIVERGENCE:', 'DIVERGENCE cycle=', 'FAIL ', 'CACHE-TB FATAL', ' edge=',
                           'bad UART stop bit', 'DDR byte mismatch at',
                           'instruction differs from serial image', 'unexpected serial output')
                if not any(marker in output for marker in markers):
                    raise ValueError(f'exit {code} without a checker diagnostic')
            print(f'PASS {test} caught: {description} ({path})', flush=True)
        except (OSError, ValueError, subprocess.SubprocessError) as err:
            with path.open('a') as log:
                print(err, file=log)
            print(f'FAIL {test}: {err} ({path})', flush=True)
            failed.append(str(path))
    print('failed ' + ', '.join(failed) if failed else f'all {len(BUGS)} deliberate bugs detected')
    return bool(failed)


if __name__ == '__main__':
    sys.exit(main(*sys.argv[1:]))
