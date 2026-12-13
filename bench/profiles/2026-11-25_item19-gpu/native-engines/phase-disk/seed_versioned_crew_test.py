# SPDX-License-Identifier: AGPL-3.0-or-later
"""Replay the saved fixed-worker video evidence without starting the router or KiCad."""
import csv
import hashlib
import io
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
from zipfile import ZipFile

import seed_versioned_crew as source
import seed_versioned_crew_verify as verify

HERE = Path(__file__).resolve().parent
MAC = HERE / 'seed_versioned_crew_mac.zip'
SOURCE = HERE / 'seed_versioned_crew_source.zip'


def digest(data):
    return hashlib.sha256(data).hexdigest()


class Evidence(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = TemporaryDirectory()
        cls.addClassCleanup(cls.temp.cleanup)
        cls.root = Path(cls.temp.name)
        with ZipFile(MAC) as z:
            cls.manifest = json.loads(z.read('sha256.json'))
            for name, pin in cls.manifest.items():
                if digest(z.read(name)) != pin:
                    raise ValueError(name)
            z.extractall(cls.root)
        cls.windows = verify.clocks(cls.root)
        cls.scalar = json.loads((cls.root / 'scalar/video.json').read_bytes())

    def test_source_reconstruction(self):
        self.assertEqual(digest(SOURCE.read_bytes()),
                         'c2c5b80039306317906a87563f92cf4899df99723ef57e226caa4aadc8167f66')
        with ZipFile(SOURCE) as z, TemporaryDirectory() as tmp:
            manifest = json.loads(z.read('source-pins.json'))
            self.assertEqual(z.read('source-pins.json'), (self.root / 'source-pins.json').read_bytes())
            self.assertEqual(len(manifest), 44)
            for name in ('seed_versioned_crew.py','seed_versioned_crew.patch'):
                self.assertEqual(z.read(name), (HERE / name).read_bytes())
            original = z.read('original/demand-source.zip')
            self.assertEqual(digest(original), '950974c19e1d4bea2f395ab20a91afa95cd4ed6d05c479a98df917dc58675ffb')
            with ZipFile(io.BytesIO(original)) as base:
                base.extractall(tmp)
            source.patch(Path(tmp))
            for name, pin in manifest.items():
                with self.subTest(name=name):
                    self.assertEqual(digest(z.read('source/' + name)), pin)
                    self.assertEqual((Path(tmp) / name).read_bytes(), z.read('source/' + name))

    def test_saved_runs_and_imports(self):
        golden = json.loads((self.root / 'scalar/import.json').read_bytes())
        self.assertEqual((golden['score']['routed'], golden['score']['connections'], golden['new_violations']),
                         (1347,1458,0))
        for dist in (2,14):
            arm = self.root / f'd{dist}'
            with self.subTest(distance=dist):
                receipt = json.loads((arm / 'import.json').read_bytes())
                self.assertEqual(receipt.pop('kicad'), '10.0.8')
                self.assertEqual(receipt.pop('before')['matches'], [])
                self.assertEqual(receipt, golden)
                settings = json.loads((arm / 'settings.json').read_bytes())
                self.assertEqual(settings['env'], {'HR_GPU_ENGINE':'cpu', 'HR_CREW_ISSUE_DISTANCE':str(dist)})
                self.assertEqual(settings['binary'], 'a709256ebb20403f7a59cb4adbb0452f65b928aad1c01d644bc9decc4554085d')
                self.assertEqual(settings['source'], digest(SOURCE.read_bytes()))
                self.assertEqual(json.loads((arm / 'process.json').read_bytes())['returncode'], 2)
                summary = verify.arm_check(self.root, dist, self.scalar, self.windows)
                self.assertEqual(json.loads(json.dumps(summary)), json.loads((arm / 'summary.json').read_bytes()))
                for name in ('timeline','issues','calls','windows','units'):
                    key = f'd{dist}/{name}.csv'
                    self.assertEqual(digest((self.root / key).read_bytes()), self.manifest[key])

    def test_selected_window_joins(self):
        with (HERE / 'seed_deep_transfer_windows.csv').open() as f:
            selected = {int(r['ordinal']) for r in csv.DictReader(f) if r['family']=='second chance'}
        for dist, expected in ((2,[20101]), (14,[20101,20814])):
            arm = self.root / f'd{dist}'
            with (arm/'windows.csv').open() as f, (arm/'issues.csv').open() as g:
                windows = [r for r in csv.DictReader(f) if int(r['window']) in selected]
                issues = {r['id']:r for r in csv.DictReader(g)}
            joined = [r for r in windows if r['issue'] in issues]
            self.assertEqual((len(windows),len(joined)), (222,202))
            self.assertEqual([int(r['window']) for r in joined if issues[r['issue']]['state']=='2'], expected)

    def test_same_ordered_work(self):
        # The worker's issue IDs and clock readings depend on the scheduling distance.
        for name, ignored in (('units', 'entered_ns'), ('calls', 'replay_ns'), ('windows', 'issue')):
            rows = []
            for arm in ('d2','d14'):
                with (self.root/arm/f'{name}.csv').open() as f:
                    rows.append([{k:v for k,v in r.items() if k != ignored} for r in csv.DictReader(f)])
            self.assertEqual(*rows, name)

    def test_trial_directory_and_page_status(self):
        with TemporaryDirectory() as tmp:
            trial = Path(tmp) / 'r1-d2'
            trial.mkdir()
            mac = self.root / 'd2'
            for name in ('video.log', 'video.ses'):
                (trial/name).write_bytes((mac/name).read_bytes())
            report = json.loads((mac/'video.json').read_bytes())
            report['large_pages']['status'] = 'ok'
            (trial/'video.json').write_text(json.dumps(report))
            with self.assertRaisesRegex(ValueError, 'large page status'):
                verify.arm_check(self.root, 2, self.scalar, self.windows, arm_dir=trial)
            summary = verify.arm_check(self.root, 2, self.scalar, self.windows, arm_dir=trial, page_status='ok')
            self.assertEqual(summary['actual_units'], 223)
            self.assertTrue((trial/'timeline.csv').is_file())

    def test_reject_corrupted_evidence(self):
        for fault, message in (('missing unit','223 scalar units'), ('call order','ordered replay stream'),
                               ('window gap','call order'),
                               ('bad snapshot','snapshot'), ('discard state','discard')):
            issues, units, calls = verify.stream(self.root/'d2/video.log')
            if fault == 'missing unit':
                units.pop()
            elif fault == 'call order':
                calls[0], calls[1] = calls[1], calls[0]
            elif fault == 'window gap':
                calls[0]['first'] += 1
            elif fault == 'bad snapshot':
                issues[0]['sync_revision'] = -1
            else:
                row = next(i for i in issues if i['discard_state']==0 and i['discard_ns']<i['dequeue_ns'])
                row['discard_state'] = 2
            with self.subTest(fault=fault), patch.object(verify, 'stream', return_value=(issues,units,calls)):
                with self.assertRaisesRegex(ValueError, message):
                    verify.arm_check(self.root, 2, self.scalar, self.windows)

    def test_coincident_clock_ticks(self):
        row = dict(issue_ns=1, dequeue_ns=3, done_ns=3, demand_ns=3)
        for state in (0,1,2):
            verify.check_sample(row, 'demand', state)


if __name__ == '__main__':
    unittest.main()
