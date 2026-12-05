# SPDX-License-Identifier: AGPL-3.0-or-later
"""Join the archived video via-mask counts, backward geometry and original StudyPC clocks."""
from collections import Counter, defaultdict
from hashlib import sha256
import json
from math import isclose
from pathlib import Path
from zipfile import ZipFile

from activation_stages import split_clock
from corner_batch_bound import activation_trace, as_csv
from handoff_budget import source_windows
from via_lane_evidence import builds
from window_budget import reconcile

ROOT = Path(__file__).resolve().parent
REASONS = ('corridor', 'no_via_or_own', 'illegal', 'occupied')
PHASES = ('negotiation', 'endgame', 'second chance', 'cleanup')


def build_windows(aligned, reference):
    windows = []
    ordinal = 0
    for line in aligned.splitlines():
        if line.startswith('hr_via_lanes\t'):
            if ordinal >= len(reference) or (windows and windows[-1] == ordinal):
                raise ValueError('unmatched or repeated via build')
            windows.append(ordinal)
        elif line.startswith('hr_live_indexed '):
            if ordinal >= len(reference) or line != reference[ordinal][1]:
                raise ValueError(f'ordered window differs at {ordinal}')
            ordinal += 1
    if ordinal != len(reference):
        raise ValueError('incomplete aligned route')
    return windows


def attributed_builds(modes, calls, reference):
    with ZipFile(ROOT.parent / 'unit-masks/m4-via-square-demand.zip') as archive:
        demand = archive.read('video.log').decode()
    with ZipFile(ROOT / 'm5-backward-via-lanes.zip') as archive:
        audited = builds(archive.read('audit/checks/video-0-metal.log').decode(), demand, True)
        aligned = archive.read('aligned/checks/video-0-metal.log').decode()
        if builds(aligned, demand, False) != audited:
            raise ValueError('aligned mask differs from differential audit')
        if as_csv(audited) != archive.read('builds.csv').decode():
            raise ValueError('per-build counts differ from published results')
        grid = json.loads(archive.read('aligned/checks/video-0-metal.json'))
    with ZipFile(ROOT.parent / 'field-profile/m4-distance-comparison.zip') as archive:
        geometry = json.loads(archive.read('comparison.json'))['rows']

    # A via record precedes its window terminator, even when the build fails.
    windows = build_windows(aligned, reference)
    nonempty = [(i, ok, expanded) for i, events in enumerate(calls)
                for _, fine, ok, expanded in events if not fine and expanded]
    footprint = (0, 0, grid['grid_nx'] - 1, grid['grid_ny'] - 1)
    witnesses = [list(map(int, line.split()[1:])) for line in demand.splitlines()
                 if line.startswith('via_square_demand ')]
    rows = []
    for r, i, g, (j, ok, expanded), counts in zip(audited, windows, geometry, nonempty, witnesses, strict=True):
        phase, record = reference[i]
        net, x0, y0, x1, y1, pops = map(int, record.split()[1:-1])
        m = modes[i]
        bounds = (x0, y0, x1, y1)
        squares = ((x1 >> 2) - (x0 >> 2) + 1) * ((y1 >> 2) - (y0 >> 2) + 1)
        if (i != j or r['build'] != g['build'] + 1 or tuple(g['bounds']) != bounds
                or ok != g['ok'] or expanded != g['settled'] or phase != r['phase'] or phase != m['phase']
                or net != g['net'] or net != m['net'] or pops != m['count']
                or bool(g['corridor']) != bool(m['corr']) or 2 * squares != r['mask_bytes']):
            raise ValueError(f'build geometry or activation mismatch at window {i}')
        cells = (x1 - x0 + 1) * (y1 - y0 + 1)
        disabled = sum(r[key] for key in REASONS)
        if disabled > cells or (not m['hard'] and r['occupied']) or (not m['corr'] and r['corridor']):
            raise ValueError('inconsistent first rejections')
        # Visits in whole squares closed by the static via-owner field, for every
        # net (offset 4) or just the requesting net (offset 10).
        if len(counts) != 15 or min(counts) < 0:
            raise ValueError('invalid scalar witness record')
        blocked, other_owner = counts[4], counts[10]
        excluded = blocked + other_owner
        if not 0 <= excluded <= r['original_visits']:
            raise ValueError('owner-excluded visits exceed original demand')
        rows.append(dict(**r, window=i, net=net, x0=x0, y0=y0, x1=x1, y1=y1, cells=cells,
                         full_board=int(bounds == footprint), corridor_on=m['corr'], hard=m['hard'],
                         track_disk_cells=m['disk'], settled=expanded, exhausted=g['exhausted'],
                         rejected_cells=disabled, all_nets_excluded_visits=blocked,
                         requesting_net_excluded_visits=other_owner,
                         skipped_on_excluded_min=max(0, r['saved'] + excluded - r['original_visits']),
                         skipped_on_excluded_max=min(r['saved'], excluded)))
    if len(rows) != 1182:
        raise ValueError('incomplete video backward trace')
    return rows


def partition(trial_clocks, modes, calls, by_window):
    groups = defaultdict(Counter)
    for i, (line, mode, events) in enumerate(zip(trial_clocks, modes, calls, strict=True)):
        full, coarse, _, nested = map(int, line.split()[-4:])
        times = split_clock(events, coarse, nested)
        if times['mixed'] or full < coarse:
            raise ValueError('cannot separate block, fine and forward intervals')
        if line.split('\t')[1] != mode['phase']:
            raise ValueError(f'wrong phase at window {i}')
        g = groups[mode['family']]
        g.update(times)
        g['forward'] += full - coarse
        g['window'] += full
        if i in by_window and by_window[i]['saved'] > 0:
            g['positive_build_block'] += times['block_only']
    return groups


