# SPDX-License-Identifier: AGPL-3.0-or-later
"""Independently check the filed envelope against native, portable and scalar captures."""
import argparse
import csv
import hashlib
import itertools
import json
import math
from pathlib import Path
import sys
from zipfile import ZipFile

from device_ownership_budget import records
from seed_clock_coverage import study as reference_windows
from seed_edge_evidence import study as verify_packets

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT.parent / 'via-owners'))
from all_boards import logical_report

STAGES = ('gather_us', 'encode_us', 'host_setup_us', 'device_setup_us', 'upload_us',
          'command_through_header_us', 'return_us', 'validate_with_trace_us', 'audit_us', 'mirror_us')
SCOPES = ('negotiation', 'second chance', 'whole')


def same(left, right, label):
    if left != right:
        raise ValueError(f'{label}: {left!r} differs from {right!r}')


def near(left, right):
    if not math.isclose(float(left), float(right), rel_tol=1e-10, abs_tol=1e-8):
        raise ValueError(f'{left} differs from {right}')


def table(kind):
    with (ROOT / f'seed_native_envelope_{kind}.csv').open() as stream:
        return list(csv.DictReader(stream))


def physical(z):
    pins = json.loads(z.read('archive-sha256.json'))
    same(sorted(z.namelist()), sorted([*pins, 'archive-sha256.json']), 'archive members')
    for name, digest in pins.items():
        same(hashlib.sha256(z.read(name)).hexdigest(), digest, name)
    native_log = z.read('checks/video-0-hip.log')
    with ZipFile(ROOT / 'm5-seed-edge-demand.zip') as portable:
        def read(name):
            if name == 'full/checks/video.log':
                return native_log
            original = portable.read(name)
            if name.startswith('full/'):
                native_name = name.removeprefix('full/')
                same(hashlib.sha256(z.read(native_name)).digest(), hashlib.sha256(original).digest(), native_name)
            return original

        facts = {r['window']: r for r in verify_packets(read) if r['arm'] == 'full'}
        original_import = json.loads(portable.read('scalar/import.json'))
        version = original_import.pop('kicad')
        same(json.loads(z.read('imports/checked.json')),
             dict(kicad=version, boards=[original_import], matched_scalar=True), 'scalar import')
        same(json.loads(z.read('imports/video.json')), original_import, 'imported copper')
        scalar_report = json.loads(portable.read('scalar/checks/video.json'))
        report = json.loads(z.read('checks/video-0-hip.json'))
        same(logical_report(report), logical_report(scalar_report), 'non-time routing report')
        def copper(data):
            return b''.join(line for line in data.splitlines(keepends=True)
                            if not line.lstrip().startswith((b'(session ', b'(base_design ')))
        same(hashlib.sha256(copper(z.read('checks/video-0-hip.ses'))).hexdigest(),
             original_import['session'], 'physical session')
    packed = list(csv.DictReader(z.read('entries.csv').decode().splitlines()))
    same(len(packed), len(facts), 'native starts')
    for row in packed:
        for key, value in facts.pop(int(row['window'])).items():
            same(row[key], str(value), key)
    process = json.loads(z.read('process.json'))
    with ZipFile(ROOT / 'studypc-fused-bound.zip') as earlier:
        reference = json.loads(earlier.read('process.json'))
        same(process['command'][1:], reference['command'][1:], 'diagnostic settings')
        same(process['returncode'], reference['returncode'], 'process status')
    clocks = [sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate ')),
              next(p['seconds'] for p in report['phases'] if p['phase'] == 'second chance'),
              process['wall_ns'] / 1e9]
    return {int(r['window']): r for r in packed}, clocks


