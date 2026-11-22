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

    def test_pins_not_found(self):
        # Plan item 37: connections the router could not attempt are not in "Routed N of N".
        r = {"connections": 10, "connections_routed": 10, "nets_complete": 4, "nets_to_route": 4, "seconds": 1,
             "connections_not_attempted": 1, "pins_not_found": [{"net": "/RESET", "pin": "TA-101-1"}]}
        self.assertEqual(action.summary(r).splitlines(),
                         ["Routed 10 of 10 connections (4 of 4 nets complete) in 1.0 s.", "",
                          "Not attempted, 1 more connection: the board file names a pin no part has:",
                          "  /RESET: pin TA-101-1"])
        r["pins_not_found"] = [{"net": "N", "pin": "U9-%d" % i} for i in range(17)] + [{}]
        r["connections_not_attempted"] = 17
        s = action.summary(r)
        self.assertIn("Not attempted, 17 more connections: the board file names pins no part has:", s)
        self.assertIn("  N: pin U9-14", s)
        self.assertNotIn("U9-15", s)
        self.assertIn("... and 3 more pins", s)
        r["connections_not_attempted"] = 0  # a net whose only pin is missing loses no connection
        self.assertIn("Not attempted, 0 more connections:", action.summary(r))
        del r["connections_not_attempted"]  # a report without the count
        self.assertIn("Not attempted, 0 more connections:", action.summary(r))
        self.assertNotIn("Not attempted", action.summary(dict(r, pins_not_found=[])))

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


class FakeWxForAction:
    """Stands in for wx in the SWIG plugin's dialog: records the boxes, answers the question."""
    ICON_ERROR, ICON_INFORMATION, ICON_QUESTION, YES_NO, YES, NO = 1, 2, 4, 8, 16, 32
    PD_APP_MODAL, PD_CAN_ABORT, PD_ELAPSED_TIME = 1, 2, 4

    def __init__(self, answer=None, keep_going=True):
        self.boxes, self.pulses, self.destroyed = [], [], 0
        self.answer = self.YES if answer is None else answer
        wx = self

        class ProgressDialog:
            def __init__(self, *a, **kw):
                pass

            def Pulse(self, text):
                wx.pulses.append(text)
                return keep_going, False

            def Destroy(self):
                wx.destroyed += 1
        self.ProgressDialog = ProgressDialog

    def GetActiveWindow(self):
        return None

    def MessageBox(self, text, title, style, parent):
        self.boxes.append((text, style))
        return self.answer


