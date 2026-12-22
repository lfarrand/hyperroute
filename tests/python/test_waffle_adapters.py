#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline tests for the three-engine quality comparison."""
import contextlib
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import Mock, call, patch

HERE = Path(__file__).resolve().parent
SWEEP = HERE.parents[1] / "bench/sweeps/2026-11-27_waffle-routing-quality/all29"
spec = importlib.util.spec_from_file_location("waffle_comparison", SWEEP / "run.py")
run = importlib.util.module_from_spec(spec)
with patch.dict(sys.modules, pcbnew=Mock()), patch.object(sys, "path", sys.path.copy()):
    spec.loader.exec_module(run)

DSN = """(unit um)
    (class default
      (width 150)
      (clearance 225)
    (class power
Via[0-3]_600:300_um
"""
LAYERS = ["Top", "Inner 1", "Inner 2", "Bottom"]
TRACK = dict(kind="track", net="A/B", layer="Top", points=[[1, -2], [3, 4], [5, 0]], width=0.15)
VIA = dict(kind="via", net="GND", x=1.25, y=-0.5, diameter=0.6, drill=0.3)


class Files(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.base = self.root / "tiny.kicad_pcb"

    def replace(self, obj, name, **kwargs):
        p = patch.object(obj, name, **kwargs)
        self.addCleanup(p.stop)
        return p.start()


class Copper(Files):
    def setUp(self):
        super().setUp()
        self.pcb = self.replace(run, "pcbnew", F_Cu=0, B_Cu=31, UNDEFINED_LAYER=-1)
        self.board = self.pcb.LoadBoard.return_value
        info = self.board.GetNetInfo.return_value
        info.NetsByName.return_value = {
            name: Mock(GetNetname=lambda n=name: n, GetNetCode=lambda c=code: c)
            for name, code in [("A{slash}B", 7), ("GND", 2)]}
        self.board.GetLayerID.side_effect = lambda name: {"In1.Cu": 4}.get(name, -1)
        self.board.Zones.return_value = ["graphic", "keep"]
        self.replace(run.hr, "_temporary_graphic_zone", side_effect=lambda zone: zone == "graphic")
        self.copy_rules = self.replace(run.hr, "copy_project_rules")
        self.pcb.VECTOR2I.side_effect = lambda x, y: (x, y)
        self.dest = self.root / "scored.kicad_pcb"

    def test_structure_dimensions(self):
        dsn = self.base.with_suffix(".dsn")
        self.board.GetCopperLayerCount.return_value = 4
        self.board.GetDesignSettings.return_value.m_CopperEdgeClearance = 500000
        self.pcb.ToMM.side_effect = lambda value: value / 1e6
        dsn.write_text("        (width 800)\n        (clearance 999)\n" + DSN)
        self.assertEqual(run.waffle_settings(self.base, dsn), dict(
            width=0.15, clearance=0.225, viaDiameter=0.6, viaDrill=0.3,
            edgeClearance=0.5, layers=LAYERS, multipleClasses=True))
        for content, error in [("(unit mm)", "micrometres"), ("(unit um)", "Missing")]:
            dsn.write_text(content)
            with self.assertRaisesRegex(ValueError, error):
                run.waffle_settings(self.base, dsn)

    def test_copper_keeps_layer_net_and_dimensions(self):
        tracks = [Mock() for _ in range(6)]
        self.pcb.PCB_TRACK.side_effect = tracks
        via = self.pcb.PCB_VIA.return_value
        run.apply_proposal(self.base, self.dest, {"add": [
            *(dict(TRACK, layer=layer) for layer in ["Top", "Inner 1", "Bottom"]), VIA]})
        for i, track in enumerate(tracks):
            start, end = [((1000000, -2000000), (3000000, 4000000)),
                          ((3000000, 4000000), (5000000, 0))][i % 2]
            track.SetStart.assert_called_once_with(start)
            track.SetEnd.assert_called_once_with(end)
            track.SetLayer.assert_called_once_with([0, 4, 31][i // 2])
            track.SetWidth.assert_called_once_with(150000)
            track.SetNetCode.assert_called_once_with(7)
        via.SetPosition.assert_called_once_with((1250000, -500000))
        via.SetLayerPair.assert_called_once_with(0, 31)
        via.SetWidth.assert_called_once_with(600000)
        via.SetDrill.assert_called_once_with(300000)
        via.SetNetCode.assert_called_once_with(2)
        self.assertEqual(self.board.Add.call_args_list, [call(x) for x in [*tracks, via]])
        self.board.Delete.assert_called_once_with("graphic")
        self.pcb.SaveBoard.assert_called_once_with(str(self.dest), self.board)
        self.copy_rules.assert_called_once_with(str(self.base), str(self.dest))

    def test_reject_unmapped_copper_and_save_failure(self):
        for item, error, detail in [
                (dict(TRACK, net="missing"), KeyError, "missing"),
                (dict(TRACK, layer="Mask"), ValueError, "Unmapped signal"),
                (dict(TRACK, layer="Inner 9"), ValueError, "absent"),
                (dict(VIA, toLayer="Inner 1"), ValueError, "non-through"),
                (dict(VIA, kind="pad"), ValueError, "Unmapped copper")]:
            with self.subTest(item=item), self.assertRaisesRegex(error, detail):
                run.apply_proposal(self.base, self.dest, {"add": [item]})
        self.pcb.SaveBoard.assert_not_called()
        self.pcb.SaveBoard.return_value = False
        with self.assertRaisesRegex(RuntimeError, "Could not save"):
            run.apply_proposal(self.base, self.dest, {"add": []})
        self.copy_rules.assert_not_called()


class Scores(Files):
    def setUp(self):
        super().setUp()
        self.dsn = self.base.with_suffix(".dsn")
        self.counts = dict(unconnected=10, unconnected_all=13)
        self.baseline = {"signatures": ["width|old"]}
        self.args = SimpleNamespace(router="router", node="node", waffle="waffle")
        self.process = self.replace(run.hr, "run_tree")
        self.replace(run.hr, "router_command", return_value=(None, ["router"]))
        self.replace(run.hr, "project_rules", return_value=[])
        self.usable = self.replace(run.hr, "session_usable")
        self.import_ses = self.replace(run.hr, "import_ses")
        self.replace(run.hr, "connection_counts", return_value={"unconnected": 3})
        self.replace(run.hr, "drc", return_value={"signatures": ["width|old", "gap|a", "gap|b"]})
        self.replace(run.hr, "copper_stats", return_value={"vias": 12})

    def arm(self, engine, code):
        self.process.return_value = (code, "out", "err")
        return run.run_arm(self.args, engine, self.base, self.dsn, self.root, self.counts, self.baseline)

    def test_scored_session_and_timeout(self):
        for code, status in [(2, "scored"), (None, "timeout_with_session")]:
            with self.subTest(code=code):
                self.usable.return_value = True
                self.assertEqual(self.arm("hyperroute", code), dict(
                    status=status, connections=10, routed=7, unconnected=3, percent=70,
                    off_board=3, vias=12, new_drc=2, new_types={"gap": 2}))
                self.import_ses.assert_called_with(str(self.base), str(self.root / "hyperroute.ses"),
                                                   str(self.root / "hyperroute.kicad_pcb"))
        self.usable.return_value = False
        self.assertEqual(self.arm("hyperroute", None), {"status": "timeout", "cap_seconds": 1200})
        self.assertEqual(self.import_ses.call_count, 2)

    def test_waffle_scores_the_board_independently_of_its_report(self):
        proposal = dict(add=[TRACK], audit={"connections": 9},
                        report=dict(routed=8, pairs=["pair"], alternate="fanout"))
        output = self.root / "v1.json"
        output.write_text(json.dumps(proposal))
        apply = self.replace(run, "apply_proposal")
        result = self.arm("v1", 0)
        self.process.assert_called_once_with(["node", str(SWEEP / "waffle.cjs"), "waffle",
            str(self.base), str(self.root / "rules.json"), "v1", str(output)], 1200)
        apply.assert_called_once_with(self.base, self.root / "v1.kicad_pcb", proposal)
        self.assertEqual(result, dict(status="scored", connections=10, routed=7, unconnected=3,
            percent=70, off_board=3, vias=12, new_drc=2, new_types={"gap": 2},
            waffle_requested=9, waffle_reported_routed=8, declared_pairs=1, strategy="fanout"))
        self.assertEqual((self.root / "v1.log").read_text(), "outerr")
        self.assertEqual(self.arm("v1", None), {"status": "timeout", "cap_seconds": 1200})
        self.assertEqual(self.arm("v1", 2), {"status": "route_error", "exit": 2, "detail": "err"})
        apply.assert_called_once()

    def test_cli_records_scoring_failure_and_continues(self):
        corpus = self.root / "bench/corpus/krt"
        corpus.mkdir(parents=True)
        (corpus / "corpus.json").write_text(json.dumps({"boards": []}))
        self.base.write_bytes(b"source")
        stripped = self.root / "base.kicad_pcb"
        stripped.write_bytes(b"stripped")
        self.replace(run, "REPO", new=self.root)
        self.replace(run.bench, "DEMOS", new=["tiny"])
        self.replace(run.hr, "prepare", return_value=(stripped, self.dsn))
        self.replace(run, "waffle_settings", return_value={"layers": LAYERS})
        self.replace(run.hr, "connection_counts", return_value=self.counts)
        run.hr.drc.side_effect = [self.baseline, SystemExit("DRC failed")]
        self.process.side_effect = [(0, "", ""), (None, "", ""), (1, "", "failed")]
        out = self.root / "out"
        argv = ["run.py", "--demos", str(self.root), "--router", "kr", "--node", "node",
                "--waffle", "waffle", "--out", str(out)]
        with patch.object(sys, "argv", argv), contextlib.redirect_stdout(io.StringIO()):
            run.main()
        def read(name):
            return json.loads((out / "tiny" / name).read_text())
        self.assertEqual(read("hyperroute-score.json"), dict(status="adapter_error", detail="DRC failed"))
        self.assertEqual(read("v1-score.json"), dict(status="timeout", cap_seconds=1200))
        self.assertEqual(read("v2-score.json"), dict(status="route_error", exit=1, detail="failed"))
        self.assertEqual(read("input.json"), dict(board="tiny", suite="demo", connections=10,
            source_board_sha256=hashlib.sha256(b"source").hexdigest(),
            stripped_board_sha256=hashlib.sha256(b"stripped").hexdigest(), waffle_inputs={"layers": LAYERS}))
        self.assertEqual(json.loads((self.root / "rules.json").read_text()), {"layers": LAYERS})
        for extra, detail in [([], "fresh output"), (["--boards", "unknown"], "Missing board")]:
            err = io.StringIO()
            with patch.object(sys, "argv", argv + extra), contextlib.redirect_stderr(err), self.assertRaises(SystemExit):
                run.main()
            self.assertIn(detail, err.getvalue())


@unittest.skipUnless(shutil.which("node"), "Node.js is required for the Waffle adapter")
class WaffleCLI(Files):
    def setUp(self):
        super().setUp()
        runtime = self.root / "tests/fixed-placement-routing/runtime.cjs"
        runtime.parent.mkdir(parents=True)
        shutil.copyfile(HERE / "fixtures/waffle_runtime.cjs", runtime)
        support = self.root / "tests/support"
        support.mkdir()
        (support / "app-source-paths.cjs").write_text(
            'exports.appFile = name => require("node:path").join(__dirname, name);')
        for module in ["board-shape-sources", "import-kicad", "geometry"]:
            (support / (module + ".js")).touch()
        self.rules = self.root / "rules.json"
        self.output = self.root / "proposal.json"

    def invoke(self, engine, plan, settings):
        self.base.write_text(json.dumps(dict(sourceRules=["class"], plan=plan)))
        self.rules.write_text(json.dumps(settings))
        return subprocess.run([shutil.which("node"), SWEEP / "waffle.cjs", self.root,
                               self.base, self.rules, engine, self.output],
                              capture_output=True, text=True, timeout=30)

    def test_engine_options_audit_and_copper(self):
        self.base.with_suffix(".kicad_pro").touch()
        for engine, layers, multi_class in [
                ("v1", LAYERS, True), ("v1", ["Top", "Bottom"], False), ("v2", LAYERS, False)]:
            with self.subTest(engine=engine, layers=layers):
                settings = dict(layers=layers, multipleClasses=multi_class, clearance=0.2,
                                width=0.15, viaDiameter=0.6, viaDrill=0.3)
                proc = self.invoke(engine, {"add": [TRACK, VIA]}, settings)
                self.assertEqual(proc.returncode, 0, proc.stderr)
                options = dict(layers=layers, multipleClasses=multi_class, clearance=0.2)
                if not multi_class:
                    options.update(width=0.15, viaDiameter=0.6, viaDrill=0.3)
                if engine == "v1":
                    multi = len(layers) > 2
                    options.update(fanout=multi, fanoutOptions={"auto": "bga"},
                                   router="multi" if multi else "single")
                self.assertEqual(json.loads(self.output.read_text()), dict(
                    add=[TRACK, VIA], report=dict(engine=engine, options=options),
                    audit=dict(layers=layers, nets=[dict(net="GND", width=0.1), dict(net="VCC", width=0.3)],
                               terminals=3, connections=1,
                               notes=["tiny.kicad_pcb", "tiny.kicad_pro", "rules applied"])))

    def test_reject_edits_and_unknown_engine(self):
        for plan in [dict(add=[], remove=["pad"]), dict(add=[], modify=["pad"]),
                     dict(add=[{"kind": "zone"}])]:
            with self.subTest(plan=plan):
                proc = self.invoke("v2", plan, {"layers": LAYERS})
                self.assertNotEqual(proc.returncode, 0)
                self.assertIn("edits other than new tracks or vias", proc.stderr)
                self.assertFalse(self.output.exists())
        proc = self.invoke("v3", {"add": []}, {"layers": LAYERS})
        self.assertNotEqual(proc.returncode, 0)
        self.assertIn("Select v1 or v2", proc.stderr)
        self.assertFalse(self.output.exists())


if __name__ == "__main__":
    unittest.main()
