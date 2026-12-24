# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 384: the DSN keepouts at small holes and mask openings close no path that KiCad permits."""
import collections
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
sys.path.insert(0, TOOLS)
import kicad_noswig as ns  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

ROUTER = os.environ.get("KR_ROUTER")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"
LIVE = unittest.skipUnless(REQUIRE_LIVE or (ROUTER and shutil.which("kicad-cli")), "needs kicad-cli and KR_ROUTER")


def have_pcbnew():
    """Look for `pcbnew` in another process: an import here changes the reader of later test modules."""
    return subprocess.run([sys.executable, "-c", "import pcbnew"], capture_output=True, check=False).returncode == 0


def board_text(pads, extra="", mask=0.0, tenting="(tenting (front yes) (back yes))"):
    """A board of 20 mm x 4 mm. SIG must go from J1 to J2 past the pads at x = 10 mm."""
    feet = "".join('(footprint "T:J%d" (layer "F.Cu") (at %g 2) (property "Reference" "J%d" (at 0 -1 0) (layer "F.Fab"))'
                   ' (attr smd) (pad "1" smd rect (at 0 0) (size 0.6 0.6) (layers "F.Cu") (net "SIG")))\n' % (i, x, i)
                   for i, x in ((1, 2), (2, 18)))
    return ('(kicad_pcb (version 20260206) (generator "pcbnew") (generator_version "10.0") (general (thickness 1.6))\n'
            '(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (3 "B.Mask" user) (25 "Edge.Cuts" user)'
            ' (35 "F.Fab" user))\n(setup (pad_to_mask_clearance %g) %s)\n%s'
            '(footprint "T:H1" (layer "F.Cu") (at 10 2) (property "Reference" "H1" (at 0 -3 0) (layer "F.Fab"))\n%s)\n%s'
            '(gr_rect (start 0 0) (end 20 4) (stroke (width 0.05) (type solid)) (fill no) (layer "Edge.Cuts")))\n'
            % (mask, tenting, feet, pads, extra))


def holes(gap):
    """Two holes of 1.3 mm without copper, with `gap` between their edges."""
    return "".join('(pad "" np_thru_hole circle (at 0 %g) (size 1.3 1.3) (drill 1.3) (layers "*.Cu" "*.Mask"))\n' % y
                   for y in (-(gap + 1.3) / 2, (gap + 1.3) / 2))


def lands(gap):
    """Two plated pads of two nets with an opening in the solder mask on both faces."""
    return "".join('(pad "%d" thru_hole rect (at 0 %g) (size 1.2 1.2) (drill 0.6) (layers "*.Cu" "*.Mask") (net "N%d"))\n'
                   % (i, y, i) for i, y in ((1, -(gap + 1.2) / 2), (2, (gap + 1.2) / 2)))


def project(clearance=0.2, hole=0.25, severity=None):
    settings = {"rules": {"min_hole_clearance": hole, "min_copper_edge_clearance": 0.5, "min_clearance": 0.0,
                          "min_track_width": 0.1}}
    if severity:
        settings["rule_severities"] = {"solder_mask_bridge": severity}
    return {"board": {"design_settings": settings},
            "net_settings": {"classes": [{"name": "Default", "clearance": clearance, "track_width": 0.2,
                                          "via_diameter": 0.6, "via_drill": 0.3}]}}


