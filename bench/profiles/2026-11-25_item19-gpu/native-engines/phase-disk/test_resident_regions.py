# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from corner_batch_bound import as_csv
from resident_regions_evidence import ROOT, study
from resident_regions_study import prepare
from test_backward_global import logical_report, session_hash
from clock_modes import window_modes
from handoff_budget import source_windows
from mode_coverage import checked_windows


class ResidentRegionTests(unittest.TestCase):
    def test_both_complete_prefixes(self):
        with ZipFile(ROOT / "m4-backward-regions.zip") as a:
            rows = study(a.read, a.read("audit/checks/video-0-metal.log").decode())
            self.assertEqual(as_csv(rows), (ROOT / "backward-regions-runs.csv").read_text())
            self.assertEqual(as_csv(rows), a.read("prefixes.csv").decode())
            for window, count in ((20413, 24), (20818, 25)):
                parts = [r for r in rows if r["window"] == window]
                self.assertEqual(len(parts), count)
                self.assertEqual(sum(r["settled"] for r in parts), 256)

    def test_source_settings_and_route(self):
        with (ZipFile(ROOT / "m4-backward-regions.zip") as a,
              ZipFile(ROOT / "m4-backward-mutations.zip") as prior, TemporaryDirectory() as tmp):
            pins = json.loads(a.read("archive-sha256.json"))
            self.assertCountEqual(a.namelist(), [*pins, "archive-sha256.json"])
            for name, digest in pins.items():
                self.assertEqual(sha256(a.read(name)).hexdigest(), digest, name)
            root = Path(tmp)
            src = root / "src"
            src.mkdir()
            for name in ("router_search.cpp", "backward_patch.hpp", "backward_patch.mm"):
                (src / name).write_bytes(prior.read("audit/source/src/" + name))
            prepare(root)
            for f in src.iterdir():
                self.assertEqual(f.read_bytes(), a.read("audit/source/src/" + f.name))
            log = a.read("audit/checks/video-0-metal.log").decode().splitlines()
            self.assertEqual(log.count("hr_backward_device Apple M4 Pro"), 1)
            self.assertEqual(list(checked_windows(log, source_windows()[0])), window_modes())
            self.assertEqual(a.read("corners.sha256"), prior.read("corners.sha256"))
            for name in ("audit/imports/video.json", "audit/imports/checked.json"):
                self.assertEqual(json.loads(a.read(name)), json.loads(prior.read(name)))
            ses = root / "video.ses"
            ses.write_bytes(a.read("audit/checks/video-0-metal.ses"))
            self.assertEqual(session_hash(ses), json.loads(a.read("audit/imports/video.json"))["session"])
            name = "audit/checks/video-0-metal.json"
            rep = json.loads(a.read(name))
            self.assertEqual(logical_report(rep), logical_report(json.loads(prior.read(name))))
            n = sum(p["seconds"] for p in rep["phases"] if p["phase"].startswith("negotiate "))
            s, = [p["seconds"] for p in rep["phases"] if p["phase"] == "second chance"]
            self.assertEqual(json.loads(a.read("route.json")), dict(negotiation_s=n, second_chance_s=s,
                             combined_s=n+s, router_s=rep["seconds"], whole_s=json.loads(a.read("process.json"))["wall_ns"]/1e9))
