# SPDX-License-Identifier: AGPL-3.0-or-later
"""Price full-route search coverage, with disjoint forward and backward clocks."""
from collections import Counter, defaultdict
import csv
from hashlib import sha256
import json
from pathlib import Path
from zipfile import ZipFile

from activation_stages import split_clock
from clock_modes import original_activations, window_modes
from placement_cost import entry_choices
from window_budget import oracle, reconcile

ROOT = Path(__file__).resolve().parent
TARGET_S = 41.997
PREFIX_CAP = 480


def partition(identities, calls, clocks):
    groups = defaultdict(Counter)
    for (name, identity), (family, choices), events, clock in zip(
            identities, entry_choices(identities), calls, clocks, strict=True):
        _, phase, data = clock.split('\t')
        *key, full, coarse, suffix, nested = map(int, data.split())
        if name != phase or tuple(key) != identity:
            raise ValueError('window no longer matches reference')
        times = split_clock(events, coarse, nested)
        if not 0 <= suffix - nested <= full - coarse:
            raise ValueError('forward interval exceeds window')
        count = identity[-1]
        entry = choices['net fallback']
        eligible = full - coarse if entry else suffix - nested
        late = not entry and count > 8192
        pops = count if entry else max(0, count - 8192)
        if not entry and not late and eligible:
            raise ValueError('clock without placement')
        def chunks(n):
            return max(1, (n + PREFIX_CAP - 1) // PREFIX_CAP)
        g = groups[family]
        g.update(times)
        g.update(windows=1, window_ns=full, forward_ns=full-coarse,
                 selected_ns=eligible, selected_pops=pops, entries=int(entry), late=int(late),
                 all_pops=count, selected_commands=chunks(pops) if entry or late else 0,
                 all_commands=chunks(count))
    return groups


def budget(wall, forward, block, commands, target):
    floor = wall - forward - block / 2
    available = target - floor
    return dict(base_s=wall, eligible_forward_s=forward, block_s=block, commands=commands,
                floor_s=floor, at_3x_s=floor + forward / 3,
                required_forward_x=forward / available if available > 0 else None,
                # At an infinitely fast search, a cap still requires at least this many commands.
                max_us_per_command_at_infinite_forward=1e6 * available / commands if commands else None)


def placements(identities, every):
    histograms = defaultdict(Counter)
    for (_, identity), (family, choices) in zip(identities, entry_choices(identities), strict=True):
        count = identity[-1]
        if every or choices['net fallback']:
            histograms[family][count] += 1
        elif count > 8192:
            histograms[family][count - 8192] += 1
    return histograms


def host_limit(histogram, model, target, first_us, refill_us):
    """Charge one gather per placement, then one per additional chunk within that window."""
    starts = sum(histogram.values())
    first_s = starts * first_us / 1e6
    free = target - model['floor_s'] - first_s
    def refills(cap):
        return sum(max(0, (pops - 1) // cap) * windows for pops, windows in histogram.items())
    def fits(cap):
        return refills(cap) * refill_us / 1e6 <= free
    upper = max(1, max(histogram, default=0))
    minimum = None
    if fits(upper):
        lower = 1
        while lower < upper:
            middle = (lower + upper) // 2
            if fits(middle):
                upper = middle
            else:
                lower = middle + 1
        minimum = lower
    remaining = free - refills(PREFIX_CAP) * refill_us / 1e6
    return dict(prefix_cap=PREFIX_CAP, starts=starts, first_gathers_s=first_s, refills_at_cap=refills(PREFIX_CAP),
                floor_at_cap_s=target - remaining,
                minimum_cap_at_infinite_forward=minimum,
                required_forward_x_one_command_per_window=model['eligible_forward_s'] / free if free > 0 else None)


def observed_host_costs():
    with ZipFile(ROOT/'studypc-fused-bound.zip') as archive:
        csv_bytes = archive.read('prefixes.csv')
    if csv_bytes != (ROOT/'studypc-fused-bound-runs.csv').read_bytes():
        raise ValueError('native fused timing rows changed')
    costs = defaultdict(list)
    for row in csv.DictReader(csv_bytes.decode().splitlines()):
        costs[int(row['part'])].append(float(row['gather_us']) + float(row['encode_us']))
    if set(costs) != {0, 1} or any(len(v) != 12 or min(v) <= 0 for v in costs.values()):
        raise ValueError('incomplete first and refill clocks')
    return min(costs[0]), min(costs[1])


def study():
    identities = oracle()
    calls = original_activations(window_modes())
    histograms = {label: placements(identities, every) for label, every in [('causal', False), ('every entry', True)]}
    first_us, refill_us = observed_host_costs()
    policy_trials = {(t['round'], t['engine']): t for t in json.loads((ROOT/'studypc-placement-cost.json').read_bytes())}
    trials = []
    with ZipFile(ROOT/'studypc-window-clocks.zip') as archive:
        truth = {(t['round'], t['mode']): t for t in json.loads(archive.read('budgets.json'))}
        for row in map(json.loads, archive.read('timings/runs.jsonl').splitlines()):
            mode, trial = row['mode'], row['round']
            prior = policy_trials.pop((trial, mode))
            saved = truth.pop((trial, mode))
            stem = f'timings/video-{trial}-{mode}'
            stderr = archive.read(stem + '.stderr')
            if sha256(stderr).hexdigest() != row['stderr_sha256'] or prior['whole_s'] != row['wall_s']:
                raise ValueError('clock journal differs')
            report = json.loads(archive.read(stem + '.json'))
            if report['workers'] != 1 or report['large_pages']['status'] != 'ok':
                raise ValueError('unexpected worker or allocation settings')
            clocks = [s for s in stderr.decode().splitlines() if s.startswith('hr_window_clock\t')]
            measured = reconcile(clocks, identities, report['phases'])
            groups = partition(identities, calls, clocks)
            phase_times = defaultdict(float)
            for p in report['phases']:
                family = 'negotiation' if p['phase'].startswith('negotiate ') else p['phase']
                phase_times[family] += p['seconds']
            for family, counts in groups.items():
                if counts['window_ns'] > (phase_times[family] + 0.001)*1e9:
                    raise ValueError('windows exceed containing phase')
                if any(saved['activation_ns'][family][k] != counts[k] for k in ('block_only', 'fine_only', 'mixed')):
                    raise ValueError('activation attribution differs')
                if family in ('negotiation', 'second chance'):
                    orig = prior['policies'][family]['net fallback']['all']
                    if counts['selected_ns'] != orig['eligible_ns'] or counts['entries'] != orig['entry'] or counts['late'] != orig['late']:
                        raise ValueError('placement does not reproduce original phase')
            totals = sum(groups.values(), Counter())
            if totals['window_ns'] != sum(totals[k] for k in ('forward_ns', 'block_only', 'fine_only', 'mixed')):
                raise ValueError('clock partition does not close')
            policies = {}
            for label, field, command in [('causal', 'selected_ns', 'selected_commands'), ('every entry', 'forward_ns', 'all_commands')]:
                whole = budget(row['wall_s'], totals[field]/1e9, totals['block_only']/1e9, totals[command], TARGET_S)
                phases = {name: budget(phase_times[name], counts[field]/1e9, counts['block_only']/1e9,
                                       counts[command], phase_times[name]/2) for name, counts in groups.items()}
                hist = histograms[label]
                host = {'whole': host_limit(sum(hist.values(), Counter()), whole, TARGET_S, first_us, refill_us)}
                for name in ('negotiation', 'second chance'):
                    host[name] = host_limit(hist[name], phases[name], phase_times[name]/2, first_us, refill_us)
                required_caps = [h['minimum_cap_at_infinite_forward'] for h in host.values()]
                if host['whole']['starts'] + host['whole']['refills_at_cap'] != whole['commands']:
                    raise ValueError('prefix capacity does not reconstruct whole-route command count')
                policies[label] = dict(whole=whole, phases=phases, host_cost=host,
                                       joint_minimum_cap=max(required_caps) if None not in required_caps else None)
            trials.append(dict(round=trial, mode=mode, wall_s=row['wall_s'],
                               negotiation_s=measured['negotiation']['phase_s'], second_chance_s=measured['second chance']['phase_s'],
                               combined_s=measured['combined']['phase_s'], outside_windows_s=row['wall_s']-totals['window_ns']/1e9,
                               phase_times=phase_times, counts=groups, totals=totals, policies=policies))
    if truth or policy_trials or len(trials) != 6:
        raise ValueError('incomplete StudyPC trials')
    return trials


if __name__ == '__main__':
    print(json.dumps(study(), indent=2))
