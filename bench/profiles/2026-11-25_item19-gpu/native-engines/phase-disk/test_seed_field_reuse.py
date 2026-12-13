# SPDX-License-Identifier: AGPL-3.0-or-later
from collections import Counter, defaultdict
from dataclasses import replace
import json
import unittest
from zipfile import ZipFile

from seed_field_reuse import (Bank, COUNTS, GENERATION, Layout, NET, PREVIOUS, ROOT, WINDOW,
                              as_csv, decode, encode, pack, pinned, study, words)


class SeedFieldReuseTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with ZipFile(ROOT/'m5-cold-seed-tiles.zip') as archive:
            cls.wire = archive.read('ring/wire-1811-0.bin')
        cls.layout = Layout.parse(words(cls.wire))
        cls.defs, cls.bounds = cls.layout.split_payload()

    def next_layout(self, ordinal, net, gen):
        prefix = list(self.layout.prefix)
        prefix[5], prefix[10], prefix[11] = ordinal, net, gen
        return replace(self.layout, prefix=tuple(prefix))

    def test_independent_epoch_boundaries_and_same_bytes(self):
        # Synthetic isolated transitions use the same definition in all four domains.
        value = (1, (0,))
        for policy in ('scoped', 'content'):
            bank = Bank(policy, 8)
            stats = defaultdict(Counter)
            for ordinal, net, gen, expected_mask, survivors in (
                    (1, 0, 0, 0, set()),
                    (2, 0, 0, WINDOW, {'static cell', 'via owner', 'g'}),
                    (3, 0, 1, WINDOW | GENERATION, {'static cell', 'via owner'}),
                    (4, 1, 1, WINDOW | GENERATION | NET, {'static cell'})):
                header = bank.begin(self.next_layout(ordinal, net, gen), stats)
                self.assertEqual(header[3], expected_mask if policy == 'scoped' else 0)
                if policy == 'scoped':
                    self.assertEqual({field for field, _ in bank.lru}, survivors)
                else:
                    self.assertEqual(len(bank.lru), int(ordinal > 1))
                for field in ('static cell', 'via owner', 'g', 'history'):
                    bank.touch(field, value, stats)
            if policy == 'scoped':
                self.assertEqual({k: v['invalidated_slots'] for k, v in stats.items()},
                                 {'history': 3, 'g': 2, 'via owner': 1})

    def test_lru_eviction_mode_and_changed_contents(self):
        bank = Bank('content', 2)
        stats = defaultdict(Counter)
        zero, one, changed_mode = (1, (0,)), (1, (1,)), (2, (0, 1, 0, 0))
        for field, value in [('g', zero), ('history', one), ('site occupancy', zero),
                             ('block occupancy', changed_mode)]:
            bank.touch(field, value, stats)
        self.assertEqual(list(bank.lru), [(None, zero), (None, changed_mode)])
        self.assertEqual(stats['history']['evicted_slots'], 1)
        self.assertEqual((bank.live_bytes, bank.peak_window_bytes), (20, 20))
        self.assertNotEqual(bank.key('history', (1, (0,))), bank.key('history', (0, (0,))))

    def test_bad_resets_slots_offsets_and_tail_leave_receiver_at_prior_epoch(self):
        host, device = Bank('content', 256), Bank('content', 256)
        packet, _ = encode(self.layout, self.defs, self.bounds, host)
        self.assertEqual(decode(packet, device), self.wire)
        again = self.next_layout(1812, 7, 1813)
        retained, stats = encode(again, self.defs, self.bounds, host)
        self.assertEqual(sum(v['new_definitions'] for v in stats.values()), 0)
        self.assertEqual(sum(v['retained_definitions'] for v in stats.values()), len(self.defs))
        w = words(retained)
        start = 4+len(again.prefix)
        for offset, value, error in [(2, 1810, 'epoch'), (3, 7, 'reset'),
                                     (start, PREVIOUS | 255, 'absent retained slot'),
                                     (start, 1, 'offset'), (len(w)-1, 1, 'bound header')]:
            with self.subTest(offset=offset, value=value):
                corrupted = w[:offset]+(value,)+w[offset+1:]
                with self.assertRaisesRegex(ValueError, error):
                    decode(pack(corrupted), device)
                self.assertEqual(device.epoch, (1811, 218, 1812))
        self.assertEqual(decode(retained, device), pack(again.prefix+again.refs+again.payload))
        with self.assertRaisesRegex(ValueError, 'nonchronological'):
            decode(retained, device)

    def test_field_domain_and_changed_value(self):
        host, device = Bank('scoped', 256), Bank('scoped', 256)
        packet, _ = encode(self.layout, self.defs, self.bounds, host)
        decode(packet, device)
        again = self.next_layout(1812, 218, 1812)
        wire = list(again.prefix+again.refs+again.payload)
        ref = again.refs[0]
        # The first via-owner vector in this capture has a three-word palette.
        self.assertEqual(ref >> 27, 3)
        wire[len(again.prefix)+len(again.refs)+(ref & (PREVIOUS-1))] ^= 1
        edited = Layout.parse(tuple(wire))
        defs, bounds = edited.split_payload()
        data, stats = encode(edited, defs, bounds, host)
        self.assertGreater(stats['via owner']['new_definitions'], 0)
        start = 4+len(again.prefix)
        wrong_slot = next(slot for slot, (_, field) in device.slots.items() if field == 'static cell')
        w = words(data)
        with self.assertRaisesRegex(ValueError, 'wrong field domain'):
            decode(pack(w[:start]+(PREVIOUS | wrong_slot,)+w[start+1:]), device)
        self.assertEqual(decode(data, device), pack(wire))

    def test_content_hit_requires_current_occupancy_bytes(self):
        host, device = Bank('content', 256), Bank('content', 256)
        data, _ = encode(self.layout, self.defs, self.bounds, host)
        decode(data, device)
        again = self.next_layout(1812, 218, 1812)
        at = again.names.index('site occupancy')
        ref = again.refs[at]
        self.assertNotIn(ref, again.refs[:at])
        # Change the first palette value of this 64-cell occupancy vector.
        self.assertEqual(ref >> 27, 2)
        wire = list(again.prefix+again.refs+again.payload)
        offset = len(again.prefix)+len(again.refs)+(ref & (PREVIOUS-1))
        wire[offset] = 99
        edited = Layout.parse(tuple(wire))
        defs, bounds = edited.split_payload()
        self.assertNotEqual(again.dense(self.defs), edited.dense(defs))
        retained, stats = encode(edited, defs, bounds, host)
        self.assertEqual(stats['site occupancy']['new_definition_bytes'], 4*len(defs[ref][1]))
        self.assertEqual(sum(v['new_definitions'] for v in stats.values()), 1)
        self.assertEqual(sum(v['retained_definitions'] for v in stats.values()), len(defs)-1)
        self.assertEqual(decode(retained, device), pack(wire))

    def test_cold_and_edge_demand_entry_bytes_match(self):
        with ZipFile(ROOT/'m5-cold-seed-tiles.zip') as cold, ZipFile(ROOT/'m5-seed-edge-demand.zip') as edge:
            a, b = (json.loads(z.read('archive-sha256.json')) for z in (cold, edge))
            cases = json.loads(pinned(cold, a, 'sample.json'))
            for arm in ('full', 'ring'):
                for case in cases:
                    for kind in ('wire', 'tiles'):
                        name = f"{arm}/{kind}-{case['window']}-0.bin"
                        self.assertEqual(pinned(cold, a, name), pinned(edge, b, name), name)

    def test_archive_byte_accounts_and_evidence_tables(self):
        windows, fields = study()
        self.assertEqual(len(windows), 384)
        totals = defaultdict(Counter)
        for row in fields:
            key = tuple(row[k] for k in ('arm', 'phase', 'boundary', 'policy', 'slots'))
            self.assertEqual(row['cold_definition_bytes'], row['new_definition_bytes']+row['avoided_definition_bytes'])
            totals[key].update({k: row[k] for k in COUNTS})
        expected = defaultdict(Counter)
        for row in windows:
            key = tuple(row[k] for k in ('arm', 'phase', 'boundary', 'policy', 'slots'))
            expected[key].update({k: row[k] for k in COUNTS})
            self.assertEqual(row['boundary'], 'net and generation' if row['prior_sample'] else 'first sample')
            self.assertEqual(row['original_wire_bytes']+16-row['avoided_definition_bytes'], row['modeled_wire_bytes'])
        self.assertEqual(totals, expected)
        for name, rows in [('windows', windows), ('fields', fields)]:
            self.assertEqual(as_csv(rows).encode(), (ROOT/f'seed_field_reuse_{name}.csv').read_bytes())
        for arm, dense, cold, modeled in [('full', 21331656, 651756, 635760), ('ring', 3477056, 196616, 193032)]:
            chosen = [r for r in windows if r['arm'] == arm and r['slots'] == 1024 and r['policy'] == 'content']
            self.assertEqual(tuple(sum(r[k] for r in chosen) for k in
                                   ('dense_bytes', 'original_wire_bytes', 'modeled_wire_bytes')), (dense, cold, modeled))


if __name__ == '__main__':
    unittest.main()
