# SPDX-License-Identifier: AGPL-3.0-or-later
from collections import defaultdict
from hashlib import sha256
import csv
import io
import json
from pathlib import Path
from statistics import median
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from direct_refill_evidence import ROOT
from test_backward_global import logical_report, session_hash


class ViaLaneTimings(unittest.TestCase):
    def test_each_timed_route_and_reported_range(self):
        with (ZipFile(ROOT/'studypc-via-lanes-all-board-timings.zip') as run,
              ZipFile(ROOT/'studypc-via-lanes-checks.zip') as checks, TemporaryDirectory() as tmp):
            pins = json.loads(run.read('archive-sha256.json'))
            self.assertCountEqual(run.namelist(), [*pins, 'archive-sha256.json'])
            for name, digest in pins.items():
                self.assertEqual(sha256(run.read(name)).hexdigest(), digest, name)
            imported = json.loads(checks.read('imports/checked.json'))
            self.assertEqual(imported['kicad'], '10.0.8')
            references = {v['board']: v for v in imported['boards']}
            self.assertEqual(len(references), 29)
            results = json.loads(run.read('trial-results.json'))
            journal = list(map(json.loads, run.read('timings/runs.jsonl').splitlines()))
            settings = json.loads(run.read('timings/settings.json'))
            self.assertEqual(settings['engine'], 'hip')
            self.assertEqual(list(settings['boards']), list(references))
            groups = defaultdict(list)
            self.assertEqual(len(journal), 348)
            for record, result in zip(journal, results['trials'], strict=True):
                b, rnd, mode = (record[k] for k in ('board', 'round', 'mode'))
                stem = f'timings/{b}-{rnd}-{mode}'
                self.assertEqual((b, rnd, mode), tuple(result[k] for k in ('board', 'round', 'mode')))
                report = json.loads(run.read(stem+'.json'))
                reference = json.loads(checks.read(f'checks/{b}-0-hip.json'))
                self.assertEqual(logical_report(report), logical_report(reference))
                ses = Path(tmp)/'trial.ses'
                ses.write_bytes(run.read(stem+'.ses'))
                self.assertEqual(session_hash(ses), references[b]['session'])
                self.assertEqual(references[b]['new_violations'], 0)
                self.assertEqual(record['large_pages'], 'ok')
                self.assertEqual(record['dsn_sha256'], references[b]['dsn_sha256'])
                log = run.read(stem+'.log').decode().splitlines()
                self.assertEqual([s for s in log if s.startswith('HyperRoute GPU ')],
                                 ['HyperRoute GPU hip on AMD Radeon RX 9070 XT'] if mode.endswith('hip') else [])
                neg = sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
                chance, = [p['seconds'] for p in report['phases'] if p['phase'] == 'second chance']
                clocks = dict(negotiation_s=neg, second_chance_s=chance, combined_s=neg+chance, wall_s=record['wall_s'])
                for k,v in clocks.items():
                    self.assertEqual(result[k],v)
                groups[b,mode].append((rnd, clocks))
            for group in results['groups']:
                samples = groups.pop((group['board'],group['mode']))
                self.assertEqual([r for r,_ in samples],[1,2,3])
                for metric in samples[0][1]:
                    values = [v[metric] for _,v in samples]
                    self.assertEqual(group[metric],dict(median=median(values),minimum=min(values),maximum=max(values)))
            self.assertFalse(groups)
            self.assertEqual(sum(not v['jobs'] for v in map(json.loads, run.read('host-guard.jsonl').splitlines())), 377)
            raw = run.read('timings/runs.jsonl')
            recovery = json.loads(run.read('resume-v1/verified.json'))
            self.assertEqual(recovery['rows'], 132)
            self.assertEqual(sha256(b''.join(raw.splitlines(keepends=True)[:132])).hexdigest(),
                             recovery['journal_sha256'])
            self.assertEqual(sha256(run.read('timings/settings.json')).hexdigest(), recovery['settings_sha256'])
            survey = json.loads(run.read('host-summary.json'))
            affected = set(survey['overlapping_router_sessions'])
            self.assertIn('timings/ulx3s-2-cpu.ses', affected)
            observations = list(csv.DictReader(io.StringIO(run.read('trial-observations.csv').decode())))
            self.assertEqual(len(observations), 348)
            contaminated = set()
            for row,record in zip(observations,journal,strict=True):
                self.assertEqual((row['board'], int(row['round']), row['mode']),
                                 (record['board'], record['round'], record['mode']))
                self.assertEqual(row['journal_sha256'], sha256(raw).hexdigest())
                self.assertIn(row['status'], ('clean','overlap','unknown'))
                if row['status'] == 'overlap':
                    contaminated.add(f"timings/{row['board']}-{row['round']}-{row['mode']}.ses")
            self.assertSetEqual(contaminated,affected)
            verdicts = json.loads(run.read('ranges.json'))
            for board,engine in survey['unresolved_comparisons']:
                for per_board in verdicts[engine].values():
                    self.assertEqual(per_board[board], 'host overlap; unresolved')
