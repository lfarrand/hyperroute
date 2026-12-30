# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Live local SDK verification. Set KR_ROUTER to include native cutout parity."""
from __future__ import annotations

import ast
from contextlib import redirect_stdout
from queue import Queue
import cmath
from concurrent.futures import ThreadPoolExecutor
import json
import math
import os
from pathlib import Path
import secrets
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
TOOLS = ROOT / "tools"
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import pyhyperem as em
from pyhyperem import cli_bridge as bridge
from pyhyperem.project import Document
from test_em3d_palace import fixture


def antenna() -> Document:
    return dict(operation="antenna", hz=[1e9, 2e9], delay_s=1e-10, line_ohm=50,
                radiation_ohm=75, match=dict(henry=1e-9), fixture_s=1e-11)


def coupon() -> Document:
    return dict(operation="microstrip", hz=[1e9, 2e9, 5e9],
                line=dict(width_m=0.001, height_m=0.0005, length_m=0.02, eps_r=4))


def palace() -> Document:
    return dict(operation="palace", cutout=fixture(), hz=[1e9, 2e9, 5e9],
                ports=[dict(kind="WavePort", parameters=dict(attribute=i)) for i in (4, 5)])


class Direct(unittest.TestCase):
    def parity(self, job: Document) -> Document:
        data = bridge.execute(job)
        proc = subprocess.run([sys.executable, "-B", "-m", "pyhyperem.cli_bridge"], cwd=TOOLS,
                              input=bridge.canonical(job), stdout=subprocess.PIPE, check=True, timeout=30)
        self.assertEqual(proc.stdout, bridge.canonical(data))
        return data

    def test_microstrip(self) -> None:
        config = self.parity(palace())
        self.assertEqual(config["Boundaries"]["WavePort"][1]["Excitation"], False)
        self.assertEqual(config["Model"]["Refinement"], {"Tol": 0.01, "MaxIts": 5})
        self.assertEqual(config["Solver"]["Driven"]["Samples"][0]["Freq"], [1, 2, 5])
        job = coupon()
        job["line"]["eps_r"] = config["Domains"]["Materials"][1]["Permittivity"]
        data = self.parity(job)
        network = bridge.microstrip(em.Setup("FDTD", tuple(job["hz"])), **job["line"])
        em.assert_passive(network)
        with tempfile.TemporaryDirectory() as work:
            path = Path(work)/"coupon.s2p"
            network.write(path)
            parsed = em.TouchstoneNetwork.read(path, 2)
            self.assertEqual(parsed, network)
        for i, (_, s) in enumerate(parsed.samples):
            self.assertEqual(complex(*data["samples"][i][1][1][0]), s[1][0])
            self.assertIn("wrdata", bridge.full_wave_spice(parsed, i))

    @unittest.skipUnless(shutil.which("ngspice"), "live ngspice not on PATH")
    def test_live_spice_channel(self) -> None:
        job = coupon()
        config = bridge.execute(palace())
        job["line"]["eps_r"] = config["Domains"]["Materials"][1]["Permittivity"]
        line = bridge.microstrip(em.Setup("FDTD", tuple(job["hz"])), **job["line"])
        for i, (_, s) in enumerate(line.samples):
            response = bridge.ngspice(line, i)
            self.assertLess(abs(response-s[1][0]), 1e-8)
            channel = em.SerdesChannel(0.4*abs(response), 0.002, (0.01, -0.02))
            channel.assert_com(3)
            with self.assertRaises(AssertionError):
                channel.assert_com(80)

    def test_antenna_matching_vna(self) -> None:
        job = antenna()
        result = self.parity(job)
        raw = em.Setup("FDTD", tuple(job["hz"])).fdtd(job["delay_s"], 50, 75)
        with tempfile.TemporaryDirectory() as work:
            path = Path(work)/"antenna.s1p"
            raw.series_match(henry=1e-9).write(path)
            measured = em.TouchstoneNetwork.read(path, 1).deembed([job["fixture_s"]])
        for i, (f, s) in enumerate(raw.samples):
            r = 0.2*cmath.exp(-4j*math.pi*f*job["delay_s"])
            self.assertAlmostEqual(s[0][0], r)
            z = 50*(1+r)/(1-r)+2j*math.pi*f*1e-9
            expected = (z-50)/(z+50)*cmath.exp(4j*math.pi*f*job["fixture_s"])
            self.assertAlmostEqual(measured.samples[i][1][0][0], expected)
            self.assertEqual(complex(*result["samples"][i][1][0][0]), measured.samples[i][1][0][0])
        em.VerificationSuite(((1, 1, -10),)).check(measured, {"verdict": "pass"})
        with self.assertRaises(AssertionError):
            em.assert_s_mask(raw, 1, 1, -20)
        with self.assertRaises(AssertionError):
            em.assert_converged({"verdict": "unresolved"})
        with self.assertRaises(AssertionError):
            em.assert_passive(em.TouchstoneNetwork([(1, [[0.8, 0.8], [0.8, 0.8]])]))
        with self.assertRaises(ValueError):
            em.assert_s_mask(raw, 0, 1, -3)

    def test_models(self) -> None:
        original = fixture()
        data = em.StackupMaterials(original).dielectric(1, 4.2, 0.01)
        self.assertEqual(original["stackup"][1]["dk"], 4)
        ports = (em.LumpedPort(4), em.FloquetPort(5, (1, -1), "TE"))
        cfg = em.Setup("Driven", (1e9, 2e9), ports).palace(data)
        self.assertEqual(cfg["Domains"]["Materials"][1]["Permittivity"], 4.2)
        self.assertEqual(cfg["Boundaries"]["FloquetPort"][0]["Order"], [1, -1])
        self.assertEqual(cfg["Boundaries"]["LumpedPort"][0]["R"], 50)
        self.assertEqual(em.Setup("Eigenmode", (5e9,)).palace(data)["Solver"]["Eigenmode"]["Target"], 5)
        for mode in ("PyPEEC", "CMA", "SBR"):
            with self.assertRaises(ValueError):
                em.Setup(mode, (1e9,)).palace(data)
        self.assertEqual(em.Setup("PyPEEC", (1e6,)).pypeec(data, {"radiation": True})["status"],
                         "escalate")
        self.assertEqual(em.FieldsCalculator.energy([2j], [3], [4]), 12)
        study = em.OptimetricsStudy(3)

        def solve(job: Document) -> bool:
            if "dk" not in job:
                raise TimeoutError("censored")
            return bool(job["dk"] > 4)

        result = study.run([{"dk": 3}, {}, {"dk": 5}], solve)
        self.assertEqual(result, [False, None, True])
        self.assertEqual(study.yield_fraction(result), 1/3)
        with self.assertRaises(ValueError):
            study.run([{}]*4, solve)

    def test_validation(self) -> None:
        raw = em.TouchstoneNetwork([(0, [[0j]])])
        for action in (
            lambda: em.Board(ROOT/"missing.kicad_pcb"),
            lambda: em.CutoutBuilder((0, 0, 1, 2), [], 1, 1).request(),
            lambda: em.StackupMaterials(fixture()).dielectric(0, 4, 0),
            lambda: em.StackupMaterials(fixture()).dielectric(1, 1, -1),
            lambda: em.Setup("Driven", (1, 1)),
            lambda: em.Setup("Driven", (1,)).palace(fixture()),
            lambda: em.Setup("FDTD", (1,)).fdtd(100, 50),
            lambda: em.Setup("FDTD", (1,)).fdtd(0, 50),
            lambda: em.Setup("Driven", (1,)).fdtd(1, 50),
            lambda: em.FieldsCalculator.energy([], [], []),
            lambda: em.FieldsCalculator.energy([complex(math.nan)], [1], [1]),
            lambda: em.Setup("Driven", (1,)).pypeec(fixture(), {}),
            lambda: em.OptimetricsStudy.yield_fraction([]),
            lambda: em.TouchstoneNetwork([]),
            lambda: em.TouchstoneNetwork([(0, [[complex(math.nan)]])]),
            lambda: raw.series_match(farad=1),
            lambda: raw.series_match(henry=-1),
            lambda: raw.deembed([]),
            lambda: em.SerdesChannel(1, 0.01).com_db(0),
            lambda: bridge.full_wave_spice(em.TouchstoneNetwork([(1, [[0j]])]), 0),
            lambda: bridge.full_wave_spice(em.TouchstoneNetwork([(1, [[0j, 1], [1, 0j]])]), 0),
            lambda: bridge.execute(dict(operation="bad", hz=[1])),
            lambda: bridge.microstrip(em.Setup("FDTD", (1,)), 1, 1, 2, 4),
        ):
            with self.assertRaises(ValueError):
                action()

    def test_no_default_sockets(self) -> None:
        program = """
import sys
def audit(event, args):
    if event.startswith("socket."):
        raise AssertionError(event)
sys.addaudithook(audit)
from pyhyperem.cli_bridge import execute
import json
for job in json.load(sys.stdin):
    execute(job)
if 'pyhyperem.ipc' in sys.modules:
    raise AssertionError("implicit IPC import")
"""
        subprocess.run([sys.executable, "-B", "-c", program], cwd=TOOLS, check=True,
                       input=json.dumps([antenna(), coupon(), palace()]).encode(), timeout=30)

    def test_annotated_api(self) -> None:
        for path in (TOOLS/"pyhyperem").glob("*.py"):
            for node in ast.walk(ast.parse(path.read_text(encoding="utf-8"))):
                if isinstance(node, ast.FunctionDef):
                    self.assertIsNotNone(node.returns, node.name)
                    for arg in node.args.args + node.args.kwonlyargs:
                        if arg.arg not in ("self", "cls"):
                            self.assertIsNotNone(arg.annotation, node.name)

    @unittest.skipUnless(os.environ.get("KR_ROUTER"), "set KR_ROUTER for native cutout parity")
    def test_native_export(self) -> None:
        data = """(kicad_pcb (layers (0 "F.Cu" signal) (2 "B.Cu" power))
        (setup (stackup (layer "F.Cu" (type "copper") (thickness 0.035))
        (layer "dielectric 1" (type "core") (material "FR4")
        (thickness 0.5) (epsilon_r 4) (loss_tangent 0.015))
        (layer "B.Cu" (type "copper") (thickness 0.035))))
        (footprint "Launch" (layer "F.Cu") (at 1 1) (property "Reference" "J1")
        (pad "1" smd rect (at 0 0) (size 0.4 0.2) (layers "F.Cu") (net "SIG"))
        (pad "2" smd rect (at 0 1) (size 0.4 0.2) (layers "F.Cu") (net "GND"))))"""
        port = {"name": "input"}
        for k, number, net in (("signal", "1", "SIG"), ("return", "2", "GND")):
            port[k] = dict(pad=dict(ref="J1", number=number), layer="F.Cu", net=net)
        builder = em.CutoutBuilder((0, 0, 6000000, 3000000), [port], 2000000, 20000)
        with tempfile.TemporaryDirectory() as work:
            board = Path(work)/"board.kicad_pcb"
            board.write_text(data)
            project = em.Project(em.Board(board), os.environ["KR_ROUTER"])
            request = Path(work)/"request.json"
            request.write_text(json.dumps(builder.request()))
            expected = subprocess.check_output([project.router, "--pcb-in", str(board),
                                                "--em-cutout", str(request)], timeout=30)
            self.assertEqual(project.export(builder), expected)
            self.assertEqual(json.loads(expected)["request"]["ports"], [port])

    @unittest.skipUnless(os.environ.get("KR_ROUTER") and shutil.which("ngspice"),
                         "requires KR_ROUTER and ngspice")
    def test_full_wave_spice(self) -> None:
        # A straight coupon and its independent control, on the native Yee mesh.
        layers = ("F.Cu", "In1.Cu", "In2.Cu", "B.Cu")
        stack = ['(layer "F.Cu" (type copper) (thickness 0.5))']
        for i, name in enumerate(layers[1:], 1):
            stack.append(f'(layer "dielectric {i}" (type core) (material test) '
                         '(thickness 0.5) (epsilon_r 4) (loss_tangent 0.06))')
            stack.append(f'(layer "{name}" (type copper) (thickness 0.5))')
        polygon = "(pts (xy 0 0) (xy 6 0) (xy 6 4) (xy 0 4))"
        pcb = f"""(kicad_pcb (layers (0 "F.Cu" signal) (4 "In1.Cu" power)
          (6 "In2.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))
          (setup (stackup {' '.join(stack)})) (net RF) (net GND)
          (gr_rect (start 0 0) (end 6 4) (layer Edge.Cuts))
          (footprint J (layer F.Cu) (at 0 0) (property Reference J1)
            (pad 1 smd rect (at 0.5 2) (size 1 2) (layers F.Cu) (net RF))
            (pad 2 smd rect (at 5.5 2) (size 1 2) (layers F.Cu) (net RF)))
          (segment (start 1.5 2) (end 4.5 2) (width 2) (layer F.Cu) (net RF))
          (zone (net GND) (layer In1.Cu) (polygon {polygon})
                (filled_polygon (layer In1.Cu) {polygon})))"""
        ports = [dict(signal_net="RF", signal_layer="F.Cu", return_net="GND", return_layer="In1.Cu",
                      direction=direction, plane_um=x, strips_um=list(range(1000, 3001, 500)), z0=50)
                 for direction, x in (("+x", 0), ("-x", 6000))]
        box = dict(stackup_confirmed=True, box_um=[0, 0, 0, 6000, 4000, 3500], feed="J1.1",
                   refill_source="synthetic coupon", pitch_um=500, air_um=2375, refine=False,
                   launches=ports)
        config = dict(loss="debye", hz=[9e9, 10e9, 15e9], steps=3400, cpml=2, pulse_sigma_hz=2e9,
                      isolation_floor=1e-6, backend="planes", disable_gpu=True,
                      straight_board="control.kicad_pcb", dut=box, straight=box)
        with tempfile.TemporaryDirectory() as work:
            path = Path(work)
            board, spec = path/"dut.kicad_pcb", path/"spec.json"
            board.write_text(pcb)
            (path/config["straight_board"]).write_text(pcb)
            spec.write_bytes(bridge.canonical(config))
            project = em.Project(em.Board(board), os.environ["KR_ROUTER"])
            network = project.extract(spec, path/"dut.s2p")
            subprocess.run([project.router, "--pcb-in", str(board), "--fdtd-extract", str(spec),
                            "--output", str(path/"reference.s2p")], check=True, timeout=1800)
            self.assertEqual((path/"dut.s2p").read_bytes(), (path/"reference.s2p").read_bytes())
            for i, (_, s) in enumerate(network.samples):
                voltage = bridge.ngspice(network, i)
                self.assertLess(abs(voltage-s[1][0]), 1e-8)
                em.SerdesChannel(0.4*abs(voltage), 0.002, (0.01,)).assert_com(3)


