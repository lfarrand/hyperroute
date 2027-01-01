# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
import contextlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import package_ai_runtime as pack

# Weightless ONNX opset 11 Identity, FP32 [1,1] -> [1,1]. No ONNX Python dependency.
IDENTITY = bytes.fromhex(
    "08083a420a100a017812017922084964656e74697479120474657374"
    "5a130a0178120e0a0c080112080a0208010a02080162130a0179120e0a0c080112080a0208010a02080142040a00100b")
MIT = (Path(__file__).resolve().parents[2]/"third_party/imgui/LICENSE.txt").read_bytes()
APACHE = b"Apache License\nVersion 2.0, January 2004\nEND OF TERMS AND CONDITIONS"


class PackageTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.worker = self.root/pack.WORKER
        self.worker.write_bytes(b"stand-in")
        self.runtime = dict(platform="Linux", rpath="$ORIGIN", libraries=["libonnxruntime.so.1"],
                            llama_cpp=False, mtmd=False, onnxruntime=True)
        (self.root/"libonnxruntime.so.1").write_bytes(b"runtime")
        self.model = self.root/"model"
        self.model.write_bytes(IDENTITY)
        self.notices = {name: self.root/(name + ".txt") for name in ("model", "onnxruntime")}
        self.notices["model"].write_bytes(APACHE)
        self.notices["onnxruntime"].write_bytes(MIT)

    def build(self, **kwargs):
        with patch.object(pack, "probe") as probe:
            raw = pack.package(self.worker, self.runtime, self.model, 1, self.notices, **kwargs)
            probe.assert_called_once()
            return raw

    def test_canonical_zip_and_hashes(self):
        raw = self.build()
        os.utime(self.worker, (100, 100))
        self.assertEqual(raw, self.build())
        meta = pack.inspect(raw)
        self.assertIs(meta["release_approved"], False)
        self.assertEqual(meta["licenses"], {"model": "Apache-2.0", "onnxruntime": "MIT"})
        with zipfile.ZipFile(io.BytesIO(raw)) as z:
            self.assertEqual(z.namelist(), sorted(z.namelist()))
            for entry in z.infolist():
                self.assertEqual(entry.date_time, (1980, 1, 1, 0, 0, 0))
                mode = 0o100755 if entry.filename == pack.WORKER else 0o100644
                self.assertEqual(entry.external_attr >> 16, mode)
                if entry.filename != pack.MANIFEST:
                    self.assertEqual(pack.digest(z.read(entry)), meta["files"][entry.filename])
        with self.assertRaisesRegex(ValueError, "noncanonical"):
            pack.inspect(raw + b"extra")

    def test_tamper_never_runs(self):
        raw = self.build()
        meta, files = pack.unpack(raw)
        files[pack.MANIFEST] = pack.encode(meta)
        with patch.object(pack, "probe") as probe:
            for name in files:
                altered = pack.archive({**files, name: files[name] + b" "})
                with self.subTest(name=name), self.assertRaises(ValueError):
                    pack.verify(altered, expected_sha256=pack.digest(altered))
            for changed in (dict(release_approved=True), dict(release_approved=1), dict(schema=2)):
                invalid = pack.archive({**files, pack.MANIFEST: pack.encode({**meta, **changed})})
                with self.assertRaises(ValueError):
                    pack.inspect(invalid)
            with self.assertRaises(ValueError):
                pack.verify(raw)
            with self.assertRaises(ValueError):
                pack.verify(raw, expected_sha256="0"*64)
            with self.assertRaises(ValueError):
                pack.verify(raw, trusted_key=self.model)
            probe.assert_not_called()

    def test_bad_loader_paths_and_backend_flags(self):
        for change in (dict(rpath="/tmp"), dict(libraries=["../lib.so"]), dict(mtmd=True),
                       dict(onnxruntime=False), dict(llama_cpp=1), dict(platform="unknown"),
                       dict(libraries=["libonnxruntime.dll"]), dict(libraries=["libmtmd.so"]),
                       dict(libraries=["libonnxruntime.so", "libonnxruntime.so"])):
            with self.subTest(change=change), self.assertRaises(ValueError):
                pack.components({**self.runtime, **change})
        windows = dict(self.runtime, platform="Windows", rpath="", llama_cpp=True, mtmd=True,
                       libraries=["ggml-base.dll", "ggml-cpu.dll", "ggml-vulkan.dll", "ggml.dll",
                                  "llama.dll", "mtmd.dll", "onnxruntime.dll"],
                       llama_cpp_repo="https://github.com/lfarrand/llama.cpp", llama_cpp_commit=pack.sdk.COMMIT)
        windows["library_sha256"] = {name: "b"*64 for name in windows["libraries"]}
        self.assertIn("llama_cpp", pack.components(windows))
        self.assertEqual(pack.worker_name(windows), pack.WORKER + ".exe")
        windows["cli_tools"] = ["llama-cli.exe"]
        windows["libraries"].append("llama-cli-impl.dll")
        windows["libraries"].sort()
        windows["library_sha256"]["llama-cli-impl.dll"] = "c"*64
        with self.assertRaisesRegex(ValueError, "llama-server-impl.dll"):
            pack.components(windows)

    def test_source_revision_library_hashes_and_cli(self):
        runtime = self.runtime
        runtime.update(llama_cpp=True, mtmd=True, llama_cpp_repo="https://github.com/lfarrand/llama.cpp",
                       llama_cpp_commit=pack.sdk.COMMIT, cli_tools=["llama-cli"])
        for name in ["libggml-base.so.1", "libggml-cpu.so.1", "libggml.so.1", "libllama.so.1", "libmtmd.so.1"]:
            runtime["libraries"].append(name)
            (self.root/name).write_bytes(name.encode())
        runtime["libraries"].sort()
        runtime["library_sha256"] = {n: pack.digest((self.root/n).read_bytes()) for n in runtime["libraries"]}
        (self.root/"llama-cli").write_bytes(b"cli")
        self.notices["llama_cpp"] = self.notices["onnxruntime"]
        meta, files = pack.unpack(self.build())
        self.assertEqual(files["llama-cli"], b"cli")
        self.assertEqual(meta["runtime"], runtime)
        for change in (dict(llama_cpp_commit="abc"), dict(llama_cpp_commit="f"*40), dict(llama_cpp_repo="https://github.com/other/llama.cpp"),
                       dict(library_sha256={}), dict(cli_tools=["../llama-cli"]), dict(mtmd=False)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                pack.components({**runtime, **change})
        notices = {k: v for k, v in self.notices.items() if k != "model"}
        with self.assertRaisesRegex(ValueError, "ggml-vulkan"):
            pack.package(self.worker, runtime, None, None, notices)
        for family in ("ggml-vulkan", "llama-common", "llama-server-impl", "llama-cli-impl", "llama-quantize-impl"):
            name = f"lib{family}.so"
            (self.root/name).write_bytes(name.encode())
            runtime["libraries"].append(name)
            runtime["library_sha256"][name] = pack.digest(name.encode())
        runtime["libraries"].sort()
        runtime["cli_tools"].append("llama-quantize")
        (self.root/"llama-quantize").write_bytes(b"quantize")
        runtime["required_notices"] = sorted(c + ".LICENSE.txt" for c in notices)
        runtime["asset_sha256"] = {c + ".LICENSE.txt": pack.digest(p.read_bytes()) for c, p in notices.items()}
        runtime["asset_sha256"].update({n: pack.digest((self.root/n).read_bytes()) for n in runtime["cli_tools"]})
        with patch.object(pack, "probe"):
            raw = pack.package(self.worker, runtime, None, None, notices)
        for change in (dict(cli_tools=[]), dict(asset_sha256={}), dict(required_notices=[])):
            with self.assertRaises(ValueError):
                pack.release_runtime({**runtime, **change})
        for extra in ("libggml-obsolete.so", "libllama.so.2"):
            altered = dict(runtime, libraries=sorted(runtime["libraries"] + [extra]),
                           library_sha256={**runtime["library_sha256"], extra: "a"*64})
            with self.assertRaisesRegex(ValueError, "unexpected|duplicate"):
                pack.release_runtime(altered)
        path = self.root/"ai-runtime.zip"
        path.write_bytes(raw)
        with self.assertRaisesRegex(ValueError, "platform"):
            pack.release_files(path, "windows-x86_64")
        files = pack.release_files(path, "linux-x86_64")
        self.assertEqual(json.loads(files[pack.RUNTIME]), runtime)
        self.check_products(files)
        (self.root/"llama-cli").write_bytes(b"wrong")
        with self.assertRaisesRegex(ValueError, "asset SHA-256"):
            self.build()
        self.assertIsNone(pack.inspect(raw)["micro_pack"])
        self.assertNotIn(pack.MODEL, pack.inspect(raw)["files"])
        (self.root/"libllama.so.1").write_bytes(b"stale")
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            self.build()

    def check_products(self, files):
        import build_pcm_package as pcm
        import build_release_attestation as att
        import package_gui_release as gui
        import package_release as release

        platform, tag = "linux-x86_64", "v" + pcm.VERSION
        router = self.root/"hyperroute"
        router.write_bytes(b"router")
        archives = release.package_release(router, tag, platform, self.root, 1700000000, runtime=files)
        pcm.build(self.root, platform, router, 1700000000, runtime=files)
        args = self.root, platform, "a"*40, "compiler", "unsigned"
        att.process(*args, require_runtime=True)
        att.process(*args, verify=True, require_runtime=True)
        with zipfile.ZipFile(archives["cli"]["path"]) as archive:
            with self.assertRaisesRegex(ValueError, "missing release runtime"):
                pack.release_members(archive, platform, "wrong/", required=True)
        for item in archives.values():
            self.assertEqual(pcm.release.zip_problems(item["path"], pcm.VERSION, pcm.release.plugin_sources(),
                                                       ipc=pcm.release.ipc_sources()), [])
        (self.root/"hyperroute-gui").write_bytes(b"gui")
        (self.root/"setup").mkdir()
        (self.root/"setup/starter.kicad_pcb").write_bytes(b"board")
        product = gui.package_gui_release(self.root, tag, platform, self.root, 1700000000,
                                          runtime=files, verify=True)
        with zipfile.ZipFile(product["path"]) as archive:
            self.assertEqual(pack.release_members(archive, platform), files)
        with zipfile.ZipFile(product["path"], "a") as archive:
            archive.writestr("libggml-old.so.0", b"stale")
        with self.assertRaisesRegex(ValueError, "unlisted"):
            gui.verify_gui_zip(product["path"], platform)
        pcm.build(self.root, platform, router, 1700000000)
        with self.assertRaisesRegex(ValueError, "runtime mismatch"):
            att.process(*args, require_runtime=True)

    def test_sdk_pins_and_release_workflow(self):
        root = Path(__file__).resolve().parents[2]
        cmake = (root/"cmake/HyperRouteAiRuntime.cmake").read_text()
        workflow = (root/".github/workflows/release.yml").read_text()
        for value in (pack.sdk.REPO, pack.sdk.COMMIT):
            self.assertIn(value, cmake)
        self.assertIn(pack.sdk.COMMIT, workflow)
        self.assertIn("tools/build_ai_runtime.py", workflow)
        self.assertIn("-DKR_BUNDLE_AI_RUNTIME=ON", workflow)
        self.assertNotIn("if: env.KR_LLAMA_CPP_ROOT", workflow)
        self.assertEqual(workflow.count("--ai-runtime ai-runtime.zip"), 3)
        self.assertEqual(workflow.count("--require-ai-runtime"), 4)
        for system in ("Windows", "Linux", "Darwin"):
            options = pack.sdk.configure(self.root, self.root/"build", system)
            self.assertIn("-DLLAMA_USE_PREBUILT_UI=OFF", options)
            self.assertIn("-DLLAMA_BUILD_COMMIT=" + pack.sdk.COMMIT, options)
            self.assertIn("-DGGML_METAL=ON" if system == "Darwin" else "-DGGML_VULKAN=ON", options)
            if system == "Windows":
                for lang in ("C", "CXX"):
                    self.assertTrue(any(str(o).startswith(f"-DCMAKE_{lang}_FLAGS_INIT=/experimental:deterministic")
                                        for o in options))
                    self.assertFalse(any(str(o).startswith(f"-DCMAKE_{lang}_FLAGS=") for o in options))
            for kind in ("EXE", "SHARED"):
                flag = f"-DCMAKE_{kind}_LINKER_FLAGS=-Wl,--disable-new-dtags"
                self.assertEqual(flag in options, system == "Linux")
        with patch.object(pack.sdk.platform, "system", return_value="Linux"), \
                patch.object(pack.sdk.platform, "machine", return_value="x86_64"), \
                self.assertRaises(FileExistsError):
            pack.sdk.build_sdk(self.root, 1)

    @unittest.skipUnless(sys.platform == "linux", "Linux SDK layout")
    def test_linux_sdk_tools_resolve_origin_in_lib(self):
        build = self.root/"build"
        (build/"bin").mkdir(parents=True)
        (self.root/"lib").mkdir()
        for name in [*pack.sdk.TOOLS, "libllama.so.1", "ggml-vulkan-test-shaderc"]:
            (build/"bin"/name).write_bytes(name.encode())
        (build/"bin/libllama.so").symlink_to("libllama.so.1")
        pack.sdk.stage_binaries(self.root, build, "Linux")
        for tool in pack.sdk.TOOLS:
            exe = (self.root/"bin"/tool).resolve(strict=True)
            self.assertEqual(exe.read_bytes(), tool.encode())
            self.assertEqual((exe.parent/"libllama.so").read_bytes(), b"libllama.so.1")
        self.assertFalse((self.root/"lib/ggml-vulkan-test-shaderc").exists())

    @patch.object(pack.sdk.platform, "machine", return_value="AMD64")
    @patch.object(pack.sdk.platform, "system", return_value="Windows")
    @patch.object(pack.sdk.subprocess, "run")
    @patch.object(pack.sdk.subprocess, "check_output")
    @patch.object(pack.sdk.urllib.request, "urlretrieve")
    def test_sdk_rejects_wrong_sources_and_stages_windows_import_libraries(self, fetch, head, run, *_):
        sdk = pack.sdk
        head.return_value = "f"*40
        with self.assertRaisesRegex(ValueError, "checkout"):
            sdk.build_sdk(self.root/"bad-commit", 1)
        fetch.assert_not_called()
        head.return_value = sdk.COMMIT
        fetch.side_effect = lambda url, dest: dest.write_bytes(b"wrong")
        with self.assertRaisesRegex(ValueError, "SHA-256"):
            sdk.build_sdk(self.root/"bad-ort", 1)

        root = self.root/"windows"
        archive = io.BytesIO()
        with zipfile.ZipFile(archive, "w") as z:
            for item in ("lib/onnxruntime.dll", "LICENSE", "ThirdPartyNotices.txt"):
                z.writestr(f"onnxruntime-win-x64-{sdk.ORT}/" + item, MIT)
        raw = archive.getvalue()

        def download(url, dest):
            self.assertTrue(url.endswith(f"onnxruntime-win-x64-{sdk.ORT}.zip"))
            for name in ("source/LICENSE", "source/include/llama.h", "build/bin/llama.dll", "build/lib/llama.lib",
                         "build/bin/llama-cli.exe", "build/bin/ggml-vulkan-test-shaderc.exe", "build/lib/vendor.lib"):
                path = root/name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(MIT)
            dest.write_bytes(raw)

        with patch.dict(sdk.ASSETS, {("Windows", "amd64"): ("win-x64", pack.digest(raw))}):
            fetch.side_effect = download
            sdk.build_sdk(root, 1)
        data = json.loads((root/".kr_llama_provenance.json").read_bytes())
        self.assertEqual(data["commit"], sdk.COMMIT)
        self.assertEqual(data["sha256"]["llama.dll"], sdk.sha(root/"bin/llama.dll"))
        self.assertEqual((root/"lib/llama.lib").read_bytes(), MIT)
        self.assertEqual({p.name for p in (root/"bin").iterdir()}, {"llama.dll", "llama-cli.exe"})
        self.assertFalse((root/"lib/vendor.lib").exists())

    @unittest.skipIf(os.name == "nt", "macOS app bundles use POSIX links")
    def test_mac_app_keeps_data_out_of_the_code_directory(self):
        import package_gui_release as gui
        app = self.root/"test.app"
        binaries = app/"Contents/MacOS"
        resources = app/"Contents/Resources"
        resources.mkdir(parents=True)
        (binaries/"setup").mkdir(parents=True)
        (binaries/"setup/starter.kicad_pcb").write_bytes(b"board")
        files = {pack.WORKER: b"worker", "llama-cli": b"cli", "llama_cpp.LICENSE.txt": MIT, pack.RUNTIME: b"{}"}
        with patch.object(pack.subprocess, "run") as run:
            gui.seal_runtime(app, files, run)
            run.assert_called_once_with(["codesign", "--force", "--sign", "-", str(app)], check=True)
        self.assertEqual((binaries/"setup").resolve(), (resources/"setup").resolve())
        self.assertEqual((resources/pack.RUNTIME).read_bytes(), b"{}")
        self.assertEqual((resources/"llama_cpp.LICENSE.txt").read_bytes(), MIT)
        self.assertTrue(os.access(binaries/"llama-cli", os.X_OK))
        self.assertEqual((binaries/pack.WORKER).read_bytes(), b"worker")
        unsafe = self.root/"bad-link.zip"
        gui.write_deterministic_gui_zip(unsafe, [(gui.MAC_BIN + "setup", b"wrong", False)], 1700000000)
        with self.assertRaisesRegex(ValueError, "setup link"):
            gui.verify_gui_zip(unsafe, "macos-arm64")

    def test_notices_and_micro_pack_limit(self):
        self.assertEqual(pack.MAX_PACK, 5_000_000)
        with self.assertRaises(ValueError):
            pack.descriptor(IDENTITY, 0)
        for data in (b"", b"MIT", b'Permission is hereby granted, free of charge ... Copyright ... AS IS'):
            self.notices["model"].write_bytes(data)
            with self.assertRaises(ValueError):
                self.build()
        self.notices["model"].write_bytes(APACHE)
        for size in (pack.MAX_PACK, pack.MAX_PACK + 1):
            with self.model.open("wb") as out:
                out.truncate(size)
            with self.assertRaises(ValueError):
                self.build()
        self.notices.pop("model")
        with self.assertRaisesRegex(ValueError, "license"):
            self.build()

    def test_explicit_approval(self):
        with self.assertRaisesRegex(ValueError, "Ed25519"):
            self.build(approve_release=True)
        with self.assertRaisesRegex(ValueError, "approve-release"):
            self.build(signature=bytes(64))

    @unittest.skipUnless(shutil.which("openssl"), "no OpenSSL CLI")
    def test_real_signature_and_rewritten_manifest(self):
        private, public = self.root/"test.pem", self.root/"pub.pem"
        data, sig = self.root/"data", self.root/"sig"
        version = subprocess.check_output(["openssl", "version"]).decode()
        if not version.startswith(("OpenSSL 3.", "OpenSSL 4.")):
            self.skipTest("requires OpenSSL 3 or newer")
        subprocess.run(["openssl", "genpkey", "-algorithm", "ED25519", "-out", private], check=True)
        subprocess.run(["openssl", "pkey", "-in", private, "-pubout", "-out", public], check=True)
        meta = pack.inspect(self.build())
        data.write_bytes(pack.encode(dict(meta, release_approved=True)))
        subprocess.run(["openssl", "pkeyutl", "-sign", "-rawin", "-inkey", private,
                        "-in", data, "-out", sig], check=True)
        raw = self.build(approve_release=True, trusted_key=public, signature=sig.read_bytes())
        with patch.object(pack, "probe") as probe:
            pack.verify(raw, trusted_key=public)
            probe.assert_called_once()
        meta, files = pack.unpack(raw, public)
        self.assertIs(meta["release_approved"], True)
        files[pack.WORKER] = b"changed"
        meta["files"][pack.WORKER] = pack.digest(files[pack.WORKER])
        altered = pack.archive({**files, pack.MANIFEST: pack.encode(meta), pack.SIGNATURE: sig.read_bytes()})
        with self.assertRaisesRegex(ValueError, "invalid Ed25519"):
            pack.verify(altered, trusted_key=public)
        with self.assertRaises(ValueError):
            pack.inspect(raw)

    def test_cli(self):
        path = self.root/"bundle.zip"
        manifest = self.root/"build.json"
        payload = self.root/"payload"
        manifest.write_bytes(pack.encode(self.runtime))
        args = ["package", str(path), "--worker", str(self.worker), "--manifest", str(manifest),
                "--model", str(self.model), "--feature-count", "1"]
        for name, notice in self.notices.items():
            args.extend(["--notice", f"{name}={notice}"])
        with contextlib.redirect_stdout(io.StringIO()), patch.object(pack, "probe", return_value={}):
            pack.main(args)
            pack.main(["inspect", str(path), "--signing-payload", str(payload)])
            self.assertIs(json.loads(payload.read_bytes())["release_approved"], True)
            pack.main(["verify", str(path), "--expected-sha256", pack.digest(path.read_bytes())])
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                pack.main(args + ["--approve-release"])

    @patch.object(pack.subprocess, "run")
    def test_worker_protocol(self, run):
        common = dict(protocol_version=1, sandbox_enforced=True, fixture=False, locality="100% LOCAL · ZERO NETWORK")
        replies = [dict(common, event="capabilities", id="probe_capabilities", llamacpp=False,
                        mtmd=False, onnxruntime=True, devices=["cpu"]),
                   dict(common, event="self_test", id="self_test", runtime_ok=True, model_loaded=False,
                        grounded_json=False, missing_input_refused=False),
                   dict(protocol_version=1, event="score", id="onnx_score", score=0.0)]
        if os.name != "nt":
            replies.append(dict(protocol_version=1, event="shutdown", id="shutdown"))

        def check():
            run.return_value.returncode = 0
            run.return_value.stdout = b"\n".join(pack.encode(r) for r in replies)
            return pack.probe(self.worker, self.runtime, json.loads(pack.descriptor(IDENTITY, 1)), self.worker)

        self.assertEqual(check()["devices"], ["cpu"])
        with patch.dict(self.runtime, asset_sha256={"cli": "hash"}), patch.dict(replies[0], devices=["metal"]):
            with self.assertRaisesRegex(ValueError, "CPU device"):
                check()
        for index, change in [(0, dict(sandbox_enforced=False)), (0, dict(fixture=True)),
                              (0, dict(locality="remote")), (0, dict(mtmd=True)), (0, dict(devices=[])),
                              (1, dict(runtime_ok=False)), (1, dict(fixture=True)), (1, dict(sandbox_enforced=False)),
                              (1, dict(grounded_json=True)), (1, dict(missing_input_refused=True)),
                              (1, dict(model_loaded=True)), (1, dict(id="other")), (2, dict(score=False))]:
            with patch.dict(replies[index], change), self.assertRaises(ValueError):
                check()

    @unittest.skipUnless(os.name == "nt" and os.getenv("KR_AI_PROBE"), "needs the Windows launcher")
    def test_fresh_extraction_and_denied_repair(self):
        runtime = json.loads(Path(os.environ["KR_AI_MANIFEST"]).read_bytes())
        if not runtime["libraries"]:
            self.skipTest("needs staged runtime DLLs")
        worker = Path(os.environ["KR_NATIVE_WORKER"])
        launcher = os.environ["KR_AI_PROBE"]
        raw = pack.archive({n: (worker.parent/n).read_bytes() for n in [worker.name, *runtime["libraries"]]})
        sid = pack.appcontainer_sid()
        for denied in (False, True):
            with self.subTest(denied=denied), tempfile.TemporaryDirectory() as tmp:
                root = Path(tmp)
                with zipfile.ZipFile(io.BytesIO(raw)) as z:
                    z.extractall(root)
                before = subprocess.check_output(["icacls", tmp, "/T"]).decode("oem")
                for principal in (sid, "HyperRoute.NativeAI", "ALL APPLICATION PACKAGES", "S-1-15-2-1:"):
                    self.assertNotIn(principal, before)
                if denied:
                    # OWNER RIGHTS suppresses the owner's implicit WRITE_DAC.
                    subprocess.run(["icacls", tmp, "/deny", "*S-1-3-4:(WDAC)"], check=True, capture_output=True)
                    with self.assertRaisesRegex(ValueError, "HyperRoute.NativeAI RX ACL.*icacls.*" + sid):
                        pack.probe(root/worker.name, runtime, launcher=launcher)
                    continue
                caps = pack.probe(root/worker.name, runtime, launcher=launcher)
                self.assertTrue(caps["sandbox_enforced"])
                self.assertFalse(caps["fixture"])
                after = subprocess.check_output(["icacls", tmp, "/T"]).decode("oem")
                self.assertIn(sid + ":(OI)(CI)(RX)", after)
                self.assertEqual(after.count(sid + ":(I)(RX)"), len(runtime["libraries"]) + 1)
                pack.probe(root/worker.name, runtime, launcher=launcher)
                self.assertEqual(after, subprocess.check_output(["icacls", tmp, "/T"]).decode("oem"))
                # A protected file won't inherit the folder grant. Repair only
                # that file, including when the worker and directory already have RX.
                dll = root/runtime["libraries"][0]
                for flags in (["/inheritance:d"], ["/remove:g", "*" + sid]):
                    subprocess.run(["icacls", dll, *flags], check=True, capture_output=True)
                self.assertNotIn(sid, subprocess.check_output(["icacls", dll]).decode("oem"))
                pack.probe(root/worker.name, runtime, launcher=launcher)
                self.assertIn(sid + ":(RX)", subprocess.check_output(["icacls", dll]).decode("oem"))
                model = root/"test.hrpack"
                model.touch()
                pack.main(["--provision-windows-acls", tmp])
                acl = subprocess.check_output(["icacls", model]).decode("oem")
                self.assertIn(sid + ":(R)", acl)
                self.assertIn(sid + ":(DENY)(X)", acl)

    @unittest.skipUnless(sys.platform == "linux" and os.getenv("KR_NATIVE_WORKER"), "Linux build required")
    def test_linux_worker_closes_rejected_snapshots(self):
        if not json.loads(Path(os.environ["KR_AI_MANIFEST"]).read_bytes())["llama_cpp"]:
            self.skipTest("The build has no llama.cpp")
        # Exceed the sandbox limit of 1024 open files. Each failed hash must close its snapshot.
        load = dict(protocol_version=1, id="load", op="load_model", backend="cpu",
                    pack_path=str(self.model), sha256="0"*64)
        stop = dict(protocol_version=1, id="stop", op="shutdown")
        lines = (pack.encode(load) + b"\n") * 1025 + pack.encode(stop) + b"\n"
        replies = subprocess.check_output([os.environ["KR_NATIVE_WORKER"], "--sandbox"],
                                          input=lines, env={}, timeout=60).splitlines()
        self.assertEqual(len(replies), 1026)
        self.assertEqual({json.loads(line)["error"] for line in replies[:-1]}, {"sha256_mismatch"})
        self.assertEqual(json.loads(replies[-1])["event"], "shutdown")

    @unittest.skipUnless(sys.platform == "linux" and os.getenv("KR_NATIVE_WORKER"), "Linux build required")
    def test_linux_release_prefers_bundled_libraries(self):
        worker = Path(os.environ["KR_NATIVE_WORKER"]).resolve()
        runtime = json.loads(Path(os.environ["KR_AI_MANIFEST"]).read_bytes())
        if not runtime.get("asset_sha256"):
            self.skipTest("The build has no release SDK")
        # Put another copy of each library on the search path. Check each entry point
        # and each library separately so the worker cannot hide a bad indirect path.
        for name in runtime["libraries"]:
            shutil.copyfile(worker.parent/name, self.root/name)
        env = dict(PATH="/usr/bin:/bin", LC_ALL="C", LD_LIBRARY_PATH=str(self.root))
        for name in [worker.name, *runtime["cli_tools"], *runtime["libraries"]]:
            with self.subTest(name=name):
                output = subprocess.check_output(["ldd", worker.parent/name], env=env, text=True)
                self.assertNotIn("not found", output)
                for line in output.splitlines():
                    lib, _, target = line.strip().partition(" => ")
                    if lib in runtime["libraries"]:
                        self.assertEqual(Path(target.rsplit(" (", 1)[0]).resolve(), worker.parent/lib)

    @unittest.skipUnless(os.getenv("KR_NATIVE_WORKER"), "CTest supplies the compiled worker")
    def test_helper_usage(self):
        worker = Path(os.environ["KR_NATIVE_WORKER"])
        for stem in ("hyperroute-ai", "kr_multiboard", "kr_ai_package_probe"):
            exe = worker.with_name(stem + worker.suffix)
            if not exe.exists():
                self.skipTest("Build the runtime helpers to check their usage")
            for flag in ("--help", "--version", "--unknown"):
                with self.subTest(stem=stem, flag=flag):
                    result = subprocess.run([exe, flag], input=b"", capture_output=True, timeout=10)
                    self.assertEqual(result.returncode == 0, flag != "--unknown")
                    self.assertIn(stem.encode(), result.stdout + result.stderr)

    @unittest.skipUnless(os.getenv("KR_NATIVE_WORKER"), "CTest supplies the compiled worker")
    def test_live_worker(self):
        worker = Path(os.environ["KR_NATIVE_WORKER"])
        runtime = json.loads(Path(os.environ["KR_AI_MANIFEST"]).read_bytes())
        launcher = os.getenv("KR_AI_PROBE")
        if runtime["onnxruntime"]:
            notices = {c: self.notices["onnxruntime"] for c in pack.components(runtime)}
            if runtime.get("asset_sha256"):
                for name in runtime["required_notices"]:
                    notices[name.split(".")[0]] = worker.parent/name
            raw = pack.package(worker, runtime, self.model, 1, notices, launcher=launcher)
            again = pack.package(worker, runtime, self.model, 1, notices, launcher=launcher)
            self.assertTrue(raw == again, "repeated live packaging changed ZIP bytes")
            caps = pack.verify(raw, expected_sha256=pack.digest(raw), launcher=launcher)
        else:
            files = {name: (worker.parent/name).read_bytes() for name in [worker.name, *runtime["libraries"]]}
            if not runtime["llama_cpp"]:
                with self.assertRaisesRegex(ValueError, "worker self-test failed"):
                    pack.staged_probe(files, runtime, launcher)
                return
            caps = pack.staged_probe(files, runtime, launcher)
        self.assertTrue(caps["sandbox_enforced"])
        self.assertIs(caps["mtmd"], runtime["mtmd"])


if __name__ == "__main__":
    unittest.main()
