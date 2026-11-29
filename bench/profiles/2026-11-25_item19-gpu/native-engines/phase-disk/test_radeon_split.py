# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import io
import json
from pathlib import Path
import subprocess
import tarfile
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from clock_modes import window_modes
from corner_batch_bound import as_csv
from handoff_budget import source_windows
from mode_coverage import checked_windows
from radeon_split_evidence import SplitQueue, study
from test_backward_global import ROOT, logical_report, session_hash


class SplitTests(unittest.TestCase):
    def test_equal_keys_and_empty_sides(self):
        key = (3, 7)
        q = SplitQueue([key])
        q.generated = [key]
        self.assertEqual(q.pop(), key)
        self.assertEqual((q.cursor, q.generated), (1, [key]))
        self.assertEqual(q.pop(), key)
        self.assertEqual(q.ordered(), [])
        q = SplitQueue([(3, 7), (3, 8)])
        self.assertEqual(q.pop(), key)
        q.generated = [(3, 6)]
        self.assertEqual(q.pop(), (3, 6))
        self.assertEqual(q.ordered(), [(3, 8)])

    def test_live_device_and_independent_replay(self):
        with ZipFile(ROOT/"studypc-split-backward.zip") as run:
            log = run.read("checks/video-0-hip.log").decode()
            rows = study(run.read, log)
            self.assertEqual(as_csv(rows), run.read("prefixes.csv").decode())
            self.assertEqual(as_csv(rows), (ROOT/"studypc-split-backward-runs.csv").read_text())
            self.assertEqual(sum(r["mutations"] for r in rows), 4637)
            self.assertEqual(sum(r["settled"] for r in rows), 512)
            with self.assertRaisesRegex(ValueError, "device cursor"):
                study(run.read, log.replace("hr_split_walk 614 1 0 ", "hr_split_walk 614 1 1 "))

    def test_source_and_route(self):
        with (ZipFile(ROOT/"studypc-split-backward.zip") as run,
              ZipFile(ROOT/"studypc-ranked-backward.zip") as base, TemporaryDirectory() as tmp):
            tree = Path(tmp)
            pins = json.loads(run.read("archive-sha256.json"))
            self.assertCountEqual(run.namelist(), [*pins, "archive-sha256.json"])
            for name, digest in pins.items():
                self.assertEqual(sha256(run.read(name)).hexdigest(), digest, name)
            src = tree/"source"
            (src/"src").mkdir(parents=True)
            with (tarfile.open(fileobj=io.BytesIO(base.read("stage.tar.gz"))) as old,
                  tarfile.open(fileobj=io.BytesIO(run.read("stage.tar.gz"))) as new):
                for name in ("backward_kernels.hpp", "radeon_backward.hip"):
                    (src/"src"/name).write_bytes(old.extractfile("source/src/"+name).read())
                subprocess.run(["patch", "-s", "-l", "-p1", "-i", str(ROOT/"radeon-split-queue.patch")], cwd=src, check=True)
                for path in (src/"src").iterdir():
                    self.assertEqual(path.read_bytes(), new.extractfile("source/src/"+path.name).read())
            report = json.loads(run.read("checks/video-0-hip.json"))
            self.assertEqual(logical_report(report), logical_report(json.loads(base.read("checks/video-0-hip.json"))))
            self.assertEqual(run.read("corners.sha256"), base.read("corners.sha256"))
            log = run.read("checks/video-0-hip.log").decode().splitlines()
            self.assertEqual(list(checked_windows(log, source_windows()[0])), window_modes())
            ses = tree/"video.ses"
            ses.write_bytes(run.read("checks/video-0-hip.ses"))
            self.assertEqual(session_hash(ses), json.loads(base.read("imports/video.json"))["session"])
            self.assertEqual(run.read("imports/checked.json"), base.read("imports/checked.json"))
            n = sum(p["seconds"] for p in report["phases"] if p["phase"].startswith("negotiate "))
            s, = [p["seconds"] for p in report["phases"] if p["phase"] == "second chance"]
            self.assertEqual(json.loads(run.read("route.json")), dict(negotiation_s=n, second_chance_s=s,
                combined_s=n+s, router_s=report["seconds"], whole_s=json.loads(run.read("process.json"))["wall_ns"]/1e9))
