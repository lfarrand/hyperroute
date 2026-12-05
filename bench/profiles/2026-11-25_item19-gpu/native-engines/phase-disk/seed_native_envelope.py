# SPDX-License-Identifier: AGPL-3.0-or-later
"""Price the 24 native first starts against the three original video HIP trials."""
import argparse
from collections import Counter
import csv
from hashlib import sha256
import json
from math import isclose, isfinite
from pathlib import Path
from zipfile import ZipFile

from device_ownership_budget import SCOPES
from seed_clock_coverage import CAP, PHASES, prefix_upper, write_csv

ROOT = Path(__file__).resolve().parent
THROUGH_ROWS = ('gather_us', 'encode_us', 'host_setup_us', 'device_setup_us', 'upload_us',
                'command_through_header_us', 'return_us')
BEFORE_AUDIT = THROUGH_ROWS + ('validate_with_trace_us',)
CHARGES = BEFORE_AUDIT + ('audit_us', 'mirror_us')
EVENTS = ('decode_event_us', 'search_event_us', 'replay_event_us')
TRIALS = (1, 2, 3)


def require(ok, message):
    if not ok:
        raise ValueError(message)


def match(actual, expected, description):
    if not isclose(float(actual), expected, rel_tol=1e-10, abs_tol=1e-8):
        raise ValueError(f'{description}: {actual} differs from {expected}')


def read_archive(path):
    with ZipFile(path) as archive:
        require(len(archive.namelist()) == len(set(archive.namelist())), 'duplicate archive member')
        pins = json.loads(archive.read('archive-sha256.json'))

        def checked(name):
            data = archive.read(name)
            require(sha256(data).hexdigest() == pins[name], f'hash differs for {name}')
            return data

        entries = list(csv.DictReader(checked('entries.csv').decode().splitlines()))
        log = checked('checks/video-0-hip.log').decode().splitlines()
        route = json.loads(checked('route.json'))
        observer = json.loads(checked('host-samples.json'))

    require(log.count('hr_prefix_device AMD Radeon RX 9070 XT gfx1201') == 1, 'wrong native GPU')
    foreign = []
    router_polls = 0
    for sample in observer['samples']:
        jobs = sample['jobs']
        owned_route = any(j['owned'] and j['name'].lower() == 'hyperroute.exe' for j in jobs)
        router_polls += owned_route
        if any(not j['owned'] for j in jobs):
            foreign.append(dict(utc=sample['utc'], during_owned_route=owned_route))
    require(router_polls == observer['router_polls'] > 0 and foreign == observer['foreign'],
            'host samples differ from observer summary')
    expected = (observer['observer_errors'], len(foreign), sum(f['during_owned_route'] for f in foreign))
    require(expected == (route['observer_errors'], route['foreign_samples'], route['overlap_samples']),
            'host overlap or observation errors differ')
    for name in ('negotiation_s', 'second_chance_s', 'combined_s', 'whole_s'):
        require(isfinite(route[name]) and route[name] > 0, f'invalid route clock {name}')
    match(route['combined_s'], route['negotiation_s'] + route['second_chance_s'], 'phase sum')
    require(route['whole_s'] >= route['combined_s'], 'phase sum exceeds process time')
    route['owned_router_polls'] = router_polls
    route['native_log_sha256'] = pins['checks/video-0-hip.log']

    def records(tag):
        return (line.split()[1:] for line in log if line.startswith(tag + ' '))

    seen = set()
    for row, span, gather, proposal in zip(entries, records('hr_radeon_span'),
                                          records('hr_forward_gather'), records('hr_seed_proposal'),
                                          strict=True):
        w, part, mode, upload, returned, audit, mirror, encode_ns, setup_ns, mirror_ns = map(int, span[:10])
        gw, gp, gather_ns = map(int, gather)
        pw, offered, used, stop, validate_ns = map(int, proposal)
        require((w, part, mode, gw, gp, pw) == (int(row['window']), 0, 1, w, 0, w)
                and row['arm'] == 'full' and w not in seen, 'unexpected or duplicate native first start')
        seen.add(w)
        require((offered, used, offered-used, stop, validate_ns) ==
                tuple(int(row[k]) for k in ('proposed', 'committed', 'discarded', 'kernel_stop',
                                            'validation_with_trace_ns'))
                and 0 < used <= offered <= CAP, f'prefix counts differ at {w}')
        require((upload, returned, audit) == tuple(int(row[k]) for k in ('input_bytes', 'return_bytes',
                                                                         'audit_bytes'))
                and upload > 0 and returned == 8+344*offered and mirror == audit > 0,
                f'packet sizes differ at {w}')
        clocks = dict(zip(THROUGH_ROWS[3:] + EVENTS + ('audit_us',), map(float, span[10:]), strict=True))
        clocks.update(gather_us=gather_ns/1000, encode_us=encode_ns/1000, host_setup_us=setup_ns/1000,
                      mirror_us=mirror_ns/1000, validate_with_trace_us=validate_ns/1000)
        for k, v in clocks.items():
            require(isfinite(v) and (k in EVENTS or v > 0), f'invalid charged clock or event {k} at {w}')
            match(row[k], v, f'{k} at {w}')
        for k, fields in [('host_gather_through_rows_us', THROUGH_ROWS),
                          ('charged_with_validation_us', BEFORE_AUDIT), ('charged_with_audit_us', CHARGES)]:
            total = sum(clocks[field] for field in fields)
            match(row[k], total, k)
            row[k] = total
        row.update(clocks)
    require(Counter(r['phase'] for r in entries) == {p: 12 for p in PHASES}, 'expected 12 starts per phase')
    return entries, route


