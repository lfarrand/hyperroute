# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Plan item 351: the table of KiCad rule types agrees with the KiCad 10 manual and with the plugin."""
import json
import os
import re
import sys
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import kicad_roundtrip as kr

MANUALS = ("/usr/share/doc/kicad/help/en/pcbnew.html",
           "C:/Program Files/KiCad/10.0/share/doc/kicad/help/en/pcbnew.html",
           "/Applications/KiCad/KiCad.app/Contents/SharedSupport/help/en/pcbnew.html")
MANUAL = next((p for p in MANUALS if os.path.isfile(p)), None)


def read(*parts):
    with open(os.path.join(ROOT, *parts), encoding="utf-8") as f:
        return f.read()


def fixture():
    return json.loads(read("tests", "fixtures", "kicad_rules", "kicad10_rule_types.json"))


def table():
    """{type: (stages, origin, arguments that the router applies)} from the C++ table."""
    source = read("src", "kicad_rule_support.cpp")
    body = source[source.index("kTable[] = {"):]
    body = body[:body.index("\n};")]
    rows = {}
    for row in re.split(r"\n    \{(?=\")", body)[1:]:
        kind, _, stages, origin = re.match(
            r'"(\w+)",\s*"([^"]*)",\s*"(\w*)",\s*RuleOrigin::(\w+)', row).groups()
        cells = re.findall(r'kNone|Cell\{("[^"]*"|\w+)', row)
        rows[kind] = (stages, origin, cells[1].strip('"') if len(cells) == 3 else "")
    return rows


class TestRuleTable(unittest.TestCase):
    def test_table_reader(self):
        rows = table()
        self.assertEqual({k for k, v in rows.items() if v[1] == "Manual"}, set(fixture()["types"]))
        self.assertEqual(rows["track_width"], ("RA", "Manual", "min opt max"))
        self.assertEqual(rows["courtyard_clearance"], ("PA", "Manual", ""))

    @unittest.skipUnless(MANUAL, "the KiCad manual is not installed")
    def test_manual_has_no_other_type(self):
        with open(MANUAL, encoding="utf-8") as f:
            page = f.read()
        start = page.index("Argument type</th>")
        rows = re.findall(r"<tr>\s*<td[^>]*><p[^>]*><code>(\w+)</code></p></td>\s*<td[^>]*>(.*?)</td>",
                          page[start:page.index("</table>", start)], re.S)
        manual = {kind: re.sub(r"<[^>]+>", " ", args) for kind, args in rows}
        types = fixture()["types"]
        self.assertEqual(set(manual), set(types))
        for kind, args in manual.items():
            bounds = {w for w in re.split(r"[^\w]+", args) if w in ("min", "opt", "max")}
            self.assertEqual(bounds, {w for w in types[kind].split() if w in ("min", "opt", "max")}, kind)


class TestPluginAgrees(unittest.TestCase):
    """The plugin translates rules to router options (custom_rule_floors). It does not read the
    C++ table, so this test compares the two."""

    @staticmethod
    def floors(kind):
        args, notes = [], []
        for condition in ("", "(condition \"A.NetClass == 'HV'\")",
                          "(condition \"A.Type == 'Track' && B.isPlated()\")"):
            with tempfile.TemporaryDirectory() as d:
                path = os.path.join(d, "b.kicad_dru")
                with open(path, "w", encoding="utf-8") as f:
                    f.write('(rule "r" (constraint %s (min 0.5mm)) %s)' % (kind, condition))
                a, n = kr.custom_rule_floors(path)
            args += a
            notes += n
        return args, notes

    def test_types_that_do_not_concern_routing(self):
        types = {k for k, (stages, origin, _) in table().items() if "R" not in stages and origin == "Manual"}
        self.assertEqual(kr.DRU_NOT_ROUTING, types)

    def test_types_that_the_router_applies(self):
        rows = table()
        native = {k for k, row in rows.items() if row[2] and row[1] == "Manual"}
        plugin = {k for k in fixture()["types"] if self.floors(k)[0]}
        # The plugin changes these to board-wide or class minimums. The native path does not read them.
        self.assertEqual(plugin - native, {"edge_clearance", "creepage"})
        # The plugin tells the user that the router does not apply these.
        self.assertEqual(native - plugin, {"disallow", "via_diameter", "hole_size"})

    def test_the_plugin_names_each_routing_type_that_it_does_not_apply(self):
        for kind, (stages, origin, _) in table().items():
            if origin != "Manual":
                continue
            args, notes = self.floors(kind)
            with self.subTest(kind=kind):
                self.assertEqual(bool(args or notes), "R" in stages)


if __name__ == "__main__":
    unittest.main()
