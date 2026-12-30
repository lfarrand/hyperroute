# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline physical-mutation tests. KR_REQUIRE_LIVE=1 adds 104 KiCad runs."""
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


def coupon():
    parts = ['''(kicad_pcb (version 20260206) (generator "hyperroute")
(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
(gr_rect (start 0 0) (end 40 30) (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))
# Keep this comment, including unmatched punctuation (.
''']
    for i, (x, y, net) in enumerate(((5, 6, "A"), (35, 6, "A"), (10, 13, "B"), (30, 13, "B"),
                                     (10, 24, "C"), (30, 24, "C"))):
        parts.append(f'''(footprint "Land" (layer "F.Cu") (at {x} {y}) (property "Reference" "J{i}")
 (pad "1" thru_hole circle (at 0 0) (size 2 2) (drill 0.8) (layers "*.Cu" "*.Mask")
 (net "{net}") (uuid "p{i}")))''')
    parts.append('''(segment (start 5 6) (end 35 6) (width 0.5) (layer "F.Cu") (net "A") (uuid "a"))
(segment (start 10 13) (end 30 13) (width 0.5) (layer "F.Cu") (net "B") (uuid "b"))
(via (at 20 13) (size 1.2) (drill 0.5) (layers "F.Cu" "B.Cu") (net "B") (uuid "v"))
(zone (net "C") (layer "B.Cu") (uuid "z")
 (polygon (pts (xy 3 20) (xy 37 20) (xy 37 27) (xy 3 27)))
 (filled_polygon (layer "B.Cu") (pts (xy 3 20) (xy 37 20) (xy 37 27) (xy 3 27))))
)''')
    return "\n".join(parts)


def report(*violations):
    return dict(kicad_version="10.0.9", coordinate_units="mm", violations=list(violations), unconnected_items=[])


def finding(kind, *ids, at=(5, 6)):
    return dict(type=kind, items=[dict(uuid=uid, pos=dict(x=at[0], y=at[1])) for uid in ids])


