# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for tools/kicad_roundtrip.py and tools/bench.py (no KiCad needed)."""
import json
import os
import sys
import tempfile
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools"))

import bench  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import ci_regression  # noqa: E402


def viol(vtype, *uuids):
    return {"type": vtype, "items": [{"uuid": u, "description": "x"} for u in uuids]}


class ViolationIdentity(unittest.TestCase):
    def test_signature_ignores_item_order(self):
        self.assertEqual(kr.violation_signature(viol("clearance", "b", "a")),
                         kr.violation_signature(viol("clearance", "a", "b")))

    def test_signature_falls_back_to_description(self):
        v = {"type": "t", "items": [{"description": "pad 1"}]}
        self.assertEqual(kr.violation_signature(v), "t|pad 1")

    def test_removed_violation_does_not_hide_a_new_one(self):
        base = {"signatures": [kr.violation_signature(viol("clearance", "a", "b"))]}
        routed = {"signatures": [kr.violation_signature(viol("clearance", "c", "d"))]}
        self.assertEqual(len(kr.new_violations(routed, base)), 1)

    def test_multiplicity_is_respected(self):
        s = kr.violation_signature(viol("silk_overlap", "a"))
        self.assertEqual(kr.new_violations({"signatures": [s, s]}, {"signatures": [s]}), [s])
        self.assertEqual(kr.new_violations({"signatures": [s]}, {"signatures": [s, s]}), [])


class FileIdentity(unittest.TestCase):
    def test_same_file_through_aliases(self):
        with tempfile.TemporaryDirectory() as d:
            f = os.path.join(d, "board.kicad_pcb")
            open(f, "w").close()
            self.assertTrue(kr.same_file(f, os.path.join(d, ".", "board.kicad_pcb")))
            self.assertFalse(kr.same_file(f, os.path.join(d, "other.kicad_pcb")))
            if hasattr(os, "symlink"):
                try:
                    link = os.path.join(d, "linkdir")
                    os.symlink(d, link)
                except OSError:
                    return  # symlinks unavailable (e.g. Windows without privilege)
                self.assertTrue(kr.same_file(f, os.path.join(link, "board.kicad_pcb")))
                self.assertTrue(kr.same_file(os.path.join(d, "new.ses"), os.path.join(link, "new.ses")))

    def test_project_rules_follow_the_board_stem(self):
        with tempfile.TemporaryDirectory() as d:
            src = os.path.join(d, "a.kicad_pcb")
            with open(os.path.join(d, "a.kicad_pro"), "w") as f:
                json.dump({"board": {"design_settings": {"rules": {"min_copper_edge_clearance": 0.3,
                                                                    "min_clearance": 0.15,
                                                                    "min_hole_clearance": 0.25,
                                                                    "min_hole_to_hole": 0.2}}}}, f)
            dst = os.path.join(d, "out", "a.routed.kicad_pcb")
            os.makedirs(os.path.dirname(dst))
            open(os.path.join(d, "out", "a.routed.kicad_dru"), "w").write("stale")
            kr.copy_project_rules(src, dst)
            self.assertTrue(os.path.exists(os.path.join(d, "out", "a.routed.kicad_pro")))
            self.assertFalse(os.path.exists(os.path.join(d, "out", "a.routed.kicad_dru")))  # stale one removed
            args = kr.project_rules(src)
            self.assertEqual(args[args.index("--edge-clearance-um") + 1], "300.0")
            self.assertIn("--hole-to-hole-um", args)
            self.assertEqual(kr.project_rules(os.path.join(d, "missing.kicad_pcb")), [])


class RouterCommands(unittest.TestCase):
    def test_kicad_router_gets_rules_and_report(self):
        kind, cmd = kr.router_command("build/kicad-router", "b.dsn", "b.ses", "b.json", ["--edge-clearance-um", "300"], ["-v"])
        self.assertEqual(kind, "kicad-router")
        self.assertEqual(cmd, ["build/kicad-router", "--input", "b.dsn", "--output", "b.ses", "--report", "b.json",
                               "--edge-clearance-um", "300", "-v"])

    def test_jar_is_freerouting(self):
        kind, cmd = kr.router_command("tools/Freerouting-2.2.4.JAR", "b.dsn", "b.ses", "b.json", ["--x"], ["-mp", "20"])
        self.assertEqual(kind, "freerouting")
        self.assertEqual(cmd, ["java", "-jar", "tools/Freerouting-2.2.4.JAR", "-de", "b.dsn", "-do", "b.ses", "-mp", "20"])


