# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare the route and plan reports with a separate KiCad 10.0.9 refill."""
import json
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

from test_pair_pour_refill import KICAD_CLI, ROUTER, pcbnew, rt
import bench


def zone(left, right, hole="", connect="yes", layer="F.Cu", top=2, bottom=10):
    return f"""(zone (net "GND") (layer "{layer}") (hatch edge 0.5)
      (connect_pads {connect} (clearance 0.25)) (min_thickness 0.25)
      (fill yes (thermal_gap 0.3) (thermal_bridge_width 0.4))
      (polygon (pts (xy {left} {top}) (xy {right} {top}) (xy {right} {bottom}) (xy {left} {bottom}))) {hole})"""


def board(zones, pad_width=1, pad_net='(net "GND")'):
    pads = "".join(f"""(footprint "T:P" (layer "F.Cu") (at {x} 6)
      (property "Reference" "U{i}" (at 0 -2) (layer "F.Fab"))
      (pad "1" smd rect (at 0 0) (size {pad_width} 1) (layers "F.Cu" "F.Mask") {pad_net}))"""
                   for i, x in enumerate((4, 12, 20), 1))
    return f"""(kicad_pcb (version 20260206) (generator "pcbnew") (general (thickness 1.6))
      (layers (0 "F.Cu" signal) (2 "B.Cu" signal) (1 "F.Mask" user) (25 "Edge.Cuts" user) (35 "F.Fab" user))
      (gr_rect (start 0 0) (end 24 12) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))
      {pads} {zones})"""


@unittest.skipUnless((KICAD_CLI and ROUTER and pcbnew) or os.environ.get("KR_REQUIRE_LIVE") == "1",
                     "This check needs KiCad 10.0.9 and KR_ROUTER.")
