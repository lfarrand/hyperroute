# SPDX-License-Identifier: AGPL-3.0-or-later
"""Score causal decisions at accepted pop 8193 using the six original video clocks."""
import argparse
from collections import defaultdict
import csv
from dataclasses import dataclass
from hashlib import sha256
from itertools import combinations
import json
from math import inf
from pathlib import Path
from struct import pack, unpack_from
from zipfile import ZipFile

from clock_modes import window_modes
from entry_evidence import verify_graph
from frontier_mode_budget import mode_name
from handoff_budget import reconcile as checkpoints, source_windows
from seed_clock_coverage import trial_clocks
from seed_deep_ownership import PHASES, SPLIT, records
from whole_window_budget import PREFIX_CAP, observed_host_costs
from window_budget import oracle, specialised_modes

ROOT = Path(__file__).resolve().parent
SCOPES = (*PHASES, 'whole')
SPECIAL = ('soft corridor', 'penalised forbid')


@dataclass(frozen=True)
class Crossing:
    ordinal: int
    phase: str
    net: int
    mode: str
    adaptive: int
    cells: int
    prior: int
    pending: int | None
    seen: int | None
    flags_only: int | None


def crossings(identities, modes, special, states):
    exact, last = {}, {}
    for i, ((phase, identity), m, selected) in enumerate(zip(identities, modes, special, strict=True)):
        net, *_, count = identity
        if (m['phase'], m['net'], m['ordinal'], m['count']) != (phase, net, i, count):
            raise ValueError('mode and clock identities differ')
        family = m['family']
        key, net_key = (family, *identity[:-1]), (family, net)
        previous = exact.get(key, last.get(net_key, 0))
        if count > SPLIT:  # The event occurs only when an actual next accepted key exists.
            state = states.get(i, {})
            if bool(state) != (family in PHASES):
                raise ValueError('missing or unexpected crossing state')
            yield Crossing(i, family, net, mode_name(m, selected), m['adaptive'], m['cells'],
                           previous, state.get('pending'), state.get('seen'), state.get('flags_only'))
        exact[key] = last[net_key] = count  # Only after scoring the completed window.


def translated_digest(keys, bounds, nx, ny):
    x0, y0, x1, y1 = bounds
    w, h = x1-x0+1, y1-y0+1
    digest = sha256()
    for key in keys:
        layer, site = divmod(key & 0xffffffff, w*h)
        if layer >= 4 or not 0 <= key < 2**64:
            return None
        y, x = divmod(site, w)
        node = (layer*ny + y+y0)*nx + x+x0
        digest.update(pack('<Q', (key & 0xffffffff00000000) | node))
    return digest.hexdigest()


def verify_input(raw, pin, suite, bounds, wanted_net, wanted_count):
    weighted = suite == 'congested'
    magic, w, h, layers, _, net = unpack_from('<6I', raw)
    x0, y0, x1, y1 = bounds
    if (sha256(raw).hexdigest() != pin or
            (magic, w, h, layers, net) != (0x46574431+int(weighted), x1-x0+1, y1-y0+1, 4, wanted_net)):
        raise ValueError('frozen graph hash or identity differs')
    offset = 4*(9 + 72 + 8*layers)
    seeds, = unpack_from('<I', raw, offset)
    offset += 4*(1 + seeds*(1+weighted) + w*h*layers*(4 if weighted else 2))
    count, _, edge, path_nodes = unpack_from('<4I', raw, offset)
    if count != wanted_count or edge not in (0,1) or len(raw) != offset+16+4*path_nodes:
        raise ValueError('frozen graph trailer differs')


