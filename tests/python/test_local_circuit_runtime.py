# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 621. Offline contract tests plus optional real provider runs."""
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import local_circuit_llm as advice
import local_circuit_runtime as rt
import local_ai_fixtures as fixtures


def approve(path):
    digest = rt.package_digest(path) if path.is_dir() else hashlib.sha256(path.read_bytes()).hexdigest()
    return advice.ApprovedFile(path, digest, 1, advice.LICENSE)


def data(n):
    return dict(edges=[[int((i + 1) % n == j) for j in range(n)] for i in range(n)],
                features=[[i + 1, 2 * i - 1] for i in range(n)])


class Runtime(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name).resolve()
        self.path = self.folder / "source"
        self.path.write_bytes(b"test")
        self.model = approve(self.path)
        self.package = self.folder / "package"
        self.package.mkdir()
        self.cpu = rt.Target("cpu")

    def test_identity_before_import(self):
        with mock.patch.object(subprocess, "run", side_effect=AssertionError):
            for bad in (self.model._replace(version=True), self.model._replace(license="unknown"),
                        self.model._replace(sha256="0" * 64), self.model._replace(path=Path("relative"))):
                self.assertEqual(rt.run(bad, self.cpu, {})["status"], "refused")
            for target in (rt.Target("auto"), rt.Target("cpu", index=-1), rt.Target("cpu", strict=1)):
                self.assertEqual(rt.run(self.model, target, {})["status"], "refused")
            self.assertEqual(rt.run(self.model, self.cpu, "", runtime=self.model)["status"], "unavailable")
            self.path.write_bytes(b"different model")
            self.assertIn("digest", rt.run(self.model, self.cpu, {})["reason"])

    def test_conversion(self):
        weights = self.package / "weights"
        weights.write_bytes(b"converted")
        conversion = rt.Conversion(self.model.sha256, approve(self.package), "mlx", "test", "float16")
        for kind in ("mlx", "coreml-gpu", "coreml-ane"):
            row = rt.apple_manifest(self.model, conversion._replace(format=kind))
            self.assertEqual((row["status"], row["device"]), ("unavailable", "unknown"))
        for bad in (conversion._replace(source_sha256="0" * 64), conversion._replace(format="other"),
                    conversion._replace(precision="unknown"), conversion._replace(converter="")):
            with self.assertRaises(ValueError):
                rt.apple_manifest(self.model, bad)
        weights.write_bytes(b"corrupt")
        with self.assertRaisesRegex(ValueError, "Corrupt"):
            rt.apple_manifest(self.model, conversion)
        self.assertIn("Unapproved runtime", rt.run(self.model, self.cpu, "test",
                                                    runtime=conversion.artifact)["reason"])
        self.path.write_bytes(b"other")
        with self.assertRaisesRegex(ValueError, "Different CPU"):
            rt.apple_manifest(self.model, conversion)

    def test_placement(self):
        dml = rt.ONNX["directml"][1]

        def event(provider):
            return dict(cat="Node", name="node_kernel_time", args=dict(op_name="MatMul", provider=provider))

        mixed = [event(dml), event(rt.CPU)]
        self.assertEqual([n["provider"] for n in rt._placement(mixed, dml, False)], [dml, rt.CPU])
        for events in ([], mixed, [event(rt.CPU)], [event("")], [event("bad")]):
            with self.assertRaises(ValueError):
                rt._placement(events, dml, True)
        self.assertEqual(rt._options("coreml-ane", 0)["MLComputeUnits"], "CPUAndNeuralEngine")
        self.assertEqual(rt._options("openvino", 1), {"device_type": "GPU.1"})
        self.assertEqual(rt._options("migraphx", 2), {"device_id": 2})

    def test_ggml_layers_are_not_a_kernel_trace(self):
        log = ("number of tokens in prompt = 1\n1 -> 'a'\nfile type = all F32\n"
               "n_vocab = 9\nn_embd = 16\noffloaded 1/2 layers to GPU\n"
               "using device Vulkan0 (adapter) (unknown id)\nVulkan0 compute buffer")
        row = dict(strict=False, device="adapter")
        rt._trace_completion(row, log, "Vulkan0")
        self.assertTrue(row["cpu_fallback"])
        self.assertEqual(row["token_ids"], [1])
        with self.assertRaisesRegex(ValueError, "strict"):
            rt._trace_completion(dict(row, strict=True), log.replace("1/2", "2/2"), "Vulkan0")
        for bad in (log.replace("1 ->", "x"), log.replace("1/2", "0/2"), log.replace("Vulkan0", "CUDA0")):
            with self.assertRaises(ValueError):
                rt._trace_completion(row, bad, "Vulkan0")
        with self.assertRaises(ValueError):
            rt._trace_completion(row, log, "none")

    def test_completion_arguments_and_timeout(self):
        row = dict(backend="cpu", index=0)
        with mock.patch.object(subprocess, "check_output", return_value="build"), \
                mock.patch.object(subprocess, "Popen") as start, mock.patch.object(rt, "_peak", return_value=123):
            child = start.return_value.__enter__.return_value
            child.returncode = 0
            child.communicate.return_value = (b"inspect selected pins [end of text]",
                b"number of tokens in prompt = 1\n1 -> 'a'\nfile type = all F32\n"
                b"n_vocab = 9\nn_embd = 16\noffloaded 0/2 layers to GPU\nCPU compute buffer")
            self.assertEqual(rt._gguf(row, "selection alone"), "inspect selected pins")
            args = start.call_args.args[0]
            self.assertIn("--offline", args)
            self.assertEqual(args[args.index("--device") + 1], "none")
            self.assertEqual(args[args.index("--gpu-layers") + 1], "0")
            child.returncode = 1
            child.communicate.return_value = (b"", b"invalid device")
            with self.assertRaises(ImportError):
                rt._gguf(dict(backend="hip", index=1), "selection alone")
            args = start.call_args.args[0]
            self.assertEqual(args[args.index("--device") + 1], "ROCm1")
            child.communicate.side_effect = subprocess.TimeoutExpired("completion", 90)
            with self.assertRaises(subprocess.TimeoutExpired):
                rt._gguf(row, "selection alone")
            child.kill.assert_called_once()
            child.wait.assert_called_once()

    def test_worker_network_and_error_boundary(self):
        def network(row, payload):
            hook.call_args.args[0]("socket.getaddrinfo", ())

        for failure, status in ((network, "refused"), (subprocess.TimeoutExpired("cmd", 90), "refused"),
                                (ImportError("missing"), "unavailable"),
                                (ValueError("bad operator"), "refused")):
            output = io.BytesIO()
            with mock.patch.object(sys, "addaudithook") as hook, \
                    mock.patch.object(sys, "stdin", buffer=io.BytesIO(b"[{}, {}]")), \
                    mock.patch.object(sys, "stdout", buffer=output), \
                    mock.patch.object(rt, "_execute", side_effect=failure):
                rt._worker()
            result = json.loads(output.getvalue())
            self.assertEqual(result["status"], status)
            self.assertEqual(result["network_attempts"], int(failure is network))
            self.assertNotIn("output", result)

    def test_checked_copy_and_isolation(self):
        (self.package / "asset").write_bytes(b"local")
        runtime = approve(self.package)

        def launch(args, cwd, env, **kw):
            self.assertNotIn("PATH", env)
            self.assertIn("-I", args)
            self.assertEqual((Path(cwd) / "model.gguf").read_bytes(), b"test")
            self.assertEqual(rt.package_digest(Path(cwd) / "runtime"), runtime.sha256)
            return subprocess.CompletedProcess(args, 0, stdout=b'{"status":"ran"}', stderr=b"")

        with mock.patch.object(subprocess, "run", launch):
            self.assertIn("audit", rt.run(self.model, self.cpu, "test", runtime=runtime)["reason"])
        for reply, reason in ((dict(network_attempts=1), "Network attempt"),
                              (dict(network_attempts=0, model_sha256="0" * 64), "Different model")):
            result = subprocess.CompletedProcess([], 0, stdout=json.dumps(reply).encode(), stderr=b"")
            with mock.patch.object(subprocess, "run", return_value=result):
                self.assertIn(reason, rt.run(self.model, self.cpu, {})["reason"])

    def test_only_checked_advice(self):
        model = advice.GgufModel(self.model, self.model)
        request = dict(example=None, divider=None, current="a", pins=[])
        self.assertEqual(model.tokenizer, model.model)
        with mock.patch.object(rt, "run", return_value=dict(status="ran", output="inspect selected pins")):
            self.assertEqual(advice._verify(request, model.predict(request))["status"], "verified")
        with mock.patch.object(rt, "run", return_value=dict(status="ran", output="edit a pin")):
            self.assertEqual(model.predict(request), {"status": "unknown"})

    @unittest.skipUnless(all(importlib.util.find_spec(name) for name in ("onnx", "onnxruntime", "numpy")),
                         "Optional ONNX toolchain")
    def test_graph(self):
        fixtures.graph(self.path)
        model = approve(self.path)
        for n in (2, 5):
            row = rt.run(model, self.cpu, data(n))
            self.assertEqual(row["status"], "ran", row)
            self.assertEqual(row["shapes"]["scores"], [n, 1])
            self.assertEqual(row["output"]["scores"], [[0.75]] * (n - 1) + [[0.5]])
            self.assertEqual(row["network_attempts"], 0)
            self.assertGreater(row["peak_rss_bytes"], 0)
        self.assertEqual(rt.run(model, rt.Target("cpu", isa="unknown"), data(2))["status"], "refused")
        fixtures.graph(self.path, "NotAnOperator")
        self.assertEqual(rt.run(approve(self.path), self.cpu, data(2))["status"], "refused")

    @unittest.skipUnless(all(importlib.util.find_spec(name) for name in ("onnx", "onnxruntime", "numpy")),
                         "Optional ONNX toolchain")
    def test_embedding(self):
        from onnx import helper as h, TensorProto as t
        graph = h.make_graph([h.make_node("Gather", ["table", "input_ids"], ["embedding"])],
                             "lookup", [h.make_tensor_value_info("input_ids", t.INT64, ["tokens"])],
                             [h.make_tensor_value_info("embedding", t.FLOAT, ["tokens", 2])],
                             [h.make_tensor("table", t.FLOAT, [2, 2], [1, 2, 3, 4])])
        model = h.make_model(graph, opset_imports=[h.make_opsetid("", 17)], ir_version=9)
        self.path.write_bytes(model.SerializeToString())
        asset = approve(self.path)
        row = rt.run(asset, self.cpu, {"input_ids": [1, 0, 1]})
        self.assertEqual(row["token_ids"], [1, 0, 1])
        self.assertEqual(row["output"]["embedding"], [[3, 4], [1, 2], [3, 4]])
        self.assertEqual(rt.run(asset, self.cpu, {"input_ids": [0.5]})["status"], "refused")

    @unittest.skipUnless(os.environ.get("KR_LLAMA_PACKAGE"), "Optional pinned llama.cpp package")
    def test_language(self):
        fixtures.language(self.path)
        runtime = advice.ApprovedFile(Path(os.environ["KR_LLAMA_PACKAGE"]),
                                      os.environ["KR_LLAMA_DIGEST"], 1, "MIT")
        model = advice.GgufModel(runtime, approve(self.path))
        request = dict(example=None, divider=True, current="a", pins=[])
        self.assertEqual(model.predict(request)["check"], "ideal_divider")
        request.update(example=dict(check="ideal_divider", id="b"))
        self.assertEqual(model.predict(request)["action"], "compare")
        from test_local_circuit_llm import LocalAdvice
        case = LocalAdvice()
        self.addCleanup(case.doCleanups)
        case.setUp()
        case.model = model
        view = case.explain()
        self.assertEqual(view["status"], "verified", view.get("reason"))
        self.assertEqual(view["with_example"]["sources"][-1], case.key)


if __name__ == "__main__":
    unittest.main()
