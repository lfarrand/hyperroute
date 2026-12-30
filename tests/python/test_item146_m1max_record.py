# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the pinned item 146 record without rebuilding the router."""

import json
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from check_local_paths import matches  # noqa: E402

RECORD = (ROOT / "bench" / "sweeps" /
          "2026-12-30_item146-m1max-libcpp-hardened-mutation")


class M1MaxRecordTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data = json.loads((RECORD / "results.json").read_text(encoding="utf-8"))
        cls.readme = (RECORD / "README.md").read_text(encoding="utf-8")

    def test_provenance_and_hardening(self):
        data = self.data
        self.assertEqual(data["schema_version"], 1)
        self.assertEqual(data["item"], 146)
        self.assertEqual(data["date"], "2026-12-30")
        self.assertEqual(data["base"], "2829a362f608ff4308aba81e9cd347aa33ee9af8")
        self.assertIn(data["base"], self.readme)
        self.assertEqual(data["platform"], "macos-arm64")
        self.assertIs(data["speed_claim"], False)
        build = data["build"]
        self.assertEqual(build["type"], "Release")
        self.assertEqual(build["compiler"], "Apple Clang 17.0.0")
        self.assertIs(build["fetchcontent_fully_disconnected"], True)
        self.assertEqual(build["flag"], "-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_EXTENSIVE")
        self.assertIn(build["flag"], self.readme)
        self.assertIs(build["static_assert_passed"], True)
        self.assertEqual(build["compile_commands"], 1057)
        self.assertEqual(build["commands_with_flag"], build["compile_commands"])
        self.assertEqual(data["hardening_traps"], [])

    def test_suite_accounting(self):
        exceptions = self.data["exceptions"]
        self.assertEqual(len({row["id"] for row in exceptions}), len(exceptions))
        for suite, total in (("ctest", 5656), ("kr_tests", 5422)):
            with self.subTest(suite=suite):
                record = self.data[suite]
                self.assertEqual(record["total"], total)
                rows = [r for r in exceptions if suite == "ctest" or r["suite"] == suite]
                for phase, key in (("initial", "initial"), ("after_reruns", "final")):
                    counts = record[phase]
                    self.assertEqual(set(counts), {"passed", "failed", "skipped"})
                    for count in counts.values():
                        self.assertIs(type(count), int)
                        self.assertGreaterEqual(count, 0)
                    self.assertEqual(sum(counts.values()), total)
                    for state in ("failed", "skipped"):
                        self.assertEqual(counts[state], sum(r[key] == state for r in rows))
                final = record["after_reruns"]
                self.assertIn(f'| `{suite}` | {final["passed"]} | {final["failed"]} | '
                              f'{final["skipped"]} | {total} |', self.readme)
        failures = [r["id"] for r in exceptions if r["final"] == "failed"]
        skipped = [r["id"] for r in exceptions if r["final"] == "skipped"]
        self.assertEqual(failures, [3924])
        self.assertEqual(failures, [self.data["failure"]["id"]])
        self.assertEqual(skipped, [722, 776, 4364, 4853])
        self.assertEqual(skipped, sorted(i for ids in self.data["skips"].values() for i in ids))
        self.assertEqual(self.data["asset_cases_passed"], 8)

    def test_golden_hashes(self):
        golden = self.data["golden"]
        self.assertEqual(golden["passed"], 3)
        self.assertEqual(golden["assertions"], 164)
        self.assertEqual(golden["threads"], [1, 4, 16])
        self.assertEqual(golden["fnv1a64"], {
            "crossing": "0x654bfb51ba711c29",
            "smd-4-layer": "0x26d319b74fa4269b",
            "reverse-conflict": "0xd1f50581d2f7b657",
            "crossing-index": "0x99773c42681b04a5",
            "crossing-straight": "0xe59ed9d83da54697",
        })
        for value in golden["fnv1a64"].values():
            self.assertIn(value, self.readme)

    def test_mutation_denominator(self):
        m = self.data["mutation"]
        self.assertEqual(self.data["runner_tests_passed"], 13)
        self.assertEqual(m["defined"], 9)
        self.assertEqual(m["killed_ids"], list(range(1, 8)))
        self.assertEqual(m["unsupported"], {"8": "avx2", "9": "avx512"})
        self.assertEqual(m["killed"], len(m["killed_ids"]))
        self.assertEqual(m["survived"], 0)
        self.assertEqual(m["tested"], m["killed"] + m["survived"])
        self.assertEqual(m["defined"], m["tested"] + len(m["unsupported"]))
        self.assertEqual(m["kill_percent"], 100 * m["killed"] / m["tested"])
        self.assertIs(m["source_hashes_restored"], True)
        self.assertEqual(m["restored_cases_passed"], 6)
        self.assertEqual(len(m["source_sha256"]), 5)
        for digest in m["source_sha256"].values():
            self.assertRegex(digest, r"^[0-9a-f]{64}$")
        self.assertIn(f'{m["killed"]}/{m["tested"]} killed ({m["kill_percent"]}%)', self.readme)
        self.assertIn(f'Detected {m["killed"]}/{m["tested"]} faults. Survived: {m["survived"]}. '
                      f'Not tested: {len(m["unsupported"])}.', self.readme)

    def test_portable_text(self):
        for path in (RECORD / "results.json", RECORD / "README.md", Path(__file__)):
            with self.subTest(file=path.name):
                raw = path.read_bytes()
                self.assertTrue(raw.endswith(b"\n"))
                self.assertNotIn(b"\r", raw)
                self.assertEqual(matches(raw), [])


if __name__ == "__main__":
    unittest.main()
