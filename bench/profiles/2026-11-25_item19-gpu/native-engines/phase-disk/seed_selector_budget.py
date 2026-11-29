# SPDX-License-Identifier: AGPL-3.0-or-later
"""Score chronological first-seed decisions against the six StudyPC ownership budgets."""
import csv
from collections import Counter
from math import isclose

from device_ownership_budget import CAPACITIES, SCOPES, command_counts
from seed_clock_coverage import (ARMS, CAP, PHASES, ROOT, capture, eligible_pool, fit,
                                 oracle, prefix_upper, trial_clocks, window_modes, write_csv)
from whole_window_budget import observed_host_costs


def candidates(pool, entries, arm):
    """Training ends separately in each phase. A missing seed-count feature is unknown."""
    for phase in PHASES:
        sampled = {r['window']: r for r in entries if r['arm'] == arm and r['phase'] == phase}
        training = [r for r in sampled.values() if r['split'] == 'train']
        rule = fit(training)
        last_rank = max(r['rank'] for r in training)
        for row in pool[phase][last_rank + 1:]:
            observation = sampled.get(row['window'])
            if observation is not None:
                decision = rule.select(observation)
                if observation['split'] != 'test' or int(decision) != observation['selected']:
                    raise ValueError('held-apart decision differs')
            elif rule.feature in ('none', 'all') or rule.feature in row:
                decision = rule.select(row)
            else:
                decision = None
            if decision is not False:
                yield row, observation, decision


def contribution(row, observation, decision, clock, ownership, capacity, start_us, refill_us):
    count = row['window_pops']
    if ownership == 'prefix':
        pops = min(CAP, count) if observation is None else observation['committed']
        ns = prefix_upper(count, pops, *clock)
        refills = 0
    else:
        pops = count
        ns = clock[0] - clock[1]
        _, refills = command_counts({count: 1}, capacity)
    origin = 'unobserved' if observation is None else 'holdout'
    result = Counter({f'{origin}_starts': 1, f'{origin}_pops': pops, f'{origin}_ns': ns,
                      f'{origin}_refills': refills})
    # Costs are the two observed gather + encode minima, applied as a sensitivity.
    # Credit each unknown window only if its own saving covers its own charges.
    charge = (start_us + refills * refill_us) / 1e6
    for name, fraction in [('3x', 2 / 3), ('instant', 1)]:
        net = fraction * ns / 1e9 - charge
        result[f'best_net_{name}_s'] = net if decision is True else max(0, net)
    return result


def budget(stats, model, all_pool_ns):
    covered_ns = stats['holdout_ns'] + stats['unobserved_ns']
    covered_s = covered_ns / 1e9
    eligible = float(model['eligible_forward_s'])
    measured = float(model['measured_s'])
    block = float(model['block_s'])
    target = float(model['target_s'])
    starts = stats['holdout_starts'] + stats['unobserved_starts']
    refills = stats['holdout_refills'] + stats['unobserved_refills']
    if (not covered_ns <= all_pool_ns <= round(eligible * 1e9)
            or starts > int(model['starts']) or refills > int(model['refills'])
            or not isclose(float(model['floor_s']), measured - eligible - block / 2, abs_tol=1e-9)):
        raise ValueError('prefix coverage or ownership budget differs')
    base = measured - block / 2
    result = dict(measured_s=measured, target_s=target, block_s=block, causal_eligible_s=eligible,
                  all_pool_ns=all_pool_ns, all_pool_free_instant_floor_s=base - all_pool_ns / 1e9,
                  ownership_starts=int(model['starts']), ownership_refills=int(model['refills']),
                  ownership_free_3x_floor_s=target - float(model['slack_3x_s']))
    for origin in ('holdout', 'unobserved'):
        for key in ('starts', 'refills', 'pops', 'ns'):
            result[f'{origin}_{key}'] = stats[f'{origin}_{key}']
    for name, fraction in [('3x', 2 / 3), ('instant', 1)]:
        result[f'holdout_free_{name}_floor_s'] = base - fraction * stats['holdout_ns'] / 1e9
        result[f'with_unknown_free_{name}_floor_s'] = base - fraction * covered_s
        result[f'with_unknown_charged_{name}_floor_s'] = base - stats[f'best_net_{name}_s']
    return result


def records():
    with (ROOT / 'device_ownership_budget_constraints.csv').open() as source:
        models = {}
        for row in csv.DictReader(source):
            if row['placement'] == 'causal':
                key = (int(row['trial']), row['engine'], row['capacity'], row['scope'])
                if key in models:
                    raise ValueError('duplicate ownership trial row')
                models[key] = row
    ids = oracle()
    pool = eligible_pool(ids, window_modes())
    entries = capture(pool)
    selected = {arm: list(candidates(pool, entries, arm)) for arm in ARMS}
    start_us, refill_us = observed_host_costs()
    seen = set()
    rows = []
    for (trial, engine), clocks in trial_clocks(ids):
        all_pool = {'prefix': Counter(), 'window': Counter()}
        for phase in PHASES:
            for row in pool[phase]:
                count = row['window_pops']
                clock = clocks[row['window']]
                all_pool['prefix'][phase] += prefix_upper(count, min(CAP, count), *clock)
                all_pool['window'][phase] += clock[0] - clock[1]
        for totals in all_pool.values():
            totals['whole'] = sum(totals.values())
        for arm in ARMS:
            for ownership, cap in [('prefix', CAP), *(('window', k) for k in CAPACITIES)]:
                capacity = str(cap) if cap is not None else 'unbounded'
                stats = {scope: Counter() for scope in PHASES}
                for row, obs, decision in selected[arm]:
                    stats[row['phase']].update(contribution(row, obs, decision, clocks[row['window']],
                                                           ownership, cap, start_us, refill_us))
                # Counter addition drops negative values, including a mandatory loss on a paid start.
                combined = Counter()
                for phase in PHASES:
                    combined.update(stats[phase])
                stats['whole'] = combined
                for scope in SCOPES:
                    key = (trial, engine, capacity, scope)
                    seen.add(key)
                    score = budget(stats[scope], models[key], all_pool[ownership][scope])
                    rows.append(dict(trial=trial, engine=engine, arm=arm, ownership=ownership,
                                     capacity=capacity, scope=scope, **score))
    if seen != models.keys():
        raise ValueError('unmatched ownership trial row')
    return rows


if __name__ == '__main__':
    write_csv(ROOT / 'seed_selector_budget.csv', records())
