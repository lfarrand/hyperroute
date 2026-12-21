#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the Copperhead fixtures with HyperRoute and the three complete routes with KiCad."""
from collections import Counter
import hashlib
import json
import math
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import kicad_roundtrip as rt  # noqa: E402
from placement_eval import compute_domain_separation, compute_placement_proxies, parse_kicad_pcb  # noqa: E402

CORPUS = ROOT / "bench/corpus/copperhead"
BOARDS = CORPUS / "test/fixtures/microboards"
ROUTES = {"completion": 2, "four-layer": 4, "six-layer": 6}


def expected(case):
    return json.loads((BOARDS / case / "expected.json").read_bytes())


def pad_connections(case):
    """Count pads in the original file independently of the C++ board reader."""
    board, = rt.sexpr_parse((BOARDS / case / "board.kicad_pcb").read_text(encoding="utf-8"))

    def children(parent, kind):
        return (child for child in parent if isinstance(child, list) and child[0] == kind)

    pads = Counter(net[2] for fp in children(board, "footprint") for pad in children(fp, "pad")
                   for net in children(pad, "net"))
    return {name: count - 1 for name, count in pads.items() if count > 1}


class Provenance(unittest.TestCase):
    def test_exact_snapshot(self):
        manifest = CORPUS / "PROVENANCE.json"
        record = json.loads(manifest.read_bytes())
        self.assertEqual(record["repository"], "https://github.com/copperheadhq/copperhead")
        self.assertEqual(record["commit"], "313cc2a6a6d76b498f5a2d6fcef3828b75375aca")
        self.assertEqual(record["license"], "Apache-2.0")
        self.assertIn("Apache License", (CORPUS / "LICENSE").read_text(encoding="utf-8"))
        self.assertIn("Copyright 2026 Chouhan Industries", (CORPUS / "NOTICE").read_text(encoding="utf-8"))
        files = {p.relative_to(CORPUS).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest()
                 for p in CORPUS.rglob("*") if p.is_file() and p != manifest}
        self.assertEqual(files, record["files"])
        self.assertEqual(hashlib.sha256(manifest.read_bytes()).hexdigest(),
                         "605dcbe70b61f1609524b19152f30dd9f9915e13d46b04a4ca279f44ff5c77f0")
        cases = [p for p in BOARDS.iterdir() if p.is_dir()]
        self.assertEqual(len(cases), 18)
        for folder in cases:
            with self.subTest(case=folder.name):
                self.assertEqual(expected(folder.name)["case"], folder.name)
                self.assertIn(record["footprints"], (folder / "board.kicad_pcb").read_text(encoding="utf-8"))
                self.assertTrue((folder / "board.kicad_pro").is_file())


def verify(pcb, dsn=None, rule=""):
    """Read only the checks from kr_tests. An empty report or a failed check must fail the test."""
    report = pcb.with_suffix(".tsv")
    report.unlink(missing_ok=True)
    env = dict(os.environ, KR_MICROBOARD=str(pcb), KR_MICROBOARD_REPORT=str(report),
               KR_MICROBOARD_DSN=str(dsn) if dsn else "", KR_MICROBOARD_RULE=rule)
    proc = rt.run_hidden([env["KR_TESTS"], "[.microboard]"], env=env, capture_output=True, text=True)
    if proc.returncode:
        raise AssertionError(proc.stdout + proc.stderr)
    if not report.is_file():
        raise AssertionError(f"Missing native report in {report}")
    rows = {"net": {}, "violation": [], "profile": [], "placement": [], "width": [],
            "distant": [], "checked": [], "west_gap": [], "diagnostic": [], "capacity": [], "gap": []}
    for line in report.read_text(encoding="utf-8").splitlines():
        key, *fields = line.split("\t")
        if key == "board":
            rows[key] = tuple(map(int, fields))
        elif key == "net":
            rows[key][fields[0]] = tuple(map(int, fields[1:]))
        else:
            rows[key].append(fields)
    if "board" not in rows or not rows["net"]:
        raise AssertionError(f"Incomplete native report in {report}")
    return rows


def copy_board(case, folder):
    # KiCad can also write project and local settings. Give each copy a separate directory.
    source = BOARDS / case
    folder.mkdir()
    for name in ("board.kicad_pcb", "board.kicad_pro"):
        shutil.copyfile(source / name, folder / name)
    return folder / "board.kicad_pcb"


