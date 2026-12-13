# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import io
import json
from pathlib import Path
import struct
import tarfile
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import ROOT, as_csv
from handoff_budget import source_windows
from mode_coverage import checked_windows
from pending_batch_evidence import budgets, phase_totals, replay, stale_footprints, study
from pending_batch_study import prepare
from test_backward_global import logical_report, session_hash


class PendingBatchTests(unittest.TestCase):
    def test_new_lower_key_stale_cap_and_duplicate(self):
        events = [(0, 1), (0, 20), (0, 20), (1, 1), (0, 10), (1, 10), (1, 20), (2, 20)]
        data = b"".join(struct.pack("<QQ", *e) for e in events)
        seq, result = replay(data, 100, 1, False)
        self.assertEqual(seq, [1, 10, 20])
        self.assertEqual(result[:4], [2, 6, 1, 0])
        self.assertEqual(result[4:7], [0, 1, 1])
        _, guarded = replay(data, 100, 1, True)
        self.assertEqual(guarded[:4], [3, 5, 1, 2])
        # A second layer at the same XY touches the same possible via memo.
        same_xy = b"".join(struct.pack("<QQ", *e) for e in [(0, 1), (0, 101), (1, 1), (1, 101)])
        self.assertEqual(replay(same_xy, 10, 10, True)[1][:4], [2, 2, 0, 1])
        cap = b"".join(struct.pack("<QQ", *e) for e in [(0, 1), (0, 10), (3, 1)])
        self.assertEqual(replay(cap, 100, 1, False), ([], [1, 2, 0, 0, 1]+[0]*32))
        with self.assertRaisesRegex(ValueError, "raw priority"):
            replay(data[:-16]+struct.pack("<QQ",3,42), 100, 1, True)

    def test_live_counts_and_inputs(self):
        with ZipFile(ROOT/"studypc-pending-batches.zip") as run:
            log = run.read("checks/video-0-hip.log").decode()
            rows = study(run.read, log)
            self.assertEqual(len(rows), 2364)
            self.assertEqual(as_csv(rows), run.read("builds.csv").decode())
            self.assertEqual(as_csv(stale_footprints(run.read, rows)), run.read("stale-aware.csv").decode())
            totals = phase_totals(rows)
            self.assertEqual(as_csv(totals), run.read("phases.csv").decode())
            clocks = as_csv(budgets(totals))
            self.assertEqual(clocks, run.read("clocks.csv").decode())
            self.assertEqual(clocks, (ROOT/"pending-batch-clocks.csv").read_text())
            self.assertEqual(list(checked_windows(log.splitlines(), source_windows()[0])), window_modes())
            self.assertIn("HyperRoute GPU hip on AMD Radeon RX 9070 XT", log.splitlines())

    def test_pins_route_import_and_instrumentation(self):
        with (ZipFile(ROOT/"studypc-split-backward.zip") as prior,
              ZipFile(ROOT/"studypc-pending-batches.zip") as run, TemporaryDirectory() as temp):
            pins = json.loads(run.read("archive-sha256.json"))
            self.assertCountEqual(run.namelist(), [*pins, "archive-sha256.json"])
            for name, digest in pins.items():
                self.assertEqual(sha256(run.read(name)).hexdigest(), digest, name)
            tree = Path(temp)
            (tree/"src").mkdir()
            with (tarfile.open(fileobj=io.BytesIO(prior.read("stage.tar.gz"))) as base,
                  tarfile.open(fileobj=io.BytesIO(run.read("stage.tar.gz"))) as actual):
                source = "source/src/router_search.cpp"
                (tree/"src/router_search.cpp").write_bytes(base.extractfile(source).read())
                prepare(tree)
                for f in (tree/"src").iterdir():
                    self.assertEqual(f.read_bytes(), actual.extractfile("source/src/"+f.name).read())
            scalar = json.loads(prior.read("imports/video.json"))
            ses = tree/"video.ses"
            ses.write_bytes(run.read("checks/video-0-hip.ses"))
            self.assertEqual(session_hash(ses), scalar["session"])
            self.assertEqual(json.loads(run.read("imports/video.json")), scalar)
            self.assertEqual(run.read("corners.sha256"), prior.read("corners.sha256"))
            rep = json.loads(run.read("checks/video-0-hip.json"))
            self.assertEqual(logical_report(rep), logical_report(json.loads(prior.read("checks/video-0-hip.json"))))
            negotiation = sum(p["seconds"] for p in rep["phases"] if p["phase"].startswith("negotiate "))
            chance, = [p["seconds"] for p in rep["phases"] if p["phase"] == "second chance"]
            self.assertEqual(json.loads(run.read("route.json")), dict(negotiation_s=negotiation, second_chance_s=chance,
                combined_s=negotiation+chance, router_s=rep["seconds"], whole_s=json.loads(run.read("process.json"))["wall_ns"]/1e9))
