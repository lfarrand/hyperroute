# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the SRJ adapter, CLI, optional binding and KiCad projection."""
import copy
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import external_bench as eb  # noqa: E402
import tscircuit_bridge as bridge  # noqa: E402

ROUTER = os.environ.get("KR_ROUTER")
MODULE = os.environ.get("KR_PYTHON_DIR")
if MODULE:
    sys.path.insert(0, MODULE)
    import hyperroute as hr


def dsn():
    # Four independent nets let the CLI and binding use four workers.
    places, nets = [], []
    for n in range(4):
        places.append(f"(place L{n} 2000 {2000 + n * 2000} front 0)")
        places.append(f"(place R{n} 18000 {2000 + n * 2000} front 0)")
        nets.append(f"(net N{n} (pins L{n}-1 R{n}-1))")
    return f'''(pcb board.dsn (resolution um 10) (unit um)
    (structure (layer F.Cu (type signal)) (layer B.Cu (type signal))
      (boundary (path pcb 0 0 0 20000 0 20000 10000 0 10000 0 0))
      (via "Via[0-1]_600:300_um") (rule (width 250) (clearance 200)))
    (placement (component SMD {' '.join(places)}))
    (library (image SMD (pin Rect 1 0 0))
      (padstack Rect (shape (rect F.Cu -300 -300 300 300)) (attach off))
      (padstack "Via[0-1]_600:300_um" (shape (circle F.Cu 600)) (shape (circle B.Cu 600)) (attach off)))
    (network {' '.join(nets)}) (wiring))'''


def sample():
    data, _ = bridge.dsn_to_srj(dsn())
    data["id"] = "test-859"
    data["connections"][0]["id"] = "c0"
    return data


def multilayer():
    data = sample()
    data.update(layerCount=4, bounds=dict(minX=-8.375, minY=2.125, maxX=15.875, maxY=17.0625))
    del data["outline"]
    data["connections"] = [dict(name="A", id="bus:A", pointsToConnect=[
        dict(x=-5.175, y=4.5, layer="top", pointId="a"),
        dict(x=3.25, y=8.375, layer="inner2", pointId="b"),
        dict(x=12.25, y=14.125, layer="bottom", pointId="c")])]
    data["obstacles"] = [dict(type="rect", layers=["top", "inner1"], center=dict(x=-5.175, y=4.5),
                              width=0.6, height=0.5, connectedTo=["bus:A"]),
                         dict(type="rect", layers=["bottom"], center=dict(x=1, y=10),
                              width=1, height=1, connectedTo=[])]
    return data


def projection(data):
    """Project the test traces and terminal contacts to a KiCad 10 board for DRC."""
    names = dict(zip(bridge.srj_layers(data["layerCount"]), ["F.Cu", *[
        f"In{i}.Cu" for i in range(1, data["layerCount"] - 1)], "B.Cu"]))
    lines = ['(kicad_pcb (version 20260206) (generator "test") (general (thickness 1.6))',
             '(layers (0 "F.Cu" signal)']
    for i in range(1, data["layerCount"] - 1):
        lines.append(f'({2 + 2*i} "In{i}.Cu" signal)')
    lines.append('(2 "B.Cu" signal) (25 "Edge.Cuts" user))')
    box = data["bounds"]
    lines.append(f'''(gr_rect (start {box["minX"]} {-box["maxY"]}) (end {box["maxX"]} {-box["minY"]})
        (stroke (width 0.05) (type default)) (fill no) (layer "Edge.Cuts"))''')
    for net in data["connections"]:
        for pin in net["pointsToConnect"]:
            layer = names[pin["layer"]]
            lines.append(f'''(footprint "Test" (layer "F.Cu") (at {pin["x"]} {-pin["y"]})
                (property "Reference" "{pin["pointId"]}" (at 0 0 0) (layer "F.SilkS") hide)
                (pad "1" connect circle (at 0 0) (size 0.15 0.15) (layers "{layer}") (net "{net["name"]}")))''')
    for trace in data["traces"]:
        net = trace["connection_name"]
        for p in trace["route"]:
            if p["route_type"] == "via":
                lines.append(f'''(via (at {p["x"]} {-p["y"]}) (size {p["via_diameter"]})
                    (drill {p["hole_diameter"]}) (layers "F.Cu" "B.Cu") (net "{net}"))''')
        for a, b in zip(trace["route"], trace["route"][1:]):
            lines.append(f'''(segment (start {a["x"]} {-a["y"]}) (end {b["x"]} {-b["y"]})
                (width {a["width"]}) (layer "{names[a["layer"]]}") (net "{net}"))''')
    return "\n".join(lines + [")"])