class Verification(unittest.TestCase):
    def test_missing_second_report(self):
        # A second check on the same board must produce its own report.
        with tempfile.TemporaryDirectory() as tmp:
            pcb = copy_board("four-layer", Path(tmp) / "four-layer")
            saved = ROOT / "bench/sweeps/2026-12-17_item105-copperhead/four-layer/dsn-replay.tsv"
            shutil.copyfile(saved, pcb.with_suffix(".tsv"))
            with mock.patch.object(rt, "run_hidden") as probe:
                probe.return_value.returncode = 0
                with self.assertRaisesRegex(AssertionError, "Missing native report"):
                    verify(pcb)

    def test_inputs(self):
        for path in sorted(BOARDS.glob("*/expected.json")):
            case = path.parent.name
            with self.subTest(case=case), tempfile.TemporaryDirectory() as tmp:
                result = verify(copy_board(case, Path(tmp) / case))
                self.check_board(case, result)

    def check_board(self, case, result):
        spec = expected(case)
        diagnostics = {d["code"]: sorted(d["entityReferences"]) for d in spec["diagnostics"]}
        layers, segments, vias = result["board"]
        self.assertEqual(layers, ROUTES.get(case, 4 if case == "via-span" else 2))
        actual = []
        for a, b, message in result["violation"]:
            gap = re.fullmatch(r"clearance ([-+.\deE]+) um < ([-+.\deE]+) um between .+", message)
            self.assertIsNotNone(gap, message)
            distance, limit = map(float, gap.groups())
            self.assertLess(distance, limit)
            code = "conn.short" if distance <= 0 else "drc.clearance"
            self.assertAlmostEqual(distance, 0.0 if code == "conn.short" else 50.0)
            actual.append((code, sorted([a, b])))
        self.assertEqual(actual, [(code, refs) for code, refs in diagnostics.items()
                                  if code in ("conn.short", "drc.clearance")])

        # A partial trace and an untouched net are different. The other copper fixtures
        # also contain incomplete traces. Check those names independently of the DRC count.
        nets = result["net"]
        partial = sorted(n for n, (missing, wires, holes) in nets.items() if missing and (wires or holes))
        self.assertEqual(partial, diagnostics.get("conn.open", {
            "short": ["VCC"], "clearance": ["SIG1", "SIG2"], "power-width": ["VIN"], "via-span": ["XI"]
        }.get(case, [])))
        # None of the input tracks connects two pads. KiCad also counts the isolated XI track.
        self.assertEqual({name: row[0] for name, row in nets.items()}, pad_connections(case))
        self.assertEqual(sum(n[0] for n in nets.values()) + (case == "via-span"), spec["drc"]["unconnected"])
        if case in ROUTES:
            self.assertEqual((segments, vias), (0, 0))
            self.assertTrue(set(diagnostics["conn.unrouted"]) <= set(nets))

        profile = result["profile"]
        if "geom.via-layers" in diagnostics:
            self.assertEqual(vias, 2)
            self.assertEqual(len(profile), vias)
            for code, name, reason in profile:
                self.assertEqual(code, "forbidden_drill_pair")
                self.assertEqual([name], diagnostics["geom.via-layers"])
                self.assertIn("buried [1,2]", reason)
        else:
            self.assertEqual(profile, [])

        placement = [(kind, sorted(filter(None, parts))) for kind, *parts in result["placement"]]
        kinds = {"geom.outside-board": "out_of_bounds", "geom.courtyard-overlap": "courtyard_overlap"}
        self.assertEqual(placement, [(kinds[k], refs) for k, refs in diagnostics.items() if k in kinds])

    def test_controls(self):
        # Move one endpoint or one part per copy. The GND net stays untouched on the open board.
        for case, before, after in [
            ("short", "(end 117.175 110.095)", "(end 116 110.095)"),
            ("clearance", "(end 124 110.395)", "(end 124 110.695)"),
            ("open", "(end 122 110.095)", "(end 127.175 110.095)"),
            ("overlap", "(at 119.05 112)", "(at 121 112)"),
            ("outside-board", "(at 133 112)", "(at 123 112)"),
        ]:
            with self.subTest(case=case), tempfile.TemporaryDirectory() as tmp:
                pcb = copy_board(case, Path(tmp) / case)
                text = pcb.read_text(encoding="utf-8")
                self.assertEqual(text.count(before), 1)
                pcb.write_text(text.replace(before, after), encoding="utf-8")
                result = verify(pcb)
                self.assertEqual(result["violation"], [])
                self.assertEqual(result["placement"], [])
                self.assertEqual(result["profile"], [])
                if case == "open":
                    self.assertEqual(result["net"], {"SIG1": (0, 1, 0), "GND": (1, 0, 0)})

    def test_through_vias_reach_the_front_pads(self):
        # Keep the XI track on In1.Cu. Extend both vias to the outer layers.
        with tempfile.TemporaryDirectory() as tmp:
            pcb = copy_board("via-span", Path(tmp) / "through")
            text = pcb.read_text(encoding="utf-8")
            span = '(layers "In1.Cu" "In2.Cu")'
            self.assertEqual(text.count(span), 2)
            text = text.replace("(via blind", "(via").replace(span, '(layers "F.Cu" "B.Cu")')
            pcb.write_text(text, encoding="utf-8")
            result = verify(pcb)
            self.assertEqual(result["net"]["XI"], (0, 1, 2))
            self.assertEqual(result["profile"], [])
            self.assertEqual(result["violation"], [])