def references():
    with (ROOT / 'device_ownership_budget_constraints.csv').open() as f:
        budgets = {(int(r['trial']), r['placement'], r['scope']): r for r in csv.DictReader(f)
                   if r['engine'] == 'hip' and r['capacity'] == str(CAP)}
    require(set(budgets) == {(t, p, s) for t in TRIALS for p in ('causal', 'every entry') for s in SCOPES},
            'missing HIP constraints')
    with (ROOT / 'seed_clock_coverage.csv').open() as f:
        coverage = {(int(r['round']), int(r['window'])): r for r in csv.DictReader(f)
                    if r['engine'] == 'hip' and r['arm'] == 'full'}
    return budgets, coverage


def per_entry(entries, budgets, coverage):
    result = []
    for row in entries:
        w, phase = int(row['window']), row['phase']
        before, audited = row['charged_with_validation_us'], row['charged_with_audit_us']
        for trial in TRIALS:
            ref = coverage[trial, w]
            require(phase == ref['phase'] and all(int(row[k]) == int(ref[k]) for k in ('committed', 'proposed')),
                    f'first-seed reference differs at {w}')
            upper = prefix_upper(*[int(ref[k]) for k in ('window_pops', 'committed', 'full_ns', 'coarse_ns',
                                                         'suffix_ns', 'suffix_coarse_ns')]) / 1000
            budget = budgets[trial, 'causal', phase]
            allowance = 1e6 * float(budget['slack_3x_s']) * int(row['committed']) / int(budget['eligible_pops'])
            for key, value in [('allowance', allowance), ('over_before_audit', before-allowance),
                               ('over_with_audit', audited-allowance)]:
                match(row[f'round{trial}_{key}_us'], value, f'{key} at {w} on HIP {trial}')
            first_crossing = ''
            running = 0
            for k in CHARGES:
                running += row[k]
                if running > allowance:
                    first_crossing = k
                    break
            result.append(dict(window=w, phase=phase, hip_reference=trial,
                               proposed=int(row['proposed']), committed=int(row['committed']),
                               return_bytes=int(row['return_bytes']), audit_bytes=int(row['audit_bytes']),
                               **{k: row[k] for k in CHARGES}, **{k: row[k] for k in EVENTS},
                               nonpositive_nested_events=' '.join(k for k in EVENTS if row[k] <= 0),
                               before_audit_us=before, with_returned_audit_us=audited,
                               allowance_3x_us=allowance, before_audit_minus_allowance_us=before-allowance,
                               with_audit_minus_allowance_us=audited-allowance,
                               first_charge_crossing_allowance=first_crossing,
                               charges_individually_over=' '.join(k for k in CHARGES if row[k] > allowance),
                               scalar_prefix_lower_us=0, scalar_prefix_upper_us=upper,
                               with_audit_minus_scalar_lower_us=audited-upper,
                               with_audit_minus_scalar_upper_us=audited))
    require({(r['hip_reference'], r['window']) for r in result} == set(coverage), 'unmatched seed reference')
    return result


