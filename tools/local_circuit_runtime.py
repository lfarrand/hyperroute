# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 621. Run one approved local model. No discovery, downloads or implicit retry."""
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile
from typing import NamedTuple


CPU = "CPUExecutionProvider"
# Driver API, execution provider. Do not infer the latter from a driver probe.
ONNX = {
    "cpu": ("host", CPU),
    "directml": ("D3D12", "DmlExecutionProvider"),
    "cuda": ("CUDA", "CUDAExecutionProvider"),
    "migraphx": ("HIP", "MIGraphXExecutionProvider"),
    "rocm": ("HIP", "ROCMExecutionProvider"),
    "openvino": ("OpenVINO", "OpenVINOExecutionProvider"),
    "coreml-gpu": ("Core ML", "CoreMLExecutionProvider"),
    "coreml-ane": ("Core ML", "CoreMLExecutionProvider"),
    "opencl": ("OpenCL", "OpenCLExecutionProvider"),
    "vulkan": ("Vulkan", "VulkanExecutionProvider"),
}
GGUF = {"cpu": ("host", "none"), "cuda": ("CUDA", "CUDA"),
        "hip": ("HIP", "ROCm"), "vulkan": ("Vulkan", "Vulkan"),
        "metal": ("Metal", "Metal"), "opencl": ("OpenCL", "OpenCL"),
        "sycl": ("SYCL", "SYCL")}
LIMIT = 4 * 1024**2


class Target(NamedTuple):
    backend: str
    device: str = "unknown"
    driver: str = "unknown"
    index: int = 0
    strict: bool = True
    isa: str = "baseline"


class Conversion(NamedTuple):
    """Separate approval for a converted package and its exact CPU source."""
    source_sha256: str
    artifact: object
    format: str
    converter: str
    precision: str


def _require(condition, reason):
    if not condition:
        raise ValueError(reason)


def _is_macos_root_link(path):
    return sys.platform == "darwin" and path in (Path("/var"), Path("/tmp"), Path("/etc"))


def _local(path):
    path = Path(path)
    _require(path.is_absolute() and not path.as_posix().startswith("//")
             and not any((p.is_symlink() and not _is_macos_root_link(p))
                         or getattr(p, "is_junction", lambda: False)()
                         for p in (path, *path.parents)), "Expected an absolute local path")
    return path


def _approved(asset):
    from local_circuit_llm import ApprovedFile, LICENSE
    _require(type(asset) is ApprovedFile and type(asset.version) is int and asset.version == 1
             and asset.license in (LICENSE, "MIT", "Apache-2.0", "CC0-1.0")
             and re.fullmatch("[0-9a-f]{64}", asset.sha256), "Unapproved file or terms")
    return _local(asset.path)


def _file_digest(path, out=None):
    _require(path.is_file(), "Missing model")
    digest = hashlib.sha256()
    with path.open("rb") as source:
        while block := source.read(1024**2):
            digest.update(block)
            if out is not None:
                out.write(block)
    return digest.hexdigest()


def _snapshot(asset, destination):
    with destination.open("xb") as out:
        digest = _file_digest(_approved(asset), out)
        _require(out.tell() and digest == asset.sha256, "Unapproved model digest")


def package_digest(folder):
    """Same ordered file and digest pairs as item 589, streamed for large weights."""
    files = []
    for entry in sorted(_local(folder).rglob("*")):
        _local(entry)
        if entry.is_dir():
            continue
        files.append([entry.relative_to(folder).as_posix(), _file_digest(entry)])
    _require(files, "Empty package")
    return hashlib.sha256(json.dumps(files, separators=(",", ":")).encode()).hexdigest()


def apple_manifest(source, conversion):
    """Validate a separate local import. A package alone proves no execution."""
    _require(_file_digest(_approved(source)) == source.sha256, "Different CPU source")
    _require(conversion.source_sha256 == source.sha256 and conversion.converter.strip()
             and conversion.format in ("mlx", "coreml-gpu", "coreml-ane")
             and conversion.precision in ("float16", "float32"), "Unapproved conversion")
    folder = _approved(conversion.artifact)
    _require(package_digest(folder) == conversion.artifact.sha256, "Corrupt conversion")
    return dict(status="unavailable", backend=conversion.format, build=conversion.converter,
                source_sha256=source.sha256, model_sha256=conversion.artifact.sha256,
                precision=conversion.precision, device="unknown", driver="unknown",
                reason="Needs an independent Apple runtime and operation trace")


