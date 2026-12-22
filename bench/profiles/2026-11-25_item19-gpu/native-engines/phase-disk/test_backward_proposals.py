# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import io
import json
import struct
from pathlib import Path
import tarfile
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from backward_proposal_evidence import Command, Proposal, ROOT, ranking_work, replay, study
from backward_proposal_study import prepare, prepare_coalescing
from clock_modes import window_modes
from corner_batch_bound import as_csv
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import logical_report, session_hash


class BackwardWaveTests(unittest.TestCase):
    def test_independent_prices_queue_and_batch_boundaries(self):
        with ZipFile(ROOT/"studypc-backward-proposals.zip") as a:
            rows = study(a.read, a.read("checks/video-0-hip.log").decode())
            self.assertEqual(as_csv(rows), a.read("prefixes.csv").decode())
            self.assertEqual(as_csv(rows), (ROOT/"studypc-backward-proposals-runs.csv").read_text())
            self.assertEqual(as_csv(replay(a.read,32,merge=True)), a.read("merged.csv").decode())
            self.assertEqual(as_csv(replay(a.read,8)), a.read("eight.csv").decode())
            self.assertEqual(sum(r["settled"] for r in rows), 512)
            self.assertEqual(sum(r["mutations"] for r in rows), 4637)
            def corrupt(name):
                data = a.read(name)
                if name == "wave-614-part-1.bin":
                    return data[:-1]+bytes([data[-1]^1])
                return data
            with self.assertRaisesRegex(ValueError, "batch ledger"):
                replay(corrupt,32)

    def test_saturated_memo_and_changed_prices_force_a_retry(self):
        cmd = Command.__new__(Command)
        cmd.grid = 2
        cmd.plane = 4
        cmd.c = [0]*28
        cmd.sites = {0: struct.pack("<3I", 1, 65534, 1)}
        cmd.sq = {0: bytes(32)}
        p = Proposal(actions=[(2, 0, 65534), (3, 0, 0x40000000, 1, 1)])
        self.assertEqual(cmd.reconcile(p)[0], 4)
        cmd.sites[0] = struct.pack("<3I", 1, 17, 1)
        p.actions[0] = (2, 0, 17)
        self.assertEqual(cmd.reconcile(p)[:2], (0, [(3, 0, 0x40000000, 1, 0)]))
        cmd.sq[0] = bytes(16)+struct.pack("<4I", 0x40000000, 1, 1, 1)
        self.assertEqual(cmd.reconcile(p)[:2], (0, []))
        p.actions[1] = (3, 0, 0x40000001, 1, 1)
        self.assertEqual(cmd.reconcile(p)[0], 3)

    def test_coalesced_ledger_matches_independent_prediction(self):
        with (ZipFile(ROOT/"studypc-backward-coalesce.zip") as run,
              ZipFile(ROOT/"studypc-backward-proposals.zip") as first):
            rows = study(run.read, run.read("checks/video-0-hip.log").decode(), merge=True)
            self.assertEqual(as_csv(rows), run.read("prefixes.csv").decode())
            self.assertEqual(as_csv(rows), (ROOT/"studypc-backward-coalesce-runs.csv").read_text())
            expected = as_csv(replay(run.read,32,merge=True,device_merge=True))
            self.assertEqual(expected, first.read("merged.csv").decode())

    def test_device_ranking_work(self):
        result = []
        for name, merge in (("backward-proposals",False), ("backward-coalesce",True)):
            with ZipFile(ROOT/f"studypc-{name}.zip") as run:
                rows = study(run.read, run.read("checks/video-0-hip.log").decode(), merge=merge)
                result.extend(ranking_work(run.read, rows))
        self.assertEqual(as_csv(result), (ROOT/"backward-proposal-queue-work.csv").read_text())

    def test_complete_route_fresh_import_and_source(self):
        for name in ("backward-proposals", "backward-coalesce"):
            with self.subTest(candidate=name):
                self.verify_route(name)

    def verify_route(self, name):
        with (ZipFile(ROOT/f"studypc-{name}.zip") as run,
              ZipFile(ROOT/"studypc-split-backward.zip") as previous, TemporaryDirectory() as tmp):
            pins = json.loads(run.read("archive-sha256.json"))
            self.assertCountEqual(run.namelist(), [*pins,"archive-sha256.json"])
            for n, h in pins.items():
                self.assertEqual(sha256(run.read(n)).hexdigest(), h, n)
            tree = Path(tmp)
            (tree/"src").mkdir()
            with (tarfile.open(fileobj=io.BytesIO(previous.read("stage.tar.gz"))) as base,
                  tarfile.open(fileobj=io.BytesIO(run.read("stage.tar.gz"))) as checked):
                for filename in ["backward_kernels.hpp", "radeon_backward.hip"]:
                    (tree/"src"/filename).write_bytes(base.extractfile("source/src/"+filename).read())
                prepare(tree)
                if name == "backward-coalesce":
                    prepare_coalescing(tree)
                for path in (tree/"src").iterdir():
                    self.assertEqual(path.read_bytes(), checked.extractfile("source/src/"+path.name).read())
            log = run.read("checks/video-0-hip.log").decode().splitlines()
            self.assertEqual(list(checked_windows(log, source_windows()[0])), window_modes())
            self.assertEqual(run.read("corners.sha256"), previous.read("corners.sha256"))
            ses = tree/"video.ses"
            ses.write_bytes(run.read("checks/video-0-hip.ses"))
            self.assertEqual(session_hash(ses), json.loads(previous.read("imports/video.json"))["session"])
            self.assertEqual(run.read("imports/checked.json"), previous.read("imports/checked.json"))
            rep = json.loads(run.read("checks/video-0-hip.json"))
            self.assertEqual(logical_report(rep), logical_report(json.loads(previous.read("checks/video-0-hip.json"))))
            n = sum(p["seconds"] for p in rep["phases"] if p["phase"].startswith("negotiate "))
            s, = [p["seconds"] for p in rep["phases"] if p["phase"]=="second chance"]
            self.assertEqual(json.loads(run.read("route.json")), dict(negotiation_s=n, second_chance_s=s,
                combined_s=n+s, router_s=rep["seconds"], whole_s=json.loads(run.read("process.json"))["wall_ns"]/1e9))
