#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Tests of tools/netlist_check.py, the netlist checker that uses KLayout (Plan item 310).

The comparison is tested without KLayout. The extraction needs `klayout`, and one case also needs
`kicad-cli`: those cases skip where the tool is absent, and fail there when KR_REQUIRE_KLAYOUT=1.
The files in fixtures/netlist_check are a board with one open and one short, its Gerber and drill
files and its DRC report, all from KiCad 10.0.9.
"""
import contextlib
import importlib.util
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.normpath(os.path.join(HERE, "..", "..", "tools")))

import kicad_noswig as ns  # noqa: E402
import netlist_check as nc  # noqa: E402

FIXTURE = os.path.join(HERE, "fixtures", "netlist_check")
if not os.path.isdir(FIXTURE):
    FIXTURE = os.path.normpath(os.path.join(HERE, "..", "fixtures", "netlist_check"))
BOARD = os.path.join(FIXTURE, "open_and_short.kicad_pcb")
PLOTS = os.path.join(FIXTURE, "plots")
DRC = os.path.join(FIXTURE, "open_and_short.drc.json")
REQUIRED = os.environ.get("KR_REQUIRE_KLAYOUT") == "1"
HAS_KLAYOUT = importlib.util.find_spec("klayout") is not None
HAS_KICAD = shutil.which("kicad-cli") is not None


def item(name, net, uuid="", kind="pad", at=(0, 0), **extra):
    return {"kind": kind, "uuid": uuid or name, "net": net, "at": {0: at}, "name": name,
            "hole": None, "span": None, **extra}


def entry(uuid, net="", x=0.0, y=0.0):
    return {"uuid": uuid, "description": f"Pad 1 [{net or '<no net>'}] of X", "pos": {"x": x, "y": y}}


def unconnected(*pairs):
    return {"unconnected_items": [{"items": [entry(a), entry(b)]} for a, b in pairs]}


def contact(a, b, short=True):
    text = "Items shorting two nets" if short else "Clearance violation (clearance 0.2000 mm; actual 0.0000 mm)"
    return {"type": "shorting_items" if short else "clearance", "description": text, "items": [a, b]}


def parse(text):
    return ns.parse_board(text)


def run_main(*argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = nc.main(list(argv))
    return code, out.getvalue(), err.getvalue()


class Netlist(unittest.TestCase):
    BOARD = """(kicad_pcb (version 20260206) (generator "t")
      (layers (0 "F.Cu" signal) (4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user))
      (setup (aux_axis_origin 10 20.5))
      (footprint "t:a" (layer "F.Cu") (at 10 10 90) (property "Reference" "U1")
        (pad "1" smd rect (at 1 0 90) (size 1 1) (drill (offset 0.5 0)) (layers "F.Cu") (net "A") (uuid "p1"))
        (pad "2" thru_hole circle (at 0 0) (size 2 2) (drill 1) (layers "*.Cu") (net "B") (uuid "p2"))
        (pad "" np_thru_hole circle (at 3 0) (size 2 2) (drill 2) (layers "*.Cu") (uuid "p3"))
        (pad "4" smd rect (at 5 0) (size 1 1) (layers "F.Mask") (uuid "p4")))
      (segment (start 0 0) (end 4 2) (width 0.2) (layer "B.Cu") (net "A") (uuid "s1"))
      (arc (start 0 0) (mid 1 1) (end 2 0) (width 0.2) (layer "F.Cu") (net "A") (uuid "a1"))
      (via blind (at 7 8) (size 0.5) (drill 0.2) (layers "F.Cu" "In1.Cu") (net "B") (uuid "v1"))
      (zone (net "B") (layer "In1.Cu") (uuid "z1") (polygon (pts (xy 0 0) (xy 9 0) (xy 9 9)))
        (filled_polygon (layer "In1.Cu") (pts (xy 0 0) (xy 9 0) (xy 9 9)))))"""

    def test_items_have_their_layers_points_and_holes(self):
        board = parse(self.BOARD)
        found = {i["uuid"]: i for i in nc.board_items(board)}
        self.assertEqual(sorted(found), ["a1", "p1", "p2", "p3", "s1", "v1", "z1"])  # p4 has no copper
        # The pad is at (10, 9). Its copper is 0.5 mm further along the pad's own x axis.
        self.assertEqual(found["p1"]["at"], {0: (10_000_000, 8_500_000)})
        self.assertIsNone(found["p1"]["hole"])
        self.assertEqual(found["p2"]["at"], {i: (10_000_000, 10_000_000) for i in range(4)})
        self.assertEqual((found["p2"]["hole"], found["p2"]["span"]), ((10_000_000, 10_000_000), (0, 3)))
        self.assertEqual((found["p3"]["hole"], found["p3"]["optional"]), (None, True))
        self.assertEqual(found["s1"]["at"], {3: (2_000_000, 1_000_000)})
        self.assertEqual(found["a1"]["at"], {0: (1_000_000, 1_000_000)})
        self.assertEqual((sorted(found["v1"]["at"]), found["v1"]["span"]), ([0, 1], (0, 1)))
        self.assertEqual(found["z1"]["at"], {1: None})
        self.assertEqual(nc.plot_origin(board), (10_000_000, 20_500_000))

    def test_a_net_tie_names_its_pads(self):
        tied = self.BOARD.replace('(property "Reference" "U1")',
                                  '(property "Reference" "U1") (net_tie_pad_groups "1, 2" "5,4")')
        found = {i["uuid"]: i.get("tie") for i in nc.board_items(parse(tied))}
        self.assertIsNotNone(found["p1"])
        self.assertEqual(found["p1"], found["p2"])
        self.assertIsNone(found["p3"])
        self.assertIsNone({i["uuid"]: i for i in nc.board_items(parse(self.BOARD))}["p1"]["tie"])

    def test_a_board_without_an_origin_plots_from_zero(self):
        self.assertEqual(nc.plot_origin(parse(self.BOARD.replace("(aux_axis_origin 10 20.5)", ""))), (0, 0))

    def test_the_project_has_the_plated_drills_only(self):
        files = [{"path": "a&b.gtl", "role": "copper", "copper_index": 0},
                 {"path": "b.gbl", "role": "copper", "copper_index": 1},
                 {"path": "edge.gm1", "role": "profile"},
                 {"path": "n.drl", "role": "drill", "plating": "non_plated", "span": [0, 1]},
                 {"path": "p.drl", "role": "drill", "plating": "plated", "span": [0, 1]}]
        xml, copper, drills = nc.project_xml({"files": files})
        self.assertEqual((len(copper), [d["path"] for d in drills]), (2, ["p.drl"]))
        self.assertIn("a&amp;b.gtl", xml)
        self.assertIn("<layout-layer>1000/0</layout-layer>", xml)
        self.assertNotIn("n.drl", xml)
        self.assertNotIn("edge.gm1", xml)


class Faults(unittest.TestCase):
    def test_an_open_a_short_and_a_pad_without_copper(self):
        items = [item("R1-1", "A"), item("R2-1", "A"), item("R3-1", "B"), item("R4-1", "C"),
                 item("R5-1", "C"), item("H1-", "", optional=True), item("R6-1", "")]
        opens, shorts, missing = nc.find_faults(items, [{1}, {2}, {2}, {3}, set(), set(), {2}])
        report = nc.report_faults(items, opens, shorts, missing)
        self.assertEqual([(o["net"], o["missing_connections"], [p["pads"] for p in o["pieces"]])
                          for o in report["opens"]],
                         [("A", 1, [["R1-1"], ["R2-1"]]), ("C", 1, [["R4-1"], ["R5-1"]])])
        self.assertEqual(report["shorts"], [{"nets": ["A", "B"], "pads": {"A": ["R2-1"], "B": ["R3-1"]}}])
        self.assertEqual(report["no_copper"], [{"item": "R5-1", "net": "C"}])

    def test_a_through_pad_without_its_plated_hole_is_an_open(self):
        opens, _, _ = nc.find_faults([item("J1-1", "A")], [{1, 2}])
        self.assertEqual(len(opens["A"]), 2)


class Opens(unittest.TestCase):
    def compare(self, items, groups, drc):
        opens, _, _ = nc.find_faults(items, groups)
        return nc.compare_opens(items, groups, opens, drc, nc.Resolver(items))

    def test_the_same_opens(self):
        items = [item(n, "A") for n in "abc"]
        counts, differences = self.compare(items, [{1}, {2}, {3}], unconnected("ab", "bc"))
        self.assertEqual((counts, differences), ({"kicad": 2, "klayout": 2, "same": 2}, []))

    def test_an_open_that_only_kicad_has(self):
        items = [item(n, "A") for n in "ab"]
        counts, differences = self.compare(items, [{1}, {1}], unconnected("ab"))
        self.assertEqual(counts, {"kicad": 1, "klayout": 0, "same": 0})
        self.assertEqual([(d["only"], d["between"], d["cause"]) for d in differences],
                         [("kicad", ["a", "b"], None)])

    def test_an_open_that_only_klayout_has(self):
        items = [item(n, "A") for n in "abc"]
        counts, differences = self.compare(items, [{1}, {2}, {3}], unconnected("ab"))
        self.assertEqual(counts, {"kicad": 1, "klayout": 2, "same": 1})
        self.assertEqual([(d["only"], d["missing_connections"], d["between"]) for d in differences],
                         [("klayout", 1, [["a", "b"], ["c"]])])

    def test_equal_counts_at_different_pads_are_two_differences(self):
        items = [item(n, "A") for n in "abc"]
        counts, differences = self.compare(items, [{1}, {1}, {2}], unconnected("ab"))
        self.assertEqual((counts["kicad"], counts["klayout"], counts["same"]), (1, 1, 0))
        self.assertEqual([d["only"] for d in differences], ["kicad", "klayout"])

    def test_a_copied_part_is_found_by_its_place(self):
        items = [item("a", "A", uuid="u", at=(0, 0)), item("b", "B", uuid="u", at=(5_000_000, 0)),
                 item("c", "B", uuid="w")]
        drc = {"unconnected_items": [{"items": [entry("u", x=4.9), entry("w")]}]}
        counts, differences = self.compare(items, [{1}, {2}, {3}], drc)
        self.assertEqual((counts["same"], differences), (1, []))

    def test_each_fill_of_a_zone_can_be_the_one_that_is_meant(self):
        items = [item("z", "A", uuid="z", kind="zone"), item("z", "A", uuid="z", kind="zone"),
                 item("a", "A"), item("b", "A")]
        # The first fill has pad a on it. Only the second can be the open end.
        counts, differences = self.compare(items, [{1}, {2}, {1}, {3}], unconnected("za", "ab"))
        self.assertEqual((counts["same"], differences), (2, []))

    def test_a_pad_without_copper_is_open_in_both_tools(self):
        items = [item(n, "A") for n in "ab"]
        counts, differences = self.compare(items, [{1}, set()], unconnected("ab"))
        self.assertEqual((counts["same"], differences), (1, []))

    def test_a_report_that_cannot_be_compared_is_an_error(self):
        items = [item(n, "A") for n in "ab"]
        with self.assertRaisesRegex(nc.CheckError, "does not have"):
            self.compare(items, [{1}, {2}], unconnected("ax"))
        with self.assertRaisesRegex(nc.CheckError, "stops its report"):
            self.compare(items, [{1}, {2}], unconnected(*["ab"] * ns.DRC_UNCONNECTED_CAP))


class Shorts(unittest.TestCase):
    def compare(self, items, groups, *contacts):
        _, shorts, _ = nc.find_faults(items, groups)
        return nc.compare_shorts(items, shorts, {"violations": list(contacts)}, nc.Resolver(items))

    def test_the_same_short(self):
        items = [item("a", "A"), item("b", "B")]
        counts, differences = self.compare(items, [{1}, {1}], contact(entry("a", "A"), entry("b", "B")))
        self.assertEqual((counts, differences), ({"kicad": 1, "klayout": 1, "same": 1}, []))

    def test_a_piece_with_many_pairs_is_one_short(self):
        # As on ulx3s: A-B and B-C meet at two different pads of B, through copper without a net.
        items = [item("a", "A"), item("b1", "B"), item("b2", "B"), item("c", "C")]
        counts, differences = self.compare(
            items, [{1}] * 4,
            contact(entry("g1"), entry("a", "A")), contact(entry("b1", "B"), entry("g1"), short=False),
            contact(entry("g2"), entry("b2", "B")), contact(entry("g2"), entry("c", "C")))
        self.assertEqual((counts, differences), ({"kicad": 3, "klayout": 1, "same": 1}, []))

    def cause(self, items, *contacts):
        counts, differences = self.compare(items, [{1}] * len(items), *contacts)
        self.assertEqual((counts["same"], len(differences)), (0, 1))
        self.assertEqual(differences[0]["only"], "klayout")
        return differences[0]["cause"]

    def test_the_causes(self):
        ab = [item("a", "A"), item("b", "B")]
        self.assertEqual(self.cause(ab, contact(entry("g"), entry("a", "A"), short=False),
                                    contact(entry("g"), entry("b", "B"), short=False)), nc.CAUSE_ZERO_GAP)
        # As on watchy: each net touches its own shape, and the two shapes touch each other.
        self.assertEqual(self.cause(ab, contact(entry("g"), entry("a", "A")),
                                    contact(entry("h"), entry("b", "B"), short=False)), nc.CAUSE_CHAIN)
        self.assertEqual(self.cause([item("U8-15", "unconnected-(U8-Pad15)", uuid="p"),
                                     item("U8-15", "unconnected-(U8-Pad15)_1", uuid="q")]), nc.CAUSE_SAME_PAD)
        self.assertEqual(self.cause([item("JP1-1", "A", tie=(0, 0)), item("JP1-2", "B", tie=(0, 0))]),
                         nc.CAUSE_NET_TIE)

    def test_a_short_without_a_known_cause(self):
        self.assertIsNone(self.cause([item("a", "A"), item("b", "B")]))
        # KiCad sees only one end, so the other end stays an open question.
        self.assertIsNone(self.cause([item("a", "A"), item("b", "B")], contact(entry("g"), entry("a", "A"))))
        # The two pads are in different net ties.
        self.assertIsNone(self.cause([item("JP1-1", "A", tie=(0, 0)), item("JP2-2", "B", tie=(1, 0))]))
        # Two pads of different numbers are not an overlap that KiCad permits.
        self.assertIsNone(self.cause([item("U8-15", "unconnected-(U8-Pad15)"),
                                      item("U8-16", "unconnected-(U8-Pad16)")]))

    def test_a_short_that_only_kicad_has(self):
        items = [item("a", "A"), item("b", "B")]
        counts, differences = self.compare(items, [{1}, {2}], contact(entry("a", "A"), entry("b", "B")))
        self.assertEqual(counts, {"kicad": 1, "klayout": 0, "same": 0})
        self.assertEqual([(d["only"], d["cause"]) for d in differences], [("kicad", None)])

    def test_a_small_gap_is_not_a_contact(self):
        near = contact(entry("a", "A"), entry("b", "B"), short=False)
        near["description"] = "Clearance violation (clearance 0.2000 mm; actual 0.0500 mm)"
        items = [item("a", "A"), item("b", "B")]
        self.assertEqual(self.compare(items, [{1}, {2}], near)[0], {"kicad": 0, "klayout": 0, "same": 0})


class CommandLine(unittest.TestCase):
    def row(self, *differences):
        same = {"same": 1, "kicad": 1, "klayout": 1}
        return {"board": "b", "copper_layers": 2, "pads": 3, "opens": [], "shorts": [], "no_copper": [],
                "kicad": {"opens": same, "shorts": same, "differences": list(differences)}}

    def run_with(self, *results, argv=()):
        klayout = mock.Mock(__version__="9.9")
        with mock.patch.object(nc, "load_klayout", return_value=klayout), \
                mock.patch.object(nc, "check_board", side_effect=results) as check:
            result = run_main(*[f"x/b{i}.routed.kicad_pcb" for i in range(len(results))], *argv)
        return (*result, check)

    def test_exit_codes(self):
        known = {"kind": "short", "only": "klayout", "nets": ["A", "B"], "cause": nc.CAUSE_ZERO_GAP}
        unknown = {"kind": "open", "only": "kicad", "net": "A", "cause": None}
        self.assertEqual(self.run_with(self.row(known))[0], 0)
        code, out, _, _ = self.run_with(self.row(known), self.row(known, unknown))
        self.assertEqual(code, 1)
        self.assertIn("| `b` | 2 | 3 | 1 / 1 / 1 | 1 / 1 / 1 | 1 | 1 |", out)
        self.assertIn("short, only in klayout: `A, B`. Copper without a net", out)
        self.assertIn("open, only in kicad: `A`. No cause is known.", out)

    def test_an_item_without_copper_is_a_failure(self):
        # A net with one pad cannot be open, so the comparison with KiCad does not show this.
        row = {**self.row(), "no_copper": [{"item": "R1-1", "net": "A"}]}
        code, out, _, _ = self.run_with(row)
        self.assertEqual(code, 1)
        self.assertIn("- `b`: the files have no copper at `R1-1` (net `A`).", out)

    def test_a_board_that_fails_does_not_hide_the_others(self):
        code, out, err, _ = self.run_with(nc.CheckError("no layer"), self.row())
        self.assertEqual(code, 2)
        self.assertIn("| `b0` | | | not checked: no layer |", out)
        self.assertIn("| `b` | 2 | 3 |", out)
        self.assertIn("no layer", err)

    def test_the_saved_report_is_beside_the_board(self):
        check = self.run_with(self.row(), argv=["--saved-drc"])[3]
        self.assertEqual(check.call_args.kwargs["drc_path"], "x/b0.routed.drc.json")

    def test_the_reports_are_written(self):
        with tempfile.TemporaryDirectory() as tmp:
            js, md = os.path.join(tmp, "o.json"), os.path.join(tmp, "o.md")
            out = self.run_with(self.row(), argv=["--json", js, "--md", md])[1]
            with open(js, encoding="utf-8") as f:
                self.assertEqual(json.load(f)["klayout_version"], "9.9")
            with open(md, encoding="utf-8") as f:
                self.assertEqual(f.read(), out)

    def test_no_klayout_is_a_failure_and_not_a_pass(self):
        with mock.patch.object(nc.importlib, "import_module", side_effect=ImportError("none")):
            code, _, err = run_main(BOARD)
        self.assertEqual(code, 2)
        self.assertIn("pip install klayout", err)

    def test_one_board_for_one_folder(self):
        with self.assertRaises(SystemExit):
            run_main("a", "b", "--gerber-dir", "d")

    def test_a_failed_command_shows_its_error(self):
        with self.assertRaisesRegex(nc.CheckError, r"the test failed \(3\): why"):
            nc._run([sys.executable, "-c", "import sys; sys.stderr.write('why'); sys.exit(3)"], "the test")


@unittest.skipUnless(HAS_KLAYOUT or REQUIRED, "klayout is not installed")
class WithKLayout(unittest.TestCase):
    def check(self, plots=PLOTS, **kwargs):
        return nc.check_board(nc.load_klayout(), BOARD, gerber_dir=plots, **kwargs)

    def copy_of_plots(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        return shutil.copytree(PLOTS, os.path.join(tmp.name, "plots"))

    def test_it_finds_the_open_and_the_short_by_pad(self):
        row = self.check()
        self.assertEqual([(o["net"], [p["pads"] for p in o["pieces"]]) for o in row["opens"]],
                         [("OPEN", [["R2-1"], ["R3-1"]])])
        self.assertEqual(row["shorts"], [{"nets": ["SIG_A", "SIG_B"],
                                          "pads": {"SIG_A": ["R4-1", "R5-1"], "SIG_B": ["R6-1", "R7-1"]}}])
        self.assertEqual(row["no_copper"], [])
        self.assertNotIn("kicad", row)

    def test_it_agrees_with_the_kicad_report(self):
        kicad = self.check(drc_path=DRC)["kicad"]
        self.assertEqual(kicad["opens"], {"same": 1, "kicad": 1, "klayout": 1})
        self.assertEqual((kicad["shorts"]["same"], kicad["shorts"]["klayout"]), (1, 1))
        self.assertEqual(kicad["differences"], [])

    def test_a_referee_that_misses_both_faults_is_found(self):
        with tempfile.TemporaryDirectory() as tmp:
            empty = os.path.join(tmp, "drc.json")
            with open(empty, "w", encoding="utf-8") as f:
                json.dump({"violations": [], "unconnected_items": []}, f)
            row = self.check(drc_path=empty)
        self.assertEqual([(d["kind"], d["only"], d["cause"]) for d in row["kicad"]["differences"]],
                         [("open", "klayout", None), ("short", "klayout", None)])
        self.assertTrue(nc.failed(row))

    def test_a_missing_drill_file_opens_the_net_that_changes_layer(self):
        plots = self.copy_of_plots()
        os.remove(os.path.join(plots, "open_and_short-PTH.drl"))
        opens = {o["net"]: [p["pads"] for p in o["pieces"]] for o in self.check(plots)["opens"]}
        self.assertEqual(sorted(opens), ["GOOD", "OPEN"])
        self.assertIn(["R1-1"], opens["GOOD"])

    def test_folders_that_it_cannot_read(self):
        plots = self.copy_of_plots()
        os.remove(os.path.join(plots, "open_and_short-B_Cu.gbl"))
        with self.assertRaisesRegex(nc.CheckError, r"2 copper layers, the files have \[0\]"):
            self.check(plots)
        with open(os.path.join(plots, "manifest.json"), "w", encoding="utf-8") as f:
            f.write("{}")
        with self.assertRaisesRegex(nc.CheckError, "its own manifest.json"):
            self.check(plots)

    def test_the_point_of_a_fill_is_inside_it(self):
        kdb = nc.load_klayout()
        ring = [(0, 0), (900, 0), (900, 900), (800, 900), (800, 100), (0, 100)]  # its middle is empty
        x, y = nc._inside(kdb, ring)
        self.assertTrue(kdb.Polygon([kdb.Point(*p) for p in ring]).inside(kdb.Point(x, y)))
        self.assertIsNone(nc._inside(kdb, [(0, 0), (1, 0), (2, 0)]))

    def test_a_zone_fill_is_on_the_copper_at_its_place(self):
        def fill(x, y):
            points = " ".join(f"(xy {x + dx} {y + dy})" for dx, dy in ((0, 0), (0.4, 0), (0.4, 0.4), (0, 0.4)))
            return (f'(zone (net "GOOD") (layer "F.Cu") (uuid "z{x}") (polygon (pts {points}))'
                    f' (filled_polygon (layer "F.Cu") (pts {points})))\n')
        with open(BOARD, encoding="utf-8") as f:
            text = f.read().rstrip()[:-1]
        for at, zones in (((103.8, 103.8), []), ((117, 118), [{"item": "zone on F.Cu", "net": "GOOD"}])):
            with tempfile.TemporaryDirectory() as tmp:
                board = os.path.join(tmp, "b.kicad_pcb")
                with open(board, "w", encoding="utf-8") as f:
                    f.write(text + fill(*at) + ")\n")
                row = nc.check_board(nc.load_klayout(), board, gerber_dir=PLOTS)
            self.assertEqual(row["no_copper"], zones)
            self.assertEqual("GOOD" in [o["net"] for o in row["opens"]], bool(zones))

    def test_the_command_line(self):
        code, out, _ = run_main(BOARD, "--gerber-dir", PLOTS)
        self.assertEqual(code, 1)
        self.assertIn("| - / - / 1 | - / - / 1 |", out)
        self.assertEqual(run_main(BOARD, "--gerber-dir", PLOTS, "--saved-drc")[0], 0)

    @unittest.skipUnless(HAS_KICAD or REQUIRED, "kicad-cli is not installed")
    def test_it_plots_and_checks_a_board_with_kicad(self):
        with tempfile.TemporaryDirectory() as tmp:
            board = shutil.copy(BOARD, tmp)
            row = nc.check_board(nc.load_klayout(), board)
        self.assertEqual(row["kicad"]["opens"], {"same": 1, "kicad": 1, "klayout": 1})
        self.assertEqual((row["kicad"]["shorts"]["same"], row["kicad"]["differences"]), (1, []))


if __name__ == "__main__":
    unittest.main()
