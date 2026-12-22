# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run the six StudyPC trials in a fresh stage. Only seal declared experiment files."""
from datetime import datetime, timezone
from hashlib import sha256
import json
import os
from pathlib import Path, PurePosixPath
import stat
import subprocess
import sys
from tempfile import TemporaryDirectory
import time
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parent
TRIALS = ('r1-d2', 'r1-d14', 'r2-d14', 'r2-d2', 'r3-d2', 'r3-d14')
FLAGS = ['--threads', '2', '--speculate', '2', '--profile-residual', '--large-pages',
         '--edge-clearance-um', '10.0', '--min-clearance-um', '100.0',
         '--hole-clearance-um', '0.0', '--hole-to-hole-um', '250.0']
DSN = '24b73ce27ab69e0894a2ab4c74e01bb54c53807b32fe9ed79a9e58d475647471'
SESSION = '4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7'
ALLOWED = ['settings.json', 'source-pins.json', 'cpu.json', 'build.json', 'samples.jsonl', 'golden.json',
           *(f'{t}/{n}' for t in TRIALS for n in ('video.json', 'video.ses', 'video.log', 'process.json')),
           *(f'{t}/import.json' for t in TRIALS[:2])]


def check(ok, message):
    if not ok:
        raise ValueError(message)


def regular(root, name):
    rel = PurePosixPath(name)
    check(str(rel) == name and not rel.is_absolute() and '..' not in rel.parts and
          '\\' not in name and ':' not in name, f'unsafe member {name}')
    cur = root
    for n in rel.parts:
        cur /= n
        info = cur.lstat()
        check(not stat.S_ISLNK(info.st_mode) and not getattr(info, 'st_file_attributes', 0) & 1024,
              f'link in {name}')
    check(stat.S_ISREG(info.st_mode), f'not a regular file {name}')
    return cur


def digest(p):
    return sha256(p.read_bytes()).hexdigest()


def read(p):
    return json.loads(p.read_bytes())


def save(path, data):
    with path.open('x', encoding='utf8') as f:
        json.dump(data, f, indent=2)
        f.write('\n')


def utc():
    return datetime.now(timezone.utc).isoformat()


def pins():
    settings = read(ROOT/'settings.json')
    check(settings['trials'] == list(TRIALS) and settings['flags'] == FLAGS and
          settings['inputs']['ab/dsns/video.dsn'] == DSN and settings['session'] == SESSION, 'settings')
    for n, h in settings['inputs'].items():
        check(digest(regular(ROOT, n)) == h, n)
    check(not (ROOT/'ab/dsns/video.kicad_dru').exists(), 'unexpected rules')
    check(digest(ROOT/'source-pins.json') == settings['pins_sha256'], 'source manifest')
    for n, h in read(ROOT/'source-pins.json').items():
        check(digest(regular(ROOT/'source', n)) == h, n)
    return settings


def build():
    pins()
    if (ROOT/'build.json').exists():
        check(digest(ROOT/'build/hyperroute.exe') == read(ROOT/'build.json')['binary'], 'binary changed')
        return
    check(not any((ROOT/t).exists() for t in TRIALS), 'build pin missing after trial')

    cc = 'C:/Program Files/LLVM/bin/clang++.exe'
    args = ['cmake', '-S', 'source', '-B', 'build', '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
            '-DKR_BUILD_TESTS=OFF', '-DKR_NATIVE_GPU=OFF', '-DCMAKE_CXX_COMPILER=' + cc]
    subprocess.run(args, check=True)
    subprocess.run(['cmake', '--build', 'build', '--target', 'hyperroute', '--parallel', '8'], check=True)
    save(ROOT/'build.json', dict(binary=digest(ROOT/'build/hyperroute.exe'), configure=args,
         compiler=subprocess.check_output([cc, '--version'], text=True).splitlines()[:2]))


