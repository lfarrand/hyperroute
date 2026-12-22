# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay read-only edge decisions from the sampled scalar and proposal logs."""
from collections import Counter, OrderedDict, defaultdict
from dataclasses import dataclass
import json
from pathlib import Path
import struct
from zipfile import ZipFile

from corner_batch_bound import as_csv
from direct_refill_evidence import ledger, words
from patch_frontier_evidence import decode_rows


ROOT = Path(__file__).resolve().parent
ARCHIVE = ROOT / 'm5-seed-edge-demand.zip'
STEPS = ((1, 0), (1, 1), (0, 1), (-1, 1), (-1, 0), (-1, -1), (0, -1), (1, -1))
CAPACITIES = (0, 16, 36, 37, 64, 256, 1024)


@dataclass(frozen=True)
class Check:
    phase: str
    window: int
    pop: int
    net: int
    node: int
    direction: int
    terminal: int
    allowed: int
    target: int
    plane_size: int
    geometry_epoch: int = 0

    def key(self):
        # The cache is cleared when its geometry/rules image changes.
        return self.net, self.node, self.direction, self.terminal

    def record(self):
        return [self.window, self.pop, self.node, self.direction, self.terminal, self.allowed]


def streams(run):
    log = run.read('scalar/checks/video.log').decode()
    sample = json.loads(run.read('sample.json'))
    phases = [line.split('\t')[1] for line in log.splitlines() if line.startswith('hr_window_mode\t')]
    identities = [line.split() for line in log.splitlines() if line.startswith('hr_live_indexed ')]
    contexts = {}
    for case in sample:
        w = case['window']
        _, net, *_bounds, count, _digest = identities[w]
        phase = 'negotiation' if phases[w].startswith('negotiate ') else phases[w]
        with run.open(f'full/tiles-{w}-0.bin') as packet:
            version, ordinal, part, nx, ny, layers, packet_net = struct.unpack('<7I', packet.read(28))
        if ((version, ordinal, part, layers, packet_net) != (3, w, 0, 4, int(net))
                or phase != case['phase'] or int(count) != case['count']):
            raise ValueError('sample disagrees with scalar identity or entry image')
        rows = decode_rows(words(run.read(f'scalar/patch-{w}-0.oracle')))
        if len(rows) != min(1024, int(count)):
            raise ValueError('incomplete scalar pop capture')
        contexts[w] = phase, int(net), nx, ny, layers, rows

    scalar = []
    windows = defaultdict(list)
    last = (-1, -1, -1)
    for w, pop, node, direction, terminal, allowed in ledger(log, 'hr_scalar_edge'):
        phase, net, nx, ny, layers, rows = contexts[w]
        if (not 1 <= pop <= len(rows) or rows[pop-1][0] != node or not 0 <= direction < 8
                or terminal not in (0, 1) or allowed not in (0, 1)
                or (w, pop, direction) <= last):
            raise ValueError('invalid or unordered scalar geometry request')
        last = w, pop, direction
        layer, point = divmod(node, nx * ny)
        y, x = divmod(point, nx)
        dx, dy = STEPS[direction]
        if not (0 <= layer < layers and 0 <= x+dx < nx and 0 <= y+dy < ny):
            raise ValueError('edge crosses grid boundary')
        check = Check(phase, w, pop, net, node, direction, terminal, allowed,
                      node + dy*nx + dx, nx*ny)
        scalar.append(check)
        windows[w].append(check)

    result = {'scalar': scalar}
    for arm in ('full', 'ring'):
        arm_log = run.read(f'{arm}/checks/video.log').decode()
        expected = []
        proposals = ledger(arm_log, 'hr_seed_proposal')
        for case, (w, proposed, used, _stop, _ns) in zip(sample, proposals, strict=True):
            if w != case['window'] or not 0 <= used <= proposed:
                raise ValueError('invalid proposal')
            retired = [q for q in windows[w] if q.pop <= used]
            if any(not q.allowed for q in retired):
                raise ValueError('denied edge in retired row')
            expected.extend(retired)
            if used < proposed:
                for q in windows[w]:
                    if q.pop == used+1:
                        expected.append(q)
                        if not q.allowed:
                            break
                else:
                    raise ValueError('missing scalar denial')
        if [q.record() for q in expected] != ledger(arm_log, 'hr_checked_edge'):
            raise ValueError('proposal validation differs from scalar')
        result[arm] = expected
    return result