def captures(reference, nx, ny, weighted_directory=None):
    """Join each full frozen forward search by its board-coordinate ordered-key digest."""
    lookup = defaultdict(list)
    for i, (phase, line) in enumerate(reference):
        _, net, x0, y0, x1, y1, count, digest = line.split()
        lookup[phase, int(net), int(count)].append((i, tuple(map(int,(x0,y0,x1,y1))), digest))
    provenance = (ROOT/'../../forward-batches/weighted-batches.tsv').read_text().splitlines()
    weighted = {int(seq): (phase, int(net)) for seq, phase, _, net, _ in
                (line.split('\t') for line in provenance)}
    rows = []
    small = ROOT/'../../forward-batches'
    with (ZipFile(ROOT/'../indexed-search/verified-window-results.zip') as z,
          ZipFile(small/'video.zip') as first, ZipFile(small/'weighted-examples.zip') as examples):
        for suite in ('first_pass', 'congested'):
            settings = json.loads(z.read(suite+'/settings.json'))
            checks = json.loads(z.read(suite+'/window-checks.json'))['windows']
            trace = z.read(suite+'/audit.txt').replace(b'\r\n', b'\n')
            if sha256(trace).hexdigest() != settings['trace']:
                raise ValueError('complete trace hash differs')
            lines = iter(trace.splitlines())
            if [r['file'] for r in checks] != sorted(settings['windows']):
                raise ValueError('graph manifest differs')
            for r in checks:
                name = r['file']
                if r['capture'] != settings['windows'][name] or next(lines) != b'window':
                    raise ValueError('graph or audit order differs')
                keys = []
                for _ in range(r['accepted']):
                    tag, value = next(lines).split()
                    if tag != b'pop':
                        raise ValueError('incomplete full search')
                    keys.append(int(value))
                if next(lines) != b'end':
                    raise ValueError('incomplete search exit')
                phase, net = (weighted[int(name[2:-4])] if suite=='congested' else
                              ('negotiate 1', int(name[:-4].split('-')[-1])))
                hits = [(i,bounds,digest) for i, bounds, digest in lookup[phase,net,len(keys)]
                        if translated_digest(keys,bounds,nx,ny) == digest]
                if len(hits) != 1:
                    raise ValueError(f'{suite}/{name} has {len(hits)} board matches')
                i, bounds, digest = hits[0]
                raw = None
                if suite == 'first_pass':
                    raw = first.read(name)
                elif weighted_directory is not None:
                    raw = (weighted_directory/name).read_bytes()
                elif name in examples.namelist():
                    raw = examples.read(name)
                if raw is not None:
                    verify_input(raw, r['capture'], suite, bounds, net, len(keys))
                rows.append(dict(suite=suite, file=name, ordinal=i, phase=phase, net=net,
                                 pops=len(keys), board_digest=digest, capture_sha256=r['capture']))
            if next(lines, None) is not None:
                raise ValueError('extra accepted-key stream')
    with ZipFile(ROOT/'studypc-long-entry-replay.zip') as pc, ZipFile(ROOT/'m4-long-entry-replay.zip') as mac:
        for r in json.loads(pc.read('expected.json')):
            i = r['ordinal']
            name = f'w-{i}.bin'
            raw = pc.read(name)
            trace = pc.read(f'runs/w-{i}.trace').decode().replace('\r\n','\n')
            if (raw != mac.read(name) or sha256(raw).hexdigest() != r['sha256'] or
                    sha256(trace.encode()).hexdigest() != r['trace_sha256']):
                raise ValueError('full frozen graph or trace differs')
            verified = verify_graph(i, raw, trace.splitlines())
            if any(r[k] != v for k,v in verified.items()):
                raise ValueError('graph, trailer or board stream differs')
            rows.append(dict(suite='long entry', file=name, ordinal=i, phase=r['phase'], net=r['net'],
                             pops=r['pops'], board_digest=r['digest'], capture_sha256=r['sha256']))
    if len({r['ordinal'] for r in rows}) != len(rows):
        raise ValueError('duplicate full-search identity')
    return rows


def threshold(row, feature, value):
    actual = getattr(row, feature)
    # Endgame and cleanup did not record queue or node counts. Admit every such crossing.
    return actual is None or actual >= value


def by_scope(rows):
    return {s: [r.ordinal for r in rows if s == 'whole' or r.phase == s] for s in SCOPES}


def fit(rows, ns, feature):
    """Largest dyadic cutoff retaining >=80% per scope on even nets in CPU round 1."""
    training = [r for r in rows if r.net % 2 == 0]
    def sums(group):
        return [sum(ns[i] for i in ids) for ids in by_scope(group).values()]
    target = sums(training)
    best = 0
    peak = max(getattr(r, feature) or 0 for r in training)
    for power in range(peak.bit_length()):
        cut = 1 << power
        keep = sums([r for r in training if threshold(r, feature, cut)])
        if any(5*a < 4*b for a,b in zip(keep,target,strict=True)):
            break
        best = cut
    return best


def score(scope, ids, ns, budget):
    total = sum(ns[i] for i in ids)/1e9
    gap = budget['still_to_save_s']
    free = total-gap
    need = total/free if free > 0 else inf
    actual = free-budget['pre_split_s']
    return dict(scope=scope, starts=len(ids), selected_suffix_s=total,
                required_saving_s=gap, headroom_instant_s=free,
                floor_at_3x_s=budget['instant_prefix_floor_s'] - (2/3)*total,
                required_suffix_x=need, scalar_prefix_headroom_s=actual,
                scalar_prefix_required_x=total/actual if actual>0 else inf)


def minimum_sets(modes, available, required):
    """Enumerate by cardinality. Include all ties at the first feasible cardinality."""
    for size in range(1, len(modes)+1):
        winners = [group for group in combinations(modes, size)
                   if all(sum(available[(m, *k)] for m in group) >= need for k, need in required.items())]
        if winners:
            return winners
    return []


