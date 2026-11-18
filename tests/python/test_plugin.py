# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for the KiCad action plugin's helpers and, when KiCad and a router binary are
available, its whole flow run headless on a demo board."""
import glob
import json
import os
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "kicad_plugin"))

import kicad_roundtrip as rt  # noqa: E402
from hyperroute import action  # noqa: E402

try:
    import pcbnew  # noqa: F401
    HAVE_KICAD = True
except ImportError:
    HAVE_KICAD = False


def executable(path):
    with open(path, "w") as f:
        f.write("#!/bin/sh\n")
    os.chmod(path, 0o755)
    return path


class FindRouter(unittest.TestCase):
    def test_order_env_then_bundled_then_path(self):
        with tempfile.TemporaryDirectory() as d:
            env_bin = executable(os.path.join(d, "mine"))
            os.makedirs(os.path.join(d, "plugin", "bin"))
            bundled = executable(os.path.join(d, "plugin", "bin", action.EXE))
            here = os.path.join(d, "plugin")
            self.assertEqual(action.find_router({"HYPERROUTE": env_bin}, here, lambda n: None), env_bin)
            self.assertEqual(action.find_router({}, here, lambda n: None), os.path.abspath(bundled))
            os.remove(bundled)
            self.assertEqual(action.find_router({}, here, lambda n: "/usr/bin/hyperroute"), "/usr/bin/hyperroute")
            self.assertIsNone(action.find_router({"HYPERROUTE": os.path.join(d, "nope")}, here, lambda n: None))


class Summary(unittest.TestCase):
    def test_complete(self):
        r = {"connections": 10, "connections_routed": 10, "nets_complete": 4, "nets_to_route": 4, "seconds": 1.25,
             "notes": ["pull-tight straightened 3 wires"]}
        self.assertEqual(action.summary(r), "Routed 10 of 10 connections (4 of 4 nets complete) in 1.2 s.")

    def test_reasons_and_notes(self):
        details = [{"net": "N%d" % i, "missing": 1, "reasons": ["boxed in: no path even ignoring other nets' routing: U1-%d" % i]}
                   for i in range(17)]
        details[0]["reasons"] = []
        r = {"connections": 30, "connections_routed": 13, "nets_complete": 1, "nets_to_route": 18, "seconds": 3,
             "unrouted_details": details, "notes": ["cancelled: routing stopped early", "pull-tight x"]}
        s = action.summary(r)
        self.assertIn("Not routed:", s)
        self.assertIn("N0 (1 missing): see the report", s)
        self.assertIn("N14 (1 missing): boxed in", s)
        self.assertNotIn("N15 (", s)
        self.assertIn("... and 2 more nets", s)
        self.assertIn("cancelled: routing stopped early", s)
        self.assertNotIn("pull-tight", s)
        self.assertNotIn("Custom rules", s)

    def test_rule_notes(self):
        r = {"connections": 1, "connections_routed": 1, "nets_complete": 1, "nets_to_route": 1, "seconds": 1,
             "rule_notes": ["rule 'r%d': x" % i for i in range(12)]}
        s = action.summary(r)
        self.assertIn("Custom rules the router could not apply (run DRC to check them):", s)
        self.assertIn("  rule 'r9': x", s)
        self.assertNotIn("rule 'r10'", s)
        self.assertIn("... and 2 more", s)


class Progress(unittest.TestCase):
    def test_parse(self):
        p = rt.parse_progress('{"progress": "negotiate", "pass": 3, "nets_in_conflict": 7, "seconds": 1.5}\n')
        self.assertEqual(p["pass"], 3)
        self.assertIsNone(rt.parse_progress("note: something"))
        self.assertIsNone(rt.parse_progress('{"progress": broken'))


ROUTER = os.environ.get("KR_ROUTER", "")
# Set in CI's KiCad job: there a live-flow case that can't run is a failure, not a skip, so the
# job can't pass on tests that never ran.
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"


def live_flow_missing(have_kicad, router, demos):
    """Why the live flow can't run here, or None."""
    if not have_kicad:
        return "KiCad's pcbnew module can't be imported"
    if not router or not os.path.exists(router):
        return "KR_ROUTER is not set to a router binary"
    if not demos:
        return "KiCad demos not installed"
    return None


class LiveFlowGuard(unittest.TestCase):
    def test_missing_reasons(self):
        self.assertEqual(live_flow_missing(False, "x", ["d"]), "KiCad's pcbnew module can't be imported")
        self.assertEqual(live_flow_missing(True, "", ["d"]), "KR_ROUTER is not set to a router binary")
        self.assertEqual(live_flow_missing(True, os.path.join(HERE, "nope"), ["d"]),
                         "KR_ROUTER is not set to a router binary")
        self.assertEqual(live_flow_missing(True, __file__, []), "KiCad demos not installed")
        self.assertIsNone(live_flow_missing(True, __file__, ["d"]))


class LiveFlow(unittest.TestCase):
    def setUp(self):
        self.demos = glob.glob("/usr/share/kicad/demos/**/pic_programmer.kicad_pcb", recursive=True)
        why = live_flow_missing(HAVE_KICAD, ROUTER, self.demos)
        if why:
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but the live flow can't run: " + why)
            self.skipTest(why)

    def test_routes_an_open_board_in_place(self):
        demos = self.demos
        with tempfile.TemporaryDirectory() as d:
            # A stripped copy stands in for the user's saved, unrouted board.
            stripped, _ = rt.prepare(demos[0], os.path.join(d, "in"))
            board = pcbnew.LoadBoard(stripped)
            seen = []
            code, report, _ = rt.route_live(board, stripped, ROUTER, os.path.join(d, "work"),
                                            on_progress=seen.append, keep_pours=True)
            self.assertIn(code, (0, 2))
            self.assertEqual(report["connections_routed"], report["connections"])
            self.assertTrue(any(p["progress"] == "done" for p in seen))
            self.assertTrue(any(p.get("pass") == 1 for p in seen))
            out = os.path.join(d, "routed.kicad_pcb")
            pcbnew.SaveBoard(out, board)
            rt.copy_project_rules(stripped, out)
            routed = rt.drc(out)
            base = rt.drc(stripped)
            self.assertEqual(routed["unconnected"], 0)
            self.assertEqual(rt.new_violations(routed, base), [])

    def test_cancel_keeps_a_partial_result(self):
        demos = self.demos
        with tempfile.TemporaryDirectory() as d:
            stripped, _ = rt.prepare(demos[0], os.path.join(d, "in"))
            board = pcbnew.LoadBoard(stripped)
            cancel = os.path.join(d, "cancel")
            open(cancel, "w").close()  # cancelled from the start
            code, report, _ = rt.route_live(board, stripped, ROUTER, os.path.join(d, "work"), cancel_file=cancel)
            self.assertEqual(code, 2)
            self.assertTrue(any(n.startswith("cancelled") for n in report["notes"]))


if __name__ == "__main__":
    unittest.main()