class Intent(unittest.TestCase):
    """Bind the fields in these frozen files to native checks. No general YAML support."""

    def check_copy(self, case, rule, edits=()):
        with tempfile.TemporaryDirectory() as tmp:
            pcb = copy_board(case, Path(tmp) / case)
            text = pcb.read_text(encoding="utf-8")
            for before, after, count in edits:
                self.assertEqual(text.count(before), count)
                text = text.replace(before, after)
            if edits:
                pcb.write_text(text, encoding="utf-8")
            result = verify(pcb, rule=rule)
            self.assertEqual(result["violation"], [])
            self.assertEqual(result["profile"], [])
            if edits or rule.startswith(("capacitor ", "width ")):
                self.assertEqual(result["placement"], [])
            return result

    def intent(self, case):
        return (BOARDS / case / "intent.yaml").read_text(encoding="utf-8")

    def references(self, case, code):
        diagnostic, = expected(case)["diagnostics"]
        self.assertEqual(diagnostic["code"], code)
        return diagnostic["entityReferences"]

    def test_attached_copper(self):
        # The intent applies to the closest copper on either capacitor pad.
        for case in ("decoupling-far", "decoupling-qfn", "ldo-caps"):
            limits = re.findall(r'- component: (\w+)\s+target: \{ component: (\w+), pins: (\[.*?\]) \}\s+'
                                r'max_distance_mm: ([\d.]+)', self.intent(case))
            self.assertTrue(limits)
            actual = []
            for cap, target, pins, mm in limits:
                rule = f"attached {cap} {mm} {target} " + " ".join(json.loads(pins))
                result = self.check_copy(case, rule)
                actual.extend(result["diagnostic"])
                if case == "ldo-caps":
                    gap, = result["gap"]
                    # The two closest corner centers differ by 13.35 and 4.35 mm.
                    # Subtract the 0.225 and 0.5 mm radii from their distance.
                    distance = 725 if cap == "C1" else math.hypot(13350, 4350) - 725
                    self.assertAlmostEqual(float(gap[0]), distance, delta=0.1)
                    if cap == "C1":
                        for limit, fails in [(0.725, False), (0.724, True)]:
                            changed = self.check_copy(case, f"attached {cap} {limit} {target} 3")
                            self.assertEqual(bool(changed["diagnostic"]), fails)
            code = "intent.relative.attached"
            self.assertEqual(actual, [[code, *self.references(case, code)]])

    def test_supply_pad_distances(self):
        # Independent distances in micrometers between supply pad centers. The LDO has two pads numbered 2.
        cases = {
            "decoupling-far": [("C1", '["8", "4"]', "VCC", [24978.22])],
            "decoupling-qfn": [("C1", '["16"]', "VDD", [16877.19]), ("C2", '["8"]', "VDDA", [])],
            "ldo-caps": [("C1", '["3"]', "VIN", [3725]), ("C2", '["2"]', "VOUT", [15300.51, 21240.07])],
        }
        for case, rails in cases.items():
            limits = re.findall(r'- component: (\w+)\s+target: \{ component: U1, pins: (\[.*?\]) \}\s+'
                                r'max_distance_mm: ([\d.]+)', self.intent(case))
            self.assertEqual(len(limits), len(rails))
            found = set()
            for (cap, pins, mm), (ref, targets, rail, distances) in zip(limits, rails):
                with self.subTest(case=case, rail=rail):
                    self.assertEqual((cap, pins), (ref, targets))
                    rule = f"capacitor {rail} {mm}"
                    result = self.check_copy(case, rule)
                    self.assertEqual(result["checked"], [["2" if rail == "VOUT" else "1"]])
                    self.assertEqual(len(result["distant"]), len(distances))
                    for row, distance in zip(sorted(result["distant"], key=lambda r: float(r[3])), distances):
                        self.assertEqual(row[:3], ["U1", json.loads(pins)[0], cap])
                        self.assertAlmostEqual(float(row[3]), distance, delta=0.1)
                        self.assertGreater(distance, float(mm) * 1000)
                        found.add((row[2], row[0]))
                    if case == "decoupling-far":
                        close = self.check_copy(case, rule, [("(at 134 122)", "(at 115.2 108.095)", 1)])
                        self.assertEqual(close["checked"], [["1"]])
                        self.assertEqual(close["distant"], [])
            # The extra VIN finding is specific to the native center distance.
            seed = tuple(self.references(case, "intent.relative.attached"))
            self.assertEqual(found, {seed, ("C1", "U1")} if case == "ldo-caps" else {seed})

    def test_width(self):
        case = "power-width"
        (net, mm), = re.findall(r'- net: (\w+)\s+min_width_mm: ([\d.]+)', self.intent(case))
        self.assertEqual([net], self.references(case, "intent.routing.width"))
        rule = f"width {net} {mm}"
        result = self.check_copy(case, rule)
        self.assertEqual([ref for ref, _ in result["width"]], [net, net])
        for _, message in result["width"]:
            self.assertIn(f"width 250 um < {float(mm) * 1000:g} um", message)
        wide = self.check_copy(case, rule, [("(width 0.25)\n\t\t(layer", f"(width {mm})\n\t\t(layer", 2)])
        self.assertEqual(wide["width"], [])

    def test_mounting_hole(self):
        case = "keepout"
        mm, = re.findall(r'region: mounting_hole_ring\s+radius_mm: ([\d.]+)', self.intent(case))
        rule = f"ring H1 {mm}"
        ref, = self.references(case, "intent.manufacturing.keepout")
        self.assertEqual(self.check_copy(case, rule)["placement"], [["keepout_collision", ref, "H1"]])
        clear = self.check_copy(case, rule, [("(at 110.3 110.8)", "(at 112 112)", 1)])
        self.assertEqual(clear["placement"], [])

    def test_separation(self):
        case = "separation"
        text = self.intent(case)
        groups = dict(re.findall(r'- id: (\w+)\s+components: \[([^\]]+)\]', text))
        (a, b, mm), = re.findall(r'groups: \[(\w+), (\w+)\]\s+minimum_mm: ([\d.]+)', text)
        rule = f"separation {a} {mm} {b} {groups[a]} {groups[b]}".replace(",", "")
        result = self.check_copy(case, rule)
        # Independent courtyard box gaps in mm. Copperhead names only the nearest pair.
        gaps = {("U1", "U2"): 1.1, ("R1", "U2"): 4.198488, ("R2", "U1"): 4.198488, ("R1", "R2"): 5.54}
        self.assertEqual(tuple(self.references(case, "intent.functional.separation")), min(gaps, key=gaps.get))
        code = "intent.functional.separation"
        self.assertEqual(result["diagnostic"], [[code, *self.references(case, code)]])
        pairs = [(kind, *sorted([x, y])) for kind, x, y in result["placement"]]
        self.assertCountEqual(pairs, [("hard_fence_violation", *p) for p, gap in gaps.items() if gap < float(mm)])
        clear = self.check_copy(case, rule, [("(at 118.5 ", "(at 128.5 ", 2)])
        self.assertEqual(clear["placement"], [])
        self.assertEqual(clear["diagnostic"], [])

    def test_connector_edge(self):
        case = "fixed-connector"
        (ref, edge), = re.findall(r'- component: (\w+)\s+edge: (\w+)', self.intent(case))
        self.assertEqual([ref], self.references(case, "intent.mechanical.edge"))
        self.assertEqual(edge, "west")
        # Copperhead 313cc2a6, checkIntent, uses a default tolerance of 3 mm.
        rule = f"{edge} {ref} 3"
        result = self.check_copy(case, rule)
        self.assertEqual(result["west_gap"], [["14230"]])
        self.assertEqual(result["placement"], [["hard_fence_violation", ref, edge]])
        clear = self.check_copy(case, rule, [("(at 116 109)", "(at 104.77 109)", 1)])
        self.assertEqual(clear["west_gap"], [["3000"]])

    def test_crystal_distances(self):
        # Use the placement tool for an independent check of each anchor distance.
        case = "crystal"
        (refs, mm), = re.findall(r'components: \[([^\]]+)\]\s+max_spread_mm: (\d+)', self.intent(case))
        self.assertIn("4 mm spread budget", expected(case)["fault"])
        self.assertEqual(mm, "8")
        anchor, *others = refs.split(", ")
        self.assertEqual(anchor, "U1")
        seed = self.references(case, "intent.functional.group.spread")
        text = (BOARDS / case / "board.kicad_pcb").read_text(encoding="utf-8")
        self.assertEqual(text.count("(at 121 118)"), 1)
        for position, distance, over in [("121 118", 12.53, seed), ("110 120", 8, []), ("110 120.001", 8.001, seed)]:
            with self.subTest(position=position):
                board = parse_kicad_pcb(text.replace("(at 121 118)", f"(at {position})"))
                offsets = {}
                for ref in others:
                    pair = compute_domain_separation(board, {anchor: "anchor", ref: "member"})
                    self.assertEqual(pair["blocks"], ["anchor", "member"])
                    offsets[ref] = pair["mean_inter_block_distance_mm"]
                self.assertEqual(offsets, {"Y1": 6, "C1": 7.2111, "C2": distance})
                self.assertEqual([ref for ref, gap in offsets.items() if gap > float(mm)], over)
                rule = f"spread {anchor} {mm} " + " ".join(others)
                result = self.check_copy(case, rule, [("(at 121 118)", f"(at {position})", 1)])
                self.assertEqual(result["diagnostic"], [["intent.functional.group.spread", *over]] if over else [])

    def test_congestion_proxy(self):
        # This proxy measures demand. It cannot identify a capacity violation at J2.
        self.assertEqual(self.references("congestion", "quality.congestion"), ["J2"])
        results = []
        for case in ("congestion", "six-layer"):
            text = (BOARDS / case / "board.kicad_pcb").read_text(encoding="utf-8")
            proxy = compute_placement_proxies(text)
            self.assertEqual(proxy["proxy_hpwl_mm"], 847.185)
            self.assertEqual(proxy["proxy_congestion"], 1.437)
            results.append(proxy["per_net_hpwl_mm"])
        self.assertEqual(results[0], results[1])

    def test_capacity(self):
        code = "quality.congestion"
        for case, capacity, overflow in [("congestion", 8, 110), ("six-layer", 24, 0)]:
            result = self.check_copy(case, "capacity")
            self.assertEqual(result["capacity"], [[str(capacity), "18", str(overflow)]])
            expected_rows = [[code, *self.references(case, code)]] if overflow else []
            self.assertEqual(result["diagnostic"], expected_rows)
        edit = ('(property "Reference" "J2"', '(property "Reference" "J9"', 1)
        renamed = self.check_copy("congestion", "capacity", [edit])
        self.assertEqual(renamed["diagnostic"], [[code, "J9"]])


