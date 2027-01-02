# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for the KiCad action plugin's helpers and, when KiCad and a router binary are
available, its whole flow run headless on a demo board."""
import glob
import io
import json
import os
import sys
import tempfile
import unittest
from pathlib import Path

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


def _install_fake_kipy():
    """Return a sys.modules patch dict providing synthetic kipy classes for headless hr_kicad tests."""
    import types

    kipy_mod = types.ModuleType("kipy")
    bt_mod = types.ModuleType("kipy.board_types")
    geom_mod = types.ModuleType("kipy.geometry")
    util_mod = types.ModuleType("kipy.util")
    bl_mod = types.ModuleType("kipy.util.board_layer")
    proto_mod = types.ModuleType("kipy.proto")
    proto_common = types.ModuleType("kipy.proto.common")
    proto_cmd = types.ModuleType("kipy.proto.common.commands")
    ec_mod = types.ModuleType("kipy.proto.common.commands.editor_commands_pb2")
    proto_types = types.ModuleType("kipy.proto.common.types")

    class Vector2:
        def __init__(self, x=0, y=0):
            self.x, self.y = x, y

        @classmethod
        def from_xy(cls, x, y):
            return cls(x, y)

    class PolyLineNode:
        def __init__(self, x=0, y=0):
            self.point = Vector2(x, y)

        @classmethod
        def from_xy(cls, x, y):
            return cls(x, y)

    class PolyLine:
        def __init__(self):
            self.closed = False
            self.nodes = []

        def append(self, node):
            self.nodes.append(node)

    class PolygonWithHoles:
        def __init__(self):
            self.outline = None

    class KIID:
        def __init__(self, value=""):
            self.value = value

    class Header:
        class Doc:
            def CopyFrom(self, other):
                self.doc = other

        def __init__(self):
            self.document = self.Doc()

    class AddToSelection:
        def __init__(self):
            self.header = Header()
            self.items = []

    class SelectionResponse:
        def __init__(self):
            self.items = []

    class Net:
        def __init__(self, name=""):
            self.name = name

    class Track:
        def __init__(self):
            self.id = KIID()
            self.start = Vector2()
            self.end = Vector2()
            self.width = 0
            self.layer = None
            self.net = Net()

    class Via:
        def __init__(self):
            self.id = KIID()
            self.position = Vector2()
            self.diameter = 0
            self.drill_diameter = 0
            self.net = Net()

    class Zone:
        def __init__(self):
            self.id = KIID()
            self.net = Net()
            self.layers = []
            self.outline = None
            self.priority = 0
            self.min_thickness = 0
            self.clearance = 0
            self.pad_connection = "thermal"
            self.name = ""
            self.rule_area = False

        def is_rule_area(self):
            return self.rule_area

    geom_mod.Vector2 = Vector2
    geom_mod.PolyLine = PolyLine
    geom_mod.PolyLineNode = PolyLineNode
    geom_mod.PolygonWithHoles = PolygonWithHoles
    bt_mod.Net = Net
    bt_mod.Track = Track
    bt_mod.Via = Via
    bt_mod.Zone = Zone
    bl_mod.is_copper_layer = lambda lid: lid in (1, 2, 3)
    bl_mod.canonical_name = lambda lid: {1: "F.Cu", 2: "In1.Cu", 3: "B.Cu"}[lid]
    util_mod.board_layer = bl_mod
    ec_mod.AddToSelection = AddToSelection
    ec_mod.SelectionResponse = SelectionResponse
    proto_cmd.editor_commands_pb2 = ec_mod
    proto_types.KIID = KIID
    proto_common.commands = proto_cmd
    proto_common.types = proto_types
    proto_mod.common = proto_common
    kipy_mod.board_types = bt_mod
    kipy_mod.geometry = geom_mod
    kipy_mod.util = util_mod
    kipy_mod.proto = proto_mod

    return {
        "kipy": kipy_mod,
        "kipy.board_types": bt_mod,
        "kipy.geometry": geom_mod,
        "kipy.util": util_mod,
        "kipy.util.board_layer": bl_mod,
        "kipy.proto": proto_mod,
        "kipy.proto.common": proto_common,
        "kipy.proto.common.commands": proto_cmd,
        "kipy.proto.common.commands.editor_commands_pb2": ec_mod,
        "kipy.proto.common.types": proto_types,
    }


class Item92IpcOrchestrationTests(unittest.TestCase):
    """Headless tests for Plan Item 92: worker-thread DSN export & Cancel, LiveBoard native
    zone commit & single Undo, focus_finding / select_pad_by_uuid + camera RPC, --autoroute /
    --plan wiring, multi-candidate preview comparison, Item 58/60 pair inspector & skew tuner
    preview, and high-DPI / dense-board layout checks."""

    @classmethod
    def setUpClass(cls):
        plugin_ipc = os.path.join(ROOT, "kicad_plugin", "hyperroute_ipc")
        if plugin_ipc not in sys.path:
            sys.path.insert(0, plugin_ipc)
        import hr_core
        import hr_kicad
        import hr_ui
        import plugin_tabs
        import route_preview
        cls.hr_core = hr_core
        cls.hr_kicad = hr_kicad
        cls.hr_ui = hr_ui
        cls.pt = plugin_tabs
        cls.rp = route_preview

    def test_export_pumps_ui_even_if_worker_already_finished(self):
        import subprocess
        import threading
        from unittest import mock

        # Force the worker to finish before the UI thread enters its first poll.
        start = threading.Thread.start

        def start_and_finish(worker):
            start(worker)
            worker.join()

        progress = mock.Mock()
        runner = mock.Mock(return_value=subprocess.CompletedProcess([], 0, '{"pour_nets": []}', ""))
        with mock.patch.object(threading.Thread, "start", start_and_finish):
            result = self.hr_core.export_dsn_async("b.kicad_pcb", "b.dsn", ["py"], progress, runner=runner)
        self.assertEqual(result, ([], "py"))
        progress.pump.assert_called_once_with()

    def test_worker_thread_export_pumps_ui_and_cancels_immediately(self):
        import subprocess
        import threading
        from unittest import mock

        ui_thread = threading.current_thread()
        export_started = threading.Event()
        release_export = threading.Event()

        def runner(cmd, **kw):
            self.assertIsNot(threading.current_thread(), ui_thread)
            export_started.set()
            release_export.wait()
            return subprocess.CompletedProcess(cmd, 0, '{"pour_nets": ["GND"]}', "")

        def pump():
            self.assertIs(threading.current_thread(), ui_thread)
            if export_started.is_set():
                release_export.set()
            return True

        progress = mock.Mock()
        progress.pump.side_effect = pump
        result = self.hr_core.export_dsn_async("b.kicad_pcb", "b.dsn", ["py"], progress, runner=runner, poll_s=0)
        self.assertEqual(result, (["GND"], "py"))
        progress.pump.assert_called()

        # Count only pumps after the worker has published the subprocess.
        first_poll = threading.Event()
        active_pumps = 0
        proc = mock.Mock()
        def communicate(timeout=None):
            first_poll.set()
            if timeout is not None:
                raise subprocess.TimeoutExpired("bridge", timeout)
            return "", ""

        proc.returncode = None
        proc.communicate.side_effect = communicate

        def cancel_on_second_pump():
            nonlocal active_pumps
            self.assertIs(threading.current_thread(), ui_thread)
            if first_poll.is_set():
                active_pumps += 1
            return active_pumps < 2

        progress.pump.side_effect = cancel_on_second_pump
        with self.assertRaisesRegex(self.hr_core.Problem, "Cancelled while exporting"):
            self.hr_core.export_dsn_async(
                "b.kicad_pcb", "b.dsn", ["py"], progress, poll_s=0, popen=mock.Mock(return_value=proc)
            )
        self.assertEqual(active_pumps, 2)
        proc.kill.assert_called_once()
        self.assertEqual(proc.communicate.call_args.args, ())

    def test_native_zone_removal_checks_host_rule_areas_and_copper_rules(self):
        from unittest import mock

        modules = _install_fake_kipy()
        with mock.patch.dict(sys.modules, modules):
            bt = modules["kipy.board_types"]
            board = mock.Mock(supports_zone_commit=True)
            board.get_enabled_layers.return_value = [1]
            board.get_layer_name.return_value = "F.Cu"
            board.get_nets.return_value = [bt.Net("GND")]
            live = self.hr_kicad.LiveBoard(mock.Mock(get_board=lambda: board))
            item = {"kind": "zone", "net": "GND", "layer": "F.Cu",
                    "outline": [[0, 0], [5000000, 0], [0, 5000000]], "priority": 0,
                    "clearance": 200000, "min_thickness": 150000, "pad_connection": "solid"}
            copper, other = live.plan({"add": [item, item]})[0]
            copper.id.value, other.id.value = "copper", "other"
            board.get_zones.return_value = [other, copper]
            other.rule_area = True
            self.assertIs(live.plan({"remove": [item]})[1][0], copper)
            with self.assertRaisesRegex(ValueError, "no zone"):
                live.plan({"remove": [dict(item, id="other")]})

            other.rule_area = False
            for key, value in (("priority", 1), ("clearance", 200001),
                               ("min_thickness", 150001), ("pad_connection", "thermal")):
                with self.subTest(rule=key):
                    setattr(other, key, value)
                    self.assertIs(live.plan({"remove": [item]})[1][0], copper)
                    partial = dict(item)
                    del partial[key]
                    with self.assertRaisesRegex(ValueError, "2 different zones"):
                        live.plan({"remove": [partial]})
                    setattr(other, key, item[key])

            for invalid in ("unknown", None):
                with self.subTest(invalid_pad_connection=invalid):
                    with self.assertRaisesRegex(ValueError, "Invalid zone pad connection on GND"):
                        live.plan({"add": [dict(item, pad_connection=invalid)]})
                    with self.assertRaisesRegex(ValueError, "Invalid zone pad connection on GND"):
                        live.plan({"remove": [dict(item, pad_connection=invalid)]})

            board.supports_zone_commit = False
            with self.assertRaises(NotImplementedError):
                live.plan({"remove": [item]})
            board.begin_commit.assert_not_called()

    def test_zone_copy_and_adapter_decisions_match_across_rules(self):
        from unittest import mock

        ns = rt._noswig()
        modules = _install_fake_kipy()
        with mock.patch.dict(sys.modules, modules):
            bt = modules["kipy.board_types"]
            board = mock.Mock(supports_zone_commit=True)
            board.get_enabled_layers.return_value = [1]
            board.get_layer_name.return_value = "F.Cu"
            board.get_nets.return_value = [bt.Net("GND")]
            live = self.hr_kicad.LiveBoard(mock.Mock(get_board=lambda: board))

            base_pcb = (
                '(kicad_pcb (version 20240108)\n'
                '  (layers (0 "F.Cu" signal))\n'
                '  (net 1 "GND"))\n'
            )
            item = {
                "kind": "zone",
                "net": "GND",
                "layers": ["F.Cu"],
                "outline": [[1_000_000, 1_000_000], [5_000_000, 1_000_000], [5_000_000, 5_000_000]],
                "priority": 0,
                "clearance": 0,
                "min_thickness": 250_000,
                "pad_connection": "thru_hole_only",
                "name": "",
            }

            def decide_copy(existing_zones, remove_item, *, rule_area=False):
                pcb_text = base_pcb
                if existing_zones:
                    pcb_text = self.rp._native_changes(ns.parse_board(pcb_text), {"add": existing_zones})
                if rule_area:
                    ka = (
                        '  (zone (net 1) (net_name "GND") (layer "F.Cu") (priority 0)\n'
                        '    (connect_pads thru_hole_only (clearance 0)) (min_thickness 0.25)\n'
                        '    (keepout (tracks not_allowed) (vias not_allowed) (pads allowed)\n'
                        '      (copperpour not_allowed) (footprints allowed))\n'
                        '    (polygon (pts (xy 1 1) (xy 5 1) (xy 5 5))))\n'
                    )
                    pcb_text = pcb_text.rstrip()[:-1] + ka + ")"
                try:
                    out = self.rp._native_changes(ns.parse_board(pcb_text), {"remove": [remove_item]})
                    return True, len(self.hr_kicad.extract_native_zones(out))
                except ValueError:
                    return False, len(self.hr_kicad.extract_native_zones(pcb_text))

            def decide_adapter(existing_zones, remove_item, *, rule_area=False):
                created = live.plan({"add": existing_zones})[0] if existing_zones else []
                for idx, z in enumerate(created):
                    z.id.value = "z-%d" % idx
                if rule_area:
                    ra = live.plan({"add": [item]})[0][0]
                    ra.id.value = "ra-0"
                    ra.rule_area = True
                    created.append(ra)
                board.get_zones.return_value = created
                try:
                    _, rem, _ = live.plan({"remove": [remove_item]})
                    return True, len(existing_zones) - len(rem)
                except ValueError:
                    return False, len(existing_zones)

            # 1. Clean exact match (with zero clearance + thru_hole_only + coincident rule area excluded).
            self.assertEqual(decide_copy([item], item, rule_area=True), (True, 0))
            self.assertEqual(decide_adapter([item], item, rule_area=True), (True, 0))
            # 2. Rule area alone is refused on both copy and adapter.
            self.assertEqual(decide_copy([], item, rule_area=True), (False, 0))
            self.assertEqual(decide_adapter([], item, rule_area=True), (False, 0))
            # 3. Coincident identical copper zones are ambiguous on both copy and adapter.
            self.assertEqual(decide_copy([item, item], item), (False, 2))
            self.assertEqual(decide_adapter([item, item], item), (False, 2))
            # 4. Changing each rule separately refuses removal; pair with missing field is ambiguous;
            #    pair with full spec removes exactly the matching zone on both copy and adapter.
            for key, value in (("priority", 1), ("clearance", 1),
                               ("min_thickness", 250_001), ("pad_connection", "thermal")):
                with self.subTest(rule=key):
                    other = dict(item, **{key: value})
                    self.assertEqual(decide_copy([other], item), (False, 1))
                    self.assertEqual(decide_adapter([other], item), (False, 1))
                    partial = dict(item)
                    del partial[key]
                    self.assertEqual(decide_copy([other, item], partial), (False, 2))
                    self.assertEqual(decide_adapter([other, item], partial), (False, 2))
                    self.assertEqual(decide_copy([other, item], item), (True, 1))
                    self.assertEqual(decide_adapter([other, item], item), (True, 1))
            # 5. Unknown or null pad_connection refused cleanly on both copy and adapter.
            for invalid in ("unknown", None):
                with self.subTest(invalid=invalid):
                    bad = dict(item, pad_connection=invalid)
                    self.assertEqual(decide_copy([item], bad), (False, 1))
                    self.assertEqual(decide_adapter([item], bad), (False, 1))

    def test_live_board_native_zone_commit_single_undo_and_host_refusal(self):
        from unittest import mock

        pcb_before = (
            '(kicad_pcb (version 20240108)\n'
            '  (net 1 "GND") (net 2 "SIG")\n'
            '  (segment (start 0 0) (end 1 0) (width 0.2) (layer "F.Cu") (net 2))\n'
            ')\n'
        )
        pcb_after = (
            '(kicad_pcb (version 20240108)\n'
            '  (net 1 "GND") (net 2 "SIG")\n'
            '  (segment (start 0 0) (end 0.5 0) (width 0.2) (layer "F.Cu") (net 2))\n'
            '  (segment (start 0.5 0) (end 1 0) (width 0.2) (layer "F.Cu") (net 2))\n'
            '  (zone (net 1) (net_name "GND") (layer "In1.Cu") (name "GND_P") (priority 2)\n'
            '    (connect_pads yes (clearance 0.25)) (min_thickness 0.2)\n'
            '    (polygon (pts (xy 0 0) (xy 10 0) (xy 10 10) (xy 0 10))))\n'
            ')\n'
        )
        zdiff = self.hr_kicad.diff_native_zones(pcb_before, pcb_after)
        self.assertEqual(len(zdiff["add"]), 1)
        self.assertEqual(zdiff["remove"], [])
        self.assertEqual(zdiff["add"][0]["net"], "GND")
        self.assertEqual(zdiff["add"][0]["layers"], ["In1.Cu"])
        self.assertEqual(zdiff["add"][0]["pad_connection"], "solid")

        sdiff = self.hr_kicad.diff_native_segments(pcb_before, pcb_after)
        self.assertEqual((len(sdiff["add"]), len(sdiff["remove"])), (2, 1))

        fake_mods = _install_fake_kipy()
        with mock.patch.dict(sys.modules, fake_mods):
            bt = fake_mods["kipy.board_types"]
            log = []
            sent = []
            existing_zone = bt.Zone()
            existing_zone.id.value = "z-old"
            existing_zone.net = bt.Net("GND")
            existing_zone.layers = [2]
            existing_zone.outline = [(0, 0), (5_000_000, 0), (5_000_000, 5_000_000)]

            class Client:
                def send(self, cmd, resp_cls):
                    sent.append(cmd)
                    return resp_cls()

            class FakeBoard:
                supports_zone_commit = True
                client = Client()
                document = object()

                def get_enabled_layers(self):
                    return [1, 2, 3]

                def get_layer_name(self, lid):
                    return {1: "F.Cu", 2: "In1.Cu", 3: "B.Cu"}[lid]

                def get_nets(self):
                    return [bt.Net("GND"), bt.Net("SIG")]

                def get_zones(self):
                    return [existing_zone]

                def begin_commit(self):
                    log.append("begin")
                    return "c1"

                def remove_items(self, items):
                    log.append(("remove", len(items)))

                def create_items(self, items):
                    log.append(("create", [type(i).__name__ for i in items]))
                    items[0].id.value = "track-from-editor"
                    return items

                def push_commit(self, commit, message):
                    log.append(("push", commit, message))

                def drop_commit(self, commit):
                    log.append(("drop", commit))

                def clear_selection(self):
                    log.append("clear")

                def set_active_layer(self, lid):
                    log.append(("layer", lid))

                def zoom_to_box(self, x0, y0, x1, y1):
                    log.append(("zoom_to_box", x0, y0, x1, y1))

            board = FakeBoard()
            live = self.hr_kicad.LiveBoard(type("K", (), {"get_board": lambda self: board})())
            self.assertTrue(live.supports_native_zone_commit())

            changes = {
                "add": [
                    {"kind": "track", "net": "SIG", "layer": "F.Cu", "width": 200000, "start": [0, 0], "end": [100000, 0]},
                    zdiff["add"][0],
                ],
                "remove": [
                    {"kind": "zone", "net": "GND", "layers": ["In1.Cu"], "outline": [[0, 0], [5000000, 0], [5000000, 5000000]]},
                ],
                "skipped": [],
            }
            create, remove, notes = live.plan(changes)
            self.assertEqual([type(i).__name__ for i in create], ["Track", "Zone"])
            self.assertEqual([z.id.value for z in remove], ["z-old"])
            self.assertEqual(notes, [])
            self.assertEqual(live.apply(create, remove, "HyperRoute: Power planes"), (2, 1))
            self.assertEqual(
                log,
                ["begin", ("remove", 1), ("create", ["Track", "Zone"]), ("push", "c1", "HyperRoute: Power planes")],
            )

            records = live.last_created_records()
            self.assertTrue(records["ids_complete"])
            self.assertEqual([it["id"] for it in records["items"]], ["track-from-editor"])

            # Invalid zone outline and unknown layer raise ValueError before mutating board.
            with self.assertRaisesRegex(ValueError, "unknown layer"):
                live.plan({"add": [{"kind": "zone", "net": "GND", "layer": "In9.Cu", "outline": [[0, 0], [1, 0], [1, 1]]}], "remove": []})
            with self.assertRaisesRegex(ValueError, "fewer than 3"):
                live.plan({"add": [{"kind": "zone", "net": "GND", "layer": "In1.Cu", "outline": [[0, 0], [1, 0]]}], "remove": []})

            # Older IPC host advertising supports_zone_commit=False refuses native zone commit cleanly.
            board.supports_zone_commit = False
            self.assertFalse(live.supports_native_zone_commit())
            with self.assertRaises(NotImplementedError):
                live.plan({"add": [zdiff["add"][0]], "remove": []})

            # focus_finding + select_pad_by_uuid + viewport pan/zoom RPC + graceful fallback.
            log.clear()
            vp_target = {
                "layer": "F.Cu",
                "center_mm": {"x_mm": 10.0, "y_mm": 20.0},
                "zoom_bbox_mm": {"x_min_mm": 7.0, "y_min_mm": 17.0, "x_max_mm": 13.0, "y_max_mm": 23.0},
            }
            self.assertTrue(live.focus_finding({"pad_uuid": "pad-uuid-7"}, viewport_target=vp_target))
            self.assertEqual(live.last_viewport_result["supported"], True)
            self.assertEqual(live.last_viewport_result["method"], "zoom_to_box")
            self.assertTrue(live.last_viewport_result["layer_switched"])
            self.assertEqual([i.value for i in sent[-1].items], ["pad-uuid-7"])

            # Fallback when board has no camera RPCs (current kicad-python 0.8.x).
            class NoCameraBoard(FakeBoard):
                zoom_to_box = None
                set_active_layer = None

            live_nocam = self.hr_kicad.LiveBoard(type("K", (), {"get_board": lambda self: NoCameraBoard()})())
            self.assertTrue(live_nocam.focus_finding({"pad_uuid": "pad-uuid-9"}, viewport_target=vp_target))
            self.assertFalse(live_nocam.last_viewport_result["supported"])
            self.assertIn("does not expose", live_nocam.last_viewport_result["reason"])

            # set_viewport and pan_to RPC variants.
            vp_calls = []

            class SetViewportBoard(FakeBoard):
                zoom_to_box = None

                def set_viewport(self, payload):
                    vp_calls.append(("set_viewport", payload))

            live_sv = self.hr_kicad.LiveBoard(type("K", (), {"get_board": lambda self: SetViewportBoard()})())
            self.assertEqual(live_sv.pan_and_zoom(vp_target)["method"], "set_viewport")

            class PanToBoard(FakeBoard):
                zoom_to_box = None

                def pan_to(self, x_nm, y_nm):
                    vp_calls.append(("pan_to", x_nm, y_nm))

            live_pt = self.hr_kicad.LiveBoard(type("K", (), {"get_board": lambda self: PanToBoard()})())
            self.assertEqual(live_pt.pan_and_zoom(vp_target)["method"], "pan_to")
            self.assertFalse(live_pt.select_pad_by_uuid(""))

    def test_multi_candidate_preview_and_pair_inspector_tuner_apply_discard_undo(self):
        import subprocess
        from unittest import mock

        class UndoableLive:
            def __init__(self, board_path):
                self._path = board_path
                self.copper = [{"kind": "track", "net": "USB_DP", "layer": "F.Cu", "width": 200000, "start": [0, 0], "end": [10000000, 0]}]
                self.commits = []
                self.undo_stack = []
                self.focused = []
                self.panned = []

            def path(self):
                return self._path

            def selection(self):
                return ({"USB_DP", "USB_DM"}, {"U1"})

            def fingerprint(self):
                return json.dumps(self.copper, sort_keys=True)

            def save_copy(self, path):
                with open(path, "w", encoding="utf-8") as f:
                    f.write(
                        '(kicad_pcb (version 20240108)\n'
                        '  (net 1 "USB_DP") (net 2 "USB_DM")\n'
                        '  (segment (start 0 0) (end 10 0) (width 0.2) (layer "F.Cu") (net 1))\n'
                        ')\n'
                    )

            def kicad_binary(self, name):
                return None

            def has_pours(self):
                return False

            def plan(self, changes):
                return list(changes.get("add") or ()), list(changes.get("remove") or ()), []

            def apply(self, create, remove, message):
                self.undo_stack.append(json.loads(json.dumps(self.copper)))
                self.commits.append((message, len(create), len(remove)))
                for r in remove:
                    if r in self.copper:
                        self.copper.remove(r)
                self.copper.extend(create)
                return len(create), len(remove)

            def undo(self):
                self.copper = self.undo_stack.pop()

            def focus_finding(self, resolved_pad, viewport_target=None, finding=None):
                self.focused.append((resolved_pad, viewport_target))
                return True

            def pan_and_zoom(self, viewport_target):
                self.panned.append(viewport_target)
                return {"supported": True, "method": "zoom_to_box"}

        # 1. MultiCandidatePreviewController ranking, switching, Apply selected, Discard others, single Undo.
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "usb.kicad_pcb")
            live = UndoableLive(board)
            live.save_copy(board)
            init = self.rp.capture_board_state(live, original_path=board)

            def make_cand(label, via_count, open_count):
                before_snap = {"board": "usb", "pads": [], "copper_items": []}
                after_items = [
                    {"kind": "via", "net": "USB_DP", "pos": [i * 1000000, 0], "diameter": 600000, "drill": 300000}
                    for i in range(via_count)
                ]
                after_snap = {"board": "usb", "pads": [], "copper_items": after_items}
                changes = {
                    "add": [{"kind": "via", "net": "USB_DP", "pos": [100000, 0], "diameter": 600000, "drill": 300000}],
                    "remove": [],
                    "skipped": [],
                }
                clean_drc = {
                    "kicad_version": "10.0.9",
                    "coordinate_units": "mm",
                    "included_severities": ["error", "warning"],
                    "violations": [],
                    "unconnected_items": [],
                }
                prev = self.rp.build_route_preview(
                    "usb", "route_unrouted", before_snap, after_snap,
                    before_drc=clean_drc, after_drc=clean_drc,
                    reviewed_changes=changes, board_revision=init["board_revision"],
                    zones_refilled=True,
                )
                prev["connectivity"]["opens_after"] = open_count
                ctrl = self.rp.RoutePreviewController(
                    prev, live=live, action="route_unrouted", initial_state=init,
                    reviewed_changes=changes, original_path=board, workdir=d,
                )
                return {"label": label, "controller": ctrl}

            multi = self.rp.MultiCandidatePreviewController([
                make_cand("standard", via_count=4, open_count=1),
                make_cand("bus-corridors", via_count=1, open_count=0),
            ])
            ranked = multi.ranked_candidates()
            self.assertEqual(ranked[0]["label"], "bus-corridors")
            rows = multi.comparison_rows()
            self.assertEqual(len(rows), 2)
            sel = multi.select_candidate("bus-corridors")
            self.assertEqual(sel["delta_vs_first"]["vias_after"], -3)
            self.assertEqual(multi.set_viewport(zoom=2.0, pan_mm=[1.5, -0.5])["zoom"], 2.0)
            self.assertEqual(multi.reset_viewport()["zoom"], 1.0)
            self.assertIn("Candidate 2/2", multi.format_summary())

            res = multi.apply()
            self.assertTrue(res["applied"])
            self.assertEqual(res["candidate"], "bus-corridors")
            self.assertEqual(multi.candidates[0]["controller"].status, "discarded")
            self.assertEqual(len(live.commits), 1)
            live.undo()
            self.assertEqual(len(live.copper), 1)

            # 2. Item 58 pair inspector + Item 60 skew tuner preview -> Discard, Apply, single Undo.
            self.assertEqual(self.rp.infer_pair_name_from_nets({"USB_DP", "USB_DM"}), "USB")
            self.assertEqual(self.rp.infer_pair_name_from_nets({"CLK_P", "CLK_N"}), "CLK")
            self.assertEqual(self.rp.infer_pair_name_from_nets({"HDMI_D0+"}), "HDMI_D0")
            self.assertIsNone(self.rp.infer_pair_name_from_nets(set()))

            def fake_cli_runner(cmd, **kw):
                if "--inspect-diff-pair" in cmd:
                    rep = cmd[cmd.index("--report") + 1]
                    with open(rep, "w", encoding="utf-8") as f:
                        json.dump({
                            "pair": "USB",
                            "signed_mismatch_mm": -1.25,
                            "delay_skew_ps": -8.4,
                            "delay_calibration_status": "estimated",
                            "peak_mismatch": {"x_mm": 4.0, "y_mm": 0.0, "layer": "F.Cu", "mismatch_mm": -1.25, "mismatch_ps": -8.4},
                            "checks": {"skew": {"status": "fail", "summary": "exceeds 5 ps budget"}},
                        }, f)
                    return subprocess.CompletedProcess(cmd, 0, "", "")
                if "--tune-diff-pair" in cmd:
                    rep = cmd[cmd.index("--report") + 1]
                    out_pcb = cmd[cmd.index("--output") + 1]
                    with open(rep, "w", encoding="utf-8") as f:
                        json.dump({
                            "ok": True,
                            "selected_candidate": "LocalSparse",
                            "candidates": [
                                {"kind": "NoChange", "legal": False, "selected": False, "residual_skew_ps": -8.4, "excursion_area_mm2": 0.0},
                                {"kind": "LocalSparse", "legal": True, "selected": True, "residual_skew_ps": -0.3, "excursion_area_mm2": 1.12},
                            ],
                        }, f)
                    with open(out_pcb, "w", encoding="utf-8") as f:
                        f.write(
                            '(kicad_pcb (version 20240108)\n'
                            '  (net 1 "USB_DP") (net 2 "USB_DM")\n'
                            '  (segment (start 0 0) (end 4 0) (width 0.2) (layer "F.Cu") (net 1))\n'
                            '  (segment (start 4 0) (end 4 0.8) (width 0.2) (layer "F.Cu") (net 1))\n'
                            '  (segment (start 4 0.8) (end 6 0.8) (width 0.2) (layer "F.Cu") (net 1))\n'
                            '  (segment (start 6 0.8) (end 10 0) (width 0.2) (layer "F.Cu") (net 1))\n'
                            ')\n'
                        )
                    return subprocess.CompletedProcess(cmd, 0, "", "")
                if "preview" in cmd:
                    with open(cmd[cmd.index("--out-json") + 1], "w", encoding="utf-8") as f:
                        json.dump({"before_drc": {"violations": []}, "after_drc": {"violations": []},
                                   "verification_errors": []}, f)
                    return subprocess.CompletedProcess(cmd, 0, "", "")
                raise AssertionError("unexpected cmd %r" % (cmd,))

            # Discard path via LogUi leaves live board unchanged.
            log_ui = self.hr_ui.LogUi(os.path.join(d, "pair.log"), io.StringIO())
            with mock.patch.object(self.hr_core.rt, "find_router", return_value="/bin/hyperroute"):
                ctrl_disc = self.hr_core.inspect_and_tune_selected_pair(
                    live, log_ui, {}, os.path.join(d, "pair_disc"), runner=fake_cli_runner
                )
            self.assertEqual(ctrl_disc.status, "discarded")
            self.assertEqual(len(live.commits), 1)  # unchanged from multi-candidate test

            # Preview -> select finding (triggers pan_and_zoom) -> Apply -> single Undo.
            class ApplyPairUi:
                def pair_tuner_preview(self, ctrl):
                    self.rows = ctrl.finding_rows()
                    self.cands = ctrl.candidate_rows()
                    ctrl.select_finding(1)  # peak_local_mismatch with coordinates
                    ctrl.apply()
                    return ctrl.status

            pair_ui = ApplyPairUi()
            before_copper = json.loads(json.dumps(live.copper))
            with mock.patch.object(self.hr_core.rt, "find_router", return_value="/bin/hyperroute"):
                ctrl_app = self.hr_core.inspect_and_tune_selected_pair(
                    live, pair_ui, {}, os.path.join(d, "pair_app"), runner=fake_cli_runner
                )
            self.assertEqual(ctrl_app.status, "applied")
            self.assertEqual(len(pair_ui.cands), 2)
            self.assertEqual(len(live.panned), 1)
            self.assertEqual(len(live.commits), 2)
            self.assertEqual(live.commits[-1][1:], (4, 1))
            live.undo()
            self.assertEqual(live.copper, before_copper)

    def test_high_dpi_and_dense_board_pane_sizing_layout(self):
        lo_100 = self.hr_ui.compute_dialog_layout((1920, 1080), 1.0, dense_board=False, kind="preview")
        self.assertTrue(lo_100["layout_ok"])
        self.assertGreaterEqual(lo_100["canvas_min_size"][1], 220)
        self.assertGreaterEqual(lo_100["notebook_min_size"][1], 180)

        lo_dense_200 = self.hr_ui.compute_dialog_layout((3840, 2160), 2.0, dense_board=True, kind="preview")
        self.assertTrue(lo_dense_200["layout_ok"])
        self.assertGreater(lo_dense_200["dialog_size"][0], lo_100["dialog_size"][0])
        self.assertLessEqual(lo_dense_200["dialog_size"][0], int(round(3840 * 0.92)))

        lo_small = self.hr_ui.compute_dialog_layout((800, 600), 2.0, dense_board=True, kind="preview")
        self.assertFalse(lo_small["layout_ok"])
        self.assertTrue(lo_small["warnings"])
        self.assertLessEqual(lo_small["dialog_size"][0], 736)

        lo_pair = self.hr_ui.compute_dialog_layout((1920, 1080), 1.5, kind="pair_tuner")
        self.assertTrue(lo_pair["layout_ok"])
        lo_set = self.hr_ui.compute_dialog_layout((1920, 1080), 1.25, kind="settings")
        self.assertTrue(lo_set["layout_ok"])

    def test_plan_replay_refuses_unsupported_options_at_the_saved_index(self):
        pt = self.pt
        with tempfile.TemporaryDirectory() as root:
            path = os.path.join(root, "plan.json")
            settings = pt.PluginTabSettings()
            settings.log_plan.plan_path = path
            for name, key, value in (
                ("rules", "clearance_margin_um", 100), ("planes", "net_currents", ["GND=2"]),
                ("fanout", "via_span", "blind"), ("differential", "return_via_check", True),
                ("route", "only_parts", ["U1"]), ("matching_audit", "si_audit", True),
            ):
                with self.subTest(key=key):
                    plan = pt.settings_to_routing_plan(pt.PluginTabSettings())
                    plan["stages"].reverse()
                    index = next(i for i, stage in enumerate(plan["stages"]) if stage["id"] == name)
                    stage = plan["stages"][index]
                    stage["enabled"] = True
                    if name == "differential":
                        del stage["options"]["target_impedance_ohm"], stage["options"]["impedance_tolerance_pct"]
                    stage["options"][key] = value
                    pt.save_routing_plan(plan, path)
                    with self.assertRaises(pt.ValidationError) as error:
                        pt.build_cli_args(settings, "in.dsn", "out.ses", selector_dir=root)
                    self.assertEqual(error.exception.field, "stages[%d].options.%s" % (index, key))
                    stage["enabled"] = False
                    pt.save_routing_plan(plan, path)
                    self.assertIn("--plan", pt.build_cli_args(settings, "in.dsn", "out.ses", selector_dir=root))

    def test_selected_plane_plan_requests_a_native_board_for_refill(self):
        pt = self.pt
        with tempfile.TemporaryDirectory() as root:
            settings = pt.PluginTabSettings()
            settings.planes.auto_planes = True
            path = pt.save_routing_plan(pt.settings_to_routing_plan(settings), os.path.join(root, "plan.json"))
            replay = pt.PluginTabSettings()
            replay.log_plan.plan_path = path
            req = pt.build_preview_request(replay, os.path.join(root, "board.kicad_pcb"),
                                           workdir=os.path.join(root, "work"))
            self.assertIn("--pcb-in", req["cli_args"])
            self.assertIn("--pcb-out", req["cli_args"])

    def test_hr_core_autoroute_plan_and_settings_tabs_flow(self):
        import subprocess
        from unittest import mock

        args_auto = self.hr_core.router_args(
            "route_unrouted", set(), set(), "/tmp", [], autoroute=True, plan_report="/tmp/pr.json"
        )
        self.assertIn("--autoroute", args_auto)
        self.assertIn("--plan-report", args_auto)

        args_plan = self.hr_core.router_args(
            "route_unrouted", set(), set(), "/tmp", [], plan_path="/tmp/p.json", plan_report="/tmp/pr.json"
        )
        self.assertIn("--plan", args_plan)
        self.assertNotIn("--autoroute", args_plan)

        # run_with_settings_tabs cancelled path returns 2 without calling run().
        class CancelUi:
            def settings_tabs(self, ctrl):
                return "cancelled"

        live = type("L", (), {"path": lambda self: None})()
        self.assertEqual(self.hr_core.run_with_settings_tabs(live, CancelUi(), {}, "/tmp"), 2)

        # run_with_settings_tabs driving --plan saves active.plan.json and forwards plan_path to hr_core.run().
        with tempfile.TemporaryDirectory() as d:
            seen = {}

            class PlanUi:
                def settings_tabs(self, ctrl):
                    ctrl.update_field("route", "bus_corridors", True)
                    return "plan"

            def fake_run(action, live_arg, ui_arg, env_arg, workdir_arg, **kw):
                seen["action"] = action
                seen["plan_path"] = kw.get("plan_path")
                seen["bus_corridors"] = kw["settings"].route.bus_corridors
                return 0

            with mock.patch.object(self.hr_core, "run", side_effect=fake_run):
                rc = self.hr_core.run_with_settings_tabs(live, PlanUi(), {}, d)
            self.assertEqual(rc, 0)
            self.assertEqual(seen["action"], "route_unrouted")
            self.assertTrue(seen["bus_corridors"])
            self.assertTrue(os.path.isfile(seen["plan_path"]))

            # Also verify autoroute choice forwards autoroute=True.
            class AutoUi:
                def settings_tabs(self, ctrl):
                    return "autoroute"

            with mock.patch.object(self.hr_core, "run", side_effect=lambda *a, **kw: seen.update(auto=kw.get("autoroute")) or 0):
                self.assertEqual(self.hr_core.run_with_settings_tabs(live, AutoUi(), {}, d), 0)
            self.assertTrue(seen["auto"])

            ui = mock.Mock()
            ui.settings_tabs.return_value = "compare"
            with mock.patch.object(self.hr_core, "run_multi_candidate_preview", return_value=2) as compare:
                self.assertEqual(self.hr_core.run_with_settings_tabs(live, ui, {}, d), 2)
                self.assertEqual([spec["label"] for spec in compare.call_args.args[5]], ["Default", "Autoroute"])
            ui.settings_tabs.return_value = "pair"
            with mock.patch.object(self.hr_core, "inspect_and_tune_selected_pair") as pair:
                pair.return_value.status = "applied"
                self.assertEqual(self.hr_core.run_with_settings_tabs(live, ui, {}, d), 0)
                pair.assert_called_once()

    def test_preview_releases_inputs_if_setup_or_export_fails(self):
        from unittest import mock

        live = mock.Mock(edit_generation=0, _preview_owner=None, _preview_generation=0)
        live.path.return_value = None
        live.kicad_binary.return_value = None
        live.fingerprint.return_value = "fp-0"
        live.rules_fingerprint.return_value = "rules-0"
        ui = mock.Mock(supports_preview=True)
        with tempfile.TemporaryDirectory() as work, \
                mock.patch.object(rt, "find_router", return_value="hyperroute"), \
                mock.patch.object(self.hr_core, "export_dsn_async", side_effect=self.hr_core.Problem("Cancelled")):
            with self.assertRaises(FileNotFoundError):
                self.hr_core.run("route_unrouted", live, ui, {}, work, plan_path=os.path.join(work, "missing"))
            self.assertIsNone(live._preview_inputs)
            with self.assertRaisesRegex(self.hr_core.Problem, "Cancelled"):
                self.hr_core.run("route_unrouted", live, ui, {}, work)
            self.assertIsNone(live._preview_inputs)
            with self.assertRaises(FileNotFoundError):
                self.hr_core.run_multi_candidate_preview(
                    "route_unrouted", live, ui, {}, work,
                    [{"plan_path": os.path.join(work, "missing")}],
                )
            self.assertIsNone(live._preview_inputs)
            with self.assertRaisesRegex(self.hr_core.Problem, "Cancelled"):
                self.hr_core.run_multi_candidate_preview(
                    "route_unrouted", live, ui, {}, work, [{}],
                )
            self.assertIsNone(live._preview_inputs)
        ui.preview.assert_not_called()
        live.apply.assert_not_called()

    def test_candidate_cancel_and_selection(self):
        from unittest import mock

        core = self.hr_core
        live = mock.Mock(edit_generation=3, _preview_owner=None, _preview_generation=0)
        live.path.return_value = None
        live.kicad_binary.return_value = None
        live.fingerprint.return_value = "initial"
        live.rules_fingerprint.return_value = "rules"
        live.selection.return_value = ({"B", "A,1"}, {"R2", "R1"})

        def export(copy, dsn, *args, **kwargs):
            Path(dsn).write_text("(pcb demo)", encoding="utf-8")
            return [], sys.executable

        with tempfile.TemporaryDirectory() as work, \
                mock.patch.object(rt, "find_router", return_value="hyperroute"), \
                mock.patch.object(core, "export_dsn_async", side_effect=export):
            requests = []
            for action, option, names, cancel in (
                ("route_selected_nets", "--only-nets", ["A,1", "B"], "update"),
                ("reroute_selected_parts", "--only-parts", ["R1", "R2"], "pump"),
            ):
                with self.subTest(action=action):
                    ui = mock.Mock()
                    progress = ui.progress.return_value

                    def route(cmd, on_progress, tick, poll_s):
                        selector = cmd[cmd.index(option) + 1]
                        self.assertTrue(selector.startswith("@"))
                        self.assertEqual(Path(selector[1:]).read_text(encoding="utf-8").splitlines(), names)
                        marker = Path(cmd[cmd.index("--cancel-file") + 1])
                        self.assertFalse(marker.exists())
                        self.assertNotEqual(marker.parents[1], Path(work))
                        self.assertNotIn(marker.parents[1], requests)
                        requests.append(marker.parents[1])
                        self.assertIsNotNone(live._preview_owner)
                        self.assertTrue(callable(live._preview_inputs))
                        progress.update.return_value = cancel != "update"
                        progress.pump.return_value = cancel != "pump"
                        on_progress({"progress": "search"})
                        tick()
                        self.assertTrue(marker.is_file())
                        return 2, ""

                    with mock.patch.object(rt, "run_router", side_effect=route) as run:
                        with self.assertRaisesRegex(core.Problem, "Cancelled"):
                            core.run_multi_candidate_preview(action, live, ui, {}, work, [{}, {}])
                        run.assert_called_once()
                    self.assertIsNone(live._preview_inputs)
                    progress.close.assert_called_once()
                    ui.preview.assert_not_called()
            live.selection.return_value = (set(), set())
            with mock.patch.object(rt, "run_router") as run:
                for action in ("route_selected_nets", "reroute_selected_parts"):
                    with self.assertRaisesRegex(core.Problem, "Select"):
                        core.run_multi_candidate_preview(action, live, ui, {}, work, [{}])
                run.assert_not_called()
            live.plan.assert_not_called()
            live.apply.assert_not_called()

    def test_hr_core_settings_native_zone_merge_and_multi_candidate_flow(self):
        import subprocess
        from unittest import mock

        simple_dsn = (
            '(pcb demo.dsn (resolution um 10) (structure (layer F.Cu (type signal)))'
            ' (network (net B (pins U1-1 U1-2))) (wiring))\n'
        )
        simple_ses = (
            '(session demo.ses (routes (resolution um 10) (network_out (net B'
            ' (wire (path F.Cu 2000 0 0 1000000 0))))))\n'
        )
        zone_pcb = (
            '(kicad_pcb (version 20240108)\n'
            '  (net 1 "GND") (net 2 "B")\n'
            '  (zone (net 1) (net_name "GND") (layer "In1.Cu") (priority 1)\n'
            '    (connect_pads yes (clearance 0.2)) (min_thickness 0.2)\n'
            '    (polygon (pts (xy 0 0) (xy 10 0) (xy 10 10) (xy 0 10))))\n'
            ')\n'
        )

        with tempfile.TemporaryDirectory() as d:
            router_py = os.path.join(d, "fake_router.py")
            with open(router_py, "w", encoding="utf-8") as f:
                f.write(
                    "import json, sys\n"
                    "argv = sys.argv[1:]\n"
                    "out = argv[argv.index('--output') + 1]\n"
                    "rep = argv[argv.index('--report') + 1]\n"
                    "with open(out, 'w', encoding='utf-8') as fh: fh.write(%r)\n"
                    "with open(rep, 'w', encoding='utf-8') as fh:\n"
                    "    json.dump({'connections': 1, 'connections_routed': 1, 'nets_complete': 1, 'nets_to_route': 1, 'seconds': 0.1, 'argv': argv}, fh)\n"
                    "if '--pcb-out' in argv:\n"
                    "    po = argv[argv.index('--pcb-out') + 1]\n"
                    "    with open(po, 'w', encoding='utf-8') as fh: fh.write(%r)\n"
                    "print(json.dumps({'progress': 'done'}))\n"
                    % (simple_ses, zone_pcb)
                )

            class LiveRec:
                def __init__(self, board_path):
                    self._path = board_path
                    self.planned = []
                    self.applied = []

                def path(self):
                    return self._path

                def fingerprint(self):
                    return "fp-1"

                def save_copy(self, p):
                    with open(p, "w", encoding="utf-8") as fh:
                        fh.write('(kicad_pcb (version 20240108) (net 1 "GND") (net 2 "B"))\n')

                def kicad_binary(self, name):
                    return None

                def has_pours(self):
                    return True

                def plan(self, changes):
                    self.planned.append(changes)
                    return list(changes["add"]), list(changes["remove"]), []

                def apply(self, create, remove, msg):
                    self.applied.append((len(create), len(remove), msg))
                    return len(create), len(remove)

            def fake_export(cmd, **kw):
                with open(cmd[4], "w", encoding="utf-8") as fh:
                    fh.write(simple_dsn)
                return subprocess.CompletedProcess(cmd, 0, '{"pour_nets": []}\n', "")

            real_rc = self.hr_core.rt.router_command

            def patched_rc(router, *a, **kw):
                kind, argv = real_rc(router, *a, **kw)
                return kind, [sys.executable, router_py] + argv[1:]

            board = os.path.join(d, "proj", "demo.kicad_pcb")
            os.makedirs(os.path.dirname(board))
            open(board, "w", encoding="utf-8").close()

            s = self.pt.apply_preset(self.pt.PluginTabSettings(), "power_plane")
            s.route.bus_corridors = True
            live = LiveRec(board)
            ui = self.hr_ui.LogUi(os.path.join(d, "run.log"), io.StringIO())
            work = os.path.join(d, "work")
            os.makedirs(work)
            with mock.patch.object(self.hr_core.rt, "find_router", return_value="/bin/hyperroute"), \
                    mock.patch.object(self.hr_core.rt, "router_command", side_effect=patched_rc):
                rc = self.hr_core.run(
                    "route_unrouted", live, ui, {}, work, runner=fake_export, poll_s=0,
                    settings=s, autoroute=True,
                )
            self.assertEqual(rc, 0)
            self.assertEqual(len(live.planned), 1)
            kinds = [it["kind"] for it in live.planned[0]["add"]]
            self.assertIn("track", kinds)
            self.assertIn("zone", kinds)
            with open(os.path.join(work, "demo.route.json"), encoding="utf-8") as fh:
                rep_data = json.load(fh)
            self.assertIn("--autoroute", rep_data["argv"])
            self.assertIn("--bus-corridors", rep_data["argv"])
            self.assertIn("--plan-report", rep_data["argv"])

            # Repeat the run with the previous output and a router that writes only a session.
            pcb_out = Path(work, "demo.routed.kicad_pcb")
            self.assertTrue(pcb_out.is_file())

            def partial_route(cmd, *args, **kwargs):
                self.assertEqual(cmd[cmd.index("--pcb-out") + 1], str(pcb_out))
                self.assertFalse(pcb_out.exists())
                Path(cmd[cmd.index("--output") + 1]).write_text(simple_ses, encoding="utf-8")
                Path(cmd[cmd.index("--report") + 1]).write_text("{}", encoding="utf-8")
                return 2, ""

            with mock.patch.object(rt, "find_router", return_value="hyperroute"), \
                    mock.patch.object(rt, "run_router", side_effect=partial_route):
                with self.assertRaisesRegex(self.hr_core.Problem, "demo.routed.kicad_pcb"):
                    self.hr_core.run("route_unrouted", live, ui, {}, work, runner=fake_export,
                                     settings=s, autoroute=True)
            self.assertEqual((len(live.planned), len(live.applied)), (1, 1))

            # Multi-candidate preview orchestration (Apply selected candidate + Discard path).
            def preview_builder(copy_p, chg, pdir, kpy, kcli):
                clean_drc = {
                    "kicad_version": "10.0.9",
                    "coordinate_units": "mm",
                    "included_severities": ["error", "warning"],
                    "violations": [],
                    "unconnected_items": [],
                }
                return {
                    "before_snapshot": {"board": "demo", "pads": [], "copper_items": []},
                    "after_snapshot": {"board": "demo", "pads": [], "copper_items": []},
                    "before_drc": clean_drc,
                    "after_drc": clean_drc,
                    "zones_refilled": True,
                }

            class SelectSecondApplyUi(self.hr_ui.LogUi):
                supports_preview = True

                def preview(self, ctrl):
                    ctrl.select_candidate(1)
                    ctrl.apply()
                    return ctrl.status

            mc_live = LiveRec(board)
            mc_ui = SelectSecondApplyUi(os.path.join(d, "mc.log"), io.StringIO())
            plan_file = os.path.join(d, "cand.plan.json")
            Path(plan_file).write_text('{"schema_version": 1}', encoding="utf-8")

            # Clean unchanged control permits exactly one write and closes the unselected candidate.
            seen_clean = []

            def select_second_and_record(ctrl):
                seen_clean.append(ctrl)
                ctrl.select_candidate(1)
                res = ctrl.apply()
                self.assertTrue(res["applied"], res)
                return ctrl.status

            with mock.patch.object(self.hr_core.rt, "find_router", return_value="/bin/hyperroute"), \
                    mock.patch.object(self.hr_core.rt, "router_command", side_effect=patched_rc), \
                    mock.patch.object(mc_ui, "preview", side_effect=select_second_and_record):
                rc_mc = self.hr_core.run_multi_candidate_preview(
                    "route_unrouted",
                    mc_live,
                    mc_ui,
                    {},
                    os.path.join(d, "mc_work"),
                    [
                        {"label": "default", "plan_path": plan_file, "extra_args": []},
                        {"label": "autoroute", "autoroute": True},
                    ],
                    runner=fake_export,
                    poll_s=0,
                    preview_builder=preview_builder,
                )
            self.assertEqual(rc_mc, 0)
            self.assertEqual(len(mc_live.applied), 1)
            self.assertEqual(seen_clean[0].status, "applied")
            self.assertEqual([c["controller"].status for c in seen_clean[0].candidates], ["discarded", "applied"])
            self.assertIsNone(mc_live._preview_inputs)

            # Single-route dialog exception closes controller, releases inputs, and blocks late Apply.
            live.supports_native_zone_commit = lambda: True
            single_ui = self.hr_ui.LogUi(os.path.join(d, "single_fail.log"), io.StringIO())
            single_ui.supports_preview = True
            with mock.patch.object(rt, "find_router", return_value="hyperroute"), \
                    mock.patch.object(rt, "router_command", side_effect=patched_rc), \
                    mock.patch.object(single_ui, "preview", side_effect=RuntimeError("dialog failed")) as show_single:
                with self.assertRaisesRegex(RuntimeError, "dialog failed"):
                    self.hr_core.run(
                        "route_unrouted", live, single_ui, {"HYPERROUTE_PREVIEW": "1"}, work,
                        runner=fake_export, poll_s=0, settings=s, preview_builder=preview_builder,
                    )
            abandoned_single = show_single.call_args.args[0]
            self.assertEqual(abandoned_single.status, "discarded")
            self.assertIsNone(live._preview_inputs)
            self.assertFalse(abandoned_single.apply()["applied"])
            self.assertEqual(len(live.applied), 1)

            # Multi-candidate dialog exception closes ALL candidates, releases inputs, and blocks late Apply.
            with mock.patch.object(rt, "find_router", return_value="hyperroute"), \
                    mock.patch.object(rt, "router_command", side_effect=patched_rc), \
                    mock.patch.object(mc_ui, "preview", side_effect=RuntimeError("dialog failed")) as show:
                with self.assertRaisesRegex(RuntimeError, "dialog failed"):
                    self.hr_core.run_multi_candidate_preview(
                        "route_unrouted", mc_live, mc_ui, {}, os.path.join(d, "mc_work"),
                        [{"plan_path": plan_file}, {}], runner=fake_export, poll_s=0,
                        preview_builder=preview_builder,
                    )
            abandoned = show.call_args.args[0]
            self.assertEqual(abandoned.status, "discarded")
            self.assertEqual([c["controller"].status for c in abandoned.candidates], ["discarded", "discarded"])
            self.assertIsNone(mc_live._preview_inputs)
            self.assertFalse(abandoned.apply()["applied"])
            abandoned.select_candidate(1)
            self.assertFalse(abandoned.apply()["applied"])
            self.assertEqual(len(mc_live.applied), 1)

            # Editing a candidate plan after readiness check refuses Apply (0 writes),
            # and switching to candidate 1 after rejection also refuses Apply (0 writes).
            def change_candidate_plan(ctrl):
                self.assertTrue(ctrl.check_apply_readiness()["can_apply"])
                Path(plan_file).write_text("{}", encoding="utf-8")
                res0 = ctrl.apply()
                self.assertFalse(res0["applied"])
                self.assertTrue(res0["stale"])
                ctrl.select_candidate(1)
                res1 = ctrl.apply()
                self.assertFalse(res1["applied"])
                self.assertTrue(res1["stale"])

            with mock.patch.object(rt, "find_router", return_value="hyperroute"), \
                    mock.patch.object(rt, "router_command", side_effect=patched_rc), \
                    mock.patch.object(mc_ui, "preview", side_effect=change_candidate_plan) as show_edit:
                rc = self.hr_core.run_multi_candidate_preview(
                    "route_unrouted", mc_live, mc_ui, {}, os.path.join(d, "mc_work"),
                    [{"plan_path": plan_file}, {}], runner=fake_export, poll_s=0,
                    preview_builder=preview_builder,
                )
            self.assertEqual(rc, 2)
            edited_multi = show_edit.call_args.args[0]
            self.assertEqual(edited_multi.status, "discarded")
            self.assertEqual([c["controller"].status for c in edited_multi.candidates], ["discarded", "discarded"])
            self.assertIsNone(mc_live._preview_inputs)
            self.assertEqual(len(mc_live.applied), 1)

            # Cancelling during preview closes already-built candidates and releases input reader.
            cancel_ui = mock.Mock()
            built = []
            original_controller = self.rp.RoutePreviewController

            def capture_candidate(*args, **kwargs):
                ctrl = original_controller(*args, **kwargs)
                built.append(ctrl)
                return ctrl

            def cancel_after_route(*args):
                cancel_ui.progress.return_value.pump.return_value = False
                return preview_builder(*args)

            with mock.patch.object(rt, "find_router", return_value="hyperroute"), \
                    mock.patch.object(rt, "router_command", side_effect=patched_rc), \
                    mock.patch.object(self.rp, "RoutePreviewController", side_effect=capture_candidate):
                with self.assertRaisesRegex(self.hr_core.Problem, "Cancelled during preview"):
                    self.hr_core.run_multi_candidate_preview(
                        "route_unrouted", mc_live, cancel_ui, {}, os.path.join(d, "mc_work"),
                        [{}], runner=fake_export, poll_s=0, preview_builder=cancel_after_route,
                    )
            cancel_ui.preview.assert_not_called()
            self.assertEqual([c.status for c in built], ["discarded"])
            self.assertFalse(built[0].apply()["applied"])
            self.assertIsNone(mc_live._preview_inputs)
            self.assertEqual(len(mc_live.applied), 1)

            # A late result / failing older candidate preview never clobbers a newer preview.
            newer_state = {}

            def start_newer_then_fail(older_ctrl):
                newer_state["state"] = self.rp.begin_preview(
                    mc_live,
                    inputs=lambda: self.rp.preview_inputs(settings=["newer"]),
                    original_path=board,
                    board_fingerprint=mc_live.fingerprint(),
                )
                newer_state["reader"] = mc_live._preview_inputs
                # Late Apply on the older controller is refused without harming the newer preview.
                late = older_ctrl.apply()
                self.assertFalse(late["applied"])
                self.assertTrue(late["stale"])
                raise RuntimeError("older dialog failed")

            with mock.patch.object(rt, "find_router", return_value="hyperroute"), \
                    mock.patch.object(rt, "router_command", side_effect=patched_rc), \
                    mock.patch.object(mc_ui, "preview", side_effect=start_newer_then_fail) as show_late:
                with self.assertRaisesRegex(RuntimeError, "older dialog failed"):
                    self.hr_core.run_multi_candidate_preview(
                        "route_unrouted", mc_live, mc_ui, {}, os.path.join(d, "mc_work"),
                        [{}, {}], runner=fake_export, poll_s=0, preview_builder=preview_builder,
                    )
            older_multi = show_late.call_args.args[0]
            self.assertEqual(older_multi.status, "discarded")
            self.assertEqual([c["controller"].status for c in older_multi.candidates], ["discarded", "discarded"])
            self.assertIs(mc_live._preview_inputs, newer_state["reader"])
            self.assertEqual(mc_live._preview_generation, newer_state["state"]["generation"])
            self.assertFalse(older_multi.apply()["applied"])
            self.assertEqual(len(mc_live.applied), 1)
            self.rp.cancel_preview(mc_live, newer_state["state"])
            self.assertIsNone(mc_live._preview_inputs)

            # Discard path via LogUi.
            disc_ui = self.hr_ui.LogUi(os.path.join(d, "mc_disc.log"), io.StringIO())
            with mock.patch.object(self.hr_core.rt, "find_router", return_value="/bin/hyperroute"), \
                    mock.patch.object(self.hr_core.rt, "router_command", side_effect=patched_rc):
                rc_disc = self.hr_core.run_multi_candidate_preview(
                    "route_unrouted", mc_live, disc_ui, {}, os.path.join(d, "mc_work2"),
                    [{"label": "only"}], runner=fake_export, poll_s=0, preview_builder=preview_builder,
                )
            self.assertEqual(rc_disc, 2)
            self.assertIsNone(mc_live._preview_inputs)
            self.assertEqual(len(mc_live.applied), 1)

            with self.assertRaisesRegex(self.hr_core.Problem, "At least one"):
                self.hr_core.run_multi_candidate_preview("route_unrouted", mc_live, disc_ui, {}, d, [])

            # Direct _run_cancellable_export normal exit + timeout paths.
            res_ok = self.hr_core._run_cancellable_export(
                [sys.executable, "-c", "import sys;sys.stderr.write('x'*200000);print('ok')"], None, timeout=30
            )
            self.assertEqual(res_ok.stdout.strip(), "ok")
            self.assertEqual(len(res_ok.stderr), 200000)
            with self.assertRaises(subprocess.TimeoutExpired):
                self.hr_core._run_cancellable_export([sys.executable, "-c", "pass"], None, timeout=0)

            # Worker error propagation in export_dsn_async.
            with self.assertRaisesRegex(self.hr_core.Problem, "No Python interpreter"):
                self.hr_core.export_dsn_async("b.kicad_pcb", "b.dsn", [], self.hr_ui.LogProgress(disc_ui))

            # inspect_and_tune_selected_pair error checks.
            with mock.patch.object(self.hr_core.rt, "find_router", return_value=None):
                with self.assertRaisesRegex(self.hr_core.Problem, "not found"):
                    self.hr_core.inspect_and_tune_selected_pair(mc_live, disc_ui, {}, d, pair_name="USB")
            no_sel_live = type("NS", (), {"selection": lambda self: (set(), set())})()
            with mock.patch.object(self.hr_core.rt, "find_router", return_value="/bin/hyperroute"):
                with self.assertRaisesRegex(self.hr_core.Problem, "Select tracks"):
                    self.hr_core.inspect_and_tune_selected_pair(no_sel_live, disc_ui, {}, d)
                with self.assertRaisesRegex(self.hr_core.Problem, "inspection failed"):
                    self.hr_core.inspect_and_tune_selected_pair(
                        mc_live, disc_ui, {}, os.path.join(d, "insp_fail"), pair_name="USB",
                        runner=lambda cmd, **kw: subprocess.CompletedProcess(cmd, 1, "", "bad pair"),
                    )

                def ok_insp_bad_tune(cmd, **kw):
                    if "--inspect-diff-pair" in cmd:
                        with open(cmd[cmd.index("--report") + 1], "w", encoding="utf-8") as fh:
                            json.dump({"pair": "USB"}, fh)
                        return subprocess.CompletedProcess(cmd, 0, "", "")
                    return subprocess.CompletedProcess(cmd, 1, "", "tune failed")

                with self.assertRaisesRegex(self.hr_core.Problem, "tuning failed"):
                    self.hr_core.inspect_and_tune_selected_pair(
                        mc_live, disc_ui, {}, os.path.join(d, "tune_fail"), pair_name="USB",
                        runner=ok_insp_bad_tune,
                    )
            with mock.patch.object(self.hr_core.rt, "find_router", return_value=None):
                with self.assertRaisesRegex(self.hr_core.Problem, "not found"):
                    self.hr_core.run_multi_candidate_preview("route_unrouted", mc_live, disc_ui, {}, d, [{"label": "a"}])

    def test_wx_preview_multi_candidate_pan_zoom_focus_and_pair_tuner_dialog(self):
        import types

        class RichFakeWx:
            DEFAULT_DIALOG_STYLE, RESIZE_BORDER, STAY_ON_TOP = 1, 2, 4
            LC_REPORT, LC_SINGLE_SEL, LIST_AUTOSIZE_USEHEADER = 1, 2, -2
            VERTICAL, HORIZONTAL, EXPAND, ALL = 1, 2, 4, 8
            ID_OK, ID_CANCEL, ID_ANY = 5100, 5101, -1
            OK, ICON_ERROR, ICON_INFORMATION = 1, 4, 2
            EVT_BUTTON, EVT_CHOICE, EVT_LIST_ITEM_SELECTED, EVT_PAINT = "btn", "ch", "sel", "paint"
            EVT_MOTION = "motion"
            PENSTYLE_SOLID, PENSTYLE_SHORT_DASH = 100, 103
            TRANSPARENT_BRUSH = "tbrush"

            def __init__(self, script_fn):
                self.script_fn = script_fn
                self.buttons = {}
                self.choices = []
                self.lists = []
                self.messages = []
                self.canvas = None
                self.paints = 0
                wx = self

                class Colour:
                    def __init__(self, *a):
                        pass

                class Pen:
                    def __init__(self, *a):
                        pass

                class Brush:
                    def __init__(self, *a):
                        pass

                class PaintDC:
                    def __init__(self, win):
                        wx.paints += 1

                    def SetBackground(self, b):
                        pass

                    def Clear(self):
                        pass

                    def SetPen(self, p):
                        pass

                    def SetBrush(self, b):
                        pass

                    def DrawLine(self, *a):
                        pass

                    def DrawCircle(self, *a):
                        pass

                class BoxSizer:
                    def __init__(self, o):
                        pass

                    def Add(self, *a):
                        pass

                class StaticText:
                    def __init__(self, p, label=""):
                        self.label = label

                    def SetLabel(self, text):
                        self.label = text

                class Choice:
                    def __init__(self, p, choices=()):
                        self.choices = list(choices)
                        self.sel = 0
                        self.handler = None
                        wx.choices.append(self)

                    def SetSelection(self, i):
                        self.sel = i

                    def GetSelection(self):
                        return self.sel

                    def Bind(self, evt, h):
                        self.handler = h

                    def SetItems(self, choices):
                        self.choices = list(choices)

                class Panel:
                    def __init__(self, p, size=(800, 260)):
                        self.size = size
                        self.paint_handler = None
                        if size[0] >= 320 and size[1] >= 220:
                            wx.canvas = self

                    def SetMinSize(self, sz):
                        self.min_size = sz

                    def SetSizer(self, s):
                        pass

                    def GetClientSize(self):
                        return self.size

                    def Bind(self, evt, h):
                        if evt == wx.EVT_PAINT:
                            self.paint_handler = h
                        if evt == wx.EVT_MOTION:
                            wx.on_drag = h

                    def Refresh(self):
                        if self.paint_handler:
                            self.paint_handler(None)

                class Notebook:
                    def __init__(self, p):
                        self.pages = []

                    def SetMinSize(self, sz):
                        self.min_size = sz

                    def AddPage(self, page, title):
                        self.pages.append((title, page))

                    def SetPageText(self, idx, title):
                        self.pages[idx] = (title, self.pages[idx][1])

                class ListCtrl:
                    def __init__(self, p, style=0):
                        self.rows = {}
                        self.handler = None
                        wx.lists.append(self)

                    def ClearAll(self):
                        self.rows.clear()

                    def InsertColumn(self, i, name):
                        pass

                    def InsertItem(self, r, text):
                        self.rows[r] = [text]

                    def SetItem(self, r, c, text):
                        if c == 0:
                            self.rows[r][0] = text
                        else:
                            self.rows[r].append(text)

                    def SetColumnWidth(self, i, w):
                        pass

                    def Bind(self, evt, h):
                        self.handler = h

                class Button:
                    def __init__(self, p, bid, label):
                        self.label = label
                        self.handler = None
                        wx.buttons[label] = self

                    def Bind(self, evt, h):
                        self.handler = h

                class Dialog:
                    def __init__(self, p, title="", size=None, style=0):
                        self.title = title
                        self.size = size

                    def SetMinSize(self, sz):
                        self.min_size = sz

                    def SetSizer(self, s):
                        pass

                    def ShowModal(self):
                        wx.script_fn(wx)

                    def EndModal(self, code):
                        pass

                    def Destroy(self):
                        pass

                self.Colour, self.Pen, self.Brush, self.PaintDC = Colour, Pen, Brush, PaintDC
                self.BoxSizer, self.StaticText, self.Choice = BoxSizer, StaticText, Choice
                self.Panel, self.Notebook, self.ListCtrl, self.Button, self.Dialog = Panel, Notebook, ListCtrl, Button, Dialog

            def App(self):
                return "app"

            def GetDisplaySize(self):
                return (2560, 1440)

            def GetDPIScaleFactor(self):
                return 1.5

            def MessageBox(self, text, title, style):
                self.messages.append((text, title, style))

        class FocusLive:
            def __init__(self):
                self.focused = []
                self.panned = []
                self.commits = []

            def path(self):
                return None

            def fingerprint(self):
                return "fp"

            def plan(self, chg):
                return list(chg.get("add") or ()), list(chg.get("remove") or ()), []

            def apply(self, c, r, msg):
                self.commits.append((msg, len(c), len(r)))
                return len(c), len(r)

            def focus_finding(self, pad, viewport_target=None, finding=None):
                self.focused.append((pad, viewport_target))
                return True

            def pan_and_zoom(self, target):
                self.panned.append(target)
                return {"supported": True}

        live = FocusLive()
        init = self.rp.capture_board_state(live)
        pads = [
            {"uuid": "pu1", "ref": "U1", "pad_number": "1", "x_nm": 1000000, "y_nm": 2000000, "layers": ["F.Cu"], "net": "N1"},
            {"uuid": "pu2", "ref": "U1", "pad_number": "2", "x_nm": 5000000, "y_nm": 2000000, "layers": ["F.Cu"], "net": "N1"},
        ]
        before_snap = {
            "board": "b",
            "pads": pads,
            "pad_groups_by_net": {"N1": [["pu1"], ["pu2"]]},
            "kicad_unconnected": 1,
            "copper_items": [],
        }
        after_snap = {
            "board": "b",
            "pads": pads,
            "pad_groups_by_net": {"N1": [["pu1", "pu2"]]},
            "kicad_unconnected": 0,
            "copper_items": [
                {"kind": "track", "net": "N1", "layer": "F.Cu", "width": 200000, "start": [1000000, 2000000], "end": [5000000, 2000000]},
            ],
        }
        changes = {"add": after_snap["copper_items"], "remove": [], "skipped": []}
        clean_drc = {
            "kicad_version": "10.0.9",
            "coordinate_units": "mm",
            "included_severities": ["error", "warning"],
            "violations": [],
            "unconnected_items": [],
        }
        prev1 = self.rp.build_route_preview(
            "b", "route_unrouted", before_snap, after_snap,
            before_drc=clean_drc, after_drc=clean_drc,
            reviewed_changes=changes, board_revision=init["board_revision"], zones_refilled=True,
        )
        c1 = self.rp.RoutePreviewController(prev1, live=live, action="route_unrouted", initial_state=init, reviewed_changes=changes)
        c2 = self.rp.RoutePreviewController(prev1, live=live, action="route_unrouted", initial_state=init, reviewed_changes=changes)
        c2.preview = dict(prev1, all_nets=[])
        multi = self.rp.MultiCandidatePreviewController([{"label": "A", "controller": c1}, {"label": "B", "controller": c2}])

        # Exercise RoutePreviewController.focus_selected_in_kicad() for pad group, DRC, and empty.
        self.assertFalse(c1.focus_selected_in_kicad())
        c1.highlighted_pads = [{"pad_uuid": "pu1", "label": "U1-1", "x_mm": 1.0, "y_mm": 2.0, "layers": ["F.Cu"]}]
        self.assertTrue(c1.focus_selected_in_kicad())
        c1.highlighted_pads = []
        c1.highlighted_drc = {"location_mm": {"x_mm": 3.0, "y_mm": 4.0}, "layer": "F.Cu"}
        self.assertTrue(c1.focus_selected_in_kicad())
        c1.highlighted_drc = None

        # Drive WxUi.preview with multi-candidate selector, zoom +, zoom -, reset, focus, and Apply.
        def drive_multi(wx):
            wx.choices[0].SetSelection(1)
            wx.choices[0].handler(None)
            self.assertEqual(wx.choices[1].choices, ["All changed nets"])
            self.assertEqual(wx.lists[-1].rows[1][0], "* B")
            wx.lists[-1].handler(types.SimpleNamespace(GetIndex=lambda: 0))
            wx.buttons["Zoom +"].handler(None)
            wx.buttons["Zoom -"].handler(None)
            for pos in [(100, 100), (120, 80)]:
                wx.on_drag(types.SimpleNamespace(GetPosition=lambda: pos, Dragging=lambda: True,
                                                 LeftIsDown=lambda: True, Skip=lambda: None))
            pan = multi.canvas_scene()["viewport"]["pan_mm"]
            self.assertLess(pan[0], 0)
            self.assertEqual(pan[1], -pan[0])
            wx.buttons["Reset View"].handler(None)
            wx.buttons["Focus in KiCad"].handler(None)
            wx.buttons["Apply"].handler(None)

        wx_m = RichFakeWx(drive_multi)
        self.assertEqual(self.hr_ui.WxUi(wx_m).preview(multi), "applied")
        self.assertGreaterEqual(wx_m.paints, 4)

        # Exercise MultiCandidatePreviewController edge methods and errors.
        with self.assertRaises(ValueError):
            self.rp.MultiCandidatePreviewController([])
        with self.assertRaises(KeyError):
            multi.select_candidate("missing")
        with self.assertRaises(IndexError):
            multi.select_candidate(99)
        self.assertIn("<svg", multi.render_svg())
        self.assertEqual(multi.discard()["status"], "discarded")

        # Exercise WxUi.pair_tuner_preview (finding selection + Apply + blocked Apply + Discard).
        insp = {
            "signed_mismatch_mm": -0.8,
            "delay_skew_ps": -5.5,
            "checks": {"skew": {"status": "fail", "summary": "over budget"}},
            "uncoupled_runs": [{"leg": "P", "length_mm": 1.2, "x_mm": 2.0, "y_mm": 3.0, "layer": "F.Cu"}],
        }
        tune = {"ok": True, "selected_candidate": "LocalSparse", "candidates": [{"kind": "LocalSparse", "legal": True, "selected": True, "residual_skew_ps": -0.2, "excursion_area_mm2": 0.5}]}
        pt_ctrl = self.rp.DiffPairTunePreviewController("USB", insp, tune, {"add": [], "remove": []}, live=live, initial_state=init)

        def drive_pair_apply(wx):
            wx.lists[0].handler(types.SimpleNamespace(GetIndex=lambda: 1))
            wx.buttons["Apply"].handler(None)

        wx_p = RichFakeWx(drive_pair_apply)
        self.assertEqual(self.hr_ui.WxUi(wx_p).pair_tuner_preview(pt_ctrl), "applied")

        # Blocked Apply shows error box then Discard closes cleanly.
        pt_bad = self.rp.DiffPairTunePreviewController(
            "USB", insp, {"ok": False, "error": "no space"}, {"add": [], "remove": []},
            live=live, initial_state=init, new_drc_findings=[{"type": "clearance"}],
        )

        def drive_pair_bad(wx):
            wx.buttons["Apply"].handler(None)
            wx.buttons["Discard"].handler(None)

        wx_pb = RichFakeWx(drive_pair_bad)
        self.assertEqual(self.hr_ui.WxUi(wx_pb).pair_tuner_preview(pt_bad), "discarded")
        self.assertTrue(wx_pb.messages)
        with self.assertRaises(IndexError):
            pt_bad.select_finding(99)

        # Exercise extra hr_kicad zone/S-expr edge cases.
        multi_layer_pcb = (
            '(kicad_pcb (version 20240108)\n'
            '  (net 1 "GND")\n'
            '  (zone (net 1) (layers "In1.Cu" "In2.Cu") (keepout (tracks not_allowed))\n'
            '    (polygon (pts (xy 0 0) (xy 1 0) (xy 1 1))))\n'
            '  (zone (net 1) (layers "In1.Cu" "In2.Cu") (connect_pads no)\n'
            '    (polygon (pts (xy 0 0) (xy 2 0) (xy 2 2))))\n'
            ')\n'
        )
        zs = self.hr_kicad.extract_native_zones(multi_layer_pcb)
        self.assertEqual(len(zs), 1)
        self.assertEqual(zs[0]["layers"], ["In1.Cu", "In2.Cu"])
        self.assertEqual(zs[0]["pad_connection"], "none")
        with self.assertRaisesRegex(ValueError, "KiCad board"):
            self.hr_kicad.diff_native_zones(multi_layer_pcb, "not a pcb")
        for extra in ("(locked yes)", "(polygon (pts (xy 0.1 0.1) (xy 0.2 0.1) (xy 0.2 0.2)))"):
            protected = multi_layer_pcb.replace("(connect_pads no)", "(connect_pads no)" + extra)
            self.assertEqual(self.hr_kicad.diff_native_zones(protected, protected), {"add": [], "remove": []})
            with self.assertRaisesRegex(ValueError, "locked zone"):
                self.hr_kicad.diff_native_zones(protected, multi_layer_pcb)

        # Cover PolygonWithHoles zone point extraction, outline_mm, UUID zone removal, and focus_finding variants.
        from unittest import mock
        fake_mods = _install_fake_kipy()
        with mock.patch.dict(sys.modules, fake_mods):
            bt = fake_mods["kipy.board_types"]
            geom = fake_mods["kipy.geometry"]
            z_poly = bt.Zone()
            z_poly.id.value = "z-poly-1"
            z_poly.net = bt.Net("GND")
            z_poly.layers = [2]
            pl = geom.PolyLine()
            pl.closed = True
            for pt_xy in ((0, 0), (2_000_000, 0), (2_000_000, 2_000_000)):
                pl.append(geom.PolyLineNode.from_xy(*pt_xy))
            pwh = geom.PolygonWithHoles()
            pwh.outline = pl
            z_poly.outline = pwh

            class PolyBoard:
                supports_zone_commit = True
                client = type("C", (), {"send": lambda self, c, r: r()})()
                document = object()

                def get_enabled_layers(self):
                    return [1, 2]

                def get_layer_name(self, lid):
                    return {1: "F.Cu", 2: "In1.Cu"}[lid]

                def get_nets(self):
                    return [bt.Net("GND")]

                def get_zones(self):
                    return [z_poly]

                def begin_commit(self):
                    return "c"

                def create_items(self, items):
                    pass

                def push_commit(self, c, m):
                    pass

                def drop_commit(self, c):
                    pass

                def clear_selection(self):
                    pass

            lb = self.hr_kicad.LiveBoard(type("K", (), {"get_board": lambda self: PolyBoard()})())
            pts = lb._existing_zone_points(z_poly)
            self.assertEqual(pts, [(0, 0), (2_000_000, 0), (2_000_000, 2_000_000)])
            self.assertEqual(lb._existing_zone_points(type("E", (), {"outline": None})()), [])
            c_mm, r_id, _ = lb.plan({
                "add": [{"kind": "zone", "net": "GND", "layer": "In1.Cu", "outline_mm": [[0, 0], [3, 0], [3, 3]]}],
                "remove": [{"kind": "zone", "net": "GND", "id": "z-poly-1"}],
            })
            self.assertEqual((len(c_mm), len(r_id)), (1, 1))
            with self.assertRaisesRegex(ValueError, "no zone"):
                lb.plan({"add": [], "remove": [{"kind": "zone", "net": "GND", "id": "z-missing"}]})
            self.assertFalse(lb.pan_and_zoom(None)["supported"])
            with mock.patch.object(lb, "select_pad", return_value=True) as sp_mock:
                self.assertTrue(lb.focus_finding("U1-1", finding={"viewport_target": {"center_mm": {"x_mm": 1.0, "y_mm": 2.0}}}))
                sp_mock.assert_called_once_with("U1-1")
                self.assertTrue(lb.focus_finding({"label": "U1-2"}))


if __name__ == "__main__":
    unittest.main()
