# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import as_csv
from handoff_budget import source_windows
from mode_coverage import checked_windows
from parent_frontier_evidence import ROOT, study, study_entry, verify_walks
from patch_frontier_evidence import decode_rows, words
from patch_tile_misses import missing_input
from test_backward_global import logical_report, session_hash


class ParentFrontier(unittest.TestCase):
    def test_packets_sessions_reports_and_imports(self):
        with ZipFile(ROOT/'m4-long-patch-prefix.zip') as scalar, TemporaryDirectory() as tmp:
            oracle = Path(tmp)/'oracle.ses'
            oracle.write_bytes(scalar.read('oracle/checks/video-0-metal.ses'))
            for name, verify in [('parent-frontier',study),('parent-entry',study_entry)]:
                with self.subTest(name=name), ZipFile(ROOT/f'm4-{name}.zip') as run:
                    hashes = json.loads(run.read('archive-sha256.json'))
                    self.assertCountEqual(run.namelist(),[*hashes,'archive-sha256.json'])
                    for n,h in hashes.items():
                        self.assertEqual(sha256(run.read(n)).hexdigest(),h,n)
                    rows = verify(run.read)
                    self.assertEqual([r['committed'] for r in rows],[330,373,359])
                    self.assertEqual(as_csv(rows),run.read('prefixes.csv').decode())
                    self.assertEqual(as_csv(rows),(ROOT/f'{name}-runs.csv').read_text())
                    report = json.loads(run.read('live/checks/video-0-metal.json'))
                    self.assertEqual(logical_report(report),logical_report(json.loads(scalar.read('oracle/checks/video-0-metal.json'))))
                    session = Path(tmp)/'candidate.ses'
                    session.write_bytes(run.read('live/checks/video-0-metal.ses'))
                    self.assertEqual(session_hash(session),session_hash(oracle))
                    for f in ('video.json','checked.json'):
                        self.assertEqual(json.loads(run.read('live/imports/'+f)),json.loads(scalar.read('oracle/imports/'+f)))
                    log = run.read('live/checks/video-0-metal.log').decode().splitlines()
                    self.assertEqual(log.count('hr_patch_device Apple M4 Pro'),1)
                    self.assertEqual(list(checked_windows(log,source_windows()[0])),window_modes())
                    settings = json.loads(run.read('live/checks/settings.json'))
                    self.assertEqual(settings['router'],hashes['live/image/hyperroute'])
                    self.assertEqual(settings['module'],hashes['live/image/hr_gpu_metal.so'])
                    n=sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
                    c,=[p['seconds'] for p in report['phases'] if p['phase']=='second chance']
                    whole=json.loads(run.read('process.json'))['wall_ns']/1e9
                    self.assertEqual(json.loads(run.read('route.json')),dict(negotiation_s=n,second_chance_s=c,
                                     combined_s=n+c,router_s=report['seconds'],whole_s=whole))

    def test_missing_walk_and_corrupt_successor(self):
        with ZipFile(ROOT/'m4-parent-frontier.zip') as run, ZipFile(ROOT/'m4-patch-occupancy-halo.zip') as base:
            stem='tiles-20100-0'
            raw=words(base.read(stem+'.bin'))
            rows=decode_rows(words(run.read(stem+'.device'))[2:])
            packet=words(run.read(stem+'.parents'))
            trace=words(run.read(stem+'.walks'))
            with self.assertRaisesRegex(ValueError,'read order'):
                verify_walks(raw,packet,trace[3:],rows)
            with self.assertRaisesRegex(ValueError,'successor'):
                verify_walks(raw,(*packet[:2],0x7ffffffe,*packet[3:]),trace,rows)

    def test_next_spatial_boundaries(self):
        with (ZipFile(ROOT/'m4-patch-frontier.zip') as fixed, ZipFile(ROOT/'m4-long-patch-prefix.zip') as long,
              ZipFile(ROOT/'m4-priority-patch-tiles.zip') as tiles, ZipFile(ROOT/'m4-parent-entry.zip') as run):
            for suffix,expected in [('19950-1',(1276,111)),('20370-0',(889,768))]:
                ref='patch-'+suffix+'.oracle'
                stem='tiles-'+suffix
                miss=missing_input(tiles.read(stem+'.bin'),run.read(stem+'.device'),
                                   fixed.read('capture/'+ref)+long.read(ref))
                self.assertEqual(miss['kind'],'planar neighbour')
                self.assertEqual((miss['missing_x'],miss['missing_y']),expected)
