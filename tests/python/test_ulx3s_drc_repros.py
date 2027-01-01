# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Steps 08 and 14 (ulx3s): DRC identity matching and clean-room violation reproductions.

Offline tests verify the ulx3s DRC identity record, geometric arithmetic for every BAT1 and
RP1/RP2/RP3 violation, UUID-vs-geometry matching across SES re-imports, and the contents
of the three clean-room reproduction boards. Where KiCad (pcbnew + kicad-cli) is installed,
live tests verify that native DSN omits BAT1's clearance, the bridge carries it, and NC-jumper copper/mask
graphics are skipped, and that KiCad 10 DRC reproduces each confirmed cause (and its clean outer-corner
avoidance) on the clean-room boards.
"""
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from collections import Counter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
SWEEP = os.path.join(ROOT, "bench", "sweeps", "2026-11-23_ulx3s-drc-reduction")
REPROS = os.path.join(SWEEP, "repros")
IDENTITIES_PATH = os.path.join(SWEEP, "ulx3s_drc_identities.json")
CONDITIONAL_LAND = os.path.join(ROOT, "bench", "sweeps", "2026-11-23_per-pad-clearance-qualification",
                                "conditional-land")
# Unmodified clean-room pair from #92, commit d78e16a.
FIDUCIAL_FIXTURE = os.path.join(ROOT, "bench", "sweeps", "2026-11-23_krt-drc-reproduction", "fixtures",
                                "case2_per_pad_local_clearance")

sys.path.insert(0, os.path.join(ROOT, "tools"))
import kicad_roundtrip as kr  # noqa: E402

try:
    import pcbnew  # noqa: F401
    HAVE_PCBNEW = True
except Exception:  # noqa: BLE001
    HAVE_PCBNEW = False


def find_kicad_cli():
    exe = shutil.which("kicad-cli")
    if exe:
        return exe
    for cand in (r"C:\Program Files\KiCad\10.0\bin\kicad-cli.exe", r"C:\Program Files\KiCad\bin\kicad-cli.exe"):
        if os.path.isfile(cand):
            return cand
    return None


KICAD_CLI = find_kicad_cli()
HAVE_KICAD = HAVE_PCBNEW and KICAD_CLI is not None


def _extract_net(desc):
    m = re.search(r"\[([^\]]+)\]", desc or "")
    return m.group(1) if m else ""


def geometric_signature(v):
    """Location-, rule-, and description-based DRC identity invariant to track/via UUID re-minting."""
    items = sorted(
        (
            it.get("description", ""),
            round(float((it.get("pos") or {}).get("x", 0.0)), 3),
            round(float((it.get("pos") or {}).get("y", 0.0)), 3),
        )
        for it in v.get("items", [])
    )
    return (v.get("type", ""), v.get("description", ""), tuple(items))


def aperture_signature(v):
    """Coarser identity for solder_mask_bridge against a mask graphic: (type, mask_uuid, item_kind, net).

    KiCad 10 can pick different segments of the same net touching a bridged mask aperture across
    SES re-imports; matching by mask aperture UUID and copper net keeps those entries stable.
    """
    if v.get("type") != "solder_mask_bridge":
        return geometric_signature(v)
    mask_u, cu_kind, cu_net = "", "", ""
    for it in v.get("items", []):
        d = it.get("description", "")
        if d.endswith((" on F.Mask", " on B.Mask")):
            mask_u = it.get("uuid", "")
        else:
            cu_kind = d.split(" ", 1)[0]
            cu_net = _extract_net(d)
    if not mask_u:
        return geometric_signature(v)
    return ("solder_mask_bridge", mask_u, cu_kind, cu_net)


def classify_reimport_diff(base_violations, routed_a, routed_b):
    """Compare two DRC violation lists for the same routed copper across a SES re-import."""
    u_a = Counter(kr.uuid_violation_signature(v) for v in routed_a)
    u_b = Counter(kr.uuid_violation_signature(v) for v in routed_b)
    g_a = Counter(geometric_signature(v) for v in routed_a)
    g_b = Counter(geometric_signature(v) for v in routed_b)
    ap_a = Counter(aperture_signature(v) for v in routed_a)
    ap_b = Counter(aperture_signature(v) for v in routed_b)
    base_u = Counter(kr.uuid_violation_signature(v) for v in base_violations)

    # New violations in A whose UUID signature already existed in baseline (multiplicity increase)
    rem = Counter(base_u)
    mult_inc = 0
    for v in routed_a:
        s = kr.uuid_violation_signature(v)
        if rem[s] > 0:
            rem[s] -= 1
        elif base_u[s] > 0:
            mult_inc += 1

    def difference(a, b):
        return {"only_a": sum((a - b).values()), "only_b": sum((b - a).values())}

    return {
        "uuid": difference(u_a, u_b),
        "geometry": difference(g_a, g_b),
        "aperture_and_net": difference(ap_a, ap_b),
        "multiplicity_increases": mult_inc,
    }


def _run_drc(pcb_path, out_json):
    proc = subprocess.run(
        [KICAD_CLI, "pcb", "drc", "--format", "json", "--severity-error", "--output", out_json, pcb_path],
        capture_output=True,
        text=True,
        check=False,
    )
    if proc.returncode != 0 or not os.path.exists(out_json):
        raise AssertionError(f"kicad-cli drc failed ({proc.returncode}): {proc.stderr}")
    with open(out_json, encoding="utf-8") as f:
        return json.load(f)


def _append_board_items(src_pcb, dst_pcb, extra_sexpr, replacements=()):
    with open(src_pcb, encoding="utf-8") as f:
        text = f.read()
    for old, new in replacements:
        assert old in text, f"missing {old!r}"
        text = text.replace(old, new)
    idx = text.rfind(")")
    assert idx > 0
    out = text[:idx] + extra_sexpr + "\n)\n"
    with open(dst_pcb, "w", encoding="utf-8") as f:
        f.write(out)
    return dst_pcb


class OfflineEvidenceAndMatchers(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(IDENTITIES_PATH, encoding="utf-8") as f:
            cls.doc = json.load(f)

    def test_identities_accounting_and_board_sha256(self):
        pcb = os.path.join(ROOT, "bench", "corpus", "krt", "ulx3s.kicad_pcb")
        with open(pcb, "rb") as f:
            sha = hashlib.sha256(f.read()).hexdigest()
        self.assertEqual(self.doc["board_sha256"], sha)
        self.assertFalse(self.doc["has_project_file"])
        self.assertFalse(self.doc["has_custom_rules_file"])

        entries = self.doc["new_violations"]
        self.assertEqual(len(entries), 20)
        by_type = Counter(e["type"] for e in entries)
        self.assertEqual(
            dict(by_type),
            {"clearance": 8, "shorting_items": 1, "hole_clearance": 2, "solder_mask_bridge": 9},
        )
        self.assertEqual(
            self.doc["cause_summary"],
            {
                "bat1_local_pad_clearance_copper": 4,
                "bat1_local_pad_clearance_hole": 2,
                "nc_jumper_copper_poly_clearance": 4,
                "nc_jumper_copper_poly_short": 1,
                "nc_jumper_mask_bridge_track": 6,
                "nc_jumper_mask_bridge_multiplicity": 3,
            },
        )
        self.assertEqual(sum(self.doc["cause_summary"].values()), 20)
        # All 20 match both CI and Windows re-import by aperture+net
        self.assertTrue(all(e["matches_ci_by_aperture_and_net"] for e in entries))
        self.assertTrue(all(e["matches_reimport_by_aperture_and_net"] for e in entries))

    def test_cross_run_and_cap_comparison_consistency(self):
        win = self.doc["runs"]["windows_baseline_9557422"]
        ci = self.doc["runs"]["ci_benchmark_45143482009"]
        cap = self.doc["runs"]["historical_capped_first_look_94b14aa"]

        for key in ("kicad_routed", "kicad_connections", "router_routed", "router_connections",
                    "expansions", "searches", "tracks", "vias", "stripped_drc_total", "routed_drc_total",
                    "new_drc_total", "new_drc_by_type"):
            self.assertEqual(win[key], ci[key], key)

        # The capped screen recorded the baseline total and stopped at 259/827 with 12 new violations.
        self.assertEqual(cap["stripped_drc_total"], win["stripped_drc_total"])
        self.assertTrue(cap["stopped_early"])
        self.assertFalse(win["stopped_early"])
        self.assertEqual(cap["new_drc_total"], 12)
        self.assertEqual(win["new_drc_total"] - cap["new_drc_total"], 8)

        cmp = self.doc["drc_cross_comparisons"]
        self.assertEqual(cmp["original_vs_stripped"]["uuid"], {"only_a": 0, "only_b": 0})
        self.assertEqual(cmp["windows_routed_vs_reimported_same_ses"]["uuid"], {"only_a": 17, "only_b": 17})
        self.assertEqual(cmp["windows_routed_vs_reimported_same_ses"]["geometry"], {"only_a": 3, "only_b": 3})
        self.assertEqual(cmp["windows_routed_vs_reimported_same_ses"]["aperture_and_net"], {"only_a": 0, "only_b": 0})
        self.assertEqual(cmp["windows_routed_vs_ci_routed"]["aperture_and_net"], {"only_a": 0, "only_b": 0})

    def test_review_reimports_preserve_both_directions_and_mask_multiplicity(self):
        samples = self.doc["review_reimports"]["samples"]
        self.assertEqual([s["new_against_stripped"] for s in samples], [24, 20, 24])
        for sample in samples:
            added = sum(sample["new_by_type"].values())
            self.assertEqual(added, sample["new_against_stripped"])
            self.assertEqual(283 + added - sample["gone_against_stripped"], sample["routed_total"])
            diff = sample["compared_with_saved_routed"]
            for key in ("uuid", "geometry"):
                self.assertEqual(303 + diff[key]["only_b"] - diff[key]["only_a"], sample["routed_total"])
            removed = sum(diff["aperture_or_geometry_only_in_saved"].values())
            gained = sum(diff["aperture_or_geometry_only_in_reimport"].values())
            self.assertEqual(303 + gained - removed, sample["routed_total"])

    def test_bat1_copper_and_hole_clearance_geometry_math(self):
        # BAT1 Pad 1 (21cf6b4c) center (172.485, 105.87), spans x=[170.635, 174.335], y=[104.12, 107.62]
        by_id = {e["id"]: e for e in self.doc["new_violations"]}
        # Via annular ring = (0.60 - 0.30)/2 = 0.15 mm => hole_clearance = via_copper_clearance + 0.15
        self.assertAlmostEqual(by_id["ulx3s-02"]["actual_mm"] + 0.15, by_id["ulx3s-11"]["actual_mm"], places=4)
        self.assertAlmostEqual(by_id["ulx3s-08"]["actual_mm"] + 0.15, by_id["ulx3s-10"]["actual_mm"], places=4)
        # All 6 BAT1 clearances satisfy board default (0.20 copper / 0.25 hole) and fail 0.70 override
        for eid in ("ulx3s-01", "ulx3s-02", "ulx3s-07", "ulx3s-08"):
            self.assertEqual(by_id[eid]["required_mm"], 0.7)
            self.assertGreaterEqual(by_id[eid]["actual_mm"], 0.2)
            self.assertLess(by_id[eid]["actual_mm"], 0.7)
        for eid in ("ulx3s-10", "ulx3s-11"):
            self.assertEqual(by_id[eid]["required_mm"], 0.7)
            self.assertGreaterEqual(by_id[eid]["actual_mm"], 0.25)
            self.assertLess(by_id[eid]["actual_mm"], 0.7)

    def test_rp1_short_physical_overlap_math(self):
        # RP1 center (152.281, 97.361) rot -90 => fp_poly x_min = 152.281 - 0.5 - 0.05 = 151.731
        by_id = {e["id"]: e for e in self.doc["new_violations"]}
        short = by_id["ulx3s-06"]
        self.assertEqual(short["type"], "shorting_items")
        self.assertEqual(short["validity"], "valid_physical_short")
        seg = next(it["routed_geometry"] for it in short["items"] if "routed_geometry" in it)
        track_x_max = seg["start_mm"][0] + seg["width_mm"] / 2.0
        poly_x_min = 152.281 - 0.5 - 0.05
        self.assertGreater(track_x_max, poly_x_min)
        self.assertAlmostEqual(track_x_max - poly_x_min, 0.0487, places=4)

    def test_cleanroom_repro_files_are_valid_and_third_party_free(self):
        expected = {
            "pad_clearance_copper_and_hole.kicad_pcb": ["(clearance 0.7)", "NET_HI_CLR", "NET_SIG"],
            "nc_jumper_copper_short_and_clearance.kicad_pcb": ["(fp_poly", '(layer "B.Cu")', "NET_A", "NET_B"],
            "nc_jumper_mask_bridge.kicad_pcb": [
                "(fp_poly", "(fp_line", '(layer "B.Mask")', "(allow_soldermask_bridges_in_footprints no)",
            ],
        }
        forbidden = ("emard", "radiona", "fer", "keystone", "lfe5bg381")
        for fname, must_have in expected.items():
            path = os.path.join(REPROS, fname)
            self.assertTrue(os.path.isfile(path), fname)
            with open(path, encoding="utf-8") as f:
                text = f.read()
            tree = kr.sexpr_parse(text)
            self.assertEqual(len(tree), 1)
            self.assertEqual(tree[0][0], "kicad_pcb")
            for tok in must_have:
                self.assertIn(tok, text, f"{fname} missing {tok}")
            low = text.lower()
            for bad in forbidden:
                self.assertIsNone(re.search(r"\b" + re.escape(bad) + r"\b", low), f"{fname} must not contain third-party token {bad}")

    def test_reimport_diff_classifier_helper(self):
        base = [{
            "type": "solder_mask_bridge",
            "description": "Rear solder mask aperture bridges items with different nets",
            "items": [
                {"uuid": "mask-1", "pos": {"x": 10.0, "y": 20.0}, "description": "Segment of JP on B.Mask"},
                {"uuid": "pad-1", "pos": {"x": 10.0, "y": 20.1}, "description": "Pad 1 [NET_A] of JP on B.Cu"},
            ],
        }]
        routed_a = base + [
            base[0],  # multiplicity increase on pre-existing UUID pair
            {
                "type": "clearance",
                "description": "Clearance violation (pad clearance 0.7000 mm; actual 0.3500 mm)",
                "items": [
                    {"uuid": "pad-bat", "pos": {"x": 105.0, "y": 105.0}, "description": "Pad 1 [V] of J1 on B.Cu"},
                    {"uuid": "via-a", "pos": {"x": 102.5, "y": 105.0}, "description": "Via [S] on F.Cu - B.Cu"},
                ],
            },
            {
                "type": "solder_mask_bridge",
                "description": "Rear solder mask aperture bridges items with different nets",
                "items": [
                    {"uuid": "mask-1", "pos": {"x": 10.0, "y": 20.0}, "description": "Segment of JP on B.Mask"},
                    {"uuid": "trk-a1", "pos": {"x": 10.5, "y": 20.5}, "description": "Track [NET_A] on B.Cu, length 1.1 mm"},
                ],
            },
        ]
        routed_b = base + [
            base[0],
            {
                "type": "clearance",
                "description": "Clearance violation (pad clearance 0.7000 mm; actual 0.3500 mm)",
                "items": [
                    {"uuid": "pad-bat", "pos": {"x": 105.0, "y": 105.0}, "description": "Pad 1 [V] of J1 on B.Cu"},
                    {"uuid": "via-b", "pos": {"x": 102.5, "y": 105.0}, "description": "Via [S] on F.Cu - B.Cu"},
                ],
            },
            {
                "type": "solder_mask_bridge",
                "description": "Rear solder mask aperture bridges items with different nets",
                "items": [
                    {"uuid": "mask-1", "pos": {"x": 10.0, "y": 20.0}, "description": "Segment of JP on B.Mask"},
                    {"uuid": "trk-b2", "pos": {"x": 10.2, "y": 19.4}, "description": "Track [NET_A] on B.Cu, length 0.3 mm"},
                ],
            },
        ]
        res = classify_reimport_diff(base, routed_a, routed_b)
        self.assertEqual(res["uuid"], {"only_a": 2, "only_b": 2})
        self.assertEqual(res["geometry"], {"only_a": 1, "only_b": 1})
        self.assertEqual(res["aperture_and_net"], {"only_a": 0, "only_b": 0})
        self.assertEqual(res["multiplicity_increases"], 1)
        # Item 845 physical violation_signature stays geometry-based while uuid_violation_signature tracks UUIDs.
        self.assertEqual(kr.violation_signature(routed_a[2]), kr.violation_signature(routed_b[2]))
        self.assertNotEqual(kr.uuid_violation_signature(routed_a[2]), kr.uuid_violation_signature(routed_b[2]))
        gained = classify_reimport_diff(base, routed_a, routed_a + [base[0]])
        for identity in ("uuid", "geometry", "aperture_and_net"):
            self.assertEqual(gained[identity], {"only_a": 0, "only_b": 1})


class LiveKiCadCleanRoomRepros(unittest.TestCase):
    def setUp(self):
        if not HAVE_KICAD:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("KR_REQUIRE_LIVE needs KiCad pcbnew and kicad-cli")
            self.skipTest("requires KiCad pcbnew and kicad-cli")

    def test_pad_clearance_07_omitted_in_dsn_and_triggers_copper_and_hole_drc(self):
        src = os.path.join(REPROS, "pad_clearance_copper_and_hole.kicad_pcb")
        with tempfile.TemporaryDirectory() as td:
            _, dsn = kr.prepare(src, td)
            with open(dsn, encoding="utf-8") as f:
                dsn_text = f.read()
            # Ordinary DSN rules stay identical; only the physical pad's record gains 700 um.
            native = os.path.join(td, "raw.dsn")
            self.assertTrue(pcbnew.ExportSpecctraDSN(pcbnew.LoadBoard(src), native))
            with open(native, encoding="utf-8") as f:
                self.assertNotIn("HR_PAD_V1_", f.read())
            self.assertEqual(dsn_text.count("HR_PAD_V1_"), 1)
            self.assertIn('HR_PAD_V1_a0000001-0000-4000-8000-000000000013 "(700 4e45545f48495f434c52 (polygon 3', dsn_text)
            self.assertEqual(re.findall(r"\(clearance\s+([^)\s]+)", dsn_text), ["200", "50", "200"])

            # Place a track + through-via at 0.65 mm center-to-pad-edge (legal for 0.20/0.25, fails 0.70)
            routed = _append_board_items(
                src,
                os.path.join(td, "routed.kicad_pcb"),
                '\t(segment (start 98 105) (end 102.5 105) (width 0.2) (layer "B.Cu") (net 2) '
                '(uuid "a1000001-0000-4000-8000-000000000001"))\n'
                '\t(via (at 102.5 105) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2) '
                '(uuid "a1000001-0000-4000-8000-000000000002"))\n'
                '\t(segment (start 102.5 105) (end 102.5 112) (width 0.2) (layer "F.Cu") (net 2) '
                '(uuid "a1000001-0000-4000-8000-000000000003"))',
            )
            # Copy to temp dir so kicad-cli never writes a .kicad_prl sidecar into the repository.
            base_pcb = os.path.join(td, "base.kicad_pcb")
            shutil.copyfile(src, base_pcb)
            base_drc = _run_drc(base_pcb, os.path.join(td, "base.drc.json"))
            rtd_drc = _run_drc(routed, os.path.join(td, "rtd.drc.json"))
            self.assertEqual(len(base_drc["violations"]), 0)
            by_type = Counter(v["type"] for v in rtd_drc["violations"])
            self.assertEqual(dict(by_type), {"clearance": 2, "hole_clearance": 1})
            self.assertTrue(all("pad clearance 0.7000 mm" in v["description"] for v in rtd_drc["violations"]))

    def test_conditional_pad_land_on_inner_layer(self):
        pad_id = "a0000001-0000-4000-8000-000000000013"
        foreign_id = "b0000001-0000-4000-8000-000000000002"
        expected = [f"(circle {i} 3000 105000 -105000)" for i in range(4)]
        for name in ("stripped", "foreign", "connected"):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as td:
                src = os.path.join(CONDITIONAL_LAND, name + ".kicad_pcb")
                board = pcbnew.LoadBoard(src)
                board.BuildConnectivity()
                pad = next(p for p in board.GetPads() if p.m_Uuid.AsString() == pad_id)
                layers = list(board.GetEnabledLayers().CuStack())
                flashed = [True, name == "connected", False, True]
                self.assertEqual([pad.FlashLayer(layer) for layer in layers], flashed)
                bridged = os.path.join(td, "bridged.dsn")
                kr.export_dsn(pcbnew, board, bridged)
                self.assertEqual([pad.FlashLayer(layer) for layer in layers], flashed)
                with open(bridged, encoding="utf-8") as f:
                    records = [line for line in f if "HR_PAD_V1_" in line]
                self.assertEqual(len(records), 1)
                self.assertIn(pad_id + ' "(700 4e45545f48495f434c52 ', records[0])
                self.assertEqual(re.findall(r"\(circle [^()]+\)", records[0]), expected)
                path = os.path.join(td, name + ".kicad_pcb")
                shutil.copyfile(src, path)
                live = _run_drc(path, os.path.join(td, "live.json"))
                with open(os.path.join(CONDITIONAL_LAND, name + ".json"), encoding="utf-8") as f:
                    archived = json.load(f)
                for report in (live, archived):
                    hits = [v["description"] for v in report["violations"] if v["type"] == "clearance"
                            and {i["uuid"] for i in v["items"]} == {pad_id, foreign_id}]
                    self.assertEqual(hits, ["Clearance violation (pad clearance 0.7000 mm; actual 0.4000 mm)"]
                                     if name == "connected" else [])

    def test_conditional_pad_land_preserves_non_circular_layer_contour(self):
        pad_id = "a0000001-0000-4000-8000-000000000013"
        smd_id = "a0000001-0000-4000-8000-000000000023"
        side_id = "b0000001-0000-4000-8000-000000000002"
        corner_id = "b0000001-0000-4000-8000-000000000003"
        probe = ('(segment (start 102.95 103.85) (end 102 103.85) (width 0.2) (layer "In1.Cu") '
                 f'(net 2) (uuid "{corner_id}"))')
        chamfer = ("(shape roundrect) (roundrect_rratio 0) (chamfer_ratio 0.25) "
                   "(chamfer top_left top_right bottom_left bottom_right)")
        for name, corners in (("foreign", True), ("connected", True), ("connected", False)):
            with self.subTest(name=name, chamfered=corners), tempfile.TemporaryDirectory() as td:
                stack = (f'(padstack (mode custom) (layer "In1.Cu" {chamfer if corners else "(shape rect)"} '
                         '(size 3 1.2)) (layer "In2.Cu" (shape circle) (size 1.6 1.6)) '
                         '(layer "B.Cu" (shape circle) (size 2.4 2.4)))')
                path = os.path.join(td, "probe.kicad_pcb")
                _append_board_items(os.path.join(CONDITIONAL_LAND, name + ".kicad_pcb"), path, probe, [
                    ("(size 3 3)", "(size 2.2 2.2)"),
                    ("(clearance 0.7)", "(clearance 0.7) " + stack),
                    (f'(uuid "{smd_id}")', f'(clearance 0.3) (uuid "{smd_id}")'),
                ])
                board = pcbnew.LoadBoard(path)
                board.BuildConnectivity()
                pad = next(p for p in board.GetPads() if p.m_Uuid.AsString() == pad_id)
                layers = list(board.GetEnabledLayers().CuStack())
                flashes = [True, name == "connected", False, True]
                self.assertEqual([pad.FlashLayer(layer) for layer in layers], flashes)
                dsn = os.path.join(td, "probe.dsn")
                kr.export_dsn(pcbnew, board, dsn)
                self.assertEqual([pad.FlashLayer(layer) for layer in layers], flashes)
                with open(dsn, encoding="utf-8") as f:
                    records = [line.strip() for line in f if "HR_PAD_V1_" in line]
                self.assertEqual(len(records), 2)
                self.assertIn(f'(constant HR_PAD_V1_{smd_id} "(300 4e45545f534947 (circle 3 1000 98000 -105000))")',
                              records)
                land = next(record for record in records if pad_id in record)
                circles = [(0, 2200), (2, 1600), (3, 2400)]
                self.assertEqual(re.findall(r"\(circle [^()]+\)", land),
                                 [f"(circle {i} {size} 105000 -105000)" for i, size in circles])
                self.assertIn("(path hole 800 105000 -105000 105000 -105000)", land)
                polygons = re.findall(r"\(polygon (\d+) 0 ([^()]+)\)", land)
                self.assertEqual([layer for layer, _ in polygons], ["1"])
                xy = iter(map(int, polygons[0][1].split()))
                vertices = list(zip(xy, xy, strict=True))
                expected = ([(103500, -104700), (103800, -104400), (106200, -104400), (106500, -104700),
                             (106500, -105300), (106200, -105600), (103800, -105600), (103500, -105300)]
                            if corners else [(103500, -104400), (106500, -104400),
                                             (106500, -105600), (103500, -105600)])
                # A ring can start at any vertex and run in either direction.
                def edges(ring):
                    return Counter(frozenset(pair) for pair in zip(ring, ring[1:] + ring[:1]))
                self.assertEqual(edges(vertices), edges(expected))

                live = _run_drc(path, os.path.join(td, "probe.drc.json"))
                hits = [(kr.uuid_violation_signature(v), v["description"]) for v in live["violations"]
                        if v["type"] == "clearance" and any(item["uuid"] == pad_id for item in v["items"])]
                expected_hits = []
                if name == "connected":
                    expected_hits.append((f"clearance|{pad_id}|{side_id}", "0.4000"))
                    if not corners:
                        expected_hits.append((f"clearance|{pad_id}|{corner_id}", "0.6778"))
                self.assertCountEqual(hits, [(pair, f"Clearance violation (pad clearance 0.7000 mm; actual {gap} mm)")
                                             for pair, gap in expected_hits])

    def test_same_track_at_native_pad_clearance_threshold(self):
        src = os.path.join(REPROS, "pad_clearance_copper_and_hole.kicad_pcb")
        pad_uuid = "a0000001-0000-4000-8000-000000000013"
        track_uuid = "a0000001-0000-4000-8000-000000000099"
        with tempfile.TemporaryDirectory() as td:
            path = os.path.join(td, "boundary.kicad_pcb")
            for floor, x, layer, hits in [(0.7, 102.35, "B.Cu", 0), (0.7, 102.36, "B.Cu", 1),
                                          (0, 102.36, "B.Cu", 0), (0.7, 102.36, "F.Cu", 0)]:
                with self.subTest(floor=floor, x=x, layer=layer):
                    # Left pad edge 103.15 mm. A 0.2 mm track at x=102.35 leaves exactly 0.7.
                    track = (f'(segment (start {x} 104.4) (end {x} 105.6) (width 0.2) '
                             f'(layer "{layer}") (net 2) (uuid "{track_uuid}"))')
                    _append_board_items(src, path, track, [("(clearance 0.7)", f"(clearance {floor})")])
                    report = _run_drc(path, os.path.join(td, "boundary.drc.json"))
                    pairs = [v for v in report["violations"] if v["type"] == "clearance"
                             and {item.get("uuid") for item in v["items"]} == {pad_uuid, track_uuid}]
                    self.assertEqual(len(pairs), hits)

    def test_physical_pad_identity_on_rotated_duplicate_pins_and_slot(self):
        src = os.path.join(REPROS, "pad_clearance_copper_and_hole.kicad_pcb")
        extra = """
          (pad "1" smd circle (at 3 0 90) (size 1 1) (layers "B.Cu" "B.Mask")
            (net 1 "NET_HI_CLR") (clearance 0.3) (uuid "a0000001-0000-4000-8000-000000000014"))
          (pad "" np_thru_hole oval (at 0 5 90) (size 2 1) (drill oval 2 1) (layers "*.Cu" "*.Mask")
            (clearance 0.4) (uuid "a0000001-0000-4000-8000-000000000015"))
        """
        with tempfile.TemporaryDirectory() as td:
            path = os.path.join(td, "duplicates.kicad_pcb")
            _append_board_items(src, path, "", [
                ("(at 105 105)", "(at 105 105 90)"),
                ('\n\t)\n\t(footprint "cleanroom:SignalPad"', extra + '\n\t)\n\t(footprint "cleanroom:SignalPad"'),
            ])
            # Both saved-board/plugin and stripped-board exports must give identical records.
            export = os.path.join(td, "plugin.dsn")
            kr.export_for_routing(path, export)
            _, stripped = kr.prepare(path, os.path.join(td, "stripped"))
            def records(dsn):
                with open(dsn, encoding="utf-8") as f:
                    return sorted(line.strip() for line in f if "HR_PAD_V1_" in line)
            actual = records(export)
            self.assertEqual(actual, records(stripped))
            self.assertEqual(len(actual), 3)
            self.assertIn('000000000013 "(700 4e45545f48495f434c52 (polygon 3', actual[0])
            self.assertIn('000000000014 "(300 4e45545f48495f434c52 (circle 3 1000 105000 -102000))"', actual[1])
            # The default 0.5 mm edge rule exceeds the rotated slot's 0.4 mm local rule.
            self.assertRegex(actual[2], r'000000000015 "\(500 - \(path hole 1000 110000 -10[45]500 110000 -10[45]500\)\)"')
            self.assertIn("-104500", actual[2])
            self.assertIn("-105500", actual[2])

    def test_front_pad_circle_floor_uses_native_exported_net_name(self):
        src = os.path.join(REPROS, "pad_clearance_copper_and_hole.kicad_pcb")
        board = pcbnew.LoadBoard(src)
        pad = next(p for p in board.GetPads() if p.GetParentFootprint().GetReference() == "TP2")
        pad.SetLocalClearance(275000)
        pad.GetNet().SetNetname('signal "A"')
        with tempfile.TemporaryDirectory() as td:
            dsn = os.path.join(td, "quoted.dsn")
            kr.export_dsn(pcbnew, board, dsn)
            with open(dsn, encoding="utf-8") as f:
                text = f.read()
            net = "signal ''A''"
            self.assertIn('(net "' + net + '"', text)
            self.assertIn(f'HR_PAD_V1_{pad.m_Uuid.AsString()} "(275 {net.encode().hex()} '
                          '(circle 0 1000 102500 -112000))"', text)

    def test_esp_prog_no_net_pad_identity(self):
        board = pcbnew.LoadBoard(os.path.join(ROOT, "bench", "corpus", "krt", "esp_prog.kicad_pcb"))
        target = "a66154ca-f352-4c46-85cc-f8f40e022877"
        other = "2d155a1a-f657-42da-b8d5-213c35dcb349"
        fiducials = {p.m_Uuid.AsString(): p for p in board.GetPads()
                     if p.GetParentFootprint().GetReference() == "Ref*" and p.GetNumber() == "Fid1"}
        self.assertEqual(set(fiducials), {target, other})
        self.assertTrue(all(p.GetNetCode() == 0 for p in fiducials.values()))
        expected = {
            f'(constant HR_PAD_V1_{target} "(1016 - (circle 0 1000 141200 -95900))")',
            f'(constant HR_PAD_V1_{other} "(1016 - (circle 0 1000 118100 -99900))")',
        }
        with tempfile.TemporaryDirectory() as td:
            dsn = os.path.join(td, "esp_prog.dsn")
            kr.export_dsn(pcbnew, board, dsn)
            with open(dsn, encoding="utf-8") as f:
                self.assertEqual({line.strip() for line in f if ' "(1016 ' in line}, expected)
        # Mutate one floor in memory. A ref/pin or empty-net key would affect both.
        fiducials[target].SetLocalClearance(0)
        records = kr.pad_clearance_constants(pcbnew, board)
        self.assertFalse(any(target in line for line in records))
        self.assertTrue(any(line.strip() in expected and other in line for line in records))

    def test_case2_no_net_pad_native_witness(self):
        uuid = "33333333-0001-4000-8000-000000000013"
        with tempfile.TemporaryDirectory() as td:
            for suffix, expected in [(".kicad_pcb", {}), (".routed.kicad_pcb", {"clearance": 2, "hole_clearance": 1})]:
                with self.subTest(suffix=suffix):
                    copy = os.path.join(td, "control.kicad_pcb")
                    shutil.copyfile(FIDUCIAL_FIXTURE + suffix, copy)
                    report = _run_drc(copy, os.path.join(td, "control.drc.json"))
                    self.assertEqual(Counter(v["type"] for v in report["violations"]), expected)
                    for v in report["violations"]:
                        self.assertIn(uuid, {item.get("uuid") for item in v["items"]})
                        self.assertIn("pad clearance 1.0160 mm", v["description"])
            dsn = os.path.join(td, "plugin.dsn")
            kr.export_for_routing(FIDUCIAL_FIXTURE + ".kicad_pcb", dsn)
            with open(dsn, encoding="utf-8") as f:
                self.assertIn(f'(constant HR_PAD_V1_{uuid} "(1016 - (circle 0 1000 110000 -97000))")', f.read())

    def test_routed_local_floor_round_trip(self):
        router = os.environ.get("KR_ROUTER")
        if not router:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("live pad-clearance routing requires KR_ROUTER")
            self.skipTest("requires KR_ROUTER")
        for src in [os.path.join(REPROS, "pad_clearance_copper_and_hole.kicad_pcb"), FIDUCIAL_FIXTURE + ".kicad_pcb"]:
            with self.subTest(board=os.path.basename(src)), tempfile.TemporaryDirectory() as td:
                row = kr.run(src, td, router, [], keep_pours=False)
                self.assertIsNone(row.get("error"), row.get("router_stderr"))
                self.assertEqual(row["router_exit"], 0)
                self.assertEqual(row["router"]["connections_routed"], 1)
                self.assertEqual(row["new_violations"], [])
                self.assertEqual(row["drc"]["unconnected"], 0)

        # Give the conditional land a real destination. The floor must allow its owner
        # to connect while preserving the independent foreign-net connection.
        with tempfile.TemporaryDirectory() as td:
            source = os.path.join(td, "conditional-owner.kicad_pcb")
            owner = """
              (footprint "cleanroom:OwnerDestination" (layer "F.Cu") (at 100 100)
                (uuid "a0000001-0000-4000-8000-000000000040")
                (property "Reference" "TP3" (at 0 0) (layer "F.SilkS") (hide yes))
                (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask")
                  (net 1 "NET_HI_CLR") (uuid "a0000001-0000-4000-8000-000000000043")))
            """
            _append_board_items(os.path.join(CONDITIONAL_LAND, "stripped.kicad_pcb"), source, owner)
            row = kr.run(source, os.path.join(td, "route"), router, [], keep_pours=False)
            self.assertIsNone(row.get("error"), row.get("router_stderr"))
            self.assertEqual((row["router"]["connections_routed"], row["router"]["connections"]), (2, 2))
            self.assertEqual((row["score"]["routed"], row["score"]["connections"]), (2, 2))
            self.assertEqual(row["new_violations"], [])

    def test_nc_jumper_copper_poly_export_and_native_clearance_and_short(self):
        src = os.path.join(REPROS, "nc_jumper_copper_short_and_clearance.kicad_pcb")
        with tempfile.TemporaryDirectory() as td:
            _, dsn = kr.prepare(src, td)
            with open(dsn, encoding="utf-8") as f:
                dsn_text = f.read()
            self.assertEqual(re.findall(r'\(keepout ("[^"]*"|[^()\s]+)', dsn_text),
                             ['"kr_graphic|copper|JP1|B.Cu"'])

            # Copy to temp dir so kicad-cli never writes a .kicad_prl sidecar into the repository.
            base_pcb = os.path.join(td, "base.kicad_pcb")
            shutil.copyfile(src, base_pcb)
            base_drc = _run_drc(base_pcb, os.path.join(td, "base.drc.json"))
            # Track 1: 0.05 mm from <no net> fp_poly (clearance); Track 2: overlaps fp_poly (shorting_items)
            routed = _append_board_items(
                src,
                os.path.join(td, "routed.kicad_pcb"),
                '\t(segment (start 97.0 100.0) (end 99.3 100.0) (width 0.2) (layer "B.Cu") (net 1) '
                '(uuid "b1000001-0000-4000-8000-000000000001"))\n'
                '\t(segment (start 100.4 100.0) (end 103.0 100.0) (width 0.2) (layer "B.Cu") (net 2) '
                '(uuid "b1000001-0000-4000-8000-000000000002"))',
            )
            rtd_drc = _run_drc(routed, os.path.join(td, "rtd.drc.json"))
            base_s = Counter(kr.violation_signature(v) for v in base_drc["violations"])
            new_v = []
            for v in rtd_drc["violations"]:
                s = kr.violation_signature(v)
                if base_s[s] > 0:
                    base_s[s] -= 1
                else:
                    new_v.append(v)
            self.assertEqual(dict(Counter(v["type"] for v in new_v)), {"clearance": 1, "shorting_items": 1})

    def test_nc_jumper_mask_bridge_multiplicity_avoidance_and_rule_toggle(self):
        src = os.path.join(REPROS, "nc_jumper_mask_bridge.kicad_pcb")
        with tempfile.TemporaryDirectory() as td:
            _, dsn = kr.prepare(src, td)
            with open(dsn, encoding="utf-8") as f:
                keepouts = re.findall(r'\(keepout ("[^"]*"|[^()\s]+)', f.read())
            self.assertEqual(sorted(keepouts), ['"kr_graphic|copper|JP2|B.Cu"', '"kr_graphic|mask|JP2|B.Mask"'])

            # Copy to temp dir so kicad-cli never writes a .kicad_prl sidecar into the repository.
            base_pcb = os.path.join(td, "base.kicad_pcb")
            shutil.copyfile(src, base_pcb)
            base_drc = _run_drc(base_pcb, os.path.join(td, "base.drc.json"))
            base_smb = sum(1 for v in base_drc["violations"] if v["type"] == "solder_mask_bridge")
            self.assertEqual(base_smb, 3)

            # Tracks entering the aperture add one mask report for one pad or three for both pads.
            first_track = (
                '\t(segment (start 100.0 97.0) (end 100.0 99.0325) (width 0.2) (layer "B.Cu") (net 1) '
                '(uuid "c1000001-0000-4000-8000-000000000001"))\n'
            )
            one_in = _append_board_items(src, os.path.join(td, "one_in.kicad_pcb"), first_track)
            d_one = _run_drc(one_in, os.path.join(td, "one_in.drc.json"))
            self.assertEqual(sum(v["type"] == "solder_mask_bridge" for v in d_one["violations"]), base_smb + 1)

            both_in = _append_board_items(
                src,
                os.path.join(td, "both_in.kicad_pcb"),
                first_track +
                '\t(segment (start 100.0 100.9675) (end 100.0 103.0) (width 0.2) (layer "B.Cu") (net 2) '
                '(uuid "c1000001-0000-4000-8000-000000000002"))',
            )
            d_in = _run_drc(both_in, os.path.join(td, "both_in.drc.json"))
            self.assertEqual(sum(1 for v in d_in["violations"] if v["type"] == "solder_mask_bridge") - base_smb, 3)

            # 2) Outer-corner tracks clear of B.Mask capsule on both pads -> 0 new solder_mask_bridge
            both_out = _append_board_items(
                src,
                os.path.join(td, "both_out.kicad_pcb"),
                '\t(segment (start 100.55 97.0) (end 100.55 98.45) (width 0.2) (layer "B.Cu") (net 1) '
                '(uuid "c1000001-0000-4000-8000-000000000003"))\n'
                '\t(segment (start 100.55 101.55) (end 100.55 103.0) (width 0.2) (layer "B.Cu") (net 2) '
                '(uuid "c1000001-0000-4000-8000-000000000004"))',
            )
            d_out = _run_drc(both_out, os.path.join(td, "both_out.drc.json"))
            outside = [v for v in d_out["violations"] if v["type"] == "solder_mask_bridge"]
            self.assertEqual(len(outside), base_smb)
            self.assertFalse(any(item["description"].startswith("Track ")
                                 for v in outside for item in v["items"]))

            # 3) allow_soldermask_bridges_in_footprints yes -> 0 solder_mask_bridge total
            allow = _append_board_items(
                src,
                os.path.join(td, "allow.kicad_pcb"),
                '\t(segment (start 100.0 97.0) (end 100.0 99.0325) (width 0.2) (layer "B.Cu") (net 1) '
                '(uuid "c1000001-0000-4000-8000-000000000005"))',
                replacements=[("(allow_soldermask_bridges_in_footprints no)", "(allow_soldermask_bridges_in_footprints yes)")],
            )
            d_allow = _run_drc(allow, os.path.join(td, "allow.drc.json"))
            self.assertEqual(sum(1 for v in d_allow["violations"] if v["type"] == "solder_mask_bridge"), 0)


if __name__ == "__main__":
    unittest.main()
