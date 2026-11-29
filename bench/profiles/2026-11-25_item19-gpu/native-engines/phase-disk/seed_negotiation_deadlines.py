# SPDX-License-Identifier: AGPL-3.0-or-later
"""Bound ordered negotiation deadlines at fixed worker count and issue distance."""
import csv
import json
import sys
from dataclasses import dataclass
from math import isclose, isfinite
from pathlib import Path
from zipfile import ZipFile

from batch_clocks import analyze
from seed_clock_coverage import trial_clocks
from window_budget import oracle

ROOT = Path(__file__).resolve().parent
HORIZONS = (0, 1, 2, 4, 8, 14)
CREWS = (1, 2, 4, 7)
SPEEDS = (1, 3, 10)


@dataclass(frozen=True)
class Batch:
    master_ns: int
    suffix_ns: int
    longest_net_ns: int


def earliest_finish(batches, workers, ahead, speed):
    """Necessary lower bound in ns with perfect inputs and in-order batch retirement."""
    if workers < 1 or ahead < 0 or not isfinite(speed) or speed <= 0:
        raise ValueError('expected positive capacity and nonnegative issue distance')
    retire = [0.0]
    total_service = 0.0
    latest_capacity_start = 0.0
    for index, batch in enumerate(batches):
        if batch.master_ns < 0 or not 0 <= batch.longest_net_ns <= batch.suffix_ns:
            raise ValueError('inconsistent batch costs')
        release = retire[max(0, index - ahead)]
        # A suffix in batches a..index cannot issue before batch max(0, a-ahead).
        # Keep the maximum lower bound from all such intervals in linear time.
        latest_capacity_start = max(latest_capacity_start, release - total_service)
        total_service += batch.suffix_ns / (speed * workers)
        retire.append(max(retire[-1] + batch.master_ns,
                          release + batch.longest_net_ns / speed,
                          latest_capacity_start + total_service))
    return retire[-1]


def topology(identities):
    with ZipFile(ROOT.parent / 'indexed-search/m4-video-batches.zip') as archive:
        lines = archive.read('checks/video-0-metal.log').decode().splitlines()
        raw = analyze(lines, include_ordinals=True)['batches']
    phases = {}
    order = []
    for batch in raw:
        chains = []
        for member in batch['nets'].values():
            chain = member['ordinals']
            for i, count in zip(chain, member['pops'], strict=True):
                phase, identity = identities[i]
                if (phase, identity[0], identity[-1]) != (batch['phase'], member['net'], count):
                    raise ValueError('batch membership or scalar pop count differs')
            order.extend(chain)
            chains.append(chain)
        phases.setdefault(batch['phase'], []).append(chains)
    if order != [i for i, (phase, _) in enumerate(identities) if phase.startswith('negotiate ')]:
        raise ValueError('missing or reordered negotiation window')
    return phases


def priced_passes(phases, times, selected, field, phase_seconds):
    passes = []
    selected_ns = 0
    for phase, topology_batches in phases.items():
        batches = []
        for chains in topology_batches:
            full_ns = 0
            net_ns = []
            for chain in chains:
                cost = 0
                for i in chain:
                    full, _, suffix, coarse_suffix = times[i]
                    full_ns += full
                    if i in selected:
                        value = suffix - coarse_suffix
                        if int(selected[i][field]) != value:
                            raise ValueError('selected suffix differs from original clock')
                        cost += value
                net_ns.append(cost)
            service = sum(net_ns)
            if not 0 <= service <= full_ns:
                raise ValueError('invalid window clock partition')
            selected_ns += service
            batches.append(Batch(full_ns - service, service, max(net_ns)))
        recorded_ns = round(phase_seconds[phase] * 1e9)
        if recorded_ns < sum(b.master_ns + b.suffix_ns for b in batches):
            raise ValueError('window clocks exceed measured pass')
        serial_floor = recorded_ns - sum(b.suffix_ns for b in batches)
        passes.append((serial_floor, batches))
    return passes, selected_ns


def table(name):
    with (ROOT / name).open(newline='') as f:
        return list(csv.DictReader(f))


def comparisons():
    ids = oracle()
    phases = topology(ids)
    selected = {int(r['ordinal']): r for r in table('seed_deep_transfer_windows.csv')
                if r['family'] == 'negotiation'}
    if len(selected) != 6276 or any(ids[i][0] != r['phase'] or ids[i][1][0] != int(r['net'])
                                    for i, r in selected.items()):
        raise ValueError('deep-selector window identity differs')
    budgets = {(r['engine'], int(r['trial']), r['scope']): r for r in table('seed_deep_transfer.csv')}
    with ZipFile(ROOT / 'studypc-window-clocks.zip') as archive:
        for (trial, engine), times in trial_clocks(ids):
            report = json.loads(archive.read(f'timings/video-{trial}-{engine}.json'))
            durations = {p['phase']: p['seconds'] for p in report['phases']}
            passes, selected_ns = priced_passes(phases, times, selected, f'{engine}_{trial}_suffix_ns', durations)
            neg = budgets[engine, trial, 'negotiation']
            whole = budgets[engine, trial, 'whole']
            if not isclose(selected_ns / 1e9, float(neg['exclusive_suffix_s']), abs_tol=1e-8):
                raise ValueError('negotiation service does not reconcile')
            serial_s = sum(s for s, _ in passes) / 1e9
            phase_target = sum(durations[k] for k in phases) / 2
            if not isclose(phase_target - serial_s, float(neg['all_cost_s']), abs_tol=1e-8):
                raise ValueError('negotiation allowance differs')
            second = budgets[engine, trial, 'second chance']
            second_3x_gap = float(second['exclusive_suffix_s']) / 3 - float(second['all_cost_s'])
            other_s = float(whole['exclusive_suffix_s']) - selected_ns / 1e9
            all_allowance = float(whole['all_cost_s'])
            for workers in CREWS:
                for ahead in HORIZONS:
                    for speed in SPEEDS:
                        phase_floor = sum(max(serial, earliest_finish(batches, workers, ahead, speed))
                                          for serial, batches in passes) / 1e9
                        exposed = max(0.0, phase_floor - serial_s)
                        whole_floor = 41.997 - all_allowance + exposed
                        yield dict(engine=engine, trial=trial, workers=workers, earlier_batches=ahead,
                                   worker_speed=speed, negotiation_floor_s=phase_floor,
                                   negotiation_target_s=phase_target, exposed_negotiation_s=exposed,
                                   whole_floor_other_instant_s=whole_floor,
                                   whole_floor_other_3x_s=whole_floor + other_s / 3,
                                   other_suffix_s=other_s, whole_allowance_s=all_allowance,
                                   second_chance_3x_shortfall_s=second_3x_gap)


if __name__ == '__main__':
    rows = list(comparisons())
    out = csv.DictWriter(sys.stdout, rows[0], lineterminator='\n')
    out.writeheader()
    out.writerows(rows)
