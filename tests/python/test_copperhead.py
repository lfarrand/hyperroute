#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the Copperhead fixtures with HyperRoute and the three complete routes with KiCad."""
from collections import Counter
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import kicad_roundtrip as rt  # noqa: E402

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


def verify(pcb, dsn=None):
    """Read only the checks from kr_tests. An empty report or a failed check must fail the test."""
    report = pcb.with_suffix(".tsv")
    env = dict(os.environ, KR_MICROBOARD=str(pcb), KR_MICROBOARD_REPORT=str(report),
               KR_MICROBOARD_DSN=str(dsn) if dsn else "")
    proc = rt.run_hidden([env["KR_TESTS"], "[.microboard]"], env=env, capture_output=True, text=True)
    if proc.returncode:
        raise AssertionError(proc.stdout + proc.stderr)
    rows = {"net": {}, "violation": [], "profile": [], "placement": []}
    for line in report.read_text(encoding="utf-8").splitlines():
        key, *fields = line.split("\t")
        if key == "board":
            rows[key] = tuple(map(int, fields))
        elif key == "net":
            rows[key][fields[0]] = tuple(map(int, fields[1:]))
        else:
            rows[key].append(fields)
    return rows


def copy_board(case, folder):
    # KiCad can also write project and local settings. Give each copy a separate directory.
    source = BOARDS / case
    folder.mkdir()
    for name in ("board.kicad_pcb", "board.kicad_pro"):
        shutil.copyfile(source / name, folder / name)
    return folder / "board.kicad_pcb"


class Verification(unittest.TestCase):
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
            if code == "drc.clearance":
                self.assertAlmostEqual(distance, 50.0)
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
        # Move one endpoint in each scratch copy. The GND net stays untouched on the open board.
        for case, before, after in [
            ("short", "(end 117.175 110.095)", "(end 116 110.095)"),
            ("clearance", "(end 124 110.395)", "(end 124 110.695)"),
            ("open", "(end 122 110.095)", "(end 127.175 110.095)"),
        ]:
            with self.subTest(case=case), tempfile.TemporaryDirectory() as tmp:
                pcb = copy_board(case, Path(tmp) / case)
                text = pcb.read_text(encoding="utf-8")
                self.assertEqual(text.count(before), 1)
                pcb.write_text(text.replace(before, after), encoding="utf-8")
                result = verify(pcb)
                self.assertEqual(result["violation"], [])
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


class Routes(unittest.TestCase):
    def test_round_trips(self):
        try:
            import pcbnew
        except ModuleNotFoundError as error:
            if os.environ.get("KR_REQUIRE_LIVE") == "1" or error.name != "pcbnew":
                raise
            self.skipTest("This Python interpreter has no pcbnew module")
        cli = rt.run_hidden(["kicad-cli", "version"], capture_output=True, text=True, check=True)
        self.assertEqual(cli.stdout.strip(), "10.0.9")
        self.assertRegex(pcbnew.GetBuildVersion(), r"^10\.0\.9(?:\D|$)")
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
                self.assertEqual(row["score"]["routed"], count)
                self.assertEqual(row["new_violations"], [])
                self.assertEqual(row["drc"]["unconnected"], 0)
                self.assertEqual(row["drc"]["violations"], 0)
                routed = verify(out / "board.routed.kicad_pcb", out / "board.dsn")
                self.assertEqual(routed["board"][0], layers)
                self.assertGreater(routed["board"][1], 0)
                self.assertEqual(routed["violation"], [])
                self.assertEqual(routed["profile"], [])
                self.assertEqual({name: net[0] for name, net in routed["net"].items()},
                                 dict.fromkeys(pad_connections(case), 0))


if __name__ == "__main__":
    unittest.main()
