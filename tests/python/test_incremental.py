# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for tools/incremental_check.py: the parsing and matching with no KiCad, the pipeline
with KiCad stubbed, and (where KiCad, a router and the demos exist) a live round trip."""
import contextlib
import glob
import io
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))

import incremental_check as ic  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

try:
    import pcbnew  # noqa: F401
    HAVE_KICAD = True
except ImportError:
    HAVE_KICAD = False

ROUTER = os.environ.get("KR_ROUTER", "")
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"

DSN = """(pcb x
  (resolution um 10)
  (unit um)
  (wiring
    (wire (path Top_layer 200  1000 -2000  3000.4 -2000)(net "Net-(A)")(type route))
    (wire (path B.Cu 250  1 2  3 4
            5 6)(net B)(type route))
    (via "Via[0-1]_600:400_um"  3000 -2000 (net "Net-(A)")(type route))
  )
)
"""

SES = """(session x.ses
  (base_design x.dsn)
  (routes
    (resolution um 10)
    (network_out
      (net "Net-(A)"
        (wire (path Top_layer 2000  10000 -20000  30004 -20000))
        (via Via[0-1]_600:400_um 30000 -20000)
      )
      (net B
        (wire (path B.Cu 2500  10 20  30 40  50 60))
      )
      (net C
        (wire (path B.Cu 2500  0 0  10 0))
      )
    )
  )
)
"""


def drc_json(path, *violations):
    with open(path, "w") as f:
        json.dump({"violations": list(violations)}, f)
    return path


def v(vtype, *items):
    return {"type": vtype, "items": [{"uuid": u, "description": d, "pos": {"x": x, "y": y}} for u, d, x, y in items]}


class Parsing(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.dsn = os.path.join(self.tmp.name, "x.dsn")
        self.ses = os.path.join(self.tmp.name, "x.ses")
        with open(self.dsn, "w") as f:
            f.write(DSN)
        with open(self.ses, "w") as f:
            f.write(SES)

    def tearDown(self):
        self.tmp.cleanup()

    def test_quoted_names_reversed_path_and_half_units(self):
        with open(self.dsn, "w") as f:
            f.write('(pcb "x (resolution um 1)" (resolution um 10) (wiring '
                    '(wire (polyline_path "Top layer" 2.05 3 -1 0.05 -0.05) (net "A B"))))')
        with open(self.ses, "w") as f:
            f.write('(session x (routes (network_out (net "A B" '
                    '(wire (path "Top layer" 21 1 -1 30 -10))))))')
        expected = {"A B": [("wire", "Top layer", 21, ((1, -1), (30, -10)))]}
        self.assertEqual(ic.dsn_copper(self.dsn), expected)
        self.assertEqual(ic.session_copper(self.ses), expected)

    def test_missing_resolution_is_an_error(self):
        with open(self.dsn, "w") as f:
            f.write('(pcb x (wiring))')
        with self.assertRaisesRegex(ValueError, "resolution"):
            ic.dsn_copper(self.dsn)

    def test_the_session_repeats_the_dsn_in_its_units(self):
        dsn, ses = ic.dsn_copper(self.dsn), ic.session_copper(self.ses)
        self.assertEqual(set(dsn), {"Net-(A)", "B"})
        self.assertEqual(dsn["Net-(A)"], ses["Net-(A)"])  # 3000.4 um is 30004 units; names unquoted
        self.assertEqual(dsn["B"], ses["B"])               # a three-point path
        self.assertEqual(ses["C"], [("wire", "B.Cu", 2500, ((0, 0), (10, 0)))])
        self.assertEqual(ses["Net-(A)"][0], ("via", "Via[0-1]_600:400_um", 30000, -20000))


class CopperShift(unittest.TestCase):
    T = ("track", "F.Cu", 0, 0, 1000, 0, 200)

    def test_equal_and_within_rounding(self):
        self.assertEqual(ic.copper_shift([self.T], [self.T]), 0)
        moved = ("track", "F.Cu", 300, 0, 1000, -400, 200)
        self.assertEqual(ic.copper_shift([self.T], [moved]), 400)
        self.assertEqual(ic.copper_shift([], []), 0)

    def test_differences_beyond_rounding(self):
        self.assertIsNone(ic.copper_shift([self.T], []))
        self.assertIsNone(ic.copper_shift([self.T], [("track", "F.Cu", 0, 0, 2001, 0, 200)]))
        self.assertIsNone(ic.copper_shift([self.T], [("track", "B.Cu", 0, 0, 1000, 0, 200)]))
        self.assertIsNone(ic.copper_shift([self.T], [("track", "F.Cu", 0, 0, 1000, 0, 250)]))
        self.assertIsNone(ic.copper_shift([self.T], [("via", "F.Cu", 0, 0, 1000, 0, 200)]))

    def test_each_item_pairs_once(self):
        a = ("track", "F.Cu", 0, 0, 1000, 0, 200)
        b = ("track", "F.Cu", 0, 0, 1000, 500, 200)
        self.assertEqual(ic.copper_shift([a, a], [a, b]), 500)  # b is 500 nm off a: within the rounding
        self.assertIsNone(ic.copper_shift([a, a], [a, b], tol=100))
        self.assertEqual(ic.copper_shift([a, b], [b, a]), 0)


class ViolationsByPlace(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()

    def tearDown(self):
        self.tmp.cleanup()

    def path(self, name, *violations):
        return drc_json(os.path.join(self.tmp.name, name), *violations)

    def test_new_uuids_and_a_rounded_track_still_match(self):
        before = self.path("a.json", v("shorting_items", ("p1", "Pad 1 [VCC] of C1", 10.0, 20.0),
                                       ("t1", "Track [X] on F.Cu, length 11.0158 mm", 14.2155, 9.4996)))
        after = self.path("b.json", v("shorting_items", ("t9", "Track [X] on F.Cu, length 11.0162 mm", 14.2155, 9.4995),
                                      ("p1", "Pad 1 [VCC] of C1", 10.0, 20.0)))
        self.assertEqual(ic.new_violations_by_place(after, before), [])

    def test_a_violation_elsewhere_or_of_another_type_is_new(self):
        before = self.path("a.json", v("clearance", ("p1", "Pad 1", 1.0, 1.0)))
        moved = self.path("b.json", v("clearance", ("p1", "Pad 1", 1.01, 1.0)))
        other = self.path("c.json", v("shorting_items", ("p1", "Pad 1", 1.0, 1.0)))
        more = self.path("d.json", v("clearance", ("p1", "Pad 1", 1.0, 1.0), ("p2", "Pad 2", 2.0, 2.0)))
        for after in (moved, other, more):
            new = ic.new_violations_by_place(after, before)
            self.assertEqual(len(new), 1)
            self.assertIn("Pad 1", new[0])

    def test_a_warning_cannot_cancel_an_error(self):
        issue = v("clearance", ("p", "Pad 1", 1.0, 1.0))
        before = self.path("before.json", dict(issue, severity="warning"))
        after = self.path("after.json", dict(issue, severity="error"))
        self.assertEqual(len(ic.new_violations_by_place(after, before)), 1)
        self.assertEqual(ic.new_violations_by_place(before, after), [])
        self.assertEqual(len(ic.new_violations_by_place(before, after, severity="warning")), 1)

    def test_each_old_violation_excuses_one(self):
        one = v("clearance", ("p1", "Pad 1", 1.0, 1.0))
        before = self.path("a.json", one)
        after = self.path("b.json", one, one)
        self.assertEqual(len(ic.new_violations_by_place(after, before)), 1)
        self.assertEqual(ic.new_violations_by_place(self.path("c.json"), before), [])


class Pipeline(unittest.TestCase):
    """run() with KiCad stubbed: each check fails on its own condition."""

    NAMES = ("move_part", "board_copper", "new_violations_by_place", "dsn_copper", "session_copper")
    KR = ("export_for_routing", "project_rules", "run_tree", "import_ses", "drc", "unconnected_count", "run")

    def reset(self):
        """The stubs' answers for a clean re-route."""
        self.report = {"seconds": 0.5, "expansions": 10, "connections": 2, "connections_routed": 2,
                       "connections_existing": 1, "removed_copper": [], "existing_violations": [], "stopped_early": False}
        self.code = 0
        self.new = []
        self.cmd = None
        self.unconnected = {"routed": 1, "moved": 3, "rerouted": 1}
        self.copper = {"routed": {"SIG": [("track", "F.Cu", 0, 0, 1, 1, 200)], "PART": []},
                       "rerouted": {"SIG": [("track", "F.Cu", 0, 0, 1, 1, 200)], "PART": [("via", "", 1, 1, 1, 1, 600)]}}
        self.wiring = {"SIG": [("wire", "F.Cu", 2000, ((0, 0), (10, 10)))]}
        self.session = {"SIG": [("wire", "F.Cu", 2000, ((0, 0), (10, 10)))], "PART": []}

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = self.tmp.name
        self.saved = {n: getattr(ic, n) for n in self.NAMES}
        self.saved_kr = {n: getattr(kr, n) for n in self.KR}
        self.reset()

        def kind(path):
            return "rerouted" if "rerouted" in path else "moved" if "moved" in path else "routed"

        def run_tree(cmd, timeout):
            out = cmd[cmd.index("--output") + 1]
            rep = cmd[cmd.index("--report") + 1]
            self.cmd = cmd
            if self.code in (0, 2):
                open(out, "w").close()
                with open(rep, "w") as f:
                    json.dump(self.report, f)
            return self.code, "", "router said no"

        ic.move_part = lambda src, dst, ref, dx, dy, reader=None: ["PART"]
        ic.board_copper = lambda p, reader=None: self.copper[kind(p)]
        self.complete = True
        ic.new_violations_by_place = lambda a, b, severity="error": self.new if severity == "error" else ["warning"]
        ic.dsn_copper = lambda p: self.wiring
        ic.session_copper = lambda p: self.session
        kr.export_for_routing = lambda b, dsn, keep_pours=True, reader=None: open(dsn, "w").close() or []
        kr.project_rules = lambda b: ["--edge-clearance-um", "300"]
        kr.run_tree = run_tree
        kr.import_ses = lambda b, s, o, reader=None: o
        self.refills = []
        self.drc_all_track_errors = []

        def drc(p, report=None, refill=False, all_track_errors=False):
            self.refills.append(("drc", kind(p), refill))
            self.drc_all_track_errors.append((kind(p), all_track_errors))
            return {"report": report or p + ".drc.json", "coordinate_units": "mm", "complete": self.complete,
                    "included_severities": ["error", "warning"], "violations": [], "unconnected_items": []}

        def unconnected_count(p, refill=False, reader=None):
            self.refills.append(("unconnected", kind(p), refill))
            return self.unconnected[kind(p)]

        kr.drc = drc
        kr.unconnected_count = unconnected_count

    def tearDown(self):
        for n, f in self.saved.items():
            setattr(ic, n, f)
        for n, f in self.saved_kr.items():
            setattr(kr, n, f)
        self.tmp.cleanup()

    def go(self, **kw):
        return ic.run("/b/board.kicad_pcb", "hyperroute", "Q1", 0, 3, self.d, routed="/b/routed.kicad_pcb", **kw)

    def test_a_clean_reroute_passes(self):
        r = self.go(max_seconds=10)
        self.assertEqual(r["failures"], [])
        self.assertEqual(r["part_nets"], ["PART"])
        self.assertEqual(r["unconnected_moved"], 3)
        self.assertEqual(r["untouched_max_shift_nm"], 0)
        self.assertIn("--only-parts", self.cmd)
        self.assertEqual(self.cmd[self.cmd.index("--only-parts") + 1], "Q1")
        self.assertIn("--drop-dangling", self.cmd)
        self.assertIn("--edge-clearance-um", self.cmd)

    def test_warnings_are_visible_and_incomplete_reports_fail(self):
        self.assertEqual(self.go()["new_warnings"], ["warning"])
        self.complete = False
        result = self.go()
        self.assertIsNone(result["new_violations"])
        self.assertIn("DRC unknown", result["failures"][0])

    def test_each_check(self):
        cases = [
            (lambda: setattr(self, "code", 1), "router exited with 1"),
            (lambda: self.report.update(stopped_early=True), "stopped early"),
            (lambda: self.report.update(seconds=12.5), "over 10"),
            (lambda: setattr(self, "new", ["clearance|x"]), "1 new DRC violations"),
            (lambda: self.unconnected.update(rerouted=2), "the full route had 1"),
            (lambda: self.report.update(connections_existing=0, connections_routed=4), "routed 4 connections again"),
            (lambda: self.copper["rerouted"].update(SIG=[]), "changed in KiCad: SIG"),
            (lambda: self.session.update(SIG=[]), "differ between the DSN and the session: SIG"),
        ]
        for make, text in cases:
            with self.subTest(text):
                self.reset()
                make()
                failures = self.go(max_seconds=10)["failures"]
                self.assertEqual(len(failures), 1, failures)
                self.assertIn(text, failures[0])

    def test_pours_are_refilled_before_every_check(self):
        # Review: retained zones keep their old fill unless refilled, so DRC and the ratsnest
        # would judge stale copper around the moved part.
        self.go()
        self.assertEqual(len(self.refills), 5, self.refills)
        self.assertTrue(all(refill for _, _, refill in self.refills), self.refills)
        self.assertEqual({(what, k) for what, k, _ in self.refills},
                         {("drc", "moved"), ("drc", "rerouted"), ("unconnected", "routed"),
                          ("unconnected", "moved"), ("unconnected", "rerouted")})

    def test_the_part_may_change_its_own_nets(self):
        self.copper["rerouted"]["PART"] = [("track", "B.Cu", 5, 5, 6, 6, 200)]
        self.session["PART"] = [("wire", "B.Cu", 2000, ((5, 5), (6, 6)))]
        self.assertEqual(self.go()["failures"], [])

    def test_full_route_first_unless_given(self):
        calls = []

        def full(board, outdir, router, args, reader=None):
            calls.append((board, outdir, args))
            return {"route_seconds": 4.0}
        kr.run = full
        r = ic.run("/b/board.kicad_pcb", "hyperroute", "Q1", 0, 3, self.d, router_args=["--threads", "1"])
        self.assertEqual(r["failures"], [])
        self.assertEqual(r["full_route_seconds"], 4.0)
        self.assertEqual(calls, [("/b/board.kicad_pcb", os.path.join(self.d, "full"), ["--threads", "1"])])
        kr.run = lambda *a, **kw: {"error": "timeout"}
        r = ic.run("/b/board.kicad_pcb", "hyperroute", "Q1", 0, 3, self.d)
        self.assertEqual(r["failures"], ["full route: timeout"])

    def test_main(self):
        out = os.path.join(self.d, "r.json")
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            code = ic.main(["--router", "hr", "--part", "Q1", "--dy", "3", "--routed", "/b/routed.kicad_pcb",
                            "--out", self.d, "--json", out, "board.kicad_pcb", "--", "--threads", "2"])
        self.assertEqual(code, 0)
        self.assertIn("moved Q1 by (0.0, 3.0) mm", buf.getvalue())
        self.assertEqual(self.cmd[-2:], ["--threads", "2"])
        with open(out) as f:
            self.assertEqual(json.load(f)["part"], "Q1")
        self.new = ["x"]
        with contextlib.redirect_stdout(io.StringIO()) as buf:
            code = ic.main(["--router", "hr", "--part", "Q1", "--routed", "r.kicad_pcb", "--out", self.d, "b.kicad_pcb"])
        self.assertEqual(code, 1)
        self.assertIn("FAIL: 1 new DRC violations", buf.getvalue())
        self.assertEqual(self.drc_all_track_errors[-2:], [("moved", True), ("rerouted", True)])


