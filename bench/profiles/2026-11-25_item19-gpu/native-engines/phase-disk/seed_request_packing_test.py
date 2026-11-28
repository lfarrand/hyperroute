# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
import struct
import unittest
from zipfile import ZipFile

from corner_batch_bound import as_csv
from seed_request_packing import ROOT, compare, decode, verify_route


def example(masks):
    count = len(masks)
    return struct.pack('<II', count, 5) + bytes(340*count) + bytes(masks) + bytes((-count)%4)


class PackedRequests(unittest.TestCase):
    def test_masks_order_and_tails(self):
        for n in (0, 1, 2, 3, 4, 5, 480):
            masks = ([0, 1, 128, 255, 167]*96)[:n]
            stop, rows, probes, actual = decode(example(masks))
            self.assertEqual((stop, len(rows), len(probes), list(actual)), (5,n,n,masks))

    def test_bad_packet(self):
        raw = example([255])
        for bad in (raw[:-1], raw[:-4], raw+b'\x00'*4, raw[:-1]+b'\x01', example([1]*481),
                    struct.pack('<II', 0, 7), raw[:16]+struct.pack('<I',12)+raw[20:],
                    raw[:300]+struct.pack('<I',12)+raw[304:]):
            with self.subTest(size=len(bad)), self.assertRaises(ValueError):
                decode(bad)

    def test_corrupt_mask_in_rejected_suffix(self):
        with ZipFile(ROOT/'seed_request_packing.zip') as run, ZipFile(ROOT/'m5-seed-edge-demand.zip') as baseline:
            def corrupt(name):
                data = run.read(name)
                if name == 'return-4956-0.bin':
                    data = data[:-1] + bytes([data[-1] ^ 1])
                return data
            with self.assertRaisesRegex(ValueError, 'returned masks'):
                compare(corrupt, baseline.read)

    def test_original_scalar_rows_and_probes(self):
        with ZipFile(ROOT/'m5-cold-seed-tiles.zip') as original, ZipFile(ROOT/'m5-seed-edge-demand.zip') as baseline:
            self.assertEqual(original.read('sample.json'), baseline.read('sample.json'))
            for sample in json.loads(original.read('sample.json')):
                for extension in ('oracle', 'probes'):
                    key = f"scalar/patch-{sample['window']}-0.{extension}"
                    self.assertEqual(original.read(key), baseline.read(key), key)

    def test_archived_route_and_entries(self):
        with ZipFile(ROOT/'seed_request_packing.zip') as run, ZipFile(ROOT/'m5-seed-edge-demand.zip') as baseline:
            pins = json.loads(run.read('archive-sha256.json'))
            self.assertCountEqual(run.namelist(), [*pins,'archive-sha256.json'])
            for name, expected in pins.items():
                self.assertEqual(sha256(run.read(name)).hexdigest(), expected, name)
            settings = json.loads(run.read('settings.json'))
            for name, expected in settings['pins'].items():
                self.assertEqual(pins[name], expected)
            self.assertEqual(settings['reference'],sha256(baseline.read('full/settings.json')).hexdigest())
            rows = compare(run.read, baseline.read)
            self.assertEqual(as_csv(rows), (ROOT/'seed_request_packing.csv').read_text())
            denied, = [r for r in rows if r['denied_edges']]
            self.assertEqual((denied['window'], denied['retired'], denied['proposed'], denied['cut_row_checks']), (4956,222,480,2))
            self.assertEqual(verify_route(run.read,baseline.read), json.loads(run.read('trial.json')))