def _placement(events, provider, strict):
    nodes = [e["args"] for e in events if e.get("cat") == "Node"
             and e["name"].endswith("_kernel_time")]
    _require(nodes and all(n.get("op_name") and n.get("provider") in (CPU, provider)
                           for n in nodes), "Missing or unknown operator placement")
    used = {n["provider"] for n in nodes}
    _require(any(n["provider"] == provider and not n["op_name"].startswith("Memcpy")
                 for n in nodes), "Requested provider ran no compute operations")
    _require(not strict or used == {provider}, "Partial CPU transfer")
    return [dict(op=n["op_name"], provider=n["provider"]) for n in nodes]


def _options(backend, index):
    if backend.startswith("coreml-"):
        _require(index == 0, "Unsupported Core ML device index")
        return {"MLComputeUnits": "CPUAndGPU" if backend == "coreml-gpu" else "CPUAndNeuralEngine"}
    if backend == "openvino":
        return {"device_type": f"GPU.{index}"}
    if backend == "cpu":
        _require(index == 0, "Unsupported CPU index")
        return {}
    return {"device_id": index}


def _onnx(row, payload):
    import numpy as np
    import onnx
    import onnxruntime as ort

    ort.disable_telemetry_events()
    provider, backend = row["provider"], row["backend"]
    row.update(build=f"{ort.__version__} {ort.get_build_info()}", available=ort.get_available_providers())
    if provider not in row["available"]:
        raise ImportError(f"{provider} is absent from this build")
    data = Path("model.onnx").read_bytes()
    _require(hashlib.sha256(data).hexdigest() == row["model_sha256"], "Changed ONNX model")
    model = onnx.load_model_from_string(data)
    _require(not any(t.external_data for t in onnx.external_data_helper._get_all_tensors(model)),
             "External weights are not approved")
    onnx.checker.check_model(model)
    options = ort.SessionOptions()
    options.enable_profiling = True
    options.intra_op_num_threads = 1
    options.enable_mem_pattern = False
    options.execution_mode = ort.ExecutionMode.ORT_SEQUENTIAL
    if row["strict"] and provider != CPU:
        options.add_session_config_entry("session.disable_cpu_ep_fallback", "1")
    row["options"] = _options(backend, row["index"])
    session = ort.InferenceSession(data, options, providers=[(provider, row["options"])],
                                   enable_fallback=False)
    session.disable_fallback()
    _require(session.get_providers()[0] == provider, "Provider substitution")
    types = {"tensor(float)": np.float32, "tensor(float16)": np.float16,
             "tensor(int64)": np.int64, "tensor(int32)": np.int32}
    inputs = {i.name: types[i.type] for i in session.get_inputs()}
    _require(inputs.keys() == payload.keys(), "Unexpected input names")
    feeds = {}
    for name, dtype in inputs.items():
        raw = np.asarray(payload[name])
        values = raw.astype(dtype)
        if np.issubdtype(dtype, np.integer):
            _require(raw.dtype.kind in "iu" and np.array_equal(raw, values), "Invalid token IDs")
        _require(values.size and np.isfinite(values).all(), "Invalid input tensor")
        feeds[name] = values
    outputs = dict(zip([o.name for o in session.get_outputs()], session.run(None, feeds)))
    trace = json.loads(Path(session.end_profiling()).read_bytes())
    row["operations"] = _placement(trace, provider, row["strict"])
    row["cpu_fallback"] = provider != CPU and any(n["provider"] == CPU for n in row["operations"])
    if backend.startswith("coreml-"):
        row["observed_units"] = "unknown"
        _require(not row["strict"], "Core ML permission does not prove device placement")
    row["precision"] = {k: str(v.dtype) for k, v in {**feeds, **outputs}.items()}
    row["shapes"] = {k: list(v.shape) for k, v in {**feeds, **outputs}.items()}
    row["token_ids"] = payload.get("input_ids")
    _require(all(v.size and np.isfinite(v).all() for v in outputs.values()), "Invalid output tensor")
    return {k: v.tolist() for k, v in outputs.items()}


