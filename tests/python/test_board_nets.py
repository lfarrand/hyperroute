# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""The net of a pad, a track, a via and a zone in a board file (Plan item 375).

KiCad 10 writes `(net "GND")`. Older files have `(net 1 "GND")` on a pad, and `(net 1)` on copper.
The live test saves the board of these tests with KiCad 10 and compares the facts.
"""
import contextlib
import io
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import board_fact_verify as bfv  # noqa: E402
import heldout_corpus  # noqa: E402
import kicad_noswig as ns  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402
import native_roundtrip_check as native  # noqa: E402
import placement_eval  # noqa: E402
import qualify_optional_modes as qualify  # noqa: E402
import verify_power_refill as power  # noqa: E402

REQUIRE_LIVE = os.environ.get("KR_REQUIRE_LIVE") == "1"
# Names that a reader can take for a number, for no net, or for more than one token. The number of
# net "42" is not 42, and 42 is the number of another net.
NETS = {1: "GND", 2: "0", 3: "42", 4: "A net with spaces", 5: "/BUS[1]{slash}SIG[0]", 6: "DATA[0]",
        7: 'He said "x"', 42: "OTHER"}


def quote(name):
    return '"%s"' % name.replace("\\", "\\\\").replace('"', '\\"')


def uid(n):
    return '(uuid "00000000-0000-4000-8000-%012d")' % n


def board(form):
    """One row for each net: two pads, with a track, a via and a track between them. A zone has GND.

    form(kind, number, name) gives the text of the net of one item."""
    pads, copper = [], []
    for row, (num, name) in enumerate(NETS.items()):
        y = 5 + 3 * row
        for side, x in enumerate((5, 25)):
            pads.append('(pad "%d" smd rect (at %d %d) (size 1 1) (layers "%s") %s %s)' % (
                2 * row + side + 1, x, y, ("F.Cu", "B.Cu")[side], form("pad", num, name), uid(100 + 2 * row + side)))
        net = form("track", num, name)
        copper += [
            '(segment (start 5 %d) (end 15 %d) (width 0.25) (layer "F.Cu") %s %s)' % (y, y, net, uid(200 + row)),
            '(segment (start 15 %d) (end 25 %d) (width 0.25) (layer "B.Cu") %s %s)' % (y, y, net, uid(300 + row)),
            '(via (at 15 %d) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") %s %s)' % (
                y, form("via", num, name), uid(400 + row))]
    pads.append('(pad "98" smd rect (at 35 5) (size 1 1) (layers "F.Cu") %s %s)' % (form("pad", 0, ""), uid(98)))
    pads.append('(pad "99" smd rect (at 35 8) (size 1 1) (layers "F.Cu") %s)' % uid(99))
    table = " ".join('(net %d %s)' % (n, quote(name)) for n, name in [(0, ""), *NETS.items()])
    old = "(net 1)" in form("track", 1, "GND")
    return '''(kicad_pcb (version %s) (generator "pcbnew") (generator_version "%s")
  (general (thickness 1.6)) (paper "A4")
  (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
  %s
  (footprint "t:u" (layer "F.Cu") %s (at 0 0)
    (property "Reference" "U1" (at 0 0 0) (layer "F.Cu") %s)
    (property "Value" "V" (at 0 0 0) (layer "F.Cu") %s)
    %s)
  (gr_rect (start 0 0) (end 40 40) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts") %s)
  %s
  (zone %s (layer "B.Cu") %s (hatch edge 0.5) (connect_pads (clearance 0.2)) (min_thickness 0.2)
    (fill (thermal_gap 0.3) (thermal_bridge_width 0.3)) (polygon (pts (xy 1 1) (xy 39 1) (xy 39 39) (xy 1 39)))))
''' % ("20241229" if old else "20260206", "9.0" if old else "10.0", table if old else "", uid(1), uid(2), uid(3),
       "\n    ".join(pads), uid(4), "\n  ".join(copper), form("zone", 1, "GND"), uid(5))


def old_form(kind, num, name):
    if kind == "pad":
        return "(net %d %s)" % (num, quote(name))
    return "(net %d)" % num + (" (net_name %s)" % quote(name) if kind == "zone" else "")


def new_form(kind, num, name):
    return "(net %s)" % quote(name)


def facts_of(text):
    return bfv.extract_native_board_facts(pcb_text=text, board_name="b")


def nets_of(facts, kind):
    if kind == "pad":
        return [p["net"] for p in sorted(facts["pads"], key=lambda p: int(p["pad_number"]))]
    if kind == "zone":
        return [z["net"] for z in facts["zones"]]
    return [i["net"] for i in facts["copper_items"] if i["kind"] == kind]


PLAIN = [rt.plain_net_name(n) for n in NETS.values()]


class BoardFacts(unittest.TestCase):
    maxDiff = None

    def test_the_two_forms_give_the_same_facts(self):
        old, new = facts_of(board(old_form)), facts_of(board(new_form))
        for facts in (old, new):
            self.assertEqual(nets_of(facts, "pad"), [n for n in PLAIN for _ in "ab"] + ["", ""])
            self.assertEqual(nets_of(facts, "via"), PLAIN)
            self.assertEqual(nets_of(facts, "track"), [n for n in PLAIN for _ in "ab"])
            self.assertEqual(nets_of(facts, "zone"), ["GND"])
            # The track, the via and the other track connect the two pads of each net.
            self.assertEqual({net: len(g) for net, g in facts["pad_groups_by_net"].items() if net},
                             {net: 1 for net in PLAIN})
        self.assertEqual(json.dumps(old, sort_keys=True), json.dumps(new, sort_keys=True))
        self.assertIn("/BUS[1]/SIG[0]", PLAIN)

    def test_a_file_with_both_forms(self):
        for names_only in ("pad", "track", "via", "zone"):
            with self.subTest(names_only=names_only):
                text = board(lambda kind, num, name: (new_form if kind == names_only else old_form)(kind, num, name))
                if names_only == "track":  # board() writes the net table for a file with old tracks only
                    table = "(paper \"A4\") " + " ".join("(net %d %s)" % (n, quote(v)) for n, v in NETS.items())
                    text = text.replace('(paper "A4")', table)
                self.assertEqual(json.dumps(facts_of(text)), json.dumps(facts_of(board(old_form))))

    def test_an_open_connection_of_a_kicad_10_board_is_a_finding(self):
        question = {"question_id": "open", "suite": "pcb_qa", "score_dimension": "factual", "polarity": "negative",
                    "query": {"kind": "pads_connected", "net": "GND", "pad_a": {"label": "U1-1"},
                              "pad_b": {"label": "U1-2"}}, "proposed_claim": {"connected": True}, "expected": {
                        "action": "refuse", "refusal_reason": "visually_plausible_disconnected_route"}}
        whole = board(new_form).replace('(zone (net "GND")', '(zone (net "42")')
        via = '(via (at 15 5) (size 0.6) (drill 0.3) (layers "F.Cu" "B.Cu") (net "GND") %s)' % uid(400)
        self.assertIn(via, whole)
        result = bfv.evaluate_question(question, facts_of(whole))
        self.assertEqual(result["actual"]["action"], "answer")
        self.assertFalse(result["correct"])
        result = bfv.evaluate_question(question, facts_of(whole.replace(via, "")))
        self.assertTrue(result["correct"], result)
        self.assertEqual(result["native_witness"]["track_layers"], ["B.Cu", "F.Cu"])

    def test_the_name_of_a_zone_has_priority_over_its_number(self):
        # KiCad 10.0.9 also uses the name if the net table has another name for the number.
        for number in (3, 9):
            text = board(old_form).replace('(zone (net 1) (net_name "GND")', '(zone (net %d) (net_name "GND")' % number)
            self.assertIn("(zone (net %d)" % number, text)
            self.assertEqual(nets_of(facts_of(text), "zone"), ["GND"])

    def test_an_unknown_form_gives_a_message(self):
        good = board(new_form)
        for kind, find in (("pad U1-1", '(layers "F.Cu") (net "GND")'), ("segment", '(layer "F.Cu") (net "GND")'),
                           ("via", '(layers "F.Cu" "B.Cu") (net "GND")'), ("zone", '(zone (net "GND")')):
            self.assertIn(find, good)
            bad = good.replace(find, find.replace('(net "GND")', '(net "1" "GND")'), 1)
            with self.subTest(kind=kind), self.assertRaises(ValueError) as caught:
                facts_of(bad)
            self.assertIn(kind, str(caught.exception))
            self.assertIn('(net "1" "GND")', str(caught.exception))

    def test_the_program_prints_the_message_and_stops(self):
        with tempfile.TemporaryDirectory() as tmp:
            pcb, suite = os.path.join(tmp, "b.kicad_pcb"), os.path.join(tmp, "s.json")
            with open(pcb, "w", encoding="utf-8") as f:
                f.write(board(new_form).replace('(net "GND")', "(net)", 1))
            with open(suite, "w", encoding="utf-8") as f:
                json.dump({"questions": []}, f)
            for args in (["--suite", suite], ["--self-test"]):
                err = io.StringIO()
                with contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
                    with self.assertRaises(SystemExit) as stop:
                        bfv.main([*args, "--board", pcb])
                self.assertEqual(stop.exception.code, 2)
                self.assertIn("cannot read the board: pad U1-1: unknown form (net).", err.getvalue())


class ReadNet(unittest.TestCase):
    TABLE = {0: "", 1: "GND", 42: "OTHER"}

    def read(self, text, table=None, **kw):
        node = ns.parse_sexpr("(pad %s)" % text)[0].find("net")
        return ns.read_net(node, self.TABLE if table is None else table, **kw)

    def test_known_forms(self):
        for text, name in (('(net 1 "GND")', "GND"), ("(net 1 GND)", "GND"), ("(net 1)", "GND"), ('(net "GND")', "GND"),
                           ("(net GND)", "GND"), ("(net +3V3)", "+3V3"), ('(net "42")', "42"), ("(net 42)", "OTHER"),
                           ('(net "0")', "0"), ("(net 0)", ""), ('(net 1 "7")', "7"), ('(net "1.5")', "1.5"),
                           ('(net "A b [1]")', "A b [1]"), ("(net 7)", "")):
            with self.subTest(text=text):
                self.assertEqual(self.read(text), name)
        self.assertEqual(self.read("(net 0)", {}), "")

    def test_no_net_is_not_a_net_without_a_name(self):
        self.assertIsNone(self.read("(at 1 2)"))
        self.assertEqual(self.read('(net "")'), "")
        self.assertEqual(self.read('(net 0 "")'), "")
        self.assertEqual(self.read('(net 5 "")'), "")

    def test_the_name_of_a_zone(self):
        # KiCad 10.0.9 reads these the same way.
        for text, zone_name, name in (("(net 1)", "GND", "GND"), ("(net 7)", "GND", "GND"), ("(net 1)", "VCC", "VCC"),
                                      ('(net "GND")', "VCC", "VCC"), ("(net 1)", "", ""), ("(at 1 2)", "GND", "GND"),
                                      ("(net 1)", None, "GND")):
            with self.subTest(text=text, zone_name=zone_name):
                self.assertEqual(self.read(text, net_name=zone_name), name)

    def test_unknown_forms(self):
        for text in ("(net)", '(net "1" "GND")', '(net GND "X")', "(net 1.5)", "(net -1)", "(net 1e3)", "(net (x))",
                     "(net 1 (x))", '(net 1 "GND" "X")', '(net 1.5 "GND")'):
            for zone_name in (None, "GND"):
                with self.subTest(text=text, zone_name=zone_name), self.assertRaises(ValueError) as caught:
                    self.read(text, where="track", net_name=zone_name)
                self.assertTrue(str(caught.exception).startswith("track: unknown form %s" % text.replace("(x)", "(...)")),
                                caught.exception)

    def test_an_unknown_form_in_a_tree_of_lists(self):
        for text, form in (("(net (x))", "(net (...))"), ('(net "1" "GND")', '(net "1" "GND")')):
            with self.subTest(text=text), self.assertRaises(ValueError) as caught:
                ns.read_net(rt.sexpr_parse(text)[0], self.TABLE, where="pad")
            self.assertTrue(str(caught.exception).startswith("pad: unknown form %s." % form), caught.exception)

    def test_the_same_result_as_the_other_two_readers(self):
        # native_roundtrip_check has the rules of src/kicad_pcb.cpp.
        table = " ".join("(net %d %s)" % (n, quote(v)) for n, v in self.TABLE.items())
        for text in ('(net 1 "GND")', "(net 1)", '(net "GND")', '(net "42")', "(net 42)", '(net "0")', '(net "")',
                     '(net 0 "")', '(net 1 "7")', "(net GND)", '(net "A b [1]{slash}C")', '(net "a\\\\b")', "(at 1 2)"):
            pcb = ('(kicad_pcb (version 20241229) (layers (0 "F.Cu" signal) (2 "B.Cu" signal)) %s (footprint "a" '
                   '(layer "F.Cu") (at 0 0) (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") %s)))' % (table, text))
            with self.subTest(text=text):
                name = self.read(text) or ""
                self.assertEqual(ns.parse_board(pcb)["pads"][0]["net"], name)
                node = native.parse_kicad_sexpr(pcb).find("footprint").find("pad").find("net")
                self.assertEqual(native._resolve_net(node, None, self.TABLE)[1], name)
                self.assertEqual(facts_of(pcb)["pads"][0]["net"], rt.plain_net_name(name))


class OtherTools(unittest.TestCase):
    """A quoted name that contains only digits is a name, also if a net has that number."""

    MIXED = staticmethod(lambda: board(old_form).replace("(net 3)", '(net "42")').replace("(net 2)", '(net "0")'))

    def test_verify_power_refill(self):
        for text in (board(old_form), board(new_form), self.MIXED()):
            parsed = power.parse_kicad_pcb_text(text)
            self.assertEqual([s["net"] for s in parsed["segments"]], [n for n in NETS.values() for _ in "ab"])
            self.assertEqual([v["net"] for v in parsed["vias"]], list(NETS.values()))
            self.assertEqual([p["net"] for p in parsed["pads"]][-2:], ["", ""])

    def test_qualify_optional_modes(self):
        with tempfile.TemporaryDirectory() as tmp:
            pcb = os.path.join(tmp, "b.kicad_pcb")
            for text in (board(old_form), board(new_form), self.MIXED()):
                with open(pcb, "w", encoding="utf-8") as f:
                    f.write(text)
                self.assertEqual(qualify.extract_per_net_copper(pcb),
                                 {n: {"segments": 2, "vias": 1} for n in NETS.values()})
            with open(pcb, "w", encoding="utf-8") as f:
                f.write(board(new_form).replace('"F.Cu" "B.Cu") (net "GND")', '"F.Cu" "B.Cu") (net)', 1))
            with self.assertRaisesRegex(ValueError, r"^via: unknown form \(net\)"):
                qualify.extract_per_net_copper(pcb)

    def test_heldout_corpus(self):
        def key(text):
            return heldout_corpus._pad_net_key(rt.sexpr_parse('(pad "1" smd rect %s)' % text)[0])
        for text, name in (('(net "0")', "0"), ("(net 0)", ""), ('(net 0 "")', ""), ('(net "")', ""), ("", ""),
                           ('(net 3 "")', "__net_3"), ('(net 2 "0")', "0"), ('(net "A{slash}B[0]")', "A/B[0]"),
                           ('(net 3 "GND")', "GND"), ("(net 3 GND)", "GND"), ('(net "42")', "42")):
            with self.subTest(text=text):
                self.assertEqual(key(text), name)
        old, new = (heldout_corpus.extract_board_geometry(board(f)) for f in (old_form, new_form))
        self.assertNotEqual(old.pop("sha256"), new.pop("sha256"))
        self.assertEqual(old, new)

    def test_placement_eval(self):
        for text in (board(old_form), board(new_form), self.MIXED()):
            parsed = placement_eval.parse_kicad_pcb(text)
            self.assertEqual([s.net for s in parsed.segments], [n for n in PLAIN for _ in "ab"])
            self.assertEqual([v.net for v in parsed.vias], PLAIN)
        self.assertFalse(placement_eval.parse_kicad_pcb(board(old_form)).uses_kicad10_named_nets)
        self.assertTrue(placement_eval.parse_kicad_pcb(self.MIXED()).uses_kicad10_named_nets)
        # An empty name is also the form of KiCad 10.
        for text, result in (('(net "")', ("", True)), ("(net 0)", ("", False)), ('(net "0")', ("0", True))):
            node = placement_eval.parse_sexpr_spans(text)[0]
            self.assertEqual(placement_eval._resolve_net_from_node(node, {}), result)

    def test_the_list_parser_marks_a_quoted_atom(self):
        node = rt.sexpr_parse('(net "42" 42 "a \\"b\\"")')[0]
        self.assertEqual(node, ["net", "42", "42", 'a "b"'])
        self.assertEqual([getattr(a, "quoted", False) for a in node], [False, True, False, True])


@unittest.skipUnless(shutil.which("kicad-cli") or REQUIRE_LIVE, "KiCad is not installed")
class Live(unittest.TestCase):
    def test_kicad_10_saves_the_board_and_the_facts_stay_the_same(self):
        with tempfile.TemporaryDirectory() as tmp:
            for form in (old_form, new_form):
                pcb = os.path.join(tmp, "b.kicad_pcb")
                with open(pcb, "w", encoding="utf-8") as f:
                    f.write(board(form))
                run = subprocess.run(["kicad-cli", "pcb", "upgrade", "--force", pcb], capture_output=True, text=True)
                self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
                with open(pcb, encoding="utf-8") as f:
                    saved = f.read()
                self.assertIn('(net "42")', saved)
                self.assertNotIn('(net 3', saved)
                before, after = facts_of(board(form)), facts_of(saved)
                for facts in (before, after):  # KiCad writes the items in its own order
                    facts["copper_items"].sort(key=lambda i: json.dumps(i, sort_keys=True))
                self.assertEqual(json.dumps(before, sort_keys=True), json.dumps(after, sort_keys=True))


if __name__ == "__main__":
    unittest.main()