class SwigAction(unittest.TestCase):
    """The SWIG plugin's Run, with stand-ins for pcbnew, wx and the round trip (synthetic):
    the part of the plugin no headless KiCad reaches, since it opens windows."""

    def load(self, wx, path="/p/b.kicad_pcb", saves=True):
        import importlib
        import types
        from unittest import mock
        calls = []
        pcbnew = types.ModuleType("pcbnew")
        pcbnew.ActionPlugin = type("ActionPlugin", (), {"register": lambda self: calls.append("register")})
        pcbnew.GetBoard = lambda: types.SimpleNamespace(GetFileName=lambda: path)
        pcbnew.SaveBoard = lambda p, b: calls.append(("save", p)) or saves
        pcbnew.Refresh = lambda: calls.append("refresh")
        patch = mock.patch.dict(sys.modules, {"pcbnew": pcbnew, "wx": wx})
        before = dict(vars(action))

        def restore():  # the module as it was loaded, without importing the real wx again
            vars(action).clear()
            vars(action).update(before)
        patch.start()
        self.addCleanup(restore)
        self.addCleanup(patch.stop)
        importlib.reload(action)
        return action.HyperRouteAction(), calls

    REPORT = {"connections": 2, "connections_routed": 2, "nets_complete": 1, "nets_to_route": 1, "seconds": 1}

    def test_defaults(self):
        plugin, _ = self.load(FakeWxForAction())
        plugin.defaults()
        self.assertEqual((plugin.name, plugin.category, plugin.show_toolbar_button), ("HyperRoute", "Routing", True))

    def test_routes_and_reports(self):
        from unittest import mock
        wx = FakeWxForAction(keep_going=False)
        plugin, calls = self.load(wx)
        seen = {}

        def route_live(board, path, router, workdir, router_args, on_progress, cancel_file):
            on_progress({"progress": "static"})
            self.assertTrue(os.path.exists(cancel_file))  # the dialog said stop
            on_progress({"progress": "negotiate", "pass": 2, "nets_in_conflict": 3})
            seen.update(path=path, router=router, args=router_args, workdir=workdir)
            return 0, dict(self.REPORT), ""
        with mock.patch.object(action, "find_router", return_value="/r/hyperroute"), \
                mock.patch.object(action.rt, "route_live", route_live):
            plugin.Run()
        self.assertEqual(calls, [("save", "/p/b.kicad_pcb"), "refresh"])
        self.assertEqual((seen["path"], seen["router"], seen["args"]), ("/p/b.kicad_pcb", "/r/hyperroute", ["--time-limit-s", "300"]))
        self.assertEqual(wx.pulses, ["static", "Negotiation pass 2: 3 nets in conflict"])
        self.assertIn("Route now?", wx.boxes[0][0])
        self.assertIn("Routed 2 of 2 connections", wx.boxes[-1][0])
        self.assertEqual(wx.destroyed, 1)
        self.assertFalse(os.path.exists(seen["workdir"]))

    def test_every_way_out(self):
        from unittest import mock

        def run(wx, router="/r/hyperroute", route=None, **kw):
            plugin, calls = self.load(wx, **kw)
            with mock.patch.object(action, "find_router", return_value=router), \
                    mock.patch.object(action.rt, "route_live", route or (lambda *a, **k: self.fail("not routed"))):
                plugin.Run()
            return calls

        wx = FakeWxForAction()
        self.assertEqual(run(wx, router=None), [])
        self.assertIn("hyperroute was not found", wx.boxes[0][0])
        wx = FakeWxForAction()
        self.assertEqual(run(wx, path=""), [])
        self.assertEqual(wx.boxes, [("Save the board first.", wx.ICON_INFORMATION)])
        wx = FakeWxForAction(answer=FakeWxForAction.NO)
        self.assertEqual(run(wx), [])  # the user said no: nothing is saved
        wx = FakeWxForAction()
        self.assertEqual(run(wx, saves=False), [("save", "/p/b.kicad_pcb")])
        self.assertEqual(wx.boxes[-1][0], "Saving the board failed.")

        def raises(*a, **k):
            raise RuntimeError("ImportSpecctraSES failed")
        wx = FakeWxForAction()
        run(wx, route=raises)
        self.assertEqual((wx.boxes[-1][0], wx.destroyed), ("Routing failed: ImportSpecctraSES failed", 1))
        wx = FakeWxForAction()
        calls = run(wx, route=lambda *a, **k: (1, None, "x" * 2000 + "the end"))
        self.assertIn("refresh", calls)
        self.assertTrue(wx.boxes[-1][0].startswith("hyperroute exited with code 1."))
        self.assertTrue(wx.boxes[-1][0].endswith("the end"))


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

    def test_parts_and_pins_kicad_writes_in_quotes_are_routed_and_imported(self):
        # Plan item 37. KiCad quotes a part reference or a pad number that holds a space or a
        # hyphen after its first character, and writes the rest of the pin reference outside
        # the quotes: "TA-101"-1, P1-"A-1", "R 7"-"A-1". The reader took each for two pins and
        # found neither, so the nets lost those pads and the router called the board complete
        # (14/14, exit 0) with 6 of KiCad's 20 connections open. The names below give every
        # form, with -X (a leading hyphen) and Q"1 (a quote, which KiCad writes bare).
        demos = glob.glob("/usr/share/kicad/demos/**/ecc83-pp.kicad_pcb", recursive=True)
        if not demos:
            self.fail("the ecc83 demo is not installed") if REQUIRE_LIVE else self.skipTest("no ecc83 demo")
        with tempfile.TemporaryDirectory() as d:
            board = pcbnew.LoadBoard(demos[0])
            parts = sorted(board.GetFootprints(), key=lambda f: f.GetReference())
            for part, name in zip(parts, ["TA-101", "R 7", 'Q"1', "-X", "P1"]):
                part.SetReference(name)
                pads = list(part.Pads())
                if name in ("R 7", "P1"):
                    pads[0].SetNumber("A-1")
                if name == "P1":
                    pads[1].SetNumber("B 2")
                if name == "-X":
                    pads[1].SetNumber("-2")
            renamed = os.path.join(d, "quoted.kicad_pcb")
            pcbnew.SaveBoard(renamed, board)
            r = rt.run(renamed, os.path.join(d, "out"), ROUTER, [])
            self.assertNotIn("error", r)
            with open(os.path.join(d, "out", "quoted.dsn")) as f:
                dsn = f.read()
            for written in ('"TA-101"-1', 'P1-"A-1"', 'P1-"B 2"', '"R 7"-"A-1"', "-X--2", 'Q"1-2'):
                self.assertIn(written, dsn)  # KiCad still writes them so: the test is of these forms
            self.assertEqual(r["router_exit"], 0)
            self.assertEqual(r["router"]["pins_not_found"], [])
            self.assertEqual(r["router"]["connections_not_attempted"], 0)
            self.assertEqual(r["router"]["connections_routed"], r["router"]["connections"])
            # KiCad took the session back: every connection it counts is made, with no new violation.
            self.assertEqual(r["score"]["connections"], 20)
            self.assertEqual(r["score"]["unconnected"], 0)
            self.assertEqual(r["open_not_reported"], [])
            self.assertEqual(r["new_violations"], [])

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
