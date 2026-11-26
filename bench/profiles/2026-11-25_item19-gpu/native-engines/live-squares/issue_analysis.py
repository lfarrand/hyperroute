# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join ordered square demand to actual batch submissions and observed GPU completion intervals."""
import argparse
from collections import deque
import hashlib
import json
from pathlib import Path
from statistics import median
import struct
from zipfile import ZipFile

from study import BUILDS, demands, observations


def trace_build(raw, build):
    magic, version, number, _, _, _, x0, y0, x1, y1, layers = struct.unpack_from('<11I', raw)
    if (magic, version, number) != (0x51535248, 1, build):
        raise ValueError('unexpected capture header')
    cells = [r[:3] for r in struct.iter_unpack('<54I', raw[44:])]
    bounds = (x0//4, y0//4, x1//4, y1//4)
    if len(cells) != len(set(cells)) or any(l >= layers or not (
            bounds[0] <= x <= bounds[2] and bounds[1] <= y <= bounds[3]) for l, x, y in cells):
        raise ValueError('invalid captured demand')
    return cells, bounds


def issue_mix(cells, bounds, batches, lifo=False):
    demand = {square: at for at, square in enumerate(cells, 1)}
    pending = deque()
    seen = set()
    result = []
    consumed = 0
    for batch in batches:
        at = batch['at']
        if not consumed < at <= len(cells):
            raise ValueError('non-increasing issue position')
        for layer, x, y in cells[consumed:at]:
            tile = (layer, x//4, y//4)
            if tile not in seen:
                seen.add(tile)
                pending.append(tile)
        consumed = at
        if len(pending) < 16:
            raise ValueError('fewer than sixteen tiles at issue')
        before = after = unused = 0
        for _ in range(16):
            layer, tx, ty = pending.pop() if lifo else pending.popleft()
            for y in range(max(4*ty, bounds[1]), min(4*ty+3, bounds[3])+1):
                for x in range(max(4*tx, bounds[0]), min(4*tx+3, bounds[2])+1):
                    index = demand.get((layer, x, y))
                    if index is None:
                        unused += 1
                    elif index <= at:
                        before += 1
                    else:
                        after += 1
        if not lifo and before + after + unused != batch['squares']:
            raise ValueError('reconstructed output count differs from device submission')
        result.append(dict(at=at, already_requested=before, future=after, never_requested=unused))
    return result


def analyze(fixture, measurements):
    reference = demands(fixture)
    records = []
    with ZipFile(fixture) as captures, ZipFile(measurements) as trials:
        settings = json.loads(trials.read('settings.json'))
        if settings['fixture'] != hashlib.sha256(fixture.read_bytes()).hexdigest():
            raise ValueError('capture archive differs from trial settings')
        for tag in ('gpu-1', 'gpu-2', 'gpu-3'):
            checked = json.loads(trials.read(f'{tag}/checked.json'))
            log = trials.read(f'{tag}/video.log')
            if hashlib.sha256(log).hexdigest() != checked['hashes']['video.log'] or checked['session'] != settings['session']:
                raise ValueError('live evidence differs from checked trial')
            obs = observations(log.decode(), reference, tag, engine=settings['engine'])
            if json.loads(json.dumps(obs['submissions'])) != checked['submissions']:
                raise ValueError('submission journal differs from raw log')
            submitted = []
            for b in BUILDS:
                trace, bounds = trace_build(captures.read(f'captures/build-{b}.bin'), b)
                batches = obs['submissions'][b]
                counts = obs['builds'][b]
                fifo = issue_mix(trace, bounds, batches)
                newer = issue_mix(trace, bounds, batches, lifo=True)
                if sum(s['future'] for s in fifo) != counts['ready'] + counts['in_flight']:
                    raise ValueError('future demand differs from observed late and ready prices')
                for batch, current, newest in zip(batches, fifo, newer, strict=True):
                    submitted.append(dict(build=b, fifo=current, newest_first_model=newest, **batch))
            records.append(dict(tag=tag, requests=sum(b['requests'] for b in obs['builds'].values()),
                                ready=sum(b['ready'] for b in obs['builds'].values()), batches=submitted))
    return records


def summarize(records):
    valid_device_clock = all(min(b['upload_ms'], b['compute_ms'], b['download_ms']) >= 0
                             for r in records for b in r['batches'])
    rows = []
    for r in records:
        batches = r['batches']
        total = lambda field: sum(b['fifo'][field] for b in batches)
        rows.append(dict(tag=r['tag'], outputs=sum(b['squares'] for b in batches),
                         already_requested=total('already_requested'), future=total('future'),
                         never_requested=total('never_requested'), ready=r['ready'],
                         newest_first_future=sum(b['newest_first_model']['future'] for b in batches),
                         observed_completion_median_us=median(b['observed_ns'] for b in batches)/1000,
                         device_compute_median_us=(median(b['compute_ms'] for b in batches)*1000
                                                   if valid_device_clock else None)))
    return rows


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('fixture', type=Path)
    parser.add_argument('measurements', type=Path)
    args = parser.parse_args()
    records = analyze(args.fixture, args.measurements)
    print(json.dumps(dict(trials=summarize(records), submissions=records), indent=2))