def route(trial):
    check(trial in TRIALS, trial)
    pins()
    for t in TRIALS[:TRIALS.index(trial)]:
        check(read(ROOT/t/'process.json')['returncode'] == 2, 'previous trial incomplete')
    arm = ROOT/trial
    if (arm/'process.json').exists():
        validate_trial(trial)
        return
    arm.mkdir()
    exe = ROOT/'build/hyperroute.exe'
    check(digest(exe) == read(ROOT/'build.json')['binary'], 'binary changed')
    dist = trial.split('-d')[1]
    args = [str(exe), '--input', '../ab/dsns/video.dsn', '--output', 'video.ses', '--report', 'video.json', *FLAGS]
    env = {k:v for k,v in os.environ.items() if not k.startswith('HR_')}
    env.update(HR_GPU_ENGINE='cpu', HR_CREW_ISSUE_DISTANCE=dist)
    sys.path.insert(0, str(ROOT/'tools'))
    from ab_bench import _win_process_cpu_seconds
    with (arm/'video.log').open('xb') as log:
        began = utc()
        start = time.perf_counter_ns()
        child = subprocess.Popen(args, cwd=arm, env=env, stdout=log, stderr=subprocess.STDOUT)
        code = child.wait()
        elapsed = time.perf_counter_ns() - start
        ended = utc()
        cpu_seconds = _win_process_cpu_seconds(child)
    save(arm/'process.json', dict(trial=trial, pid=child.pid, parent=os.getpid(), start=began, end=ended,
         process_ns=elapsed, cpu_seconds=cpu_seconds, binary=digest(exe), returncode=code, flags=args[1:], distance=int(dist), engine='cpu'))
    validate_trial(trial)


def validate_trial(trial):
    arm = ROOT/trial
    receipt = read(arm/'process.json')
    check(receipt['returncode'] == 2 and receipt['cpu_seconds'] > 0 and receipt['process_ns'] > 0
          and receipt['trial'] == trial and receipt['distance'] == int(trial.split('-d')[1])
          and receipt['binary'] == read(ROOT/'build.json')['binary'], 'invalid trial receipt')
    sys.path.insert(0, str(ROOT/'tools'))
    from ab_bench import session_hash
    check(session_hash(arm/'video.ses') == SESSION, 'session mismatch')
    report = read(arm/'video.json')
    check(not report['stopped_early'] and report['workers'] == 2 and report['work']['spec_replicas'] == 1
          and report['large_pages']['requested'], 'workers or options differ')


def import_arm(trial):
    check(trial in TRIALS[:2], trial)
    pins()
    sys.path.insert(0, str(ROOT/'tools'))
    sys.path.insert(0, str(ROOT/'bench/profiles/item19/neighbour-packets'))
    from qualify import kicad, qualify
    version = subprocess.check_output(['kicad-cli', 'version'], text=True).strip()
    check(version == kicad._pcbnew().Version() == '10.0.8', 'KiCad version')
    golden = read(ROOT/'golden.json')
    if (ROOT/trial/'import.json').exists():
        check(read(ROOT/trial/'import.json') == dict(kicad=version, **golden), 'invalid previous import')
        return
    with TemporaryDirectory(dir=ROOT) as tmp:
        actual = qualify(ROOT, ROOT/trial, 'video', 'video', golden, Path(tmp))
    check(actual == golden, 'same-export import differs')
    save(ROOT/trial/'import.json', dict(kicad=version, **actual))


def seal():
    files = {n: regular(ROOT, n) for n in ALLOWED}
    with ZipFile(ROOT/'results.partial', 'x', compression=ZIP_DEFLATED) as z:
        for n, p in files.items():
            z.write(p, n)
        z.writestr('sha256.json', json.dumps({n:digest(p) for n,p in files.items()}, indent=2))
    (ROOT/'results.partial').rename(ROOT/'results.zip')


if __name__ == '__main__':
    os.chdir(ROOT)
    {'build':build, 'route':route, 'import':import_arm, 'seal':seal}[sys.argv[1]](*sys.argv[2:])
