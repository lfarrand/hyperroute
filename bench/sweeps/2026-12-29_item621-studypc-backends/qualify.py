# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Repeat the StudyPC qualification from the isolated tool directory."""
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests/python")]
import local_ai_fixtures as fixtures
from local_circuit_llm import ApprovedFile
from local_circuit_runtime import Target, run
from test_local_circuit_runtime import approve, data


CPU = Target("cpu", "AMD Ryzen 9 9950X3D2", "Windows 11 10.0.26300", isa="AVX2")
GPU = Target("directml", "AMD Radeon RX 9070 XT", "32.0.33002.161")
VULKAN = ApprovedFile(Path.cwd() / "llama",
                      "3763709e32c2e5363378532b9568786532da9d00830e7bfab8bc04db61366c1d", 1, "MIT")
HIP = ApprovedFile(Path.cwd() / "hip-full",
                   "8a3b49cc5c6f14d3b73cc6d1bd12aa35ffba174c2d4aa26da4c71ffd4f4dd59e", 1, "MIT")


def qualify():
    rows = []
    graph = Path.cwd() / "graph.onnx"
    language = Path.cwd() / "advice.gguf"
    fixtures.graph(graph)
    fixtures.language(language)
    model = approve(graph)
    for n in (2, 5):
        reference = run(model, CPU, data(n))
        candidate = run(model, GPU, data(n))
        assert reference["output"] == candidate["output"]
        assert reference["shapes"] == candidate["shapes"]
        assert not candidate["cpu_fallback"]
        rows.extend((reference, candidate))
    for backend in ("migraphx", "rocm", "opencl", "vulkan", "cuda", "openvino"):
        target = GPU._replace(backend=backend) if backend not in ("cuda", "openvino") else Target(backend)
        rows.append(run(model, target, data(2)))
    fixtures.graph(graph, mixed=True)
    mixed = approve(graph)
    relaxed = run(mixed, GPU._replace(strict=False), data(2))
    strict = run(mixed, GPU, data(2))
    assert relaxed["cpu_fallback"] and strict["status"] == "refused"
    rows.extend((relaxed, strict))
    fixtures.graph(graph, "NotAnOperator")
    invalid = run(approve(graph), CPU, data(2))
    assert invalid["status"] == "refused"
    rows.append(invalid)
    llama = approve(language)
    for prompt in ("divider alone", "divider example"):
        reference = run(llama, CPU, prompt, runtime=VULKAN)
        rows.append(dict(reference, prompt=prompt))
        for backend, index, package in (("vulkan", 0, VULKAN), ("hip", 1, HIP)):
            target = GPU._replace(backend=backend, index=index, strict=False)
            candidate = run(llama, target, prompt, runtime=package)
            if candidate["status"] == "ran":
                assert (reference["output"], reference["token_ids"]) == (
                    candidate["output"], candidate["token_ids"])
            rows.append(dict(candidate, prompt=prompt))
    assert all(row["network_attempts"] == 0 for row in rows)
    return dict(machine="StudyPC", slot="in use", date="2026-12-29", results=rows)


if __name__ == "__main__":
    Path("results.json").write_bytes((json.dumps(qualify(), indent=2) + "\n").encode())