class DrcFlags(unittest.TestCase):
    def test_drc_passes_all_track_errors(self):
        from unittest import mock
        seen = []
        with tempfile.TemporaryDirectory() as d:
            rep = os.path.join(d, "b.drc.json")
            def fake_run(cmd, **kw):
                seen.append(list(cmd))
                drc_json(rep)
                return mock.Mock(returncode=0, stderr="")
            with mock.patch.object(kr, "run_hidden", side_effect=fake_run):
                kr.drc(os.path.join(d, "b.kicad_pcb"), rep, refill=True)
                kr.drc(os.path.join(d, "b.kicad_pcb"), rep, refill=True, all_track_errors=True)
        self.assertEqual(len(seen), 2)
        self.assertNotIn("--all-track-errors", seen[0])
        self.assertIn("--all-track-errors", seen[1])


def demo_board():
    root = kr.find_demo_root()
    if root:
        return next(glob.iglob(os.path.join(root, "**", "pic_programmer.kicad_pcb"), recursive=True), None)
    return None


def live_missing():
    if not HAVE_KICAD:
        return "KiCad's pcbnew module can't be imported"
    if not ROUTER or not os.path.exists(ROUTER):
        return "KR_ROUTER is not set to a router binary"
    if not demo_board():
        return "KiCad demos not installed"
    return None


