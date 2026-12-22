# SPDX-License-Identifier: AGPL-3.0-or-later
from hashlib import sha256
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest
from zipfile import ZipFile

from corner_batch_bound import as_csv
from backward_prefetch_evidence import ROOT, clock_budgets, study
from backward_prefetch_study import prepare
from test_backward_global import logical_report, session_hash
from clock_modes import window_modes
from handoff_budget import source_windows
from mode_coverage import checked_windows


class BackwardPrefetchTests(unittest.TestCase):
    def test_both_complete_prefixes(self):
        with ZipFile(ROOT / "m4-backward-prefetch.zip") as a:
            rows = study(a.read, a.read("audit/checks/video-0-metal.log").decode())
            self.assertEqual(as_csv(rows), (ROOT / "backward-prefetch-runs.csv").read_text())
            self.assertEqual(as_csv(rows), a.read("prefixes.csv").decode())
            clocks = clock_budgets(rows, a.read)
            self.assertEqual(as_csv(clocks), (ROOT / "backward-prefetch-clocks.csv").read_text())
            for window, count in ((20413, 3), (20818, 2)):
                parts = [r for r in rows if r["window"] == window]
                self.assertEqual(len(parts), count)
                self.assertEqual(sum(r["settled"] for r in parts), 256)

    def test_source_settings_and_route(self):
        with (ZipFile(ROOT / "m4-backward-prefetch.zip") as a,
              ZipFile(ROOT / "m4-backward-packed-rows.zip") as prior, TemporaryDirectory() as tmp):
            pins = json.loads(a.read("archive-sha256.json"))
            self.assertCountEqual(a.namelist(), [*pins, "archive-sha256.json"])
            for name, digest in pins.items():
                self.assertEqual(sha256(a.read(name)).hexdigest(), digest, name)
            root = Path(tmp)
            src = root / "src"
            src.mkdir()
            for name in ("heuristic.hpp", "backward_patch.hpp", "backward_patch.mm"):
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

    def test_ranked_keys_and_rectangles(self):
        from backward_prefetch import study as policies
        rows = policies()
        self.assertEqual(as_csv(rows), (ROOT / "backward-prefetch-policies.csv").read_text())
        for window, demand in ((20413, 24), (20818, 25)):
            base = [r for r in rows if r["window"] == window and r["ahead"] == 0]
            self.assertEqual(len(base), demand)
            self.assertEqual(sum(r["settled"] for r in base), 256)
            self.assertTrue(all(r["regions"] == 1 for r in base))
        with ZipFile(ROOT / "m4-backward-prefetch.zip") as a:
            def swapped(name):
                data = a.read(name)
                if name == "rank-614-part-1.bin":
                    return data[8:16] + data[:8] + data[16:]
                return data
            with self.assertRaisesRegex(ValueError, "causal pending keys"):
                study(swapped, a.read("audit/checks/video-0-metal.log").decode())
