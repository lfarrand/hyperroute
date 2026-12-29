# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Exercise the complete local stack check with synthetic KiCad boards."""
import contextlib
import copy
import hashlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import multiboard_check as stack


def board(refs):
    header = """(kicad_pcb (version 20241229) (generator "pcbnew")
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
      (variants (variant (name "omit")))
      (net 1 "VCC") (net 2 "GND")"""
    for n, ref in enumerate(refs, 1):
        variant = '(variant (name "omit") (dnp yes))' if ref == "U1" else ""
        header += f"""
      (footprint "Local:Test" (layer "F.Cu") (at {10*n} 10)
        (uuid "12345678-0123-4567-89ab-{n:012d}")
        (path "/12345678-0123-4567-89ab-000000000009")
        (property "Reference" "{ref}") (property "Value" "Test")
        {variant}
        (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu") (net 1 "VCC"))
        (pad "2" smd rect (at 0 2) (size 1 1) (layers "F.Cu") (net 2 "GND")))"""
    return (header + ")").encode()


def box(a, b, mating=False):
    return [dict(min=a, max=b, mating=mating)] if mating else [dict(min=a, max=b)]


def end(instance, ref, origin, axis):
    return dict(board=instance, ref=ref, origin=origin, axis=axis, key=[0, 1, 0], pin1=[0, 1, 0],
                pins=[dict(pad="1", role="supply", rail="V"), dict(pad="2", role="ground")])