class Adapter(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.source = self.root / "inputs"
        self.source.mkdir()
        self.work = self.root / "report"
        self.path = self.source / "a.json"
        self.path.write_text(json.dumps(sample()), encoding="utf-8")

    def test_validator_detects_changed_geometry_and_unconnected_terminals(self):
        src = sample()
        out = copy.deepcopy(src)
        out["traces"] = [dict(type="pcb_trace", pcb_trace_id=str(i), connection_name=net["name"],
                              route=[dict(route_type="wire", width=0.25, x=p["x"], y=p["y"], layer="top")
                                     for p in net["pointsToConnect"]]) for i, net in enumerate(src["connections"])]
        out["traces"][0]["connection_id"] = "c0"
        eb.validate_srj(src, out)
        self.assertEqual(eb._segment_gap(-1, 1, -1j, 1j), 0)
        for change in (lambda o: o["bounds"].update(minX=-1),
                       lambda o: o["traces"][0].update(connection_id="c1"),
                       lambda o: o["traces"][1].update(pcb_trace_id="0"),
                       lambda o: o["traces"][0]["route"][0].update(x=2.002),
                       lambda o: o["traces"][0]["route"][0].update(x=0.1),
                       lambda o: o["traces"][0]["route"][1].update(y=4),
                       lambda o: o["traces"][1]["route"][1].update(layer="bottom"),
                       lambda o: o["traces"][0].update(route=[])):
            bad = copy.deepcopy(out)
            change(bad)
            with self.assertRaises(ValueError):
                eb.validate_srj(src, bad)

    def test_adapter_counts_exclusions_errors_and_timeouts(self):
        for n in range(2):
            (self.source / f"{n}.srj").write_text("{}")
        results = [subprocess.CompletedProcess([], 1, stderr="error: SRJ unsupported_exclusions=3: bad"),
                   subprocess.CompletedProcess([], 2, stderr="incomplete"), subprocess.TimeoutExpired([], 1)]
        with patch.object(eb.rt, "run_hidden", side_effect=results):
            self.assertEqual(eb.run_srj_set(self.source, self.work, Path(__file__), 1, 1), 1)
        report = eb.load(self.work / "run.json")
        self.assertEqual((report["expected"], report["passed"], report["excluded_problems"],
                          report["unsupported_exclusions"]), (3, 0, 1, 3))
        with self.assertRaises(ValueError):
            eb.run_srj_set(self.root / "empty", self.work, Path(__file__), 1, 1)

    def test_adapter_requires_a_separate_local_suite(self):
        args = ["--router", __file__, "--scratch", str(self.work), "--srj-dir", str(self.source)]
        for suite in ("srj", "pcb-corpus"):
            with self.assertRaises(SystemExit), patch("sys.stderr"):
                eb.main([suite, *args])

    def test_live_adapter(self):
        if not ROUTER:
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.fail("Set KR_ROUTER")
            self.skipTest("Set KR_ROUTER")
        # KiCad SMD pads need an outer layer. Test inner contacts separately.
        physical = multilayer()
        physical["connections"][0]["pointsToConnect"][1]["layer"] = "top"
        (self.source / "b.srj").write_text(json.dumps(physical))
        (self.source / "c.srj").write_text(json.dumps(multilayer()))
        code = eb.main(["srj", "--srj-dir", str(self.source), "--scratch", str(self.work),
                        "--router", ROUTER, "--cap", "120"])
        report = eb.load(self.work / "run.json")
        self.assertEqual(code, 0, report)
        self.assertEqual(report["passed"], 3)
        for i in range(2):
            data = eb.load(self.work / f"{i}.json")
            if i:
                self.assertTrue(any(t["route"][0]["route_type"] == "via" for t in data["traces"]))
            if os.environ.get("KR_REQUIRE_LIVE") == "1":
                self.assertTrue(shutil.which("kicad-cli"))
                pcb = self.root / f"{i}.kicad_pcb"
                pcb.write_text(projection(data))
                import pcbnew
                board = pcbnew.LoadBoard(str(pcb))
                self.assertEqual(board.GetCopperLayerCount(), data["layerCount"])
                self.assertEqual(len(list(board.GetPads())),
                                 sum(len(n["pointsToConnect"]) for n in data["connections"]))
                self.assertEqual(len(list(board.GetTracks())), sum(max(1, len(t["route"]) - 1)
                                                                    for t in data["traces"]))
                drc = self.root / f"{i}.drc.json"
                subprocess.run(["kicad-cli", "pcb", "drc", "--all-track-errors", "--format", "json",
                                "--output", str(drc), str(pcb)], check=True)
                result = eb.load(drc)
                self.assertEqual(result["violations"], [])
                self.assertEqual(result["unconnected_items"], [])

    @unittest.skipUnless(ROUTER, "Set KR_ROUTER")
    def test_job_reports_the_srj_artifact(self):
        job = self.root / "job.json"
        report = self.root / "result.json"
        output = self.root / "routed.srj"
        job.write_text(json.dumps({"schema": "kr.job.v1", "v": 1, "result_path": str(report),
                                   "args": ["--srj-out", str(output), "--srj-in", str(self.path)]}))
        subprocess.run([ROUTER, "--job-file", str(job)], check=True)
        self.assertEqual(eb.load(report)["artifacts"], {"srj_out": str(output)})
        eb.validate_srj(eb.load(self.path), eb.load(output))

    @unittest.skipUnless(ROUTER, "Set KR_ROUTER")
    def test_cli_rejects_ambiguous_jobs_and_preserves_files(self):
        out = self.root / "out.srj"
        out.write_text("prior")
        args = ["--srj-in", str(self.path), "--srj-out", str(out)]
        for options in (args[:2], args[2:], args + ["--threads"], args + ["--threads", "0"],
                        args + ["--input", "board.dsn"], args + args, args[:-1] + [str(self.path)],
                        args[:-1] + ["bad.ses"], ["--srj-in", "--srj-out", str(out)]):
            self.assertEqual(subprocess.run([ROUTER, *options], capture_output=True).returncode, 64)
        self.assertEqual(eb.load(self.path), sample())
        data = sample()
        data.update(connections=[], obstacles=None, traces={})
        self.path.write_text(json.dumps(data))
        result = subprocess.run([ROUTER, *args], capture_output=True, text=True)
        self.assertIn("unsupported_exclusions=3", result.stderr)
        self.assertEqual(out.read_text(), "prior")
        data = sample()
        data["obstacles"].extend([None, {}])
        self.path.write_text(json.dumps(data))
        result = subprocess.run([ROUTER, *args], capture_output=True, text=True)
        self.assertIn("unsupported_exclusions=2", result.stderr)
        self.assertEqual(out.read_text(), "prior")
        data = sample()
        data["traces"] = [dict(type="pcb_trace", pcb_trace_id="t", connection_name="N0",
                               route=[dict(x=x, y=4, width=0.25, layer="top", route_type="wire")
                                      for x in (2, 18)])]
        self.path.write_text(json.dumps(data))
        self.assertEqual(subprocess.run([ROUTER, *args], capture_output=True).returncode, 3)
        self.assertEqual(out.read_text(), "prior")
        data = sample()
        data["obstacles"].append(dict(type="rect", layers=["top", "bottom"], center=dict(x=10, y=5),
                                      width=2, height=10, connectedTo=[]))
        self.path.write_text(json.dumps(data))
        self.assertEqual(subprocess.run([ROUTER, *args], capture_output=True).returncode, 2)
        self.assertEqual(out.read_text(), "prior")


@unittest.skipUnless(MODULE, "Build with KR_BUILD_PYTHON=ON")
class PythonRoute(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)

    def test_session_parity_and_gil(self):
        path = self.root / "board.dsn"
        path.write_text(dsn())
        board = hr.read_board(path)
        session = path.with_suffix(".ses")
        report = self.root / "report.json"
        seen = set()
        for threads in (1, 4):
            subprocess.run([ROUTER, "--input", str(path), "--output", str(session), "--threads", str(threads),
                            "--report", str(report)], check=True)
            result = hr.route(board, threads=threads)
            self.assertTrue(hr.verify(board, result))
            self.assertEqual(result.connections_routed, 4)
            self.assertEqual(result.session(), session.read_bytes())
            self.assertEqual(result.expansions, eb.load(report)["expansions"])
            seen.add((hashlib.sha256(result.session()).hexdigest(), result.expansions))
        self.assertEqual(len(seen), 1)
        print("CLI and Python, 1 and 4 threads", seen.pop())
        with self.assertRaises(ValueError):
            hr.route(board, -1)
        with self.assertRaises(ValueError):
            hr.verify(hr.read_board(path), result)
        with self.assertRaises(ValueError):
            hr.export_srj(board, result)

        # A sleeping Python thread can wake during the native call only if it releases the GIL.
        ticks = []
        stop = threading.Event()

        def tick():
            while not stop.wait(0.0005):
                ticks.append(time.monotonic())

        worker = threading.Thread(target=tick)
        worker.start()
        try:
            for _ in range(10):
                start = time.monotonic()
                hr.route(board, 1)
                end = time.monotonic()
                if any(start < t < end for t in ticks):
                    break
            else:
                self.fail("No Python thread ran during routing")
        finally:
            stop.set()
            worker.join()

    def test_srj_parity(self):
        path = self.root / "problem.srj"
        path.write_text(json.dumps(multilayer()))
        out = self.root / "routed.json"
        subprocess.run([ROUTER, "--srj-in", str(path), "--srj-out", str(out), "--threads", "4"], check=True)
        for board in (hr.read_board(path), hr.import_srj(path.read_text())):
            result = hr.route(board, 1)
            self.assertTrue(hr.verify(board, result))
            self.assertEqual(hr.export_srj(board, result).encode(), out.read_bytes())
        with self.assertRaisesRegex(ValueError, "unsupported_exclusions=1"):
            hr.import_srj("{}")

    def test_native_board(self):
        path = self.root / "test.kicad_pcb"
        path.write_text(projection(dict(sample(), traces=[])))
        board = hr.read_board(path)
        self.assertTrue(hr.verify(board, hr.route(board, 1)))
        path.write_text(path.read_text().replace("N0", "NEW"))
        with self.assertRaisesRegex(RuntimeError, "changed"):
            hr.route(board, 1)


if __name__ == "__main__":
    unittest.main()
