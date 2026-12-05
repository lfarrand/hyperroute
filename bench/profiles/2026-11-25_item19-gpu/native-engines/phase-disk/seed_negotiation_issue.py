# SPDX-License-Identifier: AGPL-3.0-or-later
"""Bound ordered video negotiation using the first batch with a usable tile snapshot."""
from bisect import bisect_left
from collections import Counter
import csv
from dataclasses import dataclass
import json
import sys
from zipfile import ZipFile

from seed_negotiation_deadlines import ROOT, earliest_finish, priced_passes, table, topology
from seed_clock_coverage import trial_clocks
from window_budget import oracle


@dataclass(frozen=True)
class Window:
    ordinal: int
    net: int
    selected: bool
    raw: int
    private: int


def releases(epochs, batch, last_write, horizon):
    """Grant current-batch data immediately, even if current stamps or preparation are pending."""
    return min(batch, bisect_left(epochs, last_write, max(0, batch - horizon), batch))


def ordered_finish(master, jobs, workers, speed):
    """Each job is (release batch, scalar ns), in a net chain with an ordered batch deadline."""
    commits = [0.0]
    capacity = []
    for index, (master_ns, chains) in enumerate(zip(master, jobs, strict=True)):
        capacity.append(commits[-1])
        service = Counter()
        finish = commits[-1] + master_ns
        for chain in chains:
            net_finish = 0.0
            for release, scalar_ns in chain:
                if not 0 <= release <= index or scalar_ns < 0:
                    raise ValueError('invalid release or service')
                net_finish = max(net_finish, commits[release]) + scalar_ns / speed
                service[release] += scalar_ns
            finish = max(finish, net_finish)
        # Interval k..index must cover every job due by index which cannot issue before k.
        if workers is not None:
            added = 0.0
            for k in range(index, -1, -1):
                added += service.get(k, 0) / (workers * speed)
                capacity[k] += added
                finish = max(finish, capacity[k])
        commits.append(finish)
    return commits[-1]


def snapshots(archive, phases, selected):
    rows = table('seed_negotiation_snapshot_windows.csv')
    with ZipFile(archive) as z, z.open('snapshot.tsv') as ledger:
        batches = [tuple(map(int, line.split()[1:])) for line in ledger if line.startswith(b'B ')]
    expected = [i for group in phases.values() for batch in group for chain in batch for i in chain]
    if [int(r['ordinal']) for r in rows] != expected or len(expected) != len(set(expected)):
        raise ValueError('occupancy windows differ from scalar batch trace')
    by_id = dict(zip(expected, rows, strict=True))
    if {i for i, r in by_id.items() if int(r['selected'])} != set(selected):
        raise ValueError('snapshot selector mismatch')
    output = {}
    global_batch = 0
    for pass_id, (name, group) in enumerate(phases.items()):
        epochs, capture = [], []
        for b, chains in enumerate(group):
            seq, recorded_pass, index, pre, *nets = batches[global_batch]
            global_batch += 1
            if (seq, recorded_pass, index) != (global_batch, pass_id, b) or (epochs and pre < epochs[-1]):
                raise ValueError('snapshot pass, batch or epoch differs')
            epochs.append(pre)
            members = []
            for net, chain in zip(nets, chains, strict=True):
                windows = []
                for i in chain:
                    r = by_id[i]
                    if (int(r['pass_number']), int(r['batch']), int(r['net']), int(r['pre'])) != (pass_id+1, seq, net, pre):
                        raise ValueError('snapshot window in wrong batch')
                    raw, private = int(r['last_touch']), int(r['last_nonprivate_touch'])
                    if not 0 <= private <= raw <= int(r['epoch']):
                        raise ValueError('invalid snapshot write epoch')
                    windows.append(Window(i, net, i in selected, raw, private))
                members.append(windows)
            capture.append(members)
        output[name] = epochs, capture
    if global_batch != len(batches):
        raise ValueError('unmatched snapshot batches')
    return output


def jobs_for_pass(epochs, capture, costs, horizon, private, whole_net):
    jobs = []
    for b, members in enumerate(capture):
        batch = []
        for chain in members:
            starts = [releases(epochs, b, w.private if private else w.raw, horizon) for w in chain]
            if whole_net and starts:
                starts = [max(starts)] * len(chain)
            batch.append([(r, costs[w.ordinal]) for w, r in zip(chain, starts, strict=True) if w.selected])
        jobs.append(batch)
    return jobs


def compare(archive):
    identities = oracle()
    phases = topology(identities)
    selected = {int(r['ordinal']): r for r in table('seed_deep_transfer_windows.csv') if r['family'] == 'negotiation'}
    captures = snapshots(archive, phases, selected)
    budgets = {(r['engine'], int(r['trial']), r['scope']): r for r in table('seed_deep_transfer.csv')}
    with ZipFile(ROOT / 'studypc-window-clocks.zip') as ref:
        for (trial, engine), clocks in trial_clocks(identities):
            durations = {p['phase']: p['seconds'] for p in json.loads(ref.read(f'timings/video-{trial}-{engine}.json'))['phases']}
            field = f'{engine}_{trial}_suffix_ns'
            costs = {i: int(r[field]) for i, r in selected.items()}
            passes, _ = priced_passes(phases, clocks, selected, field, durations)
            master_s = sum(s for s, _ in passes) / 1e9
            phase_target = sum(durations[name] for name in phases) / 2
            all_budget = float(budgets[engine, trial, 'whole']['all_cost_s'])
            for private in (False, True):
                for whole_net in (False, True):
                    for horizon in (1, 2, 4, 8, 14):
                        observed = [jobs_for_pass(*v, costs, horizon, private, whole_net) for v in captures.values()]
                        early = [(b-r, cost) for jobs in observed for b, chains in enumerate(jobs)
                                 for chain in chains for r, cost in chain if r < b]
                        for workers, speed in ((1, 1), (2, 1), (4, 1), (7, 1), (None, 1), (1, 3), (4, 3)):
                            floor = 0.0
                            for (serial, batches), jobs in zip(passes, observed, strict=True):
                                bound = ordered_finish([b.master_ns for b in batches], jobs, workers, speed)
                                # Losing issue opportunities must never improve the unrestricted bound.
                                if bound + 1e-3 < earliest_finish(batches, workers or float('inf'), horizon, speed):
                                    raise ValueError('restricted issue improved unconstrained deadline')
                                floor += max(serial, bound)
                            phase_s = floor / 1e9
                            exposed = phase_s - master_s
                            yield dict(engine=engine, trial=trial, private_ripups=int(private),
                                       one_snapshot_per_net=int(whole_net), max_lead_batches=horizon,
                                       workers=workers or 'unlimited', worker_speed=speed, early_windows=len(early),
                                       early_suffix_s=sum(c for _, c in early) / 1e9,
                                       negotiation_target_s=phase_target, negotiation_floor_s=phase_s,
                                       exposed_negotiation_s=exposed, whole_floor_other_instant_s=41.997-all_budget+exposed)


if __name__ == '__main__':
    rows = list(compare(sys.argv[1] if len(sys.argv) == 2 else ROOT/'studypc-negotiation-snapshot.zip'))
    out = csv.DictWriter(sys.stdout, rows[0], lineterminator='\n')
    out.writeheader()
    out.writerows(rows)
