# SPDX-License-Identifier: AGPL-3.0-or-later
import json
import struct
import unittest
from zipfile import ZipFile

from corner_batch_bound import as_csv
from field_arena_evidence import ROOT, PREVIOUS, cold_controls, study


class FieldArena(unittest.TestCase):
    def test_actual_packets_and_cold_controls(self):
        with ZipFile(ROOT/'m4-field-arena.zip') as run:
            self.assertEqual(cold_controls(),json.loads(run.read('cold-controls.json')))
            rows = study(run.read)
            self.assertEqual(as_csv(rows),run.read('field-arena-runs.csv').decode())
            self.assertEqual(as_csv(rows),(ROOT/'field-arena-runs.csv').read_text())
            self.assertEqual(len(rows),24)
            self.assertTrue(any(r['epoch']>0 for r in rows))
            self.assertTrue(any(r['cross_phase_savings_bytes'] for r in rows))
            for r in rows:
                self.assertLessEqual(r['wire_bytes'],r['cold_bytes'])
                self.assertLessEqual(r['unbounded_wire_bytes'],r['wire_bytes'])
            # Only definitions introduced on an earlier epoch can cost extra.
            self.assertTrue(all(r['unbounded_wire_bytes']==r['wire_bytes'] for r in rows if r['epoch']==0))
            self.assertEqual(sum(r['new_definition_bytes'] - (r['wire_bytes']-r['unbounded_wire_bytes'])
                                 for r in rows), rows[-1]['unbounded_dictionary_bytes'])

    def test_reference_to_an_absent_retained_field(self):
        with ZipFile(ROOT/'m4-field-arena.zip') as run:
            def corrupt(name):
                data = run.read(name)
                if name=='tiles-2592-0.wire':
                    packet = bytearray(data)
                    _,_,prefix,tail = struct.unpack_from('<4I',packet)
                    halos, = struct.unpack_from('<I',packet,4*(4+12))
                    for i in range(4+prefix+2*halos,tail):
                        ref, = struct.unpack_from('<I',packet,4*i)
                        if ref & PREVIOUS:
                            struct.pack_into('<I',packet,4*i,ref | (PREVIOUS-1))
                            return bytes(packet)
                    self.fail('expected a cross-window reference')
                return data
            with self.assertRaisesRegex(ValueError,'undefined retained field'):
                study(corrupt)
