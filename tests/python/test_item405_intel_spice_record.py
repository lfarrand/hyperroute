# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the archived Intel Item 405 measurements without a GPU or solver."""

import hashlib
import json
import math
from pathlib import Path
import struct
import unittest


RECORD = (Path(__file__).resolve().parents[2] / "bench" / "sweeps"
          / "2026-12-30_item405-ub3-intel-gpu-spice" / "results.json")


class IntelSpiceRecord(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.record = json.loads(RECORD.read_text(encoding="utf-8"))

    def test_provenance_and_hardware(self):
        r = self.record
        self.assertEqual(r["schema_version"], 1)
        self.assertEqual(r["item"], 405)
        self.assertEqual(r["date"], "2026-12-30")
        self.assertEqual(r["host"], "ub-3")
        self.assertEqual(r["base"], "2829a362f608ff4308aba81e9cd347aa33ee9af8")
        self.assertIs(r["build"]["KR_SPICE_VULKAN"], True)
        self.assertIs(r["build"]["KR_BUILD_GUI"], False)
        self.assertEqual(r["build"]["configuration"], "Release")
        device = r["device"]
        self.assertEqual(device["vendorID"], "0x8086")
        self.assertEqual(device["deviceID"], "0x46d1")
        self.assertEqual(device["deviceName"], "Intel(R) Graphics (ADL-N)")
        self.assertEqual(device["deviceType"], "PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU")
        self.assertEqual(device["apiVersion"], "1.4.354")
        self.assertEqual(device["driverInfo"], "Mesa 26.2.4-1ubuntu1~26.04.1")
        self.assertIs(type(device["shaderFloat64"]), bool)
        self.assertEqual(device["subgroupSize"], 32)

    def test_backend_and_error(self):
        r = self.record
        self.assertEqual(r["default_backend"], "CPU")
        self.assertEqual(r["requested_backend"], "Vulkan")
        self.assertIs(r["device_limits_injected"], False)
        error = r["max_abs_error_v"]
        self.assertIs(type(error), float)
        self.assertTrue(0 <= error <= 1e-12)
        if r["device"]["shaderFloat64"]:
            self.assertEqual(r["used_backend"], "Vulkan")
            self.assertEqual(r["refusal"], "None")
            self.assertIs(r["cpu_fallback_enforced"], False)
        else:
            self.assertEqual(r["used_backend"], "CPU")
            self.assertEqual(r["refusal"], "NoFloat64")
            self.assertEqual(r["diagnostic"], "Vulkan shaderFloat64 is unavailable")
            self.assertIs(r["cpu_fallback_enforced"], True)
            self.assertEqual(r["byte_identical_percent"], 100)
            self.assertEqual(r["vulkan_factorizations"], 0)
            self.assertEqual(r["pcg_solves"], 0)
            self.assertEqual(r["cpu_direct_solves_per_trace"], 4)
            self.assertEqual(error, 0.0)

    def test_waveform_replay(self):
        r = self.record
        self.assertEqual(r["steps"], 4)
        self.assertEqual(r["time_step_s"], 1e-12)
        self.assertEqual(r["probes"], ["1", "2"])
        self.assertEqual(r["pcg_iteration_limits"], [0, 1, 32])
        self.assertEqual([case["nodes"] for case in r["ladders"]], [14000, 35000])
        repeat = r["repeatability"]
        self.assertEqual(repeat["identical_runs"], 5)
        hashes = repeat["sha256"]
        self.assertEqual(len(hashes), 5)
        self.assertRegex(hashes[0], r"^[0-9a-f]{64}$")
        self.assertEqual(hashes, [hashes[0]] * 5)
        cpu = hashlib.sha256()
        for case in r["ladders"]:
            samples = case["cpu_volts"]
            self.assertEqual([len(row) for row in samples], [4, 4])
            values = samples[0] + samples[1]
            self.assertTrue(all(math.isfinite(v) for v in values))
            self.assertGreater(values[2], 0.001)
            self.assertGreater(values[6], 0)
            wave = struct.pack("<8d", *values)
            self.assertEqual(hashlib.sha256(wave).hexdigest(), case["default_sha256"])
            cpu.update(wave * len(r["pcg_iteration_limits"]))
        if r["cpu_fallback_enforced"]:
            self.assertEqual(hashes[0], cpu.hexdigest())

    def test_independent_references_and_cli(self):
        for case in self.record["ladders"]:
            with self.subTest(nodes=case["nodes"]):
                cli = case["cli"]
                self.assertEqual(cli["default_solver"], "sparse-lu")
                self.assertEqual(cli["external_solver"], "klu")
                self.assertEqual(cli["failures"], 0)
                self.assertRegex(cli["default_sha256"], r"^[0-9a-f]{64}$")
                self.assertEqual(cli["default_sha256"], cli["native_sha256"])
                for key, rms, peak in (("sparse_lu", 1e-12, 1e-12), ("klu", 0.001, 0.005)):
                    probes = case[key]
                    self.assertEqual(len(probes), 2)
                    for probe in probes:
                        self.assertTrue(0 <= probe["rms_v"] <= rms)
                        self.assertTrue(probe["rms_v"] <= probe["peak_v"] <= peak)

    def test_catch_and_offline_execution(self):
        r = self.record
        self.assertEqual(r["network_syscalls"], 0)
        self.assertIsNone(r["speed_claim"])
        for name in ("item405", "spice"):
            suite = r["catch2"][name]
            self.assertIn("[spice_gpu]", suite["filter"])
            self.assertGreaterEqual(suite["cases"], 7)
            self.assertGreater(suite["assertions"], suite["cases"])
            self.assertEqual(suite["passed"], suite["cases"])
            self.assertEqual(suite["failed"], 0)
            self.assertEqual(suite["skipped"], 0)
        self.assertIn("[spice_sim]", r["catch2"]["spice"]["filter"])

    def test_no_local_paths(self):
        # All recorded values are names, diagnostics or measurements.
        self.assertNotRegex(json.dumps(self.record, ensure_ascii=False), r"[/\\]")


if __name__ == "__main__":
    unittest.main()