class KeepoutText(unittest.TestCase):
    def write(self, folder, text, pro):
        path = os.path.join(folder, "b.kicad_pcb")
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        with open(os.path.join(folder, "b.kicad_pro"), "w", encoding="utf-8") as f:
            json.dump(pro, f)
        return path

    def exports(self, text, pro):
        """The DSN of each export path that this PC has."""
        with tempfile.TemporaryDirectory(prefix="hr-keepout-") as tmp:
            path = self.write(tmp, text, pro)
            jobs = {"free": "1"}
            if REQUIRE_LIVE or have_pcbnew():
                jobs["swig"] = "0"
            for name, no_swig in jobs.items():
                done = subprocess.run([sys.executable, os.path.join(TOOLS, "kicad_roundtrip.py"), "prepare", path,
                                       os.path.join(tmp, name)], env=dict(os.environ, KR_NO_SWIG=no_swig),
                                      capture_output=True, text=True, check=False)
                self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
                with open(json.loads(done.stdout.strip().splitlines()[-1])["dsn"], encoding="utf-8") as f:
                    yield name, f.read()

    def test_size_of_the_circle(self):
        self.assertEqual(ns.hole_keepout_nm(1000000, 250000, 200000), 1100000)
        self.assertEqual(ns.hole_keepout_nm(1000000, 250000, 300000), 1000000)
        self.assertEqual(ns.hole_keepout_nm(1000000, 0, 200000), 1000000)
        self.assertEqual(ns.hole_keepout_nm(0, 250000, 200000), 0)

    def test_circles_that_kicad_wrote(self):
        text = ('      (keepout "" (circle F.Cu 1500))\n      (keepout "" (circle "In 1" 1500.5 -2.5 3))\n'
                '      (keepout "" (circle B.Cu 500 1 2))\n    (keepout "" (polygon F.Cu 0  0 0  1 0  1 1  0 0))\n'
                '      (shape (circle F.Cu 1500))\n    (keepout "kr_graphic|copper|board|F.Cu" (circle F.Cu 1500))\n')
        self.assertEqual(kr.fit_hole_keepouts(text, 250000, 200000), text.replace(
            '(keepout "" (circle F.Cu 1500))', '(keepout "" (circle F.Cu 1100))').replace("1500.5", "1100.5").replace(
            '      (keepout "" (circle B.Cu 500 1 2))\n', ""))
        self.assertEqual(kr.fit_hole_keepouts(text, 0, 200000), text)

    def test_severity_in_the_project(self):
        for severity, ignored in (("ignore", True), ("warning", False), ("error", False), (None, False)):
            self.assertEqual(ns.mask_bridges_ignored(project(severity=severity)), ignored)
        for broken in ({}, None, {"board": []}, {"board": {"design_settings": {"rule_severities": "ignore"}}}):
            self.assertFalse(ns.mask_bridges_ignored(broken))

    def test_each_hole_has_a_record(self):
        # A class clearance above the hole clearance also needs the record, for the hole-to-hole check.
        for clearance, size in ((0.15, "1500"), (0.3, "1300")):
            for name, dsn in self.exports(board_text(holes(0.8)), project(clearance)):
                with self.subTest(clearance=clearance, path=name):
                    self.assertEqual(re.findall(r'\(keepout "" \(circle \S+ ([\d.]+)', dsn), [size] * 4)
                    self.assertEqual(len(re.findall(r'HR_PAD_V1_\S+ "\(250 - \(path hole 1300 ', dsn)), 2)

    def test_mask_openings_follow_the_severity(self):
        opening = '(gr_rect (start 5 1) (end 6 2) (stroke (width 0) (type solid)) (fill yes) (layer "F.Mask"))\n'
        for severity, pads, graphics in ((None, 4, 1), ("warning", 4, 1), ("ignore", 0, 0)):
            for name, dsn in self.exports(board_text(lands(0.55), opening, mask=0.2), project(0.15, severity=severity)):
                with self.subTest(severity=severity, path=name):
                    self.assertEqual(len(re.findall(r'"kr_graphic\|mask\|H1\|[FB]\.Mask\|net=', dsn)), pads)
                    self.assertGreaterEqual(dsn.count('"kr_graphic|') - pads, graphics)
                    self.assertEqual("kr_graphic|" in dsn, severity != "ignore")

    def test_open_vias_at_a_hole_keep_the_two_mask_openings_apart(self):
        line = r'"kr_graphic\|mask\|H1\|([FB])\.Mask" .*\(rule \(clearance 0\) \(clearance ([\d.]+)'
        for mask, tenting, faces in ((0.2, "(tenting (front no) (back yes))", ["F", "F"]),
                                     (0.2, "(tenting (front no) (back no))", ["B", "B", "F", "F"]),
                                     (0.2, "(tenting (front yes) (back yes))", []),
                                     (0.1, "(tenting (front no) (back no))", [])):  # the hole clearance is larger
            for name, dsn in self.exports(board_text(holes(0.8), mask=mask, tenting=tenting), project(0.15)):
                with self.subTest(mask=mask, tenting=tenting, path=name):
                    found = re.findall(line, dsn)
                    self.assertEqual(sorted(face for face, _ in found), faces)
                    self.assertEqual({float(c) for _, c in found}, {400.0} if faces else set())


