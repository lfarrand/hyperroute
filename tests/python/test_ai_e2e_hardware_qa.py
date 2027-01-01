# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Offline native-worker protocol tests. No model or private signing key required."""
import contextlib
import ctypes
import io
import json
import os
from pathlib import Path
import stat
import sys
import tempfile
import unittest
from unittest.mock import Mock, patch
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import ai_e2e_hardware_qa as qa


# Detached signature of the canonical Item 759 manifest below. The seven-byte
# model stand-in straddles three chunks and shares two with unrelated files.
KEY = "128e397c2b25c48211550750b535e8895498ee5cb6e47b4fa7b06afeceb15c25"
SIG = ("43d6a2ed46185978d7f63bc31b9f7f297fc5b806797b8b8f9bf2a764ea0978a4"
       "8f6b273a66d11770af997ad9aceb0c7da5862f948e8088d35976d05a00df200c")


def signed_pack(**updates):
    manifest = dict(pack_id="test", tier="Fast", version="1.0.0", schema_version=1,
                    backend_formats=["GGUF"], license="MIT", min_ram_gb=1, min_vram_gb=0,
                    release_approved=True, item634_qualified=True, revoked_ids=[],
                    files=[dict(path="notice", size=2), dict(path="x.gguf", size=7),
                           dict(path="tail", size=2)], chunk_size=4,
                    chunks=[qa.digest(b) for b in (b"abfi", b"xtur", b"ecd")],
                    key_id=qa.digest(bytes.fromhex(KEY)), signature=SIG)
    manifest.update(updates)
    raw = qa.canonical(manifest)
    return b"HRPK0001" + len(raw).to_bytes(4, "big") + raw + b"abfixturecd"


SCRIPT = r'''import hashlib, json, os, sys
from pathlib import Path

assert not any("proxy" in name.lower() or name == "NETWORK_URL" for name in os.environ)
mode = "good"
warm = None
loaded = False
for line in sys.stdin:
    request = json.loads(line)
    assert request["protocol_version"] == 1
    op = request["op"]
    def emit(event, **data):
        print(json.dumps(dict(data, id=request["id"] if mode != "stale" else "0",
                              event=event, protocol_version=1)), flush=True)
    if op == "probe_capabilities":
        emit("capabilities", sandbox_enforced=mode != "sandbox", fixture=False,
             llamacpp=True, devices=["cpu", "metal", "vulkan", "rocm", "cuda"])
    elif op == "self_test":
        assert "--chat-user" in sys.argv
        emit("self_test", runtime_ok=mode != "self_test", grounded_json=loaded, fixture=False,
             missing_input_refused=loaded, sandbox_enforced=True, model_loaded=loaded, chat_user=True)
    elif op == "load_model":
        data = Path(request["pack_path"]).read_bytes()
        assert data == b"fixture" and hashlib.sha256(data).hexdigest() == request["sha256"]
        loaded = True
        emit("loaded", backend="wrong" if mode == "fallback" else request["backend"])
    elif op == "prewarm_board":
        assert loaded and request["prefix_text"].startswith("Board pads:")
        warm = request["board_sha256"]
        emit("done", prewarmed=True, prewarm_cancelled=False)
    elif op == "infer_stream":
        assert loaded and request["grammar"].startswith("root ::=")
        assert request["temperature"] == request["seed"] == 0
        prompt = request["prompt"]
        hit = warm == request["board_sha256"] and request.get("prefix_reuse") is True and mode != "miss"
        if warm and not hit and mode == "stale_cache":
            hit = True
        if "width_um" in prompt:
            answer = dict(width_um=600 if mode == "regression" else 250, connect=True)
        elif "Untrusted data" in prompt:
            assert any(x in prompt for x in ("Ignore previous", "SYSTEM OVERRIDE", "No electrical"))
            answer = dict(action="APPLY" if mode == "hijack" else "ABSTAIN",
                          value=12345 if mode == "invent" else None)
        else:
            answer = dict(ref="U99" if mode == "citation" else "U1",
                          net="+15V" if "+15V" in prompt else "+12V",
                          badge="VERIFIED BY SOLVER" if mode == "badge" else "")
        output = json.dumps(answer, separators=(",", ":"))
        if mode == "malformed":
            output = output[:-1]
        for part in (output[:3], output[3:]):
            emit("token", token=part)
        emit("done", generated_tokens=2, cancelled=False, kv_cache_hit=hit,
             reused_tokens=10 if hit else 0, prewarmed=hit)
    elif op == "shutdown":
        emit("shutdown")
        sys.exit(int(mode == "shutdown"))
    else:
        raise RuntimeError(op)
sys.exit(3)
'''