def clock_rows(rows, modes, calls, identities):
    by_window = {r['window']: r for r in rows}
    results = []
    with ZipFile(ROOT / 'studypc-window-clocks.zip') as archive:
        reference = {(r['round'], r['mode']): r for r in json.loads(archive.read('budgets.json'))}
        if set(reference) != {(r, engine) for r in (1, 2, 3) for engine in ('cpu', 'hip')}:
            raise ValueError('unexpected trial identities')
        for run in map(json.loads, archive.read('timings/runs.jsonl').splitlines()):
            trial, engine = run['round'], run['mode']
            prior = reference.pop((trial, engine))
            stem = f'timings/video-{trial}-{engine}'
            raw = archive.read(stem + '.stderr')
            if sha256(raw).hexdigest() != run['stderr_sha256']:
                raise ValueError('StudyPC clock digest differs')
            report = json.loads(archive.read(stem + '.json'))
            if report['workers'] != 1:
                raise ValueError('expected single-worker clocks')
            phases = report['phases']
            clocks = [s for s in raw.decode().splitlines() if s.startswith('hr_window_clock\t')]
            targets = reconcile(clocks, identities, phases)
            groups = partition(clocks, modes, calls, by_window)
            if set(groups) != set(PHASES):
                raise ValueError('unexpected routing phase')
            if (prior['wall_s'] != run['wall_s'] or
                    any(not isclose(targets[k]['phase_s'], prior[c], rel_tol=0, abs_tol=1e-9) for k, c in
                        [('negotiation', 'negotiation_s'), ('second chance', 'second_chance_s'),
                         ('combined', 'combined_s')])):
                raise ValueError('archived trial clocks disagree')
            for phase in PHASES:
                g = groups[phase]
                seconds = (targets['negotiation']['phase_s'] if phase == 'negotiation'
                           else sum(p['seconds'] for p in phases if p['phase'] == phase))
                if (any(g[k] != v for k, v in prior['activation_ns'][phase].items())
                        or g['forward'] + g['block_only'] + g['fine_only'] != g['window']
                        or not 0 <= g['positive_build_block'] <= g['block_only'] <= g['window'] <= seconds * 1e9):
                    raise ValueError('disjoint phase clocks disagree')
                ceiling = g['positive_build_block'] / 1e9
                results.append(dict(round=trial, engine=engine, phase=phase, phase_s=seconds,
                                    within_trial_negotiation_plus_second_chance_s=targets['combined']['phase_s'],
                                    whole_s=run['wall_s'], forward_ns=g['forward'], fine_backward_ns=g['fine_only'],
                                    block_backward_ns=g['block_only'], outside_windows_s=seconds - g['window']/1e9,
                                    positive_build_block_ns=g['positive_build_block'],
                                    ceiling_pct=100 * ceiling / seconds, phase_floor_s=seconds - ceiling,
                                    gap_to_half_s=seconds / 2 - ceiling))
    if reference or len(results) != 24:
        raise ValueError('incomplete six-trial clock set')
    return results


def strata(rows):
    groups = defaultdict(list)
    for row in rows:
        dead, cells = row['rejected_cells'], row['cells']
        density = '<1%' if 100 * dead < cells else ('1–<10%' if 10 * dead < cells else '>=10%')
        shape = 'corridor' if row['corridor_on'] else ('full board' if row['full_board'] else 'clipped')
        routing = 'hard' if row['hard'] else 'soft'
        for phase in ('all', row['phase']):
            for kind, value in [('total', 'all'), ('rejection density', density),
                                ('routing and bounds', f'{routing} {shape}'),
                                ('track disk cells', row['track_disk_cells'])]:
                groups[phase, kind, value].append(row)
    for (phase, kind, value), group in groups.items():
        saved = sorted(r['saved'] for r in group)
        n = len(saved)
        original = sum(r['original_visits'] for r in group)
        total = sum(saved)
        half_count = 0
        covered = 0
        while 2 * covered < total:
            half_count += 1
            covered += saved[-half_count]
        yield dict(phase=phase, category=kind, value=value, builds=n, zero_builds=saved.count(0),
                   original_visits=original, saved=total, saved_pct=100 * total / original if original else 0,
                   p50=saved[(50*n + 99)//100 - 1], p90=saved[(90*n + 99)//100 - 1],
                   p99=saved[(99*n + 99)//100 - 1], max_saved=saved[-1], builds_for_half=half_count,
                   top_decile_saved=sum(saved[-((n+9)//10):]))


def study():
    modes, calls = activation_trace()
    reference, _, _ = source_windows()
    identities = [(phase, tuple(map(int, record.split()[1:-1]))) for phase, record in reference]
    rows = attributed_builds(modes, calls, reference)
    return rows, clock_rows(rows, modes, calls, identities)


if __name__ == '__main__':
    counts, clocks = study()
    for name, rows in [('builds', counts), ('strata', list(strata(counts))), ('clocks', clocks)]:
        (ROOT / f'via_mask_attribution_{name}.csv').write_bytes(as_csv(rows).encode())
