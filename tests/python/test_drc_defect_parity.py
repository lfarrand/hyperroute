# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline physical-mutation and C++ parity tests. KR_REQUIRE_LIVE=1 adds >= 100 live KiCad runs."""
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import drc_defect_parity as parity
import drc_physical_compare as physical_compare


def coupon():
    parts = ['''(kicad_pcb (version 20260206) (generator "hyperroute")
(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
(net 0 "")
(net 1 "A")
(net 2 "B")
(net 3 "C")
(gr_rect (start 0 0) (end 40 30) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
# Keep this comment, including unmatched punctuation (.
''']
    for i, (x, y, net_id, net) in enumerate(((5, 6, 1, "A"), (35, 6, 1, "A"), (10, 13, 2, "B"), (30, 13, 2, "B"),
                                             (10, 24, 3, "C"), (30, 24, 3, "C"))):
        parts.append(f'''(footprint "Land" (layer "F.Cu") (at {x} {y}) (property "Reference" "J{i}")
 (pad "1" thru_hole circle (at 0 0) (size 2 2) (drill 0.8) (layers "*.Cu" "*.Mask")
 (net {net_id} "{net}") (uuid "p{i}")))''')
    parts.append('''(segment (start 5 6) (end 35 6) (width 0.5) (layer "F.Cu") (net 1) (uuid "a"))
(segment (start 10 13) (end 30 13) (width 0.5) (layer "F.Cu") (net 2) (uuid "b"))
(segment (start 10 13) (end 30 13) (width 0.5) (layer "B.Cu") (net 2) (uuid "b-back"))
(via (at 20 13) (size 1.2) (drill 0.5) (layers "F.Cu" "B.Cu") (net 2) (uuid "v"))
(zone (net 3) (net_name "C") (layer "B.Cu") (uuid "z")
 (connect_pads (clearance 0.3))
 (min_thickness 0.2)
 (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.4))
 (polygon (pts (xy 3 20) (xy 37 20) (xy 37 27) (xy 3 27)))
 (filled_polygon (layer "B.Cu") (pts (xy 3 20) (xy 37 20) (xy 37 27) (xy 3 27))))
)''')
    return "\n".join(parts)


def report(*violations, unconnected=()):
    return dict(
        kicad_version="10.0.9",
        coordinate_units="mm",
        violations=list(violations),
        unconnected_items=list(unconnected),
    )


def finding(kind, *ids, at=(5, 6), severity="error"):
    return dict(type=kind, severity=severity,
                items=[dict(uuid=uid, description=f"Item {uid}", pos=dict(x=at[0], y=at[1])) for uid in ids])


