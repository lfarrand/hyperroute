# SPDX-License-Identifier: AGPL-3.0-or-later
from dataclasses import replace
from pathlib import Path
import struct
import unittest

from corner_batch_bound import as_csv
from seed_rollback import HEADER, NEAR, REKEY, TERMINAL, archived, issue, key, replay, study


class RollbackTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.real = archived(True)
        cls.forced = archived(False)

    def verify(self, cert, entry, ref):
        return replay(cert, entry, ref, entry.packet, entry.epoch, entry.start)

    def test_actual_cut_and_scalar_write_journal(self):
        e, ref, cert, out = self.real
        self.assertEqual(HEADER.unpack_from(cert), (222, NEAR, 1, key(ref.rows[222])))
        self.assertEqual(e.rows[222][0], 3313344)
        self.assertEqual(e.rows[222][2], 1)
        self.assertEqual(ref.rows[222][2], 0)
        expected = []
        for i in range(222):
            row = ref.rows[i]
            expected.append(('expand', row[1] << 32 | row[0]))
            expected.extend(('geometry', *v) for v in ref.edges.get(i+1, ()))
            expected.extend(('heuristic', n) for n in ref.probes[i])
            for dest, prio, g, parent, gen, flags in zip(*(row[j::6] for j in range(7, 13)), strict=True):
                expected.extend([('label', dest, g, parent, gen, flags), ('push', prio << 32 | dest)])
            expected += [('via', row[3], row[4]), ('site', row[0], row[5], row[6])]
        self.assertEqual(list(out.writes()), expected)
        self.assertEqual(len(e.rows)-len(out.rows), 258)
        self.assertEqual(len(expected), 3438)

    def test_first_and_last_denial(self):
        e, ref, _, _ = self.real
        for kept, cause in ((0, TERMINAL), (221, NEAR)):
            with self.subTest(kept=kept):
                at = kept + 1
                # A genuine prefix whose last row requests an edge. Flip its first
                # scalar answer; the specimen ends here for the last-row case.
                n = at if kept else len(e.rows)
                sample = replace(e, rows=e.rows[:n], probes=e.probes[:n], masks=e.masks[:n])
                events = dict(ref.edges)
                node, direction, terminal, _ = events[at][0]
                events[at] = [(node, direction, terminal, 0), *events[at][1:]]
                observed = [(j, *edge) for j in range(1, at) for edge in events.get(j, ())]
                observed.append((at, *events[at][0]))
                cert = issue(sample, observed)
                out = self.verify(cert, sample, replace(ref, edges=events))
                self.assertEqual(HEADER.unpack_from(cert), (kept, cause, direction, key(e.rows[kept])))
                self.assertEqual(out.rows, ref.rows[:kept])
                self.assertEqual(out.probes, ref.probes[:kept])
                self.assertEqual(sum(map(len, out.edges)), len(observed)-1)
                self.assertEqual(n-len(out.rows), 1 if kept else 480)

    def test_forced_rekey_and_rekey_before_any_retirement(self):
        e, ref, cert, out = self.forced
        self.assertEqual(HEADER.unpack_from(cert), (2, REKEY, 255, key(ref.rows[2])))
        self.assertEqual((out.rows, out.probes), (ref.rows[:2], ref.probes[:2]))
        self.assertEqual(len(e.rows)-len(out.rows), 341)
        earlier = replace(ref, rekey_before=e.start)
        with self.assertRaisesRegex(ValueError, 'certificate differs'):
            self.verify(cert, e, earlier)
        new = issue(e, [], e.start)
        self.assertEqual(list(self.verify(new, e, earlier).writes()), [])
        row = e.rows[2]
        changed = replace(e, rows=(*e.rows[:2], (row[0], row[1]+1, *row[2:]), *e.rows[3:]))
        with self.assertRaisesRegex(ValueError, 'old-stage boundary key'):
            self.verify(issue(changed, [], e.start+2), changed, ref)

    def test_stale_generation_epoch_and_cursor(self):
        e, ref, cert, _ = self.real
        packet = bytearray(e.packet)
        struct.pack_into('<I', packet, 28, 4958)
        for live in ((packet, e.epoch, e.start), (e.packet, e.epoch+1, e.start),
                     (e.packet, e.epoch, e.start+1)):
            with self.assertRaisesRegex(ValueError, 'stale command'):
                replay(cert, e, ref, *live)

    def test_corruption_and_independent_replay(self):
        e, ref, cert, _ = self.real
        for i in range(len(cert)):
            with self.subTest(byte=i), self.assertRaises(ValueError):
                self.verify(cert[:i]+bytes([cert[i]^1])+cert[i+1:], e, ref)
        # Simulate a producer recomputing its hash after corrupting data.
        checked = [(i, *v) for i in range(1, 224) for v in ref.edges.get(i, ())]
        for at, field in ((0, 1), (222, 1), (17, 3), (17, 5), (0, 9)):
            rows = list(e.rows)
            r = list(rows[at])
            r[field] ^= 1
            rows[at] = tuple(r)
            bad = replace(e, rows=tuple(rows))
            with self.subTest(at=at, field=field), self.assertRaises(ValueError):
                self.verify(issue(bad, checked), bad, ref)
        for at in (0, 221, 222):
            masks = list(e.masks)
            masks[at] ^= 2 if at == 222 else 1
            bad = replace(e, masks=tuple(masks))
            with self.subTest(mask=at), self.assertRaises(ValueError):
                self.verify(issue(bad, checked), bad, ref)
        bad = replace(e, probes=((), *e.probes[1:]))
        with self.assertRaisesRegex(ValueError, 'probe differs'):
            self.verify(issue(bad, checked), bad, ref)
        # Even an otherwise unexamined suffix mask is bound to the original command.
        bad = replace(e, masks=(*e.masks[:-1], e.masks[-1] ^ 1))
        with self.assertRaisesRegex(ValueError, 'certificate differs'):
            self.verify(cert, bad, ref)
        # Changing a passing near edge into a passing terminal edge changes the
        # scalar callback, even though the permit bit and retired length agree.
        events = dict(ref.edges)
        node, d, kind, ok = events[1][0]
        events[1] = [(node, d, 1-kind, ok), *events[1][1:]]
        with self.assertRaisesRegex(ValueError, 'certificate differs'):
            self.verify(cert, e, replace(ref, edges=events))

    def test_published_bytes(self):
        self.assertEqual(as_csv(study()), Path(__file__).with_name('seed_rollback.csv').read_text())