class ProcessTree(unittest.TestCase):
    def test_timeout_kills_grandchildren(self):
        with tempfile.TemporaryDirectory() as d:
            marker = os.path.join(d, "alive")
            # child spawns a grandchild that would write the marker after 3 s
            grandchild = f"import time; time.sleep(3); open({marker!r}, 'w').close()"
            child = f"import subprocess, sys, time; subprocess.Popen([sys.executable, '-c', {grandchild!r}]); time.sleep(30)"
            t0 = time.time()
            code, _, _ = bench.run_tree([sys.executable, "-c", child], timeout=1)
            self.assertIsNone(code)
            self.assertLess(time.time() - t0, 10)
            time.sleep(4)
            self.assertFalse(os.path.exists(marker), "grandchild survived the timeout")

    def test_normal_exit_returns_output(self):
        code, out, _ = bench.run_tree([sys.executable, "-c", "print('hi')"], timeout=30)
        self.assertEqual(code, 0)
        self.assertEqual(out.strip(), "hi")


class DsnKeepouts(unittest.TestCase):
    def test_polygon_is_closed_and_flipped(self):
        line = kr.dsn_keepout_line("wire_keepout", "F.Cu", [(0, 0), (2000000, 0), (2000000, 1000000)])
        self.assertEqual(line, '    (wire_keepout "" (polygon F.Cu 0  0 0  2000 0  2000 -1000  0 0))')

    def test_already_closed_polygon_is_not_doubled(self):
        line = kr.dsn_keepout_line("via_keepout", "B.Cu", [(0, 0), (1000, 0), (1000, 1000), (0, 0)])
        self.assertEqual(line.count("  0 0"), 2)

    def test_layer_names_are_quoted_when_needed(self):
        self.assertEqual(kr.dsn_token("top_layer"), "top_layer")
        self.assertEqual(kr.dsn_token("In1.Cu"), "In1.Cu")
        self.assertEqual(kr.dsn_token("My layer"), '"My layer"')
        self.assertEqual(kr.dsn_token('bad"name'), '"badname"')
        self.assertEqual(kr.dsn_token(""), '""')
        self.assertIn('"Inner 1"', kr.dsn_keepout_line("keepout", "Inner 1", [(0, 0), (1, 0), (1, 1)]))

    def test_bad_input_is_rejected(self):
        with self.assertRaises(ValueError):
            kr.dsn_keepout_line("pour", "F.Cu", [(0, 0), (1, 0), (1, 1)])
        with self.assertRaises(ValueError):
            kr.dsn_keepout_line("keepout", "F.Cu", [(0, 0), (1, 0)])

    def test_inject_goes_inside_structure(self):
        dsn = "(pcb x\n  (structure\n    (layer F.Cu)\n  )\n)\n"
        out = kr.inject_structure(dsn, ["    (wire_keepout A)", "    (via_keepout B)"])
        self.assertEqual(out, "(pcb x\n  (structure\n    (wire_keepout A)\n    (via_keepout B)\n    (layer F.Cu)\n  )\n)\n")
        self.assertEqual(kr.inject_structure(dsn, []), dsn)
        with self.assertRaises(ValueError):
            kr.inject_structure("(pcb x)", ["a"])
        with self.assertRaises(ValueError):
            kr.inject_structure("(pcb x (structure", ["a"])


class Regression(unittest.TestCase):
    def ok(self, board, routed):
        return {"board": board, "new_violations": [], "router": {"connections_routed": routed}}

    def test_passes_at_or_above_the_floors(self):
        floors = {"a": 10, "b": 5}
        self.assertEqual(ci_regression.check([self.ok("a", 10), self.ok("b", 7), self.ok("c", 0)], floors), [])

    def test_failures(self):
        floors = {"a": 10, "b": 5, "gone": 1}
        bad = [self.ok("a", 9), {"board": "b", "error": "router exited with 1"},
               {"board": "c", "new_violations": ["x", "y"], "router": {"connections_routed": 3}}]
        msgs = ci_regression.check(bad, floors)
        self.assertEqual(len(msgs), 4)
        self.assertIn("a: routed 9, floor is 10", msgs)
        self.assertIn("b: router exited with 1", msgs)
        self.assertTrue(any(m.startswith("c: 2 new DRC violations") for m in msgs))
        self.assertIn("gone: missing from the results", msgs)

    def test_main(self):
        with tempfile.TemporaryDirectory() as d:
            path = os.path.join(d, "r.json")
            with open(path, "w") as f:
                json.dump([self.ok(b, n) for b, n in ci_regression.FLOORS.items()], f)
            self.assertEqual(ci_regression.main(["x", path]), 0)
            with open(path, "w") as f:
                json.dump([], f)
            self.assertEqual(ci_regression.main(["x", path]), 1)
            self.assertEqual(ci_regression.main(["x"]), 64)


if __name__ == "__main__":
    unittest.main()
