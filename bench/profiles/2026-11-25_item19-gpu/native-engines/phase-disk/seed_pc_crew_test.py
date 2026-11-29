# SPDX-License-Identifier: AGPL-3.0-or-later
"""Offline tests of task costs, ordered scalar windows and StudyPC raw evidence."""
import csv
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from datetime import datetime
from seed_pc_crew_analysis import HERE, analyze, attribute_overlap, intervals, join, read, report_diff, scalar_reference


class CrewStudy(unittest.TestCase):
    def test_signed_costs_and_missing_events(self):
        keys = ('issue','dequeue','sync','sync_end','start','finish','done','demand','accept','discard')
        queued = {k+'_ns':v for k,v in zip(keys, (1,5,6,8,9,20,21,2,23,-1))}
        costs = intervals(queued)
        self.assertEqual(costs['lead_ns'],1)
        self.assertEqual(costs['ready_margin_ns'],-19)
        self.assertEqual(costs['worker_ns'],11)
        self.assertIsNone(costs['discard_to_done_ns'])
        queued['demand_ns'] = -1
        self.assertIsNone(intervals(queued)['lead_ns'])

    def test_report_diff_includes_fields_missing_on_one_side(self):
        self.assertEqual(list(report_diff({'rows':[{'work':0}]},{'rows':[{'work':2}],'extra':False})),
                         [dict(path='/extra',scalar=None,trial=False,missing='scalar'),dict(path='/rows/0/work',scalar=0,trial=2)])

    def test_overlap_attribution_preserves_and_flags_foreign_work(self):
        samples = [
            dict(utc='2026-11-28T13:30:10Z', jobs=[dict(pid=100, parent=50, kind='hyperroute.exe', is_owned=True)]),
            dict(utc='2026-11-28T13:30:20Z', jobs=[dict(pid=100, parent=50, kind='hyperroute.exe', is_owned=True),
                                                   dict(pid=200, parent=99, kind='kicad-cli.exe', is_owned=False)]),
            dict(utc='2026-11-28T13:35:00Z', jobs=[dict(pid=300, parent=99, kind='cmd.exe', is_owned=False)]),
        ]
        ov = attribute_overlap(samples, datetime.fromisoformat('2026-11-28T13:30:00+00:00'),
                               datetime.fromisoformat('2026-11-28T13:31:00+00:00'), 100, 50)
        self.assertEqual(ov, dict(samples=2, foreign_samples=1, contaminated=1,
                                  foreign_pids='200', foreign_kinds='kicad-cli.exe'))

    def test_join_covers_the_scalar_route_and_replayed_windows(self):
        scalar, windows = scalar_reference()
        with TemporaryDirectory() as tmp, ZipFile(HERE/'seed_versioned_crew_mac.zip') as z:
            root = Path(tmp)
            z.extract('scalar/video.ses',root)
            for distance in (2,14):
                arm = root/f'd{distance}'
                for name in ('video.ses','video.json','video.log'):
                    z.extract(f'd{distance}/{name}',root)
                out = root/f'out-{distance}'
                out.mkdir()
                checked = join(root,arm,distance,windows,scalar,read(arm/'video.json'),out,'unsupported')
                self.assertEqual(checked['accepted_expansions'],79468512)
                with (out/'windows.csv').open(newline='') as f:
                    rows = list(csv.DictReader(f))
                self.assertEqual([int(r['window']) for r in rows],list(range(22410)))
                self.assertEqual(sum(r['unit']!='-1' for r in rows),1150)
                self.assertEqual(sum(r['issue']!='-1' for r in rows),1044)

    def test_archive_matches_published_clocks_and_work(self):
        raw = HERE/'studypc-fixed-crew.zip'
        if not raw.exists():
            self.skipTest('StudyPC has not returned the six raw trials')
        with TemporaryDirectory() as tmp:
            out = Path(tmp)/'analysis'
            analyze(raw,out)
            with ZipFile(HERE/'seed_pc_crew_joins.zip') as z:
                actual = {p.relative_to(out).as_posix():p.read_bytes() for p in out.rglob('*') if p.is_file()}
                self.assertEqual(sorted(actual),sorted(z.namelist()))
                for n,data in actual.items():
                    self.assertEqual(z.read(n),data,n)


if __name__=='__main__':
    unittest.main()
