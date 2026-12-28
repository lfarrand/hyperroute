# SPDX-License-Identifier: AGPL-3.0-or-later
"""Check the Item 123 fit against the benchmark archive and the compiled constants."""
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
        for name, key in (("time_fit", "seconds"), ("memory_fit", "peak_mib")):
            match = re.search(name + r"\{([^}]+)\}", source)
            self.assertIsNotNone(match)
            self.assertEqual(list(fit.fit(rows, key).values()), list(map(float, match[1].split(","))))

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
