# SPDX-License-Identifier: AGPL-3.0-or-later
"""Reopen the Radeon first-seed qualification using the independent scalar and portable captures."""
import csv
from hashlib import sha256
from io import BytesIO
import json
from pathlib import Path, PureWindowsPath
import tarfile
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from direct_refill_evidence import ROOT
from handoff_budget import source_windows
from mode_coverage import checked_windows
from seed_edge_evidence import study
from seed_native_envelope import report as write_envelopes
from test_backward_global import logical_report, session_hash


class StudyPCSeedEdge(unittest.TestCase):
    def test_windows_build_and_settings_pins(self):
        with ZipFile(ROOT / 'studypc-seed-edge-demand.zip') as native:
            packet = native.read('candidate.tar.gz')
            self.assertEqual(sha256(packet).hexdigest(),
                             'ad9b392c6606b3e43cbdf5fa394c29bbbe8045a258e2a5158be332e8295cdbcf')
            pins = native.read('source-pins.json')
            self.assertEqual(sha256(pins).hexdigest(),
                             '10e6b039d6551e4130267dd6dd0dd31a5f26679e838c10387ed4718bb6a7d4a1')
            with tarfile.open(fileobj=BytesIO(packet)) as sources:
                self.assertEqual(sources.extractfile('source-pins.json').read(), pins)
                for row in json.loads(pins):
                    path = row['Path']
                    if not path.startswith('../'):
                        self.assertEqual(sha256(sources.extractfile(path).read()).hexdigest(),
                                         row['Hash'].lower(), path)
            images = {PureWindowsPath(row['Path']).name: row['Hash'].lower()
                      for row in json.loads(native.read('image-pins.json'))}
            for name in ('hyperroute.exe', 'hr_prefix_hip.dll'):
                self.assertEqual(sha256(native.read('image/' + name)).hexdigest(), images[name])
            settings = json.loads(native.read('checks/settings.json'))
            self.assertEqual((settings['router'], settings['module'], settings['mode'], settings['boards']),
                             (images['hyperroute.exe'], images['hr_gpu_hip.dll'], 'hip', ['video']))

    def test_release_proof_and_complete_route(self):
        with (ZipFile(ROOT / 'studypc-seed-edge-demand.zip') as native,
              ZipFile(ROOT / 'studypc-via-lanes-all-board-timings.zip') as release,
              ZipFile(ROOT / 'm5-seed-edge-demand.zip') as oracle,
              TemporaryDirectory() as tmp):
            pins = json.loads(native.read('archive-sha256.json'))
            self.assertCountEqual(native.namelist(), [*pins, 'archive-sha256.json'])
            for name, digest in pins.items():
                self.assertEqual(sha256(native.read(name)).hexdigest(), digest, name)
            proof = json.loads(native.read('release-proof.json'))
            for name in ('timings/runs.jsonl', 'timings/settings.json'):
                self.assertEqual(proof['files'][name], sha256(release.read(name)).hexdigest())
            original = json.loads(oracle.read('scalar/import.json'))
            self.assertEqual(original.pop('kicad'), '10.0.8')
            self.assertEqual(json.loads(native.read('imports/checked.json')),
                             dict(kicad='10.0.8', boards=[original], matched_scalar=True))
            session = Path(tmp) / 'video.ses'
            session.write_bytes(native.read('checks/video-0-hip.ses'))
            self.assertEqual(session_hash(session), original['session'])
            report = json.loads(native.read('checks/video-0-hip.json'))
            self.assertEqual(logical_report(report), logical_report(json.loads(oracle.read('scalar/checks/video.json'))))
            log = native.read('checks/video-0-hip.log').decode().splitlines()
            self.assertEqual(log.count('hr_prefix_device AMD Radeon RX 9070 XT gfx1201'), 1)
            self.assertEqual(list(checked_windows(log, source_windows()[0])), window_modes())
            route = json.loads(native.read('route.json'))
            neg = sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
            chance, = [p['seconds'] for p in report['phases'] if p['phase'] == 'second chance']
            process = json.loads(native.read('process.json'))
            self.assertEqual((neg, chance, neg + chance, process['wall_ns'] / 1e9),
                             tuple(route[k] for k in ('negotiation_s', 'second_chance_s', 'combined_s', 'whole_s')))

    def test_packet_cuts_and_clock_tables(self):
        path = ROOT / 'studypc-seed-edge-demand.zip'
        with ZipFile(path) as native, ZipFile(ROOT / 'm5-seed-edge-demand.zip') as portable:
            def payload(name):
                if name == 'full/checks/video.log':
                    return native.read('checks/video-0-hip.log')
                if name.startswith('full/'):
                    data = native.read(name.removeprefix('full/'))
                    self.assertEqual(data, portable.read(name), name)
                    return data
                return portable.read(name)

            rows = [row for row in study(payload) if row['arm'] == 'full']
            saved = list(csv.DictReader(native.read('entries.csv').decode().splitlines()))
            self.assertEqual(len(rows), 24)
            for measured, filed in zip(rows, saved, strict=True):
                self.assertEqual({k: str(v) for k, v in measured.items()}, {k: filed[k] for k in measured})
            denied, = [r for r in rows if r['discarded']]
            self.assertEqual((denied['window'], denied['committed'], denied['discarded']), (4956, 222, 258))
        with TemporaryDirectory() as tmp:
            write_envelopes(path, Path(tmp))
            for kind in ('entries', 'constraints', 'route'):
                name = f'seed_native_envelope_{kind}.csv'
                self.assertEqual((Path(tmp) / name).read_bytes(), (ROOT / name).read_bytes(), name)


if __name__ == '__main__':
    unittest.main()