def run(weighted_directory=None):
    identities = oracle()
    reference, nx, ny = source_windows()
    with ZipFile(ROOT/'m4-frontier-handoff.zip') as z:
        states = checkpoints(z.read('checks/video-0-metal.log').decode().splitlines(),reference,nx,ny,4)
    rows = list(crossings(identities,window_modes(),specialised_modes(),{s['ordinal']:s for s in states}))
    full_graphs = captures(reference,nx,ny,weighted_directory)
    frozen = {r['ordinal'] for r in full_graphs}
    budgets = {(r['trial'],r['engine'],r['scope']):r for r in records()}
    trials = {trial:[suffix-nested for _,_,suffix,nested in clocks]
              for trial,clocks in trial_clocks(identities)}
    deep = {r.ordinal:r for r in rows}
    for graph in full_graphs:
        i = graph['ordinal']
        graph['suffix_mode'] = deep[i].mode if i in deep else ''
        for (trial,engine), ns in trials.items():
            graph[f'{engine}_{trial}_suffix_ns'] = ns[i]
    examples = []
    need_modes = set(SPECIAL+('soft open','hard open'))
    for row in rows:
        if row.mode not in need_modes or row.cells <= 524288:
            continue
        need_modes.remove(row.mode)
        phase, identity = identities[row.ordinal]
        example = dict(mode=row.mode,ordinal=row.ordinal,phase=phase,net=row.net,
                       cells=row.cells,pending=row.pending,pops_at_exit=identity[-1])
        for (trial,engine), ns in trials.items():
            example[f'{engine}_{trial}_suffix_ns'] = ns[row.ordinal]
        examples.append(example)
    for ns in trials.values():
        if {i for i,t in enumerate(ns) if t>0} != {r.ordinal for r in rows}:
            raise ValueError('clocked suffix and actual crossing differ')

    modes = sorted({r.mode for r in rows})
    policies = {'every crossing':rows, 'complete frozen inputs':[r for r in rows if r.ordinal in frozen],
                'fixed heuristic':[r for r in rows if r.adaptive==0]}
    for m in modes:
        policies[m] = [r for r in rows if r.mode == m]
    for third in ((), ('soft open',), ('hard open',)):
        name = 'two specialised' + ((' + '+third[0]) if third else '')
        policies[name] = [r for r in rows if r.mode in SPECIAL+third]
    policies['fixed single cell, <=524288 cells'] = [r for r in rows if r.adaptive==0
                    and r.mode in ('soft corridor','soft open') and r.cells<=524288]
    policies['two specialised + both open'] = [r for r in rows if r.mode in SPECIAL+('soft open','hard open')]
    policies['every mode, <=524288 cells'] = [r for r in rows if r.cells<=524288]
    policies['cells >= 524288'] = [r for r in rows if r.cells >= 524288]

    holdouts = []
    for feature in ('cells','prior','pending','seen','flags_only'):
        cut = fit(rows,trials[1,'cpu'],feature)
        name = f'{feature} >= {cut}'
        policies[name] = [r for r in rows if threshold(r,feature,cut)]
        for parity,split in enumerate(('even','odd')):
            all_ids = by_scope([r for r in rows if r.net%2==parity])
            selected = by_scope([r for r in policies[name] if r.net%2==parity])
            for (trial,engine), ns in trials.items():
                for s, ids in selected.items():
                    holdouts.append(dict(feature=feature,cut=cut,net_group=split,trial=trial,engine=engine,
                        scope=s,windows=len(all_ids[s]),starts=len(ids),suffix_ns=sum(ns[i] for i in all_ids[s]),
                        selected_ns=sum(ns[i] for i in ids)))
    first_us, refill_us = observed_host_costs()
    refills = [max(0, (ident[-1]-SPLIT-1)//PREFIX_CAP) for _,ident in identities]
    scores = []
    for name, group in policies.items():
        scopes = by_scope(group)
        for (trial,engine), ns in trials.items():
            for scope, ids in scopes.items():
                result = score(scope,ids,ns,budgets[trial,engine,scope])
                start_margin = result['scalar_prefix_headroom_s'] - len(ids)*first_us/1e6
                extra = sum(refills[i] for i in ids)
                scores.append(dict(policy=name,trial=trial,engine=engine, **result,
                                   refills_at_480=extra, scalar_prefix_charged_start_margin_s=start_margin,
                                   scalar_prefix_charged_480_margin_s=start_margin-extra*refill_us/1e6))
    # The seven observed classes are disjoint; enumerate combinations using their measured sums.
    available = {(r['policy'],r['trial'],r['engine'],r['scope']): r['selected_suffix_s']
                 for r in scores if r['policy'] in modes}
    minimal = {}
    for scenario, scale in [('instant prefixes', 0), ('scalar prefixes', 1)]:
        needs = {k:b['still_to_save_s'] + scale*b['pre_split_s'] for k,b in budgets.items()}
        for split, keys in [('rounds 1-2', [k for k in needs if k[0] < 3]),
                            ('round 3', [k for k in needs if k[0] == 3]), ('all', needs)]:
            minimal[scenario,split] = minimum_sets(modes, available, {k:needs[k] for k in keys})
    return scores, holdouts, full_graphs, minimal, examples


def write(suffix, rows):
    with (ROOT/f'seed_deep_selection{suffix}.csv').open('w',newline='') as f:
        writer = csv.DictWriter(f,fieldnames=rows[0],lineterminator='\n')
        writer.writeheader()
        writer.writerows(rows)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--weighted-inputs', type=Path, help='also verify all 160 original weighted binaries')
    scores, splits, graphs, minimal, examples = run(parser.parse_args().weighted_inputs)
    write('',scores)
    write('_holdout',splits)
    write('_captures',graphs)
    write('_examples',examples)
    for scenario, groups in minimal.items():
        print(scenario, groups)
