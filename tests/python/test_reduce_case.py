# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 281: tools/reduce_case.py reduces a failing board to a small case with generated
names. The rules are checked with a stand-in for the router. The cases that need the binary run
where KR_ROUTER is set."""
import contextlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import threading
import unittest
from unittest import mock
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))

import reduce_case as rc  # noqa: E402

ROUTER = os.environ.get("KR_ROUTER")

# Each private name holds "SECRET", so one search shows a leak.
SMALL = """(pcb "/home/SECRET/board.dsn"
  (parser (string_quote ") (space_in_quoted_tokens on) (host_cad "SECRET cad")
    (constant HR_PAD_V1_SECRET-uuid "(250 5345435245545f41 (circle 0 900 0 0) (polygon 1 0 0 0 9 0 9 9) (path hole 300 0 0 0 0))")
    (constant HR_PAD_V1_SECRET-two "(250 - (circle 1 900 0 0))"))
  (resolution um 10) (unit um)
  (structure
    (layer SECRET_top (type signal) (property (index 0))) (layer SECRET_in (type power))
    (layer SECRET_bot (type signal))
    (boundary (path pcb 0 -1000 -1000 20000 -1000 20000 9000 -1000 9000 -1000 -1000))
    (boundary (rect pcb 0 0 100 100))
    (keepout "kr_graphic|mask|SECRET-1|SECRET_top|net=5345435245545f41" (circle SECRET_top 100 5 5) (rule (clearance 10 (type via_via))))
    (keepout "kr_graphic|copper|board|SECRET_top|claim" (circle SECRET_top 100 5 5))
    (keepout "kr_graphic|copper|board|SECRET_top|net=zz" (circle SECRET_top 100 5 5))
    (via_keepout SECRET_area (polygon signal 0 0 0 10 0 10 10 0 0) (window (circle signal 5 5 5)))
    (keepout SECRET_lost (circle SECRET_nowhere 5))
    (plane SECRET_A (polygon SECRET_in 0 0 0 10 0 10 10) (window (polygon SECRET_in 0 1 1 2 1 2 2)))
    (plane SECRET_none (polygon SECRET_in 0 0 0 10 0 10 10))
    (via "SECRET[0-2]_600:300_um" SECRET_unknown)
    (rule (width 200) (clearance 150) (clearance 50 (type smd_smd)) (clearance 9 (type SECRET)) (note SECRET)))
  (placement
    (component SECRET_img (place "SECRET-1" 0 0 front 0 (PN SECRET)) (place SECRET2 5000 0 back 90))
    (component SECRET_img (place SECRET_off))
    (component SECRET_gone (place SECRET9 0 0 front 0)))
  (library
    (image SECRET_img (outline (path signal 100 0 0 1 1)) (pin SECRET_ps A-1 0 0) (pin SECRET_ps (rotate 90) 2 1000 0)
      (pin SECRET_ps 2@1 2000 0) (keepout "" (circle SECRET_top 10 0 0)))
    (padstack SECRET_ps (shape (rect SECRET_top -100 -100 100 100)) (shape (oval SECRET_top 1)) (attach off))
    (padstack "SECRET[0-2]_600:300_um" (shape (circle SECRET_top 600)) (shape (circle SECRET_in 600)) (shape (circle SECRET_bot 600))))
  (network
    (net SECRET_A (pins "SECRET-1"-"A-1" SECRET2-2))
    (net "SECRET B" (pins "SECRET-1-2" SECRET2-"A-1" SECRET7-1 SECRETX))
    (class "SECRET_c,SECRET_d" SECRET_A SECRET_missing (circuit (use_via "SECRET[0-2]_600:300_um")) (rule (width 300) (clearance 200)))
    (class kicad_default "SECRET B" (rule (width 200))))
  (wiring
    (wire (path SECRET_top 200 0 0 100 0) (net SECRET_A) (type protect))
    (wire (path SECRET_top 200 0 0 100 0) (net SECRET_none))
    (via "SECRET[0-2]_600:300_um" 100 0 (net SECRET_A) (type SECRET))
    (via SECRET_unknown 100 0 (net SECRET_A))))
"""


def walled_board(nets=500, routable=False):
    """A board of `nets` two-pin nets. Keepouts on both layers close a wall around pad 1 of
    PRIVATE_A0, so PRIVATE_N0 cannot leave it (unless `routable`)."""
    columns, pitch = 25, 4000
    rows = (nets + columns - 1) // columns
    places, lines = [], []
    for i in range(nets):
        x, y = i % columns * pitch, i // columns * pitch
        places.append("(place PRIVATE_A%d %d %d front 0) (place PRIVATE_B%d %d %d front 0)" % (i, x, y, i, x + 1800, y))
        lines.append("(net PRIVATE_N%d (pins PRIVATE_A%d-1 PRIVATE_B%d-1))" % (i, i, i))
    wall = ["-600 -600 600 -500", "-600 500 600 600", "-600 -600 -500 600", "500 -600 600 600"]
    walls = "" if routable else "\n".join("(keepout PRIVATE_wall (rect signal %s))" % box for box in wall)
    return """(pcb PRIVATE (parser (string_quote ")) (resolution um 10) (unit um)
      (structure (layer F.Cu (type signal)) (layer B.Cu (type signal))
        (boundary (path pcb 0 -3000 -3000 %d -3000 %d %d -3000 %d -3000 -3000)) %s
        (via "Via[0-1]_600:300_um") (rule (width 200) (clearance 150)))
      (placement (component PRIVATE_pad %s))
      (library (image PRIVATE_pad (pin PRIVATE_smd 1 0 0))
        (padstack PRIVATE_smd (shape (rect F.Cu -200 -200 200 200)))
        (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 600)) (shape (circle B.Cu 600))))
      (network %s))""" % (columns * pitch, columns * pitch, rows * pitch, rows * pitch, walls,
                          "\n".join(places), "\n".join(lines))


def find(node, *heads):
    """Every list below `node` with one of these heads."""
    out = []
    for item in node:
        if isinstance(item, list):
            out += ([item] if item and item[0] in heads else []) + find(item, *heads)
    return out


def tree(design, *gone):
    return rc.parse_dsn(design.render(frozenset(gone))[0])


def report(*opens):
    """A router report with these (net, pad, cause) open."""
    return {"unrouted_details": [{"net": n, "explain": [{"pad": p, "kind": k, "blockers": [{"net": "B"}]}]}
                                 for n, p, k in opens]}


class Parser(unittest.TestCase):
    def test_tokens_follow_the_router(self):
        got = rc.parse_dsn('(a "b c" "R-1"-2 "R-1"-"2 3" U1-"A 1" U1-"x"y -5) (string_quote \') (\'q "\')')
        self.assertEqual(got, [["a", "b c", "R-1-2", "R-1-2 3", "U1-A 1", 'U1-"x"y', "-5"],
                               ["string_quote", "'"], ['q "']])
        self.assertEqual([t.dash for t in got[0][1:]], [None, 3, 3, 2, None, None])

    def test_faults(self):
        for text in ("(a", "a)", '(a "b)'):
            with self.assertRaises(ValueError):
                rc.parse_dsn(text)

    def test_globs_match_like_the_router(self):
        self.assertTrue(rc.glob_match("cl?_*", "CLK_[1]"))
        self.assertFalse(rc.glob_match("[a]", "a"))
        self.assertTrue(rc.class_match("HV", "HV,Power"))
        self.assertTrue(rc.class_match("Def*", "kicad_default"))
        self.assertFalse(rc.class_match("H", "HV"))


class Render(unittest.TestCase):
    def setUp(self):
        self.design = rc.Design(SMALL)

    def test_no_private_word_is_left(self):
        text, _ = self.design.render()
        self.assertNotIn("SECRET", text)
        self.assertNotIn("SECRET".encode().hex(), text)
        self.assertEqual(rc.unknown_words(text), [])
        self.assertEqual(sorted(rc.unknown_words('(net SECRET (constant HR_PAD_V1_1 "(1 - SECRET2)"))')),
                         ["SECRET", "SECRET2"])

    def test_facts_that_the_router_reads_stay(self):
        t = tree(self.design)
        self.assertEqual([str(n[1]) for n in find(t, "layer")], ["L1", "L2", "L3"])
        self.assertEqual(find(t, "resolution", "unit"), [["resolution", "um", "10"], ["unit", "um"]])
        self.assertTrue(find(t, "use_via")[0][1].endswith("_600:300_um"))  # the drill
        self.assertIn(["rule", ["width", "200"], ["clearance", "150"], ["clearance", "50", ["type", "smd_smd"]]], find(t, "rule"))
        self.assertEqual(sorted(str(n[1]) for n in find(t, "class")), ["C1", "kicad_default"])
        self.assertEqual((len(find(t, "plane")), len(find(t, "window")), len(find(t, "wire"))), (1, 2, 1))
        self.assertEqual(find(t, "wire")[0][-1], ["type", "protect"])
        self.assertEqual(find(t, "place")[1][2:], ["5000", "0", "back", "90"])

    def nets(self, *gone):
        return {str(n[1]): [str(p) for p in n[2][1:]] for n in find(tree(self.design, *gone), "net") if len(n) == 3}

    def test_net_pins_keep_their_order_and_their_copy_mark(self):
        nets, pad = self.nets(), self.design.pad_name
        a, b = self.design.net_names["SECRET_A"], self.design.net_names["SECRET B"]
        self.assertEqual(nets[a], [pad("SECRET-1-A-1"), pad("SECRET2-2")])
        self.assertEqual(nets[b][:2], [pad("SECRET-1-2"), pad("SECRET2-A-1")])
        self.assertEqual(len(nets[b]), 4)  # a pin that is not found stays not found
        self.assertIn(self.design.pin_name("2") + "@1", [str(p[-3]) for p in find(tree(self.design), "pin")])

    def test_generated_names_keep_the_order_of_the_originals(self):
        table = rc.name_table("N", ["b", "a", "\u00e9", "Z"] + ["c%d" % i for i in range(9)])
        self.assertEqual(sorted(table, key=table.get), sorted(table, key=lambda s: s.encode()))

    def test_graphic_keepouts(self):
        ids = [str(k[1]) for k in find(tree(self.design), "keepout") if not isinstance(k[1], list)]
        net = self.design.net_names["SECRET_A"].encode().hex()
        self.assertEqual(ids, ["kr_graphic|mask|%s|layer|net=%s" % (self.design.ref_names["SECRET-1"], net),
                               "kr_graphic|copper|board|layer|claim", "kr_graphic|copper|board|layer"])
        self.assertNotIn("net=", self.design.render(frozenset([("net", 0)]))[0])

    def test_removing_a_net_keeps_its_pads_and_drops_its_copper(self):
        t = tree(self.design, ("net", 0))
        self.assertEqual(len(find(t, "place")), 2)
        self.assertEqual(find(t, "wire", "plane"), [])
        self.assertEqual([str(n[1]) for n in find(t, "class")], ["kicad_default"])
        self.assertEqual([str(c[2]).split()[1] for c in find(t, "constant")], ["-", "-"])

    def test_removing_a_part_drops_its_pins_and_its_library(self):
        t = tree(self.design, ("part", 1))
        self.assertEqual(len(find(t, "image")), 1)
        self.assertNotIn(self.design.ref_names["SECRET2"], str(t))
        self.assertEqual(find(tree(self.design, ("part", 0), ("part", 1)), "component", "image"), [])

    def pad_layers(self, *gone):
        """{part: board layers with a pad}, by the mirror rule of DsnReader::read_placement."""
        t = tree(self.design, *gone)
        names = [str(n[1]) for n in find(t, "layer")]
        images = {str(i[1]): str(find(i, "pin")[0][1]) for i in find(t, "image")}
        stacks = {str(p[1]): [names.index(str(s[1][1])) for s in find(p, "shape")] for p in find(t, "padstack")}
        return {str(place[1]): [names[len(names) - 1 - i if place[4] == "back" else i] for i in stacks[images[str(c[1])]]]
                for c in find(t, "component") for place in find(c, "place")}

    def test_removing_a_layer_keeps_the_copper_of_a_part_on_the_back(self):
        front, back = self.design.ref_names["SECRET-1"], self.design.ref_names["SECRET2"]
        self.assertEqual(self.pad_layers(), {front: ["L1"], back: ["L3"]})
        self.assertEqual(self.pad_layers(("layer", 1)), {front: ["L1"], back: ["L3"]})
        self.assertEqual(self.pad_layers(("layer", 0)), {front: [], back: ["L3"]})
        self.assertEqual(self.pad_layers(("layer", 2)), {front: ["L1"], back: []})

    def test_removing_a_layer_moves_the_ordinals_of_pad_rules(self):
        t = tree(self.design, ("layer", 0))
        bodies = [rc.parse_dsn(str(c[2]))[0] for c in find(t, "constant")]
        self.assertEqual([[s[1] for s in b[2:]] for b in bodies], [["0", "hole"], ["0"]])
        self.assertEqual(find(t, "wire"), [])
        self.assertEqual(find(tree(self.design, ("layer", 1)), "plane"), [])
        self.assertEqual(len(find(tree(self.design, ("layer", 1)), "constant")), 1)

    def test_the_outline_becomes_its_box(self):
        self.assertEqual(len(find(tree(self.design), "boundary")), 2)
        self.assertEqual(find(tree(self.design, ("outline", 0)), "boundary"),
                         [["boundary", ["rect", "pcb", "-1000", "-1000", "20000", "9000"]]])

    def test_size(self):
        size = self.design.size(frozenset([("part", 0), ("item", 0)]))
        self.assertEqual((size["nets"], size["parts"], size["pads"], size["layers"]), (2, 1, 3, 3))
        self.assertEqual(size["other_objects"], self.design.size()["other_objects"] - 1)

    def test_a_file_that_is_not_a_design(self):
        for text in ("", "(session x)", "(pcb x (unit furlong))"):
            with self.assertRaises(ValueError):
                rc.Design(text)


class Options(unittest.TestCase):
    def test_names_in_options_are_replaced(self):
        design = rc.Design(SMALL, ["--grid-um", "50", "--no-cleanup", "--fab-tier", "hdi", "--skip-net", "SECRET_A",
                                   "--net-width-um", "SECRET*=300", "--class-clearance-um", "SECRET_d=400",
                                   "--class-width-um", "Default=500", "--net-width-um", "none=1"])
        a, b = design.net_names["SECRET_A"], design.net_names["SECRET B"]
        plain = ["--grid-um", "50", "--no-cleanup", "--fab-tier", "hdi"]
        self.assertEqual(design.render()[1],
                         plain + ["--skip-net", a, "--net-width-um", b + "=300", "--net-width-um", a + "=300",
                                  "--class-clearance-um", "C1=400", "--class-width-um", "kicad_default=500"])
        self.assertEqual(design.render(frozenset([("net", 0)]))[1],
                         plain + ["--net-width-um", b + "=300", "--class-width-um", "kicad_default=500"])

    def test_an_option_that_could_leak_a_name_is_refused(self):
        for args in (["--only-nets", "SECRET"], ["--plan", "/home/SECRET/plan.json"], ["stray"], ["--threads", "2"],
                     ["--net-width-um", "SECRET"], ["--skip-net"], ["--time-limit-s", "5"]):
            with self.assertRaises(rc.CaseError):
                rc.Design(SMALL, args)


class Failure(unittest.TestCase):
    def test_the_first_open_connection_or_the_one_asked_for(self):
        outcome = (2, report(("A", "U1-1", "not checked (time limit)"), ("B", "U1-2", "static"), ("C", "U1-3", "no terminal")), "")
        self.assertEqual(rc.find_failure(outcome)["net"], "B")
        self.assertEqual(rc.find_failure(outcome, net="C")["pad"], "U1-3")
        self.assertEqual(rc.find_failure(outcome, pad="U1-3")["net"], "C")
        with self.assertRaisesRegex(rc.CaseError, "matches"):
            rc.find_failure(outcome, net="A")
        with self.assertRaisesRegex(rc.CaseError, "no open connection$"):
            rc.find_failure((0, report(), ""))

    def test_the_cause_must_stay(self):
        failure = rc.find_failure((2, report(("B", "U1-2", "static")), ""))
        self.assertTrue(rc.same_failure(failure, (2, report(("A", "U9-1", "static"), ("B", "U1-2", "static")), "")))
        for other in (("B", "U1-2", "no terminal"), ("B", "U1-3", "static"), ("C", "U1-2", "static")):
            self.assertFalse(rc.same_failure(failure, (2, report(other), "")))
        self.assertFalse(rc.same_failure(failure, (None, {}, "")))
        missed = report(("B", "U1-2", "static"))
        missed["unrouted_details"][0]["explain"][0]["blockers"] = []
        self.assertFalse(rc.same_failure(failure, (2, missed, "")))

    def test_an_error_is_known_by_its_exit_and_fault_code(self):
        failure = rc.find_failure((1, {}, "error: x: input.geometry: coordinate out of range"))
        self.assertEqual(failure, {"kind": "error", "exit_code": 1, "fault": "input.geometry"})
        self.assertTrue(rc.same_failure(failure, (1, {}, "error: y: input.geometry: other text")))
        self.assertFalse(rc.same_failure(failure, (1, {}, "error: input.limit")))
        self.assertFalse(rc.same_failure(failure, (-11, {}, "input.geometry")))
        self.assertFalse(rc.same_failure(failure, (1, report(("B", "U1-2", "static")), "input.geometry")))

    def test_runs_that_show_no_failure(self):
        with self.assertRaisesRegex(rc.CaseError, "timeout"):
            rc.find_failure((None, {}, ""))
        with self.assertRaisesRegex(rc.CaseError, "exit 64"):
            rc.find_failure((64, {}, "error: unknown option"))


class Reduction(unittest.TestCase):
    """The search, with a rule in place of the router."""

    def setUp(self):
        self.design = rc.Design(walled_board(60))
        self.failure = {"kind": "open", "net": "PRIVATE_N0", "pad": "PRIVATE_A0-1", "blockers": ["PRIVATE_N7"]}
        self.order = self.design.reduction_order(self.failure)
        self.calls, self.lock = 0, threading.Lock()

    def reduce(self, needs, limit=1000, jobs=1):
        wanted = [self.design.net_names[n] for n in needs]

        def check(text, options):
            with self.lock:
                self.calls += 1
            return {str(n[1]) for n in find(rc.parse_dsn(text), "net")}.issuperset(wanted)

        reducer = rc.Reducer(self.design, self.order, check, limit, jobs)
        return reducer, reducer.run()

    def test_only_what_the_failure_needs_is_left(self):
        reducer, complete = self.reduce(["PRIVATE_N7", "PRIVATE_N41"])
        size = self.design.size(reducer.gone)
        self.assertTrue(complete)
        self.assertEqual((size["nets"], size["parts"], size["layers"], size["other_objects"]), (3, 1, 1, 0))
        self.assertIn(("outline", 0), reducer.gone)

    def test_the_order_puts_the_failure_last(self):
        self.assertNotIn(("net", 0), self.order["net"])
        self.assertNotIn(("part", 0), self.order["part"])
        self.assertEqual(self.order["net"][:2], [("net", 7), ("net", 1)])
        self.assertEqual(self.order["part"][0], ("part", 1))
        self.assertEqual(len(self.design.reduction_order({"kind": "error"})["net"]), 60)

    def test_jobs_change_neither_the_case_nor_the_count(self):
        for limit in (15, 1000):
            runs = [self.reduce(["PRIVATE_N7", "PRIVATE_N41"], limit, jobs)[0] for jobs in (1, 3, 8)]
            self.assertEqual(len({(r.gone, r.trials) for r in runs}), 1)
        self.assertGreater(runs[0].trials, 15)

    def test_the_trial_limit_keeps_the_best_case_so_far(self):
        reducer, complete = self.reduce(["PRIVATE_N41"], limit=9)
        self.assertFalse(complete)
        self.assertEqual((reducer.trials, self.calls), (9, 9))
        self.assertLess(self.design.size(reducer.gone)["nets"], 60)
        self.assertNotIn(("net", 41), reducer.gone)

    def test_order_of_items(self):
        design = rc.Design(SMALL)
        order = design.reduction_order({"kind": "open", "net": "SECRET_A", "pad": "SECRET-1-A-1"})
        self.assertEqual(sorted(order["item"]), [("item", i) for i in range(len(design.items))])
        self.assertEqual(order["net"], [("net", 1)])


class Command(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.dir = Path(tmp.name)
        self.board = self.dir / "PRIVATE.dsn"
        self.board.write_text(walled_board(30), encoding="utf-8")
        self.base = [self.board, "--router", "r", "--out", self.dir / "case"]

    def run_main(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = rc.main([str(a) for a in args])
        return code, out.getvalue(), err.getvalue()

    @staticmethod
    def run_tree(cmd, timeout):
        """A router that leaves the first net open on each board."""
        if cmd[1] == "--version":
            return 0, "hyperroute test\n", ""
        text = Path(cmd[cmd.index("--input") + 1]).read_text(encoding="utf-8")
        net = str(find(rc.parse_dsn(text), "net")[0][1])
        opened = report((net, "PRIVATE_A0-1" if "PRIVATE" in text else "U01-P1", "static"))
        Path(cmd[cmd.index("--report") + 1]).write_text(json.dumps(opened), encoding="utf-8")
        return 2, "", ""

    def test_the_files_of_a_case(self):
        names = self.dir / "names.json"
        with mock.patch.object(rc.rt, "run_tree", self.run_tree):
            code, out, err = self.run_main(*self.base, "--names", names, "--", "--grid-um", "50")
        self.assertEqual(code, 0, err)
        self.assertIn("1 nets", err)
        text = (self.dir / "case" / "case.dsn").read_text(encoding="utf-8")
        record = json.loads((self.dir / "case" / "case.json").read_text(encoding="utf-8"))
        self.assertNotIn("PRIVATE", text + json.dumps(record))
        self.assertEqual(record["command"][-2:], ["--grid-um", "50"])
        self.assertEqual(record["failure"], {"kind": "open", "net": "N01", "pad": "U01-P1", "cause": "static",
                                             "has_blockers": True})
        self.assertEqual((record["before"]["nets"], record["after"]["nets"]), (30, 1))
        self.assertEqual(record["stopped"], "no more units can go")
        with zipfile.ZipFile(self.dir / "case" / "case.zip") as z:
            self.assertEqual(z.read("case.dsn").decode(), text)
            self.assertEqual({i.date_time for i in z.infolist()}, {(1980, 1, 1, 0, 0, 0)})
        self.assertEqual(json.loads(names.read_text(encoding="utf-8"))["nets"]["N01"], "PRIVATE_N0")
        self.assertIn("wrote", out)

    def test_bad_command_lines(self):
        (self.dir / "full").mkdir()
        (self.dir / "full" / "x").write_text("", encoding="utf-8")
        for args in ([], self.base[:-1] + [self.dir / "full"], self.base[:-1] + [self.board], self.base + ["--jobs", "0"],
                     self.base + ["--names", self.dir / "case" / "names.json"]):
            self.assertEqual(self.run_main(*args)[0], 64)
        self.assertEqual(self.run_main("--help")[0], 0)

    def refused(self, *outcomes):
        """The error text when the router gives these outcomes, the last one again and again."""
        runs = iter(outcomes[:-1])
        with mock.patch.object(rc.Router, "version", lambda _: "v"), \
                mock.patch.object(rc.Router, "route", lambda *_: next(runs, outcomes[-1])):
            code, _, err = self.run_main(*self.base)
        self.assertEqual(code, 1)
        self.assertFalse((self.dir / "case").exists())
        return err

    def test_refusals_write_nothing(self):
        opened = (2, report(("PRIVATE_N0", "PRIVATE_A0-1", "static")), "")
        fine = (0, report(), "")
        self.assertIn("no open connection", self.refused(fine))
        self.assertIn("names are replaced", self.refused(opened, fine))
        with mock.patch.object(rc, "unknown_words", lambda _: ["x"]):
            self.assertIn("not generated", self.refused(opened, (2, report(("N01", "U01-P1", "static")), "")))
        self.board.write_text("(pcb", encoding="utf-8")
        self.assertIn("cannot read the design", self.refused(opened))
        with mock.patch.object(rc.rt, "run_tree", lambda *_: (1, "", "")):
            self.assertIn("cannot run the router", self.run_main(*self.base)[2])

    def test_an_error_case(self):
        with mock.patch.object(rc.Router, "version", lambda _: "v"), \
                mock.patch.object(rc.Router, "route", lambda *_: (-11, {}, "")):
            code, out, _ = self.run_main(*self.base)
        self.assertEqual(code, 0)
        self.assertIn("stops with exit -11", out)
        record = json.loads((self.dir / "case" / "case.json").read_text(encoding="utf-8"))
        self.assertEqual(record["failure"], {"kind": "error", "exit_code": -11, "fault": ""})

    def test_a_kicad_board_brings_its_rules_and_pours(self):
        def prepare(board, outdir, keep_pours):
            Path(outdir, "x.dsn").write_text("(pcb x)", encoding="utf-8")
            return ("stripped", os.path.join(outdir, "x.dsn")) + ((["GND"],) if keep_pours else ())

        with mock.patch.object(rc.rt, "prepare", prepare), \
                mock.patch.object(rc.rt, "project_rules", lambda _: ["--min-clearance-um", "150"]):
            self.assertEqual(rc.load_board(Path("b.kicad_pcb"), False), ("(pcb x)", ["--min-clearance-um", "150"]))
            self.assertEqual(rc.load_board(Path("b.kicad_pcb"), True)[1][2:], ["--skip-net", "GND"])

    def test_a_slow_trial_counts_as_a_lost_failure(self):
        router = rc.Router("r", 1, 5)
        with mock.patch.object(rc.rt, "run_tree", lambda *_: (None, "", "")):
            self.assertEqual(router.route("(pcb)", []), (None, {}, ""))
        self.assertEqual(router.timeouts, 1)


@unittest.skipUnless(ROUTER, "KR_ROUTER is not set")
class WithTheRouter(unittest.TestCase):
    def test_a_500_net_board_with_one_walled_pad(self):
        with tempfile.TemporaryDirectory() as tmp:
            board, out = Path(tmp, "PRIVATE.dsn"), Path(tmp, "case")
            board.write_text(walled_board(), encoding="utf-8")
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()) as err:
                code = rc.main([str(board), "--router", ROUTER, "--out", str(out), "--jobs", "2", "--threads", "1"])
            self.assertEqual(code, 0, err.getvalue())
            record = json.loads((out / "case.json").read_text(encoding="utf-8"))
            text = (out / "case.dsn").read_text(encoding="utf-8")
        self.assertEqual(record["before"]["nets"], 500)
        self.assertLess(record["after"]["nets"], 20)
        self.assertNotIn("PRIVATE", text)
        self.assertEqual(record["stopped"], "no more units can go")
        # A fresh run of the case shows the failure that the record names.
        self.assertTrue(rc.same_failure(record["failure"], rc.Router(ROUTER, 1, 60).route(text, [])))

    def test_new_names_do_not_change_the_route(self):
        router, board = rc.Router(ROUTER, 1, 60), walled_board(40)
        before, after = router.route(board, [])[1], router.route(*rc.Design(board).render())[1]
        for key in ("connections", "connections_routed", "expansions", "searches", "grid_nx", "grid_ny"):
            self.assertEqual(before[key], after[key], key)
        self.assertEqual((before["connections"], before["connections_routed"]), (40, 39))

    def test_a_board_that_routes_gives_no_case(self):
        with tempfile.TemporaryDirectory() as tmp:
            board = Path(tmp, "b.dsn")
            board.write_text(walled_board(20, routable=True), encoding="utf-8")
            with contextlib.redirect_stderr(io.StringIO()) as err:
                self.assertEqual(rc.main([str(board), "--router", ROUTER, "--out", str(Path(tmp, "case"))]), 1)
            self.assertIn("no open connection", err.getvalue())


if __name__ == "__main__":
    unittest.main()
