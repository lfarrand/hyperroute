# SPDX-License-Identifier: AGPL-3.0-or-later
"""Synthetic native clocks. Existing HIP tables supply reference identities and budgets only."""
import csv
import hashlib
import io
import json
from pathlib import Path
import tempfile
import unittest
from zipfile import ZipFile

from seed_native_envelope import (CHARGES, EVENTS, PHASES, TRIALS, envelopes, per_entry,
                                  read_archive, references, report)


def synthetic_archive(path, edit=lambda rows, lines, route: None, bad_hash=False):
    budgets, coverage = references()
    entries = []
    log = ['hr_prefix_device AMD Radeon RX 9070 XT gfx1201']
    for (trial, window), ref in coverage.items():
        if trial != 1:
            continue
        phase = ref['phase']
        used, offered = int(ref['committed']), int(ref['proposed'])
        returned = 8 + 344*offered
        # All charged stages take 1 us. The 0 and negative events are deliberately unusable.
        log.extend([f'hr_radeon_span {window} 0 1 100 {returned} 256 256 1000 1000 1000 '
                    '1 1 1 1 -1 0 0.75 1', f'hr_forward_gather {window} 0 1000',
                    f'hr_seed_proposal {window} {offered} {used} 0 1000'])
        row = dict(window=window, arm='full', phase=phase, proposed=offered, committed=used,
                   discarded=offered-used, kernel_stop=0, validation_with_trace_ns=1000,
                   input_bytes=100, return_bytes=returned, audit_bytes=256, host_gather_through_rows_us=7,
                   charged_with_validation_us=8, charged_with_audit_us=10, **dict.fromkeys(CHARGES, 1),
                   **dict(zip(EVENTS, (-1, 0, 0.75))))
        for t in TRIALS:
            b = budgets[t, 'causal', phase]
            allowed = used / int(b['eligible_pops']) * float(b['slack_3x_s']) * 1e6
            row.update({f'round{t}_allowance_us': allowed, f'round{t}_over_before_audit_us': 8-allowed,
                        f'round{t}_over_with_audit_us': 10-allowed})
        entries.append(row)
    route = dict(negotiation_s=50, second_chance_s=25, combined_s=75, whole_s=100,
                 observer_errors=3, foreign_samples=2, overlap_samples=1)
    edit(entries, log, route)
    table = io.StringIO()
    writer = csv.DictWriter(table, entries[0])
    writer.writeheader()
    writer.writerows(entries)
    router = dict(name='HyperRoute.exe', owned=True)
    other = dict(name='kicad-cli.exe', owned=False)
    observer = dict(samples=[dict(utc=1, jobs=[other]), dict(utc=2, jobs=[router, other]),
                             dict(utc=3, jobs=[router])], router_polls=2,
                    foreign=[dict(utc=1, during_owned_route=False), dict(utc=2, during_owned_route=True)],
                    observer_errors=3)
    files = {'entries.csv': table.getvalue(), 'checks/video-0-hip.log': '\n'.join(log),
             'route.json': json.dumps(route), 'host-samples.json': json.dumps(observer)}
    pins = {k: hashlib.sha256(v.encode()).hexdigest() for k, v in files.items()}
    if bad_hash:
        pins['entries.csv'] = '0'*64
    with ZipFile(path, 'w') as archive:
        for k, v in files.items():
            archive.writestr(k, v)
        archive.writestr('archive-sha256.json', json.dumps(pins))