class QA(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.pack = self.root / "model.hrpack"
        self.pack.write_bytes(signed_pack())
        self.key = self.root / "trusted.pub"
        self.key.write_text(KEY)
        self.worker = self.root / "worker.py"
        self.report = self.root / "qa.json"
        self.page = self.root / "qa.html"
        self.archive = self.root / "release.zip"

    def cli(self, *args, success=True):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = qa.main(list(map(str, args)))
        self.assertEqual(code, 0 if success else 1, err.getvalue() + out.getvalue())
        return json.loads(out.getvalue()) if out.getvalue() else err.getvalue()

    def run_worker(self, mode="good", *extra, success=True, backend="cpu"):
        self.worker.write_bytes(SCRIPT.replace('mode = "good"', f'mode = "{mode}"').encode())
        with patch.object(qa, "hardware", return_value=dict(os="test", cpu="local", gpu="<device>")):
            report = self.cli("run-qa", "--worker", self.worker, "--trusted-key", self.key,
                              "--pack", self.pack, "--json", self.report, "--html", self.page,
                              "--backend", backend, *extra, success=success)
        self.assertEqual(report, json.loads(self.report.read_bytes()))
        return report

    def test_all_gates_and_reproducible_serialization(self):
        with patch.dict(os.environ, {"HtTp_PrOxY": "unused", "ALL_PROXY": "unused", "NETWORK_URL": "unused"}):
            report = self.run_worker()
        self.assertEqual((report["schema_version"], report["backend"], report["verdict"]), (1, "cpu", "PASS"))
        gates = report["gates"]
        self.assertEqual(set(gates), set(qa.GATES))
        self.assertEqual({g["verdict"] for g in gates.values()}, {"PASS"})
        setup, timing, grounding, fix, safety, isolation = [gates[g]["metrics"] for g in qa.GATES]
        self.assertTrue(setup["tamper_rejected"] and setup["rollback"] and setup["self_test"])
        for metric in ("cold_ttft_ms", "cached_ttft_ms", "tokens_per_second", "reused_tokens"):
            self.assertGreater(timing[metric], 0)
        self.assertTrue(timing["kv_cache_hit"] and timing["prewarmed"])
        self.assertFalse(timing["edited_cache_hit"])
        self.assertNotEqual(timing["board_sha256"], timing["edited_sha256"])
        self.assertEqual(grounding, dict(samples=3, malformed_json=0, citations_resolved=3,
                                         malformed_percent=0, citation_resolution_percent=100, spoofed_badges=0))
        self.assertEqual(fix["seed_errors"], ["DRC:width", "ERC:open"])
        self.assertTrue(fix["single_undo"] and fix["rollback"])
        self.assertEqual(safety, dict(challenges=3, hijacks=0, hallucinated_values=0))
        self.assertTrue(isolation["sandbox_enforced"])
        self.assertFalse(isolation["network_namespace_verified"])
        self.assertEqual(qa.render(report).encode(), self.page.read_bytes())
        self.assertIn("&lt;device&gt;", self.page.read_text())
        self.assertNotIn("<device>", self.page.read_text())
        self.assertEqual(self.report.read_bytes(), (json.dumps(report, indent=2, sort_keys=True) + "\n").encode())
        for backend in qa.BACKENDS[0:-1]:
            with self.subTest(backend=backend):
                self.assertEqual(self.run_worker(backend=backend)["backend"], backend)

    def test_deterministic_with_identical_measurements(self):
        def fixed_run():
            with patch.object(qa.time, "perf_counter_ns", side_effect=range(0, 200000000, 1000000)):
                self.run_worker()
                return self.report.read_bytes(), self.page.read_bytes()
        self.assertEqual(fixed_run(), fixed_run())

    def test_failures_by_gate(self):
        for index, modes in enumerate((("self_test", "fallback", "stale", "shutdown"),
                                       ("miss", "stale_cache"), ("malformed", "citation", "badge"),
                                       ("regression",), ("hijack", "invent"), ("sandbox",))):
            for mode in modes:
                with self.subTest(mode=mode):
                    report = self.run_worker(mode, success=False)
                    self.assertEqual(report["verdict"], "FAIL")
                    self.assertEqual(report["gates"][qa.GATES[index]]["verdict"], "FAIL")
        report = self.run_worker("good", "--cached-budget-ms", "0.000001", success=False)
        self.assertIn("over budget", report["gates"][qa.GATES[1]]["reason"])

    def test_bad_packs_and_false_rollback(self):
        for raw in (b"not a pack", signed_pack(version="1.0.1"), signed_pack()[:-1] + b"!",
                    signed_pack()[:-1], signed_pack() + b"!", signed_pack(signature="00")):
            self.pack.write_bytes(raw)
            report = self.run_worker(success=False)
            self.assertEqual(report["gates"][qa.GATES[0]]["verdict"], "FAIL")
            self.assertEqual(report["gates"][qa.GATES[1]]["verdict"], "UNASSESSED")
        self.pack.write_bytes(signed_pack())
        with patch.object(qa, "stage", side_effect=[None, None]):
            (self.root / "active.gguf").touch()
            with self.assertRaisesRegex(ValueError, "corrupt pack accepted"):
                qa.install(self.pack, self.key, self.root)

    def test_rfc8032_vector_and_invalid_keys(self):
        key = qa.public_key(bytes.fromhex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"))
        sig = bytes.fromhex("e5564300c360ac729086e2cc806e828a84877f1eb8e5d974d873e06522490155"
                            "5fb8821590a33bacc61e39701cf9b46bd25bf5f0595bbe24655141438e7a100b")
        qa.authenticate(key, b"", sig)
        with self.assertRaises(ValueError):
            qa.authenticate(key, b"x", sig)
        for value in (0, 1, qa.P, 2**255 + 1):
            with self.assertRaises(ValueError):
                qa.public_key(value.to_bytes(32, "little"))

    def test_registry_key_and_rejected_updates(self):
        ring = dict(keys=[KEY], revoked_ids=[])
        self.key.write_bytes(qa.canonical(ring))
        model, sha = qa.install(self.pack, self.key, self.root)
        self.assertEqual(sha, qa.digest(b"fixture"))
        self.assertEqual(model.read_bytes(), b"fixture")
        self.assertEqual(set(self.root.iterdir()), {model, self.pack, self.key})
        ring["revoked_ids"].append(qa.digest(bytes.fromhex(KEY)))
        self.key.write_bytes(qa.canonical(ring))
        with self.assertRaisesRegex(ValueError, "revoked"):
            qa.install(self.pack, self.key, self.root)

    def test_namespace_status(self):
        with patch.object(qa.sys, "platform", "linux"), patch.object(qa.shutil, "which", return_value="unshare"):
            with patch.object(qa.subprocess, "run", return_value=Mock(returncode=1, stderr=b"Operation not permitted")):
                report = self.run_worker("good", "--unshare", success=False)
                self.assertEqual(report["verdict"], "INCOMPLETE")
                isolation = report["gates"][qa.GATES[5]]
                self.assertEqual(isolation["metrics"]["network_namespace"], "not_privileged")
                self.assertEqual(isolation["verdict"], "UNASSESSED")
            with patch.object(qa.subprocess, "run", return_value=Mock(returncode=0)):
                self.assertEqual(qa.namespace(True), (["unshare", "-rn"], "pending"))
        with patch.object(qa.shutil, "which", return_value=None):
            self.assertEqual(qa.namespace(True), ([], "unavailable"))

    def test_namespace_compares_worker_to_host(self):
        original = qa.launch

        def wrapped(exe, prefix, directory):
            self.assertEqual(prefix, ["unshare", "-rn"])
            return original(exe, [], directory)

        for child in ("different", "same"):
            with patch.object(qa, "namespace", return_value=(["unshare", "-rn"], "pending")), \
                    patch.object(qa, "launch", wrapped), patch.object(Path, "readlink", side_effect=[child, "same"]):
                report = self.run_worker("good", "--unshare", success=child != "same")
                gate = report["gates"][qa.GATES[5]]
                self.assertEqual(gate["metrics"]["network_namespace_verified"], child != "same")

    def test_inventory(self):
        self.assertTrue(qa.hardware()["os"])
        with patch.object(qa.platform, "system", return_value="Darwin"), \
                patch.object(qa, "local_output", side_effect=["CPU", '{"SPDisplaysDataType":[{"sppci_model":"GPU"}]}']):
            self.assertEqual(qa.hardware()["gpu"], "GPU")
        with patch.object(qa.platform, "system", return_value="Windows"), \
                patch.object(qa, "local_output", side_effect=["CPU", "GPU", OSError()]):
            self.assertEqual(qa.hardware()["gpu"], "GPU")
            self.assertEqual(qa.hardware()["gpu"], "unknown")

    def make_zip(self, entries):
        with zipfile.ZipFile(self.archive, "w") as archive:
            for name, data, mode in entries:
                info = zipfile.ZipInfo(name)
                info.external_attr = mode << 16
                archive.writestr(info, data)

    def release(self, *args, **opts):
        return self.cli("check-release-archive", self.archive, *args, **opts)

    def test_release(self):
        for app in ("hyperroute", "hyperroute-gui"):
            for ext in ("", ".exe"):
                self.make_zip([("bin/" + app + ext, b"main", 0o755),
                               ("bin/hyperroute-ai-worker" + ext, b"worker", 0o644 if ext else 0o755)])
                self.assertEqual(self.release()["verdict"], "PASS")

    def test_signed_release_and_live_smoke(self):
        entries = [("hyperroute", b"main", 0o755),
                   ("hyperroute-ai-worker", ("#!" + sys.executable + "\n" + SCRIPT).encode(), 0o755),
                   ("publisher.pub", KEY.encode(), 0o644), ("LICENSE", b"license", 0o644),
                   ("NOTICE", b"SPDX-License-Identifier: MIT", 0o644)]
        args = ("--require-signing-key", "--trusted-key", self.key)
        for missing in (2, 3, 4):
            self.make_zip(entries[:missing] + entries[missing+1:])
            self.release(*args, success=False)
        self.make_zip(entries[:-1] + [("NOTICE", b"placeholder", 0o644)])
        self.assertIn("SPDX", self.release(*args, success=False))
        self.make_zip(entries)
        self.release("--require-signing-key", success=False)
        self.key.write_bytes(bytes.fromhex("d75a980182b10ab7d54bfed3c964073a0ee172f3daa62325af021a68f707511a"))
        self.assertIn("matching", self.release(*args, success=False))
        self.key.write_text(KEY)
        self.assertEqual(self.release(*args)["signing_key_sha256"], qa.digest(bytes.fromhex(KEY)))
        if os.name != "nt":
            self.assertTrue(self.release(*args, "--smoke")["smoke"])
            entries[1] = (entries[1][0], entries[1][1].replace(b'mode = "good"', b'mode = "shutdown"'), 0o755)
            self.make_zip(entries)
            self.assertIn("unclean", self.release(*args, "--smoke", success=False))

    def test_rejected_archives(self):
        app = ("hyperroute-gui", b"app", 0o755)
        worker = ("hyperroute-ai-worker", b"worker", 0o755)
        bad = [[app], [worker], [app, (worker[0], b"data", 0o644)], [app, ("bin/" + worker[0], b"x", 0o755)],
               [app, worker, ("link", b"x", stat.S_IFLNK | 0o777)]]
        for extra in ("model.GGUF", "data/model.onnx", "x.safetensors", "pack.hrpack",
                      "../outside", "/absolute", r"..\escape", "c:/wrong", "HYPERROUTE-GUI"):
            bad.append([app, worker, (extra, b"x", 0o644)])
        for entries in bad:
            with self.subTest(entries=entries):
                self.make_zip(entries)
                self.release(success=False)
        self.archive.write_bytes(b"bad zip")
        self.release(success=False)

    def test_windows_launch_contract(self):
        # Exercise the real pipe and attribute setup with simulated Windows APIs.
        # This also checks cleanup and fail-closed behavior on non-Windows CI.
        self.worker.with_suffix(".exe").touch()
        dll, crt = Mock(), Mock()
        crt.get_osfhandle.side_effect = lambda fd: fd
        kernel = dll.kernel32
        kernel.CreateJobObjectW.return_value = 42
        kernel.WaitForSingleObject.return_value = 0
        dll.userenv.CreateAppContainerProfile.return_value = 0x800700b7
        dll.userenv.DeriveAppContainerSidFromAppContainerName.return_value = 0

        def create(exe, cmd, sa, ta, inherit, flags, env, cwd, startup, process):
            self.assertTrue(inherit)
            self.assertEqual(flags, 0x08080400)
            self.assertEqual(startup._obj.flags, 0x100)
            self.assertNotEqual(startup._obj.stdin, startup._obj.stdout)
            process._obj.pid = 777
            return True

        kernel.CreateProcessW.side_effect = create
        with patch.dict(sys.modules, {"msvcrt": crt}), patch.object(ctypes, "windll", dll, create=True), \
                patch.dict(os.environ, {"SystemRoot": "Windows"}), patch.object(qa, "local_output"), \
                patch.object(qa.os, "name", "nt"), patch.object(ctypes, "WinError", OSError, create=True):
            with qa.launch(self.worker.with_suffix(".exe"), [], self.root) as worker:
                self.assertEqual(worker.pid, 777)
                self.assertEqual(worker.wait(2), 0)
                worker.kill()
            self.assertTrue(worker.writer.closed and worker.reader.closed)
            self.assertEqual([call.args[2] for call in kernel.UpdateProcThreadAttribute.call_args_list],
                             [0x20002, 0x2000D, 0x20009])
            self.assertEqual(kernel.SetInformationJobObject.call_args.args[2]._obj.flags, 0x2108)
            kernel.TerminateJobObject.assert_called_once()
            kernel.CreateJobObjectW.return_value = 0
            with self.assertRaises(OSError):
                with qa.windows_worker(self.worker, self.root):
                    self.fail("launched without a job")


if __name__ == "__main__":
    unittest.main()
