#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for gpuroute integration and external-router backend provenance (Plan items 185, 1096).

Note: These tests run offline with simulated gpuroute.route stubs and fake library bytes.
They verify adapter, round-trip, and benchmark provenance logic only and do NOT qualify
real ROCm HIP hardware execution.
"""
import contextlib
import hashlib
import io
import json
import os
import sys
import tempfile
import types
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import bench  # noqa: E402
import benchmark_graph  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402
import other_routers as orr  # noqa: E402


class FakeGit:
    """Minimal git runner stub for offline other_routers.py tests."""

    def __init__(self, tags=("v0.4.3",), describe="v0.4.3-2-g968c532"):
        self.tags = list(tags)
        self.describe = describe
        self.calls = []

    def __call__(self, cmd, cwd=None):
        self.calls.append((list(cmd), cwd))
        if cmd[:2] == ["git", "ls-remote"]:
            return "".join(f"deadbeef\trefs/tags/{t}\n" for t in self.tags)
        if cmd[:2] == ["git", "clone"]:
            os.makedirs(os.path.join(cmd[-1], ".git"), exist_ok=True)
            return ""
        if "rev-parse" in cmd:
            return "968c532\n"
        if "describe" in cmd:
            return self.describe + "\n"
        if cmd[:2] == [sys.executable, "-c"] and cwd:
            build_dir = os.path.join(cwd, "build")
            os.makedirs(build_dir, exist_ok=True)
            with open(os.path.join(build_dir, orr._gpuroute_lib_name("cpu")), "wb") as f:
                f.write(b"fake-cpu-lib")
            if "build_gpu('hip')" in cmd[2]:
                with open(os.path.join(build_dir, orr._gpuroute_lib_name("hip")), "wb") as f:
                    f.write(b"fake-hip-lib")
            return ""
        return ""


class GpurouteManifestTests(unittest.TestCase):
    def test_gpuroute_spec_and_graph_registration(self):
        self.assertIn("gpuroute", orr.ROUTERS)
        spec = orr.ROUTERS["gpuroute"]
        self.assertEqual(spec["repo"], "https://github.com/mikehoyer/gpuroute.git")
        self.assertEqual(spec["licence"], "MIT")
        self.assertEqual(spec["backend"], "cpu")
        self.assertEqual(spec["python_deps"], ["numpy", "pcbnew"])
        self.assertIn("gpuroute", benchmark_graph.NAMES)
        self.assertEqual(list(benchmark_graph.NAMES), ["hyperroute", *orr.ROUTERS])

    def test_gpuroute_lib_name_and_build_cmd(self):
        self.assertEqual(orr._gpuroute_lib_name("hip"), "libgpuroute_hip.so")
        with mock.patch.object(sys, "platform", "win32"):
            self.assertEqual(orr._gpuroute_lib_name("cpu"), "libgpuroute_cpu.dll")
        with mock.patch.object(sys, "platform", "darwin"):
            self.assertEqual(orr._gpuroute_lib_name("cpu"), "libgpuroute_cpu.dylib")
        with mock.patch.object(sys, "platform", "linux"):
            self.assertEqual(orr._gpuroute_lib_name("cpu"), "libgpuroute_cpu.so")

        cpu_cmd = orr._gpuroute_build_cmd("cpu")
        hip_cmd = orr._gpuroute_build_cmd("hip")
        self.assertEqual(cpu_cmd[:2], [sys.executable, "-c"])
        self.assertIn("build_cpu()", cpu_cmd[2])
        self.assertNotIn("build_gpu('hip')", cpu_cmd[2])
        self.assertIn("build_gpu('hip')", hip_cmd[2])
        with self.assertRaises(ValueError):
            orr._gpuroute_build_cmd("cuda")

    def test_router_binary_path_variants(self):
        with tempfile.TemporaryDirectory() as d:
            self.assertEqual(orr.router_binary_path("freerouting", d, jar="/j/fr.jar"), "/j/fr.jar")
            self.assertTrue(orr.router_binary_path("fastroute", d).endswith(("fastroute", "fastroute.exe")))
            self.assertTrue(orr.router_binary_path("autoroute", d).endswith(("autoroute", "autoroute.exe")))
            self.assertTrue(orr.router_binary_path("pcb-routing", d).endswith(("pcb-routing", "pcb-routing.exe")))
            self.assertTrue(orr.router_binary_path("krt", d).endswith("autoroute.py"))
            self.assertTrue(orr.router_binary_path("tscircuit", d).endswith("package.json"))
            self.assertTrue(orr.router_binary_path("tracemaker", d).endswith("tracemaker"))
            self.assertTrue(orr.router_binary_path("gpuroute", d, backend="cpu").endswith(orr._gpuroute_lib_name("cpu")))
            self.assertTrue(orr.router_binary_path("gpuroute", d, backend="hip").endswith("libgpuroute_hip.so"))
            self.assertIsNone(orr.router_binary_path("unknown", d))

    def test_update_one_gpuroute_cpu_and_hip_and_releases(self):
        with tempfile.TemporaryDirectory(prefix="router dir ") as d:
            git = FakeGit(["v0.3.1", "v0.4.3"])
            spec = dict(orr.ROUTERS["gpuroute"], python_deps=[])
            entry = orr.update_one("gpuroute", spec, d, runner=git)
            self.assertEqual(entry["label"], "gpuroute")
            self.assertEqual(entry["backend"], "cpu")
            self.assertEqual(entry["licence"], "MIT")
            self.assertEqual(entry["version"], "tip v0.4.3-2-g968c532")
            self.assertEqual(entry["binary_sha256"], hashlib.sha256(b"fake-cpu-lib").hexdigest())
            argv = kr.split_command(entry["template"])
            self.assertEqual(argv[0], sys.executable)
            self.assertTrue(argv[1].endswith("other_routers.py"))
            self.assertIn("run-gpuroute", argv)
            self.assertIn("--backend", argv)
            self.assertEqual(argv[argv.index("--backend") + 1], "cpu")
            self.assertEqual(argv[argv.index("--gpuroute-dir") + 1], os.path.join(d, "gpuroute"))
            self.assertEqual(kr.router_kind(entry["template"]), "template-pcb")

            entry_rel = orr.update_one(
                "gpuroute", spec, d, runner=git, releases=True, backend="hip", entry_label="gpuroute-hip",
            )
            self.assertEqual(entry_rel["label"], "gpuroute-hip")
            self.assertEqual(entry_rel["version"], "0.4.3")
            self.assertEqual(entry_rel["backend"], "hip")
            self.assertEqual(entry_rel["binary_sha256"], hashlib.sha256(b"fake-hip-lib").hexdigest())
            argv_hip = kr.split_command(entry_rel["template"])
            self.assertEqual(argv_hip[argv_hip.index("--backend") + 1], "hip")

            with self.assertRaises(ValueError):
                orr.update_one("gpuroute", spec, d, runner=git, backend="invalid")

    def test_update_gpuroute_backend_selector_and_optin_label(self):
        with tempfile.TemporaryDirectory() as d:
            git = FakeGit(["v0.4.3"])
            with mock.patch.dict(orr.ROUTERS["gpuroute"], {"python_deps": []}):
                path, manifest = orr.update(d, only={"gpuroute"}, runner=git, gpuroute_backend="hip")
                self.assertEqual([r["label"] for r in manifest["routers"]], ["gpuroute-hip"])
                self.assertEqual(manifest["routers"][0]["backend"], "hip")

                path2, manifest2 = orr.update(d, only={"gpuroute", "gpuroute-hip"}, runner=git)
                self.assertEqual([r["label"] for r in manifest2["routers"]], ["gpuroute", "gpuroute-hip"])
                self.assertEqual([r["backend"] for r in manifest2["routers"]], ["cpu", "hip"])

                entries = orr.load_manifest_entries(path2, 600)
                self.assertEqual(len(entries), 2)
                self.assertEqual(entries[0]["backend"], "cpu")
                self.assertEqual(entries[1]["backend"], "hip")
                self.assertIn("--time-limit 600", entries[0]["spec"])
                self.assertEqual(entries[0]["binary_sha256"], hashlib.sha256(b"fake-cpu-lib").hexdigest())
                self.assertEqual(entries[1]["binary_sha256"], hashlib.sha256(b"fake-hip-lib").hexdigest())

                with self.assertRaises(ValueError):
                    orr.update(d, only={"gpuroute"}, runner=git, gpuroute_backend="metal")


class KiCad10ShimAndStageTests(unittest.TestCase):
    def test_apply_kicad10_shims_patches_methods_and_is_idempotent(self):
        class FakeZone:
            def __init__(self):
                self.fills = False

            def GetDoNotAllowZoneFills(self):
                return self.fills

            def SetDoNotAllowZoneFills(self, val):
                self.fills = bool(val)

            def GetLocalClearance(self):
                return None

        class FakePad:
            def __init__(self, clearance=None, mask=150000):
                self._c = clearance
                self._m = mask

            def GetLocalZoneConnection(self):
                return 2

            def GetLocalClearance(self):
                return self._c

            def GetLocalClearanceOverrides(self, _ctx=None):
                return None

            def GetSolderMaskExpansion(self):
                return self._m

        class FakeFootprint:
            def GetLocalZoneConnection(self):
                return 1

        class FakeBoard:
            def GetBoardPolygonOutlines(self, out_poly, infer):
                out_poly.append(("inferred", infer))
                return True

        fake_pcbnew = types.SimpleNamespace(
            ZONE=FakeZone, PAD=FakePad, FOOTPRINT=FakeFootprint, BOARD=FakeBoard,
        )
        applied = orr.apply_kicad10_shims(fake_pcbnew)
        self.assertEqual(
            applied,
            [
                "kicad10_board_outline_infer_arg",
                "kicad10_footprint_get_local_zone_connection",
                "kicad10_null_clearance_to_zero",
                "kicad10_pad_get_local_zone_connection",
                "kicad10_zone_get_do_not_allow_zone_fills",
                "kicad10_zone_set_do_not_allow_zone_fills",
            ],
        )
        # Second call is a no-op.
        self.assertEqual(orr.apply_kicad10_shims(fake_pcbnew), [])

        z = FakeZone()
        self.assertFalse(z.GetDoNotAllowCopperPour())
        z.SetDoNotAllowCopperPour(True)
        self.assertTrue(z.GetDoNotAllowCopperPour())
        self.assertEqual(z.GetLocalClearance(), 0)

        p_none = FakePad(clearance=None, mask=None)
        self.assertEqual(p_none.GetZoneConnection(), 2)
        self.assertEqual(p_none.GetLocalClearance(), 0)
        self.assertEqual(p_none.GetLocalClearanceOverrides(None), 0)
        self.assertEqual(p_none.GetSolderMaskExpansion(), 0)

        p_val = FakePad(clearance=250000, mask=50000)
        self.assertEqual(p_val.GetLocalClearance(), 250000)
        self.assertEqual(p_val.GetSolderMaskExpansion(), 50000)

        self.assertEqual(FakeFootprint().GetZoneConnection(), 1)

        out1, out2 = [], []
        b = FakeBoard()
        self.assertTrue(b.GetBoardPolygonOutlines(out1))
        self.assertEqual(out1, [("inferred", False)])
        self.assertTrue(b.GetBoardPolygonOutlines(out2, True))
        self.assertEqual(out2, [("inferred", True)])

    def test_gpuroute_stage_export_module_and_import_fallback(self):
        with tempfile.TemporaryDirectory() as d:
            # Create a fake gpuroute checkout with gpuroute.kicad.export module and legacy kicad/import_solution.py.
            pkg = os.path.join(d, "gpuroute", "kicad")
            os.makedirs(pkg)
            open(os.path.join(d, "gpuroute", "__init__.py"), "w", encoding="utf-8").close()
            open(os.path.join(pkg, "__init__.py"), "w", encoding="utf-8").close()
            export_log = os.path.join(d, "export_argv.json")
            with open(os.path.join(pkg, "export.py"), "w", encoding="utf-8") as f:
                f.write(
                    "import json, sys\n"
                    "def main():\n"
                    f"    with open({export_log!r}, 'w', encoding='utf-8') as fh:\n"
                    "        json.dump(sys.argv, fh)\n"
                    "    return 0\n"
                )
            legacy_dir = os.path.join(d, "kicad")
            os.makedirs(legacy_dir)
            import_log = os.path.join(d, "import_argv.json")
            with open(os.path.join(legacy_dir, "import_solution.py"), "w", encoding="utf-8") as f:
                f.write(
                    "import json, sys\n"
                    f"with open({import_log!r}, 'w', encoding='utf-8') as fh:\n"
                    "    json.dump(sys.argv, fh)\n"
                )

            class FakeZone:
                def GetDoNotAllowZoneFills(self):
                    return True

                def SetDoNotAllowZoneFills(self, _v):
                    pass

            fake_pcb = types.SimpleNamespace(ZONE=FakeZone)
            meta = os.path.join(d, "meta", "shims.json")
            saved_mods = {k: sys.modules.pop(k) for k in list(sys.modules) if k == "gpuroute" or k.startswith("gpuroute.")}
            try:
                rc = orr.gpuroute_stage("export", d, ["in.kicad_pcb", "prob.json"], shim_meta=meta,
                                        pcbnew_loader=lambda: fake_pcb)
                self.assertEqual(rc, 0)
                with open(export_log, encoding="utf-8") as f:
                    self.assertEqual(json.load(f), ["gpuroute-kicad-export", "in.kicad_pcb", "prob.json"])
                with open(meta, encoding="utf-8") as f:
                    self.assertIn("kicad10_zone_get_do_not_allow_zone_fills", json.load(f)["shims"])

                rc2 = orr.gpuroute_stage("import", d, ["in.kicad_pcb", "sol.json", "out", "--no-drc", "--no-fill"],
                                         shim_meta=meta, pcbnew_loader=lambda: fake_pcb)
                self.assertEqual(rc2, 0)
                with open(import_log, encoding="utf-8") as f:
                    self.assertEqual(json.load(f)[1:], ["in.kicad_pcb", "sol.json", "out", "--no-drc", "--no-fill"])

                with self.assertRaises(ValueError):
                    orr.gpuroute_stage("bogus", d, [], pcbnew_loader=lambda: fake_pcb)
            finally:
                for k in list(sys.modules):
                    if k == "gpuroute" or k.startswith("gpuroute."):
                        sys.modules.pop(k, None)
                sys.modules.update(saved_mods)
                if os.path.abspath(d) in sys.path:
                    sys.path.remove(os.path.abspath(d))


class GpurouteRunnerAndProvenanceTests(unittest.TestCase):
    def _make_fake_gpuroute_dir(self, root):
        gdir = os.path.join(root, "gpuroute")
        bdir = os.path.join(gdir, "build")
        os.makedirs(bdir, exist_ok=True)
        lib_path = os.path.join(bdir, orr._gpuroute_lib_name("cpu"))
        with open(lib_path, "wb") as f:
            f.write(b"gpuroute-cpu-binary-bytes")
        return gdir, lib_path

    def test_run_gpuroute_success_and_provenance(self):
        with tempfile.TemporaryDirectory() as d:
            gdir, lib_path = self._make_fake_gpuroute_dir(d)
            pcb = os.path.join(d, "demo.kicad_pcb")
            pcb_out = os.path.join(d, "out", "demo.routed.kicad_pcb")
            prov_path = os.path.join(d, "out", "demo.route.json")
            with open(pcb, "w", encoding="utf-8") as f:
                f.write("(kicad_pcb)")

            seen = []

            def fake_runner(cmd, timeout, env=None, cwd=None):
                seen.append((list(cmd), timeout, env, cwd))
                if "export" in cmd:
                    meta = cmd[cmd.index("--shim-meta") + 1]
                    with open(meta, "w", encoding="utf-8") as f:
                        json.dump({"shims": ["kicad10_zone_get_do_not_allow_zone_fills"]}, f)
                    with open(cmd[-1], "w", encoding="utf-8") as f:
                        json.dump({"format": "gpuroute-problem"}, f)
                    return 0, "exported", ""
                if "-m" in cmd and "gpuroute.route" in cmd:
                    sol_path = cmd[cmd.index("gpuroute.route") + 2]
                    with open(sol_path, "w", encoding="utf-8") as f:
                        json.dump({"format": "gpuroute-solution", "tracks": [], "vias": [],
                                   "stats": {"backend": "cpu"}, "digest": "abc123"}, f)
                    return 0, "routed", ""
                if "import" in cmd:
                    self.assertIn("--no-drc", cmd)
                    self.assertIn("--no-fill", cmd)
                    meta = cmd[cmd.index("--shim-meta") + 1]
                    with open(meta, "w", encoding="utf-8") as f:
                        json.dump({"shims": ["kicad10_zone_set_do_not_allow_zone_fills"]}, f)
                    imp_dir = cmd[cmd.index("--") + 3]
                    os.makedirs(imp_dir, exist_ok=True)
                    with open(os.path.join(imp_dir, "demo.kicad_pcb"), "w", encoding="utf-8") as f:
                        f.write("(kicad_pcb (segment))")
                    return 0, "imported", ""
                raise AssertionError(cmd)

            rc = orr.run_gpuroute(
                gdir, pcb, pcb_out, backend="cpu", time_limit=60,
                provenance_path=prov_path, threads=2, stage_runner=fake_runner,
            )
            self.assertEqual(rc, 0)
            self.assertTrue(os.path.isfile(pcb_out))
            self.assertEqual(len(seen), 3)
            self.assertIn("--threads", seen[1][0])
            self.assertEqual(seen[1][2]["GPUROUTE_BUILD"], os.path.join(gdir, "build"))

            with open(prov_path, encoding="utf-8") as f:
                prov = json.load(f)
            self.assertEqual(prov["backend"], "cpu")
            self.assertEqual(prov["requested_backend"], "cpu")
            self.assertEqual(prov["resolved_backend"], "cpu")
            self.assertEqual(prov["binary_sha256"], hashlib.sha256(b"gpuroute-cpu-binary-bytes").hexdigest())
            self.assertIsNone(prov["failed_stage"])
            self.assertEqual([s["stage"] for s in prov["stages"]], ["export", "route", "import"])
            self.assertEqual([s["exit_code"] for s in prov["stages"]], [0, 0, 0])
            self.assertIn("--no-drc", prov["stages"][2]["command"])
            self.assertIn("--no-fill", prov["stages"][2]["command"])
            self.assertIn("<work>/problem.json", prov["stages"][0]["command"])
            self.assertEqual(prov["shims"], [
                "kicad10_zone_get_do_not_allow_zone_fills",
                "kicad10_zone_set_do_not_allow_zone_fills",
            ])
            self.assertEqual(prov["zone_refill"], "bench_kicad_pipeline")
            self.assertEqual(prov["solution_digest"], "abc123")
            self.assertIsNone(prov["format_downgrade"])

    def test_run_gpuroute_partial_route_still_imports_and_preserves_exit_code(self):
        with tempfile.TemporaryDirectory() as d:
            gdir, _ = self._make_fake_gpuroute_dir(d)
            pcb = os.path.join(d, "demo.kicad_pcb")
            pcb_out = os.path.join(d, "demo.routed.kicad_pcb")
            prov_path = os.path.join(d, "demo.route.json")
            open(pcb, "w", encoding="utf-8").close()

            def fake_runner(cmd, timeout, env=None, cwd=None):
                if "export" in cmd:
                    with open(cmd[-1], "w", encoding="utf-8") as f:
                        json.dump({"format": "gpuroute-problem"}, f)
                    return 0, "", ""
                if "gpuroute.route" in cmd:
                    sol_path = cmd[cmd.index("gpuroute.route") + 2]
                    with open(sol_path, "w", encoding="utf-8") as f:
                        json.dump({"format": "gpuroute-solution", "tracks": [], "vias": [],
                                   "stats": {"backend": "cpu"}}, f)
                    return 1, "partial", ""
                imp_dir = cmd[cmd.index("--") + 3]
                os.makedirs(imp_dir, exist_ok=True)
                with open(os.path.join(imp_dir, "demo.kicad_pcb"), "w", encoding="utf-8") as f:
                    f.write("(kicad_pcb)")
                return 0, "", ""

            rc = orr.run_gpuroute(gdir, pcb, pcb_out, provenance_path=prov_path, stage_runner=fake_runner)
            self.assertEqual(rc, 1)
            self.assertTrue(os.path.isfile(pcb_out))
            with open(prov_path, encoding="utf-8") as f:
                prov = json.load(f)
            self.assertIsNone(prov["failed_stage"])
            self.assertEqual([s["exit_code"] for s in prov["stages"]], [0, 1, 0])

    def test_run_gpuroute_failed_stage_attribution(self):
        for fail_at, expected_rc in (("export", 2), ("route", 124), ("import", 3)):
            with self.subTest(fail_at=fail_at), tempfile.TemporaryDirectory() as d:
                gdir, _ = self._make_fake_gpuroute_dir(d)
                pcb = os.path.join(d, "demo.kicad_pcb")
                pcb_out = os.path.join(d, "demo.routed.kicad_pcb")
                prov_path = os.path.join(d, "demo.route.json")
                open(pcb, "w", encoding="utf-8").close()

                def fake_runner(cmd, timeout, env=None, cwd=None):
                    if "export" in cmd:
                        if fail_at == "export":
                            return 2, "", "export boom"
                        with open(cmd[-1], "w", encoding="utf-8") as f:
                            json.dump({"format": "gpuroute-problem"}, f)
                        return 0, "", ""
                    if "gpuroute.route" in cmd:
                        if fail_at == "route":
                            return None, "", "route timeout"
                        sol_path = cmd[cmd.index("gpuroute.route") + 2]
                        with open(sol_path, "w", encoding="utf-8") as f:
                            json.dump({"format": "gpuroute-solution", "tracks": [], "vias": []}, f)
                        return 0, "", ""
                    return 3, "", "import boom"

                rc = orr.run_gpuroute(gdir, pcb, pcb_out, provenance_path=prov_path, stage_runner=fake_runner)
                self.assertEqual(rc, expected_rc)
                self.assertFalse(os.path.exists(pcb_out))
                with open(prov_path, encoding="utf-8") as f:
                    prov = json.load(f)
                self.assertEqual(prov["failed_stage"], fail_at)
                self.assertEqual(prov["stages"][-1]["stage"], fail_at)
                self.assertIn("error", prov["stages"][-1])

        with self.assertRaises(ValueError):
            orr.run_gpuroute("/tmp/x", "a.kicad_pcb", "b.kicad_pcb", backend="bad")

    def test_cli_dispatch_for_gpuroute_subcommands(self):
        with mock.patch.object(orr, "run_gpuroute", return_value=0) as m_run:
            rc = orr.main(["run-gpuroute", "--gpuroute-dir", "/tmp/g", "--backend", "hip",
                           "--time-limit", "90", "--provenance", "/tmp/p.json", "in.kicad_pcb", "out.kicad_pcb"])
            self.assertEqual(rc, 0)
            m_run.assert_called_once_with(
                "/tmp/g", "in.kicad_pcb", "out.kicad_pcb",
                backend="hip", time_limit=90.0, provenance_path="/tmp/p.json", threads=None,
            )
        with mock.patch.object(orr, "gpuroute_stage", return_value=0) as m_st:
            rc = orr.main(["gpuroute-stage", "import", "--gpuroute-dir", "/tmp/g", "--shim-meta", "/tmp/m.json",
                           "--", "in.kicad_pcb", "sol.json", "/tmp/out", "--no-drc", "--no-fill"])
            self.assertEqual(rc, 0)
            m_st.assert_called_once_with(
                "import", "/tmp/g", ["in.kicad_pcb", "sol.json", "/tmp/out", "--no-drc", "--no-fill"],
                shim_meta="/tmp/m.json",
            )


class ExternalProvenanceSerializationTests(unittest.TestCase):
    def test_sanitize_paths_and_external_helpers(self):
        home = os.path.expanduser("~").replace("\\", "/").rstrip("/")
        self.assertEqual(kr.sanitize_provenance_path(None), None)
        self.assertEqual(kr.sanitize_provenance_path(f"{home}/routers/gpuroute/build/lib.so"),
                         "~/routers/gpuroute/build/lib.so")
        self.assertEqual(kr.sanitize_provenance_path(f"--out={home}/work/a.json"),
                         "--out=~/work/a.json")
        self.assertEqual(kr.sanitize_provenance_command(["python3", f"{home}/a.py"]),
                         ["python3", "~/a.py"])
        self.assertIsNone(kr.file_sha256(None))
        self.assertIsNone(kr.file_sha256("/no/such/file/xyz"))

        self.assertEqual(kr._infer_external_backend("freerouting", ["java", "-jar", "fr.jar"]), "jvm")
        self.assertEqual(kr._infer_external_backend("template", ["python3", "tools/tscircuit_bridge.py"]), "node")
        self.assertEqual(kr._infer_external_backend("template-pcb", ["python3", "other_routers.py", "--backend", "hip"]), "unknown")
        self.assertEqual(kr._infer_external_backend("template-pcb", ["python3", "other_routers.py", "run-gpuroute", "--backend", "cpu"]), "unknown")
        self.assertEqual(kr._infer_external_backend("template", ["/bin/fastroute"]), "cpu")
        self.assertEqual(kr._extract_requested_backend(["python3", "other_routers.py", "--backend", "HIP"]), "hip")
        self.assertEqual(kr._extract_requested_backend(["python3", "other_routers.py", "--backend=cpu"]), "cpu")
        self.assertIsNone(kr._extract_requested_backend(["python3", "other_routers.py", "--backend="]))
        self.assertIsNone(kr._extract_requested_backend(["python3", "other_routers.py", "--backend"]))
        self.assertIsNone(kr._extract_requested_backend([]))
        self.assertFalse(kr._is_gpuroute_command([]))
        self.assertTrue(kr._is_gpuroute_command(["python3", "other_routers.py", "run-gpuroute"]))
        self.assertTrue(kr._is_gpuroute_command(["python3", "-m", "gpuroute.route"]))
        self.assertFalse(kr._is_gpuroute_command(["/bin/fastroute"]))
        self.assertTrue(kr._gpuroute_library_matches_backend("/b/libgpuroute_cpu.so", "cpu"))
        self.assertFalse(kr._gpuroute_library_matches_backend("/b/libgpuroute_hip.so", "cpu"))
        self.assertFalse(kr._gpuroute_library_matches_backend("/b/libgpuroute_cuda.so", "cpu"))
        self.assertTrue(kr._gpuroute_library_matches_backend("/b/libgpuroute_hip.so", "hip"))
        self.assertFalse(kr._gpuroute_library_matches_backend("/b/libgpuroute_cpu.so", "hip"))
        self.assertFalse(kr._gpuroute_library_matches_backend("", "cpu"))
        self.assertFalse(kr._gpuroute_library_matches_backend("/b/lib.so", "unknown"))
        self.assertEqual(kr._infer_external_shims(["python3", "tools/tscircuit_bridge.py"]), ["tscircuit_srj_bridge"])
        self.assertEqual(kr._external_binary_path("freerouting", ["java", "-jar", "/opt/fr.jar"]), "/opt/fr.jar")
        self.assertEqual(kr._external_binary_path("template", ["java", "-jar", "/opt/custom.jar"]), "/opt/custom.jar")
        self.assertEqual(kr._external_binary_path("template-pcb", ["python3", "bridge.py", "--engine", "/opt/eng"]), "/opt/eng")
        self.assertEqual(kr._external_binary_path("template-pcb", ["python3", "/opt/autoroute.py"]), "/opt/autoroute.py")
        self.assertEqual(kr._external_binary_path("template", [sys.executable]), sys.executable)
        self.assertEqual(kr._external_binary_path("template", ["definitely_not_a_real_binary_xyz"]), "definitely_not_a_real_binary_xyz")
        self.assertIsNone(kr._external_binary_path("template", []))
        self.assertEqual(kr.sanitize_provenance_path("/a/b", (("", "<empty>"), ("/a", "<root>"))), "<root>/b")
        self.assertEqual(kr.sanitize_provenance_path("/ab", (("/a", "<root>"),)), "/ab")
        self.assertEqual(kr.sanitize_provenance_path(r"C:\Temp\work\sub\p.json", ((r"C:\Temp\work", "<work>"),)), "<work>/sub/p.json")
        self.assertEqual(kr.sanitize_provenance_path("c:/Temp/work/p.json", (("C:/Temp/work/", "<work>"),)), "<work>/p.json")
        self.assertEqual(kr.sanitize_provenance_path(r"--report=C:\Temp\work\r.json", ((r"C:\Temp\work", "<work>"),)), "--report=<work>/r.json")

        with tempfile.TemporaryDirectory() as d:
            bad_json = os.path.join(d, "bad.json")
            with open(bad_json, "w", encoding="utf-8") as f:
                f.write("{broken")
            self.assertIsNone(kr._load_runner_provenance(bad_json))
            other_json = os.path.join(d, "other.json")
            with open(other_json, "w", encoding="utf-8") as f:
                json.dump({"not": "provenance"}, f)
            self.assertIsNone(kr._load_runner_provenance(other_json))
            code, out, _ = kr.run_tree(
                [sys.executable, "-c", "import os; print(os.environ['KR_TEST_ENV'], os.getcwd())"],
                timeout=10, env=dict(os.environ, KR_TEST_ENV="ok185"), cwd=d,
            )
            self.assertEqual(code, 0)
            self.assertIn("ok185", out)
            self.assertIn(os.path.realpath(d), os.path.realpath(out.strip().split(" ", 1)[1]))

    def test_build_external_provenance_and_bench_enrichment(self):
        with tempfile.TemporaryDirectory() as d:
            jar = os.path.join(d, "freerouting.jar")
            with open(jar, "wb") as f:
                f.write(b"fake-jar")
            prov = kr.build_external_provenance(
                "freerouting", ["java", "-jar", jar, "-de", "a.dsn", "-do", "a.ses"],
                code=0, timed_out=False, elapsed=1.234, refill_routed=False, output_usable=True,
            )
            self.assertEqual(prov["backend"], "jvm")
            self.assertEqual(prov["binary_sha256"], hashlib.sha256(b"fake-jar").hexdigest())
            self.assertIsNone(prov["failed_stage"])
            self.assertEqual(prov["zone_refill"], "none")
            self.assertEqual(prov["stages"][0]["exit_code"], 0)

            # Runner-written provenance with missing output attributes route failure when unset.
            rp = os.path.join(d, "runner.route.json")
            with open(rp, "w", encoding="utf-8") as f:
                json.dump({"backend": "cpu", "stages": [{"stage": "export", "exit_code": 0}]}, f)
            prov2 = kr.build_external_provenance(
                "template-pcb", ["python3", "other_routers.py"],
                code=None, timed_out=True, elapsed=10.0, refill_routed=True, output_usable=False, report_path=rp,
            )
            self.assertEqual(prov2["failed_stage"], "route")
            self.assertEqual(prov2["zone_refill"], "bench_kicad_pipeline")

            # bench.attach_external_provenance leaves hyperroute rows untouched.
            hr_row = {"board": "b", "label": "hyperroute"}
            bench.attach_external_provenance(hr_row, "/bin/hyperroute", {"backend": "cpu"})
            self.assertNotIn("provenance", hr_row)

            # Timeout row from bench.py gets synthesized provenance + manifest metadata.
            timeout_row = {"board": "b", "label": "fastroute", "error": "timeout", "route_seconds": 60,
                           "router_version": "0.1.14 (1234abc)"}
            bench.attach_external_provenance(
                timeout_row, "/opt/fastroute -de {dsn} -do {ses}",
                {"backend": "cpu", "binary_path": jar, "binary_sha256": hashlib.sha256(b"fake-jar").hexdigest(),
                 "source": "https://github.com/parisxmas/fastroute", "licence": "GPL-3.0", "commit": "1234abc"},
            )
            p = timeout_row["provenance"]
            self.assertEqual(p["backend"], "cpu")
            self.assertEqual(p["failed_stage"], "route")
            self.assertTrue(p["stages"][0]["timed_out"])
            self.assertEqual(p["binary_sha256"], hashlib.sha256(b"fake-jar").hexdigest())
            self.assertEqual(p["source"], "https://github.com/parisxmas/fastroute")
            self.assertEqual(p["router_version"], "0.1.14 (1234abc)")

            # Existing provenance with failed_stage=None on an errored row gets attributed to route.
            err_row = {"board": "b", "label": "fastroute", "error": "router exited with 2", "route_seconds": 1.0,
                       "provenance": {"backend": "cpu", "failed_stage": None, "stages": [{"stage": "route", "exit_code": 2}]}}
            bench.attach_external_provenance(err_row, "/opt/fastroute -de {dsn} -do {ses}")
            self.assertEqual(err_row["provenance"]["failed_stage"], "route")

    def test_bench_main_records_provenance_for_manifest_external_routers(self):
        with tempfile.TemporaryDirectory() as d:
            board = os.path.join(d, "tiny.kicad_pcb")
            open(board, "w", encoding="utf-8").close()
            fake_bin = os.path.join(d, "libgpuroute_cpu.so")
            with open(fake_bin, "wb") as f:
                f.write(b"bin-data")
            expected_sha = hashlib.sha256(b"bin-data").hexdigest()
            manifest_path = os.path.join(d, "routers.json")
            with open(manifest_path, "w", encoding="utf-8") as f:
                json.dump({
                    "routers": [{
                        "label": "gpuroute",
                        "source": "https://github.com/mikehoyer/gpuroute",
                        "licence": "MIT",
                        "version": "tip v0.4.3",
                        "commit": "968c532",
                        "backend": "cpu",
                        "binary_path": fake_bin,
                        "binary_sha256": expected_sha,
                        "template": "python3 other_routers.py run-gpuroute --gpuroute-dir /g --backend cpu "
                                    "--time-limit {time_limit} --provenance {report} {pcb} {pcb_out}",
                    }],
                    "failed": {},
                }, f)

            out_json = os.path.join(d, "results.json")

            def fake_run_tree(cmd, timeout):
                row = {
                    "board": "tiny",
                    "router_kind": "template-pcb",
                    "router_exit": 0,
                    "route_seconds": 0.5,
                    "timed_out": False,
                    "refill_routed": True,
                    "score": {"connections": 4, "routed": 4, "unconnected": 0, "percent": 100.0},
                    "copper": {"tracks": 6, "track_mm": 12.0, "vias": 0},
                    "new_violations": [],
                    "stages": {"export": 0.1, "route": 0.5, "import": 0.1, "drc": 0.2},
                    "provenance": {
                        "backend": "cpu",
                        "binary_sha256": expected_sha,
                        "stages": [
                            {"stage": "export", "command": ["python3", "gpuroute-stage", "export"],
                             "exit_code": 0, "timed_out": False, "seconds": 0.1,
                             "shims": ["kicad10_zone_get_do_not_allow_zone_fills"]},
                            {"stage": "route", "command": ["python3", "-m", "gpuroute.route"],
                             "exit_code": 0, "timed_out": False, "seconds": 0.3, "shims": []},
                            {"stage": "import", "command": ["python3", "gpuroute-stage", "import", "--no-drc", "--no-fill"],
                             "exit_code": 0, "timed_out": False, "seconds": 0.1,
                             "shims": ["kicad10_zone_set_do_not_allow_zone_fills"]},
                        ],
                        "failed_stage": None,
                        "shims": ["kicad10_zone_get_do_not_allow_zone_fills", "kicad10_zone_set_do_not_allow_zone_fills"],
                        "format_downgrade": None,
                        "zone_refill": "bench_kicad_pipeline",
                    },
                }
                return 0, json.dumps(row) + "\n", ""

            with mock.patch.object(bench, "run_tree", side_effect=fake_run_tree), \
                 mock.patch.object(sys, "argv", ["bench.py", "--out", os.path.join(d, "o"),
                                                 "--json", out_json, "--others", manifest_path, board]), \
                 contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                rc = bench.main()
            self.assertEqual(rc, 0)
            with open(out_json, encoding="utf-8") as f:
                rows = json.load(f)
            self.assertEqual(len(rows), 1)
            prov = rows[0]["provenance"]
            self.assertEqual(prov["backend"], "cpu")
            self.assertEqual(prov["binary_sha256"], expected_sha)
            self.assertEqual([s["stage"] for s in prov["stages"]], ["export", "route", "import"])
            self.assertIsNone(prov["failed_stage"])
            self.assertEqual(prov["licence"], "MIT")
            self.assertEqual(prov["router_version"], "tip v0.4.3 (968c532)")


class GpurouteBackendVerificationTests(unittest.TestCase):
    """Offline simulated verification of gpuroute backend & library identity (Plan item 1096).

    These tests use simulated stage runners and distinct fake CPU/HIP library bytes.
    They do not qualify real ROCm HIP hardware.
    """

    CPU_BYTES = b"gpuroute-cpu-library-distinct-v1"
    HIP_BYTES = b"gpuroute-hip-library-distinct-v2"

    def _make_gpuroute_dir(self, root, *, with_cpu=True, with_hip=True):
        gdir = os.path.join(root, "gpuroute")
        bdir = os.path.join(gdir, "build")
        os.makedirs(bdir, exist_ok=True)
        cpu_path = os.path.join(bdir, orr._gpuroute_lib_name("cpu"))
        hip_path = os.path.join(bdir, orr._gpuroute_lib_name("hip"))
        if with_cpu:
            with open(cpu_path, "wb") as f:
                f.write(self.CPU_BYTES)
        if with_hip:
            with open(hip_path, "wb") as f:
                f.write(self.HIP_BYTES)
        cpu_sha = hashlib.sha256(self.CPU_BYTES).hexdigest()
        hip_sha = hashlib.sha256(self.HIP_BYTES).hexdigest()
        self.assertNotEqual(cpu_sha, hip_sha)
        return gdir, cpu_path, hip_path, cpu_sha, hip_sha

    def _hip_manifest_meta(self, hip_path, hip_sha):
        return {
            "label": "gpuroute-hip",
            "backend": "hip",
            "requested_backend": "hip",
            "binary_path": hip_path,
            "binary_sha256": hip_sha,
            "source": "https://github.com/mikehoyer/gpuroute",
            "licence": "MIT",
            "commit": "968c532",
        }

    def _cpu_manifest_meta(self, cpu_path, cpu_sha):
        return {
            "label": "gpuroute",
            "backend": "cpu",
            "requested_backend": "cpu",
            "binary_path": cpu_path,
            "binary_sha256": cpu_sha,
            "source": "https://github.com/mikehoyer/gpuroute",
            "licence": "MIT",
            "commit": "968c532",
        }

    def _make_stage_runner(self, solution_payload, *, raw_solution_text=None, write_solution=True,
                           fail_export=False, route_exit=0):
        def fake_runner(cmd, timeout, env=None, cwd=None):
            if "export" in cmd:
                if fail_export:
                    return 2, "", "export failed"
                with open(cmd[-1], "w", encoding="utf-8") as f:
                    json.dump({"format": "gpuroute-problem"}, f)
                return 0, "exported", ""
            if "-m" in cmd and "gpuroute.route" in cmd:
                sol_path = cmd[cmd.index("gpuroute.route") + 2]
                if write_solution:
                    with open(sol_path, "w", encoding="utf-8") as f:
                        if raw_solution_text is not None:
                            f.write(raw_solution_text)
                        else:
                            json.dump(solution_payload, f)
                return route_exit, "routed", ""
            if "import" in cmd:
                imp_dir = cmd[cmd.index("--") + 3]
                os.makedirs(imp_dir, exist_ok=True)
                with open(os.path.join(imp_dir, "demo.kicad_pcb"), "w", encoding="utf-8") as f:
                    f.write("(kicad_pcb (segment))")
                return 0, "imported", ""
            raise AssertionError(cmd)

        return fake_runner

    def _run_all_three_stages(self, d, gdir, requested_backend, stage_runner, manifest_meta):
        pcb = os.path.join(d, "demo.kicad_pcb")
        pcb_out = os.path.join(d, "out", "demo.routed.kicad_pcb")
        prov_path = os.path.join(d, "out", "demo.route.json")
        with open(pcb, "w", encoding="utf-8") as f:
            f.write("(kicad_pcb)")

        rc = orr.run_gpuroute(
            gdir, pcb, pcb_out, backend=requested_backend, time_limit=60,
            provenance_path=prov_path, stage_runner=stage_runner,
        )
        with open(prov_path, encoding="utf-8") as f:
            stage_prov = json.load(f)

        router_cmd = [
            sys.executable, os.path.join(TOOLS, "other_routers.py"), "run-gpuroute",
            "--gpuroute-dir", gdir, "--backend", requested_backend,
            "--time-limit", "60", "--provenance", prov_path, pcb, pcb_out,
        ]
        router_template = " ".join(kr.quote_arg(tok) for tok in router_cmd[:-2]) + " {pcb} {pcb_out}"
        roundtrip_prov = kr.build_external_provenance(
            "template-pcb", router_cmd, code=rc, timed_out=(rc == 124), elapsed=0.5,
            refill_routed=True, output_usable=os.path.isfile(pcb_out), report_path=prov_path,
        )
        bench_row = {
            "board": "demo",
            "label": manifest_meta["label"],
            "router_kind": "template-pcb",
            "router_exit": rc,
            "route_seconds": 0.5,
            "timed_out": rc == 124,
            "refill_routed": True,
            "router_version": "tip v0.4.3 (968c532)",
            "provenance": roundtrip_prov,
        }
        if not os.path.isfile(pcb_out):
            bench_row["error"] = f"router exited with {rc}"
        bench.attach_external_provenance(bench_row, router_template, manifest_meta)
        return rc, stage_prov, roundtrip_prov, bench_row["provenance"]

    def test_confirmed_cpu_execution_end_to_end(self):
        with tempfile.TemporaryDirectory() as d:
            gdir, cpu_path, _, cpu_sha, hip_sha = self._make_gpuroute_dir(d, with_cpu=True, with_hip=True)
            runner = self._make_stage_runner(
                {"format": "gpuroute-solution", "tracks": [], "vias": [],
                 "stats": {"backend": "cpu"}, "digest": "cpu-ok"},
            )
            rc, stage_p, rt_p, bench_p = self._run_all_three_stages(
                d, gdir, "cpu", runner, self._cpu_manifest_meta(cpu_path, cpu_sha),
            )
            self.assertEqual(rc, 0)
            for prov in (stage_p, rt_p, bench_p):
                self.assertEqual(prov["requested_backend"], "cpu")
                self.assertEqual(prov["backend"], "cpu")
                self.assertEqual(prov["resolved_backend"], "cpu")
                self.assertTrue(prov["backend_verified"])
                self.assertFalse(prov["backend_fallback"])
                self.assertIsNone(prov["fallback_reason"])
                self.assertIsNone(prov["backend_verification_reason"])
                self.assertTrue(prov["binary_path"].endswith(orr._gpuroute_lib_name("cpu")))
                self.assertEqual(prov["binary_sha256"], cpu_sha)
                self.assertNotEqual(prov["binary_sha256"], hip_sha)
                self.assertTrue(prov["library_verified"])
                self.assertEqual(prov["stage_report_status"], "ok")

    def test_confirmed_hip_execution_simulated_end_to_end(self):
        # Simulated offline HIP runtime report only (does not qualify real ROCm hardware).
        with tempfile.TemporaryDirectory() as d:
            gdir, _, hip_path, cpu_sha, hip_sha = self._make_gpuroute_dir(d, with_cpu=True, with_hip=True)
            runner = self._make_stage_runner(
                {"format": "gpuroute-solution", "tracks": [], "vias": [],
                 "stats": {"backend": "HIP"}, "digest": "sim-hip-ok"},
            )
            rc, stage_p, rt_p, bench_p = self._run_all_three_stages(
                d, gdir, "hip", runner, self._hip_manifest_meta(hip_path, hip_sha),
            )
            self.assertEqual(rc, 0)
            for prov in (stage_p, rt_p, bench_p):
                self.assertEqual(prov["requested_backend"], "hip")
                self.assertEqual(prov["backend"], "hip")
                self.assertEqual(prov["resolved_backend"], "hip")
                self.assertTrue(prov["backend_verified"])
                self.assertFalse(prov["backend_fallback"])
                self.assertIsNone(prov["fallback_reason"])
                self.assertTrue(prov["binary_path"].endswith("libgpuroute_hip.so"))
                self.assertEqual(prov["binary_sha256"], hip_sha)
                self.assertNotEqual(prov["binary_sha256"], cpu_sha)
                self.assertTrue(prov["library_verified"])

        # Confirmed HIP when HIP library is missing on disk leaves library unset and manifest does not backfill.
        with tempfile.TemporaryDirectory() as d:
            gdir, _, hip_path, _, hip_sha = self._make_gpuroute_dir(d, with_cpu=True, with_hip=False)
            runner = self._make_stage_runner(
                {"format": "gpuroute-solution", "tracks": [], "vias": [], "stats": {"backend": "hip"}},
            )
            rc, stage_p, rt_p, bench_p = self._run_all_three_stages(
                d, gdir, "hip", runner, self._hip_manifest_meta(hip_path, hip_sha),
            )
            self.assertEqual(rc, 0)
            for prov in (stage_p, rt_p, bench_p):
                self.assertEqual(prov["backend"], "hip")
                self.assertTrue(prov["backend_verified"])
                self.assertIsNone(prov["binary_path"])
                self.assertIsNone(prov["binary_sha256"])
                self.assertFalse(prov["library_verified"])

    def test_hip_requested_cpu_fallback_with_known_cpu_library_end_to_end(self):
        with tempfile.TemporaryDirectory() as d:
            gdir, _, hip_path, cpu_sha, hip_sha = self._make_gpuroute_dir(d, with_cpu=True, with_hip=True)
            runner = self._make_stage_runner(
                {"format": "gpuroute-solution", "tracks": [], "vias": [],
                 "stats": {"backend": "cpu", "fallback_reason": "ROCm device unavailable"}},
            )
            rc, stage_p, rt_p, bench_p = self._run_all_three_stages(
                d, gdir, "hip", runner, self._hip_manifest_meta(hip_path, hip_sha),
            )
            self.assertEqual(rc, 0)
            for prov in (stage_p, rt_p, bench_p):
                self.assertEqual(prov["requested_backend"], "hip")
                self.assertEqual(prov["backend"], "cpu")
                self.assertEqual(prov["resolved_backend"], "cpu")
                self.assertTrue(prov["backend_verified"])
                self.assertTrue(prov["backend_fallback"])
                self.assertEqual(prov["fallback_reason"], "ROCm device unavailable")
                self.assertTrue(prov["binary_path"].endswith(orr._gpuroute_lib_name("cpu")))
                self.assertNotIn("hip", os.path.basename(prov["binary_path"]).lower())
                self.assertEqual(prov["binary_sha256"], cpu_sha)
                self.assertNotEqual(prov["binary_sha256"], hip_sha)
                self.assertTrue(prov["library_verified"])

        # Explicit relative CPU library path reported by stats is resolved and hashed.
        with tempfile.TemporaryDirectory() as d:
            gdir, _, hip_path, _, hip_sha = self._make_gpuroute_dir(d, with_cpu=False, with_hip=True)
            custom_rel = os.path.join("alt_build", "libgpuroute_cpu_alt.so")
            custom_abs = os.path.join(gdir, custom_rel)
            os.makedirs(os.path.dirname(custom_abs), exist_ok=True)
            custom_bytes = b"custom-cpu-fallback-lib"
            with open(custom_abs, "wb") as f:
                f.write(custom_bytes)
            custom_sha = hashlib.sha256(custom_bytes).hexdigest()
            runner = self._make_stage_runner(
                {"format": "gpuroute-solution", "tracks": [], "vias": [],
                 "stats": {"backend": "cpu", "library_path": custom_rel}},
            )
            rc, stage_p, rt_p, bench_p = self._run_all_three_stages(
                d, gdir, "hip", runner, self._hip_manifest_meta(hip_path, hip_sha),
            )
            self.assertEqual(rc, 0)
            for prov in (stage_p, rt_p, bench_p):
                self.assertEqual(prov["backend"], "cpu")
                self.assertTrue(prov["backend_fallback"])
                self.assertTrue(prov["binary_path"].endswith("libgpuroute_cpu_alt.so"))
                self.assertEqual(prov["binary_sha256"], custom_sha)
                self.assertNotEqual(prov["binary_sha256"], hip_sha)
                self.assertTrue(prov["library_verified"])

    def test_hip_requested_cpu_fallback_with_unknown_or_omitted_cpu_library_end_to_end(self):
        cases = (
            ("missing_cpu_lib_on_disk", False, {"backend": "cpu"}),
            ("explicit_null_library_path", True, {"backend": "cpu", "library_path": None}),
            ("contradictory_hip_library_path", True, {"backend": "cpu", "library_path": "__HIP__"}),
            ("nonexistent_cpu_library_path", True, {"backend": "cpu", "library_path": "/no/such/libgpuroute_cpu.so"}),
        )
        for case_name, with_cpu, raw_stats in cases:
            with self.subTest(case=case_name), tempfile.TemporaryDirectory() as d:
                gdir, _, hip_path, _, hip_sha = self._make_gpuroute_dir(d, with_cpu=with_cpu, with_hip=True)
                stats = dict(raw_stats)
                if stats.get("library_path") == "__HIP__":
                    stats["library_path"] = hip_path
                runner = self._make_stage_runner(
                    {"format": "gpuroute-solution", "tracks": [], "vias": [], "stats": stats},
                )
                rc, stage_p, rt_p, bench_p = self._run_all_three_stages(
                    d, gdir, "hip", runner, self._hip_manifest_meta(hip_path, hip_sha),
                )
                self.assertEqual(rc, 0)
                for prov in (stage_p, rt_p, bench_p):
                    self.assertEqual(prov["requested_backend"], "hip")
                    self.assertEqual(prov["backend"], "cpu")
                    self.assertEqual(prov["resolved_backend"], "cpu")
                    self.assertTrue(prov["backend_verified"])
                    self.assertTrue(prov["backend_fallback"])
                    self.assertIn("requested hip", prov["fallback_reason"])
                    self.assertIsNone(prov["binary_path"])
                    self.assertIsNone(prov["binary_sha256"])
                    self.assertFalse(prov["library_verified"])
                    self.assertNotIn(hip_sha, json.dumps(prov))

    def test_absent_or_unknown_backend_fails_closed_end_to_end(self):
        cases = (
            ("missing_stats", {"format": "gpuroute-solution", "tracks": [], "vias": []}, None, True, False, 0),
            ("malformed_stats", {"format": "gpuroute-solution", "stats": ["bad"]}, None, True, False, 0),
            ("omitted_backend", {"format": "gpuroute-solution", "stats": {}}, None, True, False, 0),
            ("empty_backend", {"format": "gpuroute-solution", "stats": {"backend": "   "}}, None, True, False, 0),
            ("unknown_backend", {"format": "gpuroute-solution", "stats": {"backend": "unknown"}}, None, True, False, 0),
            ("unrecognized_backend", {"format": "gpuroute-solution", "stats": {"backend": "cuda"}}, None, True, False, 0),
            ("wrong_format", {"format": "other-solution", "stats": {"backend": "hip"}}, None, True, False, 0),
            ("malformed_solution_json", None, "{not-valid-json", True, False, 0),
            ("missing_solution_file", None, None, False, False, 1),
            ("export_stage_failed", None, None, False, True, 0),
        )
        for name, sol, raw_text, write_sol, fail_exp, r_exit in cases:
            with self.subTest(case=name), tempfile.TemporaryDirectory() as d:
                gdir, _, hip_path, _, hip_sha = self._make_gpuroute_dir(d, with_cpu=True, with_hip=True)
                runner = self._make_stage_runner(
                    sol, raw_solution_text=raw_text, write_solution=write_sol,
                    fail_export=fail_exp, route_exit=r_exit,
                )
                _, stage_p, rt_p, bench_p = self._run_all_three_stages(
                    d, gdir, "hip", runner, self._hip_manifest_meta(hip_path, hip_sha),
                )
                for prov in (stage_p, rt_p, bench_p):
                    self.assertEqual(prov["requested_backend"], "hip")
                    self.assertEqual(prov["backend"], "unknown")
                    self.assertIsNone(prov["resolved_backend"])
                    self.assertFalse(prov["backend_verified"])
                    self.assertFalse(prov["backend_fallback"])
                    self.assertIsNone(prov["fallback_reason"])
                    self.assertTrue(prov["backend_verification_reason"])
                    self.assertIsNone(prov["binary_path"])
                    self.assertIsNone(prov["binary_sha256"])
                    self.assertFalse(prov["library_verified"])
                    self.assertNotIn(hip_sha, json.dumps(prov))

    def test_missing_or_malformed_stage_report_and_tampered_claims_fail_closed(self):
        with tempfile.TemporaryDirectory() as d:
            gdir, _, hip_path, _, hip_sha = self._make_gpuroute_dir(d, with_cpu=True, with_hip=True)
            meta = self._hip_manifest_meta(hip_path, hip_sha)
            cmd = [
                sys.executable, os.path.join(TOOLS, "other_routers.py"), "run-gpuroute",
                "--gpuroute-dir", gdir, "--backend", "hip",
                "--time-limit", "60", "--provenance", os.path.join(d, "stage.json"),
                os.path.join(d, "demo.kicad_pcb"), os.path.join(d, "demo.routed.kicad_pcb"),
            ]
            template = " ".join(kr.quote_arg(tok) for tok in cmd[:-2]) + " {pcb} {pcb_out}"

            # 1. Missing stage report
            missing_report = os.path.join(d, "missing.route.json")
            rt_missing = kr.build_external_provenance(
                "template-pcb", cmd, code=0, timed_out=False, elapsed=1.0,
                refill_routed=True, output_usable=True, report_path=missing_report,
            )
            row_missing = {"board": "demo", "label": "gpuroute-hip", "provenance": rt_missing}
            bench.attach_external_provenance(row_missing, template, meta)
            for prov in (rt_missing, row_missing["provenance"]):
                self.assertEqual(prov["requested_backend"], "hip")
                self.assertEqual(prov["backend"], "unknown")
                self.assertIsNone(prov["resolved_backend"])
                self.assertFalse(prov["backend_verified"])
                self.assertEqual(prov["stage_report_status"], "missing")
                self.assertIsNone(prov["binary_path"])
                self.assertIsNone(prov["binary_sha256"])
                self.assertFalse(prov["library_verified"])

            # 2. Malformed JSON, missing backend key, non-dict stage entry
            malformed_payloads = (
                ("bad_json", "{broken"),
                ("missing_backend_key", json.dumps({"router": "gpuroute", "requested_backend": "hip", "stages": []})),
                ("bad_stage_entry", json.dumps({"router": "gpuroute", "backend": "hip", "stages": ["not-a-dict"]})),
            )
            for label, body in malformed_payloads:
                with self.subTest(malformed=label):
                    rp = os.path.join(d, f"{label}.json")
                    with open(rp, "w", encoding="utf-8") as f:
                        f.write(body)
                    rt_mal = kr.build_external_provenance(
                        "template-pcb", cmd, code=0, timed_out=False, elapsed=1.0,
                        refill_routed=True, output_usable=True, report_path=rp,
                    )
                    row_mal = {"board": "demo", "label": "gpuroute-hip", "provenance": rt_mal}
                    bench.attach_external_provenance(row_mal, template, meta)
                    for prov in (rt_mal, row_mal["provenance"]):
                        self.assertEqual(prov["backend"], "unknown")
                        self.assertEqual(prov["requested_backend"], "hip")
                        self.assertFalse(prov["backend_verified"])
                        self.assertEqual(prov["stage_report_status"], "malformed")
                        self.assertIsNone(prov["binary_path"])
                        self.assertIsNone(prov["binary_sha256"])

            # 3. Unverified HIP claim (resolved_backend=None, omitted resolved_backend, contradictory backend)
            unverified_hip_reports = (
                ("resolved_none", {"router": "gpuroute", "backend": "hip", "requested_backend": "hip",
                                   "resolved_backend": None, "binary_path": hip_path, "binary_sha256": hip_sha,
                                   "stages": [{"stage": "route", "exit_code": 0}]}),
                ("no_resolved_key", {"router": "gpuroute", "backend": "hip", "requested_backend": "hip",
                                     "binary_path": hip_path, "binary_sha256": hip_sha,
                                     "stages": [{"stage": "route", "exit_code": 0}]}),
                ("contradictory", {"router": "gpuroute", "backend": "cpu", "requested_backend": "hip",
                                   "resolved_backend": "hip", "binary_path": hip_path, "binary_sha256": hip_sha,
                                   "stages": [{"stage": "route", "exit_code": 0}]}),
                ("verified_false", {"router": "gpuroute", "backend": "hip", "requested_backend": "hip",
                                    "resolved_backend": "hip", "backend_verified": False,
                                    "binary_path": hip_path, "binary_sha256": hip_sha,
                                    "stages": [{"stage": "route", "exit_code": 0}]}),
                ("unknown_resolved", {"router": "gpuroute", "backend": "cuda", "requested_backend": "hip",
                                      "resolved_backend": "cuda", "binary_path": hip_path, "binary_sha256": hip_sha,
                                      "stages": [{"stage": "route", "exit_code": 0}]}),
            )
            for label, payload in unverified_hip_reports:
                with self.subTest(unverified=label):
                    rp = os.path.join(d, f"{label}.json")
                    with open(rp, "w", encoding="utf-8") as f:
                        json.dump(payload, f)
                    rt_unv = kr.build_external_provenance(
                        "template-pcb", cmd, code=0, timed_out=False, elapsed=1.0,
                        refill_routed=True, output_usable=True, report_path=rp,
                    )
                    row_unv = {"board": "demo", "label": "gpuroute-hip", "provenance": rt_unv}
                    bench.attach_external_provenance(row_unv, template, meta)
                    for prov in (rt_unv, row_unv["provenance"]):
                        self.assertEqual(prov["backend"], "unknown")
                        self.assertIsNone(prov["resolved_backend"])
                        self.assertFalse(prov["backend_verified"])
                        self.assertIsNone(prov["binary_path"])
                        self.assertIsNone(prov["binary_sha256"])
                        self.assertFalse(prov["library_verified"])

            # 4. Stale HIP library path/hash attached to a CPU fallback stage report is scrubbed at both layers
            stale_cases = (
                ("stale_hip_path", {"router": "gpuroute", "backend": "cpu", "requested_backend": "hip",
                                    "resolved_backend": "cpu", "binary_path": hip_path, "binary_sha256": hip_sha,
                                    "stages": [{"stage": "route", "exit_code": 0}]}),
                ("stale_hip_hash_only", {"router": "gpuroute", "backend": "cpu", "requested_backend": "hip",
                                         "resolved_backend": "cpu", "binary_path": None, "binary_sha256": hip_sha,
                                         "stages": [{"stage": "route", "exit_code": 0}]}),
            )
            for label, payload in stale_cases:
                with self.subTest(stale=label):
                    rp = os.path.join(d, f"{label}.json")
                    with open(rp, "w", encoding="utf-8") as f:
                        json.dump(payload, f)
                    rt_st = kr.build_external_provenance(
                        "template-pcb", cmd, code=0, timed_out=False, elapsed=1.0,
                        refill_routed=True, output_usable=True, report_path=rp,
                    )
                    row_st = {"board": "demo", "label": "gpuroute-hip", "provenance": rt_st}
                    bench.attach_external_provenance(row_st, template, meta)
                    for prov in (rt_st, row_st["provenance"]):
                        self.assertEqual(prov["backend"], "cpu")
                        self.assertTrue(prov["backend_fallback"])
                        self.assertIsNone(prov["binary_path"])
                        self.assertIsNone(prov["binary_sha256"])
                        self.assertFalse(prov["library_verified"])

            # 5. Opaque manifest path matching HIP meta is scrubbed on CPU fallback by bench.attach_external_provenance
            opaque_hip = os.path.join(d, "opaque_accel.so")
            with open(opaque_hip, "wb") as f:
                f.write(self.HIP_BYTES)
            opaque_meta = self._hip_manifest_meta(opaque_hip, hip_sha)
            row_opaque = {
                "board": "demo",
                "label": "gpuroute-hip",
                "provenance": {
                    "router": "gpuroute",
                    "requested_backend": "hip",
                    "backend": "cpu",
                    "resolved_backend": "cpu",
                    "backend_verified": True,
                    "binary_path": kr.sanitize_provenance_path(opaque_hip),
                    "binary_sha256": hip_sha,
                    "stages": [{"stage": "route", "exit_code": 0}],
                },
            }
            bench.attach_external_provenance(row_opaque, template, opaque_meta)
            self.assertEqual(row_opaque["provenance"]["backend"], "cpu")
            self.assertTrue(row_opaque["provenance"]["backend_fallback"])
            self.assertIsNone(row_opaque["provenance"]["binary_path"])
            self.assertIsNone(row_opaque["provenance"]["binary_sha256"])
            self.assertFalse(row_opaque["provenance"]["library_verified"])

            # 6. Outer bench timeout with no provenance on row fails closed and never backfills HIP manifest
            timeout_row = {"board": "demo", "label": "gpuroute-hip", "error": "timeout", "route_seconds": 120}
            bench.attach_external_provenance(timeout_row, template, meta)
            tp = timeout_row["provenance"]
            self.assertEqual(tp["requested_backend"], "hip")
            self.assertEqual(tp["backend"], "unknown")
            self.assertIsNone(tp["resolved_backend"])
            self.assertFalse(tp["backend_verified"])
            self.assertEqual(tp["stage_report_status"], "missing")
            self.assertEqual(tp["failed_stage"], "route")
            self.assertIsNone(tp["binary_path"])
            self.assertIsNone(tp["binary_sha256"])
            self.assertFalse(tp["library_verified"])
            self.assertEqual(tp["licence"], "MIT")

    def test_bench_main_e2e_prevents_hip_manifest_backfill_on_cpu_fallback(self):
        with tempfile.TemporaryDirectory() as d:
            gdir, _, hip_path, _, hip_sha = self._make_gpuroute_dir(d, with_cpu=False, with_hip=True)
            board = os.path.join(d, "demo.kicad_pcb")
            with open(board, "w", encoding="utf-8") as f:
                f.write("(kicad_pcb)")
            prov_path = os.path.join(d, "demo.route.json")
            pcb_out = os.path.join(d, "demo.routed.kicad_pcb")

            # Stage 1: run_gpuroute requests HIP, runtime falls back to CPU with unknown CPU library.
            runner = self._make_stage_runner(
                {"format": "gpuroute-solution", "tracks": [], "vias": [], "stats": {"backend": "cpu"}},
            )
            rc = orr.run_gpuroute(
                gdir, board, pcb_out, backend="hip", time_limit=60,
                provenance_path=prov_path, stage_runner=runner,
            )
            self.assertEqual(rc, 0)

            # Stage 2: kicad_roundtrip builds round-trip provenance from the stage report.
            template = (
                f"{kr.quote_arg(sys.executable)} {kr.quote_arg(os.path.join(TOOLS, 'other_routers.py'))} "
                f"run-gpuroute --gpuroute-dir {kr.quote_arg(gdir)} --backend hip "
                "--time-limit {time_limit} --provenance {report} {pcb} {pcb_out}"
            )
            rt_cmd = kr.split_command(
                template.replace("{time_limit}", "60")
                .replace("{report}", kr.quote_arg(prov_path))
                .replace("{pcb}", kr.quote_arg(board))
                .replace("{pcb_out}", kr.quote_arg(pcb_out))
            )
            rt_prov = kr.build_external_provenance(
                "template-pcb", rt_cmd, code=0, timed_out=False, elapsed=0.4,
                refill_routed=True, output_usable=True, report_path=prov_path,
            )

            # Stage 3: bench.main runs with a gpuroute-hip manifest carrying HIP binary_path and HIP sha256.
            manifest_path = os.path.join(d, "routers.json")
            with open(manifest_path, "w", encoding="utf-8") as f:
                json.dump({
                    "routers": [{
                        "label": "gpuroute-hip",
                        "source": "https://github.com/mikehoyer/gpuroute",
                        "licence": "MIT",
                        "version": "tip v0.4.3",
                        "commit": "968c532",
                        "backend": "hip",
                        "requested_backend": "hip",
                        "binary_path": hip_path,
                        "binary_sha256": hip_sha,
                        "template": template,
                    }],
                    "failed": {},
                }, f)

            out_json = os.path.join(d, "results.json")

            def fake_bench_run_tree(cmd, timeout):
                row = {
                    "board": "demo",
                    "router_kind": "template-pcb",
                    "router_exit": 0,
                    "route_seconds": 0.4,
                    "timed_out": False,
                    "refill_routed": True,
                    "score": {"connections": 2, "routed": 2, "unconnected": 0, "percent": 100.0},
                    "copper": {"tracks": 3, "track_mm": 6.0, "vias": 0},
                    "new_violations": [],
                    "stages": {"export": 0.1, "route": 0.4, "import": 0.1, "drc": 0.1},
                    "provenance": rt_prov,
                }
                return 0, json.dumps(row) + "\n", ""

            with mock.patch.object(bench, "run_tree", side_effect=fake_bench_run_tree), \
                 mock.patch.object(sys, "argv", ["bench.py", "--out", os.path.join(d, "o"),
                                                 "--json", out_json, "--others", manifest_path, board]), \
                 contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                bench_rc = bench.main()
            self.assertEqual(bench_rc, 0)

            with open(out_json, encoding="utf-8") as f:
                rows = json.load(f)
            self.assertEqual(len(rows), 1)
            final_prov = rows[0]["provenance"]
            self.assertEqual(final_prov["requested_backend"], "hip")
            self.assertEqual(final_prov["backend"], "cpu")
            self.assertEqual(final_prov["resolved_backend"], "cpu")
            self.assertTrue(final_prov["backend_verified"])
            self.assertTrue(final_prov["backend_fallback"])
            self.assertIsNone(final_prov["binary_path"])
            self.assertIsNone(final_prov["binary_sha256"])
            self.assertFalse(final_prov["library_verified"])
            self.assertNotIn(hip_sha, json.dumps(rows[0]))

    def test_normalization_edge_cases_and_non_gpuroute_hip_guard(self):
        # Non-dict input and edge backend tokens in normalize_gpuroute_provenance
        norm_empty = kr.normalize_gpuroute_provenance(None, requested_backend="hip")
        self.assertEqual(norm_empty["backend"], "unknown")
        self.assertEqual(norm_empty["requested_backend"], "hip")
        self.assertFalse(norm_empty["backend_verified"])

        norm_verified_only = kr.normalize_gpuroute_provenance(
            {"backend": "hip", "backend_verified": True, "requested_backend": "hip"},
        )
        self.assertEqual(norm_verified_only["backend"], "hip")
        self.assertEqual(norm_verified_only["resolved_backend"], "hip")
        self.assertTrue(norm_verified_only["backend_verified"])

        norm_unrec = kr.normalize_gpuroute_provenance({"backend": "opencl", "stage_report_status": "ok"})
        self.assertEqual(norm_unrec["backend"], "unknown")
        self.assertEqual(norm_unrec["stage_report_status"], "ok")
        self.assertIn("opencl", norm_unrec["backend_verification_reason"])

        # _resolve_gpuroute_library returns (None, None) for non-supported backend
        self.assertEqual(orr._resolve_gpuroute_library({}, "/tmp", "unknown"), (None, None))

        # Non-gpuroute external router with --backend hip never infers 'hip' or backfills HIP from manifest
        with tempfile.TemporaryDirectory() as d:
            rp = os.path.join(d, "other.route.json")
            with open(rp, "w", encoding="utf-8") as f:
                json.dump({"backend": "cpu", "stages": [{"stage": "route", "exit_code": 0}]}, f)
            p_loaded = kr.build_external_provenance(
                "template", ["/opt/custom_router", "--backend", "hip", "{dsn}", "{ses}"],
                code=0, timed_out=False, elapsed=1.0, refill_routed=False, output_usable=True, report_path=rp,
            )
            self.assertEqual(p_loaded["backend"], "cpu")
            self.assertEqual(p_loaded["requested_backend"], "hip")

            p_missing = kr.build_external_provenance(
                "template", ["/opt/custom_router", "--backend", "hip", "{dsn}", "{ses}"],
                code=0, timed_out=False, elapsed=1.0, refill_routed=False, output_usable=True, report_path=None,
            )
            self.assertEqual(p_missing["backend"], "unknown")
            self.assertEqual(p_missing["requested_backend"], "hip")

            row_custom = {"board": "demo", "label": "custom-gpu", "error": "timeout", "route_seconds": 10}
            bench.attach_external_provenance(
                row_custom, "/opt/custom_router --backend hip {dsn} {ses}",
                {"backend": "hip", "binary_path": "/opt/libhip.so", "binary_sha256": "deadbeef"},
            )
            self.assertEqual(row_custom["provenance"]["backend"], "unknown")
            self.assertEqual(row_custom["provenance"]["requested_backend"], "hip")
            self.assertFalse(row_custom["provenance"]["backend_verified"])
            self.assertIsNone(row_custom["provenance"].get("binary_path"))
            self.assertIsNone(row_custom["provenance"].get("binary_sha256"))

            # Non-gpuroute row that already carries binary_path and binary_sha256 keeps them intact
            row_existing_bin = {
                "board": "demo", "label": "fastroute",
                "provenance": {"backend": "cpu", "binary_path": "/opt/fastroute",
                               "binary_sha256": "1111", "stages": [{"stage": "route", "exit_code": 0}]},
            }
            bench.attach_external_provenance(
                row_existing_bin, "/opt/fastroute -de {dsn} -do {ses}",
                {"backend": "cpu", "binary_path": "/opt/other", "binary_sha256": "2222"},
            )
            self.assertEqual(row_existing_bin["provenance"]["binary_sha256"], "1111")

            # Label-based and meta-based detection in _is_gpuroute_row
            row_by_label = {"board": "demo", "label": "gpuroute-hip"}
            bench.attach_external_provenance(row_by_label, "/opt/wrapper {pcb} {pcb_out}", {})
            self.assertEqual(row_by_label["provenance"]["backend"], "unknown")
            self.assertIsNone(row_by_label["provenance"]["binary_sha256"])

            row_by_meta = {"board": "demo", "label": "custom-alias"}
            bench.attach_external_provenance(
                row_by_meta, "/opt/wrapper {pcb} {pcb_out}",
                {"label": "gpuroute-hip", "backend": "hip", "binary_path": "/opt/libgpuroute_hip.so",
                 "binary_sha256": "deadbeef"},
            )
            self.assertEqual(row_by_meta["provenance"]["backend"], "unknown")
            self.assertEqual(row_by_meta["provenance"]["requested_backend"], "hip")
            self.assertIsNone(row_by_meta["provenance"]["binary_path"])
            self.assertIsNone(row_by_meta["provenance"]["binary_sha256"])


if __name__ == "__main__":
    unittest.main()