class PourConnections(unittest.TestCase):
    def setUp(self):
        self.assertEqual(subprocess.check_output([KICAD_CLI, "version"], text=True).strip(), "10.0.9")
        self.assertTrue(pcbnew.GetBuildVersion().startswith("10.0.9"))

    def refill(self, pcb):
        drc = pcb.with_suffix(".drc.json")
        subprocess.run([KICAD_CLI, "pcb", "drc", "--refill-zones", "--save-board", "--format", "json",
                        "--severity-all", "-o", str(drc), str(pcb)], check=True, capture_output=True)
        return len(json.loads(drc.read_text(encoding="utf-8"))["unconnected_items"])

    def compare(self, root, source, dsn, expected, estimate=None, pour_total=2):
        for planned in (False, True):
            with self.subTest(planned=planned):
                dest = root / ("plan" if planned else "direct")
                dest.mkdir()
                pcb = dest / "out.kicad_pcb"
                report, audit, stages = (dest / f"{name}.json" for name in ("route", "audit", "stages"))
                args = [ROUTER, "--input", dsn, "--output", dest / "out.ses", "--pcb-in", source,
                        "--pcb-out", pcb, "--skip-net", "GND", "--threads", "1",
                        "--report", report, "--audit-json", audit]
                if planned:
                    plan = dest / "plan.json"
                    verify = {"stage": "verify", "params": {"refill_zones": True, "min_routed_ratio": 0.0}}
                    plan.write_text(json.dumps({"schema_version": 1, "stages": [{"stage": "route"}, verify]}))
                    args.extend(["--plan", plan, "--plan-report", stages])
                run = subprocess.run(args, text=True, capture_output=True)
                self.assertEqual(run.returncode, 2 if expected else 0, run.stderr + run.stdout)
                rt.copy_project_rules(str(source), str(pcb))
                self.assertEqual(self.refill(pcb), expected)
                data = json.loads(report.read_text(encoding="utf-8"))
                self.assertEqual(data["connections"] - data["connections_routed"], expected)
                self.assertEqual(data["unrouted_nets"], ["GND"] if expected else [])
                row, = data["pour_connections"]
                self.assertTrue(row["refill_checked"])
                self.assertEqual(row["verified"], pour_total - expected)
                if estimate is not None:
                    self.assertEqual(row["estimated"], estimate)
                self.assertIn(f"verified pour connections {pour_total - expected}", run.stdout)
                verdict = json.loads(audit.read_text(encoding="utf-8"))
                self.assertEqual(verdict["pour_connections"], [row])
                self.assertEqual(verdict["verdict"]["exit_code"], run.returncode)
                self.assertEqual(verdict["verdict"]["verdict"], "incomplete" if expected else "complete-clean")
                if planned:
                    result = json.loads(stages.read_text(encoding="utf-8"))
                    self.assertEqual(result["pour_connections"], [row])
                    self.assertEqual(result["final_metrics"]["unrouted_connections"], expected)
                    self.assertEqual(result["ok"], not expected)

    def test_pic_programmer(self):
        demo = next(p for p in bench.demo_boards() if Path(p).stem == "pic_programmer")
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            pcb, dsn, nets = rt.prepare(demo, tmp, keep_pours=True)
            self.assertEqual(nets, ["GND"])
            # A native input changes the route. Import the DSN session first so both jobs check the same copper.
            ses = root / "plain.ses"
            report = root / "plain.json"
            run = subprocess.run([ROUTER, "--input", dsn, "--output", ses, "--skip-net", "GND",
                                  "--threads", "4", "--report", report], capture_output=True, text=True)
            self.assertEqual(run.returncode, 2, run.stderr)
            row, = json.loads(report.read_text(encoding="utf-8"))["pour_connections"]
            self.assertEqual(row, {"net": "GND", "copper": 0, "estimated": 39, "verified": 0, "refill_checked": False})
            source = root / "plain.kicad_pcb"
            rt.import_ses(pcb, str(ses), str(source))
            native_dsn = root / "native.dsn"
            rt.export_for_routing(str(source), str(native_dsn))
            self.compare(root, source, native_dsn, 2, 39, 39)

    def test_fill(self):
        cutout = "(polygon (pts (xy 15 2.05) (xy 17 2.05) (xy 17 9.95) (xy 15 9.95)))"
        for name, zones, opens, estimate in (
                ("complete", zone(1, 23), 0, 2),
                ("partial", zone(1, 14), 1, 1),
                ("cutout", zone(1, 23, cutout), 1, None),
                ("missing", zone(1, 23, connect="no"), 2, 2),
                ("overlap", zone(1, 15) + zone(14, 23), 0, 2)):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                source, dsn = root / "board.kicad_pcb", root / "board.dsn"
                source.write_text(board(zones))
                if name != "missing":
                    self.assertEqual(self.refill(source), opens)
                rt.export_for_routing(str(source), str(dsn))
                self.compare(root, source, dsn, opens, estimate)

    def test_checkpoint(self):
        # The first route fits between two pads. More clearance moves the signal to the back layer.
        # The two vias and the track between them cut the ground pour.
        pads = "".join(f"""(footprint "T:{net}" (layer "{layer}") (at {x} {y})
          (property "Reference" "{ref}" (at 0 -2) (layer "F.Fab"))
          (pad "1" smd rect (at 0 0) (size 1 1) (layers "{layer}") (net "{net}")))"""
                       for ref, net, layer, x, y in (("G1", "GND", "B.Cu", 4, 6), ("G2", "GND", "B.Cu", 12, 6),
                                                     ("J1", "SIG", "F.Cu", 8, 1.4), ("J2", "SIG", "F.Cu", 8, 10.6)))
        cases = [(mode, enabled) for mode in ("dsn", "pcb", "native") for enabled in (False, True)]
        for mode, checkpoint in cases + [("auto", True)]:
            with self.subTest(mode=mode, checkpoint=checkpoint), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                source, dsn, ses = root / "test.kicad_pcb", root / "test.dsn", root / "out.ses"
                report, audit, stages = (root / f"{name}.json" for name in ("route", "audit", "stages"))
                # A track-only keepout blocks the DSN outline estimate while KiCad refills the pour cleanly,
                # so the native stage keeps the second route until refill verification checks it.
                track_ko = (
                    '(zone (net 0) (net_name "") (layer "B.Cu") (hatch edge 0.5)'
                    ' (keepout (tracks not_allowed) (vias allowed) (pads allowed)'
                    ' (copperpour allowed) (footprints allowed))'
                    ' (polygon (pts (xy 5.5 4.5) (xy 6.5 4.5) (xy 6.5 7.5) (xy 5.5 7.5))))'
                ) if mode == "native" else ""
                pours = zone(1, 23, layer="B.Cu", top=5, bottom=7) + track_ko
                source.write_text(board(pads + pours, pad_width=7.1, pad_net=""))
                self.assertEqual(self.refill(source), 1)
                rt.export_for_routing(str(source), str(dsn))
                args = [ROUTER, "--input", dsn, "--output", ses, "--skip-net", "GND", "--threads", "1",
                        "--report", report, "--plan-report", stages, "--verbose"]
                if checkpoint:
                    args.append("--checkpoint")
                if mode != "dsn":
                    args.extend(["--pcb-in", source, "--audit-json", audit])
                if mode == "auto":
                    args.append("--autoroute")
                else:
                    plan = root / "plan.json"
                    steps = [{"stage": "route"}, {"stage": "route", "id": "wide", "rollback_on_regression": False,
                                                  "params": {"incremental": "off", "clearance_scale": 5}}]
                    if mode == "native":
                        steps.append({"stage": "verify", "params": {"refill_zones": True, "min_routed_ratio": 0.0}})
                    plan.write_text(json.dumps({"schema_version": 1, "stages": steps}))
                    args.extend(["--plan", plan])
                run = subprocess.run(args, text=True, capture_output=True)
                complete = mode != "dsn" and checkpoint
                self.assertEqual(run.returncode, 0 if complete else 2, run.stderr + run.stdout)
                self.assertEqual("kept better earlier checkpoint" in run.stderr, checkpoint and mode != "auto")
                imported = root / "imported.kicad_pcb"
                rt.import_ses(str(source), str(ses), str(imported))
                self.assertEqual(self.refill(imported), 0 if checkpoint else 1)
                data = json.loads(report.read_text(encoding="utf-8"))
                result = json.loads(stages.read_text(encoding="utf-8"))
                metrics = result["final_metrics"]
                vias = 0 if checkpoint else 2
                self.assertEqual(ses.read_text().count("(via "), vias)
                if mode != "auto":
                    self.assertEqual(result["stages"][1]["kept"]["vias"], 2)
                self.assertEqual(metrics["vias"], vias)
                self.assertEqual(data["copper_audit"]["vias"], vias)
                self.assertEqual(metrics["track_mm"], data["copper_audit"]["track_mm"])
                self.assertEqual(result["ok"], complete)
                for counts in (data, metrics):
                    self.assertEqual(counts["connections"], 2)
                    self.assertEqual(counts["connections_routed"], 2 if complete else 1)
                self.assertEqual(data["nets_complete"], 2 if complete else 1)
                self.assertEqual(data["unrouted_nets"], [] if complete else ["GND"])
                row = {"net": "GND", "copper": 0, "estimated": int(mode != "native" and checkpoint),
                       "verified": int(complete), "refill_checked": mode != "dsn"}
                self.assertEqual(data["pour_connections"], [row])
                self.assertEqual(result["pour_connections"], [row])
                if mode != "dsn":
                    verdict = json.loads(audit.read_text(encoding="utf-8"))
                    self.assertEqual(verdict["fab_drills"]["via_drills_checked"], vias)
                    self.assertEqual(verdict["pour_connections"], [row])
                    self.assertEqual(verdict["verdict"]["exit_code"], run.returncode)
                    self.assertEqual(verdict["verdict"]["verdict"], result["verdict"])

    def test_after_repair(self):
        # The estimate misses the link between two zones. The audit removes a stub that extends past the fill.
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source, dsn = root / "board.kicad_pcb", root / "board.dsn"
            stub = '(segment (start 4 6) (end 4 1.2) (width 0.2) (layer "F.Cu") (net "GND"))'
            source.write_text(board(zone(1, 15) + zone(14, 23) + stub))
            self.assertEqual(self.refill(source), 0)
            rt.export_for_routing(str(source), str(dsn))
            plan, stages = root / "plan.json", root / "stages.json"
            plan.write_text(json.dumps({"schema_version": 1, "stages": [{"stage": "route"}, {"stage": "verify"}]}))
            pcb, audit = root / "out.kicad_pcb", root / "audit.json"
            run = subprocess.run([ROUTER, "--input", dsn, "--output", root / "out.ses",
                                  "--pcb-in", source, "--pcb-out", pcb, "--skip-net", "GND",
                                  "--plan", plan, "--plan-report", stages, "--repair-hygiene",
                                  "--audit-json", audit], capture_output=True, text=True)
            self.assertEqual(run.returncode, 0, run.stderr + run.stdout)
            self.assertIn("(segment", source.read_text(encoding="utf-8"))
            self.assertNotIn("(segment", pcb.read_text(encoding="utf-8"))
            self.assertEqual(self.refill(pcb), 0)
            data = json.loads(audit.read_text(encoding="utf-8"))
            result = json.loads(stages.read_text(encoding="utf-8"))
            self.assertEqual(data["verdict"]["exit_code"], 0)
            self.assertTrue(result["ok"])
            self.assertEqual(data["pour_connections"], result["pour_connections"])
            row, = result["pour_connections"]
            self.assertEqual((row["estimated"], row["verified"]), (2, 2))

    def test_stale_fill(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            source, dsn = root / "board.kicad_pcb", root / "board.dsn"
            source.write_text(board(zone(1, 23)))
            self.assertEqual(self.refill(source), 0)
            saved = source.read_text(encoding="utf-8")
            self.assertIn("(filled_polygon", saved)
            self.assertIn("(connect_pads yes", saved)
            source.write_text(saved.replace("(connect_pads yes", "(connect_pads no"), encoding="utf-8")
            rt.export_for_routing(str(source), str(dsn))
            self.compare(root, source, dsn, 2, 2)


if __name__ == "__main__":
    unittest.main()
