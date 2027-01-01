# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Portable graph and archive checks plus a live Apple Silicon build when installed."""
import contextlib
import io
import json
import os
from pathlib import Path
import platform
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import package_macos_ai_runtime as pack

SDK = Path(os.environ.get("KR_MACOS_AI_SDK", Path.home()/"ai-runtime-sdk/lfarrand-llama.cpp"))
WORKER = Path(os.environ.get("KR_MACOS_AI_WORKER",
                             Path.home()/"hr-build/lfarrand-llama-worker"/pack.WORKER))
GGUF = Path(os.environ.get("KR_MACOS_AI_GGUF", Path.home()/"hr-blitz/item-755-tools/tiny.gguf"))
LLAMA = dict(version="1.2.0-dev", commit="a"*40)


def info(name, *loads):
    return dict(id=None if name == pack.WORKER else "@loader_path/" + name,
                loads=list(loads), rpaths=["@loader_path"])


class PackageTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name).resolve()
        self.worker = self.root/pack.WORKER
        self.files = {pack.WORKER: b"worker"}
        self.files.update({f"lib{family}.1.dylib": family.encode() for family in pack.FAMILIES})
        for name, data in self.files.items():
            (self.root/name).write_bytes(data)

    def test_resolve_inherited_rpath_and_cycle(self):
        folder = self.root/"a folder"
        folder.mkdir()
        for name in ("other.dylib", "helper.dylib"):
            (folder/name).touch()
        paths = {pack.WORKER: dict(id=None, rpaths=["@executable_path/a folder"],
                                   loads=["@rpath/other.dylib", "/usr/lib/libSystem.B.dylib"]),
                 "other.dylib": dict(id="other", rpaths=[], loads=["@rpath/helper.dylib"]),
                 "helper.dylib": info("helper", "@loader_path/other.dylib")}
        with patch.object(pack, "inspect", side_effect=lambda p: paths[p.name]):
            result = pack.graph(self.worker, self.root)
            self.assertEqual(result.keys(), paths.keys())
            self.assertEqual(result["helper.dylib"][0], folder/"helper.dylib")
            paths["helper.dylib"]["loads"].append("@rpath/gone.dylib")
            with self.assertRaisesRegex(ValueError, "unresolved"):
                pack.graph(self.worker, self.root)

    def test_ambiguous_flat_name_and_sdk_mismatch(self):
        folder = self.root/"lib"
        folder.mkdir()
        for parent in (folder, self.root):
            (parent/"helper.dylib").touch()
        loads = [str(folder/"helper.dylib"), str(self.root/"helper.dylib")]
        with patch.object(pack, "inspect", side_effect=lambda p: info(p.name, *loads)
                          if p == self.worker else info(p.name)):
            with self.assertRaisesRegex(ValueError, "conflicting"):
                pack.graph(self.worker, self.root)
        (folder/"libllama.1.dylib").write_bytes(b"different build")
        with self.assertRaisesRegex(ValueError, "SDK mismatch"):
            pack.resolve("@rpath/libllama.1.dylib", self.root, self.root, [self.root], self.root)

    def test_otool_with_spaces_and_malformed_rpath(self):
        install = "@rpath/test.dylib"
        commands = ("cmd LC_RPATH\n cmdsize 48\n path /custom build/lib (offset 12)\n"
                    f"cmd LC_ID_DYLIB\n cmdsize 48\n name {install} (offset 24)\n")
        loads = f"test.dylib:\n\t{install} (compatibility version 1.0.0)\n\t/usr/lib/system.dylib\n"
        with patch.object(pack, "run", side_effect=["arm64", commands, loads]):
            self.assertEqual(pack.inspect(Path("test.dylib")),
                             dict(id=install, rpaths=["/custom build/lib"], loads=["/usr/lib/system.dylib"]))
        for outputs in (["x86_64"], ["arm64", "cmd LC_RPATH"], ["arm64", commands, "bad"]):
            with patch.object(pack, "run", side_effect=outputs), self.assertRaises(ValueError):
                pack.inspect(Path("test.dylib"))

    def test_stage_rewrites_ids_loads_and_rpaths_before_signing(self):
        original = self.root/"a.dylib"
        original.write_bytes(b"data")
        target = self.root/"b.dylib"
        metadata = dict(id="@rpath/a.dylib", rpaths=["/custom build/lib"],
                        loads=["/opt/homebrew/lib/x.dylib", "/usr/lib/libc.dylib"])
        with patch.object(pack, "run", return_value="") as run:
            pack.stage(target, original, metadata)
        self.assertEqual(run.call_args_list[0].args, (
            "install_name_tool", "-id", "@loader_path/b.dylib", "-change", "/opt/homebrew/lib/x.dylib",
            "@loader_path/x.dylib", "-delete_rpath", "/custom build/lib", "-add_rpath", "@loader_path", target))
        self.assertEqual(run.call_args_list[-1].args[0], "codesign")

    def test_only_source_directories_inside_cstring_are_redacted(self):
        prefix = b"/Users" + b"/developer/build/"
        source = prefix + b"file.cpp\0"
        other = prefix + b"model.gguf\0"
        self.worker.write_bytes(source + source + other + source)
        section = (f"sectname __cstring segname __TEXT addr 0 size {len(source+other):#x} "
                   f"offset {len(source)}")
        with patch.object(pack, "run", return_value=section):
            pack.redact_sources(self.worker)
        self.assertEqual(self.worker.read_bytes(), source + b"_"*len(prefix) + b"file.cpp\0" + other + source)

    def test_audit_rejects_external_references_and_absent_targets(self):
        bad = ["/Users" + "/developer/lib.dylib", "/opt/homebrew/lib/lib.dylib",
               "/usr/local/lib/a.dylib", "/usr/lib/../../custom/a.dylib",
               "@loader_path/../lib/a.dylib", "@loader_path/missing.dylib", "@rpath/libllama.1.dylib"]
        for load in bad:
            with self.subTest(load=load), patch.object(pack, "run"), \
                    patch.object(pack, "inspect", return_value=info(pack.WORKER, load)), \
                    self.assertRaisesRegex(ValueError, "non-local or missing"):
                pack.audit(self.root, self.files, LLAMA)
        for change in (dict(id="custom"), dict(rpaths=["@loader_path", "/custom build"])):
            with patch.object(pack, "run"), patch.object(pack, "inspect",
                    return_value=info(pack.WORKER) | change), self.assertRaisesRegex(ValueError, "ID or rpath"):
                pack.audit(self.root, self.files, LLAMA)
        for prefix in pack.LOCAL:
            self.worker.write_bytes(b"header\0" + prefix + b"build\0")
            with self.assertRaisesRegex(ValueError, "embedded local path"):
                pack.audit(self.root, self.files, LLAMA)

        self.worker.write_bytes((str(self.root) + "/worker.o").encode())
        with self.assertRaisesRegex(ValueError, "embedded local path"):
            pack.audit(self.root, self.files, LLAMA, [self.root])

    def test_cli_requires_independent_trust_and_explicit_build_inputs(self):
        for args in (["--verify-archive", "untrusted.zip"], ["--output", "worker.zip"]):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                pack.main(args)

    def test_canonical_archive_and_rejection_before_execution(self):
        keys = list(self.files)
        metadata = {name: info(name) for name in keys}
        metadata[pack.WORKER]["loads"] = ["@loader_path/" + name for name in keys[1:]]
        with patch.object(pack, "run"), patch.object(pack, "inspect", side_effect=lambda p: metadata[p.name]):
            manifest = pack.audit(self.root, self.files, LLAMA)
        self.files[pack.MANIFEST] = pack.encode(manifest)
        raw = pack.archive(self.files)
        self.assertEqual(raw, pack.archive(dict(reversed(self.files.items()))))
        with zipfile.ZipFile(io.BytesIO(raw)) as z:
            self.assertEqual(z.namelist(), sorted(self.files))
            self.assertTrue(all(i.date_time == (1980, 1, 1, 0, 0, 0) for i in z.infolist()))
        missing = self.files.copy()
        missing.pop(keys[-1])
        with patch.object(pack, "probe") as probe:
            with self.assertRaisesRegex(ValueError, "untrusted"):
                pack.verify(raw, "0"*64)
            for files, error in ((missing, "file list"), (self.files | {keys[-1]: b"tampered"}, "digest"),
                                 (self.files | {"../escape.dylib": b"x"}, "members"),
                                 (self.files | {keys[-1].upper(): b"x"}, "members")):
                changed = pack.archive(files)
                with self.assertRaisesRegex(ValueError, error):
                    pack.verify(changed, pack.digest(changed))
            metadata[pack.WORKER]["loads"].pop()
            with patch.object(pack, "run"), patch.object(pack, "inspect", side_effect=lambda p: metadata[p.name]), \
                    self.assertRaisesRegex(ValueError, "unreferenced"):
                pack.verify(raw, pack.digest(raw))
            probe.assert_not_called()

    def test_provenance_requires_matching_sdk_revision(self):
        with patch.object(pack, "run", return_value=LLAMA["commit"]), \
                patch.object(pack.subprocess, "run") as cli:
            cli.return_value.stdout = "version: 1.2.0-dev (build 19, commit aaaaaaa)"
            self.assertEqual(pack.provenance(self.root, self.root), LLAMA)
            cli.return_value.stdout = "version: 1.2.0-dev (build 19, commit bbbbbbb)"
            with self.assertRaisesRegex(ValueError, "SDK version"):
                pack.provenance(self.root, self.root)

    def test_probe_rejects_fixture_missing_device_and_wrong_tensor_order(self):
        flags = dict(fixture=False, sandbox_enforced=True)
        replies = [
            dict(id="probe_capabilities", event="capabilities", devices=["metal", "cpu"],
                 llamacpp=True, mtmd=True, onnxruntime=True, **flags),
            dict(id="self_test", event="self_test", runtime_ok=True, model_loaded=False,
                 grounded_json=False, missing_input_refused=False, **flags),
            dict(id="single", event="score", score=3.125),
            dict(id="multi", event="score", score=3, scores=[3, -4]),
            dict(id="shutdown", event="shutdown")]
        for index, change in ((0, dict(fixture=True)), (0, dict(devices=["cpu"])),
                              (1, dict(runtime_ok=False)), (1, dict(sandbox_enforced=False)),
                              (1, dict(grounded_json=True)), (1, dict(missing_input_refused=True)),
                              (2, dict(score=0)), (3, dict(scores=[-3, 4]))):
            with self.subTest(change=change), patch.object(pack.subprocess, "Popen") as start:
                proc = start.return_value.__enter__.return_value
                altered = replies.copy()
                altered[index] = altered[index] | change
                proc.stdout.readline.side_effect = [pack.encode(dict(protocol_version=1, **r)) for r in altered]
                proc.stdout.read.return_value = b""
                proc.wait.return_value = 0
                with self.assertRaisesRegex(ValueError, "self-test|ONNX"):
                    pack.probe(self.root, None)

    def test_mismatched_reply_terminates_worker(self):
        with patch.object(pack.subprocess, "Popen") as start:
            proc = start.return_value.__enter__.return_value
            proc.stdout.readline.return_value = b'{"protocol_version":1,"id":"other"}'
            proc.poll.return_value = None
            with self.assertRaisesRegex(ValueError, "mismatched"):
                pack.probe(self.root, None)
            self.assertEqual(start.call_args.kwargs["env"], {})
            proc.kill.assert_called_once()