def verify(archive):
    with ZipFile(archive) as z:
        packed, clocks = physical(z)
    # Reopen original measurements without consulting the two derived reference CSVs.
    budgets = {(r['trial'], r['placement'], r['scope']): r for r in records()[0]
               if r['engine'] == 'hip' and r['capacity'] == 480}
    refs = {(r['round'], r['window']): r for r in reference_windows()[0]
            if r['engine'] == 'hip' and r['arm'] == 'full'}
    entries = table('entries')
    same(sorted((int(r['hip_reference']), int(r['window'])) for r in entries), sorted(refs), 'entry keys')
    for entry in entries:
        trial, window = int(entry['hip_reference']), int(entry['window'])
        ref, native = refs[trial, window], packed[window]
        budget = budgets[trial, 'causal', ref['phase']]
        same(entry['phase'], ref['phase'], 'phase')
        for k in ('proposed', 'committed'):
            same(int(entry[k]), ref[k], k)
        allowance = 1e6 * budget['slack_3x_s'] * ref['committed'] / budget['eligible_pops']
        near(entry['allowance_3x_us'], allowance)
        stages = [float(native[k]) for k in STAGES]
        for k, v in zip(STAGES, stages, strict=True):
            near(entry[k], v)
        near(entry['before_audit_us'], sum(stages[:-2]))
        near(entry['with_returned_audit_us'], sum(stages))
        near(entry['before_audit_minus_allowance_us'], sum(stages[:-2]) - allowance)
        near(entry['with_audit_minus_allowance_us'], sum(stages) - allowance)
        upper = ref['prefix_upper_ns'] / 1000
        near(entry['scalar_prefix_upper_us'], upper)
        near(entry['with_audit_minus_scalar_lower_us'], sum(stages) - upper)
        near(entry['with_audit_minus_scalar_upper_us'], sum(stages))
        crossing = next((k for k, total in zip(STAGES, itertools.accumulate(stages)) if total > allowance), '')
        same(entry['first_charge_crossing_allowance'], crossing, 'crossing stage')
    limits = table('constraints')
    charges = {'before audit, traced': STAGES[:-2], 'with returned audit and mirror': STAGES}
    expected = {(t, p, s, speed, charge) for t, p, s in budgets for speed in ('instant', '3x') for charge in charges}
    for row in limits:
        t, placement, scope = int(row['hip_reference']), row['placement'], row['scope']
        speed, charge = row['remaining_forward_speed'], row['sampled_charge']
        expected.remove((t, placement, scope, speed, charge))
        b = budgets[t, placement, scope]
        group = [w for w in packed if scope == 'whole' or packed[w]['phase'] == scope]
        spend = sum(float(packed[w][k]) for w in group for k in charges[charge]) / 1e6
        upper = sum(refs[t, w]['prefix_upper_ns'] for w in group) / 1e9
        headroom = b['target_s'] - b['floor_s'] - spend
        if speed == '3x':
            headroom -= (b['eligible_forward_s'] - upper) / 3
        unobserved = b['starts'] - len(group)
        same(tuple(int(row[k]) for k in ('sampled_starts', 'unobserved_starts', 'minimum_refills', 'observed_refills')),
             (len(group), unobserved, b['refills'], 0), 'handoff counts')
        near(row['observed_partial_charge_s'], spend)
        near(row['remaining_budget_upper_s'], headroom)
        near(row['gap_at_free_remaining_handoffs_lower_s'], max(0, -headroom))
        for k, count in [('unobserved_start_only_ceiling_us', unobserved), ('refill_only_ceiling_us', b['refills'])]:
            if headroom >= 0:
                near(row[k], headroom * 1e6 / count)
            else:
                same(row[k], '', k)
    same(expected, set(), 'unmatched constraints')
    routes = table('route')
    same(sorted(int(r['hip_reference']) for r in routes), [1, 2, 3], 'route trials')
    for row in routes:
        for scope, clock in zip(SCOPES, clocks, strict=True):
            prefix = scope.replace(' ', '_')
            target = budgets[int(row['hip_reference']), 'causal', scope]['target_s']
            near(row[prefix + '_s'], clock)
            near(row[prefix + '_target_s'], target)
            near(row[prefix + '_diagnostic_minus_target_s'], clock - target)
    print(f'Verified {len(entries)} start comparisons, {len(limits)} constraints and {len(routes)} route comparisons.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('archive', type=Path)
    verify(parser.parse_args().archive)