def _trace_completion(row, log, device):
    def number(field):
        match = re.search(r"\b" + field + r"\s*=\s*(\d+)", log)
        _require(match, "Missing " + field)
        return int(match[1])

    ids = [int(i) for i in re.findall(r"^\s*(?:[\d.]+ I\s+)?(\d+) -> '", log, re.M)]
    _require(ids and len(ids) == number("number of tokens in prompt"), "Incomplete tokenizer trace")
    precision = re.search(r"file type\s*=\s*([^\r\n]+)", log)
    _require(precision, "Missing GGUF precision")
    row.update(token_ids=ids, precision=precision[1].strip(),
               shapes={"input_ids": [len(ids)], "token_embedding": [number("n_vocab"), number("n_embd")]})
    count = re.search(r"offloaded (\d+)/(\d+) layers to GPU", log)
    _require(count, "Missing layer placement")
    offloaded, total = map(int, count.groups())
    _require(0 <= offloaded <= total and total, "Invalid layer count")
    row["layers"] = dict(offloaded=offloaded, total=total)
    row["operations"] = "Layer counts only. Kernel placement unknown."
    if device == "none":
        _require(not offloaded and "CPU compute buffer" in log, "Unexpected GPU placement")
        row["cpu_fallback"] = False
    else:
        selected = re.search(r"using device " + re.escape(device) + r" \((.+?)\)(?: \(| -|$)", log, re.M)
        _require(offloaded and selected and f"{device} compute buffer" in log,
                 "Requested ggml device did not run")
        row["observed_device"] = selected[1]
        _require(row["device"] in ("unknown", selected[1]), "Different ggml device")
        row["cpu_fallback"] = True if offloaded < total else "unknown"
        _require(not row["strict"], "Layer offload does not prove strict kernel placement")