class Parity(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.path = Path(self.tmp.name) / "coupon.kicad_pcb"
        self.path.write_bytes(coupon().encode())
        self.path.with_suffix(".kicad_dru").write_text("(version 1)")

    def test_physical_replay(self):
        for kind in parity.CLASSES:
            with self.subTest(kind=kind):
                clean = coupon()
                if kind == parity.CONTROL:
                    clean, _, _ = parity.mutate(clean, "floating_via", 0)
                changed, record, splice = parity.mutate(clean, kind, 0)
                self.assertEqual((changed, record, splice), parity.mutate(clean, kind, 0))
                self.assertEqual(record["clean_sibling_hash"], parity.digest(clean))
                self.assertTrue(record["coordinates_mm"] and record["layer"] and record["object_identities"])
                parity.verify_site(clean, changed, *splice)
                unrelated = changed.replace("(at 5 6)", "(at 5 7)")
                with self.assertRaises(ValueError):
                    parity.verify_site(clean, unrelated, *splice)
                self.assertEqual(parity.native_check(clean, changed, record), kind != parity.LEGAL)
        with self.assertRaises(ValueError):
            parity.verify_site("ab", "(other)", 0, 2, "(other)")
        with self.assertRaises(parity.NoSite):
            parity.free_point({"outers": []}, 1)

    def test_location_baseline_and_false_negatives(self):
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
            result = parity.run(self.path, [(kind, 2)], lambda *_: False, lambda path: before if path.read_text() == coupon() else hit)
            self.assertFalse(result["passed"])
            self.assertEqual(result["rows"][0]["reproducer"]["seed"], 2)
            self.assertEqual(result["matrix"][kind]["disagree"], 1)
            self.assertEqual(set(result["matrix"][kind]), set(parity.STATES))
        with self.assertRaises(ValueError):
            parity.findings(dict(report(), coordinate_units="in"))

    def test_controls(self):
        _, r, _ = parity.mutate(coupon(), parity.LEGAL, 1)
        self.assertEqual(parity.compare(r, report(), report(), False), "supported_agree")
        self.assertEqual(parity.compare(r, report(), report(), True), "disagree")
        self.assertEqual(parity.compare(r, report(), report(finding("clearance", r["object_identities"][0], at=r["coordinates_mm"][0])), False),
                         "disagree")
        self.assertEqual(parity.compare(r, report(), dict(report(), ignored_checks=[{"key": "clearance"}]), False),
                         "unobservable")
        clean, prior, _ = parity.mutate(coupon(), "floating_via", 1)
        changed, rec, _ = parity.mutate(clean, parity.CONTROL, 1)
        old = finding("via_dangling", *prior["object_identities"])
        new = finding("shorting_items", *rec["object_identities"], at=rec["coordinates_mm"][0])
        self.assertEqual(parity.compare(rec, report(old), report(new), True), "disagree")

        def oracle(path):
            self.assertNotEqual(path, self.path)
            self.assertEqual(path.with_suffix(".kicad_dru").read_text(), "(version 1)")
            return {coupon(): report(), clean: report(old), changed: report(new, old)}[path.read_text()]

        self.assertTrue(parity.run(self.path, [(parity.CONTROL, 1)], oracle=oracle)["passed"])
        self.assertFalse(parity.run(self.path, [(parity.CONTROL, 1)], oracle=lambda _: report())["passed"])
        self.assertEqual(self.path.read_text(), coupon())

    def test_no_oracle_or_site(self):
        for oracle in (lambda _: None, lambda _: {"kicad_version": "10.0.9"}, lambda _: {"kicad_version": "11"}):
            result = parity.run(self.path, [(parity.LEGAL, 0)], oracle=oracle)
            self.assertFalse(result["passed"])
            self.assertEqual(result["rows"][0]["state"], "unobservable")
        self.path.write_text("(kicad_pcb (version 20260206))")
        result = parity.run(self.path, [("cut_track", 5)], oracle=lambda _: report())
        self.assertFalse(result["passed"])
        self.assertEqual(result["rows"][0]["state"], "skipped")

    def test_oracle_arguments_and_cli(self):
        def fake(cmd, cwd, **kwargs):
            self.assertIn("--refill-zones", cmd)
            self.assertEqual(cmd[cmd.index("--format")+1], "json")
            (cwd / cmd[cmd.index("-o")+1]).write_text(json.dumps(report()))
        output = io.StringIO()
        with patch.object(parity.subprocess, "run", fake), contextlib.redirect_stdout(output):
            self.assertEqual(parity.main([str(self.path), "--count", "1", "--defect", parity.LEGAL]), 0)
        self.assertTrue(json.loads(output.getvalue())["passed"])
        with patch.object(parity.subprocess, "run", side_effect=FileNotFoundError):
            self.assertFalse(parity.run(self.path, [("cut_track", 1)])["passed"])
        with self.assertRaises(ValueError):
            parity.run(self.path, [("cut_track", 1)], oracle=lambda p: p.write_text("bad"))

    @unittest.skipUnless(os.environ.get("KR_REQUIRE_LIVE") == "1", "live KiCad opt-in")
    def test_104_live_boards(self):
        root = Path(os.environ.get("KICAD_DEMOS", "/usr/share/kicad/demos"))
        seen = set()
        for demo, kinds in (("ecc83/ecc83-pp", [k for k in parity.CLASSES if k != "via_short"]),
                            ("pic_programmer/pic_programmer", ["via_short"])):
            result = parity.run((root / demo).with_suffix(".kicad_pcb"),
                                [(k, seed) for k in kinds for seed in range(8)])
            self.assertTrue(result["passed"], [r for r in result["rows"] if r["state"] != "supported_agree"])
            seen.update(row["mutation_sha256"] for row in result["rows"])
        self.assertEqual(len(seen), 104)


if __name__ == "__main__":
    unittest.main()