class NativeEnvelope(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.folder = Path(temp.name)
        self.archive = self.folder / 'synthetic.zip'

    def test_command_tables_and_counts(self):
        synthetic_archive(self.archive)
        report(self.archive, self.folder)
        def table(name):
            with (self.folder / f'seed_native_envelope_{name}.csv').open() as f:
                return list(csv.DictReader(f))
        entries = table('entries')
        self.assertEqual(len(entries), 72)
        self.assertEqual(len({r['window'] for r in entries}), 24)
        r = next(r for r in entries if r['window'] == '4956' and r['hip_reference'] == '2')
        self.assertEqual((r['proposed'], r['committed']), ('480', '222'))
        self.assertEqual(r['before_audit_us'], '8.0')
        self.assertEqual(r['with_returned_audit_us'], '10.0')
        self.assertEqual(r['nonpositive_nested_events'], 'decode_event_us search_event_us')
        self.assertAlmostEqual(float(r['with_audit_minus_scalar_lower_us']), 10-float(r['scalar_prefix_upper_us']))
        self.assertEqual(float(r['with_audit_minus_scalar_upper_us']), 10)
        r = table('route')[0]
        self.assertEqual((r['overlap_samples'], r['observer_errors'], r['owned_router_polls']), ('1', '3', '2'))
        self.assertEqual(len(table('route')), 3)
        self.assertAlmostEqual(float(r['whole_diagnostic_minus_target_s']), 100 - 41.997)
        limits = table('constraints')
        self.assertEqual(len(limits), 72)
        for r in limits:
            self.assertEqual((r['actual_cap'], r['observed_refills']), ('480', '0'))
            if (r['scope'], r['placement']) == ('whole', 'causal'):
                self.assertEqual((r['sampled_starts'], r['unobserved_starts'], r['minimum_refills']),
                                 ('24', '8297', '1266966'))
                if r['remaining_forward_speed'] == '3x':
                    self.assertGreater(float(r['gap_at_free_remaining_handoffs_lower_s']), 0)
                    self.assertEqual(r['refill_only_ceiling_us'], '')
                else:
                    self.assertAlmostEqual(float(r['refill_only_ceiling_us'])*1266966/1e6,
                                           float(r['remaining_budget_upper_s']))
                    self.assertEqual(float(r['prefix_credit_upper_s']), 0)
            if r['scope'] in PHASES:
                self.assertEqual(r['sampled_starts'], '12')

    def test_three_reference_gaps_and_no_double_charge(self):
        synthetic_archive(self.archive)
        entries, _ = read_archive(self.archive)
        budgets, coverage = references()
        comparisons = per_entry(entries, budgets, coverage)
        entry = next(r for r in comparisons if r['window'] == 4956 and r['hip_reference'] == 1)
        self.assertEqual(entry['first_charge_crossing_allowance'], 'encode_us')
        self.assertEqual(entry['charges_individually_over'], '')
        joined = [r for r in comparisons if r['phase'] == 'negotiation' and r['hip_reference'] == 1]
        r = next(r for r in envelopes(comparisons, budgets) if r['scope'] == 'negotiation'
                 and r['placement'] == 'causal' and r['hip_reference'] == 1
                 and r['remaining_forward_speed'] == '3x' and r['sampled_charge'].startswith('with'))
        self.assertAlmostEqual(r['remaining_budget_upper_s'], r['free_slack_s'] - 12*10/1e6
                               + sum(e['scalar_prefix_upper_us'] for e in joined)/3e6)
        for t in TRIALS:
            broken = [dict(row) for row in entries]
            broken[3][f'round{t}_over_with_audit_us'] = 2e6
            with self.assertRaisesRegex(ValueError, 'over_with_audit'):
                per_entry(broken, budgets, coverage)
        broken = dict(coverage)
        broken[2, int(entries[0]['window'])] = dict(broken[2, int(entries[0]['window'])], committed='1')
        with self.assertRaisesRegex(ValueError, 'reference differs'):
            per_entry(entries, budgets, broken)

    def test_real_bounds_at_zero_headroom(self):
        item = dict(hip_reference=1, phase='negotiation', before_audit_us=5e5, with_returned_audit_us=1e6,
                    scalar_prefix_upper_us=0)
        constraint = dict(starts=2, refills=9, target_s='10', floor_s='9', eligible_forward_s='3',
                          slack_3x_s='0', slack_zero_forward_s='1')
        rows = envelopes([item], {(1, 'causal', 'whole'): constraint})
        row = rows[-1]
        self.assertEqual(row['remaining_budget_upper_s'], 0)
        self.assertEqual(row['refill_only_ceiling_us'], 0)
        self.assertEqual(rows[1]['gap_at_free_remaining_handoffs_lower_s'], 1)

    def test_rejects_refill_old_gpu_bad_counts_and_clocks(self):
        for old, new in [(' 0 1 100 ', ' 1 1 100 '), (' 1 1 1 1 -1', ' 1 1 0 1 -1'),
                         (' 1 1 1 1 -1', ' 1 nan 1 1 -1'), ('9070 XT', '7900 XT')]:
            with self.subTest(new=new):
                def change(_, log, route):
                    log[:] = [line.replace(old, new) for line in log]
                synthetic_archive(self.archive, change)
                with self.assertRaises(ValueError):
                    read_archive(self.archive)
        for key in ('committed', 'audit_bytes', 'charged_with_validation_us', 'return_us'):
            with self.subTest(key=key):
                synthetic_archive(self.archive, lambda rows, *_: rows[0].update({key: 9999}))
                with self.assertRaises(ValueError):
                    read_archive(self.archive)

    def test_rejects_overlap_disagreement_hash_duplicate_and_missing_entry(self):
        changes = [lambda rows, log, route: route.update(overlap_samples=0),
                   lambda rows, log, route: route.update(whole_s=float('inf')),
                   lambda rows, log, route: (rows.append(rows[0]), log.extend(log[1:4])),
                   lambda rows, log, route: (rows.pop(), log.__delitem__(slice(-3, None)))]
        for change in changes:
            synthetic_archive(self.archive, change)
            with self.assertRaises(ValueError):
                read_archive(self.archive)
        synthetic_archive(self.archive, bad_hash=True)
        with self.assertRaisesRegex(ValueError, 'hash differs'):
            read_archive(self.archive)


if __name__ == '__main__':
    unittest.main()
