#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit and workflow contract tests for deterministic standalone GUI release zips."""
from __future__ import annotations

from contextlib import redirect_stdout
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
import zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))

import package_gui_release as pgr  # noqa: E402
import package_release as pr  # noqa: E402


def _run_main(argv: list[str], root: str = ROOT) -> tuple[int, str]:
    buf = io.StringIO()
    with redirect_stdout(buf):
        code = pgr.main(argv, root=root)
    return code, buf.getvalue()


class FakeCompleted:
    def __init__(self, returncode: int = 0, stdout: str = "", stderr: str = ""):
        self.returncode = returncode
        self.stdout = stdout
        self.stderr = stderr


class PackageGuiReleaseTests(unittest.TestCase):
    def _make_fake_repo(self, root: Path, version: str = "1.2.3") -> None:
        root.mkdir(parents=True, exist_ok=True)
        (root / "CMakeLists.txt").write_text(f"project(hyperroute VERSION {version})\n", encoding="utf-8")
        for doc in ("LICENSE", "NOTICE", "README.md"):
            (root / doc).write_text(f"{doc} contents\n", encoding="utf-8")

    def _make_fake_build(self, build: Path, platform: str, *, with_app: bool = False) -> Path | None:
        build.mkdir(parents=True, exist_ok=True)
        (build / "setup" / "tools").mkdir(parents=True, exist_ok=True)
        (build / "setup" / "starter.kicad_pcb").write_text("(kicad_pcb)\n", encoding="utf-8")
        (build / "setup" / "tools" / "visual_report.py").write_text("# helper\n", encoding="utf-8")
        if platform == "windows-x86_64":
            for name in ("hyperroute-gui.exe", "hyperroute.exe", "hyperroute-ai-worker.exe"):
                (build / name).write_bytes(b"MZ" + name.encode("ascii"))
            return None
        for name in ("hyperroute", "hyperroute-ai-worker"):
            p = build / name
            p.write_bytes(b"#!/bin/sh\necho " + name.encode("ascii") + b"\n")
            os.chmod(p, 0o755)
        if platform == "linux-x86_64":
            p = build / "hyperroute-gui"
            p.write_bytes(b"#!/bin/sh\necho hyperroute-gui\n")
            os.chmod(p, 0o755)
            return None
        app = build / ("staged.app" if with_app else "hyperroute-gui.app")
        (app / "Contents" / "MacOS").mkdir(parents=True, exist_ok=True)
        (app / "Contents" / "Resources").mkdir(parents=True, exist_ok=True)
        (app / "Contents" / "Info.plist").write_text("<plist/>\n", encoding="utf-8")
        (app / "Contents" / "Resources" / "HyperRoute.icns").write_bytes(b"icns\x00\x00\x00\x08")
        gui = app / "Contents" / "MacOS" / "hyperroute-gui"
        gui.write_bytes(b"#!/bin/sh\necho hyperroute-gui\n")
        os.chmod(gui, 0o755)
        return app

    def test_helpers_and_otool_parsing(self):
        self.assertEqual(pgr.gui_exe_name("windows-x86_64"), "hyperroute-gui.exe")
        self.assertEqual(pgr.gui_exe_name("macos-arm64"), "hyperroute-gui")
        self.assertEqual(pgr.worker_exe_name("windows-x86_64"), "hyperroute-ai-worker.exe")
        self.assertEqual(pgr.worker_exe_name("linux-x86_64"), "hyperroute-ai-worker")
        with self.assertRaises(ValueError):
            pgr.gui_exe_name("plan9-mips")
        with self.assertRaises(ValueError):
            pgr.worker_exe_name("plan9-mips")

        self.assertTrue(pgr.is_macos_system_dylib("/System/Library/Frameworks/Cocoa.framework/Cocoa"))
        self.assertTrue(pgr.is_macos_system_dylib("/usr/lib/libSystem.B.dylib"))
        self.assertTrue(pgr.is_macos_system_dylib("@executable_path/../Frameworks/libglfw.3.dylib"))
        self.assertFalse(pgr.is_macos_system_dylib("/opt/homebrew/opt/glfw/lib/libglfw.3.dylib"))

        sample = (
            "/tmp/hyperroute-gui:\n"
            "\t/opt/homebrew/opt/glfw/lib/libglfw.3.dylib (compatibility version 3.0.0)\n"
            "\t/opt/homebrew/opt/glfw/lib/libglfw.3.dylib (compatibility version 3.0.0)\n"
            "\t/System/Library/Frameworks/OpenGL.framework/Versions/A/OpenGL (compatibility version 1.0.0)\n"
            "\t/usr/lib/libc++.1.dylib (compatibility version 1.0.0)\n"
            "\t@executable_path/../Frameworks/libalready.dylib (compatibility version 1.0.0)\n"
        )
        self.assertEqual(pgr.parse_otool_deps(sample, "/tmp/hyperroute-gui"),
                         ["/opt/homebrew/opt/glfw/lib/libglfw.3.dylib"])
        self.assertEqual(
            pgr.parse_otool_deps(
                "libglfw.3.dylib:\n\t/opt/homebrew/opt/glfw/lib/libglfw.3.dylib (compatibility version 3.0.0)\n",
                "/tmp/libglfw.3.dylib",
            ),
            [],
        )

    def test_package_all_three_platforms_deterministically(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            repo_a = base / "repo-a"
            repo_b = base / "nested" / "repo-b"
            self._make_fake_repo(repo_a)
            self._make_fake_repo(repo_b)

            for platform in pgr.SUPPORTED_PLATFORMS:
                with self.subTest(platform=platform):
                    build_a = base / f"build-a-{platform}"
                    build_b = base / "deep" / f"build-b-{platform}"
                    app_a = self._make_fake_build(build_a, platform, with_app=(platform == "macos-arm64"))
                    app_b = self._make_fake_build(build_b, platform, with_app=(platform == "macos-arm64"))

                    out_a = base / f"out-a-{platform}"
                    out_b = base / f"out-b-{platform}"
                    res_a = pgr.package_gui_release(
                        build_a, "v1.2.3", platform, out_a, 1700000001, root=repo_a,
                        macos_app=app_a, verify=True,
                    )
                    res_b = pgr.package_gui_release(
                        build_b, "v1.2.3", platform, out_b, 1700000000, root=repo_b,
                        macos_app=app_b, verify=True,
                    )
                    self.assertEqual(res_a["sha256"], res_b["sha256"])
                    self.assertEqual(res_a["name"], f"hyperroute-gui-v1.2.3-{platform}.zip")
                    with zipfile.ZipFile(res_a["path"]) as zf:
                        self.assertEqual({i.date_time for i in zf.infolist()}, {pr.zip_date_time(1700000000)})
                        self.assertIn("LICENSE", zf.namelist())
                        self.assertIn("NOTICE", zf.namelist())
                        self.assertIn("README.md", zf.namelist())

    def test_verify_run_binaries_executes_unpacked_version_checks(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            repo = base / "repo"
            build = base / "build"
            self._make_fake_repo(repo)
            self._make_fake_build(build, "windows-x86_64")
            calls: list[list[str]] = []

            def fake_runner(cmd, **kwargs):
                calls.append(cmd)
                return FakeCompleted(0, stdout="hyperroute 1.2.3\n")

            res = pgr.package_gui_release(
                build, "v1.2.3", "windows-x86_64", base / "out", 1700000000,
                root=repo, verify=True, run_binaries=True, runner=fake_runner,
            )
            self.assertEqual(len(calls), 2)
            self.assertEqual(res["verified"]["versions"]["gui"], "hyperroute 1.2.3")
            self.assertEqual(res["verified"]["versions"]["router"], "hyperroute 1.2.3")

            def failing_runner(cmd, **kwargs):
                return FakeCompleted(1, stdout="", stderr="missing dll")

            with self.assertRaisesRegex(ValueError, "missing dll"):
                pgr.verify_gui_zip(res["path"], "windows-x86_64", run_binaries=True, runner=failing_runner)

    def test_bundle_macos_dylibs_copies_rewrites_and_verifies_transitively(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            repo = base / "repo"
            build = base / "build"
            brew = base / "opt" / "homebrew" / "lib"
            brew.mkdir(parents=True)
            libglfw = brew / "libglfw.3.dylib"
            libdep = brew / "libdep.1.dylib"
            libglfw.write_bytes(b"macho-glfw")
            libdep.write_bytes(b"macho-dep")
            self._make_fake_repo(repo)
            app = self._make_fake_build(build, "macos-arm64", with_app=True)
            assert app is not None

            rewritten: set[tuple[str, str]] = set()
            commands: list[list[str]] = []

            def fake_runner(cmd, **kwargs):
                commands.append(cmd)
                tool = cmd[0]
                if tool == "otool":
                    target = Path(cmd[2]).name
                    if target == "hyperroute-gui":
                        dep_line = (
                            f"\t@executable_path/../Frameworks/libglfw.3.dylib (compat)\n"
                            if ("hyperroute-gui", str(libglfw)) in rewritten
                            else f"\t{libglfw} (compatibility version 3.0.0)\n"
                        )
                        return FakeCompleted(0, f"{cmd[2]}:\n{dep_line}\t/usr/lib/libSystem.B.dylib (compat)\n")
                    if target == "libglfw.3.dylib":
                        dep_line = (
                            f"\t@executable_path/../Frameworks/libdep.1.dylib (compat)\n"
                            if ("libglfw.3.dylib", str(libdep)) in rewritten
                            else f"\t{libdep} (compatibility version 1.0.0)\n"
                        )
                        return FakeCompleted(0, f"{cmd[2]}:\n{dep_line}\t/usr/lib/libSystem.B.dylib (compat)\n")
                    return FakeCompleted(0, f"{cmd[2]}:\n\t/usr/lib/libSystem.B.dylib (compat)\n")
                if tool == "install_name_tool" and cmd[1] == "-change":
                    rewritten.add((Path(cmd[4]).name, cmd[2]))
                    return FakeCompleted(0)
                if tool in ("install_name_tool", "codesign"):
                    return FakeCompleted(0)
                raise AssertionError(f"unexpected tool {cmd}")

            res = pgr.package_gui_release(
                build, "v1.2.3", "macos-arm64", base / "out", 1700000000,
                root=repo, macos_app=app, bundle_dylibs=True, verify=True, runner=fake_runner,
            )
            self.assertEqual(res["bundled_dylibs"], ["libdep.1.dylib", "libglfw.3.dylib"])
            self.assertTrue(any(c[0] == "codesign" for c in commands))
            with zipfile.ZipFile(res["path"]) as zf:
                names = set(zf.namelist())
                self.assertIn("hyperroute-gui.app/Contents/Frameworks/libglfw.3.dylib", names)
                self.assertIn("hyperroute-gui.app/Contents/Frameworks/libdep.1.dylib", names)
                self.assertIn("hyperroute-gui.app/Contents/MacOS/hyperroute", names)
                self.assertIn("hyperroute-gui.app/Contents/MacOS/hyperroute-ai-worker", names)
                self.assertIn("hyperroute-gui.app/Contents/MacOS/setup/starter.kicad_pcb", names)

    def test_error_paths_and_cli_exit_codes(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            repo = base / "repo"
            build = base / "build"
            self._make_fake_repo(repo)
            self._make_fake_build(build, "linux-x86_64")

            code, out = _run_main([
                "--build-dir", str(build), "--tag", "v1.2.3", "--platform", "linux-x86_64",
                "--out-dir", str(base / "out"), "--source-date-epoch", "1700000000",
                "--root", str(repo), "--verify",
            ])
            self.assertEqual(code, 0, out)
            self.assertIn("ok: hyperroute-gui-v1.2.3-linux-x86_64.zip", out)

            bad_tag_code, bad_tag_out = _run_main([
                "--build-dir", str(build), "--tag", "v9.9.9", "--platform", "linux-x86_64",
                "--out-dir", str(base / "out"), "--source-date-epoch", "1700000000",
                "--root", str(repo),
            ])
            self.assertEqual(bad_tag_code, 1)
            self.assertIn("FAIL:", bad_tag_out)

            with io.StringIO() as err_buf:
                old_err = sys.stderr
                sys.stderr = err_buf
                try:
                    self.assertEqual(_run_main(["--nope"])[0], 64)
                    self.assertEqual(_run_main(["--help"])[0], 0)
                finally:
                    sys.stderr = old_err

            # Missing entry and non-executable entry rejected by verify_gui_zip
            bad_zip = base / "bad.zip"
            with zipfile.ZipFile(bad_zip, "w") as zf:
                zf.writestr("LICENSE", "ok")
            with self.assertRaisesRegex(ValueError, "missing required entries"):
                pgr.verify_gui_zip(bad_zip, "linux-x86_64")

            nonexec_zip = base / "nonexec.zip"
            pgr.write_deterministic_gui_zip(
                nonexec_zip,
                [
                    ("LICENSE", str(repo / "LICENSE"), False),
                    ("NOTICE", str(repo / "NOTICE"), False),
                    ("README.md", str(repo / "README.md"), False),
                    ("hyperroute-gui", str(build / "hyperroute-gui"), False),
                    ("hyperroute", str(build / "hyperroute"), True),
                    ("hyperroute-ai-worker", str(build / "hyperroute-ai-worker"), True),
                    ("setup/starter.kicad_pcb", str(build / "setup" / "starter.kicad_pcb"), False),
                ],
                1700000000,
            )
            with self.assertRaisesRegex(ValueError, "not marked executable"):
                pgr.verify_gui_zip(nonexec_zip, "linux-x86_64")

            # Duplicate and invalid archive paths rejected
            with self.assertRaisesRegex(ValueError, "invalid archive path"):
                pgr.write_deterministic_gui_zip(base / "inv.zip", [("a\\b", str(repo / "LICENSE"), False)], 1700000000)
            with self.assertRaisesRegex(ValueError, "duplicate archive path"):
                pgr.write_deterministic_gui_zip(
                    base / "dup.zip",
                    [("LICENSE", str(repo / "LICENSE"), False), ("LICENSE", str(repo / "LICENSE"), False)],
                    1700000000,
                )

    def test_missing_inputs_and_macos_bundler_failures(self):
        with tempfile.TemporaryDirectory() as d:
            base = Path(d)
            repo = base / "repo"
            build = base / "build"
            self._make_fake_repo(repo)
            self._make_fake_build(build, "linux-x86_64")

            with self.assertRaisesRegex(ValueError, "unsupported platform"):
                pgr.collect_gui_entries(build, "plan9-mips", root=repo)
            with self.assertRaisesRegex(ValueError, "unsupported platform"):
                pgr.verify_gui_zip(base / "x.zip", "plan9-mips")
            with self.assertRaisesRegex(ValueError, "does not exist"):
                pgr.verify_gui_zip(base / "missing.zip", "linux-x86_64")

            # Missing LICENSE / setup / binary
            (repo / "LICENSE").unlink()
            with self.assertRaisesRegex(ValueError, "missing repository document"):
                pgr.collect_gui_entries(build, "linux-x86_64", root=repo)
            (repo / "LICENSE").write_text("ok\n", encoding="utf-8")

            (build / "hyperroute-gui").unlink()
            with self.assertRaisesRegex(ValueError, "missing GUI binary"):
                pgr.collect_gui_entries(build, "linux-x86_64", root=repo)
            (build / "hyperroute-gui").write_bytes(b"ok")

            (build / "setup" / "starter.kicad_pcb").unlink()
            with self.assertRaisesRegex(ValueError, "missing setup/starter.kicad_pcb"):
                pgr.collect_gui_entries(build, "linux-x86_64", root=repo)

            # Missing CMake version
            (repo / "CMakeLists.txt").write_text("cmake_minimum_required(VERSION 3.20)\n", encoding="utf-8")
            with self.assertRaisesRegex(ValueError, "no project"):
                pgr.package_gui_release(build, "v1.2.3", "linux-x86_64", base / "out", 1700000000, root=repo)

            # macOS bundler error branches
            bad_app = base / "bad.app"
            with self.assertRaisesRegex(ValueError, "missing Contents/MacOS"):
                pgr.bundle_macos_dylibs(bad_app)
            (bad_app / "Contents" / "MacOS").mkdir(parents=True)
            with self.assertRaisesRegex(ValueError, "no executables found"):
                pgr.bundle_macos_dylibs(bad_app)
            with self.assertRaisesRegex(ValueError, "missing macOS GUI binary"):
                pgr.stage_macos_app(bad_app, build)
            with self.assertRaisesRegex(ValueError, "missing macOS app bundle Info.plist"):
                pgr.collect_gui_entries(build, "macos-arm64", root=repo, macos_app=bad_app)

            gui_bin = bad_app / "Contents" / "MacOS" / "hyperroute-gui"
            gui_bin.write_bytes(b"bin")
            with self.assertRaisesRegex(ValueError, "otool -L failed"):
                pgr.bundle_macos_dylibs(bad_app, runner=lambda *a, **k: FakeCompleted(1, "", "boom"))
            with self.assertRaisesRegex(ValueError, "missing referenced dylib"):
                pgr.bundle_macos_dylibs(
                    bad_app,
                    runner=lambda *a, **k: FakeCompleted(0, "hdr:\n\t/opt/homebrew/lib/missing.dylib (compat)\n"),
                )

            real_dylib = base / "libfoo.dylib"
            real_dylib.write_bytes(b"dylib")
            with self.assertRaisesRegex(ValueError, "install_name_tool -id failed"):
                pgr.bundle_macos_dylibs(
                    bad_app,
                    runner=lambda cmd, **k: (
                        FakeCompleted(0, f"hdr:\n\t{real_dylib} (compat)\n")
                        if cmd[0] == "otool" else FakeCompleted(1, "", "id-err")
                    ),
                )
            with self.assertRaisesRegex(ValueError, "install_name_tool -change failed"):
                pgr.bundle_macos_dylibs(
                    bad_app,
                    runner=lambda cmd, **k: (
                        FakeCompleted(0, f"hdr:\n\t{real_dylib} (compat)\n")
                        if cmd[0] == "otool" else (
                            FakeCompleted(0) if cmd[1] == "-id" else FakeCompleted(1, "", "chg-err")
                        )
                    ),
                )
            with self.assertRaisesRegex(ValueError, "ad-hoc codesign failed"):
                pgr.bundle_macos_dylibs(
                    bad_app,
                    runner=lambda cmd, **k: (
                        FakeCompleted(0, f"hdr:\n\t{real_dylib} (compat)\n")
                        if cmd[0] == "otool" else (
                            FakeCompleted(1, "", "sign-err") if cmd[0] == "codesign" else FakeCompleted(0)
                        )
                    ),
                )
            with self.assertRaisesRegex(ValueError, "non-system dylibs still referenced"):
                pgr.bundle_macos_dylibs(
                    bad_app,
                    runner=lambda cmd, **k: (
                        FakeCompleted(0, f"hdr:\n\t{real_dylib} (compat)\n")
                        if cmd[0] == "otool" else FakeCompleted(0)
                    ),
                )

    def test_release_workflow_builds_and_uploads_gui_zips_for_all_platforms(self):
        text = Path(ROOT, ".github", "workflows", "release.yml").read_text(encoding="utf-8")
        for token in (
            "tools/package_gui_release.py",
            "tests/python/test_package_gui_release.py",
            "libglfw3-dev libgl-dev",
            "-DKR_BUILD_GUI=ON",
            "-DKR_BUILD_GUI=\"$gui\"",
            "--bundle-macos-dylibs",
            "name: gui-${{ matrix.name }}",
            "path: gui-dist/",
            "pattern: gui-*",
        ):
            self.assertIn(token, text)


if __name__ == "__main__":
    unittest.main()
