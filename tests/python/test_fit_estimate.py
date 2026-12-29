# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the Item 123 time fit and Item 292 memory model against their records."""
import json
from pathlib import Path
import re
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import fit_estimate as fit


class EstimateFit(unittest.TestCase):
    def test_records_and_ranges(self):
        rows = fit.observations()
        data = fit.evaluate(rows)
        self.assertEqual(["pc/0038", "krt-boards/0032"], data["records"])
        self.assertEqual(29, len({r["board"] for r in rows}))
        self.assertEqual(8, sum(r["record"] == "pc/0038" for r in rows))
        self.assertGreaterEqual(data["hits"]["seconds"], 26)
        self.assertLess(max(r["estimate_us"] for r in rows), 1000000)
        for row in data["boards"]:
            for key in data["models"]:
                low, point, high = row[key + "_range"]
                self.assertTrue(0 < low < point < high)
                self.assertEqual(low <= row[key] <= high, row[key + "_hit"])
        self.assertEqual(json.loads((fit.SWEEP / "results.json").read_text(encoding="utf-8")), data)
        self.assertEqual((fit.SWEEP / "README.md").read_text(encoding="utf-8"), fit.report(data))

    def test_cpp_matches_fit(self):
        source = (ROOT / "src/estimate.cpp").read_text(encoding="utf-8")
        rows = fit.observations()
        match = re.search(r"time_fit\{([^}]+)\}", source)
        self.assertIsNotNone(match)
        self.assertEqual(list(fit.fit(rows, "seconds").values()), list(map(float, match[1].split(","))))

    def test_process_peak_gate(self):
        rows = json.loads((fit.MEMORY_SWEEP / "results.json").read_text(encoding="utf-8"))["boards"]
        self.assertEqual(len(fit.check_peaks(rows)), 38)
        stale = dict(rows[0], storage=dict(rows[0]["storage"], grid_bytes=0))
        with self.assertRaisesRegex(ValueError, "storage probe"):
            fit.check_peaks([stale, *rows[1:]])
        with self.assertRaisesRegex(ValueError, "38 boards"):
            fit.check_peaks(rows[:-1] + rows[:1])
        for change in ({"time_limit_s": 15}, {"stopped_early": True}):
            with self.assertRaisesRegex(ValueError, "time limit"):
                fit.check_peaks([dict(rows[0], **change), *rows[1:]])
        peak = rows[0]["peak_bytes"]
        for ratio in (1, 1.25):
            self.assertEqual(fit.peak_ratio(dict(rows[0], estimate_mib=peak * ratio / 2**20)), ratio)
        for field, value, message in (
            ("estimate_mib", (peak - 1) / 2**20, "below peak"),
            ("estimate_mib", (peak * 1.25 + 1) / 2**20, "125%"),
            ("estimate_mib", float("nan"), "invalid"),
            ("peak_bytes", 0, "invalid"),
            ("page_mode", "large", "invalid"),
            ("peak_bytes", rows[0]["capacities"]["peak_working_set_bytes"] - 1, "below phase"),
        ):
            with self.subTest(field=field, value=value), self.assertRaisesRegex(ValueError, message):
                fit.peak_ratio(dict(rows[0], **{field: value}))

    def test_reject_slow_or_missing_probe(self):
        rows = fit.observations()
        with self.assertRaisesRegex(ValueError, "distinct boards"):
            fit.evaluate(rows[:-1])
        rows[0]["estimate_us"] = 1000000
        with self.assertRaises(ValueError):
            fit.evaluate(rows)

    def test_refit_writes_identical_files(self):
        with tempfile.TemporaryDirectory() as folder:
            fit.main(Path(folder))
            for name in ("results.json", "README.md"):
                self.assertEqual((fit.SWEEP / name).read_bytes(), (Path(folder) / name).read_bytes())


if __name__ == "__main__":
    unittest.main()