class Routes(unittest.TestCase):
    def setUp(self):
        try:
            import pcbnew
        except ModuleNotFoundError as error:
            if os.environ.get("KR_REQUIRE_LIVE") == "1" or error.name != "pcbnew":
                raise
            self.skipTest("This Python interpreter has no pcbnew module")
        self.assertRegex(pcbnew.GetBuildVersion(), r"^10\.0\.9(?:\D|$)")
        cli = rt.run_hidden(["kicad-cli", "version"], capture_output=True, text=True, check=True)
        self.assertEqual(cli.stdout.strip(), "10.0.9")
        self.pcbnew = pcbnew

    def test_native_session_replay(self):
        """Replay the saved sessions without a new route. Compare both pad models."""
        pcbnew = self.pcbnew
        sessions = ROOT / "bench/sweeps/2026-12-17_item105-copperhead"
        for case, layers in ROUTES.items():
            with self.subTest(case=case), tempfile.TemporaryDirectory() as tmp:
                pcb = copy_board(case, Path(tmp) / case)
                baseline = rt.drc(str(pcb))
                self.assertEqual(baseline["unconnected"], expected(case)["drc"]["unconnected"])
                self.assertEqual(baseline["violations"], 0)
                board = pcbnew.LoadBoard(str(pcb))
                dsn = pcb.with_suffix(".dsn")
                rt.export_dsn(pcbnew, board, str(dsn))
                rt.apply_session(pcbnew, board, str(sessions / case / "board.ses"))
                self.assertTrue(pcbnew.SaveBoard(str(pcb), board))
                after = rt.drc(str(pcb))
                self.assertEqual(after["unconnected"], 0)
                self.assertEqual(after["violations"], 0)
                result = verify(pcb)
                self.assertEqual(result, verify(pcb, dsn))
                self.assertEqual(result["board"][0], layers)
                self.assertGreater(result["board"][1], 0)
                self.assertEqual(result["violation"], [])
                self.assertEqual(result["profile"], [])
                self.assertEqual(result["placement"], [])
                self.assertEqual({name: row[0] for name, row in result["net"].items()},
                                 dict.fromkeys(pad_connections(case), 0))

                # Zero radii must restore the original corner collisions.
                text = pcb.read_text(encoding="utf-8")
                square, count = re.subn(r"\(roundrect_rratio [^)]+\)", "(roundrect_rratio 0)", text)
                self.assertGreater(count, 0)
                pcb.write_text(square, encoding="utf-8")
                pairs = {2: [], 4: [("SIG1", "VCC"), ("SIG2", "XI"), ("SIG2", "GND"), ("VCC", "GND")],
                         6: [("S10", "GND"), ("S15", "S16")]}
                self.assertCountEqual([(a, b) for a, b, _ in verify(pcb)["violation"]], pairs[layers])

    def test_round_trips(self):
        for case, layers in ROUTES.items():
            with self.subTest(case=case), tempfile.TemporaryDirectory() as tmp:
                pcb = copy_board(case, Path(tmp) / case)
                out = Path(tmp) / "output"
                row = rt.run(str(pcb), str(out), os.environ["KR_ROUTER"], [])
                count = expected(case)["drc"]["unconnected"]
                self.assertGreater(count, 0)
                self.assertEqual(row["router_exit"], 0, row["router_stderr"])
                self.assertEqual(row["unrouted_baseline"]["unconnected"], count)
                self.assertEqual(row["unrouted_baseline"]["violations"], 0)
                self.assertEqual(row["router"]["connections"], count)
                self.assertEqual(row["router"]["connections_routed"], count)
                self.assertEqual(row["router"]["pins_not_found"], [])
                self.assertEqual(row["router"]["nets_dropped_by_verifier"], 0)
                self.assertEqual(row["router"]["unrouted_nets"], [])
                self.assertEqual(row["score"]["routed"], count)
                self.assertEqual(row["new_violations"], [])
                self.assertEqual(row["drc"]["unconnected"], 0)
                self.assertEqual(row["drc"]["violations"], 0)
                routed = verify(out / "board.routed.kicad_pcb", out / "board.dsn")
                self.assertEqual(verify(out / "board.routed.kicad_pcb"), routed)
                self.assertEqual(routed["board"], (layers, row["copper"]["tracks"], row["copper"]["vias"]))
                self.assertGreater(routed["board"][1], 0)
                self.assertEqual(routed["violation"], [])
                self.assertEqual(routed["profile"], [])
                self.assertEqual(routed["placement"], [])
                self.assertEqual({name: net[0] for name, net in routed["net"].items()},
                                 dict.fromkeys(pad_connections(case), 0))


if __name__ == "__main__":
    unittest.main()
