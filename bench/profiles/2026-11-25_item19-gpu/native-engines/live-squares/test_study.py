# SPDX-License-Identifier: AGPL-3.0-or-later
import json
from pathlib import Path
import unittest
from zipfile import ZipFile

from study import BUILDS, demands, observations


HERE = Path(__file__).resolve().parent


class TestObservations(unittest.TestCase):
    def setUp(self):
        self.reference = demands(HERE.parent / 'coarse-square-replay' / 'video-squares.zip')
        with ZipFile(HERE / 'm4-live-audit.zip') as archive:
            self.log = archive.read('video.log').decode()
            self.archive = json.loads(archive.read('checked.json'))

    def test_unclocked_evidence(self):
        result = observations(self.log, self.reference, 'audit', clock=False)
        for field in ('builds', 'submissions'):
            self.assertEqual(json.loads(json.dumps(result[field])), self.archive[field])
        self.assertEqual(sum(r['ready'] for r in result['builds'].values()), 156)

    def test_clocked_evidence(self):
        records = self.log.splitlines()
        additions = []
        for line in records:
            f = line.split()
            if f[:1] == ['square_build']:
                additions += [f'square_poll {f[1]} {f[8]} 132', f'square_span {f[1]} 100 200 300']
            if f[:1] == ['square_submit']:
                additions.append(f'square_device {f[1]} {f[2]} 0 0.012 0')
        clocked = '\n'.join(records + additions)
        result = observations(clocked, self.reference, 'audit')
        self.assertEqual(len(result['poll_overhead']), 6)
        self.assertEqual(result['submissions'][161][0]['compute_ms'], 0.012)
        signed = clocked.replace('119 0 0.012 0', '119 0 0.012 -0.0087')
        hip = observations(signed, self.reference, 'audit', engine='hip')
        self.assertEqual(hip['submissions'][161][0]['download_ms'], -0.0087)
        for invalid in (signed.replace('-0.0087', 'nan'), signed.replace('-0.0087', 'inf')):
            with self.assertRaises(ValueError):
                observations(invalid, self.reference, 'audit', engine='hip')
        with self.assertRaises(ValueError):
            observations(signed, self.reference, 'audit', engine='metal')
        for invalid in ('square_device 161 119 0 0.012 0', 'square_poll 161 0 132'):
            with self.assertRaises(ValueError):
                observations(clocked.replace(invalid, ''), self.reference, 'audit')

    def test_audit_rejects_bad_tile_count_and_sequence(self):
        for old, new in [(' 16 103 ', ' 15 104 '), ('8727189489714217707', '0'),
                         (' 0 232 872', ' 0 231 872')]:
            with self.assertRaises(ValueError):
                observations(self.log.replace(old, new), self.reference, 'audit', clock=False)

    def test_control_has_spans_only(self):
        log = '\n'.join(f'square_span {b} 2 4 8' for b in BUILDS)
        self.assertEqual(set(observations(log, self.reference, 'control-1')['spans']), set(BUILDS))
        with self.assertRaises(ValueError):
            observations(log + '\nsquare_submit 161 10 16 2 3 0 9', self.reference, 'control-1')


if __name__ == '__main__':
    unittest.main()
