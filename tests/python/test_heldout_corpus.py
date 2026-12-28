#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit, integrity, and live KiCad tests for tools/heldout_corpus.py (Plan item 54 / Step E4).

Pure-Python tests run everywhere with no KiCad dependency and verify:
  - canonical geometry fingerprinting across KiCad 4-10 board files (rotation, translation,
    renaming, and track-stripping invariance);
  - exact, shifted/renamed, near-duplicate, and distinct board deduplication;
  - deterministic stratified synthetic KiCad 10 generator across 2L/4L/6L, low/medium/high
    density, and standard-tht/fine-pitch-smd/dense-bga-like pad access;
  - manifest integrity validator error detection (checksums, SPDX licences, notices, strata,
    internal & external duplicates, exclusions);
  - frozen-placement evaluation aggregation, missing-output handling, path sanitization, and CLI;
  - committed `bench/corpus/heldout/` manifest, licences, SHA-256s, zero overlap against all 21
    KRT boards and recorded 8 KiCad demo hashes, and saved evaluation sweep consistency.

Live KiCad tests run whenever `pcbnew` imports (and fail instead of skipping when
`KR_REQUIRE_LIVE=1`), verifying every committed held-out board loads cleanly in KiCad 10,
zero live duplicates against installed KiCad demos, and live round-trip + `connectivity_score`
evaluation (including missing-output scoring) when `KR_ROUTER` is set.
"""
import contextlib
import gzip
import io
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import connectivity_score as cs  # noqa: E402
import corpus  # noqa: E402
import heldout_corpus as hc  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402

try:
    import pcbnew  # noqa: F401
    HAVE_PCBNEW = True
except Exception:  # noqa: BLE001
    HAVE_PCBNEW = False


def _find_kicad_cli():
    exe = shutil.which("kicad-cli")
    if exe:
        return exe
    for cand in (r"C:\Program Files\KiCad\10.0\bin\kicad-cli.exe", r"C:\Program Files\KiCad\bin\kicad-cli.exe"):
        if os.path.isfile(cand):
            return cand
    return None


KICAD_CLI = _find_kicad_cli()
HAVE_KICAD = HAVE_PCBNEW and KICAD_CLI is not None
ROUTER = os.environ.get("KR_ROUTER", "")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"

HELDOUT_DIR = os.path.join(ROOT, "bench", "corpus", "heldout")
KRT_DIR = os.path.join(ROOT, "bench", "corpus", "krt")
SWEEP_DIR = os.path.join(ROOT, "bench", "sweeps", "2026-12-13_e4-heldout-corpus")


def _sample_kicad10_board(dx=0.0, dy=0.0, net_prefix="NET", ref_prefix="R", extra_tracks=False, extra_pad=False,
                          layers=2, rot90=False):
    """Build a small KiCad 10 board with optional translation, 90-deg rotation, renaming, or extra copper."""
    def tx(x, y):
        if rot90:
            x, y = -y, x
        return x + dx, y + dy

    if layers == 2:
        layer_lines = '(0 "F.Cu" signal) (2 "B.Cu" signal)'
    elif layers == 4:
        layer_lines = '(0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal)'
    else:
        layer_lines = '(0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (8 "In3.Cu" signal) (10 "In4.Cu" signal) (2 "B.Cu" signal)'

    corners = [tx(0.0, 0.0), tx(30.0, 0.0), tx(30.0, 20.0), tx(0.0, 20.0)]
    edges = []
    for i in range(4):
        a, b = corners[i], corners[(i + 1) % 4]
        edges.append(f'(gr_line (start {a[0]:.3f} {a[1]:.3f}) (end {b[0]:.3f} {b[1]:.3f}) (layer "Edge.Cuts"))')

    pad_pts = [
        (f"{ref_prefix}1", 5.0, 5.0, f"{net_prefix}_A"),
        (f"{ref_prefix}2", 25.0, 5.0, f"{net_prefix}_A"),
        (f"{ref_prefix}3", 5.0, 10.0, f"{net_prefix}_B"),
        (f"{ref_prefix}4", 25.0, 10.0, f"{net_prefix}_B"),
        (f"{ref_prefix}5", 5.0, 15.0, f"{net_prefix}_C"),
        (f"{ref_prefix}6", 25.0, 15.0, f"{net_prefix}_C"),
        (f"{ref_prefix}7", 15.0, 5.0, f"{net_prefix}_D"),
        (f"{ref_prefix}8", 15.0, 15.0, f"{net_prefix}_D"),
    ]
    if extra_pad:
        pad_pts.append((f"{ref_prefix}9", 15.0, 10.0, ""))

    fps = []
    for ref, px, py, net in pad_pts:
        bx, by = tx(px, py)
        net_clause = f'(net "{net}")' if net else ""
        fps.append(
            f'(footprint "FP" (layer "F.Cu") (at {bx:.3f} {by:.3f}) '
            f'(pad "1" thru_hole circle (at 0 0) (size 1.5 1.5) (drill 0.8) (layers "*.Cu" "*.Mask") {net_clause}) '
            f'(pad "99" np_thru_hole circle (at 1 1) (size 1.0 1.0) (drill 1.0) (layers "*.Cu")))'
        )
    tracks = ""
    if extra_tracks:
        p0, p1 = tx(5.0, 5.0), tx(25.0, 5.0)
        tracks = f'(segment (start {p0[0]:.3f} {p0[1]:.3f}) (end {p1[0]:.3f} {p1[1]:.3f}) (width 0.25) (layer "F.Cu"))'
    return f'(kicad_pcb (version 20260206) (layers {layer_lines}) ' + " ".join(fps + edges) + tracks + ")"


class GeometryFingerprintAndStrataTest(unittest.TestCase):
    def test_parses_legacy_kicad5_renamed_layers_and_graphics(self):
        legacy = """
        (kicad_pcb (version 20171130)
          (layers (0 Top signal) (31 Bottom signal) (44 Edge.Cuts user))
          (gr_rect (start 0 0) (end 40 20) (layer Edge.Cuts))
          (gr_arc (start 0 0) (mid 10 0) (end 20 0) (layer Edge.Cuts))
          (gr_circle (center 20 10) (end 25 10) (layer Edge.Cuts))
          (gr_poly (pts (xy 0 0) (xy 40 0) (xy 40 20)) (layer Edge.Cuts))
          (module "DIP" (layer Top) (at 10 10 90)
            (fp_line (start 0 0) (end 1 0) (layer Edge.Cuts))
            (pad 1 thru_hole circle (at 0 0) (size 1.5 1.5) (drill 0.8) (layers Top Bottom) (net 1 "/SIG"))
            (pad 2 thru_hole circle (at 2.54 0) (size 1.5 1.5) (drill 0.8) (layers Top Bottom) (net 2 ""))
            (pad 3 smd rect (at 5.08 0) (size 1.0 1.0) (layers F.SilkS))
            (pad 4 smd rect (at 7.62 0) (size 1.0 1.0) (net 1 "/SIG"))
          )
          (module "R1" (layer Top) (at 30 10)
            (pad 1 thru_hole circle (at 0 0) (size 1.5 1.5) (drill 0.8) (layers Top Bottom) (net 0))
            (pad 2 thru_hole circle (at 2.54 0) (size 1.5 1.5) (drill 0.8) (layers Top Bottom) (net 2 ""))
          )
        )
        """
        fp = hc.extract_board_geometry(legacy, board_name="legacy_test")
        self.assertEqual(fp["copper_layers"], 2)
        self.assertEqual(fp["outline_mm"], [20.0, 40.0])
        self.assertEqual(fp["pad_count"], 5)  # pad 3 on F.SilkS only is excluded
        self.assertEqual(fp["routable_nets"], 2)
        self.assertEqual(fp["estimated_connections"], 2)
        st = hc.classify_strata(fp, origin="real")
        self.assertEqual(st, {"layer_count": "2L", "density": "low", "pad_access": "standard-tht", "origin": "real"})

    def test_invalid_board_and_edge_helpers(self):
        with self.assertRaisesRegex(ValueError, "not a KiCad board file"):
            hc.extract_board_geometry("(not_a_board 1)")
        with self.assertRaisesRegex(ValueError, "unknown origin"):
            hc.classify_strata({"copper_layers": 2}, origin="bogus")
        # Fallback bbox when board has no Edge.Cuts and empty pad cloud helper.
        no_edge = '(kicad_pcb (version 20260206) (layers (0 "F.Cu" signal) (2 "B.Cu" signal)))'
        fp0 = hc.extract_board_geometry(no_edge)
        self.assertEqual(fp0["outline_mm"], [0.0, 0.0])
        self.assertEqual(fp0["canonical_pads"], [])
        self.assertEqual(hc._float("bad", 3.5), 3.5)
        self.assertEqual(hc._parse_at(["footprint"]), (0.0, 0.0, 0.0))
        self.assertEqual(hc._multiset_jaccard([], []), 1.0)

    def test_extract_legacy_kicad_project_preserves_setup_and_net_classes(self):
        legacy_with_classes = """
        (kicad_pcb (version 20171130)
          (setup (last_trace_width 0.2) (trace_clearance 0.15) (trace_min 0.15)
                 (via_size 0.6) (via_drill 0.3) (via_min_size 0.5) (via_min_drill 0.25))
          (net_class Default "" (clearance 0.15) (trace_width 0.15) (via_dia 0.6) (via_drill 0.3))
          (net_class POWER "" (clearance 0.25) (trace_width 0.5) (via_dia 0.8) (via_drill 0.4) (add_net VCC))
        )
        """
        pro = hc.extract_legacy_kicad_project(legacy_with_classes, "b.kicad_pro")
        self.assertEqual(pro["meta"]["filename"], "b.kicad_pro")
        self.assertEqual(pro["board"]["design_settings"]["rules"]["min_clearance"], 0.15)
        self.assertEqual(pro["board"]["design_settings"]["rules"]["min_track_width"], 0.15)
        self.assertEqual([c["name"] for c in pro["net_settings"]["classes"]], ["Default", "POWER"])
        self.assertEqual(pro["net_settings"]["netclass_patterns"], [{"netclass": "POWER", "pattern": "VCC"}])

        # Fallback when legacy board has no net_class block at all.
        legacy_bare = "(kicad_pcb (version 20171130) (setup (trace_clearance 0.2) (last_trace_width 0.25)))"
        pro2 = hc.extract_legacy_kicad_project(legacy_bare, "bare.kicad_pro")
        self.assertEqual(pro2["net_settings"]["classes"][0]["name"], "Default")
        self.assertEqual(pro2["net_settings"]["classes"][0]["clearance"], 0.2)

        with self.assertRaisesRegex(ValueError, "not a KiCad board file"):
            hc.extract_legacy_kicad_project("(bad)", "x.kicad_pro")


class DeduplicationTest(unittest.TestCase):
    def test_exact_shifted_rotated_renamed_rerouted_near_and_distinct(self):
        base = hc.extract_board_geometry(_sample_kicad10_board(), board_name="ref_board")
        exact_copy = hc.extract_board_geometry(_sample_kicad10_board(), board_name="exact_copy")
        shifted_renamed = hc.extract_board_geometry(
            _sample_kicad10_board(dx=42.5, dy=-17.25, net_prefix="RENAMED", ref_prefix="U", extra_tracks=True, rot90=True),
            board_name="shifted_rot_renamed",
        )
        # Near duplicate: 1 extra unconnected pad out of 9 (8/9 = 0.8889 >= 0.85, same net_degrees)
        near_dup = hc.extract_board_geometry(_sample_kicad10_board(extra_pad=True), board_name="near_dup")
        # Distinct: different layer count, and completely different synthetic board
        diff_layers = hc.extract_board_geometry(_sample_kicad10_board(layers=4), board_name="diff_layers")
        synth_pcb, _, _ = hc.generate_synthetic_board("distinct_s", layers=2, density="low", pad_access="standard-tht", seed=7)
        distinct_fp = hc.extract_board_geometry(synth_pcb, board_name="distinct_s")

        self.assertEqual(hc.compare_fingerprints(exact_copy, base), ("exact_file", 1.0))
        self.assertEqual(hc.compare_fingerprints(shifted_renamed, base), ("exact_geometry", 1.0))
        nk, ns = hc.compare_fingerprints(near_dup, base)
        self.assertEqual(nk, "near_geometry")
        self.assertGreaterEqual(ns, 0.85)
        self.assertEqual(hc.compare_fingerprints(diff_layers, base)[0], "distinct")
        self.assertEqual(hc.compare_fingerprints(distinct_fp, base)[0], "distinct")

        # Edge cases in compare_fingerprints: <4 pads, pad-count delta >10%, outline delta, missing canonical_pads
        tiny = {"copper_layers": 2, "pad_count": 2, "outline_mm": [20.0, 30.0]}
        self.assertEqual(hc.compare_fingerprints(tiny, base)[0], "distinct")
        many = dict(base, sha256="x", geometry_hash="y", pad_count=50)
        self.assertEqual(hc.compare_fingerprints(many, base)[0], "distinct")
        wide = dict(base, sha256="x", geometry_hash="y", outline_mm=[20.0, 90.0])
        self.assertEqual(hc.compare_fingerprints(wide, base)[0], "distinct")
        nocloud = {k: v for k, v in base.items() if k != "canonical_pads"}
        nocloud["sha256"] = "x"
        nocloud["geometry_hash"] = "y"
        self.assertEqual(hc.compare_fingerprints(nocloud, base)[0], "distinct")

        # Full deduplicate_candidates: checks reference suite AND intra-candidate duplicates.
        dup_of_distinct = dict(distinct_fp, board="distinct_s_clone")
        res = hc.deduplicate_candidates(
            [exact_copy, shifted_renamed, near_dup, distinct_fp, dup_of_distinct],
            [("kicad_demos_8", base)],
        )
        self.assertEqual([a["board"] for a in res["accepted"]], ["distinct_s"])
        self.assertEqual(len(res["exclusions"]), 4)
        kinds = {e["board"]: (e["match_kind"], e["matched_suite"]) for e in res["exclusions"]}
        self.assertEqual(kinds["exact_copy"], ("exact_file", "kicad_demos_8"))
        self.assertEqual(kinds["shifted_rot_renamed"], ("exact_geometry", "kicad_demos_8"))
        self.assertEqual(kinds["near_dup"], ("near_geometry", "kicad_demos_8"))
        self.assertEqual(kinds["distinct_s_clone"], ("exact_file", "heldout"))


class SyntheticGeneratorTest(unittest.TestCase):
    def test_determinism_and_full_3x3_stratum_coverage(self):
        layer_seen, density_seen, access_seen = set(), set(), set()
        ld_pairs, la_pairs, da_pairs = set(), set(), set()
        seen_hashes = set()

        for spec in hc.STRATIFIED_SYNTHETIC_SPECS:
            pcb1, pro1, meta1 = hc.generate_synthetic_board(
                spec["name"],
                layers=spec["layers"],
                density=spec["density"],
                pad_access=spec["pad_access"],
                seed=spec["seed"],
            )
            pcb2, pro2, meta2 = hc.generate_synthetic_board(
                spec["name"],
                layers=spec["layers"],
                density=spec["density"],
                pad_access=spec["pad_access"],
                seed=spec["seed"],
            )
            self.assertEqual(pcb1, pcb2)
            self.assertEqual(pro1, pro2)
            self.assertEqual(meta1, meta2)

            want = {
                "layer_count": f"{spec['layers']}L",
                "density": spec["density"],
                "pad_access": spec["pad_access"],
                "origin": "synthetic",
            }
            self.assertEqual(meta1["strata"], want, spec["name"])
            self.assertNotIn(meta1["fingerprint"]["geometry_hash"], seen_hashes)
            seen_hashes.add(meta1["fingerprint"]["geometry_hash"])

            layer_seen.add(want["layer_count"])
            density_seen.add(want["density"])
            access_seen.add(want["pad_access"])
            ld_pairs.add((want["layer_count"], want["density"]))
            la_pairs.add((want["layer_count"], want["pad_access"]))
            da_pairs.add((want["density"], want["pad_access"]))

        self.assertEqual(layer_seen, set(hc.ALLOWED_LAYER_STRATA))
        self.assertEqual(density_seen, set(hc.ALLOWED_DENSITY_STRATA))
        self.assertEqual(access_seen, set(hc.ALLOWED_PAD_ACCESS_STRATA))
        self.assertEqual(len(ld_pairs), 9)
        self.assertEqual(len(la_pairs), 9)
        self.assertEqual(len(da_pairs), 9)

    def test_generator_validation_and_suite_write(self):
        with self.assertRaises(ValueError):
            hc.generate_synthetic_board("bad_l", layers=3)
        with self.assertRaises(ValueError):
            hc.generate_synthetic_board("bad_d", density="ultra")
        with self.assertRaises(ValueError):
            hc.generate_synthetic_board("bad_a", pad_access="wirebond")
        with self.assertRaises(ValueError):
            hc._kicad_layers_sexpr(8)

        with tempfile.TemporaryDirectory() as tmp:
            written = hc.generate_stratified_suite(tmp, specs=hc.STRATIFIED_SYNTHETIC_SPECS[:2])
            self.assertEqual(len(written), 2)
            for item in written:
                self.assertEqual(hc.file_sha256(os.path.join(tmp, item["pcb_file"])), item["sha256"])
                self.assertEqual(hc.file_sha256(os.path.join(tmp, item["pro_file"])), item["project_sha256"])


class ManifestValidationTest(unittest.TestCase):
    def _make_valid_corpus(self, tmp):
        written = hc.generate_stratified_suite(tmp, specs=hc.STRATIFIED_SYNTHETIC_SPECS[:2])
        lic_dir = os.path.join(tmp, "licences")
        os.makedirs(lic_dir, exist_ok=True)
        with open(os.path.join(lic_dir, "real-MIT.txt"), "w", encoding="utf-8") as f:
            f.write("MIT License\n" + "Permission is hereby granted, free of charge. " * 3)

        real_pcb = _sample_kicad10_board()
        real_path = os.path.join(tmp, "real_sample.kicad_pcb")
        with open(real_path, "w", encoding="utf-8", newline="\n") as f:
            f.write(real_pcb)
        real_fp = hc.fingerprint_file(real_path, board_name="real_sample")

        boards = []
        for item in written:
            boards.append({
                "board": item["name"],
                "file": item["pcb_file"],
                "project_file": item["pro_file"],
                "origin": "synthetic",
                "source": {"generator": "tools/heldout_corpus.py", "seed": item["seed"]},
                "licence": "AGPL-3.0-or-later",
                "licence_basis": "Generated by HyperRoute",
                "licence_files": [],
                "sha256": item["sha256"],
                "project_sha256": item["project_sha256"],
                "geometry_hash": item["fingerprint"]["geometry_hash"],
                "strata": item["strata"],
                "metrics": item["fingerprint"],
                "rules": item["rules"],
                "placement_frozen": True,
            })
        boards.append({
            "board": "real_sample",
            "file": "real_sample.kicad_pcb",
            "origin": "real",
            "source": {"upstream_repo": "example/real", "commit": "a" * 40, "url": "https://example.org/real"},
            "licence": "MIT",
            "licence_basis": "Upstream MIT LICENSE verified",
            "licence_files": ["licences/real-MIT.txt"],
            "sha256": real_fp["sha256"],
            "geometry_hash": real_fp["geometry_hash"],
            "strata": hc.classify_strata(real_fp, origin="real"),
            "metrics": hc.compact_fingerprint(real_fp),
            "rules": {"track_width_mm": 0.25, "clearance_mm": 0.2},
            "placement_frozen": True,
        })
        manifest = {
            "schema": hc.SCHEMA_VERSION,
            "corpus_name": "test-heldout",
            "sources": [{"name": "test", "url": "https://example.org"}],
            "reference_suites_checked": [{"suite": "demo", "boards": [{"board": "other", "geometry_hash": "0" * 64}]}],
            "boards": boards,
            "exclusions": [{"board": "OmniRouting", "reason": "gated and empty"}],
        }
        hc.write_manifest(tmp, manifest)
        return manifest

    def test_valid_manifest_passes_and_all_corruptions_caught(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertTrue(any("missing manifest.json" in p for p in hc.validate_manifest(tmp)))
            with open(os.path.join(tmp, hc.MANIFEST_FILENAME), "w", encoding="utf-8") as f:
                f.write("{broken json")
            self.assertTrue(any("could not read" in p for p in hc.validate_manifest(tmp)))

            manifest = self._make_valid_corpus(tmp)
            self.assertEqual(hc.validate_manifest(tmp), [])

            # Unlisted file on disk
            extra_pcb = os.path.join(tmp, "rogue.kicad_pcb")
            with open(extra_pcb, "w", encoding="utf-8") as f:
                f.write(_sample_kicad10_board(dx=5.0))
            self.assertTrue(any("rogue.kicad_pcb" in p for p in hc.validate_manifest(tmp)))
            os.remove(extra_pcb)

            # Mutate manifest with multiple defects at once to exercise all validator checks
            bad = json.loads(json.dumps(manifest))
            bad["schema"] = 999
            bad["sources"] = []
            bad["exclusions"] = [{"board": "x", "reason": " "}]
            # Break real board licence, notice, source, sha, geometry_hash, stratum, placement_frozen, rules
            rb = bad["boards"][-1]
            rb["licence"] = "AGPL-3.0-or-later"  # not allowed for real third-party board!
            rb["licence_basis"] = ""
            rb["licence_files"] = ["licences/missing.txt", "../escape.txt"]
            rb["source"] = {"upstream_repo": "", "commit": "", "url": ""}
            rb["sha256"] = "0" * 64
            rb["geometry_hash"] = "1" * 64
            rb["strata"]["density"] = "high"  # mismatches computed low
            rb["strata"]["layer_count"] = "99L"
            rb["placement_frozen"] = False
            rb["rules"] = {}
            # Break synthetic seed and project_sha256
            sb = bad["boards"][0]
            sb["source"] = {}
            sb["project_sha256"] = "f" * 64
            # Add duplicate name, path escape, missing file, blank entry
            bad["boards"].append({"board": "", "file": ""})
            bad["boards"].append(dict(sb, file="../escape.kicad_pcb"))
            bad["boards"].append(dict(sb, board="ghost", file="ghost.kicad_pcb", project_file="../escape.pro", origin="alien"))
            bad["boards"].append(dict(sb, board="missing_pro", project_file="nope.kicad_pro"))
            hc.write_manifest(tmp, bad)
            probs = hc.validate_manifest(tmp)
            joined = "\n".join(probs)
            for expected_fragment in (
                "manifest schema",
                "must document sources",
                "exclusion entry missing reason",
                "not allowed for origin 'real'",
                "missing licence_basis",
                "licence notice file '../escape.txt' escapes corpus folder",
                "licence notice file missing",
                "source missing upstream_repo",
                "sha256 mismatch",
                "geometry_hash mismatch",
                "disagrees with computed",
                "invalid stratum layer_count",
                "placement_frozen must be true",
                "missing rules",
                "missing deterministic seed",
                "project_sha256 mismatch",
                "board name listed twice",
                "escapes corpus folder",
                "missing file ghost.kicad_pcb",
                "missing project_file nope.kicad_pro",
                "internal duplicate",
            ):
                self.assertIn(expected_fragment, joined)

            # Empty boards list & reference duplicate checks (external + recorded)
            hc.write_manifest(tmp, {"schema": 1, "sources": [{}], "exclusions": [{"reason": "r"}], "boards": []})
            self.assertTrue(any("at least one board" in p for p in hc.validate_manifest(tmp)))

            hc.write_manifest(tmp, manifest)
            real_fp = hc.fingerprint_file(os.path.join(tmp, "real_sample.kicad_pcb"), board_name="demo_clone")
            ext_probs = hc.validate_manifest(tmp, reference_fps=[("kicad_demos_8", real_fp)])
            self.assertTrue(any("reference duplicate" in p for p in ext_probs))

            rec_bad = json.loads(json.dumps(manifest))
            rec_bad["reference_suites_checked"][0]["boards"][0]["geometry_hash"] = real_fp["geometry_hash"]
            hc.write_manifest(tmp, rec_bad)
            rec_probs = hc.validate_manifest(tmp)
            self.assertTrue(any("recorded reference duplicate" in p for p in rec_probs))


class EvaluationAndCliTest(unittest.TestCase):
    def _mock_score(self, board, clean_nets, routable, clean_conns, total_conns, *, vias=2, wire=12.5,
                    new_drc=0, status="ok", rec_ok=True):
        return {
            "schema": 1,
            "board": board,
            "execution_status": status,
            "execution_error": "" if status == "ok" else status,
            "denominators": {
                "routable_nets": routable,
                "total_independent_connections": total_conns,
                "physical_pad_connections_total": total_conns,
                "baseline_preconnected_connections": 0,
                "off_board_pad_count": 0,
                "off_board_connections_excluded": 0,
            },
            "whole_nets": {
                "clean_complete": clean_nets,
                "raw_complete": clean_nets,
                "routable": routable,
                "incomplete": routable - clean_nets,
                "drc_invalidated_complete": 0,
                "clean_percent": round(100.0 * clean_nets / routable, 2) if routable else 0.0,
            },
            "independent_connections": {
                "clean_connected": clean_conns,
                "raw_connected": clean_conns,
                "total": total_conns,
                "open": total_conns - clean_conns,
                "drc_invalidated": 0,
                "split_from_baseline": 0,
                "clean_percent": round(100.0 * clean_conns / total_conns, 2) if total_conns else 0.0,
                "raw_percent": round(100.0 * clean_conns / total_conns, 2) if total_conns else 0.0,
            },
            "native_metrics": {
                "opens": total_conns - clean_conns,
                "shorts": 0,
                "new_drc_violations": new_drc,
                "new_drc_by_type": {},
                "baseline_drc_violations": 0,
                "routed_drc_violations": new_drc,
                "unattributed_new_drc_violations": 0,
                "vias": vias,
                "tracks": 10,
                "wire_length_mm": wire,
                "report": "C:/local/should_be_stripped.drc.json",
            },
            "reconciliation": {
                "kicad_baseline_unconnected": total_conns,
                "kicad_routed_unconnected": total_conns - clean_conns,
                "baseline_matches_kicad": rec_ok,
                "routed_matches_kicad": rec_ok,
                "pad_identities_preserved": rec_ok,
                "pad_identity_issues": [],
            },
        }

    def test_evaluate_corpus_whole_partial_missing_work_and_markdown(self):
        with tempfile.TemporaryDirectory() as tmp:
            cdir = os.path.join(tmp, "corpus")
            odir = os.path.join(tmp, "out")
            written = hc.generate_stratified_suite(cdir, specs=hc.STRATIFIED_SYNTHETIC_SPECS[:3])
            manifest = {
                "schema": 1,
                "corpus_name": "unit-eval",
                "sources": [{"name": "gen"}],
                "exclusions": [{"reason": "none"}],
                "boards": [
                    {
                        "board": w["name"],
                        "file": w["pcb_file"],
                        "project_file": w["pro_file"],
                        "origin": "synthetic",
                        "source": {"seed": w["seed"]},
                        "licence": "AGPL-3.0-or-later",
                        "licence_basis": "gen",
                        "sha256": w["sha256"],
                        "project_sha256": w["project_sha256"],
                        "geometry_hash": w["fingerprint"]["geometry_hash"],
                        "strata": w["strata"],
                        "rules": w["rules"],
                        "placement_frozen": True,
                    }
                    for w in written
                ],
            }
            hc.write_manifest(cdir, manifest)

            def fake_run(board_path, board_out, router, router_args, **kwargs):
                name = os.path.splitext(os.path.basename(board_path))[0]
                for suf in (".kicad_pcb", ".routed.kicad_pcb", ".unrouted.drc.json", ".routed.drc.json"):
                    open(os.path.join(board_out, name + suf), "w", encoding="utf-8").close()
                return {"board": name, "score": {}, "router": {"expansions": 12345, "passes": 4, "stopped_early": False}}

            def fake_prepare(board_path, board_out):
                name = os.path.splitext(os.path.basename(board_path))[0]
                s = os.path.join(board_out, name + ".kicad_pcb")
                open(s, "w", encoding="utf-8").close()
                return s, s + ".dsn"

            def fake_drc(board_path, report_path):
                open(report_path, "w", encoding="utf-8").close()
                return {"report": report_path}

            def fake_score(stripped, routed, *, board_name=None, execution_status="ok", **kwargs):
                if execution_status != "ok" or routed is None:
                    return self._mock_score(board_name, 0, 10, 0, 20, vias=0, wire=0.0, status="missing_session")
                if board_name == written[0]["name"]:
                    return self._mock_score(board_name, 8, 8, 16, 16, vias=2, wire=50.0)
                return self._mock_score(board_name, 20, 32, 40, 48, vias=30, wire=200.0)

            with mock.patch.object(rt, "run", side_effect=fake_run), \
                 mock.patch.object(rt, "prepare", side_effect=fake_prepare), \
                 mock.patch.object(rt, "drc", side_effect=fake_drc), \
                 mock.patch.object(cs, "score_kicad_pair", side_effect=fake_score):
                summary = hc.evaluate_corpus(
                    cdir,
                    "hyperroute",
                    odir,
                    simulate_missing=[written[2]["name"]],
                    router_commit="abc1234",
                    kicad_version="10.0.8",
                )

            ov = summary["overall"]
            self.assertEqual(ov["boards_total"], 3)
            self.assertEqual(ov["whole_board_clean_pass"], 1)
            self.assertEqual(ov["missing_outputs"], 1)
            self.assertEqual(ov["whole_nets"]["clean_complete"], 28)
            self.assertEqual(ov["whole_nets"]["routable"], 50)
            self.assertEqual(ov["independent_connections"]["clean_connected"], 56)
            self.assertEqual(ov["independent_connections"]["total"], 84)
            self.assertEqual(ov["native_metrics"]["vias"], 32)
            self.assertEqual(ov["native_metrics"]["wire_length_mm"], 250.0)
            self.assertEqual(ov["work"]["expansions"], 24690)
            # Local report paths stripped cleanly.
            for row in summary["boards"]:
                self.assertNotIn("report", row["native_metrics"])

            md = hc.format_evaluation_markdown(summary)
            self.assertIn("missing_session", md)
            self.assertIn("Breakdown by stratum", md)
            self.assertIn("24,690", md)

            # Regression check: manifest board name aliasing a different filename stem still resolves rt.run outputs.
            aliased_entry = dict(manifest["boards"][0], board="aliased_name")
            with mock.patch.object(rt, "run", side_effect=fake_run), \
                 mock.patch.object(cs, "score_kicad_pair", side_effect=fake_score) as score_spy:
                aliased_row = hc.evaluate_board_entry(aliased_entry, cdir, os.path.join(odir, "alias"), "hyperroute")
            self.assertEqual(aliased_row["board"], "aliased_name")
            self.assertIsNotNone(score_spy.call_args[0][1])  # routed path resolved via file_stem, not alias

            # Discrepancy detection in summarize_evaluation
            bad_row = dict(summary["boards"][0])
            bad_row["reconciliation"] = {
                "baseline_matches_kicad": False,
                "routed_matches_kicad": False,
                "pad_identities_preserved": False,
            }
            bad_sum = hc.summarize_evaluation([bad_row])
            self.assertEqual(len(bad_sum["reconciliation_discrepancies"]), 3)

            # Exercise CLI subcommands cleanly
            buf = io.StringIO()
            with contextlib.redirect_stdout(buf):
                self.assertEqual(hc.main(["fingerprint", os.path.join(cdir, written[0]["pcb_file"])]), 0)
            self.assertEqual(json.loads(buf.getvalue())[0]["fingerprint"]["board"], written[0]["name"])

            ded_json = os.path.join(tmp, "dedupe.json")
            self.assertEqual(
                hc.main(["dedupe", "--candidates", cdir, "--references", f"self={cdir}", "--no-demos", "--json", ded_json]),
                0,
            )
            with open(ded_json, encoding="utf-8") as f:
                self.assertEqual(len(json.load(f)["exclusions"]), 3)

            buf2 = io.StringIO()
            with contextlib.redirect_stdout(buf2):
                self.assertEqual(hc.main(["dedupe", "--candidates", cdir, "--references", os.path.join(tmp, "absent"), "--no-demos"]), 0)
            self.assertEqual(len(json.loads(buf2.getvalue())["accepted"]), 3)

            gen_dir = os.path.join(tmp, "gen_cli")
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(hc.main(["generate-synthetic", gen_dir, "--boards", "synth_2l_low_tht"]), 0)
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(hc.main(["generate-synthetic", gen_dir, "--boards", "nonexistent"]), 2)

            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(hc.main(["validate", cdir]), 0)
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(hc.main(["validate", cdir, "--references", f"self={cdir}"]), 1)

            eval_json = os.path.join(tmp, "eval.json")
            eval_md = os.path.join(tmp, "eval.md")
            with mock.patch.object(hc, "evaluate_corpus", return_value=summary):
                self.assertEqual(
                    hc.main(["evaluate", "--corpus", cdir, "--router", "hr", "--out", odir,
                             "--json", eval_json, "--markdown", eval_md]),
                    0,
                )
                buf3 = io.StringIO()
                with contextlib.redirect_stdout(buf3):
                    self.assertEqual(hc.main(["evaluate", "--corpus", cdir, "--router", "hr", "--out", odir]), 0)
                self.assertIn("Total (3 boards)", buf3.getvalue())
            self.assertTrue(os.path.isfile(eval_json))
            self.assertTrue(os.path.isfile(eval_md))

            # collect_reference_fingerprints with mocked bench.demo_boards
            with mock.patch.object(hc.bench, "demo_boards", return_value=[os.path.join(cdir, written[0]["pcb_file"])]):
                refs = hc.collect_reference_fingerprints([("missing", os.path.join(tmp, "none"))], include_demos=True)
                self.assertEqual(len(refs), 1)
                self.assertEqual(refs[0][0], "kicad_demos_8")


class HeldoutCorpusRepoIntegrityTest(unittest.TestCase):
    """Integrity checks on committed bench/corpus/heldout/ and bench/sweeps/2026-12-13_e4-heldout-corpus/."""

    def test_manifest_checksums_licences_strata_and_dedupe_against_krt_and_demos(self):
        refs = hc.collect_reference_fingerprints([("krt_21", KRT_DIR)], include_demos=False)
        self.assertEqual(len(refs), 21)
        problems = hc.validate_manifest(HELDOUT_DIR, reference_fps=refs)
        self.assertEqual(problems, [])

        manifest = hc.load_manifest(HELDOUT_DIR)
        origins = {b["origin"] for b in manifest["boards"]}
        layers = {b["strata"]["layer_count"] for b in manifest["boards"]}
        densities = {b["strata"]["density"] for b in manifest["boards"]}
        accesses = {b["strata"]["pad_access"] for b in manifest["boards"]}
        self.assertEqual(origins, {"real", "synthetic"})
        self.assertEqual(layers, {"2L", "4L", "6L"})
        self.assertEqual(densities, {"low", "medium", "high"})
        self.assertEqual(accesses, {"standard-tht", "fine-pitch-smd", "dense-bga-like"})

        # Reference suites checked must include both kicad_demos_8 (8 boards) and krt_21 (21 boards).
        checked = {s["suite"]: len(s["boards"]) for s in manifest["reference_suites_checked"]}
        self.assertEqual(checked.get("kicad_demos_8"), 8)
        self.assertEqual(checked.get("krt_21"), 21)

        # OmniRouting exclusion must be explicitly recorded with availability/gating audit.
        omni = [e for e in manifest["exclusions"] if "omnirouting" in json.dumps(e).lower()]
        self.assertTrue(omni, "OmniRouting availability/permission exclusion missing")

    def test_corpus_json_readme_and_gitattributes_consistency(self):
        stored = corpus.load(HELDOUT_DIR)
        self.assertIsNotNone(stored)
        fresh = corpus.build(
            HELDOUT_DIR,
            synthetic=stored["synthetic"],
            source=stored["source"],
            keep_pours=[b["board"] for b in stored["boards"] if b["keep_pours"]],
            old=stored,
        )
        self.assertEqual(fresh, stored)

        manifest = hc.load_manifest(HELDOUT_DIR)
        with open(os.path.join(HELDOUT_DIR, "README.md"), encoding="utf-8") as f:
            readme = f.read()
        for entry in manifest["boards"]:
            self.assertIn(f"`{entry['board']}`", readme)
        self.assertIn("OmniRouting", readme)

        with open(os.path.join(ROOT, ".gitattributes"), encoding="utf-8") as f:
            lines = [l.split() for l in f.read().splitlines() if l.strip() and not l.startswith("#")]
        self.assertIn(["bench/corpus/**", "-text"], lines)

    def test_saved_evaluation_sweep_matches_manifest_and_has_no_local_paths(self):
        manifest = hc.load_manifest(HELDOUT_DIR)
        scores_path = os.path.join(SWEEP_DIR, "scores.json")
        readme_path = os.path.join(SWEEP_DIR, "README.md")
        with open(scores_path, encoding="utf-8") as f:
            raw_json = f.read()
        scores = json.loads(raw_json)
        with open(readme_path, encoding="utf-8") as f:
            readme = f.read()

        # No local Windows/user paths committed in sweep JSON or README.
        for label, text in (("scores.json", raw_json), ("README.md", readme)):
            self.assertIsNone(re.search(r"(?<![A-Za-z])[A-Za-z]:[/\\]", text), f"local drive path leaked into {label}")
            self.assertIsNone(re.search(r"/Users/|/home/", text), f"local user path leaked into {label}")

        self.assertEqual(
            [b["board"] for b in scores["boards"]],
            [b["board"] for b in manifest["boards"]],
        )
        self.assertEqual(scores["reconciliation_discrepancies"], [])
        self.assertEqual(scores["overall"]["native_metrics"]["new_drc_violations"], 0)
        self.assertEqual(scores["overall"]["missing_outputs"], 0)
        self.assertGreater(scores["overall"]["work"]["expansions"], 0)
        self.assertIn("NOT speed evidence", readme)
        for entry in manifest["boards"]:
            self.assertIn(f"`{entry['board']}`", readme)


class SecondSealTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        for name in hc.SEALED_SETS:
            folder = self.root / "corpus" / name
            folder.mkdir(parents=True)
            shutil.copyfile(hc.BENCH_DIR / "corpus" / name / "manifest.json", folder / "manifest.json")
        self.folder = self.root / "corpus" / "heldout2"
        self.manifest = hc.load_manifest(self.folder)
        self.entry = self.manifest["boards"][0]

    def test_committed_seals_and_all_records(self):
        with mock.patch.object(hc, "evaluate_board_entry") as evaluate, contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(hc.main([]), 0)
            evaluate.assert_not_called()
        directory = hc.BENCH_DIR / "corpus" / "heldout2"
        boards = self.manifest["boards"]
        self.assertGreaterEqual(len(boards), 20)
        first = hc.load_manifest(HELDOUT_DIR)
        for key in ("board", "sha256", "geometry_hash"):
            values = {b[key].lower() for b in boards}
            self.assertEqual(len(values), len(boards))
            self.assertTrue(values.isdisjoint(b[key].lower() for b in first["boards"]))
        self.assertEqual(len({b["source"]["upstream_repo"].lower() for b in boards}), len(boards))
        references = {s["suite"]: len(s["boards"]) for s in self.manifest["reference_suites_checked"]}
        self.assertEqual(references, dict(kicad_demos_8=8, krt_21=21, heldout=17, complex=19,
                                          copperhead=18, hard_regions=36, power=3, large=6))
        for entry in boards:
            self.assertEqual(entry["licence"], "MIT")
            notice = (directory / entry["licence_files"][0]).read_text(encoding="utf-8")
            self.assertIn(entry["copyright"], notice)
            self.assertIn("Permission is hereby granted, free of charge", notice)
            self.assertIn("THE SOFTWARE IS PROVIDED", notice)
            self.assertEqual(entry["metrics"], hc.compact_fingerprint(hc.fingerprint_file(directory / entry["file"])))
            self.assertEqual(entry["source"]["rules_origin"], entry["source"]["upstream_path"][:-3] + "pro")
        stored = corpus.load(directory)
        self.assertEqual(stored, corpus.build(directory, source=stored["source"], synthetic=False))

    def test_manifest_rejects_results_invalid_provenance_duplicates_and_short_sets(self):
        for reason, target, change in (
            ("schema", self.manifest, {"results": []}),
            ("at least 20", self.manifest, {"boards": self.manifest["boards"][:19]}),
            ("access rule", self.manifest["sources"][0], {"may_open": "anyone"}),
            ("only input", self.entry, {"routed": 10}),
            ("only input", self.entry["metrics"], {"expansions": 0}),
            ("provenance", self.entry["source"], {"commit": "main"}),
            ("provenance", self.entry["source"], {"url": "https://example.org/other"}),
            ("provenance", self.entry, {"licence": "NOASSERTION"}),
            ("provenance", self.entry, {"origin": "synthetic"}),
            ("duplicate", self.entry, {"sha256": self.manifest["boards"][1]["sha256"]}),
            ("reference suite", self.entry, {"sha256": self.manifest["reference_suites_checked"][0]["boards"][0]["sha256"]}),
        ):
            with self.subTest(change=list(change)), mock.patch.dict(target, change):
                hc.write_manifest(self.folder, self.manifest)
                self.assertIn(reason, hc.check_seals(self.root)[0])

    def test_other_corpus_manifest_and_lfs_pointer(self):
        path = self.root / "corpus" / "other"
        path.mkdir()
        (path / "sources.json").write_text(json.dumps(self.entry["source"]), encoding="utf-8")
        self.assertIn("sources.json", hc.check_seals(self.root)[0])
        (path / "sources.json").write_text("{}", encoding="utf-8")
        (path / "renamed.kicad_pcb").write_text(
            "version https://git-lfs.github.com/spec/v1\noid sha256:" + self.entry["sha256"] + "\nsize 100\n",
            encoding="utf-8")
        self.assertIn("renamed.kicad_pcb", hc.check_seals(self.root)[0])

    def test_renamed_attachment_matches_by_content(self):
        attachment = self.root / "sweeps" / "renamed.kicad_pcb"
        attachment.parent.mkdir()
        attachment.write_text(_sample_kicad10_board(), encoding="utf-8")
        self.entry["sha256"] = hc.file_sha256(attachment)
        hc.write_manifest(self.folder, self.manifest)
        self.assertIn("sealed board in benchmark record", hc.check_seals(self.root)[0])

    def test_leak_fails_before_validation_or_evaluation(self):
        first = hc.load_manifest(HELDOUT_DIR)["boards"][0]
        for rel, leak in (
            ("history/sample/nested/run.json", {"input_sha256": self.entry["sha256"].upper()}),
            ("sweeps/sample/sub/rows.csv", self.entry["board"].upper() + ".kicad_pcb,10"),
            ("history/other/raw.jsonl.gz", self.entry["source"]["url"]),
            ("sweeps/old/results.zip", self.entry["board"]),
            ("sweeps/2026-12-13_e4-heldout-corpus/scores.json", first["sha256"]),
            ("history/other/" + first["board"] + ".txt", "renamed"),
        ):
            with self.subTest(rel=rel):
                path = self.root / rel
                path.parent.mkdir(parents=True, exist_ok=True)
                raw = json.dumps(leak).encode() if isinstance(leak, dict) else leak.encode()
                if path.suffix == ".zip":
                    with zipfile.ZipFile(path, "w") as archive:
                        archive.writestr("samples/rows.tsv", raw)
                else:
                    path.write_bytes(gzip.compress(raw) if path.suffix == ".gz" else raw)
                err = io.StringIO()
                with mock.patch.object(hc, "BENCH_DIR", self.root), mock.patch.object(hc, "validate_manifest") as validate, \
                        contextlib.redirect_stderr(err):
                    self.assertEqual(hc.main(["check"]), 1)
                    self.assertEqual(hc.main(["validate", str(self.folder)]), 1)
                    validate.assert_not_called()
                self.assertIn("sealed board in benchmark record " + rel, err.getvalue())
                path.unlink()

    def test_missing_manifest_fails_closed(self):
        (self.folder / "manifest.json").unlink()
        with mock.patch.object(hc, "BENCH_DIR", self.root), contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(hc.main([]), 1)
        self.assertIn("cannot check sealed sets", err.getvalue())


@unittest.skipUnless(HAVE_PCBNEW or REQUIRE_LIVE, "pcbnew not available")
class LiveKiCadHeldoutCorpusTest(unittest.TestCase):
    def setUp(self):
        if not HAVE_PCBNEW:
            self.fail("KR_REQUIRE_LIVE=1 but pcbnew could not be imported")

    def test_every_heldout_board_loads_in_kicad_with_matching_layers_and_zero_demo_duplicates(self):
        manifest = hc.load_manifest(HELDOUT_DIR)
        for entry in manifest["boards"]:
            path = os.path.join(HELDOUT_DIR, *entry["file"].split("/"))
            board = pcbnew.LoadBoard(path)
            cu_layers = len(list(board.GetEnabledLayers().CuStack()))
            self.assertEqual(cu_layers, entry["metrics"]["copper_layers"], entry["board"])

        # Live deduplication check against installed KiCad 8 demos + 21 KRT boards.
        refs = hc.collect_reference_fingerprints([("krt_21", KRT_DIR)], include_demos=True)
        demo_count = sum(1 for suite, _ in refs if suite == "kicad_demos_8")
        if REQUIRE_LIVE:
            self.assertEqual(demo_count, 8)
        self.assertEqual(hc.validate_manifest(HELDOUT_DIR, reference_fps=refs), [])

    def test_live_frozen_placement_eval_and_missing_output_scoring(self):
        if not HAVE_KICAD or not ROUTER or not os.path.exists(ROUTER):
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 requires KiCad CLI and KR_ROUTER")
            self.skipTest("KiCad CLI or KR_ROUTER not available")

        manifest = hc.load_manifest(HELDOUT_DIR)
        # Pick the lightest synthetic board and run both live routing AND simulated missing-output scoring.
        entry = next(b for b in manifest["boards"] if b["board"] == "synth_2l_low_tht")
        with tempfile.TemporaryDirectory() as tmp:
            row_ok = hc.evaluate_board_entry(
                entry, HELDOUT_DIR, os.path.join(tmp, "ok"), ROUTER, router_args=["--threads", "2"], route_timeout=120
            )
            self.assertEqual(row_ok["execution_status"], "ok")
            self.assertTrue(row_ok["whole_board_clean_pass"])
            self.assertEqual(row_ok["native_metrics"]["new_drc_violations"], 0)
            self.assertGreater(row_ok["work"]["expansions"], 0)
            self.assertTrue(row_ok["reconciliation"]["baseline_matches_kicad"])
            self.assertTrue(row_ok["reconciliation"]["routed_matches_kicad"])
            self.assertTrue(row_ok["reconciliation"]["pad_identities_preserved"])

            row_miss = hc.evaluate_board_entry(
                entry, HELDOUT_DIR, os.path.join(tmp, "miss"), ROUTER, simulate_missing=True
            )
            self.assertEqual(row_miss["execution_status"], "missing_session")
            self.assertFalse(row_miss["whole_board_clean_pass"])
            self.assertEqual(row_miss["whole_nets"]["clean_complete"], 0)
            self.assertEqual(row_miss["whole_nets"]["routable"], row_ok["whole_nets"]["routable"])
            self.assertEqual(row_miss["independent_connections"]["clean_connected"], 0)
            self.assertEqual(row_miss["independent_connections"]["total"], row_ok["independent_connections"]["total"])
            self.assertTrue(row_miss["reconciliation"]["baseline_matches_kicad"])


if __name__ == "__main__":
    unittest.main()
