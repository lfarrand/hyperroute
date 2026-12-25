# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for tools/hard_regions.py, tools/corpus.py hard-region commands, and bench/corpus/hard_regions."""
import io
import json
import os
from pathlib import Path
import random
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import corpus  # noqa: E402
import hard_regions as hr  # noqa: E402

HARD_CORPUS = ROOT / "bench/corpus/hard_regions"


def _sample_board_v9(
    *,
    footprints,
    segments=(),
    arcs=(),
    vias=(),
    zones=(),
    nets=((1, "SIG_A"), (2, "SIG_B"), (3, "BUS_0"), (4, "OUT_ONLY")),
    layers=((0, "F.Cu", "signal"), (31, "B.Cu", "signal")),
):
    lines = [
        "(kicad_pcb (version 20241229) (generator pcbnew)",
        "\t(general (thickness 1.6))",
        "\t(layers",
    ]
    for lid, lname, lkind in layers:
        lines.append(f'\t\t({lid} "{lname}" {lkind})')
    lines.append('\t\t(44 "Edge.Cuts" user)')
    lines.append("\t)")
    lines.append("\t(setup (pad_to_mask_clearance 0.05) (solder_mask_min_width 0.1) (allow_soldermask_bridges_in_footprints yes))")
    lines.append('\t(net 0 "")')
    for nid, nname in nets:
        lines.append(f'\t(net {nid} "{nname}")')
    lines.extend(footprints)
    lines.extend(segments)
    lines.extend(arcs)
    lines.extend(vias)
    lines.extend(zones)
    lines.append(")")
    return "\n".join(lines) + "\n"


def _sample_board_v10(*, footprints, segments=(), arcs=(), vias=()):
    """KiCad 10 format without top-level (net ID "NAME") declarations."""
    lines = [
        "(kicad_pcb (version 20260206) (generator pcbnew)",
        "\t(general (thickness 1.6))",
        '\t(layers (0 "F.Cu" signal) (31 "B.Cu" signal) (44 "Edge.Cuts" user))',
        "\t(setup (pad_to_mask_clearance 0.05) (solder_mask_min_width 0.1) (allow_soldermask_bridges_in_footprints yes))",
    ]
    lines.extend(footprints)
    lines.extend(segments)
    lines.extend(arcs)
    lines.extend(vias)
    lines.append(")")
    return "\n".join(lines) + "\n"