def replay(checks, capacity, reset_window=False):
    """One global capacity, net in the key. Compare each answer before counting it."""
    if capacity < 0:
        raise ValueError('negative cache capacity')
    cache = OrderedDict()
    counts = defaultdict(Counter)
    previous = None
    for q in checks:
        scope = (q.geometry_epoch, q.window if reset_window else None)
        if scope != previous:
            cache.clear()
        previous = scope
        c = counts[q.phase, q.window]
        c['queries'] += 1
        c['terminal'] += q.terminal
        key = q.key()
        if key in cache:
            answer = cache[key]
            if answer != q.allowed:
                raise ValueError(f'cached answer differs from original: {q.record()}')
            cache.move_to_end(key)
            c['hits'] += 1
            c['terminal_hits'] += q.terminal
            c['denied_hits'] += 1 - answer
        else:
            answer = q.allowed
            c['misses'] += 1
            c['denied_misses'] += 1 - answer
            if capacity:
                if len(cache) == capacity:
                    cache.popitem(last=False)
                    c['evictions'] += 1
                cache[key] = answer
    return counts


def boundaries(checks):
    """Within each geometry epoch, count keys with multiple removed values."""
    views = {
        'drop net': lambda q: ((q.node, q.direction, q.terminal), q.net),
        'drop layer': lambda q: ((q.net, q.node % q.plane_size, q.direction, q.terminal),
                                 q.node // q.plane_size),
        'drop direction': lambda q: ((q.net, q.node, q.terminal), q.direction),
        'drop kind': lambda q: ((q.net, q.node, q.direction), q.terminal),
        'reverse near': lambda q: ((q.net, min(q.node, q.target), max(q.node, q.target)), q.node),
        'reverse terminal': lambda q: ((q.net, min(q.node, q.target), max(q.node, q.target)), q.node),
        'cross window': lambda q: (q.key(), q.window),
    }
    results = []
    for name, project in views.items():
        groups = defaultdict(dict)
        conflict = set()
        witness = ''
        for q in checks:
            if (name == 'reverse near' and q.terminal) or (name == 'reverse terminal' and not q.terminal):
                continue
            projected, field = project(q)
            key = q.geometry_epoch, projected
            observations = groups[key]
            for (other_field, answer), prior in observations.items():
                if other_field != field and q.allowed != answer:
                    conflict.add(key)
                    if not witness:
                        witness = f'{prior.record()} / {q.record()}'
            observations.setdefault((field, q.allowed), q)
        multiple = sum(len({field for field, answer in obs}) > 1 for obs in groups.values())
        results.append(dict(projection=name, distinct_keys=len(groups), shared_keys=multiple,
                            contradictory_shared_keys=len(conflict), first_witness=witness))
    return results


COLUMNS = ('queries', 'terminal', 'hits', 'terminal_hits', 'misses', 'denied_hits', 'denied_misses', 'evictions')


def tables(run):
    observed = streams(run)
    phases, windows = [], []
    for arm, checks in observed.items():
        for scope in ('window', 'net-tagged'):
            for capacity in CAPACITIES:
                totals = defaultdict(Counter)
                for (phase, window), stats in replay(checks, capacity, scope == 'window').items():
                    totals[phase].update(stats)
                    if scope == 'net-tagged' and capacity == 64:
                        windows.append(dict(stream=arm, phase=phase, window=window, capacity=capacity,
                                            **{k: stats[k] for k in COLUMNS}))
                for phase, stats in totals.items():
                    phases.append(dict(stream=arm, scope=scope, capacity=capacity, phase=phase,
                                       **{k: stats[k] for k in COLUMNS}))
    return {'seed_geometry_cache.csv': phases, 'seed_geometry_cache_windows.csv': windows,
            'seed_geometry_cache_boundaries.csv': boundaries(observed['scalar'])}


if __name__ == '__main__':
    with ZipFile(ARCHIVE) as archive:
        for filename, rows in tables(archive).items():
            (ROOT/filename).write_bytes(as_csv(rows).encode())
