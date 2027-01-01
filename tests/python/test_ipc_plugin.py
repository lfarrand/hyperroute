# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests for the KiCad IPC plugin (kicad_plugin/hyperroute_ipc), tools/session_copper.py and
the router launcher in tools/kicad_roundtrip.py.

KiCad is never started here. The flow runs against a stand-in board and a stand-in router
(FAKE_ROUTER below: a script that repeats the DSN's wiring and adds one fixed track, so every
board, session and report in this file is synthetic). The adapter is tested with
kicad-python's real protobuf messages and a stand-in connection, where kicad-python is
installed. The plugin against a running KiCad is tools/ipc_headless_check.py.
"""
import ast
import io
import json
import os
import subprocess
import sys
import tempfile
import types
import unittest
from contextlib import redirect_stderr, redirect_stdout
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.join(HERE, "..", "..")
PLUGIN = os.path.join(ROOT, "kicad_plugin", "hyperroute_ipc")
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, PLUGIN)

import kicad_roundtrip as rt  # noqa: E402
import session_copper as sc  # noqa: E402
import hr_bridge  # noqa: E402
import hr_core  # noqa: E402
import hr_kicad  # noqa: E402
import hr_ui  # noqa: E402
import check_kipy as probe  # noqa: E402

try:
    import kipy  # noqa: F401
    HAVE_KIPY = True
except ImportError:
    HAVE_KIPY = False
REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"

# Synthetic: a DSN with the parser header KiCad writes (a lone quote character) and three
# existing wires and one via, and a session that keeps one wire and the via, drops two wires
# (one comes back shorter) and adds a two-segment wire and a via.
DSN = """(pcb x
  (parser
    (string_quote ")
    (space_in_quoted_tokens on)
  )
  (resolution um 10)
  (unit um)
  (network
    (net "Net-(A 1)" (pins R1-1 R2-1))
    (net B (pins R1-2 R2-2))
    (class kicad_default "" "Net-(A 1)" B (circuit (use_via "Via[0-1]_600:300_um")))
  )
  (wiring
    (wire (path F.Cu 250  1000 -2000  3000.4 -2000)(net "Net-(A 1)")(type route))
    (wire (path B.Cu 250  1 2  3 4)(net B)(type route))
    (wire (path B.Cu 250  10 20
            30 40)(net B)(type route))
    (via "Via[0-1]_600:300_um"  3000 -2000 (net "Net-(A 1)")(type route))
  )
)
"""
SES = """(session x.ses
  (base_design x.dsn)
  (routes
    (resolution um 10)
    (parser
      (host_cad "hyperroute")
    )
    (library_out
      (padstack "Via[0-1]_600:300_um"
        (shape (circle F.Cu 6000 0 0))
        (shape (circle B.Cu 6000 0 0))
        (attach off)
      )
    )
    (network_out
      (net "Net-(A 1)"
        (wire (path F.Cu 2500  30004 -20000  10000 -20000))
        (via "Via[0-1]_600:300_um" 30000 -20000)
      )
      (net B
        (wire (path B.Cu 2500  10 20  20 30))
        (wire (path F.Cu 2000  0 0  1000 0  1000 -500))
        (via "Via[0-1]_600:300_um" 1000 -500)
      )
    )
  )
)
"""


class PluginApiCheck(unittest.TestCase):
    @unittest.skipUnless(os.environ.get("KR_ROUTER"), "Set KR_ROUTER to the router")
    def test_cli_checks_the_same_plugin_options_before_plan_conversion(self):
        import plugin_tabs as pt

        with tempfile.TemporaryDirectory() as root:
            src = os.path.join(root, "plugin.json")
            dst = os.path.join(root, "pipeline.json")
            settings = pt.PluginTabSettings()
            settings.planes.auto_planes = True
            settings.route.only_nets = ["CLK"]
            plan = pt.settings_to_routing_plan(settings)
            plan["stages"].reverse()
            for name, key, value in (("matching_audit", "hygiene_audit", True), ("route", "only_parts", ["U1"]),
                                     ("rules", "clearance_margin_um", 100), ("differential", "target_impedance_ohm", 90)):
                index = next(i for i, stage in enumerate(plan["stages"]) if stage["id"] == name)
                stage = plan["stages"][index]
                stage["enabled"] = True
                stage["options"][key] = value
                pt.save_routing_plan(plan, src)
                with self.assertRaises(pt.ValidationError) as error:
                    pt._check_plan_options(plan)
                path = "stages[%d].options.%s" % (index, key)
                self.assertEqual(error.exception.field, path)
                run = subprocess.run([os.environ["KR_ROUTER"], "--plan", src, "--save-plan", dst],
                                     capture_output=True, text=True)
                self.assertNotEqual(run.returncode, 0)
                self.assertIn(path, run.stderr)
                self.assertFalse(os.path.exists(dst))
                stage["enabled"] = False

            settings.rules_advanced.protect_nets = ["GND"]
            settings.log_plan.stage_enabled = {"route": False}
            with self.assertRaisesRegex(pt.ValidationError, "options.protect_nets"):
                pt._check_plan_options(pt.settings_to_routing_plan(settings))
            settings.log_plan.stage_enabled = {}
            pt.save_routing_plan(pt.settings_to_routing_plan(settings), src)
            run = subprocess.run([os.environ["KR_ROUTER"], "--plan", src, "--save-plan", dst],
                                 capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr)
            with open(dst, encoding="utf-8") as f:
                stages = {st["stage"]: st["params"] for st in json.load(f)["stages"]}
            self.assertTrue(stages["verify"]["refill_zones"])
            self.assertEqual(stages["route"]["net_patterns"], ["CLK"])
            self.assertEqual(stages["route"]["protect_nets"], ["GND"])

    def test_inventory_matches_plugin_and_adapter(self):
        with open(os.path.join(PLUGIN, "plugin.json"), encoding="utf-8") as f:
            self.assertCountEqual(probe.ALL, [a["identifier"] for a in json.load(f)["actions"]])
        with open(hr_kicad.__file__, encoding="utf-8") as f:
            tree = ast.parse(f.read())
        calls = set()
        messages = set()
        constants = set()
        for node in ast.walk(tree):
            if isinstance(node, ast.Attribute) and node.attr.startswith(("KOT_", "ZCS_", "PSS_", "BL_")):
                constants.add(node.attr)
            elif isinstance(node, ast.Attribute) and isinstance(node.value, ast.Name) and node.value.id in (
                    "board_types_pb2", "editor_commands_pb2"):
                messages.add(node.attr)
            if not isinstance(node, ast.Call) or not isinstance(node.func, ast.Attribute):
                continue
            receiver = node.func.value
            if isinstance(receiver, ast.Attribute) and isinstance(receiver.value, ast.Name):
                if receiver.value.id != "self":
                    continue
                owner = {"board": "Board", "kicad": "KiCad"}.get(receiver.attr)
            elif isinstance(receiver, ast.Name):
                owner = {"kicad": "KiCad", "kipy": "", "board_layer": "", "board": "Board",
                         "Vector2": "Vector2", "PolyLineNode": "PolyLineNode"}.get(receiver.id)
            else:
                continue
            if owner is not None:
                member = ".".join(filter(None, (owner, node.func.attr)))
                count = sum(2 if isinstance(arg, ast.Starred) else 1 for arg in node.args)
                calls.add((member, count, tuple(k.arg for k in node.keywords)))
        declared = {(r.member, r.args, r.keywords) for r in probe.CHECKS
                    if r.module in ("kipy", probe.BOARD, "kipy.util.board_layer", probe.GEOMETRY)
                    and r.kind in ("method", "call") and not r.optional
                    and r.member not in ("PolyLine", "PolyLine.append", "PolygonWithHoles")}
        self.assertEqual(calls - {("Board.set_active_layer", 1, ())}, declared)
        self.assertEqual(constants, {r.member.split(".")[-1] for r in probe.CHECKS
                                     if r.kind == "enum" and not r.member.startswith("VT_")})
        # selection() resolves three additional message types by name.
        self.assertEqual(messages | {"Track", "Arc", "Via"},
                         {r.member.split(".")[0] for r in probe.CHECKS
                          if r.kind == "field" and r.module != probe.COMMON})
        self.assertEqual(hr_kicad._VIA_TYPE_NAMES, {r.value: r.member[3:].lower() for r in probe.CHECKS
                                                   if r.member.startswith("VT_")})

    def test_unavailable_interpreter(self):
        with tempfile.TemporaryDirectory() as folder, redirect_stdout(io.StringIO()) as output:
            self.assertEqual(probe.main(["--python", os.path.join(folder, "private")]), 2)
        self.assertEqual(json.loads(output.getvalue()), {
            "error": "interpreter_unavailable", "actions": {}, "kicad-python": None, "live_editor": "not_checked"})

    def test_private_input_and_invalid_worker_output(self):
        secret = "private-project-token"
        with mock.patch.dict(os.environ, KICAD_API_TOKEN=secret, KICAD_API_SOCKET=secret, PYTHONPATH=secret), \
                mock.patch.object(subprocess, "run") as run:
            for data, error in ((secret, "invalid_response"), (b"[null, []]", "invalid_response"),
                                (json.dumps([secret, [secret] * len(probe.CHECKS)]), "invalid_response"),
                                (json.dumps([secret, ["match"] * len(probe.CHECKS)]), "version_unavailable")):
                run.return_value = subprocess.CompletedProcess([], 0, stdout=data, stderr=secret)
                result = probe.report("python")
                self.assertEqual(result.get("error"), error)
                self.assertNotIn(secret, json.dumps(result))
            self.assertNotIn(secret, str(run.call_args.kwargs["env"]))
            self.assertEqual(run.call_args.args[0][:3], [os.path.abspath("python"), "-E", "-B"])
            run.return_value = subprocess.CompletedProcess([], 1, stdout=secret, stderr=secret)
            self.assertEqual(probe.report("python")["error"], "inspection_failed")
            run.side_effect = subprocess.TimeoutExpired(secret, 30)
            self.assertEqual(probe.report("python")["error"], "timeout")

    def test_missing_package(self):
        with mock.patch.dict(sys.modules, {r.module: None for r in probe.CHECKS}), \
                mock.patch.object(probe.metadata, "version", side_effect=probe.metadata.PackageNotFoundError):
            version, results = probe.inspect_package()
        self.assertIsNone(version)
        self.assertEqual(set(results), {"missing_module"})
        with mock.patch.object(subprocess, "run", return_value=subprocess.CompletedProcess(
                [], 0, stdout=json.dumps([version, results]))):
            result = probe.report("python")
        self.assertEqual(result["error"], "version_unavailable")
        for issues in result["actions"].values():
            self.assertIn({"member": "kipy", "reason": "missing_module"}, issues)

    def test_missing_nested_pad_field(self):
        descriptor = types.SimpleNamespace(fields_by_name={
            "pad_stack": types.SimpleNamespace(message_type=types.SimpleNamespace(fields_by_name={}))})
        module = types.ModuleType(probe.MESSAGES)
        module.Pad = types.SimpleNamespace(DESCRIPTOR=descriptor)
        req = next(r for r in probe.CHECKS if r.member == "Pad.pad_stack.drill.diameter.x_nm")
        with mock.patch.object(probe, "CHECKS", (req,)), mock.patch.dict(sys.modules, {module.__name__: module}):
            self.assertEqual(probe.inspect_package()[1], ["missing"])
        self.assertEqual(req.actions, probe.ALL)

    def test_receiver_and_member_kinds_without_calls(self):
        def opaque(*args):
            raise AssertionError("The probe called the member.")

        class Readable:
            __get__ = opaque

        class Writable(Readable):
            __set__ = opaque

        def check(member, replacement):
            req = next(r for r in probe.CHECKS if r.member == member)
            owner, name = member.split(".")
            host = type(owner, (), {name: replacement})
            return probe.check(types.SimpleNamespace(**{owner: host}), req)

        for method in (opaque, classmethod(opaque), staticmethod(opaque)):
            with self.subTest(method=method):
                self.assertEqual(check("Board.get_tracks", method), "unknown_signature")
                self.assertEqual(check("Board.name", method), "member_kind_mismatch")
                self.assertEqual(check("Zone.outline", method), "member_kind_mismatch")
        for method in (lambda self: opaque(), lambda self, /: opaque(),
                       classmethod(lambda cls: opaque()), staticmethod(lambda: opaque())):
            self.assertEqual(check("Board.get_tracks", method), "match")
        self.assertEqual(check("Board.get_tracks", staticmethod(lambda arg: opaque())), "incompatible_signature")
        self.assertEqual(check("Board.get_tracks", property(opaque)), "not_callable")
        self.assertEqual(check("Board.name", property(fset=opaque)), "missing")
        self.assertEqual(check("Board.name", Readable()), "match")
        self.assertEqual(check("Zone.outline", Readable()), "read_only")
        self.assertEqual(check("Zone.outline", Writable()), "match")

    @unittest.skipUnless(HAVE_KIPY or REQUIRE_LIVE, "kicad-python is not installed")
    def test_real_plugin_api(self):
        # A trap on the constructor body preserves its signature for inspection.
        with mock.patch.object(kipy.KiCad, "__init__", autospec=True, side_effect=AssertionError("editor connection")):
            version, checks = probe.inspect_package()
        self.assertTrue(version)
        self.assertEqual([(r.member, s) for r, s in zip(probe.CHECKS, checks)
                          if s not in ("match", "absent_optional")], [])
        with redirect_stdout(io.StringIO()) as output:
            code = probe.main(["--python", sys.executable])
        self.assertEqual(code, 0, output.getvalue())
        self.assertEqual(json.loads(output.getvalue()), {
            "live_editor": "not_checked", "kicad-python": version, "actions": dict.fromkeys(probe.ALL, [])})

    @unittest.skipUnless(HAVE_KIPY or REQUIRE_LIVE, "kicad-python is not installed")
    def test_changed_modules(self):
        import kipy.board
        import kipy.board_types
        from kipy.proto.board import board_types_pb2

        class Opaque:
            __signature__ = "private signature"

            def __call__(self):
                raise AssertionError("The probe called a method.")

        fields = dict(board_types_pb2.BoardGraphicShape.DESCRIPTOR.fields_by_name)
        shape = fields["shape"].message_type
        fields["shape"] = types.SimpleNamespace(message_type=types.SimpleNamespace(
            fields_by_name=shape.fields_by_name, oneofs_by_name={}))
        graphic = types.SimpleNamespace(DESCRIPTOR=types.SimpleNamespace(fields_by_name=fields))

        def opaque(*args):
            raise AssertionError("The probe called get_tracks.")

        routes = ("route-unrouted", "route-selected-nets", "reroute-selected-parts",
                  "route-guided-net", "routing-settings")
        for module, name, replacement, member, reason, actions in (
            (kipy.board, "Board", type("Board", (kipy.board.Board,), {"get_tracks": opaque}),
             "Board.get_tracks", "unknown_signature", routes),
            (kipy.board, "Board", type("Board", (kipy.board.Board,), {"name": lambda self: "test.kicad_pcb"}),
             "Board.name", "member_kind_mismatch", routes + ("explain-unrouted", "open-copilot")),
            (kipy.board_types, "Zone", type("Zone", (kipy.board_types.Zone,), {"outline": staticmethod(opaque)}),
             "Zone.outline", "member_kind_mismatch", ("routing-settings",)),
            (kipy.board, "Board", type("Board", (kipy.board.Board,), {"begin_commit": None}),
             "Board.begin_commit", "missing", probe.ROUTE),
            (kipy.board, "Board", type("Board", (kipy.board.Board,), {
                "save_as": lambda self, path, overwrite, project: None}),
             "Board.save_as", "incompatible_signature", probe.EXPORT),
            (kipy.board, "Board", type("Board", (kipy.board.Board,), {"get_tracks": Opaque()}),
             "Board.get_tracks", "unknown_signature", probe.ROUTE),
            (kipy.board, "Board", type("Board", (kipy.board.Board,), {"push_commit": lambda self, *args: None}),
             "Board.push_commit", "unknown_signature", probe.ROUTE),
            (kipy.board, "Board", type("Board", (kipy.board.Board,), {"get_vias": False}),
             "Board.get_vias", "not_callable", probe.ROUTE),
            (kipy.board_types, "ZoneConnectionStyle", types.SimpleNamespace(ZCS_NONE=2, ZCS_THERMAL=3, ZCS_FULL=4),
             "ZoneConnectionStyle.ZCS_PTH_THERMAL", "missing", probe.SETTINGS),
            (kipy.board_types, "Zone", type("Zone", (kipy.board_types.Zone,), {"outline": property(lambda z: None)}),
             "Zone.outline", "read_only", probe.SETTINGS),
            (board_types_pb2, "BL_Edge_Cuts", -1, "BL_Edge_Cuts", "wrong_value", probe.ROUTE),
            (board_types_pb2, "BoardGraphicShape", graphic,
             "BoardGraphicShape.shape.geometry", "missing", probe.GUIDE),
        ):
            altered = types.ModuleType(module.__name__)
            vars(altered).update(vars(module))
            setattr(altered, name, replacement)
            with self.subTest(member=member), mock.patch.dict(sys.modules, {module.__name__: altered}):
                data = probe.inspect_package()
                with mock.patch.object(subprocess, "run", return_value=subprocess.CompletedProcess(
                        [], 0, stdout=json.dumps(data))), redirect_stdout(io.StringIO()) as output:
                    self.assertEqual(probe.main(["--python", "python"]), 1)
                issue = {"member": module.__name__ + "." + member, "reason": reason}
                self.assertEqual(json.loads(output.getvalue())["actions"],
                                 {a: [issue] if a in actions else [] for a in probe.ALL})


class SessionCopper(unittest.TestCase):
    def test_tree(self):
        self.assertEqual(sc.tree('(a "b (c)" (d e))'), [["a", "b (c)", ["d", "e"]]])
        for bad in ("(a", "a)"):
            with self.assertRaises(ValueError):
                sc.tree(bad)

    def test_pin_references_with_quoted_ids_do_not_disturb_the_nets_or_the_copper(self):
        # Plan item 37: KiCad writes "TA-101"-1, P1-"A-1" and "R 7"-"A-1" in a net's pins, and
        # the part Q"1 bare. Before, the quote of Q"1 opened a string that swallowed the rest of
        # the network section ("the (network section never closes"), so the IPC plugin could
        # not read such a board's nets at all.
        dsn = ('(pcb x (parser (string_quote ") (space_in_quoted_tokens on)) (resolution um 10)\n'
               ' (wiring (wire (path F.Cu 250 0 0 1 0)(net "Net-(BDM_PORT101-P22-Pad26)")))\n'
               ' (network (net "Net-(BDM_PORT101-P22-Pad26)"\n   (pins BDM_PORT101-26 "TA-101"-1)\n  )\n'
               '  (net GND (pins "TA-101"-2 -X--2 P1-"B 2" Q"1-1))\n'
               '  (net "/a b" (pins "R 7"-"A-1" P1-"A-1"))))')
        self.assertEqual(sc.dsn_nets(dsn), {"Net-(BDM_PORT101-P22-Pad26)", "GND", "/a b"})
        self.assertEqual(sc.section(dsn, "network").count("(net "), 3)  # the quote of Q"1 opens no string
        self.assertEqual(list(sc.dsn_items(dsn)), ["Net-(BDM_PORT101-P22-Pad26)"])
        ses = ('(session s (routes (resolution um 10) (network_out (net "Net-(BDM_PORT101-P22-Pad26)" '
               '(wire (path F.Cu 2500 0 0 10 0))) (net GND (wire (path F.Cu 2500 0 50 10 50))))))')
        c = sc.changes(dsn, ses)
        self.assertEqual([i["net"] for i in c["add"]], ["GND"])
        self.assertEqual(c["kept"], 1)
        self.assertEqual(c["remove"], [])

    def test_tokens_are_read_as_the_router_reads_them(self):
        # The same cases as tests/test_sexpr.cpp ("[pinref]"): the two readers must agree.
        def atoms(text):
            return [(kind, value) for kind, _, _, value in sc._tokens(text) if kind not in "()"]

        self.assertEqual(atoms('(pins BDM_PORT101-26 "TA-101"-1)'), [("atom", "pins"), ("atom", "BDM_PORT101-26"),
                                                                    ("string", "TA-101-1")])
        self.assertEqual(sc.tree('(pins "TA-101"-1 P1-"A-1" U1-6)'), [["pins", "TA-101-1", "P1-A-1", "U1-6"]])
        self.assertEqual(sc.tree('(pins "R 7"-"A-1" -X-1 P1-"B 2")'), [["pins", "R 7-A-1", "-X-1", "P1-B 2"]])
        self.assertEqual(sc.tree('(pins "J(1)"-"(a)" U1-"p)")'), [["pins", "J(1)-(a)", "U1-p)"]])
        self.assertEqual(sc.tree('(pins "R"--2 A-B-"C" "R"-1-2)'), [["pins", "R--2", "A-B-C", "R-1-2"]])
        self.assertEqual(sc.tree('(pins ""-1 U1-"" "R"-)'), [["pins", "-1", "U1-", "R-"]])
        self.assertEqual(sc.tree('(net N (pins "T-1"-"2"(x)))'), [["net", "N", ["pins", "T-1-2", ["x"]]]])
        # every other quote is as it was: a character inside a bare token, a string at its start
        self.assertEqual(sc.tree('(pins U1-2 "U1-2" -X--2)'), [["pins", "U1-2", "U1-2", "-X--2"]])
        self.assertEqual(sc.tree('(pins Q"1-1 R4-1 Q"1-2)'), [["pins", 'Q"1-1', "R4-1", 'Q"1-2']])
        self.assertEqual(sc.tree('(pins U1-"A)'), [["pins", 'U1-"A']])
        self.assertEqual(sc.tree('(pins U1-"A\nB")'), [["pins", 'U1-"A', 'B"']])
        self.assertEqual(sc.tree('(pins U1-"A"x U1-"A"-1 U1-")'), [["pins", 'U1-"A"x', 'U1-"A"-1', 'U1-"']])
        self.assertEqual(sc.tree('(pins "R"-"A 1)'), [["pins", 'R-"A', "1"]])
        self.assertEqual(sc.tree('(pins "R"-"A"x)'), [["pins", 'R-"A"x']])
        self.assertEqual(sc.tree('(pins -"A" x-"y"-"z")'), [["pins", "-A", 'x-"y"-z']])
        self.assertEqual(sc.tree('(pins "a"b "c" -1 "d""e")'), [["pins", "a", "b", "c", "-1", "d", "e"]])
        self.assertEqual(sc.tree('(pins "a\nb"-1\n x)'), [["pins", "a\nb-1", "x"]])
        # the header's lone quote, and a header with nothing after its word
        self.assertEqual(sc.tree('(pcb (parser (string_quote ") (host_cad "KiCad\'s Pcbnew")) (net "a b"))'),
                         [["pcb", ["parser", ["string_quote", '"'], ["host_cad", "KiCad's Pcbnew"]], ["net", "a b"]]])
        self.assertEqual(sc.tree("(parser (string_quote) (x))"), [["parser", ["string_quote"], ["x"]]])
        self.assertEqual(sc.tree('(a string_quote "b c")'), [["a", "string_quote", "b c"]])  # not the head of its list
        for never_closes in ('(pins "TA-101-1)', '(a "b'):
            with self.assertRaisesRegex(ValueError, "never closes"):
                sc.tree(never_closes)
        with self.assertRaisesRegex(ValueError, "unbalanced"):
            sc.tree('(pins "R"-')
        # a ")" too many closes nothing, and the section after it is still found
        self.assertEqual(sc.section('(a) ) (wiring (b "c)"))', "wiring"), '(wiring (b "c)"))')
        with self.assertRaisesRegex(ValueError, "never closes"):
            sc.section('(wiring (net "a b))', "wiring")

    def test_section_is_the_last_one_and_balanced(self):
        self.assertEqual(sc.section('(x (wiring (a)) (wiring (b ")")))', "wiring"), '(wiring (b ")"))')
        self.assertEqual(sc.section("(x (wirings 1))", "wiring"), "")
        with self.assertRaises(ValueError):
            sc.section("(wiring (a)", "wiring")

    def test_a_section_name_inside_a_quoted_net_name_is_not_a_section(self):
        # Review of #31 (Codex P1, Copilot): "Net-(network_out 1)" after the real section made
        # the session look empty, so every existing wire was to be removed.
        text = '(session s (routes (network_out (net "Net-(network_out 1)" (via V 1 2)))))'
        self.assertEqual(sc.section(text, "network_out"), '(network_out (net "Net-(network_out 1)" (via V 1 2)))')
        dsn = ('(pcb x (parser (string_quote ") (space_in_quoted_tokens on)) (resolution um 10)\n'
               ' (wiring (wire (path F.Cu 250 0 0 1 0)(net "Net-(wiring 1)")))\n'
               ' (network (net "Net-(wiring 1)" (pins A-1)) (net "x (network y)" (pins B-1))))')
        self.assertTrue(sc.section(dsn, "wiring").startswith("(wiring (wire"))
        self.assertEqual(sc.dsn_nets(dsn), {"Net-(wiring 1)", "x (network y)"})
        # the lone quote of the header does not open a string
        self.assertEqual(sc.section('(parser (string_quote ")) (wiring (a "b"))', "wiring"), '(wiring (a "b"))')
        self.assertEqual(sc.section('(parser (string_quote "', "wiring"), "")  # a header cut short
        ses = ('(session s (routes (resolution um 10) (network_out (net "Net-(wiring 1)" '
               '(wire (path F.Cu 2500 0 0 10 0))))))')
        c = sc.changes(dsn, ses)
        self.assertEqual((c["add"], c["remove"], c["kept"]), ([], [], 1))

    def test_copper_the_session_cannot_repeat_is_never_removed(self):
        # Review of #31: a wire with no net, or on a net the network does not list, is kept by
        # the router but cannot be written in its session; its absence there is not a removal.
        dsn = ("(pcb x (resolution um 10) (network (net A (pins R1-1)))\n"
               " (wiring (wire (path F.Cu 250 0 0 1 0)) (wire (path F.Cu 250 0 0 2 0)(net Ghost))\n"
               "  (via V 5 5) (wire (path F.Cu 250 0 0 3 0)(net A))))")
        c = sc.changes(dsn, "(session s (routes (resolution um 10) (network_out)))")
        self.assertEqual([(i["kind"], i["net"]) for i in c["remove"]], [("track", "A")])
        self.assertEqual(c["kept"], 3)

    def test_numbers_round_halves_away_from_zero_as_the_writer_does(self):
        # Review of #31: Python's round() takes halves to even; ses_writer.cpp uses llround.
        self.assertEqual([sc._llround(v) for v in (0.5, 1.5, 2.5, -0.5, -1.5, -2.5, 2.4999, -2.4999, 0.0)],
                         [1, 2, 3, -1, -2, -3, 2, -2, 0])
        dsn = "(pcb x (resolution um 2) (network (net A (pins R1-1))) (wiring (wire (path F.Cu 0.25 0.25 -0.25 1.25 0.75)(net A)) (via V 0.25 -0.25 (net A))))"
        ses = "(session s (routes (resolution um 2) (network_out (net A (wire (path F.Cu 1 1 -1 3 2)) (via V 1 -1)))))"
        c = sc.changes(dsn, ses)
        self.assertEqual((c["add"], c["remove"], c["kept"]), ([], [], 2))

    def test_resolution(self):
        self.assertEqual(sc.resolution("(resolution um 10)"), ("um", 10.0))
        self.assertEqual(sc.resolution("(resolution mil 2.5)"), ("mil", 2.5))
        for bad in ("nothing", "(resolution furlong 10)", "(resolution um 0)", "(resolution um)",
                    '(pcb "x (resolution um 1).kicad_pcb")'):
            with self.assertRaises(ValueError):
                sc.resolution(bad)

    def test_resolution_is_not_read_from_a_quoted_name(self):
        # Review of #31: both files carry the board's file name; a name that looks like a
        # resolution must not set the scale.
        name = '"x (resolution um 1).kicad_pcb"'
        self.assertEqual(sc.resolution('(pcb %s (parser (string_quote ")) (resolution um 10))' % name), ("um", 10.0))
        dsn = ("(pcb %s (parser (string_quote \")) (resolution um 2) (network (net A (pins R1-1))) "
               "(wiring (wire (path F.Cu 0.25 0.25 -0.25 1.25 0.75)(net A))))" % name)
        ses = ("(session %s (routes (resolution um 2) (network_out (net A (wire (path F.Cu 1 1 -1 3 2)) "
               "(wire (path F.Cu 1 3 2 5 2))))))" % name)
        c = sc.changes(dsn, ses)
        self.assertEqual((c["remove"], c["kept"]), ([], 1))
        self.assertEqual([(w["start"], w["end"]) for w in c["add"]], [([1500, -1000], [2500, -1000])])

    def test_drill(self):
        self.assertEqual(sc.drill_nm("Via[0-1]_600:300_um"), 300000)
        self.assertEqual(sc.drill_nm("Via[0-3]_800:400.5_um"), 400500)
        self.assertIsNone(sc.drill_nm("my via"))

    def test_changes(self):
        c = sc.changes(DSN, SES)
        # the first wire comes back reversed: the same wire; the via is repeated
        self.assertEqual(c["kept"], 2)
        self.assertEqual(c["skipped"], [])
        self.assertEqual(c["add"], [
            {"kind": "track", "net": "B", "layer": "B.Cu", "width": 250000, "start": [1000, -2000], "end": [2000, -3000]},
            {"kind": "track", "net": "B", "layer": "F.Cu", "width": 200000, "start": [0, 0], "end": [100000, 0]},
            {"kind": "track", "net": "B", "layer": "F.Cu", "width": 200000, "start": [100000, 0], "end": [100000, 50000]},
            {"kind": "via", "net": "B", "pos": [100000, 50000], "padstack": "Via[0-1]_600:300_um", "diameter": 600000,
             "drill": 300000, "layers": ["F.Cu", "B.Cu"]}])
        self.assertEqual(c["remove"], [
            {"kind": "track", "net": "B", "layer": "B.Cu", "width": 250000, "start": [1000, -2000], "end": [3000, -4000]},
            {"kind": "track", "net": "B", "layer": "B.Cu", "width": 250000, "start": [10000, -20000], "end": [30000, -40000]}])

    def test_no_wiring_and_no_library(self):
        c = sc.changes("(pcb x (resolution um 10))",
                       "(session s (routes (resolution um 10) (network_out (net A (via V 10 20) (junk)) (other))))")
        self.assertEqual(c["remove"], [])
        self.assertEqual(c["add"], [{"kind": "via", "net": "A", "pos": [1000, -2000], "padstack": "V", "diameter": None,
                                     "drill": None, "layers": []}])

    def test_a_wire_that_is_not_a_path_is_skipped_and_said(self):
        dsn = ("(pcb x (resolution um 10) (network (net A (pins R1-1)))"
               " (wiring (wire (qarc F.Cu 250 0 0 10 10 5 5)(net A)) (junk) (via V 1 2) (via V 3 4 (net A))))")
        ses = "(session s (routes (resolution um 10) (network_out (net A (wire (path F.Cu 2500 0 0 0 0))))))"
        c = sc.changes(dsn, ses)
        self.assertEqual(c["add"], [])  # a path of no length makes no track
        self.assertEqual(len(c["skipped"]), 1)
        self.assertIn("remove: a wire of net A that is not a path", c["skipped"][0])
        self.assertEqual([(i["kind"], i["net"]) for i in c["remove"]], [("via", "A")])  # the via of no net stays

    def test_trimmed_polyline_keeps_surviving_segments_and_preserves_ses_orientation(self):
        # Regression (Step S8 ipc_headless_check on pic_programmer Q1 move):
        # 1) When --drop-dangling trims 1 segment off a 3-segment DSN polyline, surviving segments
        #    must cancel between add and remove so unchanged tracks keep their UUIDs and orientation.
        # 2) Newly added .ses wires with end < start in DSN coords keep their .ses (start, end)
        #    order (matching KiCad ImportSpecctraSES), while non-path session wires are still skipped.
        dsn = (
            '(pcb x (resolution um 10) (network (net "Net-(Q1-B)" (pins Q1-2 R8-2)) (net C (pins R1-1)))\n'
            ' (wiring\n'
            '  (wire (path F.Cu 500 147320 -69215 147320 -70485 145256 -72548.8 145256 -86677.5)(net "Net-(Q1-B)"))\n'
            ' ))'
        )
        ses = (
            '(session s (routes (resolution um 10) (network_out\n'
            '  (net "Net-(Q1-B)"\n'
            '    (wire (path F.Cu 5000 1473200 -704850 1452560 -725488 1452560 -866775))\n'
            '  )\n'
            '  (net C\n'
            '    (wire (path F.Cu 2500 30000 -10000 10000 -20000))\n'
            '    (wire (qarc F.Cu 2500 0 0 100 100 50 50))\n'
            '  )\n'
            ')))'
        )
        c = sc.changes(dsn, ses)
        # Only the 1 dangling segment of Net-(Q1-B) is removed; the 2 surviving segments stay untouched.
        self.assertEqual(c["kept"], 2)
        self.assertEqual(c["remove"], [{
            "kind": "track", "net": "Net-(Q1-B)", "layer": "F.Cu", "width": 500000,
            "start": [147320000, 70485000], "end": [147320000, 69215000],
        }])
        # Net C's added wire keeps its original .ses direction (start 30mm -> end 10mm), not reversed.
        self.assertEqual(c["add"], [{
            "kind": "track", "net": "C", "layer": "F.Cu", "width": 250000,
            "start": [3000000, 1000000], "end": [1000000, 2000000],
        }])
        self.assertEqual(len(c["skipped"]), 1)
        self.assertIn("add: a wire of net C that is not a path", c["skipped"][0])

    def test_resolutions_must_agree(self):
        with self.assertRaises(ValueError):
            sc.changes("(resolution um 10)", "(resolution um 100)")

    def test_main(self):
        with tempfile.TemporaryDirectory() as d:
            dsn, ses = os.path.join(d, "x.dsn"), os.path.join(d, "x.ses")
            with open(dsn, "w") as f:
                f.write(DSN)
            with open(ses, "w") as f:
                f.write(SES)
            out = io.StringIO()
            with redirect_stdout(out):
                self.assertEqual(sc.main([dsn, ses]), 0)
            self.assertEqual(json.loads(out.getvalue())["kept"], 2)
            with open(ses, "w") as f:
                f.write("(session)")
            err = io.StringIO()
            with redirect_stderr(err):
                self.assertEqual(sc.main([dsn, ses]), 1)
                self.assertEqual(sc.main([dsn]), 64)
            self.assertIn("error: no (resolution", err.getvalue())


# Synthetic stand-in for hyperroute: repeats the DSN's wiring in the session, adds one track
# to net B, writes a report and two progress lines. FAKE_EXIT sets its exit status; a cancel
# file that exists makes it report a cancelled run.
FAKE_ROUTER = r'''
import json, os, re, sys
a = sys.argv[1:]
opt = {a[i]: a[i + 1] for i in range(len(a) - 1) if a[i].startswith("--")}
with open(os.path.join(os.path.dirname(opt["--output"]), "argv.json"), "w") as f:
    json.dump(a, f)
code = int(os.environ.get("FAKE_EXIT", "0"))
sys.stderr.write("note: starting\n")
sys.stderr.write(json.dumps({"progress": "static", "seconds": 0.0}) + "\n")
sys.stderr.write(json.dumps({"progress": "negotiate", "pass": 2, "nets_in_conflict": 3, "seconds": 0.1}) + "\n")
sys.stderr.flush()
if code not in (0, 2):
    sys.stderr.write("fake router: broken\n")
    sys.exit(code)
text = open(opt["--input"]).read()
wires = re.findall(r"\(wire (\(path [^)]*\))\(net (\S+)\)", text)
nets = {}
for path, net in wires:
    parts = path[1:-1].split()
    scaled = [parts[0], parts[1]] + [str(round(float(v) * 10)) for v in parts[2:]]
    nets.setdefault(net, []).append("(wire (" + " ".join(scaled) + "))")
nets.setdefault("B", []).append("(wire (path F.Cu 2000  0 0  1000 0))")
body = "".join("(net %s %s)" % (n, " ".join(w)) for n, w in nets.items())
with open(opt["--output"], "w") as f:
    f.write("(session s (routes (resolution um 10) (network_out %s)))" % body)
notes = ["cancelled: routing stopped early"] if os.path.exists(opt.get("--cancel-file", "")) else []
report = {"connections": 2, "connections_routed": 2 - (code == 2), "nets_complete": 1, "nets_to_route": 1,
          "seconds": 0.1, "notes": notes, "existing_violations": [],
          "unrouted_details": ([{"net": "B", "missing": 1, "reasons": ["no room left by other nets' routing"],
                                 "explain": [{"pad": "U1-2", "kind": "blocked by other nets", "stage": "negotiation",
                                              "x_mm": 1.5, "y_mm": -2.5,
                                              "blockers": [{"net": "A", "cells": 4, "reverse_cells": 1},
                                                           {"net": "C", "cells": 0, "reverse_cells": 0}]}]},
                                {"net": "D", "missing": 1, "reasons": ["time limit reached"]}]
                               if "--explain-unrouted" in a and not os.environ.get("FAKE_COMPLETE") else [])}
with open(opt["--report"], "w") as f:
    json.dump(report, f)
sys.exit(2 if notes else code)
'''
SIMPLE_DSN = "(pcb x\n  (resolution um 10)\n  (wiring\n    (wire (path F.Cu 250  1 2  3 4)(net A)(type route))\n  )\n)\n"


def fake_router(folder):
    path = os.path.join(folder, "fake_router.py")
    with open(path, "w") as f:
        f.write(FAKE_ROUTER)
    return path


class RunRouter(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = self.tmp.name
        self.dsn = os.path.join(self.d, "x.dsn")
        with open(self.dsn, "w") as f:
            f.write(SIMPLE_DSN)
        self.cmd = [sys.executable, fake_router(self.d), "--input", self.dsn, "--output", os.path.join(self.d, "x.ses"),
                    "--report", os.path.join(self.d, "x.json")]

    def tearDown(self):
        self.tmp.cleanup()

    def test_blocking(self):
        seen = []
        code, err = rt.run_router(self.cmd, seen.append)
        self.assertEqual(code, 0)
        self.assertEqual(err, "note: starting\n")
        self.assertEqual([p["progress"] for p in seen], ["static", "negotiate"])
        self.assertEqual(rt.run_router(self.cmd)[0], 0)  # no listener is fine

    def test_with_a_tick_between_lines(self):
        seen, ticks = [], []
        code, err = rt.run_router(self.cmd, seen.append, tick=lambda: ticks.append(len(seen)), poll_s=0)
        self.assertEqual(code, 0)
        self.assertEqual(err, "note: starting\n")
        self.assertEqual([p.get("pass") for p in seen], [None, 2])
        self.assertGreaterEqual(len(ticks), 1)
        self.assertEqual(ticks[-1], 2)  # the last tick comes after the last line

    def test_a_failing_listener_stops_the_router_and_is_raised(self):
        def tick():
            raise KeyError("window gone")
        with self.assertRaises(KeyError):
            rt.run_router(self.cmd, None, tick=tick, poll_s=0)

    def test_tick_with_a_poll_interval_and_a_failing_router(self):
        with mock.patch.dict(os.environ, {"FAKE_EXIT": "5"}):
            code, err = rt.run_router(self.cmd, None, tick=lambda: None, poll_s=0.01)
        self.assertEqual(code, 5)
        self.assertIn("fake router: broken", err)


    def test_stderr_is_utf8_whatever_the_locale_and_a_bad_byte_does_not_hang(self):
        # Review of #31: a decode error in the reader thread lost the end marker, and the loop
        # ticked for ever.
        script = os.path.join(self.d, "bytes.py")
        with open(script, "w") as f:
            f.write("import sys\nsys.stderr.buffer.write('net \u00b5V\\n'.encode() + b'bad \\xff\\n')\n")
        for tick in (None, lambda: None):
            code, err = rt.run_router([sys.executable, script], None, tick=tick, poll_s=0.01)
            self.assertEqual(code, 0)
            self.assertEqual(err, "net \u00b5V\nbad \ufffd\n")

        class Broken:
            def __iter__(self):
                raise OSError("pipe gone")

            def close(self):
                pass
        real = subprocess.Popen

        def popen(*a, **kw):
            p = real(*a, **kw)
            p.stderr.close()
            p.stderr = Broken()
            return p
        with mock.patch.object(subprocess, "Popen", popen), mock.patch("threading.excepthook"):
            code, err = rt.run_router(self.cmd, None, tick=lambda: None, poll_s=0.01)
        self.assertEqual(err, "")  # the end still arrives: no hang (the router's own exit is whatever it is)


class Bridge(unittest.TestCase):
    def test_usage(self):
        with redirect_stderr(io.StringIO()):
            self.assertEqual(hr_bridge.main([]), 64)
            self.assertEqual(hr_bridge.main(["import", "a", "b"]), 64)

    def test_explicit_legacy_export_requires_pcbnew(self):
        with mock.patch.dict(os.environ, {"KR_NO_SWIG": "0"}), mock.patch.dict(sys.modules, {"pcbnew": None}), \
                redirect_stderr(io.StringIO()) as err:
            self.assertEqual(hr_bridge.main(["export", "a", "b"]), hr_bridge.NO_PCBNEW)
        self.assertIn("no pcbnew in", err.getvalue())

    def test_export_without_pcbnew(self):
        with tempfile.TemporaryDirectory() as d, mock.patch.dict(sys.modules, {"pcbnew": None}):
            path = os.path.join(d, "board.kicad_pcb")
            with open(path, "w", encoding="utf-8") as f:
                f.write('(kicad_pcb (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) '
                        '(gr_rect (start 0 0) (end 20 20) (layer "Edge.Cuts")))')
            with redirect_stdout(io.StringIO()) as out:
                self.assertEqual(hr_bridge.main(["export", path, path + ".dsn"]), 0)
            self.assertEqual(json.loads(out.getvalue()), {"pour_nets": []})
            with open(path + ".dsn", encoding="utf-8") as f:
                self.assertIn("(boundary", f.read())

    def test_explicit_swig_free_export_skips_the_legacy_interpreter_probe(self):
        out = io.StringIO()
        with mock.patch.dict(os.environ, {"KR_NO_SWIG": "1"}), mock.patch.dict(sys.modules, {"pcbnew": None}), \
                mock.patch.object(rt, "export_for_routing", return_value=["GND"]) as export, redirect_stdout(out):
            self.assertEqual(hr_bridge.main(["export", "board.kicad_pcb", "board.dsn"]), 0)
        export.assert_called_once_with("board.kicad_pcb", "board.dsn", keep_pours=True)
        self.assertEqual(json.loads(out.getvalue()), {"pour_nets": ["GND"]})

    def test_swig_free_preview_and_unsupported_export_report_the_cause(self):
        err = io.StringIO()
        with mock.patch.dict(os.environ, {"KR_NO_SWIG": "1"}), redirect_stderr(err):
            self.assertEqual(hr_bridge.main(["preview", "board", "changes", "dir"]), 1)
            self.assertIn("preview failed:", err.getvalue())
            with mock.patch.object(rt, "export_for_routing", side_effect=ValueError("unsupported board version")):
                self.assertEqual(hr_bridge.main(["export", "board", "dsn"]), 1)
            self.assertIn("export failed: unsupported board version", err.getvalue())

    def test_export_prints_the_pour_nets(self):
        out = io.StringIO()
        with mock.patch.object(rt, "export_for_routing", return_value=["GND"]) as export, redirect_stdout(out):
            self.assertEqual(hr_bridge.main(["export", "b.kicad_pcb", "b.dsn"]), 0)
        export.assert_called_once_with("b.kicad_pcb", "b.dsn", keep_pours=True)
        self.assertEqual(json.loads(out.getvalue()), {"pour_nets": ["GND"]})

    def test_a_failed_export_is_reported(self):
        err = io.StringIO()
        with mock.patch.object(rt, "export_for_routing", side_effect=SystemExit("ExportSpecctraDSN failed")), \
                redirect_stderr(err):
            self.assertEqual(hr_bridge.main(["export", "b.kicad_pcb", "b.dsn"]), 1)
        self.assertIn("export failed: ExportSpecctraDSN failed", err.getvalue())

    def test_tools_path(self):
        self.assertTrue(os.path.exists(os.path.join(hr_bridge.tools_path(), "kicad_roundtrip.py")))
        with tempfile.TemporaryDirectory() as d:
            self.assertIsNone(hr_bridge.tools_path(d))
            open(os.path.join(d, "kicad_roundtrip.py"), "w").close()
            self.assertEqual(hr_bridge.tools_path(d), os.path.abspath(d))
            err = io.StringIO()
            with mock.patch.object(hr_bridge, "tools_path", return_value=None), redirect_stderr(err):
                self.assertEqual(hr_bridge.main(["export", "a", "b"]), 1)
            self.assertIn("kicad_roundtrip.py was not found", err.getvalue())


class Done:
    def __init__(self, returncode=0, stdout="", stderr=""):
        self.returncode, self.stdout, self.stderr = returncode, stdout, stderr


class Interpreters(unittest.TestCase):
    def test_candidates_by_platform(self):
        c = hr_core.python_candidates({"HYPERROUTE_KICAD_PYTHON": "/mine"}, None, "linux", "/venv/bin/python",
                                      "/usr/bin/python3.12")
        self.assertEqual(c, ["/mine", "/usr/bin/python3.12", "/venv/bin/python", "/usr/bin/python3"])
        c = hr_core.python_candidates({}, os.path.join("opt", "kicad", "kicad-cli"), "linux", "/v/python", "")
        self.assertEqual(c, ["/v/python", os.path.join("opt", "kicad", "python3"), "/usr/bin/python3"])
        c = hr_core.python_candidates({"ProgramFiles": "D:\\Apps"}, os.path.join("K", "bin", "kicad-cli.exe"), "win32",
                                      "C:\\venv\\python.exe", "C:\\venv\\python.exe")
        self.assertEqual(c[0], "C:\\venv\\python.exe")  # once, though it is both
        self.assertEqual(c[1], os.path.join("K", "bin", "python.exe"))
        self.assertEqual(len(c), 4)
        self.assertTrue(c[2].startswith("D:\\Apps") and "10.0" in c[2] and c[2].endswith("python.exe"))
        self.assertIn("9.0", c[3])
        self.assertIn("Program Files", hr_core.python_candidates({}, None, "win32", "p", "")[1])
        c = hr_core.python_candidates({}, os.path.join("K.app", "Contents", "MacOS", "kicad-cli"), "darwin", "/v/python", "")
        self.assertEqual(c[1], os.path.join("K.app", "Contents", "Frameworks", "Python.framework", "Versions", "Current",
                                            "bin", "python3"))
        self.assertEqual(len(c), 3)
        self.assertTrue(c[2].startswith("/Applications/KiCad/KiCad.app/"))
        self.assertIn(sys.executable, hr_core.python_candidates({}))

    def test_export_takes_the_first_interpreter_with_pcbnew(self):
        calls = []

        def runner(cmd, **kw):
            calls.append(cmd[0])
            if cmd[0] == "gone":
                raise OSError("not found")
            if cmd[0] == "venv":
                return Done(hr_bridge.NO_PCBNEW, "", "no pcbnew")
            return Done(0, 'a warning line\n{"pour_nets": ["GND"]}\n')
        self.assertEqual(hr_core.export_dsn("b", "d", ["gone", "venv", "base", "never"], runner), (["GND"], "base"))
        self.assertEqual(calls, ["gone", "venv", "base"])

    def test_export_uses_hidden_runner(self):
        with mock.patch.object(hr_core.rt, "run_hidden", return_value=Done(0, '{"pour_nets": []}')) as run:
            self.assertEqual(hr_core.export_dsn("b", "d", ["py"], bridge="bridge.py"), ([], "py"))
        run.assert_called_once_with(["py", "bridge.py", "export", "b", "d"], capture_output=True, text=True, timeout=600)

    def test_export_failures(self):
        with self.assertRaises(hr_core.Problem) as e:
            hr_core.export_dsn("b", "d", ["venv"], lambda cmd, **kw: Done(hr_bridge.NO_PCBNEW))
        self.assertIn("venv: no pcbnew module", str(e.exception))
        self.assertIn("HYPERROUTE_KICAD_PYTHON", str(e.exception))
        with self.assertRaises(hr_core.Problem) as e:
            hr_core.export_dsn("b", "d", [], lambda cmd, **kw: Done())
        self.assertIn("nothing", str(e.exception))
        with self.assertRaises(hr_core.Problem) as e:
            hr_core.export_dsn("b", "d", ["base"], lambda cmd, **kw: Done(1, "", "export failed: x"))
        self.assertIn("export failed: x", str(e.exception))
        for stdout in ("", "not json", "[1]", '{"other": 1}'):
            with self.assertRaises(hr_core.Problem) as e:
                hr_core.export_dsn("b", "d", ["base"], lambda cmd, **kw: Done(0, stdout))
            self.assertIn("unexpected", str(e.exception))


class Helpers(unittest.TestCase):
    def test_router_args(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(hr_core.router_args("route_unrouted", set(), set(), d, []), ["--time-limit-s", "300"])
            self.assertEqual(hr_core.router_args("route_unrouted", set(), set(), d, ["--time-limit-s", "5", "-v"]),
                             ["--time-limit-s", "5", "-v"])
            a = hr_core.router_args("route_selected_nets", {"B,1", "A"}, {"R1"}, d, [])
            self.assertEqual(a[0], "--only-nets")
            with open(a[1][1:]) as f:
                self.assertEqual(f.read(), "A\nB,1\n")
            self.assertNotIn("--drop-dangling", a)
            a = hr_core.router_args("reroute_selected_parts", {"A"}, {"R2", "C1"}, d, [])
            self.assertEqual((a[0], a[2]), ("--only-parts", "--drop-dangling"))
            with open(a[1][1:]) as f:
                self.assertEqual(f.read(), "C1\nR2\n")
            self.assertEqual(hr_core.router_args("explain_unrouted", set(), set(), d, [])[0], "--explain-unrouted")

    def test_progress_text(self):
        self.assertEqual(hr_core.progress_text({"progress": "negotiate", "pass": 3, "nets_in_conflict": 7}),
                         "Negotiation pass 3: 7 nets in conflict")
        self.assertEqual(hr_core.progress_text({"progress": "endgame"}), "Phase: endgame")

    def test_explain_rows(self):
        report = {"unrouted_details": [
            {"net": "B", "missing": 1, "reasons": ["r"], "explain": [
                {"pad": "U1-2", "kind": "blocked by other nets", "stage": "negotiation", "x_mm": 1.5, "y_mm": -2.5,
                 "blockers": [{"net": "A", "cells": 4, "reverse_cells": 1}, {"net": "C", "cells": 0}]}]},
            {"net": "D", "missing": 2, "reasons": ["time limit reached", "x"]}]}
        locator = hr_core.connections
        rows = [locator.table_row(row) for row in locator.parse_report(report)]
        self.assertEqual(rows[0], ("B", "U1-2", "?", "blocked by other nets", "unknown",
                                   "A (4; 1 of its own), C (0)", "1.500, 2.500", "negotiation", "Proof scope unknown"))
        self.assertEqual(rows[1:], [("D", "?", "?", "unknown", "unknown", "", "",
                                     "time limit reached; x", "Proof scope unknown")] * 2)

    def test_result_text(self):
        report = {"connections": 2, "connections_routed": 2, "nets_complete": 1, "nets_to_route": 1, "seconds": 1}
        text = hr_core.result_text(report, 3, 1, [], True)
        self.assertIn("Added 3 tracks and vias, removed 1.", text)
        self.assertIn("Press B to refill", text)
        self.assertIn("One Undo takes all of it back.", text)
        self.assertNotIn("Notes:", text)
        text = hr_core.result_text(dict(report, existing_violations=[1, 2]), 0, 0, ["n%d" % i for i in range(12)], True)
        self.assertNotIn("Press B", text)  # nothing changed: nothing to refill
        self.assertNotIn("Undo", text)  # and no undo step (review of #31): an Undo would take the user's edit
        self.assertIn("2 existing tracks break a clearance rule", text)
        self.assertIn("  n9", text)
        self.assertNotIn("  n10", text)
        self.assertIn("... and 2 more", text)
        self.assertNotIn("Press B", hr_core.result_text(report, 3, 0, [], False))

    def test_bring_rules(self):
        with tempfile.TemporaryDirectory() as d:
            src, dst = os.path.join(d, "a", "b.kicad_pcb"), os.path.join(d, "w", "b.kicad_pcb")
            os.makedirs(os.path.dirname(src))
            os.makedirs(os.path.dirname(dst))
            for ext, text in ((".kicad_dru", "rules"), (".kicad_pro", "saved project")):
                with open(os.path.splitext(src)[0] + ext, "w") as f:
                    f.write(text)
            with open(os.path.splitext(dst)[0] + ".kicad_pro", "w") as f:
                f.write("live project")
            hr_core.bring_rules(None, dst)  # a board never saved has none to bring
            hr_core.bring_rules(src, dst)
            with open(os.path.splitext(dst)[0] + ".kicad_dru") as f:
                self.assertEqual(f.read(), "rules")
            with open(os.path.splitext(dst)[0] + ".kicad_pro") as f:
                self.assertEqual(f.read(), "live project")  # the copy KiCad just wrote wins
            os.remove(os.path.splitext(dst)[0] + ".kicad_pro")
            hr_core.bring_rules(src, dst)
            with open(os.path.splitext(dst)[0] + ".kicad_pro") as f:
                self.assertEqual(f.read(), "saved project")


class FakeProgress:
    def __init__(self, ui):
        self.ui = ui

    def update(self, text):
        self.ui.events.append(("progress", text))
        return not self.ui.cancel_on or self.ui.cancel_on not in text

    def pump(self):
        return True

    def close(self):
        self.ui.events.append(("closed",))


class FakeUi:
    def __init__(self, cancel_on=None, select=None):
        self.events, self.cancel_on, self.select = [], cancel_on, select

    def info(self, text):
        self.events.append(("info", text))

    def error(self, text):
        self.events.append(("error", text))

    def progress(self, title):
        self.events.append(("open", title))
        return FakeProgress(self)

    def table(self, title, columns, rows, on_select):
        self.events.append(("table", title, columns, rows))
        if self.select is not None:
            on_select(self.select)

    def of(self, kind):
        return [e for e in self.events if e[0] == kind]


class FakeLive:
    """Stands in for hr_kicad.LiveBoard: a board file is "saved" by writing the DSN beside it."""

    def __init__(self, selection=(set(), set()), saved="/proj/demo.kicad_pcb", fail_apply=False, prints=None):
        self._selection, self.saved, self.fail_apply = selection, saved, fail_apply
        self.prints = list(prints or [])  # fingerprint() answers in turn; then "same" for ever
        self.calls = []

    def fingerprint(self):
        self.fingerprints = getattr(self, "fingerprints", 0) + 1
        return self.prints.pop(0) if self.prints else "same"

    def path(self):
        return self.saved

    def selection(self):
        return self._selection

    def save_copy(self, path):
        self.calls.append(("save_copy", os.path.basename(path)))
        with open(path, "w") as f:
            f.write('(kicad_pcb (version 20260206) (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) '
                    '(footprint "U" (layer "F.Cu") (at 1 2) '
                    '(property "Reference" "U1") (pad "2" smd rect (at 0 0) (size 1 1) '
                    '(layers "F.Cu") (net "B") (uuid "p2"))))')

    def kicad_binary(self, name):
        return None

    def has_pours(self):
        return True

    def plan(self, changes):
        self.calls.append(("plan", changes))
        return list(changes["add"]), list(changes["remove"]), ["a note"]

    def apply(self, create, remove, message):
        if self.fail_apply:
            raise RuntimeError("KiCad is busy")
        self.calls.append(("apply", len(create), len(remove), message))
        return len(create), len(remove)

    def focus_connection(self, ids, target):
        self.calls.append(("focus", ids, target))


class Flow(unittest.TestCase):
    """hr_core.run with the stand-in board, router and exporter (all synthetic)."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.d = self.tmp.name
        self.work = os.path.join(self.d, "work")
        os.makedirs(self.work)
        self.router = fake_router(self.d)
        real = rt.router_command

        def command(router, *args, **kw):
            kind, argv = real(router, *args, **kw)
            return kind, [sys.executable, self.router] + argv[1:]
        for patch in (mock.patch.object(rt, "find_router", return_value="/bin/hyperroute"),
                      mock.patch.object(rt, "router_command", command)):
            patch.start()
            self.addCleanup(patch.stop)
        self.addCleanup(self.tmp.cleanup)

    def export(self, cmd, **kw):
        """Stands in for hr_bridge.py: writes the DSN the plugin asked for."""
        with open(cmd[4], "w") as f:
            f.write(SIMPLE_DSN)
        return Done(0, '{"pour_nets": ["GND"]}\n')

    def run_action(self, action, live, ui, env=None):
        return hr_core.run(action, live, ui, env or {}, self.work, runner=self.export, poll_s=0)

    def argv(self):
        with open(os.path.join(self.work, "argv.json")) as f:
            return json.load(f)

    def test_action_exports_with_hidden_runner_by_default(self):
        with mock.patch.object(hr_core, "_run_cancellable_export",
                               side_effect=lambda cmd, event, **kw: self.export(cmd)) as export:
            code = hr_core.run("route_unrouted", FakeLive(), FakeUi(), {}, self.work, poll_s=0)
        self.assertEqual(code, 0)
        export.assert_called_once()
        self.assertEqual(export.call_args.args[0][2], "export")

    def test_route_unrouted_applies_the_difference_as_one_commit(self):
        live, ui = FakeLive(), FakeUi()
        self.assertEqual(self.run_action("route_unrouted", live, ui), 0)
        self.assertEqual(live.calls[0], ("save_copy", "demo.kicad_pcb"))
        plan = [c for c in live.calls if c[0] == "plan"][0][1]
        self.assertEqual(plan["kept"], 1)
        self.assertEqual([(i["net"], i["start"], i["end"]) for i in plan["add"]], [("B", [0, 0], [100000, 0])])
        self.assertEqual([c for c in live.calls if c[0] == "apply"], [("apply", 1, 0, "HyperRoute: Route unrouted")])
        argv = self.argv()
        self.assertEqual(argv[argv.index("--skip-net") + 1], "GND")
        self.assertEqual(argv[argv.index("--time-limit-s") + 1], "300")
        self.assertIn("--progress", argv)
        self.assertNotIn("--only-nets", argv)
        texts = [e[1] for e in ui.of("progress")]
        self.assertIn("Phase: static", texts)
        self.assertIn("Negotiation pass 2: 3 nets in conflict", texts)
        info = ui.of("info")[0][1]
        self.assertIn("Routed 2 of 2 connections", info)
        self.assertIn("Added 1 tracks and vias, removed 0.", info)
        self.assertIn("a note", info)
        self.assertEqual(ui.events[-2], ("closed",))  # the progress window closes before the result
        self.assertEqual(ui.of("error"), [])

    def test_selected_nets_and_extra_arguments(self):
        live, ui = FakeLive(({"N1", "N2"}, set())), FakeUi()
        self.assertEqual(self.run_action("route_selected_nets", live, ui, {"HYPERROUTE_ARGS": "--time-limit-s 7 -v"}), 0)
        argv = self.argv()
        with open(argv[argv.index("--only-nets") + 1][1:]) as f:
            self.assertEqual(f.read(), "N1\nN2\n")
        self.assertEqual(argv.count("--time-limit-s"), 1)
        self.assertEqual(argv[argv.index("--time-limit-s") + 1], "7")
        self.assertIn("-v", argv)

    def test_reroute_selected_parts(self):
        live, ui = FakeLive(({"N1"}, {"Q1"})), FakeUi()
        self.assertEqual(self.run_action("reroute_selected_parts", live, ui), 0)
        argv = self.argv()
        with open(argv[argv.index("--only-parts") + 1][1:]) as f:
            self.assertEqual(f.read(), "Q1\n")
        self.assertIn("--drop-dangling", argv)
        self.assertEqual(live.calls[-1], ("apply", 1, 0, "HyperRoute: Re-route selected parts"))

    def test_nothing_selected(self):
        for action, text in (("route_selected_nets", "Select pads, tracks or parts first"),
                             ("reroute_selected_parts", "Select the parts you moved first")):
            live = FakeLive()
            with self.assertRaises(hr_core.Problem) as e:
                self.run_action(action, live, FakeUi())
            self.assertIn(text, str(e.exception))
            self.assertEqual(live.calls, [])  # nothing was saved, exported or routed

    def test_cancel_keeps_what_is_routed(self):
        live, ui = FakeLive(), FakeUi(cancel_on="Routing")  # cancelled as the router starts
        self.assertEqual(self.run_action("route_unrouted", live, ui), 2)
        self.assertIn("--cancel-file", self.argv())
        self.assertEqual([c[:3] for c in live.calls if c[0] == "apply"], [("apply", 1, 0)])
        self.assertIn("cancelled: routing stopped early", ui.of("info")[0][1])

    def test_a_cancel_left_by_an_earlier_run_does_not_cancel_this_one(self):
        open(os.path.join(self.work, "cancel"), "w").close()
        with open(os.path.join(self.work, "demo.ses"), "w") as f:
            f.write("stale")
        ui = FakeUi()
        self.assertEqual(self.run_action("route_unrouted", FakeLive(), ui), 0)
        self.assertNotIn("cancelled", ui.of("info")[0][1])

    def test_cancel_before_routing_changes_nothing(self):
        live = FakeLive()
        with self.assertRaises(hr_core.Problem) as e:
            self.run_action("route_unrouted", live, FakeUi(cancel_on="Exporting"))
        self.assertIn("nothing was changed", str(e.exception))
        self.assertEqual([c[0] for c in live.calls], ["save_copy"])
        self.assertFalse(os.path.exists(os.path.join(self.work, "argv.json")))  # the router never ran

    def test_cancel_during_routing_writes_the_cancel_file(self):
        live, ui = FakeLive(), FakeUi(cancel_on="Negotiation")
        self.run_action("route_unrouted", live, ui)
        self.assertTrue(os.path.exists(os.path.join(self.work, "cancel")))

    def test_explain_shows_a_table_and_changes_nothing(self):
        live, ui = FakeLive(), FakeUi(select=0)
        self.assertEqual(self.run_action("explain_unrouted", live, ui), 0)
        self.assertIn("--explain-unrouted", self.argv())
        table = ui.of("table")[0]
        self.assertIn("nothing was changed", table[1])
        self.assertEqual(table[2], hr_core.EXPLAIN_COLUMNS)
        self.assertEqual(table[3][0][:2], ("B", "U1-2"))
        self.assertEqual(len(table[3]), 2)
        self.assertEqual([c for c in live.calls if c[0] in ("plan", "apply")], [])
        self.assertEqual(live.calls[-1][:2], ("focus", ("p2",)))
        self.assertEqual(live.calls[-1][2]["center_mm"], {"x_mm": 1.25, "y_mm": 2.25})
        self.assertEqual(ui.events[-2], ("closed",))

    def test_explain_with_nothing_unrouted(self):
        ui = FakeUi()
        with mock.patch.dict(os.environ, {"FAKE_COMPLETE": "1"}):
            self.run_action("explain_unrouted", FakeLive(), ui)
        self.assertIn("Nothing would be left unrouted.", ui.of("info")[0][1])
        self.assertEqual(ui.of("table"), [])

    def test_a_failing_router_changes_nothing(self):
        live, ui = FakeLive(), FakeUi()
        with mock.patch.dict(os.environ, {"FAKE_EXIT": "1"}), self.assertRaises(hr_core.Problem) as e:
            self.run_action("route_unrouted", live, ui)
        self.assertIn("hyperroute exited with code 1", str(e.exception))
        self.assertIn("fake router: broken", str(e.exception))
        self.assertEqual([c for c in live.calls if c[0] in ("plan", "apply")], [])
        self.assertEqual(ui.events[-1], ("closed",))  # the progress window never stays open

    def test_a_failing_commit_is_reported(self):
        with self.assertRaises(hr_core.Problem) as e:
            self.run_action("route_unrouted", FakeLive(fail_apply=True), FakeUi())
        self.assertIn("it is unchanged", str(e.exception))
        self.assertIn("RuntimeError: KiCad is busy", str(e.exception))

    def test_a_rollback_kicad_did_not_confirm_is_said(self):
        # Review of #31: "it is unchanged" only when the commit was dropped, or nothing was done.
        class Half(FakeLive):
            def apply(self, create, remove, message):
                e = RuntimeError("KiCad refused")
                e.rollback_error = RuntimeError("no commit")
                raise e
        with self.assertRaises(hr_core.Problem) as e:
            self.run_action("route_unrouted", Half(), FakeUi())
        text = str(e.exception)
        self.assertNotIn("it is unchanged", text)
        self.assertIn("did not confirm that what was already changed was taken back", text)
        self.assertIn("RuntimeError: KiCad refused", text)
        self.assertIn("While taking it back: RuntimeError: no commit", text)

    def test_the_working_folder_may_not_be_the_boards_own(self):
        # Review of #31: the copy would be the user's own file.
        board_dir = os.path.join(self.d, "proj")
        os.makedirs(board_dir)
        mine = os.path.join(board_dir, "demo.dsn")
        with open(mine, "w") as f:
            f.write("mine")
        for alias in (board_dir, os.path.join(board_dir, "sub", ".."), board_dir + os.sep):
            live = FakeLive(saved=os.path.join(board_dir, "demo.kicad_pcb"))
            with self.assertRaises(hr_core.Problem) as e:
                hr_core.run("route_unrouted", live, FakeUi(), {}, alias, runner=self.export, poll_s=0)
            self.assertIn("is the board's own folder", str(e.exception))
            self.assertEqual(live.calls, [])  # nothing saved
        with open(mine) as f:
            self.assertEqual(f.read(), "mine")  # and nothing of the user's removed

    def test_a_board_changed_while_routing_is_left_alone(self):
        # Review of #31: the result was routed on the saved copy; if the user edited the board in
        # KiCad meanwhile, it must not be applied to the board as it now is.
        live, ui = FakeLive(prints=["before", "after"]), FakeUi()
        with self.assertRaises(hr_core.Problem) as e:
            self.run_action("route_unrouted", live, ui)
        self.assertIn("was changed in KiCad while HyperRoute was routing", str(e.exception))
        self.assertEqual([c for c in live.calls if c[0] in ("plan", "apply")], [])
        self.assertEqual(live.fingerprints, 2)  # before the copy was saved, and before applying
        self.assertEqual(ui.events[-1], ("closed",))
        live = FakeLive(prints=["same", "same"])
        self.assertEqual(self.run_action("route_unrouted", live, FakeUi()), 0)
        self.assertEqual(len([c for c in live.calls if c[0] == "apply"]), 1)

    def test_a_board_never_saved_and_no_router(self):
        live = FakeLive(saved=None)
        self.assertEqual(self.run_action("route_unrouted", live, FakeUi()), 0)
        self.assertEqual(live.calls[0], ("save_copy", "board.kicad_pcb"))
        with mock.patch.object(rt, "find_router", return_value=None), self.assertRaises(hr_core.Problem) as e:
            self.run_action("route_unrouted", FakeLive(), FakeUi())
        self.assertIn("hyperroute was not found", str(e.exception))


class Main(unittest.TestCase):
    def main(self, action, run=None, **kw):
        ui = FakeUi()
        kw.setdefault("connect", lambda: "kicad")
        kw.setdefault("make_live", lambda kicad: FakeLive())
        with mock.patch.object(hr_core, "run", run or (lambda *a, **k: 0)):
            code = hr_core.main(action, env=kw.pop("env", {}), make_ui=lambda env: ui, **kw)
        return code, ui

    def test_copilot_uses_live_board_without_starting_a_route(self):
        live, route = FakeLive(), mock.Mock()
        with mock.patch("ai_copilot.show_copilot") as show:
            self.assertEqual(self.main("open_copilot", route, make_live=lambda _: live)[0], 0)
            show.assert_called_once_with(live=live)
            show.side_effect = RuntimeError("wxPython unavailable")
            self.assertEqual(self.main("open_copilot", route)[0], 1)
        route.assert_not_called()

    def test_settings_action_opens_the_dialog(self):
        with mock.patch.object(hr_core, "run_with_settings_tabs", return_value=2) as tabs:
            self.assertEqual(self.main("routing_settings")[0], 2)
        tabs.assert_called_once()

    def test_unknown_action(self):
        with redirect_stderr(io.StringIO()):
            self.assertEqual(hr_core.main("route_everything", env={}), 64)

    def test_passes_the_exit_code_and_removes_the_working_folder(self):
        seen = []

        def run(action, live, ui, env, workdir):
            seen.append(workdir)
            self.assertTrue(os.path.isdir(workdir))
            return 2
        self.assertEqual(self.main("route_unrouted", run)[0], 2)
        self.assertFalse(os.path.exists(seen[0]))
        self.main("route_unrouted", run, env={"HYPERROUTE_KEEP": "1"})
        self.assertTrue(os.path.isdir(seen[1]))
        os.rmdir(seen[1])

    def test_a_working_folder_of_the_callers_is_used_and_kept(self):
        with tempfile.TemporaryDirectory() as d:
            work = os.path.join(d, "w")
            seen = []
            self.main("route_unrouted", lambda action, live, ui, env, workdir: seen.append(workdir) or 0,
                      env={"HYPERROUTE_WORKDIR": work})
            self.assertEqual(seen, [work])
            self.assertTrue(os.path.isdir(work))

    def test_no_kicad(self):
        def connect():
            raise OSError("no socket")
        code, ui = self.main("route_unrouted", connect=connect)
        self.assertEqual(code, 1)
        self.assertIn("Enable KiCad API", ui.of("error")[0][1])
        self.assertIn("OSError: no socket", ui.of("error")[0][1])

    def test_a_problem_is_shown(self):
        def run(*a, **k):
            raise hr_core.Problem("Select the parts you moved first.")
        code, ui = self.main("reroute_selected_parts", run)
        self.assertEqual((code, ui.of("error")), (1, [("error", "Select the parts you moved first.")]))

    def test_an_unexpected_error_keeps_the_working_folder_and_says_where(self):
        seen = []

        def run(action, live, ui, env, workdir):
            seen.append(workdir)
            raise KeyError("pad")
        code, ui = self.main("route_unrouted", run)
        self.assertEqual(code, 1)
        self.assertIn("HyperRoute failed: KeyError", ui.of("error")[0][1])
        self.assertIn(seen[0], ui.of("error")[0][1])
        self.assertTrue(os.path.isdir(seen[0]))
        os.rmdir(seen[0])


class EntryPoints(unittest.TestCase):
    def manifest(self):
        with open(os.path.join(PLUGIN, "plugin.json"), encoding="utf-8") as f:
            return json.load(f)

    def test_every_action_has_a_script_that_names_a_known_action(self):
        m = self.manifest()
        self.assertEqual(m["runtime"], {"type": "python"})
        self.assertEqual(len(m["actions"]), 7)
        copilot = next(a for a in m["actions"] if a["identifier"] == "open-copilot")
        self.assertFalse(copilot["show-button"])
        self.assertEqual(copilot["entrypoint"], "open_copilot.py")
        for a in m["actions"]:
            self.assertEqual(a["scopes"], ["pcb"])
            self.assertEqual(a["identifier"].replace("-", "_") + ".py", a["entrypoint"])
            action = a["entrypoint"][:-3]
            self.assertIn(action, hr_core.ACTIONS)
            with open(os.path.join(PLUGIN, a["entrypoint"]), encoding="utf-8") as f:
                self.assertIn('hr_core.main("%s")' % action, f.read())
            self.assertIn(hr_core.ACTIONS[action], a["name"])
            # KiCad 10.0.8 draws no toolbar button for an action without an icon (seen under Xvfb)
            for key in ("icons-light", "icons-dark"):
                self.assertEqual(a[key], [action + "_24.png", action + "_48.png"])
                for icon in a[key]:
                    with open(os.path.join(PLUGIN, icon), "rb") as f:
                        self.assertEqual(f.read(8), b"\x89PNG\r\n\x1a\n")
        self.assertEqual([a["identifier"] for a in m["actions"] if a["show-button"]],
                         ["route-unrouted", "reroute-selected-parts"])

    def test_requirements(self):
        with open(os.path.join(PLUGIN, "requirements.txt"), encoding="utf-8") as f:
            lines = f.read().split("\n")
        self.assertTrue(lines[0].startswith("kicad-python"))
        # wxPython has no wheel for Linux on PyPI: asking for it there would make KiCad build it
        self.assertTrue(all("linux" in line for line in lines if line.startswith("wxPython")))

    def test_copilot_entry_dispatches_only_its_own_action(self):
        import runpy
        with mock.patch.object(hr_core, "main", return_value=0) as main, mock.patch.object(sys, "path", sys.path[:]):
            with self.assertRaises(SystemExit) as result:
                runpy.run_path(os.path.join(PLUGIN, "open_copilot.py"), run_name="__main__")
        self.assertEqual(result.exception.code, 0)
        main.assert_called_once_with("open_copilot")

    def test_routing_settings_entry_opens_the_settings_action(self):
        import runpy
        with mock.patch.object(hr_core, "main", return_value=2) as main, mock.patch.object(sys, "path", sys.path[:]):
            with self.assertRaises(SystemExit) as result:
                runpy.run_path(os.path.join(PLUGIN, "routing_settings.py"), run_name="__main__")
        self.assertEqual(result.exception.code, 2)
        main.assert_called_once_with("routing_settings")

    def test_an_entry_script_runs_the_action(self):
        # Without KiCad the action ends at "could not reach the board": exit status 1.
        env = dict(os.environ, HYPERROUTE_UI="none", KICAD_API_SOCKET="ipc://" + os.path.join(PLUGIN, "no-such-socket"))
        done = subprocess.run([sys.executable, os.path.join(PLUGIN, "explain_unrouted.py")], capture_output=True,
                              text=True, env=env, timeout=120)
        self.assertEqual(done.returncode, 1, done.stderr)
        self.assertIn("Could not reach the board", done.stdout)

    def test_manifest_fits_kicads_schema(self):
        schema = "/usr/share/kicad/schemas/api.v1.schema.json"
        if os.name == "nt" and os.environ.get("ProgramFiles"):
            schema = os.path.join(os.environ["ProgramFiles"], "KiCad", "10.0", "share", "kicad",
                                  "schemas", "api.v1.schema.json")
        try:
            import jsonschema
        except ImportError:
            jsonschema = None
        if jsonschema is None or not os.path.exists(schema):
            if REQUIRE_LIVE:
                self.fail("KR_REQUIRE_LIVE=1 but KiCad's plugin schema or jsonschema is missing")
            self.skipTest("KiCad's plugin schema or jsonschema is not installed")
        with open(schema, encoding="utf-8") as f:
            jsonschema.validate(self.manifest(), json.load(f))


class Icons(unittest.TestCase):
    def test_the_committed_icons_are_what_the_script_draws(self):
        import plugin_icons as pi
        self.assertEqual(sorted(pi.COLOURS), sorted(hr_core.ACTIONS))
        for name, colour in pi.COLOURS.items():
            for size in pi.SIZES:
                with open(os.path.join(PLUGIN, "%s_%d.png" % (name, size)), "rb") as f:
                    self.assertEqual(pi.read_pixels(f.read()), (size, pi.pixels(size, colour)), name)

    def test_drawing(self):
        import plugin_icons as pi
        rows = pi.pixels(24, (1, 2, 3))
        self.assertEqual(len(rows), 24 * (1 + 24 * 4))
        px = lambda x, y: rows[y * 97 + 1 + x * 4:y * 97 + 5 + x * 4]  # noqa: E731
        self.assertEqual(px(0, 0), bytes((1, 2, 3, 0)))      # a corner: nothing drawn
        self.assertEqual(px(5, 14), bytes((1, 2, 3, 255)))   # on the track
        self.assertEqual(px(5, 18)[3], 0)                    # the pad's hole
        self.assertEqual(px(7, 18)[3], 255)                  # the pad's ring
        with self.assertRaises(ValueError):
            pi.read_pixels(b"GIF89a")
        with tempfile.TemporaryDirectory() as d, redirect_stdout(io.StringIO()) as out:
            self.assertEqual(pi.main([d]), 0)
            self.assertEqual(len(os.listdir(d)), len(pi.COLOURS) * len(pi.SIZES))
            with open(os.path.join(d, "route_unrouted_48.png"), "rb") as f:
                self.assertEqual(pi.read_pixels(f.read())[0], 48)
        self.assertIn("wrote %d icons" % (len(pi.COLOURS) * len(pi.SIZES)), out.getvalue())


class FakeWx:
    """Stands in for the wx module: records what the plugin's windows do."""
    PD_APP_MODAL, PD_CAN_ABORT, PD_ELAPSED_TIME = 1, 2, 4
    OK, ICON_INFORMATION, ICON_ERROR = 1, 2, 4
    DEFAULT_DIALOG_STYLE, RESIZE_BORDER, STAY_ON_TOP = 1, 2, 4
    LC_REPORT, LC_SINGLE_SEL, LIST_AUTOSIZE_USEHEADER = 1, 2, -2
    EVT_LIST_ITEM_SELECTED, EVT_BUTTON = "list-selected", "button"
    VERTICAL, EXPAND, ALL, CLOSE, ID_CLOSE = 1, 2, 4, 8, 99

    def __init__(self, pulses=(True,), cancelled=False, no_display=False):
        self.log, self.pulses, self.cancelled, self.no_display = [], list(pulses), cancelled, no_display
        wx = self

        class ProgressDialog:
            def __init__(self, title, message, maximum, style):
                wx.log.append(("progress", title, style))

            def Pulse(self, text):
                wx.log.append(("pulse", text))
                return (wx.pulses.pop(0) if wx.pulses else True), False

            def WasCancelled(self):
                return wx.cancelled

            def Destroy(self):
                wx.log.append(("destroy",))

        class ListCtrl:
            def __init__(self, parent, style):
                self.rows, self.columns = {}, []

            def InsertColumn(self, i, name):
                self.columns.append(name)

            def InsertItem(self, r, text):
                self.rows[r] = [text]

            def SetItem(self, r, c, text):
                self.rows[r].append(text)

            def SetColumnWidth(self, i, width):
                pass

            def Bind(self, event, handler):
                wx.on_select = handler

        class Dialog:
            def __init__(self, parent, title, size, style):
                wx.log.append(("dialog", title))

            def CreateButtonSizer(self, flags):
                return "buttons"

            def SetSizer(self, sizer):
                pass

            def Bind(self, event, handler, id=None):
                wx.on_close = handler

            def ShowModal(self):
                wx.on_select(types.SimpleNamespace(GetIndex=lambda: 1))
                wx.on_close(None)

            def EndModal(self, code):
                wx.log.append(("end", code))

            def Destroy(self):
                wx.log.append(("destroy",))

        class BoxSizer:
            def __init__(self, orient):
                pass

            def Add(self, *a):
                pass

        self.ProgressDialog, self.ListCtrl, self.Dialog, self.BoxSizer = ProgressDialog, ListCtrl, Dialog, BoxSizer

    def App(self):
        if self.no_display:
            raise self.no_display if isinstance(self.no_display, BaseException) else RuntimeError("no display")
        return "app"

    def MessageBox(self, text, title, style):
        self.log.append(("message", text, title, style))

    def YieldIfNeeded(self):
        self.log.append(("yield",))


class Ui(unittest.TestCase):
    def test_log_ui(self):
        with tempfile.TemporaryDirectory() as d:
            out = io.StringIO()
            ui = hr_ui.LogUi(os.path.join(d, "log.txt"), out)
            ui.info("done")
            ui.error("bad")
            p = ui.progress("t")
            self.assertTrue(p.update("Phase: static"))
            self.assertTrue(p.pump())
            p.close()
            ui.table("T", ("a", "b"), [("1", "2")], lambda i: self.fail("no row can be chosen without a window"))
            want = "done\nerror: bad\nprogress: Phase: static\nT\na | b\n1 | 2\n"
            self.assertEqual(out.getvalue(), want)
            with open(ui.path) as f:
                self.assertEqual(f.read(), want)
            hr_ui.LogUi(os.path.join(d, "no", "such", "folder", "log.txt"), out).info("still printed")
            self.assertTrue(out.getvalue().endswith("still printed\n"))
        self.assertTrue(hr_ui.log_path().endswith(hr_ui.LOG_NAME))

    def test_wx_messages_and_progress(self):
        wx = FakeWx(pulses=[True, False, True])
        ui = hr_ui.WxUi(wx)
        ui.info("fine")
        ui.error("bad")
        self.assertEqual(wx.log, [("message", "fine", "HyperRoute", 3), ("message", "bad", "HyperRoute", 5)])
        p = ui.progress("Routing")
        self.assertTrue(p.update("a"))
        self.assertTrue(p.pump())
        self.assertFalse(p.update("b"))
        self.assertFalse(p.update("c"))  # once cancelled, it stays cancelled
        self.assertFalse(p.pump())
        p.close()
        self.assertEqual(wx.log[-1], ("destroy",))
        wx = FakeWx(cancelled=True)
        self.assertFalse(hr_ui.WxUi(wx).progress("t").pump())

    def test_wx_table_reports_the_chosen_row(self):
        wx = FakeWx()
        wx.Panel, wx.TextCtrl = mock.Mock(), mock.Mock()
        wx.EVT_PAINT, wx.TE_MULTILINE, wx.TE_READONLY = "paint", 1, 2
        chosen = []
        hr_ui.WxUi(wx).table("Unrouted", ("Net", "Pad"), [("A", "U1-1"), ("B", "U1-2")], chosen.append)
        self.assertEqual(chosen, [1])
        wx.TextCtrl.return_value.SetValue.assert_called_once_with("B | U1-2")
        wx.Panel.return_value.Refresh.assert_called_once()
        self.assertEqual(wx.Panel.return_value.Bind.call_args.args[0], wx.EVT_PAINT)
        self.assertEqual([e for e in wx.log if e[0] in ("dialog", "end")], [("dialog", "Unrouted"), ("end", 99)])

    def test_import_wx(self):
        wx = object()
        self.assertIs(hr_ui.import_wx(lambda name: wx, ()), wx)

        def missing(name):
            raise ImportError(name)
        self.assertIsNone(hr_ui.import_wx(missing, ()))
        with tempfile.TemporaryDirectory() as d:
            os.makedirs(os.path.join(d, "wx"))
            path = ["/venv"]
            self.assertIsNone(hr_ui.import_wx(missing, (d, os.path.join(d, "nope")), path))
            self.assertEqual(path, ["/venv"])  # a folder that did not help is taken off again
            calls = []

            def second_time(name):
                calls.append(list(path))
                if len(calls) == 1:
                    raise ImportError(name)
                return wx
            self.assertIs(hr_ui.import_wx(second_time, (d,), path), wx)
            self.assertEqual(path, ["/venv", d])  # after the environment's own folders

    def test_make_ui(self):
        def missing(name):
            raise ImportError(name)
        with mock.patch.object(hr_ui, "log_path", return_value=os.devnull), redirect_stdout(io.StringIO()) as out:
            self.assertIsInstance(hr_ui.make_ui({"HYPERROUTE_UI": "None"}, lambda name: self.fail("not asked")), hr_ui.LogUi)
            self.assertIsInstance(hr_ui.make_ui({}, missing, ()), hr_ui.LogUi)
            self.assertIn("wxPython could not be imported", out.getvalue())
            self.assertIsInstance(hr_ui.make_ui({}, lambda name: FakeWx(no_display=True), ()), hr_ui.LogUi)
            self.assertIn("no window could be opened (no display)", out.getvalue())
            # Review of #31: wx.App can end the process (SystemExit) when GTK cannot start
            self.assertIsInstance(hr_ui.make_ui({}, lambda name: FakeWx(no_display=SystemExit("no GTK")), ()), hr_ui.LogUi)
            self.assertIn("no window could be opened (no GTK)", out.getvalue())
            self.assertIsInstance(hr_ui.make_ui({}, lambda name: FakeWx(), ()), hr_ui.WxUi)


@unittest.skipUnless(HAVE_KIPY or REQUIRE_LIVE, "kicad-python is not installed")
class Adapter(unittest.TestCase):
    """hr_kicad.LiveBoard with kicad-python's real messages and a stand-in connection: what
    KiCad would answer is built here (synthetic), what the plugin sends is recorded."""

    def setUp(self):
        from google.protobuf.any_pb2 import Any
        from kipy.board_types import Net, Track, Via, Zone
        from kipy.geometry import Vector2
        from kipy.proto.board import board_types_pb2 as bt
        from kipy.proto.common.commands import editor_commands_pb2 as ec
        from kipy.proto.common.types import DocumentSpecifier
        self.bt, self.ec, self.Any = bt, ec, Any
        test = self

        def pack(message):
            a = Any()
            a.Pack(message)
            return a

        def footprint(ref, uid, pads):
            """pads: (number, id, net) or (number, id, net, kind), kind "smd" (the default),
            "hole" (a round pad no larger than its hole: a keepout in the export) or "tech"
            (no copper layer)."""
            fp = bt.FootprintInstance()
            fp.id.value = uid
            fp.reference_field.text.text.text = ref
            for number, pid, net, *kind in pads:
                kind = kind[0] if kind else "smd"
                pad = bt.Pad()
                pad.id.value, pad.number, pad.net.name = pid, number, net
                stack = pad.pad_stack
                if kind == "tech":
                    stack.layers.append(bt.BL_F_SilkS)
                else:
                    stack.layers.extend([bt.BL_F_Cu] if kind == "smd" else [bt.BL_F_Cu, bt.BL_B_Cu])
                    for layer in stack.layers:
                        c = stack.copper_layers.add()
                        c.layer = layer
                        c.shape = bt.PSS_CIRCLE if kind == "hole" else bt.PSS_RECTANGLE
                        c.size.x_nm = c.size.y_nm = 1000000
                    if kind == "hole":
                        stack.drill.diameter.x_nm = stack.drill.diameter.y_nm = 1000000
                fp.definition.items.append(pack(pad))
            fp.definition.items.append(pack(bt.BoardText()))
            return fp

        self.footprint = footprint
        self.fps = [footprint("U1", "f1", [("1", "p1", "A"), ("2", "p2", "B"), ("3", "p3", "")]),
                    footprint("J-2", "f2", [("A-1", "p4", "C")])]
        self.selected = []
        self.sent = []
        self.others = []  # what GetItems answers besides footprints, when asked for more kinds

        class Client:
            def send(self, command, response):
                test.sent.append(command)
                r = response()
                if isinstance(command, ec.GetItems):
                    r.items.extend(pack(f) for f in test.fps)
                    if len(command.types) > 1:
                        r.items.extend(pack(m) for m in test.others)
                elif isinstance(command, ec.GetSelection):
                    r.items.extend(pack(m) for m in test.selected)
                return r

        def track(uid, net, layer, start, end, width=250000):
            t = Track()
            t.id.value = uid
            n = Net()
            n.name = net
            t.net = n
            t.layer, t.width = layer, width
            t.start, t.end = Vector2.from_xy(*start), Vector2.from_xy(*end)
            return t

        def via(uid, net, pos):
            v = Via()
            v.id.value = uid
            n = Net()
            n.name = net
            v.net = n
            v.position = Vector2.from_xy(*pos)
            return v

        self.tracks = [track("t1", "B", bt.BL_B_Cu, (1000, -2000), (3000, -4000)),
                       track("t2", "B", bt.BL_F_Cu, (1000, -2000), (3000, -4000)),
                       track("t3", "A", bt.BL_B_Cu, (1000, -2000), (3000, -4000)),
                       track("t4", "B", bt.BL_B_Cu, (3000400, -4000), (1000, -2000300))]
        self.vias = [via("v1", "B", (5000, 5000)), via("v2", "A", (100000, 50000))]
        self.zones = []
        self.log = []
        self.fail_on = None

        class Board:
            name = "demo.kicad_pcb"
            client = Client()
            document = DocumentSpecifier()

            def get_project(self):
                return types.SimpleNamespace(path=test.project_path)

            def save_as(self, path, overwrite, include_project):
                test.log.append(("save_as", path, overwrite, include_project))

            def get_zones(self):
                if test.zones == "broken":
                    raise NotImplementedError("a zone kipy cannot read")
                return test.zones

            def get_enabled_layers(self):
                return [bt.BL_F_Cu, bt.BL_B_Cu, bt.BL_F_SilkS]

            def get_layer_name(self, layer):
                return {bt.BL_F_Cu: "Top_layer", bt.BL_B_Cu: "B.Cu"}[layer]

            def get_nets(self):
                nets = []
                for name in ("A", "B"):
                    n = Net()
                    n.name = name
                    nets.append(n)
                return nets

            def get_tracks(self):
                return test.tracks + [type("ArcTrack", (), {})()]  # an arc is never a candidate

            def get_vias(self):
                return test.vias

            def begin_commit(self):
                test.log.append(("begin",))
                return "commit"

            def remove_items(self, items):
                test.log.append(("remove", [i.id.value for i in items]))

            def create_items(self, items):
                if test.fail_on == "create":
                    raise RuntimeError("KiCad refused")
                test.log.append(("create", [type(i).__name__ for i in items]))

            def push_commit(self, commit, message):
                test.log.append(("push", commit, message))

            def drop_commit(self, commit):
                if test.fail_on == "create" and test.drop_fails:
                    raise RuntimeError("no commit")
                test.log.append(("drop", commit))

            def clear_selection(self):
                test.log.append(("clear",))

        self.project_path = "/proj"
        self.drop_fails = False
        self.Zone = Zone

        class KiCad:
            def get_board(self):
                return Board()

            def get_kicad_binary_path(self, name):
                if name == "broken":
                    raise RuntimeError("x")
                return "" if name == "nothing" else "/usr/bin/" + name
        self.live = hr_kicad.LiveBoard(KiCad())

    def test_path_copy_and_binary(self):
        self.assertEqual(self.live.path(), os.path.join("/proj", "demo.kicad_pcb"))
        self.project_path = ""
        self.assertIsNone(self.live.path())
        self.live.save_copy("/w/demo.kicad_pcb")
        self.assertEqual(self.log, [("save_as", "/w/demo.kicad_pcb", True, True)])
        self.assertEqual(self.live.kicad_binary("kicad-cli"), "/usr/bin/kicad-cli")
        self.assertIsNone(self.live.kicad_binary("nothing"))
        self.assertIsNone(self.live.kicad_binary("broken"))

    def test_pours(self):
        self.assertFalse(self.live.has_pours())
        self.zones = [types.SimpleNamespace(is_rule_area=lambda: True)]
        self.assertFalse(self.live.has_pours())
        self.zones.append(types.SimpleNamespace(is_rule_area=lambda: False))
        self.assertTrue(self.live.has_pours())
        self.zones = "broken"
        self.assertFalse(self.live.has_pours())

    def test_footprints_are_read_once_from_raw_messages(self):
        fps = self.live.footprints()
        self.assertEqual([(f["ref"], f["id"], [p["number"] for p in f["pads"]]) for f in fps],
                         [("U1", "f1", ["1", "2", "3"]), ("J-2", "f2", ["A-1"])])
        self.live.footprints()
        self.assertEqual(len(self.sent), 1)
        self.assertEqual(self.sent[0].header.document, self.live.board.document)

    def test_selection(self):
        bt = self.bt
        self.assertEqual(self.live.selection(), (set(), set()))
        t = bt.Track()
        t.net.name = "N1"
        v = bt.Via()
        v.net.name = "N2"
        z = bt.Zone()
        z.copper_settings.net.name = "GND"
        pad = bt.Pad()
        pad.id.value, pad.net.name = "p4", "C"
        stray = bt.Pad()
        stray.id.value, stray.net.name = "unknown", "D"
        self.selected = [t, v, z, bt.Zone(), pad, stray, self.fps[0], bt.BoardText()]
        nets, refs = self.live.selection()
        self.assertEqual(nets, {"N1", "N2", "GND", "C", "D", "A", "B"})  # U1's unconnected pad adds no net
        self.assertEqual(refs, {"J-2", "U1"})

    UNMAKEABLE = [
        {"kind": "track", "net": "B", "layer": "In1.Cu", "width": 200000, "start": [0, 0], "end": [1, 0]},
        {"kind": "track", "net": "Z", "layer": "B.Cu", "width": 200000, "start": [0, 0], "end": [1, 0]},
        {"kind": "via", "net": "A", "pos": [1, 1], "padstack": "odd", "diameter": 600000, "drill": None, "layers": []},
        {"kind": "via", "net": "A", "pos": [1, 1], "padstack": "odd", "diameter": None, "drill": 300000, "layers": []}]

    def changes(self):
        return {"skipped": ["add: a wire that is not a path"], "add": [
            {"kind": "track", "net": "B", "layer": "top_layer", "width": 200000, "start": [0, 0], "end": [100000, 0]},
            {"kind": "via", "net": "A", "pos": [100000, 50000], "padstack": "V", "diameter": 600000, "drill": 300000,
             "layers": []}],
            "remove": [
            # 0.4 um from t4, reversed: KiCad's DSN rounding
            {"kind": "track", "net": "B", "layer": "B.Cu", "width": 250000, "start": [1000, -2000000], "end": [3000000, -4000]},
            {"kind": "track", "net": "B", "layer": "B.Cu", "width": 250000, "start": [1000, -2000], "end": [3000, -4000]},
            {"kind": "via", "net": "A", "pos": [100500, 50000], "padstack": "V", "diameter": None, "drill": None, "layers": []}]}

    def test_plan(self):
        create, remove, notes = self.live.plan(self.changes())
        self.assertEqual([type(i).__name__ for i in create], ["Track", "Via"])
        t, v = create
        self.assertEqual((t.start.x, t.end.x, t.width, t.layer, t.net.name), (0, 100000, 200000, self.bt.BL_F_Cu, "B"))
        self.assertEqual((v.position.x, v.position.y, v.diameter, v.drill_diameter, v.net.name),
                         (100000, 50000, 600000, 300000, "A"))
        self.assertEqual([i.id.value for i in remove], ["t4", "t1", "v2"])
        self.assertEqual(notes, ["add: a wire that is not a path"])

    def test_an_addition_that_cannot_be_made_stops_the_plan(self):
        # Review of #31: adding the rest would show a part of a route as the whole, so nothing is done.
        base = self.changes()
        with mock.patch.object(type(self.live.board), "get_tracks", side_effect=AssertionError("not reached")):
            with self.assertRaises(ValueError) as e:
                self.live.plan(dict(base, add=base["add"] + self.UNMAKEABLE))
        self.assertEqual(str(e.exception), "the router added copper that cannot be made on this board: "
                         "a track of B on unknown layer In1.Cu; net Z is not on the board; "
                         "a via of A whose size the session does not give (odd); "
                         "a via of A whose size the session does not give (odd)")
        for item, text in zip(self.UNMAKEABLE, ("unknown layer In1.Cu", "net Z is not", "does not give", "does not give")):
            with self.assertRaisesRegex(ValueError, text):
                self.live.plan({"add": [item], "remove": []})

    def test_a_removal_that_cannot_be_matched_stops_the_plan(self):
        # Review of #31: the router planned its new copper with these items gone; adding it beside
        # copper still there could short, so nothing is done.
        base = self.changes()

        def plan_with(*removals):
            return self.live.plan(dict(base, remove=list(base["remove"]) + list(removals)))

        t1 = {"kind": "track", "net": "B", "layer": "B.Cu", "width": 250000, "start": [1000, -2000], "end": [3000, -4000]}
        far = {"kind": "via", "net": "B", "pos": [9000000, 5000], "padstack": "V", "diameter": None, "drill": None,
               "layers": []}
        with self.assertRaisesRegex(ValueError, r"no track of B found at \(0\.001, -0\.002\) mm; "
                                                r"no via of B found at \(9\.000, 0\.005\) mm"):
            plan_with(t1, far)  # t1 is taken by the first removal: each board item is taken once
        with self.assertRaisesRegex(ValueError, "no track of B"):  # the width differs (the session kept t1)
            self.live.plan(dict(base, remove=[dict(t1, width=400000)]))
        self.assertEqual([i.id.value for i in self.live.plan(dict(base, remove=[dict(t1, width=250400)]))[1]],
                         ["t1"])  # within the export's rounding

    def test_stacked_vias_must_be_told_apart(self):
        # Review of #31: two vias of one net at one place with different sizes: the session's
        # sizes pick one; without them, which to remove is not clear, so nothing is removed.
        from kipy.board_types import Net, Via
        from kipy.geometry import Vector2
        big = Via()
        big.id.value, big.diameter, big.drill_diameter = "big", 800000, 400000
        n = Net()
        n.name = "A"
        big.net, big.position = n, Vector2.from_xy(100000, 50000)
        self.vias[1].diameter, self.vias[1].drill_diameter = 600000, 300000
        self.vias.append(big)
        at = {"kind": "via", "net": "A", "pos": [100000, 50000], "padstack": "V", "layers": []}
        empty = {"add": [], "remove": []}
        with self.assertRaisesRegex(ValueError, "2 different vias of A .* which one to remove is not clear"):
            self.live.plan(dict(empty, remove=[dict(at, diameter=None, drill=None)]))
        self.assertEqual([v.id.value for v in self.live.plan(dict(empty, remove=[dict(at, diameter=800000, drill=None)]))[1]],
                         ["big"])
        self.assertEqual([v.id.value for v in self.live.plan(dict(empty, remove=[dict(at, diameter=None, drill=300000)]))[1]],
                         ["v2"])
        with self.assertRaisesRegex(ValueError, "no via of A"):
            self.live.plan(dict(empty, remove=[dict(at, diameter=700000, drill=None)]))
        twin = Via()
        twin.id.value, twin.diameter, twin.drill_diameter, twin.net, twin.position = "twin", 800000, 400000, n, big.position
        self.vias.append(twin)  # two identical vias: either is the one
        self.assertEqual(len(self.live.plan(dict(empty, remove=[dict(at, diameter=800000, drill=400000)]))[1]), 1)

    def test_apply_keeps_via_protection_when_the_drill_changes(self):
        bt = self.bt
        old = self.vias[1]
        old.diameter, old.drill_diameter = 800000, 400000
        stack = old.proto.pad_stack
        stack.drill.capped, stack.drill.filled = bt.VDCM_CAPPED, bt.VDFM_FILLED
        front, back = stack.front_outer_layers, stack.back_outer_layers
        front.solder_mask_mode, back.solder_mask_mode = bt.SMM_MASKED, bt.SMM_UNMASKED
        front.plugging_mode, back.plugging_mode = bt.VPM_UNPLUGGED, bt.VPM_PLUGGED
        front.covering_mode, back.covering_mode = bt.VCM_FROM_DESIGN_RULES, bt.VCM_COVERED
        before = old.proto.SerializeToString()

        create, remove, _ = self.live.plan(self.changes())
        with mock.patch.object(self.live.board, "create_items", return_value=create) as send:
            self.assertEqual(self.live.apply(create, remove, "resize"), (2, 3))
        replacement = send.call_args.args[0][1]
        self.assertEqual((replacement.diameter, replacement.drill_diameter), (600000, 300000))
        self.assertNotEqual(replacement.id.value, old.id.value)
        new = replacement.proto.pad_stack
        self.assertEqual((new.drill.capped, new.drill.filled), (bt.VDCM_CAPPED, bt.VDFM_FILLED))
        self.assertEqual(new.front_outer_layers, front)
        self.assertEqual(new.back_outer_layers, back)
        self.assertEqual(old.proto.SerializeToString(), before)

    def test_new_vias_do_not_take_settings_from_another_place_net_or_span(self):
        from kipy.board_types import Via
        old = self.vias[1]
        old.proto.pad_stack.drill.filled = self.bt.VDFM_FILLED
        changes = self.changes()
        added = changes["add"][1]
        for other in (dict(added, pos=[120000, 50000]), dict(added, net="B")):
            created, _, _ = self.live.plan(dict(changes, add=[other]))
            self.assertEqual(created[0].proto.pad_stack.drill.filled, Via().proto.pad_stack.drill.filled)
        old.proto.pad_stack.drill.end_layer = self.bt.BL_In1_Cu
        created, _, _ = self.live.plan(changes)
        self.assertEqual(created[1].proto.pad_stack.drill.filled, Via().proto.pad_stack.drill.filled)

    def test_ambiguous_via_protection_stops_before_the_commit(self):
        from kipy.board_types import Via
        old = self.vias[1]
        old.diameter, old.drill_diameter = 800000, 400000
        twin = Via(proto=old.proto)
        twin.id.value = "other"
        twin.proto.pad_stack.drill.filled = self.bt.VDFM_FILLED
        self.vias.append(twin)
        changes = self.changes()
        with self.assertRaisesRegex(ValueError, "2 different vias"):
            self.live.plan(changes)
        twin.diameter = 900000
        changes["remove"] = [dict(changes["remove"][-1], diameter=d) for d in (800000, 900000)]
        with self.assertRaisesRegex(ValueError, "different via protection"):
            self.live.plan(changes)
        self.assertEqual(self.log, [])

    def test_tolerance_grows_with_the_coordinate(self):
        self.assertEqual(hr_kicad._tol(0), hr_kicad.MATCH_TOL_NM)
        self.assertEqual(hr_kicad._tol(-2e9), 1e4)  # 2 m: six digits are 10 um steps
        self.assertTrue(hr_kicad._near((2000004000, 1), (2000000000, 900)))
        self.assertFalse(hr_kicad._near((2000020000, 1), (2000000000, 1)))
        self.assertFalse(hr_kicad._near((1, 1), (1, 1002)))

    def test_plan_without_removals_reads_no_tracks(self):
        with mock.patch.object(type(self.live.board), "get_tracks", side_effect=AssertionError("not needed")):
            create, remove, notes = self.live.plan({"add": [], "remove": []})
        self.assertEqual((create, remove, notes), ([], [], []))

    def test_apply_is_one_commit(self):
        create, remove, _ = self.live.plan(self.changes())
        self.assertEqual(self.live.apply(create, remove, "HyperRoute: x"), (2, 3))
        self.assertEqual(self.log, [("begin",), ("remove", ["t4", "t1", "v2"]), ("create", ["Track", "Via"]),
                                    ("push", "commit", "HyperRoute: x")])
        del self.log[:]
        self.assertEqual(self.live.apply([], [], "x"), (0, 0))
        self.assertEqual(self.log, [])  # nothing to do opens no commit: no empty undo step
        self.live.apply(create, [], "x")
        self.assertEqual([e[0] for e in self.log], ["begin", "create", "push"])

    def test_short_create_reply_drops_the_whole_commit(self):
        create, remove, _ = self.live.plan(self.changes())
        with mock.patch.object(self.live.board, "create_items", return_value=create[:1]):
            with self.assertRaisesRegex(RuntimeError, "Partial write.*1 of 2"):
                self.live.apply(create, remove, "x")
        self.assertEqual([e[0] for e in self.log], ["begin", "remove", "drop"])

    def test_a_failed_commit_is_dropped_and_raised(self):
        create, remove, _ = self.live.plan(self.changes())
        self.fail_on = "create"
        with self.assertRaises(RuntimeError) as e:
            self.live.apply(create, remove, "x")
        self.assertEqual(str(e.exception), "KiCad refused")
        self.assertFalse(hasattr(e.exception, "rollback_error"))  # dropped: the board is as it was
        self.assertEqual([e[0] for e in self.log], ["begin", "remove", "drop"])
        self.drop_fails = True
        with self.assertRaises(RuntimeError) as e:
            self.live.apply(create, remove, "x")
        self.assertEqual(str(e.exception), "KiCad refused")  # the first error, not the drop's
        self.assertEqual(str(e.exception.rollback_error), "no commit")  # but the caller is told

    def test_select_pad(self):
        self.assertEqual(self.live.pad_id("U1-2"), "p2")
        self.assertEqual(self.live.pad_id("J-2-A-1"), "p4")  # dashes in the reference and in the pad
        for missing in ("U1-9", "U1", "*", ""):
            self.assertIsNone(self.live.pad_id(missing))
        self.assertFalse(self.live.select_pad("U9-1"))
        self.assertEqual(self.log, [])
        self.assertTrue(self.live.select_pad("U1-2"))
        self.assertEqual(self.log, [("clear",)])
        add = self.sent[-1]
        self.assertIsInstance(add, self.ec.AddToSelection)
        self.assertEqual([i.value for i in add.items], ["p2"])

    def test_focus_connection_replaces_selection_and_zooms_without_a_commit(self):
        self.live.kicad.run_action = mock.Mock()
        target = {"zoom_bbox_mm": dict(x_min_mm=2, y_min_mm=3, x_max_mm=9, y_max_mm=11)}
        self.live.focus_connection(("p1", "p2", "wall"), target)
        self.live.kicad.run_action.assert_called_once_with("common.Control.zoomFitSelection")
        self.live.board.zoom_to_box = mock.Mock()
        self.live.focus_connection(("p3", "p4", "track"), target)
        self.live.board.zoom_to_box.assert_called_once_with(2000000, 3000000, 9000000, 11000000)
        self.assertEqual(self.live.kicad.run_action.call_count, 1)
        self.assertEqual(self.log, [("clear",), ("clear",)])
        self.assertTrue(all(isinstance(cmd, self.ec.AddToSelection) for cmd in self.sent))
        self.assertEqual([[i.value for i in cmd.items] for cmd in self.sent],
                         [["p1", "p2", "wall"], ["p3", "p4", "track"]])

    def test_duplicate_pad_numbers_are_named_as_the_dsn_export_names_them(self):
        # Review of #31: a repeated pad number is "MP@1", "MP@2" in the router's report; the
        # first keeps "MP". An empty number always takes the suffix; a mounting hole and a pad
        # with no copper are not pins in the export, so they take no name and shift no count.
        self.fps.append(self.footprint("U2", "f3", [
            ("MP", "m0", ""), ("1", "q1", "A"), ("MP", "m1", ""), ("", "e1", ""), ("MP", "hole", "", "hole"),
            ("MP", "tech", "", "tech"), ("MP", "m2", ""), ("", "e2", "")]))
        names = {p["id"]: p["name"] for f in self.live.footprints() for p in f["pads"]}
        self.assertEqual(names, {"p1": "1", "p2": "2", "p3": "3", "p4": "A-1", "m0": "MP", "q1": "1", "m1": "MP@1",
                                 "e1": "@1", "hole": None, "tech": None, "m2": "MP@2", "e2": "@2"})
        self.assertEqual(self.live.pad_id("U2-MP"), "m0")      # the first, not the last
        self.assertEqual(self.live.pad_id("U2-MP@1"), "m1")
        self.assertEqual(self.live.pad_id("U2-MP@2"), "m2")
        self.assertEqual(self.live.pad_id("U2-@2"), "e2")
        self.assertIsNone(self.live.pad_id("U2-MP@3"))
        self.assertTrue(self.live.select_pad("U2-MP@1"))
        self.assertEqual([i.value for i in self.sent[-1].items], ["m1"])

    def test_exported(self):
        bt = self.bt
        pad = bt.Pad()
        self.assertFalse(hr_kicad._exported(pad, bt))  # no layer at all
        pad.pad_stack.layers.append(bt.BL_F_Cu)
        self.assertTrue(hr_kicad._exported(pad, bt))  # copper, no shape given: a pin
        c = pad.pad_stack.copper_layers.add()
        c.shape, c.size.x_nm = bt.PSS_CIRCLE, 1000000
        pad.pad_stack.drill.diameter.x_nm = 999999
        self.assertTrue(hr_kicad._exported(pad, bt))  # a ring of copper round the hole
        pad.pad_stack.drill.diameter.x_nm = 1000000
        self.assertFalse(hr_kicad._exported(pad, bt))  # the hole swallows the pad
        c2 = pad.pad_stack.copper_layers.add()
        c2.shape, c2.size.x_nm = bt.PSS_OVAL, 500000
        self.assertTrue(hr_kicad._exported(pad, bt))  # not round on every layer

    def test_footprint_field_order_does_not_change_the_fingerprint(self):
        # KiCad 11 can return different wire encodings of the same footprint.
        item = self.Any()
        item.Pack(self.fps[0])
        identity = self.bt.FootprintInstance()
        identity.id.CopyFrom(self.fps[0].id)
        self.fps[0].ClearField("id")
        body = self.fps[0].SerializeToString()
        with mock.patch.object(self.live, "_raw", return_value=[item]):
            item.value = identity.SerializeToString() + body
            first = self.live.fingerprint()
            item.value = body + identity.SerializeToString()
            self.assertEqual(self.live.fingerprint(), first)
            identity.id.value = "different"
            item.value = body + identity.SerializeToString()
            self.assertNotEqual(self.live.fingerprint(), first)

    def test_fingerprint(self):
        bt = self.bt
        t = bt.Track()
        t.id.value = "t1"
        t.start.x_nm, t.end.x_nm = 0, 1000
        z = bt.Zone()
        z.id.value, z.name = "z1", "GND"
        self.others = [t, z]
        first = self.live.fingerprint()
        kinds = set(self.sent[-1].types)
        from kipy.proto.common.types import KiCadObjectType as K
        self.assertEqual(kinds, {K.KOT_PCB_FOOTPRINT, K.KOT_PCB_TRACE, K.KOT_PCB_ARC, K.KOT_PCB_VIA,
                                 K.KOT_PCB_ZONE, K.KOT_PCB_SHAPE, K.KOT_PCB_TEXT, K.KOT_PCB_TEXTBOX})
        self.assertEqual(self.sent[-1].header.document, self.live.board.document)
        self.assertEqual(self.live.fingerprint(), first)
        self.others = [z, t]
        self.assertEqual(self.live.fingerprint(), first)  # the order KiCad answers in does not matter
        z.filled = True
        z.filled_polygons.add()
        self.assertEqual(self.live.fingerprint(), first)  # a refill is not a change
        t.end.x_nm = 2000
        moved = self.live.fingerprint()
        self.assertNotEqual(moved, first)  # a track moved
        t.end.x_nm = 1000
        z.name = "VCC"
        self.assertNotEqual(self.live.fingerprint(), first)  # a zone's settings changed
        z.name = "GND"
        self.fps[0].definition.items.pop()  # a footprint changed (its last item went)
        self.assertNotEqual(self.live.fingerprint(), first)
        self.fps.pop()
        self.assertNotEqual(self.live.fingerprint(), first)  # a footprint went
        # each net's class counts too (review of #31): a clearance raised in Board Setup
        from kipy.proto.common.types import project_settings_pb2 as ps
        from kipy.project_types import NetClass
        cls = ps.NetClass()
        cls.name = "Default"
        cls.board.clearance.value_nm = 200000
        board = type(self.live.board)
        with mock.patch.object(board, "get_netclass_for_nets", create=True,
                               side_effect=lambda nets: {n.name: NetClass(cls) for n in nets}):
            plain = self.live.fingerprint()
            self.assertEqual(self.live.fingerprint(), plain)
            cls.board.clearance.value_nm = 300000
            self.assertNotEqual(self.live.fingerprint(), plain)

    def test_connect_asks_kipy(self):
        with mock.patch("kipy.KiCad", return_value="k") as k:
            self.assertEqual(hr_kicad.connect(1234), "k")
        k.assert_called_once_with(timeout_ms=1234)


class FakeEditor:
    """Stands in for ipc_headless_check.Editor: a board whose copper the stand-in actions
    below change. `faults` names what goes wrong."""

    def __init__(self, faults=()):
        self.socket, self.faults = "ipc:///tmp/none.sock", set(faults)
        self.cu = {"A": [("track", "3", 0, 0, 1, 1, 250)]}
        self.undone, self.saved = [], []

    def strip(self):
        self.cu = {"A": [("via", "", 0, 0, 0, 0, 0)]} if "strip" in self.faults else {}

    def copper(self):
        return {n: list(i) for n, i in self.cu.items()}

    def save_copy(self, name):
        self.saved.append(name)
        return name

    def undo(self):
        self.undone.append(self.copper())
        if "undo" not in self.faults:
            self.cu = self.before

    def redo(self):
        if "redo" not in self.faults:
            self.cu = self.undone.pop()

    def move_and_select(self, ref, dx, dy):
        self.moved = (ref, dx, dy)
        return ["B"]

    def act(self, action):
        """What an action does to the board."""
        self.before = self.copper()
        if action == "route_unrouted" and "no copper" not in self.faults:
            self.cu = {"A": [("track", "3", 0, 0, 5, 5, 250)], "B": [("track", "3", 1, 1, 2, 2, 250)]}
        elif action == "reroute_selected_parts" and "no reroute" not in self.faults:
            self.cu = dict(self.cu, B=[("track", "3", 1, 1, 9, 9, 250)])
            if "touches others" in self.faults:
                self.cu["A"] = []
        elif action == "explain_unrouted" and "explain edits" in self.faults:
            self.cu = {}


class HeadlessCheck(unittest.TestCase):
    """tools/ipc_headless_check.py without KiCad: its helpers, and its checks against a
    stand-in editor (synthetic). CI runs the tool itself against KiCad."""

    @classmethod
    def setUpClass(cls):
        import ipc_headless_check
        cls.hc = ipc_headless_check

    def test_config(self):
        hc = self.hc
        self.assertEqual(hc.config_version("10.0.8\n"), "10.0")
        self.assertEqual(hc.config_version("11.99.0-123-gabc"), "11.99")
        for bad in ("", "ten.zero", "10"):
            with self.assertRaises(ValueError):
                hc.config_version(bad)
        with tempfile.TemporaryDirectory() as d:
            folder = hc.write_config(d, "10.0")
            self.assertEqual(folder, os.path.join(d, "10.0"))
            with open(os.path.join(folder, "kicad_common.json")) as f:
                common = json.load(f)
            self.assertTrue(common["api"]["enable_server"])
            self.assertTrue(all(common["do_not_show_again"].values()))
            # a missing library table brings up KiCad's first-run wizard, which blocks the API
            for name in ("fp-lib-table", "sym-lib-table", "design-block-lib-table"):
                with open(os.path.join(folder, name)) as f:
                    self.assertEqual(f.read(), "(%s)\n" % name.replace("-", "_"))

    def test_display_and_socket(self):
        hc = self.hc
        self.assertEqual(hc.free_display({90, 91}), 92)
        self.assertEqual(hc.free_display(set(), first=5), 5)
        with self.assertRaises(RuntimeError):
            hc.free_display({1, 2}, first=1, last=3)
        self.assertIsInstance(hc.free_display(), int)
        self.assertEqual(hc.socket_candidates(42, "/t"), ["ipc:///t/api-42.sock", "ipc:///t/api.sock"])

    def test_copper(self):
        hc = self.hc

        def xy(x, y):
            return types.SimpleNamespace(x=x, y=y)
        Track = type("Track", (), {})
        t = Track()
        t.start, t.end, t.layer, t.width, t.net = xy(5, 5), xy(1, 9), 3, 250, types.SimpleNamespace(name="A")
        arc = type("ArcTrack", (), {})()
        v = types.SimpleNamespace(position=xy(7, 8), net=types.SimpleNamespace(name="A"), diameter=600)
        board = types.SimpleNamespace(get_tracks=lambda: [t, arc], get_vias=lambda: [v],
                                      get_layer_name=lambda layer: {3: "F.Cu"}[layer])
        cu = hc.copper(board)
        self.assertEqual(cu, {"A": [("track", "F.Cu", 1, 9, 5, 5, 250), ("via", "", 7, 8, 7, 8, 600)]})
        self.assertEqual(hc.count(cu), 2)
        self.assertTrue(hc.same_copper(cu, hc.copper(board)))
        self.assertFalse(hc.same_copper(cu, {}))

    def test_differs_from(self):
        hc = self.hc
        live = {"A": [("track", "F.Cu", 0, 0, 1000000, 0, 250)], "B": [("via", "", 5, 5, 5, 5, 600)]}
        near = {"A": [("track", "F.Cu", 400, 0, 1000000, -300, 250)], "B": [("via", "", 5, 5, 5, 5, 600)]}
        self.assertEqual(hc.differs_from(live, near), [])  # within KiCad's DSN rounding
        far = {"A": [("track", "F.Cu", 5000, 0, 1000000, 0, 250)], "C": [("via", "", 1, 1, 1, 1, 600)]}
        self.assertEqual(hc.differs_from(live, far), ["A", "B", "C"])

    def test_reference_board(self):
        hc = self.hc
        with tempfile.TemporaryDirectory() as d:
            with self.assertRaises(RuntimeError):
                hc.reference_board("b.kicad_pcb", d, "out.kicad_pcb")
            open(os.path.join(d, "b.ses"), "w").close()
            open(os.path.join(d, "b.dsn"), "w").close()
            with mock.patch.object(hc.kr, "import_ses") as imp, mock.patch.object(hc.kr, "copy_project_rules") as rules:
                self.assertEqual(hc.reference_board("b.kicad_pcb", d, "out.kicad_pcb"), "out.kicad_pcb")
            imp.assert_called_once_with("b.kicad_pcb", os.path.join(d, "b.ses"), "out.kicad_pcb")
            rules.assert_called_once_with("b.kicad_pcb", "out.kicad_pcb")

    def check(self, faults=(), exits=None, drc=None, seconds=0.5, max_seconds=None, exact=None):
        hc = self.hc
        ed = FakeEditor(faults)
        exits = exits or {}
        counts = {"stripped.kicad_pcb": 5, "routed.kicad_pcb": 0, "moved.kicad_pcb": 2, "rerouted.kicad_pcb": 0}
        counts.update(drc or {})
        counts.setdefault("ref", counts["routed.kicad_pcb"])  # KiCad's own import agrees unless told otherwise

        def run_action(action, socket, router, python, out):
            ed.act(action)
            return exits.get(action, 0), seconds, "the action's output"

        drc_calls = []

        def fake_drc(path, report=None, refill=False, all_track_errors=False):
            drc_calls.append((path, all_track_errors))
            return {"unconnected": counts[path], "signatures": ["new"] if path in ("bad",) else [], "report": path}

        def exact_count(path, refill=False, off_board=True):
            self.assertEqual((counts[path], refill, off_board), (None, True, False))
            if path not in (exact or {}):
                raise SystemExit("no outline for a shape")
            return exact[path]

        def like_import(path):
            return {"Z": [("via", "", 1, 1, 1, 1, 600)]} if "unlike import" in ed.faults else ed.copper()
        with mock.patch.object(hc, "run_action", run_action), mock.patch.object(hc.kr, "drc", fake_drc), \
                mock.patch.object(hc.kr, "unconnected_count", exact_count), \
                mock.patch.object(hc, "reference_board", lambda source, work, out_path: "ref"), \
                mock.patch.object(hc.ic, "board_copper", like_import), \
                mock.patch.object(hc.kr, "new_violations", lambda after, base: ["v"] if "drc route" in ed.faults else []), \
                mock.patch.object(hc.ic, "new_violations_by_place",
                                  lambda a, b: ["v"] if "drc reroute" in ed.faults else []):
            ed.drc_calls = drc_calls
            return hc.check(ed, "router", "python", "out", "Q1", 0.0, 3.0, max_seconds), ed

    def test_a_clean_run(self):
        result, ed = self.check(max_seconds=10)
        self.assertEqual(result["failures"], [])
        self.assertEqual(ed.moved, ("Q1", 0, 3000000))
        self.assertEqual(ed.saved, ["stripped.kicad_pcb", "routed.kicad_pcb", "moved.kicad_pcb", "rerouted.kicad_pcb"])
        self.assertTrue(result["route_unrouted"]["one_undo_restores"])
        self.assertTrue(result["reroute_selected_parts"]["one_undo_restores"])
        self.assertEqual(result["reroute_selected_parts"]["untouched_nets_changed"], [])
        self.assertEqual(result["route_unrouted"]["tracks_and_vias"], 2)
        self.assertFalse(result["explain_unrouted"]["changed_the_board"])
        self.assertEqual(ed.drc_calls, [
            ("stripped.kicad_pcb", False),
            ("routed.kicad_pcb", False),
            ("ref", False),
            ("moved.kicad_pcb", True),
            ("rerouted.kicad_pcb", True),
        ])

    def test_each_fault_fails_its_check(self):
        for faults, kw, text in (
                (["strip"], {}, "stripping left 1 tracks and vias"),
                (["no copper"], {}, "Route unrouted added no copper"),
                (["drc route"], {}, "Route unrouted: 1 new DRC violations"),
                ([], {"drc": {"routed.kicad_pcb": 1, "ref": 0}},
                 "Route unrouted left 1 unconnected; KiCad's own import of the same session leaves 0"),
                (["unlike import"], {}, "Route unrouted: 3 nets differ from KiCad's own import of the session"),
                (["unlike import"], {}, "Re-route selected parts: 3 nets differ from KiCad's own import"),
                (["undo"], {}, "one undo after Route unrouted left 2 tracks and vias"),
                (["redo"], {}, "redo did not bring the routed copper back"),
                ([], {"exits": {"route_unrouted": 1}}, "Route unrouted exited with 1: the action's output"),
                ([], {"exits": {"reroute_selected_parts": 1}}, "Re-route selected parts exited with 1"),
                ([], {"seconds": 12.0, "max_seconds": 10}, "Re-route selected parts took 12.0 s, over 10 s"),
                (["drc reroute"], {}, "Re-route selected parts: 1 new DRC violations"),
                ([], {"drc": {"rerouted.kicad_pcb": 1}}, "left 1 unconnected; before the move there were 0"),
                (["touches others"], {}, "nets without a pad on Q1 changed: A"),
                (["no reroute"], {}, "changed nothing though the move broke connections"),
                ([], {"exits": {"explain_unrouted": 1}}, "Explain unrouted exited with 1"),
                (["explain edits"], {}, "Explain unrouted changed the board")):
            result, _ = self.check(faults, **kw)
            self.assertTrue(any(text in f for f in result["failures"]), (faults, kw, result["failures"]))

    def test_a_partial_route_is_not_a_failure(self):
        result, _ = self.check(exits={"route_unrouted": 2}, drc={"routed.kicad_pcb": 1, "rerouted.kicad_pcb": 1})
        self.assertEqual(result["failures"], [])
        # nor is a pad a pour does not reach, when KiCad's own import leaves it too
        result, _ = self.check(drc={"routed.kicad_pcb": 1, "rerouted.kicad_pcb": 1})
        self.assertEqual(result["failures"], [])
        self.assertEqual(result["route_unrouted"]["unconnected_by_kicads_import"], 1)

    def test_a_cut_drc_list_gives_the_exact_count_or_a_failure(self):
        # KiCad lists at most 499 open connections. drc() then gives None in place of a count.
        stripped, routed, moved, rerouted = ("%s.kicad_pcb" % n for n in ("stripped", "routed", "moved", "rerouted"))
        every = dict.fromkeys((stripped, routed, "ref", moved, rerouted))
        same = {stripped: 900, routed: 600, "ref": 600, moved: 602, rerouted: 600}
        result, _ = self.check(drc=every, exact=same)
        self.assertEqual(result["failures"], [])
        self.assertEqual((result["unconnected_stripped"], result["route_unrouted"]["unconnected"],
                          result["route_unrouted"]["unconnected_by_kicads_import"],
                          result["reroute_selected_parts"]["unconnected_moved"],
                          result["reroute_selected_parts"]["unconnected"]), (900, 600, 600, 602, 600))

        import_text = "Route unrouted left %d unconnected; KiCad's own import of the same session leaves %d"
        reroute_text = "Re-route selected parts left %d unconnected; before the move there were %d"
        nothing_text = "Re-route selected parts changed nothing though the move broke connections"
        for faults, drc, exact, failures in (
                # the two lists cut, or only one of them
                ((), every, dict(same, ref=599), [import_text % (600, 599)]),
                ((), {routed: None, "ref": 498}, {routed: 600}, [import_text % (600, 498)]),
                ((), {routed: 498, "ref": None, rerouted: 498}, {"ref": 600}, [import_text % (498, 600)]),
                # the two comparisons after the move
                ((), every, dict(same, **{rerouted: 601}), [reroute_text % (601, 600)]),
                ((), {rerouted: None}, {rerouted: 600}, [reroute_text % (600, 0)]),
                (["no reroute"], every, same, [nothing_text]),
                (["no reroute"], {moved: None}, {moved: 600}, [nothing_text])):
            with self.subTest(faults=faults, drc=drc, exact=exact):
                self.assertEqual(self.check(faults, drc=drc, exact=exact)[0]["failures"], failures)

        # A board that cannot be counted is a failure of its own, in each comparison.
        for faults, unread in (((), [routed, "ref"]), ((), [routed]), ((), ["ref"]), ((), [rerouted]),
                               (["no reroute"], [moved]), ((), list(every))):
            with self.subTest(faults=faults, unread=unread):
                counts = dict(dict.fromkeys(unread), **({} if "ref" in unread else {"ref": 0}))
                self.assertEqual(self.check(faults, drc=counts)[0]["failures"], [
                    "cannot count the open connections of %s: SystemExit: no outline for a shape" % n for n in unread])

    def test_run_action_runs_the_script_as_kicad_would(self):
        hc = self.hc
        seen = {}

        def runner(cmd, **kw):
            seen.update(cmd=cmd, env=kw["env"])
            return Done(2, "out\n", "err\n")
        with tempfile.TemporaryDirectory() as d, mock.patch.object(hc.kr, "run_hidden", runner), \
                mock.patch.dict(os.environ, {"KICAD_API_TOKEN": "stale"}):
            code, seconds, text = hc.run_action("route_unrouted", "ipc:///s", "/r/hyperroute", "py", d)
            with open(os.path.join(d, "route_unrouted.log")) as f:
                self.assertEqual(f.read(), "out\nerr\n")
        self.assertEqual((code, text), (2, "out\nerr\n"))
        self.assertGreaterEqual(seconds, 0)
        self.assertEqual(seen["cmd"][0], "py")
        self.assertTrue(seen["cmd"][1].endswith("route_unrouted.py") and os.path.exists(seen["cmd"][1]))
        self.assertEqual((seen["env"]["KICAD_API_SOCKET"], seen["env"]["HYPERROUTE"], seen["env"]["HYPERROUTE_UI"]),
                         ("ipc:///s", "/r/hyperroute", "none"))
        self.assertEqual(seen["env"]["HYPERROUTE_WORKDIR"], os.path.join(d, "work_route_unrouted"))
        self.assertNotIn("KICAD_API_TOKEN", seen["env"])

    def test_main_without_a_server_is_its_own_exit_status(self):
        hc = self.hc
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "b.kicad_pcb")
            open(board, "w").close()
            stopped = []

            class NoEditor:
                def __init__(self, board_path, out):
                    self.copied = os.path.exists(board_path)

                def start(self):
                    raise RuntimeError("no Xvfb")

                def stop(self):
                    stopped.append(self.copied)
            err = io.StringIO()
            with mock.patch.object(hc, "Editor", NoEditor), redirect_stderr(err):
                self.assertEqual(hc.main(["--router", "r", "--out", os.path.join(d, "out"), board]), hc.NO_SERVER)
                self.assertEqual(hc.main([]), 64)
            self.assertIn("could not be reached: RuntimeError: no Xvfb", err.getvalue())
            self.assertEqual(stopped, [True])

    def test_out_must_be_its_own_or_empty_and_not_hold_the_board(self):
        # Review of #31: --out is emptied first; --out . deleted the board it was to check.
        hc = self.hc
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "b.kicad_pcb")
            open(board, "w").close()
            other = os.path.join(d, "other")
            os.makedirs(other)
            open(os.path.join(other, "keep.txt"), "w").close()
            err = io.StringIO()
            with redirect_stderr(err):
                self.assertEqual(hc.main(["--router", "r", "--out", d, board]), 64)
                self.assertIn("holds the board", err.getvalue())
                self.assertEqual(hc.main(["--router", "r", "--out", other, board]), 64)
                self.assertIn("is not empty and was not made by this check", err.getvalue())
            self.assertTrue(os.path.exists(board))
            self.assertTrue(os.path.exists(os.path.join(other, "keep.txt")))
            self.assertTrue(hc.kr_inside(os.path.join(d, "x", ".."), d))
            self.assertFalse(hc.kr_inside(d, other))
            with mock.patch("os.path.commonpath", side_effect=ValueError("different drives")):
                self.assertFalse(hc.kr_inside("D:\\b", "C:\\o"))

    def test_main_reports_and_fails_on_a_failed_check(self):
        hc = self.hc
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "b.kicad_pcb")
            open(board, "w").close()

            class Ed:
                def __init__(self, board_path, out):
                    pass

                def start(self):
                    return "10.0.8"

                def stop(self):
                    pass
            for failures, code in (([], 0), (["one undo did not restore"], 1)):
                out, err = io.StringIO(), io.StringIO()
                report = os.path.join(d, "r.json")
                with mock.patch.object(hc, "Editor", Ed), redirect_stdout(out), redirect_stderr(err), \
                        mock.patch.object(hc, "check", lambda *a: {"failures": list(failures)}):
                    self.assertEqual(hc.main(["--router", "r", "--out", os.path.join(d, "out"), "--json", report, board]), code)
                with open(report) as f:
                    self.assertEqual(json.load(f), {"failures": failures, "kicad": "10.0.8"})
                self.assertEqual(err.getvalue(), "".join("FAIL: %s\n" % f for f in failures))


