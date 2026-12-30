# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline checks for KiCad packages, release records and signature status."""
from contextlib import redirect_stderr, redirect_stdout
import hashlib
import io
import json
import os
from pathlib import Path
import sys
import tempfile
import unittest
from unittest import mock
import zipfile

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import build_pcm_package as pcm
import build_release_attestation as attest
import package_release

COMMIT = "abcd" * 10
LINUX = "linux-x86_64"


class Release(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.binary = self.folder / "router"
        self.binary.write_bytes(b"test router")
        self.args = ["--out", str(self.folder), "--commit", COMMIT]

    def package(self, platform=LINUX):
        return pcm.build(self.folder, platform, self.binary)

    def releases(self, platform=LINUX):
        package = self.package(platform)
        package_release.package_release(self.binary, "v" + pcm.VERSION, platform, self.folder, 1700000000)
        return package

    def rewrite(self, path, member, transform, mode=None):
        with zipfile.ZipFile(path) as archive:
            items = [(info, archive.read(info)) for info in archive.infolist()]
        with zipfile.ZipFile(path, "w") as archive:
            for info, data in items:
                if info.filename == member:
                    data = transform(data)
                    if mode is not None:
                        info.external_attr = mode << 16
                if data is not None:
                    archive.writestr(info, data)

    def test_platforms_and_both_metadata_files(self):
        for platform in pcm.PLATFORMS:
            args = [platform, "--out", str(self.folder)]
            pcm.main(args + ["--binary", str(self.binary)])
            pcm.main(args + ["--check"])
            path = pcm.package_path(self.folder, platform)
            with zipfile.ZipFile(path) as archive:
                exe = "plugins/bin/hyperroute" + (".exe" if platform.startswith("windows") else "")
                self.assertEqual(archive.read(exe), self.binary.read_bytes())
                self.assertEqual(archive.getinfo(exe).external_attr >> 16 & 0o777, 0o755)
                for name in pcm.release.IPC_SHARED:
                    self.assertIn("plugins/" + name, archive.namelist())
                self.assertEqual(archive.read("resources/icon.png"),
                                 (ROOT / "assets/brand/icons/pcm-64.png").read_bytes())
                data = json.loads(archive.read("metadata.json"))
                self.assertEqual(data["$schema"], "https://go.kicad.org/pcm/schemas/v1")
                self.assertEqual(data["license_spdx"], "AGPL-3.0-or-later")
                self.assertEqual(data["identifier"], json.loads(archive.read("plugins/plugin.json"))["identifier"])
                version, = data["versions"]
                self.assertEqual(version["runtime"], "ipc")
                self.assertEqual(version["version"], pcm.VERSION)
                self.assertEqual(version["platforms"], [platform.split("-")[0]])
                self.assertEqual(version["install_size"], sum(i.file_size for i in archive.infolist()
                                                              if i.filename != "metadata.json"))
                self.assertFalse(any(key.startswith("download_") for key in version))
            outside = json.loads(path.with_suffix(".metadata.json").read_bytes())["versions"][0]
            self.assertEqual(outside["download_size"], path.stat().st_size)
            self.assertEqual(outside["download_sha256"], hashlib.sha256(path.read_bytes()).hexdigest())
            original = path.read_bytes()
            self.assertEqual(original, self.package(platform).read_bytes())

    def test_pcm_uses_the_release_timestamp(self):
        path = pcm.build(self.folder, LINUX, self.binary, 1700000001)
        with zipfile.ZipFile(path) as archive:
            self.assertEqual(archive.namelist(), sorted(archive.namelist()))
            self.assertEqual({i.date_time for i in archive.infolist()}, {package_release.zip_date_time(1700000001)})
        original = path.read_bytes()
        pcm.main([LINUX, "--out", str(self.folder), "--binary", str(self.binary),
                  "--source-date-epoch", "1700000002"])
        self.assertNotEqual(original, path.read_bytes())

    def test_v1_schema(self):
        for change in ({"description": "x" * 501}, {"author": {}}, {"identifier": "bad/id"},
                       {"type": "script"}, {"resources": {"bad/key": "bad"}}, {"versions": {}}):
            with self.subTest(change=change), self.assertRaises(ValueError):
                pcm.validate({**pcm.metadata(LINUX, 1), **change})
        for change in ({"platforms": []}, {"platforms": ["linux", "linux"]}, {"platforms": ["bsd"]},
                       {"runtime": "python"}, {"install_size": -1}, {"install_size": True},
                       {"version": "v1"}, {"download_sha256": "a" * 63}):
            data = pcm.metadata(LINUX, 1)
            data["versions"][0].update(change)
            with self.subTest(change=change), self.assertRaises(ValueError):
                pcm.validate(data)

    def test_bad_layout_empty_or_missing_binary_and_incorrect_manifest(self):
        for name, value, message in (("plugins/bin/hyperroute", None, "layout"),
                                     ("plugins/bin/hyperroute", b"", "Empty"),
                                     ("plugins/plugin.json", b"{}", "Incorrect PCM file"),
                                     ("metadata.json", b"{}", "missing name"),
                                     ("metadata.json", pcm.encode(pcm.metadata(LINUX, 0)), "install_size")):
            path = self.package()
            self.rewrite(path, name, lambda _: value)
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, message):
                pcm.check(path, LINUX)
        with self.assertRaisesRegex(ValueError, "name"):
            pcm.check(path, "macos-arm64")
        with zipfile.ZipFile(path, "a") as archive:
            archive.writestr("../outside", b"x")
        with self.assertRaisesRegex(ValueError, "layout"):
            pcm.check(path, LINUX)

    def test_binary_cannot_be_a_link_or_lose_execute_permission(self):
        for mode, error in ((0o120755, "regular file"), (0o100644, "non-executable")):
            path = self.package()
            self.rewrite(path, "plugins/bin/hyperroute", lambda data: data, mode)
            with self.assertRaisesRegex(ValueError, error):
                pcm.check(path, LINUX)

    def test_incorrect_download_hash_or_size(self):
        path = self.package()
        side = path.with_suffix(".metadata.json")
        for change in ({"download_size": 0}, {"download_sha256": "0" * 64}):
            data = json.loads(side.read_bytes())
            data["versions"][0].update(change)
            side.write_bytes(pcm.encode(data))
            with self.assertRaisesRegex(ValueError, "download metadata"):
                pcm.check(path, LINUX)
            self.package()

    def test_unsigned_dry_run_and_reproducible_records(self):
        config = self.folder / "CMakeFiles" / "test" / "CMakeCXXCompiler.cmake"
        config.parent.mkdir(parents=True)
        config.write_text('set(CMAKE_CXX_COMPILER_ID "GNU")\nset(CMAKE_CXX_COMPILER_VERSION "13")')
        with redirect_stdout(io.StringIO()) as summary:
            for platform in pcm.PLATFORMS:
                self.releases(platform)
                attest.main(self.args + ["--platform", platform, "--build", str(self.folder)])
                manifest = json.loads((self.folder / f"{platform}.manifest.json").read_bytes())
                self.assertEqual(manifest["signature"], "unsigned")
                self.assertEqual(manifest["compiler"], "GNU 13")
                self.assertEqual(len(manifest["sha256"]), 3)
                for name, sha in manifest["sha256"].items():
                    path = self.folder / name
                    self.assertEqual(sha, hashlib.sha256(path.read_bytes()).hexdigest())
                    bom = json.loads(path.with_suffix(".sbom.json").read_bytes())
                    self.assertEqual((bom["bomFormat"], bom["specVersion"]), ("CycloneDX", "1.5"))
                    app = bom["metadata"]["component"]
                    self.assertEqual(app["hashes"][0]["content"], sha)
                    self.assertEqual(app["licenses"][0]["license"]["id"], pcm.LICENSE)
                    with zipfile.ZipFile(path) as archive:
                        self.assertEqual({f["name"]: f["hashes"][0]["content"] for f in bom["components"]},
                                         {n: hashlib.sha256(archive.read(n)).hexdigest() for n in archive.namelist()})
                    statement = json.loads(path.with_suffix(".provenance.json").read_bytes())
                    self.assertEqual(statement["subject"], [{"name": name, "digest": {"sha256": sha}}])
                    self.assertEqual(statement["predicateType"], "https://slsa.dev/provenance/v1")
                    self.assertEqual(statement["predicate"]["runDetails"]["builder"]["id"],
                                     manifest["builder_id"])
                    deps = statement["predicate"]["buildDefinition"]["resolvedDependencies"]
                    self.assertEqual(deps[0]["digest"]["gitCommit"], COMMIT)
            # Check every record against a new copy.
            attest.main(self.args + ["--verify"])
        self.assertEqual(summary.getvalue().count("unsigned"), 6)
        config.write_text("")
        with self.assertRaisesRegex(ValueError, "compiler"):
            attest.compiler(self.folder)

    def test_builder_identity_distinguishes_local_dry_runs_from_github_actions(self):
        self.assertEqual(attest.default_builder_id({}), attest.LOCAL_BUILDER_ID)
        self.assertEqual(attest.default_builder_id({"GITHUB_ACTIONS": "false"}), attest.LOCAL_BUILDER_ID)
        self.assertEqual(attest.default_builder_id({"GITHUB_ACTIONS": "true"}), attest.GITHUB_ACTIONS_BUILDER_ID)

        package = self.releases()
        prov_path = package.with_suffix(".provenance.json")
        manifest_path = self.folder / f"{LINUX}.manifest.json"

        # Local dry-run must never claim the GitHub Actions runner or workflow.
        local_env = {k: v for k, v in os.environ.items() if k != "GITHUB_ACTIONS"}
        with mock.patch.dict(os.environ, local_env, clear=True):
            attest.process(self.folder, LINUX, COMMIT, "GNU 13", "unsigned")
            local_manifest = json.loads(manifest_path.read_bytes())
            local_prov_bytes = prov_path.read_bytes()
            local_prov = json.loads(local_prov_bytes)
            self.assertEqual(local_manifest["builder_id"], attest.LOCAL_BUILDER_ID)
            self.assertEqual(local_prov["predicate"]["runDetails"]["builder"]["id"], attest.LOCAL_BUILDER_ID)
            self.assertTrue(
                local_prov["predicate"]["buildDefinition"]["buildType"].endswith("/tools/build_release_attestation.py")
            )
            self.assertNotIn("actions/runner", local_prov_bytes.decode("utf-8"))
            # Repeated local dry-runs stay byte-identical.
            attest.process(self.folder, LINUX, COMMIT, "GNU 13", "unsigned")
            self.assertEqual(prov_path.read_bytes(), local_prov_bytes)
            attest.process(self.folder, LINUX, COMMIT, "GNU 13", "unsigned", verify=True)
            # Verifying local records under GitHub Actions (or vice versa) fails closed.
            with self.assertRaisesRegex(ValueError, "record mismatch"):
                attest.process(self.folder, LINUX, COMMIT, "GNU 13", "unsigned",
                               verify=True, builder_id=attest.GITHUB_ACTIONS_BUILDER_ID)

        # GitHub Actions CI keeps the runner builder ID and release workflow buildType.
        ci_env = {**local_env, "GITHUB_ACTIONS": "true"}
        with mock.patch.dict(os.environ, ci_env, clear=True):
            attest.process(self.folder, LINUX, COMMIT, "GNU 13", "unsigned")
            ci_manifest = json.loads(manifest_path.read_bytes())
            ci_prov = json.loads(prov_path.read_bytes())
            self.assertEqual(ci_manifest["builder_id"], attest.GITHUB_ACTIONS_BUILDER_ID)
            self.assertEqual(ci_prov["predicate"]["runDetails"]["builder"]["id"], attest.GITHUB_ACTIONS_BUILDER_ID)
            self.assertTrue(
                ci_prov["predicate"]["buildDefinition"]["buildType"].endswith("/.github/workflows/release.yml")
            )
            attest.process(self.folder, LINUX, COMMIT, "GNU 13", "unsigned", verify=True)
            with self.assertRaisesRegex(ValueError, "record mismatch"):
                attest.process(self.folder, LINUX, COMMIT, "GNU 13", "unsigned",
                               verify=True, builder_id=attest.LOCAL_BUILDER_ID)

    def test_builder_id_cli_override_and_validation(self):
        config = self.folder / "CMakeFiles" / "test" / "CMakeCXXCompiler.cmake"
        config.parent.mkdir(parents=True)
        config.write_text('set(CMAKE_CXX_COMPILER_ID "Clang")\nset(CMAKE_CXX_COMPILER_VERSION "18")')
        custom_builder = "https://builder.example.invalid/hyperroute/release"
        local_env = {k: v for k, v in os.environ.items() if k != "GITHUB_ACTIONS"}
        with mock.patch.dict(os.environ, local_env, clear=True), redirect_stdout(io.StringIO()):
            for platform in pcm.PLATFORMS:
                self.releases(platform)
                attest.main(self.args + ["--platform", platform, "--build", str(self.folder),
                                         "--builder-id", custom_builder])
            attest.main(self.args + ["--verify", "--builder-id", custom_builder])
            with self.assertRaisesRegex(ValueError, "record mismatch"):
                attest.main(self.args + ["--verify"])

        for bad in ("", "   ", "C:\\build\\local", "/var/tmp/local/build", "http://insecure.invalid/ci",
                    "https://has space/ci", "https://.", "https://example.invalid/a\\b",
                    "urn:BAD:upper", "https://"):
            with self.subTest(bad=bad):
                with self.assertRaisesRegex(ValueError, "builder ID"):
                    attest.validate_builder_id(bad)
                with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
                    attest.main(self.args + ["--verify", "--builder-id", bad])
                self.assertEqual(error.exception.code, 2)

    def test_mismatch_and_signature_status(self):
        path = self.releases()
        args = [self.folder, LINUX, COMMIT, "GNU", "unsigned"]
        attest.process(*args)
        path.with_suffix(".sbom.json").write_bytes(b"{}")
        with self.assertRaisesRegex(ValueError, "record mismatch"):
            attest.process(*args, verify=True)
        cli = self.folder / f"hyperroute-v{pcm.VERSION}-{LINUX}.zip"
        self.rewrite(cli, "hyperroute", lambda _: b"different")
        with self.assertRaisesRegex(ValueError, "Router mismatch"):
            attest.process(*args)
        for invalid in ("signed", None):
            with self.assertRaisesRegex(ValueError, "signature"):
                attest.process(*args[:-1], invalid)
        with self.assertRaisesRegex(ValueError, "commit"):
            attest.process(self.folder, LINUX, "main", "GNU", "unsigned")
        for platform, state in (("windows-x86_64", "signed"), ("macos-arm64", "signed and notarized")):
            self.releases(platform)
            self.assertEqual(attest.process(self.folder, platform, COMMIT, "compiler", state),
                             f"{platform} router: {state}")

    def test_wrong_signature_status_preserves_the_verified_archives(self):
        platform = "windows-x86_64"
        self.releases(platform)
        attest.process(self.folder, platform, COMMIT, "compiler", "unsigned")
        signed = self.folder / "updated"
        signed.write_bytes(b"updated router")
        for options in (["--signature", "signed"], ["--signed-binary", str(signed)],
                        ["--signed-binary", str(signed), "--signature", "signed and notarized"]):
            with redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
                attest.main(self.args + ["--platform", platform] + options)
            self.assertEqual(error.exception.code, 2)
            attest.process(self.folder, platform, COMMIT, "compiler", "unsigned", verify=True)

    def test_signature_updates_all_archives_and_records(self):
        # The test changes the bytes in place of a platform signature.
        signed = self.folder / "updated"
        signed.write_bytes(self.binary.read_bytes() + b"signature")
        for platform, state in (("windows-x86_64", "signed"), ("macos-arm64", "signed and notarized")):
            package = self.releases(platform)
            attest.process(self.folder, platform, COMMIT, "compiler", "unsigned")
            args = self.args + ["--platform", platform, "--signed-binary", str(signed), "--signature", state]
            with redirect_stdout(io.StringIO()):
                attest.main(args)
            attest.process(self.folder, platform, COMMIT, "compiler", state, verify=True)
            with zipfile.ZipFile(package) as archive:
                self.assertEqual(archive.read("plugins/bin/" + pcm.release.exe_name(platform)), signed.read_bytes())
            with self.assertRaisesRegex(ValueError, "record mismatch"):
                attest.main(args)

    def test_workflow_gates_and_notes(self):
        text = (ROOT / ".github/workflows/release.yml").read_text(encoding="utf-8")
        self.assertIn("(github.event_name == 'push' && github.ref_type == 'tag') ||", text)
        self.assertIn("(github.event_name == 'workflow_dispatch' && github.ref == 'refs/heads/main')", text)
        for os, secret in (("windows", "WINDOWS_SIGN_CERT_PFX"), ("macos", "MACOS_SIGN_CERT_P12")):
            self.assertIn(f"secrets.{secret} != ''", text)
            self.assertIn(f"steps.identity.outputs.{os} == 'true'", text)
        build, tail = text.split("\n  package:\n")
        package, tail = tail.split("\n  records:\n")
        records, publish = tail.split("\n  publish:\n")
        self.assertNotIn("secrets.", build)
        self.assertIn("tools/build_pcm_package.py", build)
        self.assertIn("tools/check_reproducible.py dist-a dist-b", build)
        self.assertIn("needs: verify", package)
        self.assertIn("name: build-a-${{ matrix.name }}", package)
        self.assertIn("if: steps.windows.outputs.signature || steps.macos.outputs.signature", package)
        self.assertIn('--signed-binary "router/${{ matrix.exe }}" --signature "$SIGNATURE"', package)
        self.assertIn("needs: package", records)
        self.assertIn('tools/build_release_attestation.py --verify --commit "$GITHUB_SHA"', records)
        self.assertIn("needs: records", publish)
        self.assertIn("name: release-files", publish)
        self.assertIn("dist/*.zip dist/*.json", publish)
        self.assertIn("--notes-file notes.md", text)
        self.assertIn("if: github.event_name == 'push' && github.ref_type == 'tag'", text)


if __name__ == "__main__":
    unittest.main()
