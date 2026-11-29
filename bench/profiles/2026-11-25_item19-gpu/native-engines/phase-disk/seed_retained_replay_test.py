# SPDX-License-Identifier: AGPL-3.0-or-later
from collections import Counter
from dataclasses import replace
from hashlib import sha256
import unittest

from seed_field_reuse import PREVIOUS, pack
from seed_retained_replay import Layout, ROOT, Replay, as_csv, captures, study, words


def next_input(cold, ordinal, net, generation, occupancy=None):
    """Override only the named vector, preserving aliases to its original value."""
    layout = Layout.parse(words(cold))
    definitions, bound = layout.split_payload()
    prefix = list(layout.prefix)
    prefix[5], prefix[10], prefix[11] = ordinal, net, generation
    refs, payload, offsets = [], [], {}
    occupancy_index = layout.names.index('site occupancy')
    for i, ref in enumerate(layout.refs):
        value = definitions[ref]
        if i == occupancy_index and occupancy is not None:
            value = (1, (occupancy,))  # One constant across the 8x8 tile.
        if value not in offsets:
            mode, data = value
            offsets[value] = (mode << 27) | len(payload)
            payload.extend(data)
        refs.append(offsets[value])
    wire = pack(prefix + refs + payload + list(bound))
    edited = Layout.parse(words(wire))
    return wire, edited.dense(edited.split_payload()[0])


class RetainedReplayTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.sample = next(captures())

    def setUp(self):
        _, self.cold, entry, self.ref, observed, *_ = self.sample
        self.entry = replace(entry, rows=entry.rows[:1], masks=entry.masks[:1], probes=entry.probes[:1])
        self.calls = [event for event in observed if event[0] == 1]
        self.s = Replay()
        self.s.begin(self.cold)

    def check(self, sent, entry, ref, calls, **kwargs):
        return self.s.check(sent, entry, ref, calls, source_digest=sha256(sent.live.wire).digest(), **kwargs)

    def test_heuristic_tail_binds_the_producer(self):
        layout = Layout.parse(words(self.cold))
        _, tail = layout.split_payload()
        changed = list(words(self.cold))
        changed[len(changed)-len(tail)+2] ^= 1
        self.s.begin(pack(changed))
        with self.assertRaisesRegex(ValueError, 'producer wire identity'):
            self.s.check(self.s.send(), self.entry, self.ref, self.calls, source_digest=self.sample[-1])
        self.assertFalse(self.s.sender.slots or self.s.receiver.slots or self.s.edges)

    def commit_first(self):
        sent = self.s.send()
        verified = self.check(sent, self.entry, self.ref, self.calls)
        return self.s.retire(verified)

    def test_independent_scalar_and_retry_on_corrupt_return(self):
        sent = self.s.send()
        bad = list(self.entry.rows[0])
        bad[-1] ^= 1
        with self.assertRaisesRegex(ValueError, 'scalar row'):
            self.check(sent, replace(self.entry, rows=(tuple(bad),)), self.ref, self.calls)
        self.assertFalse(self.s.sender.slots or self.s.receiver.slots or self.s.edges)
        accepted = self.check(sent, self.entry, self.ref, self.calls)
        self.assertEqual(self.s.retire(accepted).rows, self.entry.rows)
        with self.assertRaisesRegex(ValueError, 'already retired'):
            self.s.retire(accepted)

    def test_invalidation_between_validation_and_retirement(self):
        # The host changed while a valid acknowledgment was outstanding.
        wire = words(self.cold)
        for change in ('net', 'generation', 'occupancy', 'stage', 'cursor', 'rules', 'ABA'):
            with self.subTest(change=change):
                self.s.begin(self.cold)
                checked = self.check(self.s.send(), self.entry, self.ref, self.calls)
                if change in ('net', 'generation', 'stage'):
                    edited = list(wire)
                    edited[{'net': 10, 'generation': 11, 'stage': 26}[change]] += 1
                    self.s.begin(pack(edited))
                elif change == 'ABA':
                    self.s.begin(self.cold, occupancy_epoch=1)
                    self.s.begin(self.cold)
                else:
                    self.s.begin(self.cold, geometry_epoch=int(change=='rules'),
                                 occupancy_epoch=int(change=='occupancy'), start=1+int(change=='cursor'))
                with self.assertRaisesRegex(ValueError, 'stale'):
                    self.s.retire(checked)
                self.assertFalse(self.s.sender.slots or self.s.receiver.slots or self.s.edges)

    def test_net_scoped_answers_and_geometry_epoch_reset(self):
        self.commit_first()
        prior, net, gen = self.s.sender.epoch
        for new_net, epoch in ((net+1, 0), (net+1, 1)):
            prior += 1
            cold, dense = next_input(self.cold, prior, new_net, gen)
            self.s.begin(cold, geometry_epoch=epoch)
            sent = self.s.send()
            self.assertEqual(sent.counts['retained_definitions'] > 0, epoch == 0)
            # Same directed request. The second net denies it, then a changed
            # geometry/rules epoch allows it on that same net.
            denied = [(*self.calls[0][:-1], 0)]
            ref = replace(self.ref, edges={1: [denied[0][1:]]}) if not epoch else self.ref
            checked = self.check(sent, replace(self.entry, packet=dense), ref, self.calls if epoch else denied)
            self.assertEqual(checked.hits, 0)
            self.assertEqual(len(self.s.retire(checked).rows), epoch)

    def test_changed_occupancy_same_generation_and_rekey(self):
        self.commit_first()
        prior, net, gen = self.s.sender.epoch
        cold, dense = next_input(self.cold, prior+1, net, gen, occupancy=123456789)
        _, unmodified = next_input(self.cold, prior+1, net, gen)
        self.assertNotEqual(dense, unmodified)
        self.s.begin(cold, occupancy_epoch=1)
        sent = self.s.send()
        self.assertEqual(sent.counts['new_definitions'], 1)
        with self.assertRaisesRegex(ValueError, 'proposal input'):
            self.check(sent, replace(self.entry, packet=unmodified), self.ref, self.calls)
        # Stale proposal at the new search boundary: no row may modify live state.
        checked = self.check(sent, replace(self.entry, packet=dense), replace(self.ref, rekey_before=1),
                               [], rekey_before=1)
        self.assertEqual(len(checked.decision.certificate), 44)
        self.assertEqual(list(self.s.retire(checked).writes()), [])

    def test_generation_only_preserves_exact_bytes_and_readonly_geometry(self):
        self.commit_first()
        prior, net, gen = self.s.sender.epoch
        cold, dense = next_input(self.cold, prior+1, net, gen+1)
        self.s.begin(cold)
        sent = self.s.send()
        self.assertEqual(sent.counts['new_definitions'], 0)
        checked = self.check(sent, replace(self.entry, packet=dense), self.ref, self.calls)
        self.assertEqual(checked.hits, len(self.calls))
        self.assertEqual(len(self.s.retire(checked).edges[0]), len(self.calls))

    def test_wrong_occupied_slot_and_short_bank_retry(self):
        self.commit_first()
        prior, net, gen = self.s.sender.epoch
        cold, dense = next_input(self.cold, prior+1, net, gen+1)
        self.s.begin(cold)
        sent = self.s.send()
        data = list(words(sent.packet))
        first = 4+len(Layout.parse(words(cold)).prefix)
        self.assertEqual(data[first], PREVIOUS)
        # Swap two equal-length, identically encoded definitions in occupied slots.
        (domain, (mode, value)), _ = self.s.receiver.slots[0]
        slot = next(i for i, ((_, (m, v)), _) in self.s.receiver.slots.items()
                    if m == mode and len(v) == len(value) and v != value)
        data[first] = PREVIOUS | slot
        entry = replace(self.entry, packet=dense)
        with self.assertRaisesRegex(ValueError, 'receiver cold bytes'):
            self.check(replace(sent, packet=pack(data)), entry, self.ref, self.calls)
        self.assertEqual(self.s.receiver.epoch[0], prior)
        self.s.retire(self.check(sent, entry, self.ref, self.calls))
        self.s = Replay(slots=2, geometry_slots=1)
        self.s.begin(self.cold)
        sent = self.s.send()
        self.assertGreater(sent.counts['evicted_slots'], 0)
        checked = self.check(sent, self.entry, self.ref, self.calls)
        self.assertEqual(checked.evictions, len(self.calls)-1)
        self.s.retire(checked)
        self.assertEqual(len(self.s.receiver.slots), 2)
        self.assertEqual(len(self.s.edges), 1)

    def test_all_archived_windows_and_denied_suffix(self):
        rows = study()
        self.assertEqual(as_csv(rows).encode(), (ROOT/'seed_retained_replay.csv').read_bytes())
        totals = sum((Counter({k:v for k,v in r.items() if isinstance(v, int)}) for r in rows), Counter())
        for k, v in dict(cold_bytes=651756, retained_bytes=635760, definition_hits=1316,
                         definition_evictions=9266, proposed=7729, retired=7471, discarded=258,
                         geometry_hits=1, retiring_calls=3397, journal_events=91858,
                         scalar_tail_rows=14645).items():
            self.assertEqual(totals[k], v, k)
        denied, = [r for r in rows if r['discarded']]
        self.assertEqual((denied['window'], denied['retired'], denied['readonly_calls'], denied['retiring_calls']),
                         (4956, 222, 77, 75))


if __name__ == '__main__':
    unittest.main()
