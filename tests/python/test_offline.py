# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Unit tests for the offline workflow and its scripts (plan item 286, no KiCad needed)."""
import importlib.util
import re
import subprocess
import sys
import tempfile
import types
import unittest
from pathlib import Path
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
SCRIPTS = ROOT / ".github" / "scripts"


def load_script(name):
    spec = importlib.util.spec_from_file_location(f"hr_offline_{name}", SCRIPTS / f"{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


offline = load_script("offline")
dependencies = load_script("dependencies")


class OfflineTraceTests(unittest.TestCase):
    def test_ignores_unix_sockets(self):
        lines = [
            '123 connect(4, {sa_family=AF_UNIX, sun_path="/tmp/kicad/api.sock"}, 22) = 0\n',
            '123 bind(5, {sa_family=AF_UNIX, sun_path="/var/run/nscd/socket"}, 23) = -1 ENOENT\n',
        ]
        offline.check_trace(lines)

    def test_rejects_loopback_by_default_and_allows_viewer_loopback_only(self):
        loopback = '123 connect(4, {sa_family=AF_INET, sin_port=htons(51234), sin_addr=inet_addr("127.0.0.1")}, 16) = 0\n'
        external = '123 connect(4, {sa_family=AF_INET, sin_port=htons(443), sin_addr=inet_addr("1.1.1.1")}, 16) = -1 ENETUNREACH\n'
        ipv6 = '123 connect(4, {sa_family=AF_INET6, sin6_port=htons(443), sin6_addr=inet_pton("::1")}, 28) = -1 ENETUNREACH\n'
        with self.assertRaises(offline.NetworkUse):
            offline.check_trace([loopback])
        offline.check_trace([loopback], viewer=True)
        for line in (external, ipv6):
            with self.subTest(line=line):
                with self.assertRaises(offline.NetworkUse):
                    offline.check_trace([line], viewer=True)

    def test_kicad_loopback_ports_allow_only_exact_ports_on_ipv4_loopback(self):
        allowed = [
            '2038 bind(19, {sa_family=AF_INET, sin_port=htons(4242), sin_addr=inet_addr("127.0.0.1")}, 16) = 0\n',
            '2038 connect(14, {sa_family=AF_INET, sin_port=htons(4242), sin_addr=inet_addr("127.0.0.1")}, 16) = -1 EINPROGRESS\n',
            '3465 connect(14, {sa_family=AF_INET, sin_port=htons(4243), sin_addr=inet_addr("127.0.0.1")}, 16 <unfinished ...>\n',
        ]
        offline.check_trace(allowed, loopback_ports=offline.KICAD_LOOPBACK_PORTS)
        blocked = [
            '2038 connect(14, {sa_family=AF_INET, sin_port=htons(42420), sin_addr=inet_addr("127.0.0.1")}, 16) = 0\n',
            '2038 connect(14, {sa_family=AF_INET, sin_port=htons(8080), sin_addr=inet_addr("127.0.0.1")}, 16) = 0\n',
            '2038 connect(14, {sa_family=AF_INET, sin_port=htons(4242), sin_addr=inet_addr("8.8.8.8")}, 16) = -1 ENETUNREACH\n',
            '2038 connect(14, {sa_family=AF_INET6, sin6_port=htons(4242), sin6_addr=inet_pton("::1")}, 28) = 0\n',
        ]
        for line in blocked:
            with self.subTest(line=line):
                with self.assertRaises(offline.NetworkUse):
                    offline.check_trace([line], loopback_ports=offline.KICAD_LOOPBACK_PORTS)

    def test_only_route_preview_can_use_the_editor_loopback_port(self):
        with mock.patch.object(offline, "checked") as checked:
            offline.check_plugin_suites()
        calls = {Path(c.args[0][1]).stem: c.kwargs for c in checked.call_args_list}
        preview = calls["test_route_preview"]
        self.assertIn("test_plugin", calls)
        line = 'bind(4, {sa_family=AF_INET, sin_port=htons(4242), sin_addr=inet_addr("127.0.0.1")}, 16) = 0'
        offline.check_trace([line], **preview)
        for other in (line.replace("4242", "4243"), line.replace("127.0.0.1", "127.0.0.2")):
            with self.assertRaises(offline.NetworkUse):
                offline.check_trace([other], **preview)
        for suite, options in calls.items():
            if suite != "test_route_preview":
                with self.subTest(suite=suite), self.assertRaises(offline.NetworkUse):
                    offline.check_trace([line], **options)

    def test_sendmmsg_checks_every_destination(self):
        line = (
            '500 sendmmsg(7, [{msg_hdr={msg_name={sa_family=AF_INET, sin_port=htons(9000), '
            'sin_addr=inet_addr("127.0.0.1")}}}, {msg_hdr={msg_name={sa_family=AF_INET, '
            'sin_port=htons(53), sin_addr=inet_addr("8.8.8.8")}}}], 2, 0) = -1 ENETUNREACH\n'
        )
        with self.assertRaises(offline.NetworkUse):
            offline.check_trace([line], viewer=True)

    def test_checked_reports_network_use_before_nonzero_exit(self):
        def fake_run(cmd, **_kwargs):
            trace_path = Path(cmd[cmd.index("-o") + 1])
            trace_path.write_text(
                '77 connect(3, {sa_family=AF_INET, sin_port=htons(443), sin_addr=inet_addr("9.9.9.9")}, 16) = -1 ENETUNREACH\n',
                encoding="utf-8",
            )
            return subprocess.CompletedProcess(cmd, 1)

        with mock.patch.object(offline.subprocess, "run", side_effect=fake_run):
            with self.assertRaisesRegex(offline.NetworkUse, "9.9.9.9"):
                offline.checked(["dummy"])

    def test_disabled_services_cannot_open_an_internet_socket(self):
        def trace(cmd):
            self.assertIn(",socket", cmd[cmd.index("-e") + 1])
            Path(cmd[cmd.index("-o") + 1]).write_text("17 socket(AF_INET6, SOCK_STREAM, 0) = -1")
            return subprocess.CompletedProcess(cmd, 0)

        with mock.patch.object(offline.subprocess, "run", side_effect=trace):
            with self.assertRaisesRegex(offline.NetworkUse, "AF_INET6"):
                offline.checked(["dummy"], no_sockets=True)

    def test_checked_raises_process_error_when_trace_is_clean(self):
        def fake_run(cmd, **_kwargs):
            trace_path = Path(cmd[cmd.index("-o") + 1])
            trace_path.write_text("", encoding="utf-8")
            return subprocess.CompletedProcess(cmd, 2)

        with mock.patch.object(offline.subprocess, "run", side_effect=fake_run):
            with self.assertRaises(subprocess.CalledProcessError):
                offline.checked(["dummy"])


class DependencyListTests(unittest.TestCase):
    def test_licence_normalisation_and_rejection(self):
        self.assertEqual(dependencies.licence_of({"License-Expression": "MIT"}, "pkg", "1.0"), "MIT")
        self.assertEqual(
            dependencies.licence_of({"License": "The MIT License (http://example.invalid)\nmore"}, "pkg", "1.0"),
            "MIT",
        )
        self.assertEqual(dependencies.licence_of({"License": "3-Clause BSD License"}, "pkg", "1.0"), "BSD-3-Clause")
        self.assertEqual(
            dependencies.licence_of({"License": "wxWindows Library License"}, "wxpython", "4.2.1"),
            "wxWindows",
        )
        for bad in ({}, {"License": "UNKNOWN"}, {"License": "A" * 81}):
            with self.subTest(meta=bad):
                with self.assertRaises(ValueError):
                    dependencies.licence_of(bad, "pkg", "1.0")

    def test_python_packages_walks_dependencies_and_checks_specifiers(self):
        class FakeMarker:
            def __init__(self, active):
                self._active = active

            def evaluate(self):
                return self._active

        class FakeSpecifier:
            def __init__(self, required):
                self._required = required

            def __contains__(self, version):
                return self._required is None or version == self._required

        class FakeRequirement:
            def __init__(self, text):
                self._text = text
                body, _, marker = text.partition(";")
                if "==" in body:
                    name, ver = body.split("==", 1)
                    self.name = name.strip()
                    self.specifier = FakeSpecifier(ver.strip())
                else:
                    self.name = body.strip()
                    self.specifier = FakeSpecifier(None)
                self.marker = FakeMarker("extra" not in marker) if marker else None

            def __str__(self):
                return self._text

        fake_pkg = types.ModuleType("packaging")
        fake_req = types.ModuleType("packaging.requirements")
        fake_req.Requirement = FakeRequirement
        fake_utils = types.ModuleType("packaging.utils")
        fake_utils.canonicalize_name = lambda name: re.sub(r"[-_.]+", "-", name).lower()
        fake_pkg.requirements = fake_req
        fake_pkg.utils = fake_utils

        dists = {
            "wxpython": types.SimpleNamespace(version="4.2.1", metadata={"License": "wxWindows Library License"}, requires=[]),
            "alpha": types.SimpleNamespace(
                version="1.2.3",
                metadata={"License-Expression": "MIT"},
                requires=["beta==2.0.0", 'devonly==9.9.9; extra == "dev"'],
            ),
            "beta": types.SimpleNamespace(version="2.0.0", metadata={"License": "3-Clause BSD License"}, requires=[]),
        }

        with tempfile.TemporaryDirectory() as folder:
            req_file = Path(folder) / "requirements.txt"
            req_file.write_text("# comment\nAlpha==1.2.3\n", encoding="utf-8")
            with mock.patch.dict(
                sys.modules,
                {"packaging": fake_pkg, "packaging.requirements": fake_req, "packaging.utils": fake_utils},
            ):
                with mock.patch.object(dependencies, "distribution", side_effect=lambda name: dists[name]):
                    found = dependencies.python_packages(req_file)
            self.assertEqual(found, {
                "alpha": ("1.2.3", "MIT"),
                "beta": ("2.0.0", "BSD-3-Clause"),
                "wxpython": ("4.2.1", "wxWindows"),
            })

            req_file.write_text("Alpha==9.9.9\n", encoding="utf-8")
            with mock.patch.dict(
                sys.modules,
                {"packaging": fake_pkg, "packaging.requirements": fake_req, "packaging.utils": fake_utils},
            ):
                with mock.patch.object(dependencies, "distribution", side_effect=lambda name: dists[name]):
                    with self.assertRaises(ValueError):
                        dependencies.python_packages(req_file)


class OfflineWorkflowTests(unittest.TestCase):
    def test_only_editor_preview_gets_the_kicad_ports(self):
        class LiveKiCadRoutePreviewTest(unittest.TestCase):
            def test_editor_preview_cancel_discard_apply_and_undo(self):
                pass

            def test_other_preview(self):
                pass

        class OtherPreviewTest(LiveKiCadRoutePreviewTest):
            pass

        loader = offline.PreviewWithoutEditor()
        self.assertEqual(loader.getTestCaseNames(LiveKiCadRoutePreviewTest), ["test_other_preview"])
        self.assertEqual(loader.getTestCaseNames(OtherPreviewTest),
                         unittest.defaultTestLoader.getTestCaseNames(OtherPreviewTest))
        with mock.patch.object(offline, "checked") as checked:
            offline.check_previews()
        self.assertEqual(checked.call_args_list, [
            mock.call([sys.executable, offline.__file__, "--preview-without-editor"]),
            mock.call([sys.executable, "tests/python/test_route_preview.py",
                       "LiveKiCadRoutePreviewTest.test_editor_preview_cancel_discard_apply_and_undo"],
                      loopback_ports=(4242,)),
        ])

    def test_offline_workflow_keeps_isolation_and_timeout(self):
        workflow = (ROOT / ".github" / "workflows" / "offline.yml").read_text(encoding="utf-8")
        self.assertIn("permissions:\n  contents: read", workflow)
        self.assertIn("persist-credentials: false", workflow)
        self.assertIn("-DFETCHCONTENT_FULLY_DISCONNECTED=ON", workflow)
        self.assertIn("unshare --net", workflow)
        self.assertIn("setpriv ", workflow)
        self.assertIn(".github/scripts/dependencies.py", workflow)
        self.assertIn(".github/scripts/offline.py", workflow)
        match = re.search(r"timeout-minutes:\s*(\d+)", workflow)
        self.assertIsNotNone(match)
        self.assertGreaterEqual(int(match.group(1)), 180)
        self.assertTrue((ROOT / "docs" / "OFFLINE_DEPENDENCIES.md").is_file())


if __name__ == "__main__":
    unittest.main()