class Parity(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name) / "coupon.kicad_pcb"
        self.path.write_bytes(coupon().encode())
        self.path.with_suffix(".kicad_dru").write_text("(version 1)", encoding="utf-8")

    def test_physical_replay_all_defects_and_paired_controls(self):
        self.assertEqual(set(parity.NEGATIVE_CONTROLS.values()), set(parity.DEFECT_CLASSES))
        for kind in parity.CLASSES:
            with self.subTest(kind=kind):
                clean = coupon()
                if kind == parity.CONTROL:
                    clean, _, _ = parity.mutate(clean, "floating_via", 0)
                changed, record, splice = parity.mutate(clean, kind, 0)
                self.assertEqual((changed, record, splice), parity.mutate(clean, kind, 0))
                self.assertEqual(record["clean_sibling_hash"], parity.digest(clean))
                self.assertTrue(record["coordinates_mm"] and record["layer"] and record["object_identities"])
                self.assertEqual(record["is_negative_control"], kind in parity.NEGATIVE_CONTROLS)
                parity.verify_site(clean, changed, *splice)
                unrelated = changed.replace("(at 5 6)", "(at 5 7)")
                with self.assertRaises(ValueError):
                    parity.verify_site(clean, unrelated, *splice)
                expected_hit = kind not in parity.NEGATIVE_CONTROLS
                self.assertEqual(parity.native_check(clean, changed, record), expected_hit)
        with self.assertRaises(ValueError):
            parity.verify_site("ab", "(other)", 0, 2, "(other)")
        with self.assertRaises(parity.NoSite):
            parity.free_point({"outers": []}, 1)

    def test_native_cpp_checker_on_coupon_all_classes(self):
        cpp_bin = parity.find_native_checker()
        if cpp_bin is None:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("KR_LOCAL_CHECK must point to kr_local_board_check when KR_REQUIRE_LIVE=1")
            self.skipTest("KR_LOCAL_CHECK not set")
        clean = coupon()
        with tempfile.TemporaryDirectory() as d:
            p = Path(d) / "coupon.kicad_pcb"
            p.write_bytes(clean.encode())
            base = parity.run_cpp_drc(cpp_bin, p)
            self.assertTrue(base["ok"])
            self.assertTrue(base["zones_refilled"])
            for kind in parity.CLASSES:
                with self.subTest(kind=kind):
                    c = clean
                    before = base
                    if kind == parity.CONTROL:
                        c, _, _ = parity.mutate(c, "floating_via", 0)
                        p.write_bytes(c.encode())
                        before = parity.run_cpp_drc(cpp_bin, p)
                    changed, rec, _ = parity.mutate(c, kind, 0)
                    p.write_bytes(changed.encode())
                    after = parity.run_cpp_drc(cpp_bin, p)
                    hit = parity.site_local_hit(before, after, rec, check_caps=False)
                    expected_hit = kind not in parity.NEGATIVE_CONTROLS
                    self.assertEqual(hit, expected_hit, (kind, rec, after["violations"], after["unconnected_items"]))
        # Also verify parity.run() end-to-end with the native C++ checker on both legal and control cases.
        clean_ctrl, prior, _ = parity.mutate(clean, "floating_via", 0)
        changed_ctrl, rec_ctrl, _ = parity.mutate(clean_ctrl, parity.CONTROL, 0)
        old = finding("via_dangling", *prior["object_identities"], at=prior["coordinates_mm"][0])
        new = finding("shorting_items", *rec_ctrl["object_identities"], at=rec_ctrl["coordinates_mm"][0])

        def mock_oracle(path):
            text = path.read_text(encoding="utf-8")
            if text == clean_ctrl:
                return report(old)
            if text == changed_ctrl:
                return report(old, new)
            return report()

        res = parity.run(self.path, [(parity.LEGAL, 0), (parity.CONTROL, 0)],
                         require_native_cpp=True, oracle=mock_oracle)
        self.assertEqual(res["checker"], "native_cpp")
        self.assertTrue(res["passed"], res["rows"])

    def test_confusion_matrix_location_baseline_and_reproducer(self):
        repro_dir = Path(self.tmp.name) / "repros"
        for kind, name in (("cut_track", "unconnected_items"), ("crossing_short", "tracks_crossing")):
            _, r, _ = parity.mutate(coupon(), kind, 2)
            violation = finding(name, *r["object_identities"], at=r["coordinates_mm"][0])
            far = report(finding(name, *r["object_identities"], at=(90, 80)))
            self.assertEqual(parity.compare(r, report(), far, True), "unobservable")
            hit = report(violation)
            before = report(finding(name, "elsewhere"))
            self.assertEqual(parity.compare(r, before, hit, False), "disagree")
            self.assertEqual(parity.compare(r, before, hit, True), "supported_agree")
            self.assertEqual(parity.compare(r, before, hit, None), "unsupported")
            for after in (None, before, report(finding(name, "far"))):
                self.assertEqual(parity.compare(r, before, after, True), "unobservable")
            self.assertEqual(parity.compare(r, hit, hit, True), "unobservable")
            result = parity.run(
                self.path,
                [(kind, 2)],
                checker=lambda *_: False,
                oracle=lambda path: before if path.read_text() == coupon() else hit,
                reproducer_dir=repro_dir,
            )
            self.assertFalse(result["passed"])
            self.assertEqual(result["rows"][0]["reproducer"]["seed"], 2)
            self.assertEqual(result["matrix"][kind]["disagree"], 1)
            self.assertEqual(set(result["matrix"][kind]), set(parity.STATES))
            self.assertEqual(result["confusion_matrix"][kind]["fn"], 1)
            self.assertEqual(result["confusion_matrix"][kind]["tp"], 0)
            self.assertEqual(set(result["confusion_matrix"][kind]), set(parity.CONFUSION_KEYS))
            saved = Path(result["rows"][0]["reproducer"]["path"])
            self.assertTrue((saved / "clean.kicad_pcb").is_file())
            self.assertTrue((saved / "mutated.kicad_pcb").is_file())
            self.assertTrue((saved / "mutated.kicad_dru").is_file())
            self.assertTrue((saved / "reproducer.json").is_file())
        with self.assertRaises(ValueError):
            parity.findings(dict(report(), coordinate_units="in"))

    def test_cap_saturation_is_unobservable_never_pass(self):
        saturated_opens = report(unconnected=[finding("unconnected_items", f"u{i}")
                                              for i in range(physical_compare.OPEN_CAP)])
        with self.assertRaises(ValueError):
            parity.findings(saturated_opens)
        saturated_clr = report(*[finding("clearance", f"c{i}")
                                 for i in range(physical_compare.DRC_TYPE_CAP)])
        with self.assertRaises(ValueError):
            parity.findings(saturated_clr)
        res = parity.run(self.path, [(parity.LEGAL, 0)], checker=lambda *_: False, oracle=lambda _: saturated_clr)
        self.assertFalse(res["passed"])
        self.assertEqual(res["rows"][0]["state"], "unobservable")
        self.assertEqual(res["confusion_matrix"]["crossing_short"]["unobservable"], 1)
        self.assertEqual(res["confusion_matrix"]["crossing_short"]["tn"], 0)

    def test_controls_and_parallel_seed_replay(self):
        _, r, _ = parity.mutate(coupon(), parity.LEGAL, 1)
        self.assertEqual(parity.compare(r, report(), report(), False), "supported_agree")
        self.assertEqual(parity.compare(r, report(), report(), True), "disagree")
        self.assertEqual(
            parity.compare(r, report(), report(finding("clearance", r["object_identities"][0],
                                                       at=r["coordinates_mm"][0])), False),
            "disagree",
        )
        self.assertEqual(
            parity.compare(r, report(), dict(report(), ignored_checks=[{"key": "clearance"}]), False),
            "unobservable",
        )
        clean, prior, _ = parity.mutate(coupon(), "floating_via", 1)
        changed, rec, _ = parity.mutate(clean, parity.CONTROL, 1)
        old = finding("via_dangling", *prior["object_identities"])
        new = finding("shorting_items", *rec["object_identities"], at=rec["coordinates_mm"][0])
        self.assertEqual(parity.compare(rec, report(old), report(new), True), "disagree")

        def oracle(path):
            self.assertNotEqual(path, self.path)
            self.assertEqual(path.with_suffix(".kicad_dru").read_text(), "(version 1)")
            return {coupon(): report(), clean: report(old), changed: report(new, old)}[path.read_text()]

        res_serial = parity.verify_seed_replay(
            self.path,
            [(parity.CONTROL, 1), (parity.LEGAL, 0), ("legal_cut_track", 0)],
            checker=parity.native_check,
            oracle=lambda p: report() if p.read_text() not in (clean, changed) else oracle(p),
            jobs=1,
        )
        res_parallel = parity.run(
            self.path,
            [(parity.CONTROL, 1), (parity.LEGAL, 0), ("legal_cut_track", 0)],
            checker=parity.native_check,
            oracle=lambda p: report() if p.read_text() not in (clean, changed) else oracle(p),
            jobs=2,
        )
        self.assertTrue(res_serial["passed"])
        self.assertEqual(res_serial, res_parallel)
        self.assertEqual(res_serial["confusion_matrix"]["crossing_short"]["tn"], 1)
        self.assertEqual(res_serial["confusion_matrix"]["cut_track"]["tn"], 1)
        self.assertFalse(parity.run(self.path, [(parity.CONTROL, 1)], checker=parity.native_check,
                                    oracle=lambda _: report())["passed"])
        self.assertEqual(self.path.read_text(), coupon())

        # Non-deterministic oracle/checker is caught by verify_seed_replay.
        calls = [0]

        def flaky(*_):
            calls[0] += 1
            return calls[0] == 1

        with self.assertRaises(ValueError):
            parity.verify_seed_replay(self.path, [(parity.LEGAL, 0)], checker=flaky, oracle=lambda _: report())

    def test_no_oracle_or_site_or_missing_cpp_checker(self):
        with self.assertRaises(ValueError):
            parity.run(self.path, [(parity.LEGAL, 0)], native_checker_bin=Path(self.tmp.name) / "missing.exe",
                       require_native_cpp=True)
        for oracle in (lambda _: None, lambda _: {"kicad_version": "10.0.9"}, lambda _: {"kicad_version": "11"}):
            result = parity.run(self.path, [(parity.LEGAL, 0)], checker=parity.native_check, oracle=oracle)
            self.assertFalse(result["passed"])
            self.assertEqual(result["rows"][0]["state"], "unobservable")
        self.path.write_text("(kicad_pcb (version 20260206))", encoding="utf-8")
        result = parity.run(self.path, [("cut_track", 5)], checker=parity.native_check, oracle=lambda _: report())
        self.assertFalse(result["passed"])
        self.assertEqual(result["rows"][0]["state"], "skipped")
        self.assertEqual(result["confusion_matrix"]["cut_track"]["skipped"], 1)

    def test_allow_soldermask_bridges_filtered(self):
        # Footprint marked allow_soldermask_bridges must not be picked as a solder_mask_bridge pair.
        board_text = '''(kicad_pcb (version 20260206) (generator "hyperroute")
(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
(net 0 "") (net 1 "A") (net 2 "B")
(gr_rect (start 0 0) (end 40 30) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
(footprint "Jumper" (layer "B.Cu") (at 10 10) (property "Reference" "JP1")
 (attr exclude_from_bom allow_soldermask_bridges)
 (pad "1" smd rect (at -0.5 0) (size 0.6 0.6) (layers "B.Cu" "B.Mask") (net 1 "A") (uuid "jp1"))
 (pad "2" smd rect (at 0.5 0) (size 0.6 0.6) (layers "B.Cu" "B.Mask") (net 2 "B") (uuid "jp2")))
(footprint "R1" (layer "B.Cu") (at 25 10) (property "Reference" "R1")
 (pad "1" smd rect (at -1.0 0) (size 0.8 0.8) (layers "B.Cu" "B.Mask") (net 1 "A") (uuid "r1"))
 (pad "2" smd rect (at 1.0 0) (size 0.8 0.8) (layers "B.Cu" "B.Mask") (net 2 "B") (uuid "r2")))
)'''
        _, rec, _ = parity.mutate(board_text, "solder_mask_bridge", 0)
        self.assertNotEqual(set(rec["object_identities"]), {"jp1", "jp2"})

    def test_oracle_arguments_cli_and_drift(self):
        def fake_drc(cmd, cwd, **kwargs):
            self.assertIn("--refill-zones", cmd)
            self.assertEqual(cmd[cmd.index("--format") + 1], "json")
            (cwd / cmd[cmd.index("-o") + 1]).write_text(json.dumps(report()), encoding="utf-8")

        output = io.StringIO()
        with patch.object(parity.subprocess, "run", fake_drc), \
             patch.dict(os.environ, {"KR_LOCAL_CHECK": ""}, clear=False), \
             contextlib.redirect_stdout(output):
            self.assertEqual(parity.main([str(self.path), "--count", "1", "--defect", parity.LEGAL]), 0)
        self.assertTrue(json.loads(output.getvalue())["passed"])
        with patch.object(parity.subprocess, "run", side_effect=FileNotFoundError), \
             patch.dict(os.environ, {"KR_LOCAL_CHECK": ""}, clear=False):
            self.assertFalse(parity.run(self.path, [("cut_track", 1)])["passed"])
        with self.assertRaises(ValueError):
            parity.run(self.path, [("cut_track", 1)], checker=parity.native_check,
                       oracle=lambda p: p.write_text("bad", encoding="utf-8"))

        # Test compare_drift and --drift CLI: clean vs drifted upstream report.
        seen_cmds = []

        def fake_drift_runner(cmd, cwd, check=True):
            seen_cmds.append(cmd)
            self.assertIn("--refill-zones", cmd)
            out_file = Path(cwd) / cmd[cmd.index("-o") + 1]
            if cmd[0] == "docker":
                self.assertIn("--network=none", cmd)
                rep = report(finding("clearance", "u1", "u2", at=(10, 10)))
                rep["kicad_version"] = "10.99.0"
            else:
                rep = report()
            out_file.write_text(json.dumps(rep), encoding="utf-8")

        drift_out = Path(self.tmp.name) / "drift_out"
        drift_rep = parity.compare_drift([self.path], drift_out, runner=fake_drift_runner)
        self.assertTrue(drift_rep["any_drift"])
        self.assertEqual(drift_rep["boards"]["coupon"]["physical_verdict"], "new")
        self.assertEqual(drift_rep["boards"]["coupon"]["count_delta"], {"error/clearance": 1})
        self.assertTrue((drift_out / "report.json").is_file())
        self.assertEqual(len(seen_cmds), 2)

        # CLI --drift with --upstream-cmd (clean pair).
        drift_out2 = Path(self.tmp.name) / "drift_out2"
        cli_out = io.StringIO()
        with patch.object(parity.subprocess, "run", fake_drc), contextlib.redirect_stdout(cli_out):
            rc = parity.main(["--drift", "--boards", str(self.path), "--out", str(drift_out2),
                              "--upstream-cmd", "kicad-cli"])
        self.assertEqual(rc, 0)
        parsed = json.loads(cli_out.getvalue())
        self.assertFalse(parsed["any_drift"])
        self.assertEqual(parsed["boards"]["coupon"]["physical_verdict"], "clean")

    @unittest.skipUnless(os.environ.get("KR_REQUIRE_LIVE") == "1", "live KiCad opt-in")
    def test_live_100plus_real_demos_cpp_parity_and_replay(self):
        root = Path(os.environ.get("KICAD_DEMOS", "/usr/share/kicad/demos"))
        jobs = max(1, min(4, os.cpu_count() or 1))
        seen = set()
        plan = (
            ("ecc83/ecc83-pp", [k for k in parity.CLASSES
                                if k not in ("via_short", "legal_floating_via", "legal_via_short")], 2),
            ("pic_programmer/pic_programmer", list(parity.CLASSES), 2),
            ("interf_u/interf_u", list(parity.CLASSES), 1),
        )
        for demo, kinds, seeds in plan:
            board = (root / demo).with_suffix(".kicad_pcb")
            cases = [(k, seed) for k in kinds for seed in range(seeds)]
            result = parity.run(board, cases, require_native_cpp=True, jobs=jobs)
            self.assertEqual(result["checker"], "native_cpp")
            self.assertTrue(result["passed"],
                            [(demo, r["defect_class"], r["seed"], r["state"], r.get("reason"))
                             for r in result["rows"] if r["state"] != "supported_agree"])
            seen.update(row["mutation_sha256"] for row in result["rows"])
        self.assertGreaterEqual(len(seen), 100)
        # Seed-replay determinism check on a real demo across positive + negative controls.
        replay = parity.verify_seed_replay(
            (root / "pic_programmer/pic_programmer.kicad_pcb"),
            [("cut_track", 0), ("legal_cut_track", 0), ("solder_mask_bridge", 0), ("legal_solder_mask_bridge", 0)],
            require_native_cpp=True,
            jobs=jobs,
        )
        self.assertTrue(replay["passed"])


if __name__ == "__main__":
    unittest.main()
