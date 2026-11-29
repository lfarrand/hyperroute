# SPDX-License-Identifier: AGPL-3.0-or-later
import gzip
import io
import json
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import unittest

from seed_coupled_long_prefix import ROOT, as_csv, certify, study


class LongPrefix(unittest.TestCase):
    def test_pinned_fixture(self):
        with TemporaryDirectory() as tmp:
            folder = Path(tmp)
            journal = io.StringIO()
            rows = study(folder, journal)
            self.assertEqual(as_csv(rows), (ROOT/'seed_coupled_long_prefix.csv').read_text())
            with gzip.open(ROOT/'seed_coupled_long_prefix_rows.jsonl.gz', 'rt') as saved:
                self.assertEqual(journal.getvalue(), saved.read())
            deltas = [json.loads(line) for line in journal.getvalue().splitlines()]
            self.assertEqual(len(deltas), 3415)
            self.assertEqual(sum(e['row'][2] for e in deltas), 13292)
            for cap in ('0', '-1', '8193', '4294967296', '8x'):
                with self.subTest(cap=cap):
                    cmd = [folder/'fixture', cap, '0', *(['unused']*5)]
                    bad = subprocess.run(cmd, capture_output=True, text=True)
                    self.assertEqual(bad.returncode, 1)
                    self.assertIn('invalid', bad.stderr)

    def test_missing_oracle_leaves_tail_uncertified(self):
        row = (9, 12, 0, 1, 0, 0, 0)
        self.assertEqual(certify([row, row], [(), ()], [0, 255], [row], [()], {}), (1, None))
        with self.assertRaisesRegex(ValueError, 'scalar mismatch'):
            certify([row], [(3,)], [0], [row], [()], {})

    def test_denial_at_last_row_allows_different_offers(self):
        row = (9, 12, 0, 1, 0, 0, 0)
        proposed = (10, 12, 1, 1, 0, 0, 0, 8, 10, 0, 0, 0, 0)
        oracle = [row, (10, 12, 0, 1, 0, 0, 0)]
        calls = {2: [[10, 1, 0, 0]]}
        self.assertEqual(certify([row, proposed], [(), (8,)], [0, 2], oracle, [(), ()], calls),
                         (1, [2, 10, 1, 0, 0]))
        with self.assertRaisesRegex(ValueError, 'denial key'):
            certify([row, row], [(), ()], [0, 2], oracle, [(), ()], calls)
        with self.assertRaisesRegex(ValueError, 'missing denial'):
            certify([row, proposed], [(), (8,)], [0, 0], oracle, [(), ()], calls)


if __name__ == '__main__':
    unittest.main()
