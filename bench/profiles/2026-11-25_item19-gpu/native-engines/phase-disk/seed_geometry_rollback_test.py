# SPDX-License-Identifier: AGPL-3.0-or-later
from dataclasses import replace
import unittest

from seed_geometry_rollback import Entry, Reference, ROOT, as_csv, from_log, inspect, study, verify
from seed_rollback import HEADER, NEAR, REKEY, archived, key


class GeometryRollback(unittest.TestCase):
    def fixture(self):
        # Three full rows, including a row with no geometry but nonzero via work.
        rows = tuple((node, 100, 0, 1, 1, 7, 0) for node in (4, 5, 6))
        entry = Entry(b'input', 21, 5, rows, ((), (), ()), (1, 7, 0), 0)
        edges = {21: ((4, 0, 1, 1),), 22: ((5, 0, 0, 1), (5, 1, 0, 0), (5, 2, 1, 1))}
        return entry, Reference(rows, entry.probes, edges, None)

    def test_only_read_through_first_denial(self):
        e, ref = self.fixture()
        calls = [(21, 4, 0, 1, 1), (22, 5, 0, 0, 1), (22, 5, 1, 0, 0)]
        decision, _ = from_log(e, calls, 0)
        self.assertEqual(HEADER.unpack_from(decision.certificate), (1, NEAR, 1, key(e.rows[1])))
        journal = verify(e, ref, decision, e.packet, e.epoch, e.start)
        self.assertEqual(journal.edges, (ref.edges[21],))
        self.assertEqual(journal.rows, e.rows[:1])
        with self.assertRaisesRegex(ValueError, 'checked scalar transcript'):
            verify(e, ref, replace(decision, calls=decision.calls[:-1]), e.packet, e.epoch, e.start)

    def test_rekey_precedes_requests_and_even_empty_masks(self):
        e, ref = self.fixture()
        for boundary in (21, 22, 23):
            events = {p: tuple((*v[:-1], 1) for v in calls) for p, calls in ref.edges.items()}
            r = replace(ref, rekey_before=boundary, edges=events)

            def lookup(at, node, d):
                self.assertLess(at, boundary)
                return events[at][d][2:]

            decision = inspect(e, lookup, boundary)
            n = boundary-e.start
            self.assertEqual(HEADER.unpack_from(decision.certificate), (n, REKEY, 255, key(e.rows[n])))
            out = verify(e, r, decision, e.packet, e.epoch, e.start)
            self.assertEqual(out.rows, e.rows[:n])

    def test_all_pass_requires_full_scalar_effects_even_with_no_requests(self):
        e, ref = self.fixture()
        e = replace(e, masks=(1, 0, 0))
        ref = replace(ref, edges={21: ref.edges[21]})
        decision, _ = from_log(e, [(21, 4, 0, 1, 1)], 0)
        out = verify(e, ref, decision, e.packet, e.epoch, e.start)
        self.assertEqual(out.rows, e.rows)
        self.assertEqual(sum(1 for v in out.writes() if v[0] == 'via'), 3)
        for invalid in (replace(ref, edges={}), replace(ref, edges={21: ((4, 0, 0, 1),)}),
                        replace(ref, rekey_before=23), replace(ref, probes=((), (), (5,)))):
            with self.assertRaises(ValueError):
                verify(e, invalid, decision, e.packet, e.epoch, e.start)
        with self.assertRaisesRegex(ValueError, 'stale command'):
            verify(e, ref, decision, e.packet, e.epoch+1, e.start)

    def test_real_denial_certificate_and_journal(self):
        e, ref, cert, old = archived(True)
        calls = [(at, *v) for at in range(1, 224) for v in ref.edges.get(at, ())]
        decision, _ = from_log(e, calls, 37)
        self.assertEqual(cert, decision.certificate)
        self.assertEqual(old, verify(e, ref, decision, e.packet, e.epoch, e.start))

    def test_packed_sample(self):
        rows = study()
        self.assertEqual(as_csv(rows), (ROOT/'seed_geometry_rollback.csv').read_text())
        def total(field):
            return sum(row[field] for row in rows)
        self.assertEqual((len(rows), total('proposed'), total('retired'), total('journal_events')),
                         (24, 7729, 7471, 91858))
        self.assertEqual((total('readonly_checks'), total('skipped_requests'), total('cut_checks')),
                         (3399, 58, 2))
        self.assertEqual([r['window'] for r in rows if r['cache37_hits']], [20830])
        self.assertEqual(total('cache37_hits'), 1)
        self.assertEqual((total('retired_terminal'), total('retired_near')), (389, 3008))


if __name__ == '__main__':
    unittest.main()
