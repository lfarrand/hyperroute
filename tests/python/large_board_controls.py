# SPDX-License-Identifier: AGPL-3.0-or-later
"""Run directly with KiCad 10.0.9 Python and kicad-cli on PATH. No routing."""

import json
from pathlib import Path
import shutil
import sys
import tempfile
import unittest
import uuid

import pcbnew

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import corpus  # noqa: E402
import kicad_roundtrip as rt  # noqa: E402

LARGE = ROOT / "bench/corpus/large"


def violations(board):
    report = rt.drc(str(board), refill=False)["report"]
    return json.loads(Path(report).read_text(encoding="utf-8"))["violations"]


def jetson_fixture(names, gap=0.5, layer="F.Cu", zone=True):
    # Leave 2 mm between adjacent one-millimetre pads.
    def pad(ref, net, x, y):
        return f'''(footprint "Test" (layer "F.Cu") (at {x} {y})
          (property "Reference" "{ref}" (at 0 0) (layer "F.SilkS"))
          (pad "1" smd rect (at 0 0) (size 1 1) (layers "F.Cu")
            (uuid "{uuid.uuid5(uuid.NAMESPACE_URL, ref)}") (net {json.dumps(net)})))'''

    end = 10 + 3 * len(names)
    pads = [pad(f"P{i}", net, 10.5 - gap, 10 + 3 * i) for i, net in enumerate(names)]
    pts = f"(pts (xy 11 8) (xy 15 8) (xy 15 {end}) (xy 11 {end}))"
    ground = f'''(zone (net "GND") (layer "{layer}") (hatch edge 0.5)
      (connect_pads yes (clearance 0.1)) (min_thickness 0.1)
      (fill yes (thermal_gap 0.5) (thermal_bridge_width 0.5))
      (polygon {pts}) (filled_polygon (layer "{layer}") {pts}))''' if zone else " ".join(
          pad(f"G{i}", "GND", 11.5, 10 + 3 * i) for i in range(len(names)))
    return f'''(kicad_pcb (version 20260206) (generator "pcbnew")
      (gr_rect (start 5 5) (end 25 {end + 2}) (stroke (width 0.05) (type default))
        (fill no) (layer "Edge.Cuts"))
      {" ".join(pads)} {ground})'''


