# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the recorded M4 Pro observations without requiring KiCad on the test host."""
import hashlib
import json
from pathlib import Path
import unittest


SWEEP = "2026-12-30_m4pro-items-321-323-96-macos14"
RESULTS = Path(__file__).resolve().parents[2] / "bench" / "sweeps" / SWEEP / "results.json"


class M4ProEvidence(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.record = json.loads(RESULTS.read_text(encoding="utf-8"))

    def assert_digest(self, value):
        self.assertRegex(value, r"^[0-9a-f]{64}$")

    def test_schema_and_host(self):
        r = self.record
        self.assertEqual(set(r), {"schema_version", "revision", "date", "host",
                                  "item137", "item321", "item323", "item96"})
        self.assertEqual(r["schema_version"], 1)
        self.assertEqual(r["revision"], "ea3fdcd7a5bbe9025348bd0de59318fc67143e77")
        self.assertEqual(r["date"], "2026-12-30")
        h = r["host"]
        self.assertEqual((h["cpu"], h["platform"], h["cores"]), ("Apple M4 Pro", "macos-arm64", 12))
        self.assertEqual((h["kicad_cli"], h["pcbnew"]), ("10.0.9", "10.0.9"))
        self.assertIn("Apple clang", h["compiler"])

    def test_deployment_and_goldens(self):
        r = self.record["item137"]
        self.assertIn("blocked", r["stock_target14"])
        self.assertEqual(r["backport"]["fast_float"], "50a80a73ab2ab256ba1c3bf86923ddd8b4202bc7")
        readme = RESULTS.with_name("README.md").read_text(encoding="utf-8")
        header = readme.split("```cpp\n", 1)[1].split("```", 1)[0]
        self.assertEqual(hashlib.sha256(header.encode()).hexdigest(), r["backport"]["header_sha256"])
        self.assertEqual((r["warnings"], r["errors"]), (0, 0))
        self.assertEqual(set(r["binaries"]), {"hyperroute", "kr_tests"})
        for binary in r["binaries"].values():
            self.assertEqual((binary["minos"], binary["arch"], binary["homebrew_links"]),
                             ("14.0", "arm64", 0))
            self.assertIn("libSystem.B.dylib", binary["libraries"])
        self.assertEqual(r["golden"], {"cases": 3, "assertions": 164})
        self.assertEqual(set(r["sessions"]), {"crossing", "smd-4-layer", "reverse-conflict"})
        for s in r["sessions"].values():
            self.assertGreater(s["bytes"], 0)
            self.assert_digest(s["native"])
            self.assertEqual(s["native"], s["target14"])

    def test_change_classes_and_controls(self):
        nets = {
            "track_width": {"A": ["segments"]},
            "via_position": {"A": ["vias"]},
            "via_span": {"A": ["vias"]},
            "arc_midpoint": {"A": ["arcs"]},
            "zone_fill": {"GND": ["zone fills"]},
            "zone_outline": {"GND": ["zone outlines"]},
            "pad_net": {"A": ["pad nets"], "GND": ["pad nets"]},
        }
        other = {
            "zone_clearance": "zone", "pad_size": "pad", "pad_position": "pad",
            "copper_graphic": "gr_line", "footprint_cutout": "footprint",
            "board_outline": "gr_poly", "stackup": "setup", "mask_clearance": "setup",
            "footprint_position": "footprint",
        }
        controls = {"uuid_only", "reverse_segment", "reverse_arc"}
        rows = self.record["item321"]
        self.assertEqual(len(set(nets) | set(other)), 16)
        self.assertEqual(set(rows), set(nets) | set(other) | controls)
        for name, row in rows.items():
            with self.subTest(change=name):
                self.assertEqual(row["net_changes"], nets.get(name, {}))
                self.assertEqual(row["other_board_data"], [other[name]] if name in other else [])
                self.assertIs(row["other_line"], name in other)
                first, second = row["run_sha256"]
                self.assert_digest(first)
                self.assertEqual(first, second)
        changed = {name for name, row in rows.items() if row["board_facts_changed"]}
        self.assertEqual(changed - controls, (set(nets) - {"zone_fill"}) |
                         {"zone_clearance", "board_outline", "footprint_position"})
        self.assertEqual(changed & controls, {"reverse_segment", "reverse_arc"})
        self.assertIs(rows["uuid_only"]["board_facts_changed"], False)

    def test_live_pictures(self):
        boards = self.record["item323"]
        expected = {
            # Changed nets, differing crop pairs, HTML bytes, JSON bytes.
            "ecc83-pp": (3, 3, 87141, 4266),
            "pic_programmer": (18, 6, 1087919, 7867),
            "coldfire": (152, 6, 6135460, 28446),
        }
        self.assertEqual(set(boards), set(expected))
        for name, board in boards.items():
            with self.subTest(board=name):
                control = board["default_vs_explicit_planner"]
                base, head = control["sessions"]
                self.assertEqual(base, head)
                self.assertGreater(control["wall_s"], 0)
                cold = name == "coldfire"
                self.assertEqual(board["base_args"], ["--no-escape-planner"] if cold else [])
                self.assertEqual(board["head_args"], ["--escape-planner"] + ([] if cold else ["--no-cleanup"]))
                a, b = board["runs"]
                for run in (a, b):
                    self.assertGreaterEqual(run["wall_s"], run["tool_s"])
                    self.assertGreater(run["tool_s"], 0)
                for key in set(a) | set(b):
                    if key not in {"wall_s", "tool_s"}:
                        self.assertEqual(a[key], b[key], key)
                before, after = a["sessions"]
                self.assert_digest(before)
                self.assert_digest(after)
                self.assertNotEqual(before, after)
                self.assertEqual(after if cold else before, base)
                self.assertEqual(a["new_drc"], [0, 0])
                self.assertEqual((a["changed_nets"], a["different_crops"],
                                  a["page_bytes"], a["diff_bytes"]), expected[name])
                self.assertEqual(a["different_crops"], a["crops"])
                self.assertGreaterEqual(a["svg_count"], 2 * a["crops"])
                self.assert_digest(a["dsn_sha256"])
                for artifact in ("index", "page", "diff", "svg"):
                    self.assertGreater(a[artifact + "_bytes"], 0)
                    self.assert_digest(a[artifact + "_sha256"])

    def test_fields_and_refinements(self):
        r = self.record["item96"]
        self.assertEqual(r["flags"], ["-O3", "-ffp-contract=off"])
        self.assertEqual(r["native"], {"cases": 25, "assertions": 1203})
        self.assertEqual(r["target14"], r["native"])
        self.assertEqual(r["native_suite"], {"cases": 261, "assertions": 210710})
        self.assertEqual((r["thermal_cells"], r["dc_cells"]), (252003, 251001))
        self.assertEqual(r["solver_concurrency"], "independent solves")
        self.assertEqual([f["workers"] for f in r["fields"]], [1, 4, 12])
        for f in r["fields"]:
            self.assertEqual(f["thermal"], "e6eba752cd80944f")
            self.assertEqual(f["dc"], "e9b8909181ca2035")
            self.assertEqual(f["predictions"], "936bf1af4ec28345")
            self.assertEqual(f["prediction_parts"], 24)
            self.assertEqual((f["max_delta_c"], f["max_delta_v"], f["prediction_delta_c"]), (0, 0, 0))
        self.assertEqual([d["slope"] for d in r["diagonal"]], [-1, 1])
        for d in r["diagonal"]:
            self.assertAlmostEqual(d["projected_um"], 1000, delta=60)
            self.assertAlmostEqual(d["raw_um"], d["projected_um"] * 2 ** 0.5)
            self.assertLess(d["residual"], 1.01e-10)
        self.assertEqual(r["motor"], {"paths": 24, "control_inputs": 4, "trial_only": True})
        self.assertEqual(set(r["green"]), {"cutout", "sink"})
        for board in r["green"].values():
            for metric in ("rms_error_c", "max_abs_error_c"):
                mirror, corrected = board[metric]
                self.assertGreaterEqual(corrected, 0)
                self.assertLess(corrected, mirror)

    def test_placement_legality_and_permutation(self):
        cases = self.record["item96"]["placer"]
        self.assertEqual(set(cases), {"500", "1000", "2000"})
        for size, (original, reversed_input) in cases.items():
            n = int(size)
            self.assertEqual(original, reversed_input)
            self.assertRegex(original["pose_fnv64"], r"^[0-9a-f]{16}$")
            self.assertEqual((original["overlaps"], original["violations"]), (0, 0))
            self.assertTrue(0 < original["density"] < n * (n - 1) * 4 // 20)
            self.assertTrue(0 < original["legalizer"] < n * 500)


if __name__ == "__main__":
    unittest.main()
