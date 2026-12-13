# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline bounds on the four-mode video suffixes covered by accepted next-net units."""
import argparse
import csv
import hashlib
import json
from collections import Counter, defaultdict
from itertools import accumulate
from pathlib import Path
from zipfile import ZipFile

from clock_modes import original_activations, window_modes

HERE = Path(__file__).resolve().parent
CHANCE = 'second chance'


def table(name):
    with (HERE / name).open() as source:
        return list(csv.DictReader(source))


def journals():
    with ZipFile(HERE / 'studypc-window-clocks.zip') as archive:
        scalar = [json.loads(line) for line in archive.read('timings/runs.jsonl').splitlines()]
    with ZipFile(HERE / '../../parallel-paths/studypc-width-diagnostics.zip') as archive:
        for width in (2, 8):
            for trial in (1, 2, 3):
                stem = f'video-{trial}-width-{width}'
                checked = json.loads(archive.read(stem + '.checked'))
                log = archive.read(stem + '.log')
                raw = archive.read(stem + '.json')
                assert hashlib.sha256(log).hexdigest() == checked['log_sha256']
                assert hashlib.sha256(raw).hexdigest() == checked['report_sha256']
                assert all(ref['session'] == checked['session'] and ref['dsn_sha256'] == checked['dsn']
                           and ref['expansions'] == checked['expansions'] for ref in scalar)
                report = json.loads(raw)
                assert checked['threads'] == report['workers'] == 2 and checked['profile_residual']
                assert checked['speculate'] == width and report['work']['spec_replicas'] == width - 1
                phase, = (p for p in report['phases'] if p['speculation']['units'])
                assert phase['phase'] == CHANCE and phase['speculation']['mismatches'] == 0
                records = [list(map(int, line.split()[1:])) for line in log.splitlines()
                           if line.startswith(b'predicted-unit ')]
                assert records == checked['observations'] and len(records) == phase['speculation']['units']
                requested = {}
                for kind, net, p, arg, lead, state, calls, work in records:
                    assert kind == 1 and arg == 0 and 0 <= p <= 3
                    if state == -1:
                        assert lead == -1 and calls == work == 0
                        continue
                    assert state in (0, 1, 2) and lead >= 0 and calls > 0 and (net, p) not in requested
                    requested[net, p] = (state, lead, work)
                assert len(requested) == phase['speculation']['used']
                assert sum(v[2] for v in requested.values()) == phase['speculation']['used_expansions']
                yield width, trial, requested, records, phase['expansions']


