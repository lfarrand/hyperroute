# SPDX-License-Identifier: AGPL-3.0-or-later
"""Measure prepared captures in shuffled rounds on StudyPC and reopen each completed row."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import random
import subprocess

SIZES = {161: 122, 530: 542, 540: 8266, 560: 1926, 1121: 8192, 1164: 2060}
MODES = ('cpu', 'staged', 'resident')


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def order():
    rng = random.Random(11903)
    trials = []
    for round_id in range(1, 8):
        group = [(round_id, build, mode) for build in SIZES for mode in MODES]
        rng.shuffle(group)
        trials.extend(group)
    return trials


def validate(r, mode, build):
    device = 'AMD Radeon RX 9070 XT' if mode != 'cpu' else 'CPU'
    if r['mode'] != mode or r['device'] != device or r['count'] != SIZES[build]:
        raise ValueError('capture, mode or device changed')
    if r['wall_ns'] <= 0 or not 0 <= r['initial_upload_ns'] <= r['setup_ns']:
        raise ValueError('invalid trial clock')
    if (mode == 'resident') != (r['initial_upload_ns'] > 0):
        raise ValueError('unexpected initial upload')
    chunks = r['batches']
    if len(chunks) != (r['count']+255)//256:
        raise ValueError('incomplete batch sequence')
    for at, s in zip(range(0, r['count'], 256), chunks):
        if s['begin'] != at or s['count'] != min(256, r['count']-at):
            raise ValueError('batch bounds differ from capture')
        durations = [s[k] for k in ('wall_ns','pack_ns','enqueue_ns','wait_ns','upload_ms','kernel_ms','download_ms')]
        if not all(math.isfinite(v) for v in durations) or min(durations[:4]) < 0 or sum(durations[1:4]) > durations[0]:
            raise ValueError('invalid submission intervals')
        if mode != 'staged' and (s['pack_ns'] or s['upload_ms']):
            raise ValueError('unexpected input staging')
        if mode == 'cpu' and any(durations[1:]):
            raise ValueError('unexpected device timing in CPU control')
    if sum(s['wall_ns'] for s in chunks) > r['wall_ns']:
        raise ValueError('batch intervals exceed trial interval')


def atomic_json(path, data):
    tmp = path.with_suffix('.tmp')
    tmp.write_text(json.dumps(data, indent=2)+'\n')
    tmp.replace(path)


def measure(exe, captures, out):
    exe = exe.resolve()
    out.mkdir(exist_ok=True)
    known = json.loads((captures/'inputs.json').read_bytes())
    inputs = {f'build-{b}.bin': sha(captures/f'build-{b}.bin') for b in SIZES}
    if any(known[n].lower() != h for n,h in inputs.items()):
        raise ValueError('capture checksum mismatch')
    trials = order()
    settings = dict(inputs=inputs, binaries={n:sha(exe.with_name(n)) for n in
                    (exe.name, 'amdhip64_7.dll', 'amd_comgr.dll')}, order=trials, batch_capacity=256)
    pins = out/'settings.json'
    if pins.exists():
        if json.loads(pins.read_bytes()) != json.loads(json.dumps(settings)):
            raise ValueError('pinned study changed')
    elif any(out.iterdir()):
        raise ValueError('existing study without settings')
    else:
        atomic_json(pins, settings)
    for round_id, b, mode in trials:
        path = out/f'{round_id}-{b}-{mode}.json'
        if path.exists():
            r = json.loads(path.read_bytes())
            if (r['round'], r['build']) != (round_id, b):
                raise ValueError('saved row belongs to another trial')
            validate(r, mode, b)
            continue
        proc = subprocess.run([exe, mode, captures/f'build-{b}.bin'], check=True, stdout=subprocess.PIPE, timeout=90)
        r = json.loads(proc.stdout)
        validate(r, mode, b)
        r.update(round=round_id, build=b)
        atomic_json(path, r)
        print(round_id, b, mode, r['wall_ns'], flush=True)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for arg in ('exe','captures','out'):
        p.add_argument(arg, type=Path)
    args = p.parse_args()
    measure(args.exe, args.captures, args.out)
