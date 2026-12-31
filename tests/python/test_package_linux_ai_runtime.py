# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Linux runtime tests. Set HR810_LIVE=1 to include the ub-5 hardware run."""
import contextlib
import io
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import package_linux_ai_runtime as pack

LINUX = sys.platform == "linux" and platform.machine() == "x86_64"


def cli(*args):
    with contextlib.redirect_stdout(io.StringIO()) as output:
        pack.main(list(map(str, args)))
    return json.loads(output.getvalue())


class ProtocolTests(unittest.TestCase):
    def test_incomplete_options(self):
        for option in ("--output", "--verify-archive"):
            with contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit):
                pack.main([option, "bundle.zip"])

    def test_wrong_id_or_missing_reply(self):
        for line in ("", '{"id":"wrong","protocol_version":1,"event":"capabilities"}'):
            with self.assertRaises(ValueError):
                pack.exchange(SimpleNamespace(stdin=io.StringIO(), stdout=io.StringIO(line)),
                              "probe_capabilities", "capabilities")

    def test_token_and_done_in_order(self):
        data = [dict(id="infer_stream", protocol_version=1, event=name) for name in ("token", "done")]
        pipe = SimpleNamespace(stdin=io.StringIO(), stdout=io.StringIO("\n".join(map(json.dumps, data))))
        self.assertEqual(pack.exchange(pipe, "infer_stream", "token", "done", max_tokens=1), data)
        self.assertEqual(json.loads(pipe.stdin.getvalue())["max_tokens"], 1)

    def test_reject_bad_hardware_or_outputs(self):
        caps = dict(sandbox_enforced=True, fixture=False, llamacpp=True, mtmd=True, onnxruntime=True,
                    devices=["vulkan", "cpu"])
        test = dict(sandbox_enforced=True, fixture=False, runtime_ok=True)
        vectors = dict(logits=[[1]], nodes=[[[1]]], adjacency=[[[0]]])
        for index, field, value in [(0, "fixture", True), (1, "runtime_ok", False),
                                    (1, "sandbox_enforced", False), (0, "devices", ["cpu"]),
                                    (0, "mtmd", False), (0, "onnxruntime", False),
                                    (2, "scores", [0]), (2, "scores", [float("nan")]),
                                    (3, "backend", "cpu"), (4, "cancelled", True)]:
            replies = [[caps.copy()], [test.copy()], [dict(scores=[1])], [dict(backend="vulkan")],
                       [dict(token="4"), dict(cancelled=False, generated_tokens=1)]]
            replies[index][-1][field] = value
            with self.subTest(field=field), patch.object(pack, "exchange", side_effect=replies):
                with self.assertRaises(ValueError):
                    pack.exercise(None, Path("m"), Path("g"), vectors, dict(gguf="", onnx=""))

    def test_ldd_rejects_external_missing_and_unreported_libraries(self):
        lib = "libllama.so.1"
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / pack.WORKER
            path.touch()
            for output in ("", f"{lib} => not found", f"{lib} => {sys.executable} (0x123)",
                           f"libc.so.6 => {path} (0x123)"):
                with patch.object(subprocess, "check_output", return_value=output):
                    with self.assertRaises(ValueError):
                        pack.resolutions(path, [lib])

    @unittest.skipUnless(LINUX and shutil.which("strace"), "Linux strace required")
    def test_network_attempt_fails_even_if_worker_exits_cleanly(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            worker = root / pack.WORKER
            worker.write_text(f"#!{sys.executable}\nimport socket\nsocket.socket().close()\n")
            worker.chmod(0o755)
            vectors = root / "vectors"
            vectors.write_text("{}")
            with patch.object(pack, "exercise", return_value=[]), self.assertRaisesRegex(ValueError, "network"):
                pack.live(root, worker, worker, vectors, None, "")


@unittest.skipUnless(LINUX and all(shutil.which(t) for t in ("cc", "readelf", "patchelf", "ldd")),
                     "Linux x86-64 ELF toolchain required")
class ElfTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        temp = tempfile.TemporaryDirectory()
        cls.addClassCleanup(temp.cleanup)
        cls.base = Path(temp.name)
        cls.sdk = cls.base / "sdk"
        cls.lib = cls.sdk / "lib"
        config = cls.lib / "cmake/llama/llama-config.cmake"
        config.parent.mkdir(parents=True)
        config.write_text("set(LLAMA_VERSION 1.2.0-dev)\nset(LLAMA_BUILD_COMMIT 379017b)\n")
        cls.worker = cls.base / pack.WORKER
        # Force transitive DT_NEEDED edges and a mix of old/new path tags.
        backends = ["libggml-base", "libggml-vulkan", "libggml-cpu"]
        direct = ["libllama", "libmtmd", "libggml", "libonnxruntime"]
        for name in [*backends, *direct, pack.WORKER]:
            command = ["cc", "-Wl,--no-as-needed", f"-Wl,-rpath,{cls.lib}"]
            if name == pack.WORKER:
                target = cls.worker
                command.extend(["-Wl,--disable-new-dtags", *(cls.lib / (n + ".so.1") for n in direct)])
            else:
                soname = name + ".so.1"
                target = cls.lib / (soname + ".2.0")
                (cls.lib / soname).symlink_to(target.name)
                command.extend(["-shared", "-fPIC", f"-Wl,-soname,{soname}"])
                if name == "libggml":
                    command.extend(cls.lib / (n + ".so.1") for n in backends)
            subprocess.run([*command, "-x", "c", "-", "-o", target],
                           input=b"int main(void) {return 0;}\n", check=True)
        (cls.base / "libonnxruntime.so.1").symlink_to(cls.lib / "libonnxruntime.so.1")
        cls.first = cls.base / "first.zip"
        cls.digest = cls.build(cls.first)

    @classmethod
    def build(cls, output):
        return cli("--worker", cls.worker, "--sdk", cls.sdk, "--llama-commit", "379017bc",
                   "--output", output)["archive_sha256"]

    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def test_reproducibility_and_real_transitive_elf_closure(self):
        other = self.root / "second.zip"
        self.assertEqual(self.build(other), self.digest)
        self.assertEqual(other.read_bytes(), self.first.read_bytes())
        with zipfile.ZipFile(other) as z:
            self.assertEqual(z.namelist(), sorted(z.namelist()))
            self.assertTrue(all(i.date_time == (1980, 1, 1, 0, 0, 0) for i in z.infolist()))
        manifest = pack.extract(other.read_bytes(), self.root)
        self.assertEqual(len(manifest["files"]), 8)
        for name, meta in manifest["files"].items():
            self.assertEqual((meta["rpath"], meta["runpath"]), ("$ORIGIN", None))
            self.assertFalse((self.root / name).is_symlink())
        mapped = pack.resolutions(self.root / pack.WORKER, manifest["files"][pack.WORKER]["needed"])
        self.assertEqual(mapped["libggml-vulkan.so.1"], "$ORIGIN")
        self.assertNotIn(str(self.base), json.dumps(manifest))

    def test_forbidden_paths_and_unmodified_source(self):
        for path in (self.worker, self.lib / "libllama.so.1"):
            with self.assertRaisesRegex(ValueError, "RPATH"):
                pack.elf(path)
        target = self.root / pack.WORKER
        shutil.copyfile(self.worker, target)
        for path in ("$ORIGIN:/opt/build", "$ORIGIN/../lib", "$ORIGIN:$ORIGIN"):
            subprocess.run(["patchelf", "--force-rpath", "--set-rpath", path, target], check=True)
            with self.assertRaisesRegex(ValueError, "RPATH"):
                pack.elf(target)
        target.write_bytes(b"not ELF")
        with self.assertRaisesRegex(ValueError, "ELF64"):
            pack.elf(target)

    def test_missing_transitive_input_and_mismatched_sdk(self):
        with self.assertRaisesRegex(ValueError, "commit"):
            pack.provenance(self.sdk, "badcafe")
        sdk = self.root / "copy"
        shutil.copytree(self.sdk, sdk, symlinks=True)
        (sdk / "lib/libggml-cpu.so.1").unlink()
        with self.assertRaisesRegex(ValueError, "missing input libggml-cpu"):
            pack.package(self.worker, sdk, "379017bc", self.root / "missing.zip")

    def test_archive_digest_and_comparison_before_execution(self):
        for digest, other in [("0" * 64, None), (self.digest, self.first), (self.digest, self.worker)]:
            with self.assertRaises(ValueError):
                pack.verify(self.first, digest, None, None, None, other)

    @unittest.skipUnless(shutil.which("strace"), "strace required")
    def test_verifier_requires_device_evidence_after_successful_exit(self):
        other = self.root / "second.zip"
        self.build(other)
        vectors = self.root / "vectors"
        vectors.write_text("{}")
        with patch.object(pack, "exercise", return_value=[]), self.assertRaisesRegex(ValueError, "offload"):
            cli("--verify-archive", self.first, "--compare", other, "--sha256", self.digest,
                "--gguf", vectors, "--onnx", vectors, "--vectors", vectors, "--vulkan-index", 0)

    def test_missing_tampered_and_unsafe_members(self):
        for action, error in [("missing", "missing archive"), ("digest", "manifest mismatch"),
                              ("mode", "invalid archive mode"), ("traversal", "unexpected archive")]:
            buf = io.BytesIO()
            with zipfile.ZipFile(self.first) as src, zipfile.ZipFile(buf, "w") as dst:
                if action == "traversal":
                    dst.writestr("../outside", b"invalid")
                for info in src.infolist():
                    data = src.read(info)
                    if info.filename == "libmtmd.so.1":
                        if action == "missing":
                            continue
                        if action == "mode":
                            info.external_attr = 0o120777 << 16
                        if action == "digest":
                            data += b"changed"
                    dst.writestr(info, data)
            with self.subTest(action=action), self.assertRaisesRegex(ValueError, error):
                pack.extract(buf.getvalue(), self.root)


@unittest.skipUnless(LINUX and os.environ.get("HR810_LIVE") == "1", "opt-in ub-5 live models")
class LiveTests(unittest.TestCase):
    def test_fresh_extract_vulkan_and_onnx(self):
        home = Path.home()
        worker = home / "hr-build/lfarrand-llama-worker" / pack.WORKER
        sdk = home / "ai-runtime-sdk/lfarrand-llama.cpp"
        guidance = home / "hr-ai-training/ub5-v5/guidance/a"
        gguf = home / "hr-ai-training/ub5-v6/gguf/Qwen3-4B/Q4_K_M.gguf"
        with tempfile.TemporaryDirectory() as tmp:
            first, second = Path(tmp) / "first.zip", Path(tmp) / "second.zip"
            for output in (first, second):
                build = cli("--worker", worker, "--sdk", sdk, "--llama-commit", "379017bc",
                            "--output", output)
            with patch.dict(os.environ, LD_LIBRARY_PATH=str(sdk / "lib")):
                report = cli("--verify-archive", first, "--sha256", build["archive_sha256"],
                             "--compare", second, "--gguf", gguf, "--vulkan-index", 1,
                             "--expect-device", "RX 7900 XTX", "--vectors", guidance / "vectors.json",
                             "--onnx", guidance / "hyperroute_tier2_routability_v5.onnx")
            self.assertTrue(report["byte_identical"])
            self.assertEqual(report["forbidden_paths"], 0)
            run = report["fresh_extract"]
            self.assertEqual(run["network_syscalls"], 0)
            self.assertEqual(run["ld_library_path"], "")
            reference = json.loads((guidance / "vectors.json").read_bytes())["logits"][0]
            self.assertEqual(run["replies"][2]["scores"], reference)
            self.assertGreater(run["gpu_layers"], 0)
            self.assertNotIn(str(home), json.dumps(report))


if __name__ == "__main__":
    unittest.main()
