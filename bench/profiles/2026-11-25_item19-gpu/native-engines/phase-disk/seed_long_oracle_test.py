# SPDX-License-Identifier: AGPL-3.0-or-later
import json
import unittest
from zipfile import ZipFile

from seed_long_oracle_verify import ROOT, audit


class ExtendedOracle(unittest.TestCase):
    def test_independent_route_and_every_saved_row(self):
        with ZipFile(ROOT/'seed_long_oracle.zip') as archive:
            summary, journal = audit(archive.read)
            self.assertEqual(summary, json.loads(archive.read('summary.json')))
            self.assertEqual(journal, [json.loads(line) for line in archive.read('rows.jsonl').splitlines()])
        self.assertEqual([(r['extra_rows'], r['extra_offers'], r['extra_probes'], r['near'], r['terminal'])
                          for r in summary['windows']], [(12, 50, 50, 0, 0), (325, 539, 539, 165, 28)])

    def test_corrupt_boundary_evidence(self):
        log_name = 'checks/video.log'
        cases = [
            (b'hr_long_neighbor 20068 1037 1981987 3 1111 576',
             b'hr_long_neighbor 20068 1037 1981987 3 1112 576', 'scalar neighbor walk'),
            (b'hr_long_raw 20830 1350 14063432860968882391',
             b'hr_long_raw 20830 1350 14063434926852196189', 'raw boundary pop'),
        ]
        with ZipFile(ROOT/'seed_long_oracle.zip') as archive:
            log = archive.read(log_name)
            for original, replacement, error in cases:
                with self.subTest(error=error):
                    self.assertEqual(log.count(original), 1)
                    changed = log.replace(original, replacement)
                    with self.assertRaisesRegex(ValueError, error):
                        audit(lambda name: changed if name == log_name else archive.read(name))


if __name__ == '__main__':
    unittest.main()
