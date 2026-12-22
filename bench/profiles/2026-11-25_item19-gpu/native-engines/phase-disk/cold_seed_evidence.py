# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reconcile first-pop forward packets with the ordered scalar offers and seed queue."""
import json
from collections import defaultdict

from clock_modes import window_modes
from direct_refill_evidence import ledger, words
from patch_frontier_evidence import decode_rows
from placement_cost import entry_choices
from window_budget import oracle


def sample():
    modes = window_modes()
    decisions = list(entry_choices(oracle()))
    selected = []
    for phase in ('negotiation', 'second chance'):
        pool = [m for m, (family, choices) in zip(modes, decisions, strict=True)
                if family == phase and choices['net fallback']
                and (m['layers'], m['disk'], m['neck'], m['count_dom']) == (4, 1, 0, 0)]
        for i in range(12):
            rank = (2*i + 1)*len(pool)//24
            m = pool[rank]
            selected.append(dict(phase=phase, window=m['ordinal'], rank=rank, pool=len(pool), count=m['count']))
    return selected


def probe_rows(raw):
    data = words(raw)
    start = 0
    result = []
    while start < len(data):
        count = data[start]
        end = start + 1 + count
        if count > 11 or end > len(data):
            raise ValueError('invalid ordered probe list')
        result.append(data[start+1:end])
        start = end
    return result


def seed_directory(packet, small):
    if len(packet) < 30:
        raise ValueError('incomplete seed header')
    nx, ny = packet[3:5]
    bx, by = (nx+7)//8, (ny+7)//8
    keys = packet[26]
    nodes = packet[30:30+2*keys:2]
    if (min(nx, ny) <= 0 or not 1 <= keys <= 256 or len(packet) < 30 + 2*keys
            or any(n >= nx*ny*packet[5] for n in nodes)):
        raise ValueError('invalid seed queue')
    centers = []
    for n in nodes:
        y, x = divmod(n % (nx*ny), nx)
        tile = (y//8)*bx + x//8
        if tile not in centers:
            centers.append(tile)
        if len(centers) == 40:
            break
    tiles = list(centers)
    budget = min(81, bx*by)
    radius = 0
    while len(tiles) < budget and (not small or radius == 0):
        radius += 1
        for center in centers:
            for dy in range(-radius, radius+1):
                for dx in range(-radius, radius+1):
                    x, y = center % bx + dx, center // bx + dy
                    if abs(dx)+abs(dy) != radius or not 0 <= x < bx or not 0 <= y < by:
                        continue
                    tile = y*bx+x
                    if tile not in tiles and len(tiles) < budget:
                        tiles.append(tile)
    return centers, tuple(sorted(tiles))


def study(read):
    selected = sample()
    if selected != json.loads(read('sample.json')):
        raise ValueError('causal sample differs')
    result = []
    for arm in ('full', 'ring'):
        log = read(arm+'/checks/video.log').decode()
        seeds = ledger(log, 'hr_cold_seed')
        batches = ledger(log, 'hr_patch_batch')
        by_window = defaultdict(list)
        for w, part, at, key, offers, misses, probes in ledger(log, 'hr_patch_commit'):
            if part:
                raise ValueError('unexpected follow-on prefix')
            by_window[w].append((at, key, offers, misses, probes))
        entries = ledger(log, 'hr_neighbor_entry')
        for case, seed, batch, entry in zip(selected, seeds, batches, entries, strict=True):
            w = case['window']
            if w != seed[0] or [w, 0] != batch[:2]:
                raise ValueError('unexpected placement')
            stem = f'{w}-0'
            original = decode_rows(words(read('scalar/patch-'+stem+'.oracle')))
            probes = probe_rows(read('scalar/patch-'+stem+'.probes'))
            buf = words(read(arm+'/tiles-'+stem+'.bin'))
            centers, tiles = seed_directory(buf, arm == 'ring')
            keys = [(buf[i+1] << 32) | buf[i] for i in range(30, 30 + 2*buf[26], 2)]
            if (keys != sorted(keys) or (buf[27] and keys[-1] > (buf[29] << 32 | buf[28]))
                    or buf[30:32] != original[0][:2]):
                raise ValueError('starting heap differs from first scalar expansion')
            nt = buf[15]//8
            first = 30 + 2*buf[26] + 72 + 8*buf[5] + 3*buf[25] + (2*buf[20]+1)**2
            if (buf[first:first+nt] != tiles or seed[1:] != [buf[26], len(centers), nt, buf[27]]
                    or (buf[1], buf[2], buf[5]) != (w, 0, 4)):
                raise ValueError('cold seed directory differs')
            layer, point = divmod(buf[30], buf[3]*buf[4])
            y, x = divmod(point, buf[3])
            slot = tiles.index(centers[0])*64 + (y%8)*8 + x%8
            area = 64*nt
            node = first + nt + 6*area + 9*(layer*area + slot)
            if buf[node+2] != buf[7]:
                raise ValueError('first seed label is stale')
            terminal = bool(buf[node+3] & 0x100)
            output = words(read(arm+'/tiles-'+stem+'.device'))
            popped, stop = output[:2]
            rows = decode_rows(output[2:])
            observed = probe_rows(read(arm+'/probes-'+stem+'.bin'))
            if (len(original) != min(case['count'], 1024) or len(probes) != len(original)
                    or len(rows) != popped or rows != original[:popped] or observed != probes[:popped]
                    or batch[2:] != [popped, stop, 4*len(buf)] or entry != [w, 0, 1, popped]):
                raise ValueError(f'{arm} window {w}: scalar prefix differs')
            if not popped and words(read(arm+'/audit-'+stem+'.bin')) != buf:
                raise ValueError('uncommitted expansion changed state')
            expected = [(i, (row[1]<<32)|row[0], row[2], row[4], len(trace))
                        for i, (row, trace) in enumerate(zip(rows, observed, strict=True), 1)]
            if by_window.pop(w, []) != expected:
                raise ValueError('host commit differs from scalar')
            result.append(dict(phase=case['phase'], window=w, arm=arm, seed_keys=seed[1],
                               centers=len(centers), tiles=nt, halo=buf[12], truncated=buf[27], stop=stop,
                               stage=buf[22], first_terminal=int(terminal), pops=popped, offers=sum(r[2] for r in rows),
                               probes=sum(map(len, observed)), input_bytes=len(read(arm+'/wire-'+stem+'.bin')),
                               decoded_bytes=4*len(buf), window_pops=case['count']))
        if by_window:
            raise ValueError('unaccounted committed prefix')
    return result