class GeometryAndFormattingTest(unittest.TestCase):
    def test_nm_roundtrip_and_formatting(self):
        self.assertEqual(hr.mm_to_nm("0"), 0)
        self.assertEqual(hr.mm_to_nm("10.125"), 10_125_000)
        self.assertEqual(hr.mm_to_nm(-0.0005), -500)
        self.assertEqual(hr.nm_to_mm(0), "0")
        self.assertEqual(hr.nm_to_mm(10_000_000), "10")
        self.assertEqual(hr.nm_to_mm(-1_250_000), "-1.25")
        self.assertEqual(hr.nm_to_mm(500), "0.0005")

    def test_rotate_nm_cardinal_and_arbitrary(self):
        self.assertEqual(hr._rotate_nm(1_000_000, 2_000_000, 0), (1_000_000, 2_000_000))
        self.assertEqual(hr._rotate_nm(1_000_000, 2_000_000, 90), (2_000_000, -1_000_000))
        self.assertEqual(hr._rotate_nm(1_000_000, 2_000_000, 180), (-1_000_000, -2_000_000))
        self.assertEqual(hr._rotate_nm(1_000_000, 2_000_000, 270), (-2_000_000, 1_000_000))
        rx, ry = hr._rotate_nm(1_000_000, 0, 45)
        self.assertAlmostEqual(rx, 707_107, delta=2)
        self.assertAlmostEqual(ry, -707_107, delta=2)

    def test_clip_segment_and_ray_intersection(self):
        box = (0, 0, 10_000_000, 10_000_000)
        seg, hits = hr._clip_segment_box(-5_000_000, 5_000_000, 15_000_000, 5_000_000, box)
        self.assertEqual(seg, (0, 5_000_000, 10_000_000, 5_000_000))
        self.assertEqual(hits, [(3, 5_000_000), (1, 5_000_000)])
        # Outside parallel segment
        self.assertEqual(hr._clip_segment_box(-2_000_000, 20_000_000, 12_000_000, 20_000_000, box), (None, []))
        # Degenerate corner touch
        seg_corner, _ = hr._clip_segment_box(-5_000_000, 5_000_000, 5_000_000, -5_000_000, box)
        self.assertIsNone(seg_corner)
        # Ray intersections on all 4 sides
        self.assertEqual(hr._ray_box_intersection(5_000_000, 5_000_000, 5_000_000, -5_000_000, box), (0, 5_000_000))
        self.assertEqual(hr._ray_box_intersection(5_000_000, 5_000_000, 25_000_000, 5_000_000, box), (1, 5_000_000))
        self.assertEqual(hr._ray_box_intersection(5_000_000, 5_000_000, 5_000_000, 25_000_000, box), (2, 5_000_000))
        self.assertEqual(hr._ray_box_intersection(5_000_000, 5_000_000, -15_000_000, 5_000_000, box), (3, 5_000_000))
        self.assertEqual(hr._ray_box_intersection(5_000_000, 5_000_000, 5_000_000, 5_000_000, box), (1, 5_000_000))

    def test_zone_stripper_handles_nested_quotes_and_parens(self):
        src = (
            '(kicad_pcb (version 20241229)\n'
            '\t(zone (net 1) (net_name "GND (shield)") (filled_polygon (pts (xy 0 0) (xy 1 1))))\n'
            '\t(segment (start 1 1) (end 2 2) (width 0.2) (layer "F.Cu") (net 1))\n'
            ')\n'
        )
        stripped = hr._strip_top_level_zones(src)
        self.assertNotIn("(zone", stripped)
        self.assertIn("(segment", stripped)


