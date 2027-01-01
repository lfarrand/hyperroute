# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for the KRT DRC reproduction and isolation artifact (roadmap steps 08 and 13).

Unit tests verify the stable-geometry matcher, UUID-only vs zero-contact type-flip
classification, root-cause classifier, CLI subcommands, and the stored `evidence.json`
inventory (no KiCad needed). Live cases run `reproduce.py verify-fixtures` against KiCad 10
when `pcbnew` and `kicad-cli` are available, proving each independent reduced case directly.
"""
import contextlib
import io
import json
import os
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
SWEEP = os.path.join(ROOT, "bench", "sweeps", "2026-11-23_krt-drc-reproduction")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, SWEEP)

import reproduce as rep  # noqa: E402

try:
    import pcbnew  # noqa: F401
    HAVE_KICAD = shutil.which("kicad-cli") is not None
except Exception:  # noqa: BLE001
    HAVE_KICAD = False

REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def make_viol(vtype, desc, items):
    return {
        "type": vtype,
        "severity": "error",
        "description": desc,
        "items": [
            {"uuid": u, "description": d, "pos": {"x": x, "y": y}}
            for u, d, x, y in items
        ],
    }


class MatcherAndClassifier(unittest.TestCase):
    def test_parse_violation_metrics(self):
        m1 = rep.parse_violation_metrics({
            "type": "clearance",
            "description": "Clearance violation (pad clearance 1.0160 mm; actual 0.3000 mm)",
        })
        self.assertEqual(m1["required_mm"], 1.016)
        self.assertEqual(m1["actual_mm"], 0.3)
        self.assertEqual(m1["pad_clearance_mm"], 1.016)
        self.assertFalse(m1["is_zero_contact"])

        m2 = rep.parse_violation_metrics({
            "type": "clearance",
            "description": "Clearance violation ( clearance 0.2000 mm; actual 0.0000 mm)",
        })
        self.assertTrue(m2["is_zero_contact"])
        self.assertIsNone(m2["pad_clearance_mm"])

        m3 = rep.parse_violation_metrics({
            "type": "shorting_items",
            "description": "Items shorting two nets (nets <no net> and GND)",
        })
        self.assertTrue(m3["is_zero_contact"])

    def test_diff_separates_exact_uuid_only_type_flip_and_true_new(self):
        poly_u = "977551d5-4fec-461a-bbe5-47b5f15f9e0c"
        before = [
            make_viol("clearance", "Clearance violation (pad clearance 0.0508 mm; actual 0.0000 mm)", [
                ("pad-1", "Pad 2 [NetA] of U2 on F.Cu", 132.79, 96.69),
                (poly_u, "Polygon [<no net>] of U2 on F.Cu", 134.44, 97.59),
            ]),
            make_viol("clearance", "Clearance violation ( clearance 0.2000 mm; actual 0.0000 mm)", [
                ("trk-old-1", "Track [NetA] on F.Cu, length 0.2828 mm", 134.8, 97.8),
                (poly_u, "Polygon [<no net>] of U2 on F.Cu", 134.44, 97.59),
            ]),
            make_viol("clearance", "Clearance violation (pad clearance 1.0160 mm; actual 0.3000 mm)", [
                ("fid-1", "Pad Fid1 [<no net>] of Ref* on F.Cu", 141.2, 95.9),
                ("trk-old-2", "Track [NetB] on F.Cu, length 2.2000 mm", 140.3, 95.7),
            ]),
        ]
        after = [
            # Exact same UUID + geometry
            before[0],
            # Same geometry, new track UUID AND type flipped clearance(0.0) -> shorting_items
            make_viol("shorting_items", "Items shorting two nets (nets <no net> and NetA)", [
                ("trk-new-1", "Track [NetA] on F.Cu, length 0.2828 mm", 134.8, 97.8),
                (poly_u, "Polygon [<no net>] of U2 on F.Cu", 134.44, 97.59),
            ]),
            # Same geometry and type, new track UUID only
            make_viol("clearance", "Clearance violation (pad clearance 1.0160 mm; actual 0.3000 mm)", [
                ("fid-1", "Pad Fid1 [<no net>] of Ref* on F.Cu", 141.2, 95.9),
                ("trk-new-2", "Track [NetB] on F.Cu, length 2.2000 mm", 140.3, 95.7),
            ]),
            # Genuinely new violation
            make_viol("solder_mask_bridge", "Rear solder mask aperture bridges items with different nets", [
                ("seg-mask", "Segment of RP3 on B.Mask", 149.472, 77.311),
                ("trk-new-3", "Track [/power/P3V3] on B.Cu, length 0.3000 mm", 149.8797, 76.4),
            ]),
        ]
        diff = rep.diff_violation_lists(after, before)
        c = diff["counts"]
        self.assertEqual(c["matched_exact_uuid_and_geometry"], 1)
        self.assertEqual(c["matched_geometry_uuid_only_diff"], 1)
        self.assertEqual(c["matched_geometry_zero_contact_type_flip"], 1)
        self.assertEqual(c["new_by_geometry"], 1)
        self.assertEqual(c["gone_by_geometry"], 0)
        self.assertEqual(c["new_by_uuid"], 3)
        self.assertEqual(c["gone_by_uuid"], 2)

    def test_tracks_and_clearance_reports_must_match_before_calling_a_change_uuid_only(self):
        old = make_viol("clearance", "Clearance violation (pad clearance 0.7000 mm; actual 0.3500 mm)",
                        [("old", "Track [A] on B.Cu, length 1.1000 mm", 10, 20)])
        for key, first, second in (
            ("item", "1.1000", "0.3000"),
            ("rule", "pad clearance", "netclass clearance"),
            ("required", "0.7000", "0.8000"),
            ("actual", "0.3500", "0.2500"),
        ):
            for uuid in ("old", "new"):
                with self.subTest(change=key, uuid=uuid):
                    desc = old["description"].replace(first, second)
                    item = old["items"][0]["description"].replace(first, second)
                    new = make_viol("clearance", desc, [(uuid, item, 10, 20)])
                    counts = rep.diff_violation_lists([new], [old])["counts"]
                    self.assertEqual((counts["new_by_geometry"], counts["gone_by_geometry"]), (1, 1))

    def test_diff_exact_uuid_match_not_stolen_by_reordered_duplicate(self):
        # Regression check: if two violations have identical geometry, an earlier UUID-only
        # candidate in `after` must not steal the exact-UUID match belonging to a later entry.
        b_diff = make_viol("solder_mask_bridge", "Bridge", [("seg", "Segment of RP3 on B.Mask", 1.0, 2.0), ("t-old", "Track [N] on B.Cu", 3.0, 4.0)])
        b_same = make_viol("solder_mask_bridge", "Bridge", [("seg", "Segment of RP3 on B.Mask", 1.0, 2.0), ("t-keep", "Track [N] on B.Cu", 3.0, 4.0)])
        a_new = make_viol("solder_mask_bridge", "Bridge", [("seg", "Segment of RP3 on B.Mask", 1.0, 2.0), ("t-new", "Track [N] on B.Cu", 3.0, 4.0)])
        diff = rep.diff_violation_lists([a_new, b_same], [b_diff, b_same])
        self.assertEqual(diff["counts"]["matched_exact_uuid_and_geometry"], 1)
        self.assertEqual(diff["counts"]["matched_geometry_uuid_only_diff"], 1)
        self.assertEqual(diff["counts"]["new_by_geometry"], 0)

    def test_classify_causes(self):
        v_poly = rep.violation_record(make_viol("shorting_items", "Items shorting two nets", [
            ("p", "Polygon [<no net>] of AE1 on F.Cu", 88.975, 74.78),
            ("t", "Track [GND] on F.Cu, length 1.0000 mm", 89.1, 78.8203),
        ]))
        v_pad = rep.violation_record(make_viol("hole_clearance", "Hole clearance violation (pad clearance 0.7000 mm; actual 0.5053 mm)", [
            ("p", "Pad 1 [/power/VBAT] of BAT1 on B.Cu", 172.485, 105.87),
            ("v", "Via [GND] on F.Cu - B.Cu", 169.9797, 104.6),
        ]))
        v_mask = rep.violation_record(make_viol("solder_mask_bridge", "Rear solder mask aperture bridges items with different nets", [
            ("m", "Segment of RP1 on B.Mask", 152.281, 96.361),
            ("t", "Track [/power/P1V1] on B.Cu, length 0.7000 mm", 152.9797, 96.7),
        ]))
        v_other = rep.violation_record(make_viol("courtyards_overlap", "Courtyards overlap", [
            ("a", "Footprint U1", 10.0, 10.0),
        ]))
        self.assertEqual(rep.classify_cause(v_poly), "fp_copper_polygon_touching_pad_omitted")
        self.assertEqual(rep.classify_cause(v_pad), "per_pad_local_clearance_dropped_by_dsn")
        self.assertEqual(rep.classify_cause(v_mask), "fp_mask_opening_touching_pad_omitted")
        self.assertEqual(rep.classify_cause(v_other), "unclassified")

    def test_cli_compare_and_diff_runs(self):
        with tempfile.TemporaryDirectory() as d:
            orig = os.path.join(d, "orig.drc.json")
            unr = os.path.join(d, "unr.drc.json")
            rt_a = os.path.join(d, "rt_a.drc.json")
            rt_b = os.path.join(d, "rt_b.drc.json")
            base_v = make_viol("clearance", "Clearance violation ( clearance 0.2000 mm; actual 0.0000 mm)", [
                ("p1", "Pad 2 [NetA] of U2 on F.Cu", 1.0, 2.0),
                ("poly", "Polygon [<no net>] of U2 on F.Cu", 3.0, 4.0),
            ])
            new_a = make_viol("clearance", "Clearance violation ( clearance 0.2000 mm; actual 0.0000 mm)", [
                ("trk-a", "Track [NetA] on F.Cu, length 1.0000 mm", 5.0, 6.0),
                ("poly", "Polygon [<no net>] of U2 on F.Cu", 3.0, 4.0),
            ])
            new_b = make_viol("shorting_items", "Items shorting two nets (nets <no net> and NetA)", [
                ("trk-b", "Track [NetA] on F.Cu, length 1.0000 mm", 5.0, 6.0),
                ("poly", "Polygon [<no net>] of U2 on F.Cu", 3.0, 4.0),
            ])
            for path, vs in ((orig, [base_v]), (unr, [base_v]), (rt_a, [base_v, new_a]), (rt_b, [base_v, new_b])):
                with open(path, "w", encoding="utf-8") as f:
                    json.dump({"kicad_version": "10.0.8", "violations": vs}, f)

            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(rep.main(["compare", "--original", orig, "--unrouted", unr, "--routed", rt_a]), 0)
            cmp_out = json.loads(buf.getvalue())
            self.assertEqual(cmp_out["new_by_cause"], {"fp_copper_polygon_touching_pad_omitted": 1})
            self.assertEqual(cmp_out["stripped_vs_original"]["counts"]["new_by_geometry"], 0)

            buf2 = io.StringIO()
            with contextlib.redirect_stdout(buf2):
                self.assertEqual(rep.main([
                    "diff-runs", "--base-a", unr, "--run-a", rt_a, "--base-b", unr, "--run-b", rt_b
                ]), 0)
            diff_out = json.loads(buf2.getvalue())
            self.assertEqual(diff_out["matched_geometry_zero_contact_type_flip"], 1)
            self.assertEqual(diff_out["new_by_geometry"], 0)
            self.assertEqual(len(rep.sha256_file(orig)), 64)

            # Error+warning reports include warning rows (e.g. via_dangling); error-only
            # reproduction ignores them by default while include_warnings=True keeps them.
            warn_v = {
                "type": "via_dangling",
                "severity": "warning",
                "description": "Via is not connected or connected on only one layer",
                "items": [{"uuid": "via-warn", "description": "Via [NetA] on F.Cu - B.Cu", "pos": {"x": 5.0, "y": 6.0}}],
            }
            all_path = os.path.join(d, "rt_all.drc.json")
            with open(all_path, "w", encoding="utf-8") as f:
                json.dump(
                    {
                        "kicad_version": "10.0.9",
                        "included_severities": ["error", "warning"],
                        "violations": [base_v, new_a, warn_v],
                    },
                    f,
                )
            err_only, _ = rep.load_drc_violations(all_path)
            with_warn, _ = rep.load_drc_violations(all_path, include_warnings=True)
            self.assertEqual(len(err_only), 2)
            self.assertEqual(len(with_warn), 3)
            self.assertEqual(
                rep.compare_board_stages(unr, all_path)["new_by_cause"],
                {"fp_copper_polygon_touching_pad_omitted": 1},
            )

    def test_dsn_clearance_parsing(self):
        # Pad name contains "1016" without any `(clearance 1016)` rule
        dsn = '(padstack "Rect[T]Pad_1016.000000x1016.000000_um" (rule (clearance 200) (clearance 200 (type default_smd))))'
        self.assertEqual(
            rep.dsn_clearance_rules(dsn),
            ["(clearance 200 (type default_smd))", "(clearance 200)"],
        )
        self.assertTrue(rep.dsn_has_clearance(dsn, 200))
        self.assertFalse(rep.dsn_has_clearance(dsn, 1016))
        self.assertTrue(rep.dsn_has_clearance("(rule (clearance 1016))", 1016))


class StoredEvidence(unittest.TestCase):
    def test_evidence_json_accounts_for_all_32_krt_violations(self):
        ev_path = os.path.join(SWEEP, "evidence.json")
        self.assertTrue(os.path.isfile(ev_path), "evidence.json missing")
        with open(ev_path, encoding="utf-8") as f:
            ev = json.load(f)
        self.assertEqual(sorted(ev["boards"].keys()), ["esp_prog", "ulx3s", "watchy"])
        self.assertEqual(len(ev["boards"]["esp_prog"]["confirmed_new_violations"]), 6)
        self.assertEqual(len(ev["boards"]["watchy"]["confirmed_new_violations"]), 6)
        self.assertEqual(len(ev["boards"]["ulx3s"]["confirmed_new_violations"]), 20)
        for name, b in ev["boards"].items():
            self.assertNotIn("unclassified", b["new_by_cause"], name)
            self.assertEqual(sum(b["new_by_cause"].values()), len(b["confirmed_new_violations"]), name)
            self.assertEqual(b["stripped_vs_original_counts"]["new_by_geometry"], 0, name)
            self.assertEqual(b["stripped_vs_original_counts"]["gone_by_geometry"], 0, name)
            for key, diff in b["cross_run_diffs_non_mask_bridge"].items():
                self.assertEqual(diff["new_by_geometry"], 0, f"{name} {key} non-mask-bridge")
                self.assertEqual(diff["gone_by_geometry"], 0, f"{name} {key} non-mask-bridge")
            if name in ("esp_prog", "watchy"):
                for key, diff in b["cross_run_diffs"].items():
                    self.assertEqual(diff["new_by_geometry"], 0, f"{name} {key}")
                    self.assertEqual(diff["gone_by_geometry"], 0, f"{name} {key}")
        # On ulx3s, the only cross-run delta between CI 5e1bcc7 and PC 9557422 is KiCad's
        # representative-segment choice for RP3 solder_mask_bridge (all 11 copper/hole items match)
        ulx_delta = ev["boards"]["ulx3s"]["cross_run_delta_details"]["ci_main_vs_pc_baseline"]
        for side in ("only_in_pc", "only_in_ci_main"):
            self.assertEqual(len(ulx_delta[side]), 3)
            for rec in ulx_delta[side]:
                self.assertEqual(rec["type"], "solder_mask_bridge")
                self.assertEqual(rec["cause"], "fp_mask_opening_touching_pad_omitted")
                self.assertTrue(any("RP3 on B.Mask" in it["description"] for it in rec["items"]))

        self.assertFalse(
            ev["boards"]["esp_prog"]["reimport_and_repeat_drc"]["dsn_checks"]["fid1_clearance_1016_in_dsn"]
        )
        self.assertFalse(
            ev["boards"]["ulx3s"]["reimport_and_repeat_drc"]["dsn_checks"]["bat1_clearance_700_in_dsn"]
        )
        self.assertEqual(ev["boards"]["esp_prog"]["new_by_cause"], {
            "fp_copper_polygon_touching_pad_omitted": 4,
            "per_pad_local_clearance_dropped_by_dsn": 2,
        })
        self.assertEqual(ev["boards"]["watchy"]["new_by_cause"], {
            "fp_copper_polygon_touching_pad_omitted": 6,
        })
        self.assertEqual(ev["boards"]["ulx3s"]["new_by_cause"], {
            "fp_copper_polygon_touching_pad_omitted": 5,
            "fp_mask_opening_touching_pad_omitted": 9,
            "per_pad_local_clearance_dropped_by_dsn": 6,
        })

    def test_fixtures_exist(self):
        fdir = os.path.join(SWEEP, "fixtures")
        for name in (
            "case1a_fp_copper_poly_crossing.kicad_pcb",
            "case1a_fp_copper_poly_crossing.routed.kicad_pcb",
            "case1a_fp_copper_poly_crossing.ses",
            "case1b_pad_enclosed_fp_copper_poly.kicad_pcb",
            "case1b_pad_enclosed_fp_copper_poly.routed.kicad_pcb",
            "case2_per_pad_local_clearance.kicad_pcb",
            "case2_per_pad_local_clearance.routed.kicad_pcb",
            "case3_fp_mask_opening_touching_pad.kicad_pcb",
            "case3_fp_mask_opening_touching_pad.routed.kicad_pcb",
        ):
            self.assertTrue(os.path.isfile(os.path.join(fdir, name)), name)


class LiveFixtures(unittest.TestCase):
    def setUp(self):
        if not HAVE_KICAD:
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but KiCad (pcbnew + kicad-cli) is not available")
            self.skipTest("KiCad (pcbnew + kicad-cli) not available")

    def test_reduced_cases_reproduce_in_kicad(self):
        res = rep.verify_fixtures()

        c1a = res["case1a_fp_copper_poly_crossing"]
        self.assertEqual(c1a["tmp_keepouts_added"], 1)
        self.assertTrue(c1a["dsn_has_keepout"])
        self.assertEqual(c1a["dsn_keepouts"], ['"kr_graphic|copper|U1|F.Cu"'])
        self.assertEqual(c1a["new_by_cause"], {"fp_copper_polygon_touching_pad_omitted": 2})
        # Re-importing the exact same .ses gives the same geometry and the same UUIDs (item 277).
        reimp = c1a["reimport_check"]["counts"]
        self.assertEqual(reimp["new_by_geometry"], 0)
        self.assertEqual(reimp["gone_by_geometry"], 0)
        self.assertEqual(reimp["matched_geometry_uuid_only_diff"], 0)
        self.assertEqual(
            reimp["matched_exact_uuid_and_geometry"] + reimp["matched_geometry_zero_contact_type_flip"],
            2,
        )

        c1b = res["case1b_pad_enclosed_fp_copper_poly"]
        self.assertEqual(c1b["tmp_keepouts_added"], 1)
        self.assertTrue(c1b["dsn_has_keepout"])
        self.assertEqual(c1b["dsn_keepouts"], ['"kr_graphic|copper|AE1|F.Cu"'])
        self.assertEqual(c1b["new_by_cause"], {"fp_copper_polygon_touching_pad_omitted": 1})

        c2 = res["case2_per_pad_local_clearance"]
        self.assertFalse(c2["dsn_has_clearance_1016"])
        self.assertEqual(c2["project_rules"], [])
        self.assertEqual(c2["new_by_cause"], {"per_pad_local_clearance_dropped_by_dsn": 3})
        self.assertEqual(c2["new_types"], ["clearance", "clearance", "hole_clearance"])

        c3 = res["case3_fp_mask_opening_touching_pad"]
        self.assertEqual(c3["tmp_keepouts_added"], 1)
        self.assertTrue(c3["dsn_has_keepout"])
        self.assertEqual(c3["dsn_keepouts"], ['"kr_graphic|mask|JP1|B.Mask"'])
        self.assertGreaterEqual(c3["new_by_cause"].get("fp_mask_opening_touching_pad_omitted", 0), 1)
        self.assertTrue(all(t == "solder_mask_bridge" for t in c3["new_types"]))

        # Also exercise the verify-fixtures CLI subcommand
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            self.assertEqual(rep.main(["verify-fixtures"]), 0)
        cli_out = json.loads(buf.getvalue())
        self.assertEqual(sorted(cli_out.keys()), sorted(res.keys()))


if __name__ == "__main__":
    unittest.main()
