# SPDX-License-Identifier: AGPL-3.0-or-later
"""Select a cold seed budget using only six chronological windows per phase."""
from dataclasses import dataclass
from itertools import product
import json
from zipfile import ZipFile

from cold_seed_evidence import probe_rows
from corner_batch_bound import as_csv
from direct_refill_evidence import ROOT, words
from patch_frontier_evidence import decode_rows
from seed_edge_evidence import by_window
from seed_queue_codec import U32, certified_prefix, seed_queue, truncate
from seed_tile_use import planar_tiles, predicted_tiles, tile_rows

# A rectangular grid fixed before scoring. Smaller budgets win equal prefix sums.
CHOICES = tuple(product((25, 49, 81), (16, 32, 64, 128, 256), (0, 2, 4, 8)))
CONTROL = (81, 256, 0)


@dataclass
class Window:
    phase: str
    number: int
    shape: tuple
    keys: tuple
    floor: object
    rows: list
    reads: list
    denial: int


def read_window(archive, sample, edges):
    w = sample['window']
    blob = archive.read(f'full/tiles-{w}-0.bin')
    packet = words(blob)
    keys, floor = seed_queue(blob)
    stem = f'scalar/patch-{w}-0'
    rows = decode_rows(words(archive.read(stem+'.oracle')))
    probes = probe_rows(archive.read(stem+'.probes'))
    if len(rows) != min(1024, sample['count']) or len(rows) != len(probes):
        raise ValueError('scalar trace length')
    rows, probes = rows[:480], probes[:480]
    addresses = tile_rows(rows, probes, packet[3:6])
    reads = [frozenset(pop + offer + probe + neighbors)
             for (pop, offer, probe), neighbors in zip(addresses, planar_tiles(rows, packet), strict=True)]
    denied = min((at-1 for at, node, direction, terminal, ok in edges if not ok), default=len(rows))
    return Window(sample['phase'], w, packet[3:5], keys, floor, rows, reads, denied)


def score(window, choice):
    tiles, cap, reach = choice
    keys, floor = truncate(window.keys, window.floor, cap)
    # Only keys actually staged vote, including the extreme priority groups.
    directory = predicted_tiles(*window.shape, [(k & U32, k >> 32) for k in keys], tiles, reach)
    spatial = next((i for i, reads in enumerate(window.reads) if not reads <= directory), len(window.rows))
    queue = certified_prefix(keys, floor, window.rows)
    ceiling = min(spatial, queue, window.denial)
    return dict(tiles=tiles, cap=cap, reach=reach, kept=len(keys),
                floor='' if floor is None else floor, spatial=spatial, queue=queue,
                denial=min(window.denial, len(window.rows)), ceiling=ceiling)


def select(training):
    if len(training) != 6:
        raise ValueError('exactly six training windows required')
    totals = []
    for choice in CHOICES:
        scores = [score(w, choice) for w in training]
        totals.append(dict(tiles=choice[0], cap=choice[1], reach=choice[2],
                           training_rows=sum(s['ceiling'] for s in scores)))
    best = max(totals, key=lambda s: s['training_rows'])
    return (best['tiles'], best['cap'], best['reach']), totals


def study():
    training, details = [], []
    with ZipFile(ROOT/'m5-seed-edge-demand.zip') as archive:
        cases = json.loads(archive.read('sample.json'))
        edges = by_window(archive.read('scalar/checks/video.log').decode(), 'hr_scalar_edge')
        for phase in ('negotiation', 'second chance'):
            samples = [s for s in cases if s['phase'] == phase]
            ids = [s['window'] for s in samples]
            if len(ids) != 12 or ids != sorted(set(ids)):
                raise ValueError('expected twelve chronological strata')
            windows = [read_window(archive, s, edges[s['window']]) for s in samples[:6]]
            best, grid = select(windows)
            training.extend(dict(phase=phase, **row) for row in grid)
            windows.extend(read_window(archive, s, edges[s['window']]) for s in samples[6:])
            for i, w in enumerate(windows):
                for name, choice in [('selected', best), ('control', CONTROL)]:
                    details.append(dict(phase=phase, stratum=i+1, split='train' if i<6 else 'held',
                                        window=w.number, policy=name, **score(w, choice)))
    return training, details


if __name__ == '__main__':
    for name, data in zip(('training', 'windows'), study(), strict=True):
        (ROOT/f'seed_coupled_policy_{name}.csv').write_text(as_csv(data))
