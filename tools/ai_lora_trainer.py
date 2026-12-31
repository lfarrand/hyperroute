# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 632. Fit an inactive local adapter for two verified circuit tasks.

The editor supplies a fresh grant and resource readings for each idle slot.
See docs/ARCHITECTURE.md for the model format and the owner API.
"""
from concurrent.futures import ThreadPoolExecutor, TimeoutError as WaitTimeout
from contextlib import closing, contextmanager
from dataclasses import asdict, dataclass
from importlib import metadata
from io import BytesIO
import json
import math
import os
from pathlib import Path
import platform
import random
import shutil
import sqlite3
import subprocess
import sys
import sysconfig
import tempfile
import time
import zipfile

if __name__ == "__main__":
    sys.path.insert(0, str(Path(__file__).resolve().parent))

import ai_model_qualify as qualification
import circuit_memory as cm
from circuit_memory import _digest, _require, canonical_json
import local_circuit_eval as ev
import local_circuit_llm as llm


LICENSES = ("Apache-2.0", "MIT", "CC0-1.0")
BACKENDS = ("reference", "torch-cpu", "cuda", "hip", "directml", "mlx", "vulkan")
TOKENS = ("divider", "selection", "example")
TASKS = ("ideal_divider", "selected_pin_map")
MAX_ARTIFACT = 1024 * 1024


@dataclass(frozen=True)
class Example:
    key: str
    family: str
    allow_training: bool = False
    redistributable: bool = False


@dataclass(frozen=True)
class Limits:
    steps: int = 32
    seconds: int = 120
    ram_bytes: int = 2 ** 31
    vram_bytes: int = 2 ** 30
    disk_bytes: int = 2 ** 21
    watts: int = 120


@dataclass(frozen=True)
class Job:
    name: str
    base: llm.ApprovedFile
    tokenizer: llm.ApprovedFile
    examples: tuple
    backend: str = "reference"
    method: str = "lora"
    rank: int = 1
    alpha: int = 1
    seed: int = 0
    rate: float = 0.1
    limits: Limits = Limits()

    def grant(self, memory):
        # Bind the grant to the project, all inputs, the device and the limits.
        return ev._hash([str(memory.project), str(memory.library), self.name,
                         list(self.base[1:]), list(self.tokenizer[1:]),
                         [asdict(e) for e in self.examples], self.config()])

    def config(self):
        return dict(backend=self.backend, method=self.method, rank=self.rank,
                    alpha=self.alpha, seed=self.seed, rate=self.rate, limits=asdict(self.limits))


@dataclass(frozen=True)
class Slot:
    grant: str
    idle: bool
    ram_bytes: int
    vram_bytes: int
    watts: float


def _validate(job):
    cm._text(job.name)
    _require(job.backend in BACKENDS and job.method in ("lora", "qlora"), "Unknown backend or method")
    _require(type(job.seed) is int and 0 <= job.seed < 2**32 and
             type(job.rank) is int and 1 <= job.rank <= 2 and
             type(job.alpha) is int and 1 <= job.alpha <= 64 and
             cm._number(job.rate) and 0 < job.rate <= 1, "Invalid optimizer settings")
    _require(type(job.limits) is Limits and all(type(n) is int and n > 0
             for n in asdict(job.limits).values()) and job.limits.steps <= 4096,
             "Invalid resource limits")
    _require(type(job.examples) is tuple and 0 < len(job.examples) <= ev.Budget().examples
             and all(type(e) is Example and e.allow_training is True for e in job.examples)
             and len({e.key for e in job.examples}) == len(job.examples), "Missing or duplicate grant")


def _local(path):
    name = str(path).replace("\\", "/")
    _require(Path(path).is_absolute() and not name.startswith("//") and ":" not in name[2:],
             "Expected an absolute local path")
    path = Path(path)
    if os.name == "nt":
        import ctypes
        _require(ctypes.windll.kernel32.GetDriveTypeW(path.anchor) in (2, 3, 6),
                 "Expected a local drive")
    for part in reversed((path, *path.parents)):
        _require(not part.is_symlink() and not getattr(part, "is_junction", lambda: False)(),
                 "Unexpected link")
    return path


def _matrix(rows, height, width):
    _require(type(rows) is list and len(rows) == height and all(
        type(row) is list and len(row) == width and
        all(cm._number(x) and abs(x) <= 1e6 for x in row) for row in rows),
        "Invalid or nonfinite matrix")
    return rows


def _assets(memory, job):
    for asset in (job.base, job.tokenizer):
        _require(type(asset) is llm.ApprovedFile and asset.license in LICENSES,
                 "Unapproved license")
        _require(memory.project not in _local(asset.path).resolve().parents, "Project model")
    weights = job.base.read("attention")
    cm._fields(weights, "embedding head")
    words = job.tokenizer.read("words")
    _require(type(words) is list and sorted(words) == sorted(TOKENS), "Unknown tokenizer")
    embedding = weights["embedding"]
    _require(type(embedding) is list and embedding and type(embedding[0]) is list,
             "Invalid embeddings")
    width = len(embedding[0])
    _require(2 <= width <= 256 and width % 2 == 0, "Invalid attention width")
    _matrix(weights["embedding"], len(words), width)
    _matrix(weights["head"], len(TASKS), width)
    return weights, words


def _dataset(memory, job):
    """Use the same physical checks, revocations and split keys as item 588."""
    ids = {e.key for e in job.examples}
    rows = ev.cert.read_facts(memory, ids, required=True)
    _require(rows.keys() == ids, "Missing, revoked or unverified source")
    keys, labels, families = set(), [], set()
    for e in job.examples:
        record, check = rows[e.key]
        cm._text(record["evidence"])
        prompt = ev._prompts(record["graph"], rows)[0]
        verified = ev._check(record, prompt, ev.SENTENCES[check][0])
        _require(verified.get("check") == check, "Missing physical proof")
        keys.update(ev._keys(e.family, record))
        families.add(ev._hash(["family", e.family.strip().casefold()]))
        labels.append((prompt[0], TASKS.index(check)))
    # Reserve development identities before a worker can see any input.
    path = _local(memory.library / "circuit-eval.sqlite3")
    with closing(sqlite3.connect(path)) as db, db:
        db.execute("BEGIN IMMEDIATE")
        db.execute("CREATE TABLE IF NOT EXISTS partitions (key TEXT PRIMARY KEY, part TEXT)")
        db.execute("CREATE TABLE IF NOT EXISTS revoked (key TEXT PRIMARY KEY)")
        _require(not (ids | keys) & {k for k, in db.execute("SELECT key FROM revoked")},
                 "Revoked source or family")
        ev._partition(db, keys, [])
    return labels, sorted(families)


def _dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def _pack4(rows):
    # Two signed, symmetric four-bit values per byte. One scale per row.
    packed = []
    for row in rows:
        scale = max(map(abs, row)) / 7 or 1.0
        codes = [round(x / scale) + 7 for x in row]
        packed.append([scale, bytes(a * 16 + b for a, b in zip(codes[::2], codes[1::2])).hex()])
    return packed


def _weights(matrix):
    if isinstance(matrix[0][1], str):
        return [[(int(c, 16) - 7) * scale for c in codes] for scale, codes in matrix]
    return matrix


def _features(weights, words, labels):
    """Last-token self-attention with tied query, key and value embeddings."""
    table = dict(zip(words, _weights(weights["embedding"])))
    q = table["example"]
    batch = []
    for token, target in labels:
        key = table[token]
        gap = (_dot(q, q) - _dot(q, key)) / math.sqrt(len(q))
        p = 1 / (1 + math.exp(min(gap, 700)))
        batch.append(([p * a + (1 - p) * b for a, b in zip(key, q)], target))
    return batch


def _initial(job, width):
    rng = random.Random(job.seed)
    return dict(a=[[rng.uniform(-0.5, 0.5) for _ in range(width)] for _ in range(job.rank)],
                b=[[0.0] * job.rank for _ in TASKS])


def _forward(head, adapter, x, scale):
    h = [_dot(row, x) for row in adapter["a"]]
    return h, [_dot(w, x) + scale * _dot(b, h) for w, b in zip(head, adapter["b"])]


def _reference(head, adapter, sample, scale, rate):
    """One simultaneous SGD update for half the squared error."""
    x, target = sample
    h, scores = _forward(head, adapter, x, scale)
    error = [value - (i == target) for i, value in enumerate(scores)]
    da = [_dot(error, column) for column in zip(*adapter["b"])]

    def update(rows, left, right):
        return [[w - rate * scale * d * v for w, v in zip(row, right)]
                for row, d in zip(rows, left)]

    return 0.5 * _dot(error, error), dict(a=update(adapter["a"], da, x),
                                        b=update(adapter["b"], error, h))


def _evaluate(packet):
    weights, words, labels, adapter, scale = packet
    head = _weights(weights["head"])
    return [_forward(head, adapter, x, scale)[1]
            for x, _ in _features(weights, words, labels)]


def _network(event, args):
    if event.startswith("socket.") and event != "socket.__new__":
        raise PermissionError("Network operation refused")


def _torch_device(torch, backend):
    if backend == "torch-cpu":
        return "cpu", os.environ.get("PROCESSOR_IDENTIFIER") or sysconfig.get_platform(), "cpu"
    if backend == "directml":
        import torch_directml as dml
        return dml.device(0), dml.device_name(0).rstrip("\0"), "DirectML"
    _require(torch.cuda.is_available() and bool(torch.version.hip) == (backend == "hip"),
             f"No {backend} training device")
    return "cuda:0", torch.cuda.get_device_name(0), torch.version.hip or torch.version.cuda


def _native(backend):
    if backend == "reference":
        return dict(device=sysconfig.get_platform(), runtime=platform.python_version()), _reference
    if backend == "vulkan":
        raise RuntimeError("Vulkan has no qualified adapter backward and optimizer path")
    if backend == "mlx":
        import mlx.core as mx
        import mlx.nn as nn
        import mlx.optimizers as optim
        from mlx_lm.tuner.lora import LoRALinear
        _require(mx.metal.is_available(), "No Metal device")
        mx.set_default_device(mx.gpu)

        def step(head, adapter, sample, scale, rate):
            base = nn.Linear(len(head[0]), len(head), bias=False)
            base.weight = mx.array(head, dtype=mx.float32)
            base.freeze()
            layer = LoRALinear.from_base(base, r=len(adapter["a"]), scale=scale)
            layer.lora_a, layer.lora_b = mx.array(adapter["a"]).T, mx.array(adapter["b"]).T
            x, target = sample

            def loss(model):
                error = model(mx.array([x])) - mx.array([[float(i == target) for i in range(2)]])
                return 0.5 * mx.sum(error * error)

            value, grads = nn.value_and_grad(layer, loss)(layer)
            for name in ("lora_a", "lora_b"):
                _require(mx.all(mx.isfinite(grads[name])).item(), "Nonfinite gradient")
            optim.SGD(learning_rate=rate).update(layer, grads)
            _require(mx.array_equal(base.weight, mx.array(head, dtype=mx.float32)).item(), "Changed base")
            return value.item(), dict(a=layer.lora_a.T.tolist(), b=layer.lora_b.T.tolist())

        return dict(device=mx.device_info()["device_name"], runtime=metadata.version("mlx")), step

    import torch
    import peft
    torch.set_num_threads(1)
    device, name, runtime = _torch_device(torch, backend)

    def step(head, adapter, sample, scale, rate):
        rank = len(adapter["a"])
        model = torch.nn.Module()
        model.head = torch.nn.Linear(len(head[0]), len(head), bias=False)
        model.head.weight.data.copy_(torch.tensor(head))
        model.requires_grad_(False)
        config = peft.LoraConfig(r=rank, lora_alpha=round(scale * rank),
                                 target_modules=["head"], bias="none")
        layer = peft.inject_adapter_in_model(config, model).to(device).head
        a, b = layer.lora_A["default"].weight, layer.lora_B["default"].weight
        _require({id(p) for p in layer.parameters() if p.requires_grad} == {id(a), id(b)},
                 "Unexpected trainable weights")
        with torch.no_grad():
            a.copy_(torch.tensor(adapter["a"]))
            b.copy_(torch.tensor(adapter["b"]))
        optimizer = torch.optim.SGD([a, b], lr=rate)
        x, target = sample
        error = layer(torch.tensor([x], device=device)) - torch.eye(2)[target].to(device)
        loss = 0.5 * (error * error).sum()
        loss.backward()
        _require(all(torch.isfinite(p.grad.cpu()).all().item() for p in (a, b)), "Nonfinite gradient")
        optimizer.step()
        _require(torch.equal(layer.base_layer.weight.cpu(), torch.tensor(head)), "Changed base")
        return loss.item(), dict(a=a.detach().cpu().tolist(), b=b.detach().cpu().tolist())

    return dict(device=name, runtime=runtime, torch=torch.__version__, peft=peft.__version__), step


def _runtime(backend):
    packages = []
    if backend == "mlx":
        packages = ["mlx", "mlx-lm"]
    elif backend != "reference":
        packages = ["torch", "peft", "transformers"]
        if backend == "directml":
            packages.append("torch-directml")
    records = {}
    for package in packages:
        record = metadata.distribution(package).read_text("RECORD")
        _require(record, "Missing installed package manifest")
        records[package] = _digest(record.encode())
    return dict(python_sha256=_digest(Path(sys._base_executable).read_bytes()),
                package_manifest_sha256=records,
                precision="float64" if backend == "reference" else "float32")


def _worker(backend):
    """Send no circuit text, project names or model paths to the worker."""
    sys.addaudithook(_network)
    try:
        info, step = _native(backend)
        info.update(_runtime(backend))
        print(canonical_json(dict(info, pid=os.getpid())).decode(), flush=True)
        for line in sys.stdin.buffer:
            op, data = json.loads(line)
            _require(op in ("evaluate", "step"), "Unknown worker operation")
            result = _evaluate(data) if op == "evaluate" else step(*data)
            print(canonical_json(result).decode(), flush=True)
    except (ImportError, RuntimeError, ValueError, OSError, AttributeError, TypeError) as exc:
        print(json.dumps({"error": str(exc)}), flush=True)


@contextmanager
def _session(backend, check):
    _require(backend in BACKENDS, "Unknown backend")
    home = tempfile.mkdtemp()
    try:
        with _process(backend, check, home) as session:
            yield session
    finally:
        shutil.rmtree(home, ignore_errors=True)


@contextmanager
def _process(backend, check, home):
    cmd = [sys.executable, "-I", "-B"]
    if backend == "reference":
        cmd.append("-S")
    cmd.extend([str(Path(__file__).resolve()), backend])
    env = {k: os.environ[k] for k in ("SystemRoot", "PATH", "TEMP", "TMP", "HIP_PATH",
                                      "PROCESSOR_ARCHITECTURE", "PROCESSOR_IDENTIFIER",
                                      "CUDA_VISIBLE_DEVICES", "HIP_VISIBLE_DEVICES") if k in os.environ}
    env.update(HF_HUB_OFFLINE="1", TRANSFORMERS_OFFLINE="1", HF_HUB_DISABLE_TELEMETRY="1",
               CUDA_CACHE_DISABLE="1", OMP_NUM_THREADS="1", HOME=home, USERPROFILE=home,
               HF_HOME=home, TMPDIR=home, TMP=home, TEMP=home)
    if os.name == "nt" and sys.prefix != sys.base_prefix:
        # The Windows venv launcher starts a second process. Monitor the actual
        # interpreter so a pause stops it before the private directory closes.
        cmd[0] = sys._base_executable
        env["__PYVENV_LAUNCHER__"] = sys.executable
    with subprocess.Popen(cmd, env=env, cwd=home, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)) as proc, \
            ThreadPoolExecutor(max_workers=1) as pool:
        def exchange(op=None, packet=None):
            if op:
                proc.stdin.write(canonical_json([op, packet]) + b"\n")
                proc.stdin.flush()
            future = pool.submit(proc.stdout.readline, MAX_ARTIFACT)
            while True:
                check(proc.pid)
                try:
                    line = future.result(timeout=0.05)
                    break
                except WaitTimeout:
                    continue
            _require(line.endswith(b"\n"), "Incomplete worker response")
            result = json.loads(line)
            if isinstance(result, dict) and "error" in result:
                raise RuntimeError(result["error"])
            return result

        try:
            info = exchange()
            _require(info.pop("pid") == proc.pid, "Unexpected worker process")
            yield info, exchange
        finally:
            proc.kill()


def probe(backend, seconds=30):
    """An import is not a training qualification."""
    deadline = time.monotonic() + seconds

    def check(pid):
        _require(time.monotonic() < deadline, "Probe timeout")

    try:
        with _session(backend, check) as (info, _):
            return dict(status="available", backend=backend, hardware=info, qualified=False)
    except (OSError, RuntimeError, ValueError) as exc:
        return dict(status="unavailable", backend=backend, reason=str(exc), qualified=False)


def _agree(actual, expected):
    loss, adapter = actual
    ref, weights = expected
    _require(cm._number(loss) and math.isclose(loss, ref, abs_tol=1e-5, rel_tol=1e-4),
             "Invalid device loss")
    cm._fields(adapter, "a b")
    for name, rows in weights.items():
        values = _matrix(adapter[name], len(rows), len(rows[0]))
        _require(all(abs(x - y) <= 1e-5 + 1e-4 * abs(y)
                     for row, control in zip(values, rows) for x, y in zip(row, control)),
                 "Device update differs from CPU")


class _Pause(Exception):
    """Discard the step that the editor interrupted."""


class _Budget:
    def __init__(self, job, grant, sample):
        self.start = time.monotonic()
        self.limits = job.limits
        self.grant = grant
        self.sample = sample
        self.peaks = dict(ram_bytes=0, vram_bytes=0, watts=0)
        self.elapsed = 0

    def check(self, pid=None):
        slot = self.sample(pid)
        if type(slot) is not Slot or slot.grant != self.grant:
            raise PermissionError("Missing job consent")
        for key, peak in self.peaks.items():
            value = getattr(slot, key)
            _require(cm._number(value) and 0 <= value <= getattr(self.limits, key),
                     f"Invalid or excessive {key}")
            self.peaks[key] = max(value, peak)
        _require(slot.ram_bytes > 0 and slot.watts > 0, "Missing resource readings")
        _require(self.seconds() < self.limits.seconds, "Wall time limit")
        if slot.idle is not True:
            raise _Pause()

    def seconds(self):
        return self.elapsed + time.monotonic() - self.start


def _atomic(path, data, check):
    with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as file:
        temp = Path(file.name)
    try:
        with temp.open("wb") as stream:
            stream.write(data)
            stream.flush()
            os.fsync(stream.fileno())
        check()
        os.replace(temp, path)
    finally:
        temp.unlink(missing_ok=True)


def _read(path, digest):
    with _local(path).open("rb") as file:
        raw = file.read(MAX_ARTIFACT + 1)
    _require(len(raw) <= MAX_ARTIFACT and _digest(raw) == digest, "Artifact digest mismatch")
    return json.loads(raw, object_pairs_hook=cm._unique)


def _provenance(job, labels, families, weights, grant):
    return dict(job_sha256=grant, **job.config(), version=1,
                code_sha256=_digest(Path(__file__).read_bytes()),
                dependencies={Path(m.__file__).name: _digest(Path(m.__file__).read_bytes())
                              for m in (cm, ev, llm)},
                dataset_sha256=ev._hash([[e.key, label] for e, label in zip(job.examples, labels)]),
                split_families=dict(development=families),
                base_model_sha256=job.base.sha256, tokenizer_sha256=job.tokenizer.sha256,
                base_license=job.base.license, tokenizer_license=job.tokenizer.license,
                frozen_sha256=ev._hash(weights),
                redistributable=all(e.redistributable is True for e in job.examples))


def _inputs(memory, job):
    _validate(job)
    _local(memory.library)
    weights, words = _assets(memory, job)
    labels, families = _dataset(memory, job)
    if job.method == "qlora":
        weights = {k: _pack4(v) for k, v in weights.items()}
    meta = _provenance(job, labels, families, weights, job.grant(memory))
    return meta, weights, words, labels


def _checked(document, meta, state, width):
    cm._fields(document, "manifest adapter")
    manifest, adapter = document["manifest"], document["adapter"]
    fields = {"hardware", "state", "steps", "adapter_sha256", "loss_history", "resources", "cpu_sha256"}
    _require(manifest.keys() == meta.keys() | fields and
             all(manifest[k] == v for k, v in meta.items()) and manifest["state"] == state
             and manifest["adapter_sha256"] == ev._hash(adapter), "Changed manifest or adapter")
    resources = manifest["resources"]
    cm._fields(resources, "seconds peaks")
    cm._fields(resources["peaks"], "ram_bytes vram_bytes watts")
    for key, value in dict(resources["peaks"], seconds=resources["seconds"]).items():
        _require(cm._number(value) and 0 <= value <= meta["limits"][key], "Invalid resource record")
    n = manifest["steps"]
    _require(type(n) is int and n == len(manifest["loss_history"])
             and 0 < n <= meta["limits"]["steps"]
             and (state == "checkpoint" or n == meta["limits"]["steps"])
             and all(cm._number(v) and v >= 0 for v in manifest["loss_history"]), "Invalid steps")
    cm._fields(adapter, "a b")
    _matrix(adapter["a"], meta["rank"], width)
    _matrix(adapter["b"], len(TASKS), meta["rank"])
    return manifest, adapter


def _replay(weights, words, labels, adapter, scale, check):
    packet = [weights, words, labels, adapter, scale]
    control = _evaluate(packet)
    with _session("reference", check) as (_, exchange):
        scores = exchange("evaluate", packet)
    _require(canonical_json(control) == canonical_json(scores), "CPU replay mismatch")
    return ev._hash(scores)


def _path(memory, job):
    return _local(memory.library / ("lora-v1-" + job.grant(memory) + ".json"))


def run(memory, job, sample, *, resume=None):
    """Fit one job. Pass the last complete checkpoint digest for an explicit restart."""
    _validate(job)
    grant = job.grant(memory)
    budget = _Budget(job, grant, sample)
    last = resume
    try:
        budget.check()
        meta, weights, words, labels = _inputs(memory, job)
        path = _path(memory, job)
        _require(job.limits.disk_bytes >= len(canonical_json(meta)), "Disk limit")
        width = len(_weights(weights["head"])[0])
        scale = job.alpha / job.rank
        history = []
        adapter = _initial(job, width)
        hardware = None
        if resume is not None:
            saved, adapter = _checked(_read(path, resume), meta, "checkpoint", width)
            history = saved["loss_history"]
            hardware = saved["hardware"]
            budget.elapsed = saved["resources"]["seconds"]
            for key, value in saved["resources"]["peaks"].items():
                budget.peaks[key] = max(value, budget.peaks[key])
        else:
            _require(not path.exists(), "Use a new job name or resume the checkpoint")

        def current():
            budget.check()
            _require(_inputs(memory, job)[0] == meta and ev._hash(weights) == meta["frozen_sha256"],
                     "Changed inputs")
            if last is None:
                _require(not path.exists(), "Concurrent job")
            else:
                _read(path, last)
            budget.check()

        def save(state, replay=None):
            nonlocal last
            resources = dict(seconds=budget.seconds(), peaks=budget.peaks.copy())
            manifest = dict(meta, hardware=hardware, state=state, steps=len(history),
                            adapter_sha256=ev._hash(adapter), loss_history=history,
                            resources=resources, cpu_sha256=replay)
            raw = canonical_json(dict(manifest=manifest, adapter=adapter))
            used = len(raw) + (path.stat().st_size if path.exists() else 0)
            _require(used <= job.limits.disk_bytes and len(raw) <= MAX_ARTIFACT, "Disk limit")
            _atomic(path, raw, current)
            last = _digest(raw)
            return manifest

        batch = _features(weights, words, labels)
        current()
        with _session(job.backend, budget.check) as (info, exchange):
            _require(hardware is None or info == hardware, "Changed training device")
            hardware = info
            for index in range(len(history), job.limits.steps):
                current()
                args = [_weights(weights["head"]), adapter, batch[index % len(batch)], scale, job.rate]
                expected = _reference(*args)
                actual = exchange("step", args)
                _agree(actual, expected)
                loss, adapter = actual
                history.append(loss)
                save("checkpoint")

        current()
        _, adapter = _checked(_read(path, last), meta, "checkpoint", width)
        _require(adapter != _initial(job, width), "No adapter update")
        replay = _replay(weights, words, labels, adapter, scale, budget.check)
        manifest = save("inactive", replay)
        return dict(status="inactive", path=path, sha256=last, manifest=manifest)
    except _Pause:
        return dict(status="paused", checkpoint=last)


def verify(memory, job, digest):
    """Recheck the source grants, the frozen base and the saved CPU result."""
    meta, weights, words, labels = _inputs(memory, job)
    width = len(_weights(weights["head"])[0])
    manifest, adapter = _checked(_read(_path(memory, job), digest), meta, "inactive", width)
    scores = _evaluate([weights, words, labels, adapter, job.alpha / job.rank])
    _require(ev._hash(scores) == manifest["cpu_sha256"], "Invalid CPU result")
    return manifest, adapter


@dataclass(frozen=True)
class AdapterChecks:
    """Independent, digest-bound checks in addition to the sealed evaluation."""
    sha256: str
    lost: int
    unsupported_displayed: int
    safety_passed: bool

    def passed(self, digest):
        return (self.sha256 == digest and self.safety_passed is True and
                all(type(n) is int and n == 0 for n in (self.lost, self.unsupported_displayed)))


class IdleAdapterController:
    """One Item 634 ledger per project and base. Read through gate.read().

    The owner supplies grants.json, fresh idle readings and a trusted checker
    returning (per-case Item 634 results, AdapterChecks). Training leaves the
    artifact inactive. Only an explicit approval for this digest can promote it.
    """

    def __init__(self, memory, base):
        self.memory = memory
        self.base = base
        binding = ev._hash([str(memory.project), base.sha256])
        self.gate = qualification.Gate(_local(memory.library / ("idle-lora-" + binding)))

    def activate(self, job, digest, sample, cases, checker, *, retrieval, markers,
                 opt_in=False, approved_digest=None):
        if opt_in is not True or approved_digest != digest or job.base != self.base:
            return dict(action="rejected", reason="Missing workspace approval")
        budget = _Budget(job, job.grant(self.memory), sample)

        def evaluate(plan, candidate, current):
            results, checks = checker(plan, candidate, current)
            _require(type(checks) is AdapterChecks and checks.passed(digest),
                     "Adapter regression")
            return results

        try:
            budget.check()
            verify(self.memory, job, digest)
            report = self.gate.evaluate(_path(self.memory, job), digest, cases, evaluate,
                                        base=self.base.sha256, retrieval=retrieval, markers=markers)
            if report["action"] != "qualified":
                return report
            # The checker may have taken a long time. Revalidate both the
            # training inputs and the live grant before changing the pointer.
            verify(self.memory, job, digest)
            budget.check()
            return self.gate.promote(report["generation"], approved=True)
        except _Pause:
            return dict(action="paused")

    def monitor(self, generation, checks):
        """Invalidate a regressed generation even after restart. A late
        observation for an older generation cannot demote its successor.
        """
        for event in reversed(self.gate.history()):
            if event["action"] == "qualified" and event["generation"] == generation:
                if type(checks) is AdapterChecks and checks.passed(event["sha256"]):
                    return self.gate.read()
                self.gate.fail(generation)
                return self.gate.read()
        raise ValueError("Unknown adapter generation")


def model_pack(memory, job, digest, *, license):
    """Return a Model Pack and its external digest. Never include a source example."""
    manifest, adapter = verify(memory, job, digest)
    _require(license in LICENSES and manifest["redistributable"] is True,
             "Missing redistribution permission or license")
    info = dict(manifest, format="HyperRoute Model Pack", adapter_license=license)
    output = BytesIO()
    with zipfile.ZipFile(output, "w") as archive:
        for name, value in (("manifest.json", info), ("adapter.json", adapter)):
            archive.writestr(zipfile.ZipInfo(name), canonical_json(value))
    raw = output.getvalue()
    return raw, _digest(raw)


def verify_pack(raw, digest):
    _require(len(raw) <= MAX_ARTIFACT and _digest(raw) == digest, "Model Pack digest mismatch")
    with zipfile.ZipFile(BytesIO(raw)) as archive:
        _require(archive.namelist() == ["manifest.json", "adapter.json"] and
                 all(entry.compress_type == zipfile.ZIP_STORED for entry in archive.infolist()),
                 "Unexpected Model Pack member")
        info = json.loads(archive.read("manifest.json"), object_pairs_hook=cm._unique)
        data = archive.read("adapter.json")
        _require(info.get("format") == "HyperRoute Model Pack" and info.get("version") == 1
                 and info["redistributable"] is True and info["state"] == "inactive"
                 and all(info[k] in LICENSES for k in ("base_license", "tokenizer_license",
                                                       "adapter_license"))
                 and info["adapter_sha256"] == _digest(data),
                 "Invalid Model Pack")
        adapter = json.loads(data, object_pairs_hook=cm._unique)
        cm._fields(adapter, "a b")
        _require(type(info["rank"]) is int and 1 <= info["rank"] <= 2 and
                 adapter["a"] and 2 <= len(adapter["a"][0]) <= 256, "Invalid adapter size")
        _matrix(adapter["a"], info["rank"], len(adapter["a"][0]))
        _matrix(adapter["b"], len(TASKS), info["rank"])
        return info


if __name__ == "__main__":
    _worker(sys.argv[1])