def _peak(child=None):
    if sys.platform == "win32":
        import ctypes as c
        # PROCESS_MEMORY_COUNTERS: two DWORDs followed by eight SIZE_T fields.
        counters = (c.c_size_t * 10)()
        handle = c.c_void_p(-1 if child is None else int(child._handle))
        if not c.windll.psapi.GetProcessMemoryInfo(handle, counters, c.sizeof(counters)):
            raise c.WinError()
        return counters[8 // c.sizeof(c.c_size_t)]
    import resource
    kind = resource.RUSAGE_SELF if child is None else resource.RUSAGE_CHILDREN
    return resource.getrusage(kind).ru_maxrss * (1 if sys.platform == "darwin" else 1024)


def _gguf(row, prompt):
    _require(isinstance(prompt, str) and 0 < len(prompt.encode()) <= 1024
             and not any(ch in prompt for ch in "\r\n\x00"), "Invalid local prompt")
    exe = Path.cwd() / "runtime" / ("llama-completion.exe" if os.name == "nt" else "llama-completion")
    prefix = GGUF[row["backend"]][1]
    device = prefix + str(row["index"]) if prefix != "none" else prefix
    _require(device != "none" or not row["index"], "Unsupported CPU index")
    row["build"] = subprocess.check_output([exe, "--version"], stderr=subprocess.STDOUT,
                                            timeout=15, text=True).strip()
    args = [exe, "--offline", "--model", "model.gguf", "--device", device,
            "--gpu-layers", "0" if device == "none" else "all", "--no-conversation",
            "--no-display-prompt", "--verbose-prompt", "--verbosity", "4",
            "-c", "256", "-t", "1", "-n", "16", "--temp", "0", "-p", prompt]
    with subprocess.Popen(args, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE) as child:
        try:
            answer, stderr = child.communicate(timeout=90)
        except subprocess.TimeoutExpired:
            child.kill()
            child.wait()
            raise
        row["peak_rss_bytes"] = _peak(child)
    log = stderr.decode("utf-8", "replace")
    if child.returncode and re.search(r"invalid device|no usable GPU|device not found", log, re.I):
        raise ImportError(f"{device} unavailable")
    _require(child.returncode == 0, f"llama-completion failed ({child.returncode}): {log[-400:]}")
    _trace_completion(row, log, device)
    return answer.decode().strip().removesuffix(" [end of text]").strip()


def _execute(row, payload):
    import numpy as np
    # NumPy's runtime feature probe checks OS support for the vector state.
    core = getattr(np, "_core", None) or np.core
    flags = core._multiarray_umath.__cpu_features__
    row["cpu_isa"] = [s for s in ("AVX2", "AVX512F") if flags.get(s)]
    _require(row["isa"] in ["baseline", *row["cpu_isa"]], "Unsupported CPU instruction set")
    if row["format"] == "onnx":
        answer = _onnx(row, payload)
        row["peak_rss_bytes"] = _peak()
    else:
        _require(row["format"] == "gguf" and package_digest(Path.cwd() / "runtime") == row["runtime_sha256"],
                 "Changed runtime")
        _require(_file_digest(Path("model.gguf")) == row["model_sha256"], "Changed GGUF model")
        answer = _gguf(row, payload)
    _require(len(json.dumps(answer, allow_nan=False)) <= LIMIT, "Oversize reply")
    row.update(status="ran", output=answer)


def _worker():
    attempts = []

    def offline(event, args):
        if event.startswith("socket.") and event not in ("socket.__new__", "socket.gethostname"):
            attempts.append(event)
            raise PermissionError("Network access disabled")

    sys.addaudithook(offline)
    row, payload = json.load(sys.stdin.buffer)
    try:
        _execute(row, payload)
    except subprocess.TimeoutExpired as exc:
        row.update(status="refused", reason=f"Runtime exceeded {exc.timeout} s limit")
    except (ImportError, FileNotFoundError) as exc:
        row.update(status="unavailable", reason=str(exc))
    except Exception as exc:
        # The optional providers have their own error types. Do not retry on CPU.
        row.update(status="refused", reason=f"{type(exc).__name__}: {str(exc)[:500]}")
    if attempts:
        row.pop("output", None)
        row.update(status="refused", reason="Network attempt")
    row.update(network_attempts=len(attempts), network_scope="Python socket audit")
    sys.stdout.buffer.write(json.dumps(row, allow_nan=False).encode())


def run(model, target, payload, *, runtime=None):
    """Run ONNX tensors or a GGUF prompt. The caller supplies approvals outside the project."""
    kind = "gguf" if runtime is not None else "onnx"
    row = dict(target._asdict(), format=kind, model_sha256=model.sha256, status="refused",
               os=sys.platform, build="unknown")
    try:
        matrix = GGUF if runtime is not None else ONNX
        _require(target.backend in matrix and type(target.index) is int and target.index >= 0
                 and type(target.strict) is bool, "Unsupported target")
        api, provider = matrix[target.backend]
        row.update(driver_api=api, provider="ggml-" + target.backend if runtime else provider)
        if target.backend in ("metal", "coreml-gpu", "coreml-ane"):
            if sys.platform != "darwin" or int(platform.mac_ver()[0].split(".")[0]) < 15:
                raise FileNotFoundError("Requires macOS 15 or later")
        packet = json.dumps([row, payload], allow_nan=False).encode()
        _require(len(packet) <= LIMIT, "Oversize input")
        with tempfile.TemporaryDirectory() as work_raw:
            folder = Path(work_raw).resolve()
            work = str(folder)
            _snapshot(model, folder / ("model." + kind))
            if runtime is not None:
                source = _approved(runtime)
                if not source.is_dir():
                    raise FileNotFoundError("Missing llama.cpp runtime")
                _require(package_digest(source) == runtime.sha256, "Unapproved runtime")
                shutil.copytree(source, folder / "runtime", symlinks=True)
                row["runtime_sha256"] = runtime.sha256
                packet = json.dumps([row, payload], allow_nan=False).encode()
            env = {k: os.environ[k] for k in ("SystemRoot", "WINDIR") if k in os.environ}
            env.update(HOME=work, TMPDIR=work, TEMP=work, TMP=work, OPENBLAS_NUM_THREADS="1",
                       HF_HUB_OFFLINE="1", LLAMA_ARG_OFFLINE="1")
            proc = subprocess.run([sys.executable, "-I", "-B", str(Path(__file__).resolve())],
                                  cwd=work, input=packet, capture_output=True, env=env, timeout=120)
            _require(proc.returncode == 0, f"Worker failure {proc.returncode}: {proc.stderr[-300:]!r}")
            result = json.loads(proc.stdout)
            _require(isinstance(result, dict) and type(result.get("network_attempts")) is int,
                     "Missing network audit")
            if result["network_attempts"] != 0:
                return dict(row, reason="Network attempt", network_attempts=result["network_attempts"])
            _require(all(result.get(k) == v for k, v in row.items() if k not in ("status", "build")),
                     "Different model or target")
            return result
    except FileNotFoundError as exc:
        return dict(row, status="unavailable", reason=str(exc))
    except (ValueError, TypeError, OSError, subprocess.SubprocessError) as exc:
        return dict(row, reason=str(exc))


if __name__ == "__main__":
    _worker()
