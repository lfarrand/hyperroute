# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
from subprocess import list2cmdline
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import as_csv
from handoff_budget import source_windows
from mode_coverage import checked_windows
from radeon_span_evidence import ROOT, study
from test_backward_global import logical_report, session_hash


class RadeonSpan(unittest.TestCase):
    def test_handoffs_and_transfer_clocks(self):
        for name in ('studypc-span-refill', 'studypc-span-return'):
            with self.subTest(name=name), ZipFile(ROOT/f'{name}.zip') as run:
                self.check_rows(name, run)

    def check_rows(self, name, run):
        rows=study(run.read, packed_return=name=='studypc-span-return')
        self.assertEqual(len(rows),24)
        self.assertEqual(sum(r['committed'] for r in rows),5610)
        self.assertEqual(as_csv(rows),run.read('prefixes.csv').decode())
        self.assertEqual(as_csv(rows),(ROOT/f'{name}-runs.csv').read_text())

    def test_complete_route_and_import(self):
        for name in ('studypc-span-refill', 'studypc-span-return'):
            with self.subTest(name=name), ZipFile(ROOT/f'{name}.zip') as run:
                self.check_route(run)

    def check_route(self, run):
        with (ZipFile(ROOT/'studypc-live-queue-prefix.zip') as previous,
              TemporaryDirectory() as tmp):
            pins=json.loads(run.read('archive-sha256.json'))
            self.assertCountEqual(run.namelist(),[*pins,'archive-sha256.json'])
            for n,h in pins.items():
                self.assertEqual(sha256(run.read(n)).hexdigest(),h,n)
            meta=json.loads(run.read('checks/settings.json'))
            self.assertEqual(meta['router'],pins['image/hyperroute.exe'])
            self.assertEqual(meta['module'],json.loads(previous.read('checks/settings.json'))['module'])
            log=run.read('checks/video-0-hip.log').decode().splitlines()
            self.assertEqual(list(checked_windows(log,source_windows()[0])),window_modes())
            for n in ('imports/video.json','imports/checked.json'):
                self.assertEqual(json.loads(run.read(n)),json.loads(previous.read(n)))
            f=Path(tmp)/'video.ses'
            f.write_bytes(run.read('checks/video-0-hip.ses'))
            self.assertEqual(session_hash(f),json.loads(run.read('imports/video.json'))['session'])
            scalar=Path(tmp)/'scalar.ses'
            scalar.write_bytes(previous.read('cpu-checks/video-0-hip.ses'))
            self.assertEqual(session_hash(f),session_hash(scalar))
            report=json.loads(run.read('checks/video-0-hip.json'))
            self.assertEqual(logical_report(report),logical_report(json.loads(previous.read('cpu-checks/video-0-hip.json'))))
            n=sum(p['seconds'] for p in report['phases'] if p['phase'].startswith('negotiate '))
            c,=[p['seconds'] for p in report['phases'] if p['phase']=='second chance']
            self.assertEqual(json.loads(run.read('route.json')),dict(negotiation_s=n,second_chance_s=c,
                combined_s=n+c,router_s=report['seconds'],whole_s=json.loads(run.read('process.json'))['wall_ns']/1e9))

    def test_sampled_router_and_parent_chain(self):
        with ZipFile(ROOT/'studypc-span-return.zip') as run:
            observations=[json.loads(line) for line in run.read('live-processes.jsonl').splitlines()]
            owner=int(run.read('work.pid'))
            command=list2cmdline(json.loads(run.read('process.json'))['command'])
            preflight=json.loads(run.read('preflight-hosts.jsonl').splitlines()[-1])
            self.assertEqual(preflight['jobs'],[])
            self.assertEqual(preflight['existing'],[])
            pids=set()
            for sample in observations:
                if sample['owner']!=owner or not sample['alive']:
                    continue
                jobs={job['ProcessId']:job for job in sample['jobs']}
                for job in jobs.values():
                    if job['Name'].lower()!='hyperroute.exe':
                        continue
                    self.assertEqual(job['CommandLine'],command)
                    pids.add(job['ProcessId'])
                    # Each observed router must descend from the recorded wrapper.
                    chain=set()
                    while job['ProcessId']!=owner:
                        self.assertNotIn(job['ProcessId'],chain)
                        chain.add(job['ProcessId'])
                        job=jobs[job['ParentProcessId']]
            self.assertEqual(len(pids),1)
            self.assertTrue(observations[-1]['process'] and observations[-1]['journal'])