class Live(unittest.TestCase):
    def setUp(self):
        why = live_missing()
        if why:
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but the live round trip can't run: " + why)
            self.skipTest(why)

    def test_move_a_part_and_reroute(self):
        board = demo_board()
        with tempfile.TemporaryDirectory() as d:
            r = ic.run(board, ROUTER, "Q1", 0, 3, d)
            self.assertEqual(r["failures"], [])
            self.assertGreater(r["unconnected_moved"], r["unconnected_rerouted"])
            self.assertGreater(r["connections_existing"], 0)
            self.assertTrue(any(c["why"] == "dangling" for c in r["removed_copper"]))
            nets = ic.board_copper(os.path.join(d, "pic_programmer.rerouted.kicad_pcb"))
            self.assertTrue(nets)

    def test_checkpoint_and_initial_session_resume(self):
        board = demo_board()
        routed_nets = sorted(n for n in ic.board_copper(board) if n)
        self.assertGreaterEqual(len(routed_nets), 4)
        subset = routed_nets[: len(routed_nets) // 2]
        with tempfile.TemporaryDirectory() as d:
            stripped, dsn = kr.prepare(board, d)
            rules = kr.project_rules(stripped)
            partial_ses = os.path.join(d, "partial.ses")
            partial_rep = os.path.join(d, "partial.route.json")
            resumed_ses = os.path.join(d, "resumed.ses")
            resumed_rep = os.path.join(d, "resumed.route.json")
            resumed_pcb = os.path.join(d, "resumed.kicad_pcb")

            code1, _, err1 = kr.run_tree(
                [ROUTER, "--input", dsn, "--output", partial_ses, "--report", partial_rep,
                 "--only-nets", ",".join(subset), "--checkpoint", "--watchdog-s", "0"] + rules, None)
            self.assertIn(code1, (0, 2), err1)
            self.assertTrue(os.path.exists(partial_ses))
            with open(partial_rep) as f:
                rep1 = json.load(f)
            self.assertGreater(rep1["connections_routed"], 0)

            code2, _, err2 = kr.run_tree(
                [ROUTER, "--input", dsn, "--output", resumed_ses, "--report", resumed_rep,
                 "--initial-session", partial_ses, "--checkpoint", "--watchdog-s", "0"] + rules, None)
            self.assertIn(code2, (0, 2), err2)
            self.assertTrue(os.path.exists(resumed_ses))
            with open(resumed_rep) as f:
                rep2 = json.load(f)
            self.assertGreater(rep2["connections_existing"], 0)
            self.assertGreater(rep2["connections_routed"], rep1["connections_routed"])

            kr.import_ses(stripped, resumed_ses, resumed_pcb)
            baseline = kr.drc(stripped, os.path.join(d, "stripped.drc.json"), refill=True)
            after = kr.drc(resumed_pcb, os.path.join(d, "resumed.drc.json"), refill=True)
            self.assertEqual(ic.new_violations_by_place(after["report"], baseline["report"]), [])
            self.assertLess(kr.unconnected_count(resumed_pcb, refill=True),
                            kr.unconnected_count(stripped, refill=True))
            self.assertTrue(ic.board_copper(resumed_pcb))


if __name__ == "__main__":
    unittest.main()