@unittest.skipUnless(os.environ.get("KR_ITEM820_BOARD"), "Set KR_ITEM820_BOARD to a disposable pic_programmer copy")
class LiveCopilot(unittest.TestCase):
    def test_editor_review_and_copy_guard(self):
        from pathlib import Path
        import re
        import shutil
        import ai_copilot as ai
        import route_preview as preview

        live = hr_kicad.LiveBoard(hr_kicad.connect())
        source = Path(os.environ["KR_ITEM820_BOARD"]).resolve(strict=True)
        self.assertEqual(source, Path(live.path()).resolve(strict=True))
        self.assertTrue(str(live.kicad.get_version()).startswith("10.0.9"))
        saved = source.read_bytes()
        ctrl = ai.PluginCopilotController(live, ai.NativeWorkerBridge())
        previous = list(live.board.get_selection())
        if previous:
            self.addCleanup(live.board.add_to_selection, previous)
        self.addCleanup(live.board.clear_selection)
        part = next(p for p in live.footprints() if p["ref"] == "C1")
        ctrl.zoom_finding(dict(ref="C1"))
        self.assertEqual([item.id.value for item in live.board.get_selection()], [part["id"]])
        notes, _ = ctrl.inspect_selection()
        pad = next(p for p in live.board.get_pads() if p.id.value == part["pads"][0]["id"])
        ctrl.zoom_finding(dict(x_mm=pad.position.x / 1e6, y_mm=pad.position.y / 1e6))
        self.assertEqual([item.id.value for item in live.board.get_selection()], [pad.id.value])
        self.assertIn("[anchor:0]", notes)
        text, badge = ctrl.review_selection()
        self.assertEqual(badge, ai.SOLVER)
        self.assertIn("[anchor:0]", text)
        self.assertTrue(ctrl.jump("[anchor:0]", ctrl.focus))
        self.assertEqual([item.id.value for item in live.board.get_selection()],
                         [ctrl._anchors["0"]["object_uuid"]])
        with tempfile.TemporaryDirectory() as tmp:
            board = Path(tmp) / "check.kicad_pcb"
            live.save_copy(str(board))
            rt.copy_project_rules(str(source), str(board))
            original = board.read_text(encoding="utf-8")

            class Copy:
                document = "board"
                editor = live.board

                def snapshot(self):
                    return dict(pcb=original)

                def simulate(self, state, edit):
                    state["pcb"], count = re.subn(r"(\(segment\s+\(start [^)]+\)\s+\(end [^)]+\)\s+)"
                                                  r"\(width [^)]+\)", lambda m: m[1] + edit["width"],
                                                  state["pcb"], count=1)
                    if not count:
                        raise ValueError("The copy needs one track.")
                    return state

                def drc(self, state):
                    board.write_text(state["pcb"], encoding="utf-8")
                    report = preview._run_kicad_drc(str(board), str(board.with_suffix(".json")),
                                                    kicad_cli=live.kicad_binary("kicad-cli"))
                    return [rt.violation_signature(v) for v in report["violations"]]

            diff = ai.GhostDiff(Copy())
            card = diff.preview("board", {"width": "(width 0.800000)"})
            self.assertEqual(card["drc"]["before"], card["drc"]["after"])
            with self.assertRaisesRegex(ValueError, "New DRC"):
                diff.preview("board", {"width": "(width 30)"})
            with self.assertRaises(ValueError):
                diff.approve(user_approved=True)
            # An unrelated local document cannot establish a part rating.
            shutil.copyfile(Path(ROOT) / "docs/AI_USER_GUIDE.pdf", Path(tmp) / "C1.pdf")
            ratings = ctrl.check_bom([dict(ref="C1", mpn="C1", voltage=5)], tmp,
                                     {"C1": {"sha256": "0" * 64}})
            self.assertEqual(ratings[0]["ratings"]["voltage"]["status"], "unassessed")
        self.assertEqual(live.fingerprint(), ctrl.board_sha256)
        self.assertEqual(source.read_bytes(), saved)


if __name__ == "__main__":
    unittest.main()
