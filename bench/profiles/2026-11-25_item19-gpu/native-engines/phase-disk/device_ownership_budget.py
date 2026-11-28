# SPDX-License-Identifier: AGPL-3.0-or-later
"""Items 10 and 23. Rebuild the video start/refill envelopes from StudyPC clocks."""
from collections import Counter
import csv
from math import inf
from pathlib import Path

from whole_window_budget import PREFIX_CAP, TARGET_S, observed_host_costs, oracle, placements, study

ROOT = Path(__file__).resolve().parent
CAPACITIES = (480, 1024, 4096, 16384, None)
SCOPES = ('negotiation', 'second chance', 'whole')


def command_counts(histogram, capacity):
    """A selected empty window has a start. Spare capacity ends with the window."""
    starts = sum(histogram.values())
    refills = 0 if capacity is None else sum(
        frequency * max(0, (pops - 1) // capacity) for pops, frequency in histogram.items())
    return starts, refills


def required_rate(forward_s, allowance_s):
    if allowance_s < 0:
        return None
    if forward_s == 0:
        return 0
    return forward_s / allowance_s if allowance_s > 0 else inf


def constraint(model, target, histogram, capacity, start_us, refill_us):
    starts, refills = command_counts(histogram, capacity)
    if capacity == PREFIX_CAP and starts + refills != model['commands']:
        raise ValueError('480-pop commands differ from corrected whole-window budget')
    pops = sum(n * frequency for n, frequency in histogram.items())
    forward_s = model['eligible_forward_s']
    zero_s = target - model['floor_s']
    three_s = zero_s - forward_s / 3
    charged_s = zero_s - (starts * start_us + refills * refill_us) / 1e6
    row = dict(target_s=target, measured_s=model['base_s'], eligible_pops=pops,
               eligible_forward_s=forward_s, block_s=model['block_s'], floor_s=model['floor_s'],
               starts=starts, refills=refills, slack_3x_s=three_s, slack_zero_forward_s=zero_s,
               required_free_x=required_rate(forward_s, zero_s),
               required_free_Mpop_s=required_rate(pops / 1e6, zero_s),
               slack_zero_after_observed_host_s=charged_s,
               required_observed_host_x=required_rate(forward_s, charged_s),
               required_observed_host_Mpop_s=required_rate(pops / 1e6, charged_s))
    for speed, slack in [('3x', three_s), ('zero_forward', zero_s)]:
        # Intercepts at zero cost on the other axis. Blank means an empty envelope.
        for name, count in [('start', starts), ('refill', refills)]:
            limit = None
            if slack >= 0:
                limit = slack * 1e6 / count if count else inf
            row[f'{name}_only_{speed}_us'] = limit
    return row


def joint(rows):
    """Check which inequalities describe the intersection for this trial."""
    observed = 'required_observed_host_x'
    impossible = [name for name, row in rows.items() if row[observed] is None]
    binding = max(rows, key=lambda name: rows[name]['required_free_x'])
    threshold = rows[binding]['required_free_x']
    whole = rows['whole']
    # Axis intercepts are affine in 1/speed, so testing both endpoints proves
    # dominance on every intermediate slice of the feasible speed interval.
    for speed in (threshold, inf):
        for axis in ('starts', 'refills'):
            if not whole[axis]:
                if any(row[axis] for row in rows.values()):
                    raise ValueError('inconsistent unused axis')
                continue
            for row in rows.values():
                slack = row['slack_zero_forward_s'] - row['eligible_forward_s'] / speed
                slack_whole = whole['slack_zero_forward_s'] - whole['eligible_forward_s'] / speed
                if slack * whole[axis] + 1e-7 < slack_whole * row[axis]:
                    raise ValueError('a phase cuts the whole-route frontier')
    if impossible:
        host_rate, host_binding = None, ', '.join(impossible)
    else:
        host_binding = max(rows, key=lambda name: rows[name][observed])
        host_rate = rows[host_binding][observed]
    return dict(binding_free=binding, required_free_x=threshold,
                failed_3x=', '.join(k for k, row in rows.items() if row['slack_3x_s'] < 0),
                binding_feasible_frontier='whole',
                zero_forward_start_only_us=whole['start_only_zero_forward_us'],
                zero_forward_refill_only_us=whole['refill_only_zero_forward_us'],
                required_observed_host_x=host_rate, observed_host_binding_or_failed=host_binding)


def records():
    windows = oracle()
    histograms = {}
    for policy in ('causal', 'every entry'):
        hist = placements(windows, policy == 'every entry')
        hist['whole'] = sum(hist.values(), Counter())
        histograms[policy] = hist
    start_us, refill_us = observed_host_costs()
    scope_rows, joint_rows = [], []
    for trial in study():
        for policy, models in trial['policies'].items():
            for cap in CAPACITIES:
                key = dict(engine=trial['mode'], trial=trial['round'], placement=policy,
                           capacity='unbounded' if cap is None else cap)
                rows = {}
                for scope in SCOPES:
                    model = models['whole'] if scope == 'whole' else models['phases'][scope]
                    target = TARGET_S if scope == 'whole' else model['base_s'] / 2
                    row = constraint(model, target, histograms[policy][scope], cap, start_us, refill_us)
                    scope_rows.append(dict(**key, scope=scope, **row))
                    rows[scope] = row
                joint_rows.append(dict(**key, negotiation_s=trial['negotiation_s'],
                                       second_chance_s=trial['second_chance_s'],
                                       phase_sum_s=trial['combined_s'], whole_s=trial['wall_s'],
                                       **joint(rows)))
    return scope_rows, joint_rows


def write_tables(folder):
    for name, rows in zip(('constraints', 'joint'), records(), strict=True):
        with (folder / f'device_ownership_budget_{name}.csv').open('w', newline='') as output:
            writer = csv.DictWriter(output, fieldnames=rows[0], lineterminator='\n')
            writer.writeheader()
            writer.writerows(rows)


if __name__ == '__main__':
    write_tables(ROOT)