class DeterministicCuttingTest(unittest.TestCase):
    def _build_fixture_parts(self):
        fp1 = (
            '\t(footprint "Pkg:IC" (layer "F.Cu") (at 10.0000 10.0000 90) (clearance 0.15)\n'
            '\t\t(property "Reference" "U1" (at 0 0 0) (layer "F.SilkS"))\n'
            '\t\t(pad "1" smd roundrect (at 0 0 90) (size 0.6 0.3) (layers "F.Cu" "F.Mask") '
            '(roundrect_rratio 0.25) (net 1 "SIG_A") (uuid "rand-1"))\n'
            '\t\t(pad "2" smd rect (at 0 1.0 90) (size 0.6 0.3) (layers "F.Cu" "F.Mask") '
            '(net 2 "SIG_B") (uuid "rand-2"))\n'
            '\t\t(pad "3" thru_hole oval (at 1.0 0 90) (size 0.8 1.2) (drill oval 0.4 0.6 (offset 0.1 0)) '
            '(layers "*.Cu" "*.Mask") (solder_mask_margin 0.05) (net 3 "BUS_0") (uuid "rand-3"))\n'
            '\t)'
        )
        fp2 = (
            '\t(footprint "Pkg:R" (layer "F.Cu") (at 14 10)\n'
            '\t\t(fp_text reference "R1" (at 0 0) (layer "F.SilkS"))\n'
            '\t\t(pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu" "F.Mask") (net 1 "SIG_A"))\n'
            '\t\t(pad "2" smd rect (at 2 0) (size 0.6 0.6) (layers "F.Cu" "F.Mask") (net 3 "BUS_0"))\n'
            '\t)'
        )
        fp_out = (
            '\t(footprint "Pkg:OUT" (layer "F.Cu") (at 30 10)\n'
            '\t\t(property "Reference" "J1" (at 0 0 0) (layer "F.SilkS"))\n'
            '\t\t(pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu" "F.Mask") (net 2 "SIG_B"))\n'
            '\t\t(pad "2" smd rect (at 0 2) (size 1 1) (layers "F.Cu" "F.Mask") (net 3 "BUS_0"))\n'
            '\t\t(pad "3" smd rect (at 0 4) (size 1 1) (layers "F.Cu" "F.Mask") (net 4 "OUT_ONLY"))\n'
            '\t)'
        )
        segs = [
            '\t(segment (start 10 10) (end 14 10) (width 0.25) (layer "F.Cu") (net 1))',
            '\t(segment (start 11 10) (end 30 10) (width 0.25) (layer "F.Cu") (net 2))',
            '\t(segment (start 30 12) (end 35 12) (width 0.25) (layer "F.Cu") (net 4))',
        ]
        arcs = [
            '\t(arc (start 10 10) (mid 12 11) (end 14 10) (width 0.25) (layer "F.Cu") (net 1))',
        ]
        vias = [
            '\t(via (at 12 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 1))',
            '\t(via (at 28 10) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net 2))',
        ]
        zones = [
            '\t(zone (net 1) (net_name "SIG_A") (layer "F.Cu") (filled_polygon (pts (xy 0 0) (xy 40 0) (xy 40 40))))',
        ]
        return [fp1, fp2, fp_out], segs, arcs, vias, zones

    def test_byte_identical_across_repeated_runs_and_shuffled_inputs(self):
        fps, segs, arcs, vias, zones = self._build_fixture_parts()
        project = {
            "board": {"design_settings": {"rules": {"min_clearance": 0.15, "min_through_hole_diameter": 0.2}}},
            "meta": {"filename": "src.kicad_pro", "version": 1},
            "net_settings": {
                "classes": [
                    {"name": "Default", "track_width": 0.2, "clearance": 0.15, "via_diameter": 0.5, "via_drill": 0.15},
                    {"name": "BUS", "track_width": 0.15, "clearance": 0.15, "via_diameter": 0.5, "via_drill": 0.2},
                    {"name": "UNUSED", "track_width": 0.5, "clearance": 0.5, "via_diameter": 0.8, "via_drill": 0.4},
                ],
                "meta": {"version": 3},
                "netclass_assignments": {"SIG_A": ["Default"], "OUT_ONLY": ["UNUSED"]},
                "netclass_patterns": [
                    {"netclass": "BUS", "pattern": "BUS_*"},
                    {"netclass": "UNUSED", "pattern": "OUT_*"},
                ],
            },
        }
        base_src = _sample_board_v9(footprints=fps, segments=segs, arcs=arcs, vias=vias, zones=zones)
        first = hr.cut_region_text(base_src, [8.0, 7.0, 18.0, 13.0], "demo_region", project_data=project)
        second = hr.cut_region_text(base_src, [8.0, 7.0, 18.0, 13.0], "demo_region", project_data=project)
        self.assertEqual(first["pcb_text"], second["pcb_text"])
        self.assertEqual(first["project_text"], second["project_text"])
        self.assertNotIn("\r", first["pcb_text"])
        self.assertNotIn("\r", first["project_text"])

        # Shuffle footprints, segments, vias, layers, and net numbering.
        rng = random.Random(42)
        shuf_fps = list(fps)
        shuf_segs = list(segs)
        shuf_vias = list(vias)
        rng.shuffle(shuf_fps)
        rng.shuffle(shuf_segs)
        rng.shuffle(shuf_vias)
        shuf_src = _sample_board_v9(
            footprints=shuf_fps,
            segments=shuf_segs,
            arcs=arcs,
            vias=shuf_vias,
            zones=[],
            layers=((31, "B.Cu", "signal"), (0, "F.Cu", "signal")),
        )
        shuffled = hr.cut_region_text(shuf_src, [8.0, 7.0, 18.0, 13.0], "demo_region", project_data=project)
        self.assertEqual(first["pcb_text"], shuffled["pcb_text"])
        self.assertEqual(first["project_text"], shuffled["project_text"])

        # Verify crossing nets, anchor pads, reference copper, and filtered project classes.
        meta = first["metadata"]
        self.assertEqual(meta["kept_pads"], 5)
        self.assertEqual(meta["crossing_nets"], 2)  # SIG_B and BUS_0 cross to J1 outside
        self.assertEqual(meta["anchor_pads"], 2)
        self.assertEqual(meta["internal_only_nets"], 1)  # SIG_A stays inside
        ref = meta["reference_copper"]
        self.assertTrue(ref["has_designer_copper"])
        self.assertEqual(ref["segments"], 2)  # SIG_A internal + SIG_B clipped at x=18
        self.assertEqual(ref["arcs"], 1)
        self.assertEqual(ref["vias"], 1)  # via at x=28 excluded
        self.assertGreater(ref["track_mm"], 10.0)
        pro_obj = json.loads(first["project_text"])
        cls_names = [c["name"] for c in pro_obj["net_settings"]["classes"]]
        self.assertEqual(cls_names, ["Default", "BUS"])
        # Default via_drill clamped from 0.15 up to min_through_hole_diameter 0.2.
        self.assertEqual(pro_obj["net_settings"]["classes"][0]["via_drill"], 0.2)
        self.assertIn("HR_EDGE_001", first["pcb_text"])
        self.assertIn("HR_EDGE_002", first["pcb_text"])
        self.assertNotIn("OUT_ONLY", first["pcb_text"])

    def test_kicad10_net_syntax_matches_kicad9_bytes(self):
        fps_v9 = [
            '\t(footprint "Pkg:A" (layer "F.Cu") (at 5 5) (property "Reference" "U1" (at 0 0 0) (layer "F.Fab")) '
            '(pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "N1")))',
            '\t(footprint "Pkg:B" (layer "F.Cu") (at 20 5) (property "Reference" "U2" (at 0 0 0) (layer "F.Fab")) '
            '(pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "N1")))',
        ]
        fps_v10 = [s.replace('(net 1 "N1")', '(net "N1")') for s in fps_v9]
        seg_v9 = ['\t(segment (start 5 5) (end 20 5) (width 0.2) (layer "F.Cu") (net 1))']
        seg_v10 = ['\t(segment (start 5 5) (end 20 5) (width 0.2) (layer "F.Cu") (net "N1"))']
        cut9 = hr.cut_region_text(_sample_board_v9(footprints=fps_v9, segments=seg_v9, nets=((1, "N1"),)), [2, 2, 10, 8], "k10_eq")
        cut10 = hr.cut_region_text(_sample_board_v10(footprints=fps_v10, segments=seg_v10), [2, 2, 10, 8], "k10_eq")
        self.assertEqual(cut9["pcb_text"], cut10["pcb_text"])

    def test_multilayer_canonical_layer_ids_are_valid_kicad_20241229(self):
        # Legacy KiCad 7/8 IDs (0, 1, 2, 31) and KiCad 10 IDs (0, 2, 4, 6) both normalize to canonical 20241229 order.
        fps = [
            '\t(footprint "Pkg:A" (layer "F.Cu") (at 5 5) (property "Reference" "U1" (at 0 0 0) (layer "F.Fab")) '
            '(pad "1" thru_hole circle (at 0 0) (size 0.6 0.6) (drill 0.3) (layers "*.Cu") (net 1 "N1")))',
            '\t(footprint "Pkg:B" (layer "F.Cu") (at 20 5) (property "Reference" "U2" (at 0 0 0) (layer "F.Fab")) '
            '(pad "1" thru_hole circle (at 0 0) (size 0.6 0.6) (drill 0.3) (layers "*.Cu") (net 1 "N1")))',
        ]
        legacy = _sample_board_v9(
            footprints=fps,
            nets=((1, "N1"),),
            layers=((0, "F.Cu", "signal"), (1, "In1.Cu", "signal"), (2, "In2.Cu", "power"), (31, "B.Cu", "signal")),
        )
        v10_ids = _sample_board_v9(
            footprints=fps,
            nets=((1, "N1"),),
            layers=((0, "F.Cu", "signal"), (2, "B.Cu", "signal"), (4, "In1.Cu", "signal"), (6, "In2.Cu", "power")),
        )
        c1 = hr.cut_region_text(legacy, [2, 2, 10, 8], "ml_eq")
        c2 = hr.cut_region_text(v10_ids, [2, 2, 10, 8], "ml_eq")
        self.assertEqual(c1["pcb_text"], c2["pcb_text"])
        self.assertIn('(0 "F.Cu" signal)\n\t\t(4 "In1.Cu" signal)\n\t\t(6 "In2.Cu" power)\n\t\t(2 "B.Cu" signal)', c1["pcb_text"])
        self.assertIn('(25 "Edge.Cuts" user)', c1["pcb_text"])

    def test_multi_row_anchors_have_no_collisions_and_stay_inside_outline(self):
        # 12 crossing nets leaving one short 4mm side force multiple anchor rows.
        nets = [(i, f"N{i:02d}") for i in range(1, 13)]
        in_pads = " ".join(
            f'(pad "{i}" smd rect (at 0 {i * 0.25:.2f}) (size 0.15 0.15) (layers "F.Cu") (net {i} "N{i:02d}"))'
            for i in range(1, 13)
        )
        out_pads = " ".join(
            f'(pad "{i}" smd rect (at 0 {i * 0.5:.2f}) (size 0.3 0.3) (layers "F.Cu") (net {i} "N{i:02d}"))'
            for i in range(1, 13)
        )
        src = _sample_board_v9(
            footprints=[
                f'\t(footprint "Pkg:FP" (layer "F.Cu") (at 10 10) (property "Reference" "U1" (at 0 0 0) (layer "F.Fab")) {in_pads})',
                f'\t(footprint "Pkg:OUT" (layer "F.Cu") (at 30 10) (property "Reference" "U2" (at 0 0 0) (layer "F.Fab")) {out_pads})',
            ],
            nets=nets,
        )
        cut = hr.cut_region_text(src, [9.0, 9.5, 11.0, 13.5], "dense_edge")
        self.assertEqual(cut["metadata"]["anchor_pads"], 12)
        ox0, oy0, ox1, oy1 = cut["metadata"]["outline_mm"]
        # Parse anchor positions and check minimum pairwise spacing and containment.
        import kicad_noswig as ns
        root = ns.parse_sexpr(cut["pcb_text"])[0]
        pts = []
        for fp in root.find_all("footprint"):
            ref = next(p.atom(2) for p in fp.find_all("property") if p.atom(1) == "Reference")
            if ref.startswith("HR_EDGE_"):
                at = fp.find("at")
                x, y = at.num(1), at.num(2)
                self.assertTrue(ox0 < x < ox1 and oy0 < y < oy1)
                pts.append((x, y))
        self.assertEqual(len(pts), 12)
        for i in range(len(pts)):
            for j in range(i + 1, len(pts)):
                dist = ((pts[i][0] - pts[j][0]) ** 2 + (pts[i][1] - pts[j][1]) ** 2) ** 0.5
                self.assertGreaterEqual(dist, 1.25)

    def test_invalid_inputs_raise_value_error(self):
        src = _sample_board_v9(footprints=[], nets=())
        with self.assertRaisesRegex(ValueError, "four coordinates"):
            hr.cut_region_text(src, [0, 0, 10], "bad")
        with self.assertRaisesRegex(ValueError, "invalid cut box"):
            hr.cut_region_text(src, [10, 0, 5, 10], "bad")
        with self.assertRaisesRegex(ValueError, "not a KiCad"):
            hr.cut_region_text("(other 1)", [0, 0, 10, 10], "bad")
        with self.assertRaisesRegex(ValueError, "no pads lie inside"):
            hr.cut_region_text(src, [0, 0, 10, 10], "empty")


