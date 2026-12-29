# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline driver checks plus live tests when a native advice helper is supplied."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parent))
import test_local_circuit_llm as fixture
import local_circuit_gpu as gpu


def approve(backend, path):
    return gpu.GpuHelper(backend, path, gpu.cpu._digest(path.read_bytes()))


def reply(backend, packet):
    values = iter(map(int, packet.split()))
    tokens = []
    for _ in range(next(values)):
        pairs = [(next(values), next(values)) for _ in range(next(values))]
        tokens.append(str(sorted(pairs, key=lambda pair: (-pair[1], pair[0]))[0][0]))
    return [backend + " gpu 1 Test device", *tokens]


class LocalGpu(unittest.TestCase):
    def setUp(self):
        self.case = fixture.LocalAdvice()
        self.case.setUp()
        self.addCleanup(self.case.doCleanups)
        self.helper = approve("vulkan", Path(__file__).resolve())
        self.selection = self.case.selection

    def authority(self):
        return dict(route_hashes={p.name: gpu.cpu._digest(p.read_bytes())
                                  for p in self.case.b.glob("default.*")},
                    verdicts=self.case.target["checks"])

    def compare(self, helper):
        return gpu.compare(self.case.reader, *self.selection, model=self.case.model,
                           authoritative=self.authority, helper=helper)

    def test_platforms_numeric_protocol_and_pins(self):
        control = self.case.explain()
        for system in ("Windows", "Linux"):
            for backend in ("vulkan", "cuda"):
                with self.subTest(system=system, backend=backend), \
                        mock.patch.object(gpu.platform, "system", return_value=system), \
                        mock.patch.object(socket, "socket", side_effect=AssertionError("network")):
                    helper = self.helper._replace(backend=backend)
                    launch = subprocess.run
                    copies = []

                    def run(args, **kw):
                        if len(args) > 1:
                            return launch(args, **kw)
                        path = Path(args[0])
                        copies.append(path)
                        self.assertEqual(path.read_bytes(), helper.path.read_bytes())
                        self.assertEqual(path.parent, Path(kw["cwd"]))
                        self.assertRegex(kw["input"], rb"^[0-9 ]+\n$")
                        data = "\n".join(reply(backend, kw["input"])).encode()
                        return subprocess.CompletedProcess(args, 0, stdout=data)

                    with mock.patch.object(subprocess, "run", run):
                        result = self.compare(helper)
                    self.assertEqual(len(copies), 1)
                    self.assertFalse(copies[0].exists())
                    self.assertEqual(result["status"], "verified", result.get("reason"))
                    self.assertEqual(result["host"]["backend"], backend)
                    self.assertEqual(result["host"]["status"], "available")
                    for arm in ("with_example", "without_example"):
                        self.assertEqual(result[arm], control[arm])
                    row, = result["variants"]
                    self.assertEqual(row["contexts"], 15)
                    self.assertEqual(row["weights"], self.case.model.model.sha256)
                    self.assertEqual(row["helper_sha256"], helper.sha256)

    def test_host_missing_approval_and_wrong_backend(self):
        with mock.patch.object(gpu.platform, "system", return_value="Darwin"), \
                mock.patch.object(gpu, "_dispatch", side_effect=AssertionError("unexpected dispatch")):
            self.assertEqual(self.compare(self.helper)["host"]["status"], "unavailable")
        with mock.patch.object(gpu.platform, "system", return_value="Windows"):
            for helper in (self.helper._replace(backend="other"), self.helper._replace(sha256="0" * 64),
                           self.helper._replace(path=Path("relative")), self.helper._replace(path=Path("//host/f"))):
                result = self.compare(helper)
                self.assertEqual(result["host"]["status"], "unavailable")
                self.assertEqual(result["evidence"], self.case.reader.query(*self.selection))
                self.assertNotIn("with_example", result)

    def test_no_verified_control_does_not_probe_driver(self):
        self.case.reader.read = frozenset()
        with mock.patch.object(gpu.platform, "system", return_value="Linux"), \
                mock.patch.object(gpu, "_dispatch", side_effect=AssertionError("unexpected dispatch")):
            result = self.compare(self.helper)
        self.assertEqual(result["host"]["status"], "unprobed")
        self.assertEqual(result["reason"], "No verified portable control")
        self.assertEqual(result["variants"], [])

    @mock.patch.object(gpu.platform, "system", return_value="Linux")
    def test_refuse_all_mismatches(self, system):
        for failure in ("empty", "wrong API", "bad winner", "extra", "verdict", "revision", "timeout"):
            def bad(folder, helper, packet):
                lines = reply(helper.backend, packet)
                if failure == "empty":
                    return []
                if failure == "wrong API":
                    lines[0] = "cuda gpu 1 Other"
                if failure == "bad winner":
                    lines[-1] = str((int(lines[-1]) + 1) % 1024)
                if failure == "extra":
                    lines.append("invented claim")
                if failure == "verdict":
                    self.case.target["checks"]["extra"] = "fail"
                if failure == "revision":
                    (self.case.b / "design.sch").write_bytes(b"edited")
                if failure == "timeout":
                    raise subprocess.TimeoutExpired("advice", 30)
                return lines

            with self.subTest(failure=failure), mock.patch.object(gpu, "_dispatch", side_effect=bad) as call:
                result = self.compare(self.helper)
                call.assert_called_once()
                self.assertEqual(result["status"], "unknown")
                self.assertNotIn("with_example", result)
                self.assertNotIn("invented claim", str(result))
                self.assertEqual(result["evidence"], self.case.reader.query(*self.selection))
                if failure == "revision":
                    (self.case.b / "design.sch").write_bytes(b"B design")

    def test_native_error_and_oversize_response(self):
        for rc, data, message in [(1, b"", "No CUDA device"), (0, b"x" * 32769, "Oversize")]:
            result = subprocess.CompletedProcess([], rc, stdout=data, stderr=b"No CUDA device")
            with tempfile.TemporaryDirectory() as folder, mock.patch.object(subprocess, "run", return_value=result):
                with self.assertRaisesRegex((ValueError, RuntimeError), message):
                    gpu._dispatch(folder, self.helper, b"")

    def live(self, backend):
        path = Path(os.environ["KR_ADVICE_" + backend.upper()]).resolve()
        helper = approve(backend, path)
        before = fixture.snapshot(self.case.b, self.case.library)
        with ThreadPoolExecutor(2) as pool:
            reports = list(pool.map(self.compare, [helper, helper]))
        self.assertEqual(reports[0], reports[1])
        self.assertEqual(reports[0]["status"], "verified", reports[0].get("reason"))
        self.assertEqual(reports[0]["variants"][0]["backend"], backend)
        self.assertEqual(fixture.snapshot(self.case.b, self.case.library), before)
        self.case.save("Check R2 pin 1", self.case.key)
        self.assertEqual(self.compare(helper)["with_example"]["check"], "selected_pin_map")
        # Cover the full 4096-row limit, the unsigned high bit, ties and a partial final workgroup.
        triples = [[i // 1024, i % 1024, i % 1024, 1] for i in range(4094)]
        triples += [[0, 3, 5, 2**31], [0, 3, 0, 2**31]]
        groups, packet = gpu._packet(triples)
        with tempfile.TemporaryDirectory() as folder:
            lines = gpu._dispatch(folder, helper, packet)
        self.assertEqual(len(lines), len(groups) + 1)
        self.assertEqual(lines[1:], reply(backend, packet)[1:])
        for malformed in (b"0", b"4097", b"1 0", b"1 1 1", b"1 1 1024 1", b"1 1 1 -1",
                          b"1 1 2 2147483649", b"1 1 1 0", b"1 1 1 1 extra"):
            with tempfile.TemporaryDirectory() as folder, self.assertRaisesRegex(RuntimeError, "model|context|input|count|data"):
                gpu._dispatch(folder, helper, malformed)

    @unittest.skipUnless(os.environ.get("KR_ADVICE_VULKAN"), "Vulkan helper not configured")
    def test_live_vulkan(self):
        self.live("vulkan")

    @unittest.skipUnless(os.environ.get("KR_ADVICE_CUDA"), "CUDA helper not configured")
    def test_live_cuda(self):
        self.live("cuda")


if __name__ == "__main__":
    unittest.main()
