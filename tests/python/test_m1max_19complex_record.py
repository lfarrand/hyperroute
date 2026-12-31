# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the complex-board preflight and distinguish missing runs from clean runs."""

import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import check_local_paths  # noqa: E402

SWEEP = ROOT / "bench/sweeps/2026-12-30_m1max-19complex-crossarch-determinism"
CORPUS = ROOT / "bench/corpus/complex"
HISTORY = "bench/history/complex-boards/0001_2026-12-28_item-585-complex-boards_930db4d.json"
KICAD = "10.0.9"


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


class ComplexRecordTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.record = read_json(SWEEP / "results.json")
        cls.rows = cls.record["boards"]
        cls.readme = (SWEEP / "README.md").read_text(encoding="utf-8")

    def test_scope_and_inputs(self):
        record = self.record
        self.assertEqual(record["schema"], 1)
        self.assertEqual(record["base"], "2829a362f608ff4308aba81e9cd347aa33ee9af8")
        self.assertEqual(record["platform"], "macos-arm64")
        self.assertEqual(record["cpu"], "Apple M1 Max")
        self.assertEqual(record["kicad_cli"], KICAD)
        self.assertEqual(record["pcbnew"], KICAD)
        self.assertIn("No speed claims", record["scope"])
        self.assertIn(record["base"], self.readme)
        self.assertIn(record["scope"], self.readme)
        manifest = read_json(CORPUS / "corpus.json")["boards"]
        sources = read_json(CORPUS / "sources.json")
        self.assertEqual(len(self.rows), 19)
        self.assertEqual([r["board"] for r in self.rows], [b["board"] for b in manifest])
        for row, board in zip(self.rows, manifest):
            file = board["file"]
            self.assertEqual(row["pcb_sha256"], sources[file]["sha256"][Path(file).name])

    def test_reference_and_table(self):
        history = read_json(ROOT / HISTORY)
        reference = self.record["baseline"]
        self.assertEqual(reference["file"], HISTORY)
        self.assertEqual(reference["commit"], history["commit"])
        self.assertFalse(reference["refill"])
        self.assertEqual(reference["args"], ["--threads", "8", "--max-iterations", "1", "--repair-rounds", "0"])
        self.assertIn(" ".join(reference["args"]), history["settings"])
        self.assertIn(" ".join(reference["args"]), self.readme)
        self.assertIn(reference["commit"], self.readme)
        pc = {r["board"]: r for r in history["routers"]["hyperroute"]}
        expected = []
        for row in self.rows:
            name = row["board"]
            source = pc[name]
            ref = row["x86_64"]
            for key in ("routed", "connections", "expansions", "session_sha256", "new_violations"):
                self.assertEqual(ref[key], source[key], (name, key))
            self.assertEqual(ref["dsn_sha256"], source["inputs"]["{outdir}/" + name + ".dsn"])
            self.assertEqual(ref["drc_truncated"], source.get("drc_truncated", []))
            suffix = "+" if ref["drc_truncated"] else ""
            expected.append(f"| `{name}` | {row['project_rules']} | {ref['routed']}/{ref['connections']} "
                            f"| {ref['expansions']:,} | {ref['new_violations']}{suffix} |")
        self.assertEqual([line for line in self.readme.splitlines() if line.startswith("| `")], expected)

    def test_blocked_scope(self):
        self.assertIn(self.record["status"], {"blocked", "complete"})
        if self.record["status"] == "complete":
            self.assertNotIn("0/19 complex boards measured", self.readme)
            return
        self.assertIn("0/19 complex boards measured", self.readme)
        refused = {"ducktop2-center", "switch-engine", "bmc-reference-osm", "sdi-mipi-video-converter"}
        for row in self.rows:
            self.assertEqual(row["project_rules"], "refused" if row["board"] in refused else "accepted")
            self.assertIsNone(row["macos_arm64"], row["board"])

    def check_measurement(self, run):
        self.assertEqual(run["host_version"], KICAD)
        self.assertRegex(run["dsn_sha256"], r"^[0-9a-f]{64}$")
        self.assertGreater(run["connections"], 0)
        self.assertTrue(0 <= run["routed"] <= run["connections"])
        default = run["default"]
        self.assertRegex(default["session_sha256"], r"^[0-9a-f]{64}$")
        self.assertGreater(default["expansions"], 0)
        self.assertEqual(run["repeat"], default)
        self.assertGreater(default["workers"], 0)
        if "one" in run or "four" in run:
            for key, workers in (("one", 1), ("four", 4)):
                self.assertEqual(run[key]["workers"], workers)
                for field in ("session_sha256", "expansions"):
                    self.assertEqual(run[key][field], default[field])
        drc = run["drc"]
        self.assertIs(drc["refill"], True)
        self.assertEqual(drc["kicad"], KICAD)
        self.assertEqual(drc["new"], 0)
        self.assertTrue(0 <= drc["after"] <= drc["before"])

    def test_live_control_is_separate(self):
        control = self.record["control"]
        self.assertEqual(control["file"], "tests/fixtures/protection_switch/usb_c.kicad_pcb")
        self.assertNotIn(Path(control["file"]).stem, [r["board"] for r in self.rows])
        run = control["macos_arm64"]
        self.check_measurement(run)
        self.assertIn("four", run)
        self.assertIn(f"{run['routed']}/{run['connections']}", self.readme)
        self.assertIn(f"{run['default']['expansions']:,}", self.readme)
        self.assertIn(run["default"]["session_sha256"], self.readme)

    def test_complex_repeat_threads_and_live_drc(self):
        runs = [r["macos_arm64"] for r in self.rows]
        if self.record["status"] == "blocked" and all(run is None for run in runs):
            self.skipTest("No complex-board runs. All 19 inputs were Git LFS pointers.")
        for row, run in zip(self.rows, runs):
            self.assertIsNotNone(run, row["board"])
            self.check_measurement(run)
        self.assertGreaterEqual(sum("four" in run for run in runs), 5)

    def test_portable_text(self):
        for path in (SWEEP / "results.json", SWEEP / "README.md", Path(__file__)):
            self.assertEqual(check_local_paths.matches(path.read_bytes()), [], path.name)


if __name__ == "__main__":
    unittest.main()