class ClassificationCheckAndCliTest(unittest.TestCase):
    def test_classify_region_result(self):
        self.assertEqual(hr.classify_region_result({"routed": 10, "connections": 10, "new_drc_violations": 0}), "complete")
        self.assertEqual(hr.classify_region_result({"routed": 7, "connections": 10, "new_drc_violations": 0}), "partial")
        self.assertEqual(hr.classify_region_result({"routed": 0, "connections": 10, "new_drc_violations": 0}), "failed")
        self.assertEqual(hr.classify_region_result({"routed": 10, "connections": 10, "new_drc_violations": 1}), "failed")
        self.assertEqual(hr.classify_region_result({"error": "timeout", "routed": 5, "connections": 10}), "failed")
        self.assertEqual(hr.classify_region_result({"score": {"routed": 4, "connections": 4}, "new_violations": []}), "complete")
        self.assertEqual(hr.classify_region_result({"routed": 0, "connections": 0, "new_drc_violations": 0}), "complete")
        self.assertEqual(hr.classify_region_result({}), "failed")

    def test_cut_file_check_report_and_corpus_cli(self):
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            src_pcb = root / "src.kicad_pcb"
            src_pro = root / "src.kicad_pro"
            src_dru = root / "src.kicad_dru"
            src_pcb.write_text(
                _sample_board_v9(
                    footprints=[
                        '\t(footprint "P:A" (layer "F.Cu") (at 5 5) (property "Reference" "U1" (at 0 0 0) (layer "F.Fab")) '
                        '(pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "SIG_A")))',
                        '\t(footprint "P:B" (layer "F.Cu") (at 20 5) (property "Reference" "U2" (at 0 0 0) (layer "F.Fab")) '
                        '(pad "1" smd rect (at 0 0) (size 0.5 0.5) (layers "F.Cu") (net 1 "SIG_A")))',
                    ],
                    nets=((1, "SIG_A"),),
                ),
                encoding="utf-8",
            )
            src_pro.write_text(json.dumps({"board": {"design_settings": {"rules": {"min_clearance": 0.15}}}, "net_settings": {"classes": [{"name": "Default", "track_width": 0.2, "clearance": 0.15}]}}), encoding="utf-8")
            src_dru.write_bytes(b'(version 1)\r\n(rule "r" (constraint clearance (min 0.15mm)))\r\n')

            out = root / "corpus"
            with mock.patch("sys.stdout", new_callable=io.StringIO):
                rc = corpus.main(["cut-region", str(src_pcb), "--box", "2", "2", "10", "8", "--out", str(out), "--id", "r1"])
            self.assertEqual(rc, 0)
            dru_bytes = (out / "r1/r1.kicad_dru").read_bytes()
            self.assertNotIn(b"\r", dru_bytes)

            # Build minimal valid 3-region catalog (one per type) and test check + report.
            entries = []
            res_rows = []
            for idx, rtype in enumerate(hr.REGION_TYPES, start=1):
                rid = f"reg_{idx}"
                meta = hr.cut_region_file(src_pcb, [2, 2, 10, 8], out, rid)
                meta.update(
                    region_type=rtype,
                    source_board="src",
                    licence="MIT",
                    revision="test-rev",
                    connections=meta["estimated_connections"],
                )
                entries.append(meta)
                res_rows.append({
                    "region_id": rid,
                    "region_type": rtype,
                    "status": "complete" if idx != 2 else "partial",
                    "routed": 1 if idx != 2 else 1,
                    "connections": 1 if idx != 2 else 2,
                    "expansions": 1000 * idx,
                    "vias": idx,
                    "track_mm": 5.0 * idx,
                    "new_drc_violations": 0,
                    "route_seconds": 1.25 * idx,
                })
            # Remove r1 so unlisted board check passes.
            import shutil
            shutil.rmtree(out / "r1")
            catalog = {"schema": hr.SCHEMA, "cutter_rule": hr.CUTTER_RULE_VERSION, "regions": entries}
            results = {"schema": hr.SCHEMA, "regions": res_rows}
            (out / hr.CATALOG_FILE).write_text(json.dumps(catalog, indent=2) + "\n", encoding="utf-8")
            (out / hr.RESULTS_FILE).write_text(json.dumps(results, indent=2) + "\n", encoding="utf-8")

            self.assertEqual(hr.check_corpus(out, min_regions=3), [])
            with mock.patch("sys.stdout", new_callable=io.StringIO) as buf:
                self.assertEqual(corpus.main(["check-hard-regions", str(out), "--min-regions", "3"]), 0)
                self.assertIn("OK: 3 hard regions verified", buf.getvalue())
            with mock.patch("sys.stdout", new_callable=io.StringIO) as buf:
                self.assertEqual(corpus.main(["report-hard-regions", str(out)]), 0)
                report_md = buf.getvalue()
                self.assertIn("two_layer_bus", report_md)
                self.assertIn("fine_pitch", report_md)
                self.assertIn("array_escape", report_md)
                self.assertIn("**Total**", report_md)

            # Corrupt a cut file and verify check fails.
            pcb1 = out / "reg_1/reg_1.kicad_pcb"
            orig = pcb1.read_bytes()
            pcb1.write_bytes(orig + b"\r\n")
            errs = hr.check_corpus(out, min_regions=3)
            self.assertTrue(any("CR bytes" in e for e in errs))
            self.assertTrue(any("SHA-256 mismatch" in e for e in errs))
            pcb1.write_bytes(orig)

            # Test >60s and DRC violation rejection in results.json.
            bad_res = json.loads((out / hr.RESULTS_FILE).read_text(encoding="utf-8"))
            bad_res["regions"][0]["route_seconds"] = 61.5
            bad_res["regions"][1]["new_drc_violations"] = 1
            (out / hr.RESULTS_FILE).write_text(json.dumps(bad_res, indent=2) + "\n", encoding="utf-8")
            with mock.patch("sys.stderr", new_callable=io.StringIO):
                self.assertEqual(hr.main(["check", str(out), "--min-regions", "3"]), 1)


