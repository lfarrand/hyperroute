# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the item 546 Apple records without requiring either GPU."""

import hashlib
import itertools
import json
import math
from pathlib import Path
import unittest


ROOT = Path(__file__).resolve().parents[2]
SWEEPS = ROOT / "bench" / "sweeps"
RECORD = SWEEPS / "2026-12-30_item546-m4pro-neon-metal" / "results.json"
REFERENCE = SWEEPS / "2026-12-29_item546-m5max-neon-metal" / "results.json"
BACKENDS = ("scalar", "neon", "metal")


class M4ProRecord(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data = json.loads(RECORD.read_text(encoding="utf-8"))
        cls.peer = json.loads(REFERENCE.read_text(encoding="utf-8"))

    def test_provenance(self):
        data = self.data
        self.assertEqual(data["item"], 546)
        self.assertEqual(data["date"], "2026-12-30")
        self.assertEqual(data["base"], "2829a362f608ff4308aba81e9cd347aa33ee9af8")
        self.assertIs(data["speed_claim"], False)
        self.assertIs(data["automatic_selection"], False)
        host = data["host"]
        self.assertEqual(host["processor"], "Apple M4 Pro")
        self.assertEqual(host["arch"], "arm64")
        self.assertTrue(host["os"].startswith("macOS "))
        self.assertIs(host["KR_FDTD_METAL"], True)
        self.assertIs(host["KR_BUILD_GUI"], False)
        for flag in ("Release", "-O3", "-ffp-contract=off"):
            self.assertIn(flag, host["build"].split())
        self.assertEqual(data["metal"]["device"], host["processor"])
        self.assertEqual(data["metal"]["precision"], "binary64 (software)")
        self.assertIs(data["metal"]["float64"], False)
        self.assertEqual(data["cpu"], self.peer["cpu"])
        self.assertEqual(data["physical_verdict_changes"], 0)
        self.assertEqual(data["arithmetic"], self.peer["arithmetic"])

    def test_profiles_match_m5_max_without_times(self):
        data, peer = self.data, self.peer
        comparison = data["comparison"]
        self.assertEqual(peer["host"]["processor"], "Apple M5 Max")
        self.assertEqual(comparison["reference"], REFERENCE.relative_to(ROOT).as_posix())
        self.assertEqual(comparison["reference_implementation"], peer["implementation"])
        for key in ("workload_columns", "workloads", "valid_hz"):
            self.assertEqual(data[key], peer[key])
        self.assertEqual(data["columns"], peer["columns"][:16])
        self.assertEqual(len(data["rows"]), 48)
        self.assertEqual(comparison["matching_non_timing_rows"], 48)
        self.assertEqual(data["rows"], [row[:16] for row in peer["rows"]])
        expected = itertools.product(BACKENDS, data["workloads"], (False, True), (True, False))
        self.assertCountEqual([tuple(row[:4]) for row in data["rows"]], expected)
        for device, record in (("m4_pro", data), ("m5_max", peer)):
            for backend in BACKENDS:
                rows = [row for row in record["rows"] if row[0] == backend]
                maxima = {data["columns"][i]: max(row[i] for row in rows if row[i] is not None)
                          for i in range(12, 16)}
                self.assertEqual(comparison[device][backend], maxima)

    def test_field_and_complex_errors(self):
        line = self.data["line"]
        self.assertEqual((line["reference_ohms"], line["load_ohms"], line["plane"]), (50, 100, 12))
        self.assertEqual(self.data["valid_hz"], [64e9, 80e9, 96e9])
        values = line["s11_real_imag"]
        self.assertEqual(set(values), set(BACKENDS))
        self.assertEqual(values["metal"], values["neon"])
        for backend in BACKENDS:
            self.assertEqual(len(values[backend]), 3)
            for pair in values[backend]:
                self.assertEqual(len(pair), 2)
                for component in pair:
                    self.assertIs(type(component), float)
                    self.assertTrue(math.isfinite(component))
            errors = [abs(complex(*a) - complex(*b))
                      for a, b in zip(values[backend], values["scalar"])]
            for error in errors:
                self.assertLessEqual(error, 1e-15)
            recorded = self.data["comparison"]["m4_pro"][backend]["max_complex_s11_error"]
            self.assertTrue(math.isclose(max(errors), recorded, rel_tol=1e-14))
        for row in self.data["rows"]:
            with self.subTest(profile=row[:4]):
                self.assertEqual(row[4], self.data["workloads"][row[1]][3])
                self.assertEqual(row[11] > 0, row[0] == "neon")
                self.assertEqual(row[6] > 0, row[0] == "metal")
                self.assertLessEqual(row[6], self.data["metal"]["max_buffer_bytes"])
                line_case = row[1] == "line"
                self.assertEqual(row[12:14] if line_case else row[14:16], [None, None])
                for error in row[14:16] if line_case else row[12:14]:
                    self.assertIs(type(error), float)
                    self.assertGreaterEqual(error, 0)
                    self.assertLessEqual(error, 1e-14)

    def test_five_consecutive_runs(self):
        repeat = self.data["repeatability"]
        self.assertEqual(repeat["consecutive_runs"], 5)
        self.assertEqual(repeat["profiles_per_run"], len(self.data["rows"]))
        size = sum(16 * len(self.data["valid_hz"]) if row[1] == "line"
                   else 48 * math.prod(self.data["workloads"][row[1]][:3])
                   for row in self.data["rows"])
        self.assertEqual(repeat["output_bytes"], size)
        # The full binary stream is regenerated by the commands in the report.
        raw = "60a70a47a816dc9a8c586877aa4a5a5ac7b5f15aae41a0a48369122551f3547b"
        self.assertEqual(repeat["output_sha256"], [raw] * 5)
        payload = json.dumps(self.data["rows"], separators=(",", ":"), allow_nan=False)
        self.assertEqual(repeat["profiles_sha256"], [hashlib.sha256(payload.encode()).hexdigest()] * 5)

    def test_catch2_counts(self):
        tests = self.data["tests"]
        groups = tests["groups"]
        self.assertEqual(set(groups), {"core", "related", "hardware", "record", "additional"})
        for key, source in (("hardware", "hardware"), ("record", "record1")):
            expected = self.peer["tests"][source]
            self.assertEqual(groups[key]["filters"], expected["filters"])
            self.assertEqual(groups[key]["passed"], expected["cases"])
            self.assertEqual(groups[key]["assertions"], expected["assertions"])
        for key in ("passed", "assertions"):
            total = sum(group[key] for name, group in groups.items() if name != "additional")
            self.assertEqual(tests["fdtd_" + key], total)
        self.assertEqual(tests["fdtd_passed"], 78)
        self.assertEqual(tests["fdtd_assertions"], 6940)
        self.assertEqual(groups["additional"]["passed"], 54)

    def test_no_local_paths(self):
        for text in (json.dumps(self.data), RECORD.with_name("README.md").read_text(encoding="utf-8")):
            self.assertNotRegex(text, r"(?i)(?:[a-z]:[\\/]|/(?:users|home|mnt)/)")


if __name__ == "__main__":
    unittest.main()