def envelopes(comparisons, budgets):
    rows = []
    for (trial, placement, scope), budget in budgets.items():
        subset = [r for r in comparisons if r['hip_reference'] == trial
                  and (scope == 'whole' or r['phase'] == scope)]
        starts, refills = int(budget['starts']), int(budget['refills'])
        unknown = starts - len(subset)
        require(unknown > 0 and refills > 0, 'expected unobserved starts and refills at capacity 480')
        target, floor, forward = (float(budget[k]) for k in ('target_s', 'floor_s', 'eligible_forward_s'))
        before = sum(r['before_audit_us'] for r in subset) / 1e6
        audited = sum(r['with_returned_audit_us'] for r in subset) / 1e6
        upper = sum(r['scalar_prefix_upper_us'] for r in subset) / 1e6
        # Replace the observed prefixes. F/3 already includes their modeled execution;
        # refund at most U/3 since the reference contains no per-pop clocks.
        for scenario, free, credit in [('3x', target-floor-forward/3, upper/3),
                                       ('instant', target-floor, 0)]:
            match(budget['slack_3x_s' if scenario == '3x' else 'slack_zero_forward_s'], free, 'free slack')
            for charge, spend in [('before audit, traced', before), ('with returned audit and mirror', audited)]:
                headroom = free + credit - spend
                rows.append(dict(hip_reference=trial, placement=placement, scope=scope, actual_cap=CAP,
                                 remaining_forward_speed=scenario, sampled_charge=charge, target_s=target,
                                 starts=starts, sampled_starts=len(subset), unobserved_starts=unknown,
                                 minimum_refills=refills, observed_refills=0, free_slack_s=free,
                                 observed_partial_charge_s=spend, prefix_credit_upper_s=credit,
                                 remaining_budget_upper_s=headroom,
                                 gap_at_free_remaining_handoffs_lower_s=max(0, -headroom),
                                 unobserved_start_only_ceiling_us=headroom*1e6/unknown if headroom >= 0 else '',
                                 refill_only_ceiling_us=headroom*1e6/refills if headroom >= 0 else ''))
    return rows


def report(archive, output):
    entries, route = read_archive(archive)
    budgets, coverage = references()
    comparisons = per_entry(entries, budgets, coverage)
    limits = envelopes(comparisons, budgets)
    output.mkdir(exist_ok=True, parents=True)
    route_rows = []
    for trial in TRIALS:
        row = dict(hip_reference=trial, **route)
        for scope, field in zip(SCOPES, ('negotiation_s', 'second_chance_s', 'whole_s'), strict=True):
            target = float(budgets[trial, 'causal', scope]['target_s'])
            row[field.removesuffix('_s') + '_target_s'] = target
            row[field.removesuffix('_s') + '_diagnostic_minus_target_s'] = route[field] - target
        route_rows.append(row)
    for name, rows in [('entries', comparisons), ('constraints', limits), ('route', route_rows)]:
        write_csv(output / f'seed_native_envelope_{name}.csv', rows)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path, help='verified native studypc-seed-edge-demand.zip')
    parser.add_argument('--output', type=Path, default=ROOT)
    args = parser.parse_args()
    report(args.archive, args.output)
