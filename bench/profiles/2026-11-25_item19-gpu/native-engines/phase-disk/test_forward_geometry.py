# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from corner_batch_bound import as_csv
from forward_geometry_evidence import ROOT, study
from forward_geometry_study import prepare
from clock_modes import window_modes
from handoff_budget import source_windows
from mode_coverage import checked_windows
from test_backward_global import logical_report, session_hash


class ForwardGeometryTests(unittest.TestCase):
    def test_all_device_prefixes_and_wire_bytes(self):
        with ZipFile(ROOT / "m4-forward-track-geometry.zip") as a:
            rows = study(a.read, a.read("live/checks/video-0-metal.log").decode())
            self.assertEqual(as_csv(rows), a.read("prefixes.csv").decode())
            self.assertEqual(as_csv(rows), (ROOT / "forward-track-geometry-runs.csv").read_text())
            self.assertEqual(len(rows), 11)
            self.assertEqual([sum(r["committed"] for r in rows if r["phase"] == phase)
                              for phase in ("negotiation", "second chance")], [1350, 946])
            self.assertTrue(all(r["committed"] > r["previous_pops"] for r in rows))

    def test_staged_and_committed_direction(self):
        from forward_geometry_evidence import check_mask
        check_mask(0x101, 1, 0, 1, 2)
        check_mask(1, 0, 1, 0, 1)
        for invalid in ((0x101, 1, 0, 0, 2), (0x102, 0, 1, 1, 1),
                        (0, 0, 0, 0, 1), (1, 1, 0, 0, 0)):
            with self.assertRaises(ValueError):
                check_mask(*invalid)

    def test_complete_route_and_native_image(self):
        with (ZipFile(ROOT / "m4-forward-track-geometry.zip") as a,
              ZipFile(ROOT / "m4-current-labels.zip") as old, TemporaryDirectory() as tmp):
            pins = json.loads(a.read("archive-sha256.json"))
            self.assertCountEqual(a.namelist(), [*pins, "archive-sha256.json"])
            for name, h in pins.items():
                self.assertEqual(sha256(a.read(name)).hexdigest(), h, name)
            root = Path(tmp)
            src = root / "src"
            src.mkdir()
            for name in ("router_search.cpp", "router_internal.hpp", "patch_live.hpp", "patch_kernel.hpp", "patch_live.mm"):
                (src / name).write_bytes(old.read("live/source/src/" + name))
            prepare(root)
            for path in src.iterdir():
                self.assertEqual(path.read_bytes(), a.read("live/source/src/" + path.name))
            name = "live/checks/video-0-metal.json"
            report = json.loads(a.read(name))
            self.assertEqual(logical_report(report), logical_report(json.loads(old.read(name))))
            log = a.read("live/checks/video-0-metal.log").decode().splitlines()
            self.assertEqual(log.count("hr_patch_device Apple M4 Pro"), 1)
            self.assertEqual(list(checked_windows(log, source_windows()[0])), window_modes())
            for name in ("live/imports/video.json", "live/imports/checked.json"):
                self.assertEqual(json.loads(a.read(name)), json.loads(old.read(name)))
            ses = root / "video.ses"
            ses.write_bytes(a.read("live/checks/video-0-metal.ses"))
            self.assertEqual(session_hash(ses), json.loads(a.read("live/imports/video.json"))["session"])
            n = sum(p["seconds"] for p in report["phases"] if p["phase"].startswith("negotiate "))
            s, = [p["seconds"] for p in report["phases"] if p["phase"] == "second chance"]
            self.assertEqual(json.loads(a.read("route.json")), dict(negotiation_s=n, second_chance_s=s,
                             combined_s=n+s, router_s=report["seconds"], whole_s=json.loads(a.read("process.json"))["wall_ns"]/1e9))
