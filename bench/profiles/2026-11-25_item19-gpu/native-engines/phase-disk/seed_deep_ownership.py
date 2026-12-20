# SPDX-License-Identifier: AGPL-3.0-or-later
"""Lower bound on video windows that must accelerate work after accepted pop 8,192."""
from bisect import bisect_left
from collections import Counter
import csv
from itertools import accumulate
from math import isclose
import sys

from placement_cost import entry_choices
from seed_clock_coverage import trial_clocks
from whole_window_budget import TARGET_S, study
from window_budget import oracle

PHASES = ('negotiation', 'second chance')
SPLIT = 8192


def shortest_prefix(ordered, required):
    """Fewest sorted positive times whose sum reaches the required saving."""
    if required <= 0:
        return 0
    count = bisect_left(list(accumulate(ns for ns, _ in ordered)), required) + 1
    if count > len(ordered):
        raise ValueError('even every eligible suffix cannot meet the target')
    return count


def joint_selection(suffixes, required):
    """Minimize selected windows under disjoint phase requirements and one total."""
    chosen = []
    rest = []
    for phase, windows in suffixes.items():
        ordered = sorted(windows, key=lambda w: (-w[0], w[1]))
        count = shortest_prefix(ordered, required.get(phase, 0))
        chosen.extend(ordered[:count])
        rest.extend(ordered[count:])
    rest.sort(key=lambda w: (-w[0], w[1]))
    extra = shortest_prefix(rest, required['whole'] - sum(ns for ns, _ in chosen))
    return chosen + rest[:extra]


def records():
    identities = oracle()
    phases = [phase for phase, _ in entry_choices(identities)]
    references = {(row['round'], row['mode']): row for row in study()}
    for key, clocks in trial_clocks(identities):
        trial = references.pop(key)
        models = trial['policies']['every entry']
        early = Counter()
        suffixes = {phase: [] for phase in models['phases']}
        for ordinal, ((_, identity), phase, clock) in enumerate(zip(identities, phases, clocks, strict=True)):
            full, coarse, suffix, nested = clock
            post = suffix - nested
            pre = full - coarse - post
            if not (0 <= nested <= coarse <= full and pre >= 0 and post >= 0):
                raise ValueError('clock partition is inconsistent')
            if identity[-1] <= SPLIT and suffix:
                raise ValueError('suffix on a short window')
            early[phase] += pre
            if post:
                suffixes[phase].append((post, ordinal))
        all_suffixes = [w for windows in suffixes.values() for w in windows]
        base = dict(trial=key[0], engine=key[1], windows=len(clocks),
                    windows_with_suffix=len(all_suffixes))
        thresholds = {}
        scope_rows = []
        for scope in (*PHASES, 'whole'):
            whole = scope == 'whole'
            model = models['whole'] if whole else models['phases'][scope]
            pre = sum(early.values()) if whole else early[scope]
            candidates = all_suffixes if whole else suffixes[scope]
            post = sum(ns for ns, _ in candidates)
            if not isclose((pre+post)/1e9, model['eligible_forward_s'], rel_tol=0, abs_tol=1e-9):
                raise ValueError('all-entry forward time differs from original ownership model')
            target = TARGET_S if whole else model['base_s']/2
            floor = model['base_s'] - model['block_s']/2 - pre/1e9
            thresholds[scope] = (floor-target)*1e9
            count = shortest_prefix(sorted(candidates, reverse=True), thresholds[scope])
            scope_rows.append(dict(**base, scope=scope, measured_s=model['base_s'], target_s=target,
                pre_split_s=pre/1e9, suffix_s=post/1e9, block_s=model['block_s'],
                instant_prefix_floor_s=floor, still_to_save_s=max(0,floor-target),
                eligible_suffix_windows=len(candidates), min_windows_for_scope=count))
        selected = joint_selection(suffixes, thresholds)
        counts = Counter(phases[ordinal] for _, ordinal in selected)
        for row in scope_rows:
            scope = row['scope']
            retained = [ns for ns, ordinal in selected if scope=='whole' or phases[ordinal]==scope]
            if row['instant_prefix_floor_s']-sum(retained)/1e9 > row['target_s']+1e-10:
                raise ValueError('selected suffixes miss a target')
            yield dict(**row, min_windows_for_all_targets=len(selected),
                       joint_negotiation=counts[PHASES[0]], joint_second_chance=counts[PHASES[1]],
                       joint_endgame=counts['endgame'], joint_cleanup=counts['cleanup'])
    if references:
        raise ValueError('missing reference trial')


if __name__ == '__main__':
    rows = list(records())
    writer = csv.DictWriter(sys.stdout, fieldnames=rows[0], lineterminator='\n')
    writer.writeheader()
    writer.writerows(rows)