class LocalIPC(unittest.TestCase):
    def test_cli_daemon(self) -> None:
        from pyhyperem.ipc import stream
        from unittest.mock import patch
        ready: Queue[str] = Queue()

        class Ready:
            def write(self, text: str) -> int:
                if text.strip():
                    ready.put(text)
                return len(text)

            def flush(self) -> None:
                return None

        key = secrets.token_hex(32)
        with patch.dict(os.environ, PYHYPEREM_TOKEN=key), ThreadPoolExecutor(1) as pool:
            with redirect_stdout(Ready()):
                task = pool.submit(bridge.main, ["--em-ipc-server", "tcp:127.0.0.1:0", "--once"])
                endpoint = ready.get(timeout=5)
                events = list(stream(endpoint, key, [palace()]))
                task.result(timeout=5)
        self.assertEqual(events[1]["result"], bridge.execute(palace()))

    def test_transports(self) -> None:
        from pyhyperem.ipc import Server, stream
        key = secrets.token_hex(32)
        with tempfile.TemporaryDirectory() as work:
            native = ("pipe:pyhyperem_"+secrets.token_hex(8) if os.name == "nt"
                      else "unix:"+str(Path(work)/"em.sock"))
            for endpoint in (native, "tcp:127.0.0.1:0"):
                with self.subTest(endpoint=endpoint), ThreadPoolExecutor(1) as pool:
                    server = Server(endpoint, key)
                    try:
                        future = pool.submit(server.serve_one)
                        with self.assertRaises(PermissionError):
                            list(stream(server.endpoint, "x"*64, [antenna()]))
                        future.result(timeout=5)
                        future = pool.submit(server.serve_one)
                        events = list(stream(server.endpoint, key, [antenna(), coupon()]))
                        self.assertEqual([e["event"] for e in events],
                                         ["progress", "result", "progress", "result", "done"])
                        self.assertEqual(events[1]["result"], bridge.execute(antenna()))
                        future.result(timeout=5)
                        future = pool.submit(server.serve_one)
                        cancel = iter([False, True])
                        events = list(stream(server.endpoint, key, [antenna(), coupon()], lambda: next(cancel)))
                        self.assertEqual(events[-1], {"event": "cancelled", "completed": 1})
                        future.result(timeout=5)
                        for jobs in ([], [{}]):
                            future = pool.submit(server.serve_one)
                            self.assertEqual(list(stream(server.endpoint, key, jobs))[-1]["event"], "error")
                            future.result(timeout=5)
                    finally:
                        server.close()

    def test_refusals(self) -> None:
        from pyhyperem.ipc import Server, stream
        for address in ("tcp:0.0.0.0:9000", "tcp:localhost:12", "tcp:127.0.0.1:65536",
                        "unix:relative", "pipe:remote/name"):
            with self.assertRaises(ValueError):
                Server(address, "a"*32)
        with self.assertRaises(ValueError):
            Server("tcp:127.0.0.1:0", "")
        with self.assertRaises(ValueError):
            list(stream("tcp:127.0.0.1:0", "a"*32, [{"data": "a"*(8*1024*1024)}]))


if __name__ == "__main__":
    unittest.main()