@unittest.skipUnless(sys.platform == "darwin" and platform.machine() == "arm64"
                     and WORKER.is_file() and SDK.is_dir(), "requires the macOS arm64 worker and SDK")
class LiveTests(unittest.TestCase):
    def test_two_builds_and_isolated_worker(self):
        with tempfile.TemporaryDirectory() as tmp:
            first, second = Path(tmp)/"first.zip", Path(tmp)/"second.zip"
            for path in (first, second):
                with contextlib.redirect_stdout(io.StringIO()) as output:
                    pack.main(["--worker", str(WORKER), "--sdk", str(SDK), "--output", str(path)])
                self.assertEqual(output.getvalue().strip(), pack.digest(path.read_bytes()))
            self.assertEqual(first.read_bytes(), second.read_bytes())
            raw = first.read_bytes()
            for prefix in pack.LOCAL:
                self.assertNotIn(prefix, raw)
            args = ["--verify-archive", str(first), "--compare-archive", str(second),
                    "--expected-sha256", pack.digest(raw)]
            if GGUF.is_file():
                args.extend(["--gguf", str(GGUF)])
            with contextlib.redirect_stdout(io.StringIO()) as output, \
                    patch.dict(os.environ, DYLD_LIBRARY_PATH="/bad", DYLD_FALLBACK_LIBRARY_PATH="/bad"):
                pack.main(args)
            report = json.loads(output.getvalue())
            self.assertTrue(report["byte_identical"])
            self.assertEqual(report["archive_sha256"], report["second_archive_sha256"])
            self.assertTrue(report["codesign_strict"])
            probes = report["probes"]
            self.assertTrue(probes["self_test"]["runtime_ok"])
            self.assertTrue(probes["capabilities"]["sandbox_enforced"])
            self.assertFalse(probes["self_test"]["fixture"])
            self.assertEqual(probes["onnx_score"]["single"]["score"], 3.125)
            self.assertEqual(probes["onnx_score"]["multi"]["scores"], [3, -4])
            if GGUF.is_file():
                self.assertEqual(probes["metal"]["loaded"]["backend"], "metal")
                self.assertEqual(probes["metal"]["output"], '{"ok":true}')
            with zipfile.ZipFile(first) as z:
                files = {name: z.read(name) for name in z.namelist()}
            manifest = json.loads(files[pack.MANIFEST])
            self.assertEqual(manifest, report["manifest"])
            # A changed payload with an updated digest must still pass codesign.
            data = files[pack.WORKER]
            files[pack.WORKER] = data[:32768] + bytes([data[32768] ^ 1]) + data[32769:]
            manifest["files"][pack.WORKER]["sha256"] = pack.digest(files[pack.WORKER])
            files[pack.MANIFEST] = pack.encode(manifest)
            tampered = pack.archive(files)
            with patch.object(pack, "probe") as probe, self.assertRaisesRegex(ValueError, "codesign"):
                pack.verify(tampered, pack.digest(tampered))
            probe.assert_not_called()


if __name__ == "__main__":
    unittest.main()