def possible_passes(modes, activations, accepted, phase_work):
    """Each net runs passes 0,1 then 2,3. Fine pops plus nested activation pops bound unit work."""
    groups = defaultdict(list)
    for w, calls in zip(modes, activations, strict=True):
        if w['phase'] == CHANCE:
            groups[w['net'], 2 * w['penalised']].append(
                (w['ordinal'], w['count'] + sum(c[3] for c in calls)))
    assert all((net, p - p % 2) in groups for net, p in accepted)
    # Remaining coarse work can occur outside the measured fine-window activations.
    residual = phase_work - sum(cost for seq in groups.values() for _, cost in seq)
    cuts = {}
    for (net, first), seq in groups.items():
        total = sum(v for _, v in seq)
        options = []
        for i, prefix in enumerate(accumulate((v for _, v in seq), initial=0)):
            extra = [accepted[net, p] - counted for p, counted in
                     ((first, prefix), (first + 1, total - prefix)) if (net, p) in accepted]
            if all(v >= 0 for v in extra):
                options.append((i, sum(extra)))
        assert options, (net, first)
        cuts[net, first] = options
    minimum = {k: min(v for _, v in opts) for k, opts in cuts.items()}
    slack = residual - sum(minimum.values())
    assert slack >= 0
    result = {}
    for (net, first), seq in groups.items():
        positions = [i for i, v in cuts[net, first] if v <= minimum[net, first] + slack]
        for j, (ordinal, _) in enumerate(seq):
            result[ordinal] = {(net, first + int(j >= i)) for i in positions}
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--windows', action='store_true', help='print the 222 second-chance window memberships')
    args = parser.parse_args()
    runs = list(journals())
    accepted = {k: v[2] for k, v in runs[0][2].items()}
    modes = window_modes()
    by_window = possible_passes(modes, original_activations(modes), accepted, runs[0][-1])
    selected = {int(r['ordinal']): r for r in table('seed_deep_transfer_windows.csv')}
    chance = {i: by_window[i] for i, r in selected.items() if r['family'] == CHANCE}
    possible_demand = {i for i, keys in chance.items() if keys & accepted.keys()}
    forced_demand = {i for i, keys in chance.items() if keys <= accepted.keys()}
    for _, _, units, records, phase_work in runs:
        assert accepted == {k: v[2] for k, v in units.items()} and phase_work == runs[0][-1]
        assert not any(r[1] == 331 for r in records)
    if args.windows:
        def passes(subset):
            return '|'.join(str(p) for _, p in sorted(subset))
        print('ordinal,net,mode,possible_passes,demanded_passes')
        for i, keys in chance.items():
            print(i, selected[i]['net'], selected[i]['mode'], passes(keys), passes(keys & accepted.keys()), sep=',')
        return
    print('Selected windows by phase and mode:', Counter((r['family'], r['mode']) for r in selected.values()))
    print('Selected chance windows: possible / forced in demanded units / unique demanded pass:',
          len(possible_demand), len(forced_demand), sum(len(chance[i]) == 1 for i in forced_demand))
    print('Mode membership:', Counter((selected[i]['mode'], 'forced' if i in forced_demand else
          'possible only' if i in possible_demand else 'absent') for i in chance))
    ready_envelopes = []
    for width, trial, units, records, _ in runs:
        ready = {k for k, v in units.items() if v[0] == 2}
        possible = {i for i, keys in chance.items() if keys & ready}
        forced = {i for i, keys in chance.items() if keys <= ready}
        ready_envelopes.append(possible)
        print(f'width {width} trial {trial}: {len(records)} issued, {len(units)} demanded, '
              f'{len(ready)} ready, {sum(accepted[k] for k in ready)} ready expansions; '
              f'{len(forced)}..{len(possible)} selected chance windows in ready units')
    for width in (2, 8):
        fixed = [units for w, _, units, _, _ in runs if w == width]
        mixed = [k for k in accepted if len({units[k][0] == 2 for units in fixed}) > 1]
        inverted = [k for k in mixed if max(u[k][1] for u in fixed if u[k][0] != 2) >
                    min(u[k][1] for u in fixed if u[k][0] == 2)]
        print(f'{width-1} replicas: {len(mixed)} keys changed readiness, '
              f'{len(inverted)} unfinished at a longer lead than when ready')
        for k in ((238, 3), (326, 2), (332, 3)):
            print(k, [u[k] for u in fixed])

    # Apply only structural window membership to each scalar trial's own clocks.
    # No speculative-unit duration or wait is transferred from the crew runs.
    budgets = {(r['engine'], r['trial'], r['scope']): r for r in table('seed_deep_ownership.csv')}
    print('engine round | neg target / miss at 3x | chance saving required / ready ceiling / '
          'all-demand ceiling | whole target / floor with free chance / remaining suffix speed')
    for (engine, trial, scope), whole in budgets.items():
        if scope != 'whole':
            continue
        field = f'{engine}_{trial}_suffix_ns'
        def seconds(ids):
            return sum(int(selected[i][field]) for i in ids) / 1e9
        neg = budgets[engine, trial, 'negotiation']
        sc = budgets[engine, trial, CHANCE]
        neg_gap = float(neg['measured_s']) - float(neg['target_s']) - float(neg['block_s']) / 2
        neg_gap -= seconds(i for i in selected if selected[i]['family'] == 'negotiation') * 2 / 3
        sc_required = float(sc['measured_s']) - float(sc['target_s']) - float(sc['block_s']) / 2
        floor = float(whole['measured_s']) - float(sc['measured_s'])
        floor -= (float(whole['block_s']) - float(sc['block_s'])) / 2
        floor -= seconds(selected.keys() - chance.keys()) * 2 / 3
        all_cost = (float(whole['target_s']) - float(whole['measured_s']) +
                    float(whole['block_s']) / 2 + seconds(selected))
        remaining_speed = (seconds(selected) - seconds(possible_demand)) / all_cost
        print(engine, trial, *(f'{v:.3f}' for v in (float(neg['target_s']), neg_gap, sc_required,
              max(seconds(ids) for ids in ready_envelopes), seconds(possible_demand),
              float(whole['target_s']), floor, remaining_speed)))


if __name__ == '__main__':
    main()