class LargeBoardControls(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cli = rt.run_hidden(["kicad-cli", "version"], check=True, capture_output=True, text=True)
        if cli.stdout.strip() != "10.0.9" or not corpus._is_kicad_10_0_9(pcbnew.GetBuildVersion()) or rt.use_no_swig():
            raise RuntimeError("Use KiCad 10.0.9 for the CLI and pcbnew.")
        corpus.check_large_sources(LARGE, corpus.find_boards(LARGE))

    def prepare(self, project):
        work = tempfile.TemporaryDirectory()
        self.addCleanup(work.cleanup)
        source, = (LARGE / project).glob("*.kicad_pcb")
        board = Path(work.name) / source.name
        shutil.copyfile(source, board)
        rt.copy_project_rules(str(source), str(board))
        stripped, dsn = rt.prepare(str(board), str(board.parent / "original"))
        self.assertTrue(rt.same_project_rules(source, board, stripped))
        return board, Path(stripped), Path(dsn).read_text(encoding="utf-8")

    def test_polarfire(self):
        board, stripped, original = self.prepare("polarfire-som")
        project = board.with_suffix(".kicad_pro")
        settings = json.loads(project.read_text(encoding="utf-8"))
        with self.assertRaisesRegex(ValueError, "100 um is below the project minimum 150 um"):
            corpus.large_drill_check(corpus._dsn_board(original), 14, settings)

        # Change only the drill preference in the disposable project. Use KiCad to export it.
        classes = settings["net_settings"]["classes"]
        self.assertEqual(len(classes), 9)
        for entry in classes:
            self.assertEqual((entry["via_diameter"], entry["via_drill"]), (0.45, 0.1))
            entry["via_drill"] = 0.15
        project.write_bytes((json.dumps(settings, indent=2) + "\n").encode())
        derived, dsn = rt.prepare(str(board), str(board.parent / "derived"))
        self.assertTrue(rt.same_project_rules(board, derived))
        candidate = corpus._dsn_board(Path(dsn).read_text(encoding="utf-8"))
        old, new = "Via[0-13]_450:100_um", "Via[0-13]_450:150_um"
        self.assertEqual(original.count(old), 7)  # Board, padstack and five classes.
        # Ignore the output path. The rest must match, including all component pads.
        self.assertTrue(candidate[2:] == corpus._dsn_board(original.replace(old, new))[2:],
                        "Unexpected change in the derived DSN")
        self.assertIn("pad 450 um, ring 150 um", corpus.large_drill_check(candidate, 14, settings))

        # Check both drills on the original stripped board with its unchanged rules.
        pcb = pcbnew.LoadBoard(str(stripped))
        drills = {}
        for x, drill_um in [(100, 100), (105, 150)]:
            via = pcbnew.PCB_VIA(pcb)
            via.SetPosition(pcbnew.VECTOR2I_MM(x, 100))
            via.SetViaType(pcbnew.VIATYPE_THROUGH)
            via.SetLayerPair(pcbnew.F_Cu, pcbnew.B_Cu)
            via.SetWidth(450000)
            via.SetDrill(drill_um * 1000)
            pcb.Add(via)
            drills[via.m_Uuid.AsString()] = drill_um
        self.assertTrue(pcbnew.SaveBoard(str(stripped), pcb))
        rt.copy_project_rules(str(LARGE / "polarfire-som" / board.name), str(stripped))
        saved = pcbnew.LoadBoard(str(stripped))
        vias = {v.m_Uuid.AsString(): v for v in saved.GetTracks()}
        self.assertEqual(vias.keys(), drills.keys())
        for key, via in vias.items():
            self.assertEqual(via.GetDrillValue(), drills[key] * 1000)
            self.assertEqual(via.GetWidth(pcbnew.F_Cu), 450000)
            self.assertEqual(via.GetWidth(pcbnew.B_Cu), 450000)
        errors = [(drills[item["uuid"]], v["type"]) for v in violations(stripped)
                  for item in v["items"] if item["uuid"] in drills]
        self.assertCountEqual(errors, [(100, "drill_out_of_range")])

    def test_jetson(self):
        board, _, original = self.prepare("jetson-agx-thor-baseboard")
        assignments = corpus.dsn_classes(original)
        included, excluded = corpus.jetson_scope(assignments)
        self.assertEqual((len(included), len(excluded)), (200, 93))
        names = sorted(included | excluded)

        def check(signals, expected, **options):
            board.write_text(jetson_fixture(signals, **options), encoding="utf-8")
            pcb = pcbnew.LoadBoard(str(board))
            pads = {p.m_Uuid.AsString(): p.GetNetname() for p in pcb.GetPads() if p.GetNetname() != "GND"}
            self.assertCountEqual(pads.values(), signals)
            self.assertEqual(len(list(pcb.GetPads())), len(signals) * (1 if options.get("zone", True) else 2))
            self.assertEqual(len(list(pcb.Zones())), int(options.get("zone", True)))
            for pad in pcb.GetPads():
                net = pad.GetNetname()
                if net != "GND":
                    self.assertEqual(pad.GetNetClassName(), assignments[net][0], net)
            found = []
            for error in violations(board):
                self.assertEqual(error["type"], "clearance", error)
                net, = [pads[i["uuid"]] for i in error["items"] if i["uuid"] in pads]
                self.assertIn("1.0000 mm" if net in included else "0.1000 mm", error["description"])
                self.assertEqual("(hs_zone_clearance" in error["description"], net in included)
                found.append(net)
            self.assertCountEqual(found, expected)

        check(names, included)
        check(names, names, gap=0.08)  # The USB pads must still obey the 0.1 mm floor.
        check(names, [], gap=1.1)
        check(names, [], layer="B.Cu")
        check(names, [], zone=False)


if __name__ == "__main__":
    unittest.main()