@LIVE
class RoutesThatKiCadPermits(unittest.TestCase):
    def route(self, text, pro):
        """The open connections, and the types of the KiCad errors of the routed board."""
        with tempfile.TemporaryDirectory(prefix="hr-keepout-") as tmp:
            path = os.path.join(tmp, "b.kicad_pcb")
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            with open(path[:-4] + "_pro", "w", encoding="utf-8") as f:
                json.dump(pro, f)
            reader = kr.BoardReader(no_swig=True)
            stripped, dsn = kr.prepare(path, os.path.join(tmp, "out"), reader=reader)
            sessions = set()
            for threads in ("1", "4", "16"):
                done = subprocess.run([ROUTER, "--input", dsn, "--output", dsn + ".ses", "--threads", threads,
                                       *kr.project_rules(path)], capture_output=True, text=True, check=False)
                self.assertIn(done.returncode, (0, 2), done.stderr)
                with open(dsn + ".ses", encoding="utf-8") as f:
                    sessions.add(f.read())
            self.assertEqual(len(sessions), 1)
            routed = os.path.join(tmp, "out", "routed.kicad_pcb")
            kr.import_ses(stripped, dsn + ".ses", routed, reader=reader)
            drc = kr.drc(routed)
            return drc["unconnected"], collections.Counter(s.split("|")[0] for s in drc["signatures"])

    def errors_of_a_track(self, text, pro, copper):
        with tempfile.TemporaryDirectory(prefix="hr-keepout-") as tmp:
            path = os.path.join(tmp, "b.kicad_pcb")
            with open(path, "w", encoding="utf-8") as f:
                f.write(text.replace('(gr_rect (start 0 0)', copper + '(gr_rect (start 0 0)'))
            with open(path[:-4] + "_pro", "w", encoding="utf-8") as f:
                json.dump(pro, f)
            return {s.split("|")[0] for s in kr.drc(path)["signatures"]} & {
                "solder_mask_bridge", "hole_clearance", "clearance"}

    def test_a_track_between_two_holes(self):
        # The track is 0.2 mm wide and needs 0.25 mm to each hole, so a gap of 0.7 mm is sufficient.
        for clearance in (0.15, 0.2):
            with self.subTest(clearance=clearance):
                self.assertEqual(self.route(board_text(holes(0.8)), project(clearance)), (0, collections.Counter()))
        # The hole clearance still counts: KiCad reports an error in a gap of 0.6 mm, and the router stops.
        track = '(segment (start 2 2) (end 18 2) (width 0.2) (layer "F.Cu") (net "SIG"))\n'
        self.assertEqual(self.errors_of_a_track(board_text(holes(0.8)), project(0.15), track), set())
        self.assertEqual(self.errors_of_a_track(board_text(holes(0.6)), project(0.15), track), {"hole_clearance"})
        self.assertEqual(self.route(board_text(holes(0.6)), project(0.15))[0], 1)

    def test_a_track_between_two_mask_openings(self):
        # The class clearance permits a gap of 0.5 mm, and the two openings of 0.2 mm need 0.6 mm.
        text = board_text(lands(0.55), mask=0.2)
        track = '(segment (start 2 2) (end 18 2) (width 0.2) (layer "F.Cu") (net "SIG"))\n'
        self.assertEqual(self.errors_of_a_track(text, project(0.15, severity="error"), track), {"solder_mask_bridge"})
        self.assertEqual(self.route(text, project(0.15, severity="error"))[0], 1)
        self.assertEqual(self.errors_of_a_track(text, project(0.15, severity="ignore"), track), set())
        self.assertEqual(self.route(text, project(0.15, severity="ignore")), (0, collections.Counter()))

    def test_kicad_limit_of_an_open_via_at_a_hole(self):
        text = board_text(holes(0.8), mask=0.2, tenting="(tenting (front no) (back no))")
        # The edge of each hole is at y = 1.6 mm and y = 2.4 mm. The via is beside the upper hole.
        for gap, errors in ((0.35, {"solder_mask_bridge"}), (0.42, set())):
            via = '(via (at %g 0.95) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "SIG"))\n' % (10 - 0.65 - gap - 0.3)
            self.assertEqual(self.errors_of_a_track(text, project(0.15), via), errors)


if __name__ == "__main__":
    unittest.main()