class Assembly(unittest.TestCase):
    def instance(self, stem, solids, variant=""):
        data = board([ref for ref in solids if ref != "pcb"])
        path = self.root / (stem + ".kicad_pcb")
        path.write_bytes(data)
        path.with_suffix(".kicad_pro").write_text('{"schematic":{"variants":[{"name":"omit"}]}}')
        return dict(pcb=path.name, revision=hashlib.sha256(data).hexdigest(), variant=variant, solids=solids)

    def setUp(self):
        self.router = os.environ.get("KR_ROUTER")
        self.checker = os.environ.get("KR_MULTIBOARD")
        if not self.router or not self.checker:
            self.skipTest("Build hyperroute and kr_multiboard and run this test with CTest.")
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.path = self.root / "kr_multiboard.json"
        carrier = dict(pcb=box([-3, -2, -1], [30, 2, 0]))
        mates = {}
        for i, instance in enumerate(("B", "C", "D")):
            x = 10*i
            ref = f"J{i+1}"
            carrier[ref] = box([x-1, -1, 0], [x+1, 1, 4], True)
            other = (end("D", "J1", [4, 0, 0], [1, 0, 0]) if instance == "D"
                     else end(instance, "J1", [0, 0, -4], [0, 0, -1]))
            mates[instance] = dict(kind="right_angle" if instance == "D" else "mezzanine",
                                   seat_mm=2, engagement_mm=[1, 3], lateral_mm=0.1, angular_deg=1,
                                   mapping="direct", a=end("A", ref, [x, 0, 4], [0, 0, 1]), b=other)
        a = self.instance("carrier", carrier)
        a["transform"] = [[0, 0, 0], [1, 0, 0], [0, 1, 0], [0, 0, 1]]
        b = self.instance("daughter", dict(pcb=box([-2, -2, 0], [4, 2, 1]),
                                          J1=box([-1, -1, -4], [1, 1, 0], True),
                                          U1=box([2, -1, -6.25], [3, 1, 0])), "omit")
        d = self.instance("card", dict(pcb=box([-1, -2, -2], [0, 2, 2]),
                                       J1=box([0, -1, -1], [4, 1, 1], True)))
        self.data = dict(schema_version=1, units="mm", root="A", clearance_mm=0.25, rails={"V": 3.3},
                         boards=dict(A=a, B=b, C=copy.deepcopy(b), D=d), mates=mates)

    def run_check(self, expected=0):
        self.path.write_text(json.dumps(self.data))
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            rc = stack.main([str(self.path), "--router", self.router, "--checker", self.checker])
        self.assertEqual(rc, expected, err.getvalue() + out.getvalue())
        return out.getvalue()

    def test_two_instances_and_right_angle_card(self):
        text = self.run_check()
        result = json.loads(text)
        self.assertEqual(result["closest"]["margin_mm"], 1.75)
        self.assertEqual(len(result["electrical"]["wires"]), 6)
        for key in ("boards", "mates"):
            self.data[key] = dict(reversed(self.data[key].items()))
        self.assertEqual(self.run_check(), text)
        self.data["boards"]["A"]["transform"] = [[10, 20, 30], [0, 1, 0], [0, 0, 1], [1, 0, 0]]
        self.assertEqual(self.run_check(), text)
        # Start at the last (right angle) mate. Both daughters now depend on
        # the pose calculated for the carrier in the first pass.
        self.data["root"] = "D"
        del self.data["boards"]["A"]["transform"]
        self.data["boards"]["D"]["transform"] = [[20, 0, 6], [0, 0, -1], [0, 1, 0], [1, 0, 0]]
        self.assertEqual(self.run_check(), text)

    def test_variant_collision_even_with_compatible_nets(self):
        self.data["boards"]["B"]["variant"] = ""
        result = json.loads(self.run_check(1))
        self.assertEqual(result["electrical"]["status"], "pass")
        self.assertAlmostEqual(result["closest"]["margin_mm"], -0.5)
        self.assertTrue(result["closest"]["b"].startswith("B.U1."))
        self.data["boards"]["B"]["variant"] = "omit"
        self.run_check()

    def test_reversal_shorts_power_through_local_nets(self):
        self.data["boards"]["B"]["transform"] = [[0, 0, 6], [-1, 0, 0], [0, -1, 0], [0, 0, 1]]
        result = json.loads(self.run_check(1))
        codes = {entry["code"] for entry in result["findings"]}
        self.assertTrue({"key_polarity", "pin1", "net_mismatch"} <= codes)
        conflicts = result["electrical"]["findings"]
        self.assertTrue(any(c["code"] == "supply_conflict" and len(c["path"]) == 3 for c in conflicts))

    def test_real_pad_count_and_signal_aliases(self):
        card = self.data["boards"]["D"]
        path = self.root / card["pcb"]
        data = path.read_bytes().replace(b'"VCC"', b'"LOCAL"')
        path.write_bytes(data)
        card["revision"] = hashlib.sha256(data).hexdigest()
        self.assertIn("net_mismatch", self.run_check(1))
        card["signals"] = {"LOCAL": "VCC"}
        self.run_check()
        data = data.replace(b'(pad "2"', b'(pad "3" smd rect (at 0 4) (size 1 1) '
                                          b'(layers "F.Cu") (net 2 "GND")) (pad "2"')
        path.write_bytes(data)
        card["revision"] = hashlib.sha256(data).hexdigest()
        self.data["mates"]["D"]["b"]["pins"].append(dict(pad="3", role="ground"))
        result = json.loads(self.run_check(1))
        self.assertIn("pin_count", {f["code"] for f in result["findings"]})
        self.assertEqual(result["electrical"]["status"], "unassessed")

    def test_unknowns_and_revision_checks(self):
        original = self.data
        for action in ("missing", "stale", "unmapped", "unknown", "no_root", "ambiguous", "invalid_path",
                       "unknown_ref", "unfitted", "bad_path", "bad_order", "no_net"):
            with self.subTest(action=action):
                self.data = copy.deepcopy(original)
                b = self.data["boards"]["B"]
                row = self.data["mates"]["B"]["b"]["pins"]
                if action == "missing":
                    del b["solids"]["J1"]
                elif action == "stale":
                    b["revision"] = "stale"
                elif action == "unmapped":
                    row.pop()
                elif action == "unknown":
                    row[1] = dict(pad="2")
                elif action == "no_root":
                    del self.data["root"]
                elif action == "ambiguous":
                    row[1]["pad"] = "1"
                elif action == "unknown_ref":
                    b["solids"]["U3"] = []
                elif action == "unfitted":
                    self.data["mates"]["B"]["b"]["ref"] = "U1"
                elif action == "bad_path":
                    b["pcb"] = 42
                elif action == "bad_order":
                    self.data["mates"]["B"]["b"]["pins"] = {}
                elif action == "no_net":
                    d = self.data["boards"]["D"]
                    path = self.root / d["pcb"]
                    data = path.read_bytes().replace(b'(net 2 "GND")', b"")
                    path.write_bytes(data)
                    d["revision"] = hashlib.sha256(data).hexdigest()
                else:
                    b["pcb"] = "../outside.kicad_pcb"
                self.assertEqual(json.loads(self.run_check(2))["status"], "unassessed")


if __name__ == "__main__":
    unittest.main()