class RepositoryHardRegionsCorpusTest(unittest.TestCase):
    def test_published_hard_regions_corpus_is_valid_and_complete(self):
        self.assertTrue(HARD_CORPUS.is_dir(), f"missing {HARD_CORPUS}")
        errors = hr.check_corpus(HARD_CORPUS, min_regions=30, max_route_seconds=60.0)
        self.assertEqual(errors, [], "\n".join(errors))
        manifest = corpus.load(HARD_CORPUS)
        self.assertIsNotNone(manifest)
        self.assertFalse(manifest["synthetic"])
        self.assertEqual([b["file"] for b in manifest["boards"]], corpus.find_boards(HARD_CORPUS))
        catalog = json.loads((HARD_CORPUS / hr.CATALOG_FILE).read_text(encoding="utf-8"))
        results = json.loads((HARD_CORPUS / hr.RESULTS_FILE).read_text(encoding="utf-8"))
        readme = (HARD_CORPUS / "README.md").read_text(encoding="utf-8")
        self.assertGreaterEqual(len(catalog["regions"]), 30)
        summary = hr.summarize_results(catalog, results)
        for rtype in hr.REGION_TYPES:
            self.assertGreater(summary["by_type"][rtype]["regions"], 0)
        self.assertEqual(summary["total"]["new_drc_violations"], 0)
        self.assertLess(summary["total"]["max_route_seconds"], 60.0)
        for row in results["regions"]:
            self.assertIn(f"`{row['region_id']}`", readme)


if __name__ == "__main__":
    unittest.main()
