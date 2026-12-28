# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Optional offline comparison of item 587's trigram model on Apple silicon (item 589)."""
from contextlib import redirect_stdout
import json
import math
import os
from pathlib import Path
import platform
import re
import sqlite3
import subprocess
import sys
import tempfile

import local_circuit_llm as cpu
from local_circuit_llm import _json, _require


CONVERTER = "8.3.0"
MIN_OS = 15
UNITS = ("CPU_ONLY", "CPU_AND_GPU", "CPU_AND_NE", "ALL")
PRECISIONS = ("float32", "float16")
ARMS = ("without_example", "with_example")
UNKNOWN = "unknown"


def _run(folder, **job):
    """A new interpreter owns one compilation or one serial prediction sequence."""
    code = ("import sys; sys.path.insert(0, sys.argv[1]); "
            "import local_circuit_coreml as helper; helper._worker()")
    env = {k: os.environ[k] for k in ("SystemRoot", "PATH") if k in os.environ}
    env.update(HOME=str(folder), TMPDIR=str(folder))
    run = subprocess.run([sys.executable, "-I", "-B", "-c", code, str(Path(__file__).resolve().parent)],
                         cwd=folder, env=env, input=_json(job), stdout=subprocess.PIPE,
                         stderr=subprocess.DEVNULL, check=True, timeout=120)
    _require(len(run.stdout) <= cpu.MAX_PIPE, "Oversize helper response")
    result = json.loads(run.stdout, object_pairs_hook=cpu._unique)
    _require(isinstance(result, dict) and result.get("network_attempts") == 0,
             "Missing offline check or network attempt")
    return result


def _system(*args):
    try:
        return subprocess.check_output(args, text=True, stderr=subprocess.DEVNULL,
                                       timeout=5).strip() or UNKNOWN
    except (OSError, subprocess.SubprocessError):
        return UNKNOWN


def availability():
    """Check the host before importing any Apple software."""
    system = platform.system()
    version = platform.mac_ver()[0] if system == "Darwin" else platform.release()
    host = dict(os=system, version=version, chip=UNKNOWN, sdk=UNKNOWN, status="unavailable")
    if system != "Darwin":
        return host
    major = version.partition(".")[0]
    if not major.isdecimal() or int(major) < MIN_OS:
        return dict(host, status="unsupported_os")
    if platform.machine() != "arm64":
        return dict(host, reason="Requires Apple silicon")
    host.update(chip=_system("/usr/sbin/sysctl", "-n", "machdep.cpu.brand_string"),
                sdk=_system("/usr/bin/xcrun", "--sdk", "macosx", "--show-sdk-version"))
    try:
        with tempfile.TemporaryDirectory() as folder:
            host.update(_run(folder, task="probe"))
    except (OSError, subprocess.SubprocessError, ValueError) as exc:
        host["reason"] = str(exc)
    return host


def _artifact(path):
    """Bind every relative file name and its bytes to a digest outside the cache."""
    _require(path.is_dir() and not path.is_symlink(), "Missing or linked package")
    files = []
    size = 0
    for entry in sorted(path.rglob("*")):
        _require(not entry.is_symlink(), "Linked artifact")
        if entry.is_dir():
            continue
        _require(entry.is_file(), "Invalid artifact")
        data = entry.read_bytes()
        files.append([entry.relative_to(path).as_posix(), cpu._digest(data)])
        size += len(data)
    _require(size > 0, "Empty package")
    return {"bytes": size, "sha256": cpu._digest(_json(files))}


def _weights(model):
    """Keep only observed context columns. Missing contexts abstain as on the CPU."""
    triples = model.model.read("trigrams")
    words = model.tokenizer.read("words")
    cpu._decode(("divider", "alone"), triples, words)  # Validate all counts and indices.
    contexts = sorted({(left, right) for left, right, _, _ in triples})
    columns = {pair: i for i, pair in enumerate(contexts)}
    weights = [[0] * len(columns) for _ in words]
    for left, right, token, count in triples:
        column = columns[left, right]
        weights[token][column] = max(weights[token][column], count)
    return words, contexts, weights


def _convert(ct, np, weights, precision, package, compiled):
    """One-hot previous pair in, one count per next word out. Keep float32 I/O."""
    mb = ct.converters.mil.Builder
    _require(precision in PRECISIONS, "Invalid precision")
    if precision == "float16":
        _require(max(map(max, weights)) <= 65504, "Count exceeds float16 range")
    matrix = np.asarray(weights, dtype=precision)

    @mb.program(input_specs=[mb.TensorSpec(shape=(1, len(weights[0])))],
                opset_version=ct.target.macOS15)
    def program(context):
        if precision == "float16":
            context = mb.cast(x=context, dtype="fp16")
        scores = mb.linear(x=context, weight=matrix)
        return mb.cast(x=scores, dtype="fp32") if precision == "float16" else scores

    model = ct.convert(program, source="milinternal", convert_to="mlprogram",
                       minimum_deployment_target=ct.target.macOS15,
                       compute_precision=ct.precision.FLOAT32, skip_model_load=True)
    model.save(str(package))
    info = _artifact(package)
    ct.models.utils.compile_model(str(package), destination_path=str(compiled))
    return dict(package=info, compiled=_artifact(compiled))


def _plan(plan_type, compiled, units):
    """Core ML can report expected placements without an execution trace."""
    plan = plan_type.load_from_path(str(compiled), compute_units=units)
    operations = plan.model_structure.program.functions["main"].block.operations
    rows = []
    for op in operations:
        usage = plan.get_compute_device_usage_for_mlprogram_operation(op)
        rows.append(dict(operation=op.operator_name,
                         preferred=type(usage.preferred_compute_device).__name__
                         if usage and usage.preferred_compute_device is not None else UNKNOWN,
                         supported=[type(d).__name__ for d in usage.supported_compute_devices]
                         if usage else UNKNOWN))
    return rows or UNKNOWN


def _decode(model, np, words, columns, prompt):
    sentence = []
    for _ in range(cpu.MAX_WORDS):
        if prompt not in columns:
            return UNKNOWN
        context = np.zeros((1, len(columns)), dtype="float32")
        context[0, columns[prompt]] = 1
        scores, = model.predict({"context": context}).values()
        _require(scores.shape == (1, len(words)) and all(math.isfinite(x) for x in scores[0]),
                 "Invalid scores")
        word = words[max(range(len(words)), key=scores[0].__getitem__)]
        if word == ".":
            return " ".join(sentence)
        sentence.append(word)
        prompt = (prompt[1], word)
    return UNKNOWN


def _native(job, folder):
    import coremltools as ct
    import numpy as np
    from coremltools.models.compute_plan import MLComputePlan

    _require(ct.__version__ == CONVERTER, f"Expected coremltools {CONVERTER}, found {ct.__version__}")
    _require(callable(MLComputePlan.load_from_path) and callable(ct.models.utils.compile_model)
             and callable(ct.models.CompiledMLModel), "Missing compute plan or compiled model support")
    if job["task"] == "probe":
        return dict(status="available", converter=ct.__version__,
                    units=[name for name in UNITS if hasattr(ct.ComputeUnit, name)])
    precision = job["precision"]
    package = folder / (precision + ".mlpackage")
    compiled = package.with_suffix(".mlmodelc")
    if job["task"] == "convert":
        return _convert(ct, np, job["weights"], precision, package, compiled)
    _require(_artifact(compiled) == job["compiled"], "Corrupt compiled cache")
    units = getattr(ct.ComputeUnit, job["unit"])
    plan = _plan(MLComputePlan, compiled, units)
    model = ct.models.CompiledMLModel(str(compiled), compute_units=units)
    words = job["words"]
    columns = {(words[i], words[j]): k for k, (i, j) in enumerate(job["contexts"])}
    return dict(compute_plan=plan, sentences=[
        _decode(model, np, words, columns, tuple(prompt)) for prompt in job["prompts"]])


def _worker():
    attempts = []

    def offline(event, args):
        if event.startswith("socket.") and event not in ("socket.__new__", "socket.gethostname"):
            attempts.append(event)
            raise PermissionError("Network access disabled")

    sys.addaudithook(offline)
    job = json.load(sys.stdin.buffer, object_pairs_hook=cpu._unique)
    try:
        with redirect_stdout(sys.stderr):
            result = _native(job, Path.cwd())
    except Exception as exc:
        # Keep the converter's exact operation diagnostic. Never echo a prediction.
        diagnostic = job["task"] != "predict" or str(exc) == "Corrupt compiled cache"
        reason = str(exc) if diagnostic else type(exc).__name__
        result = dict(status="unavailable", reason=reason)
    if sys.platform == "darwin":
        import resource
        result["peak_rss_bytes"] = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
    result["network_attempts"] = len(attempts)
    sys.stdout.buffer.write(_json(result))


def _authority(read):
    snapshot = read()
    routes = snapshot["route_hashes"]
    _require(isinstance(routes, dict) and routes
             and all(re.fullmatch("[0-9a-f]{64}", value) for value in routes.values())
             and isinstance(snapshot["verdicts"], dict) and snapshot["verdicts"],
             "Missing route hashes or reference verdicts")
    return _json(snapshot)


def _check(requests, sentences, control):
    """Rebuild both replies. A partial match cannot release either answer."""
    _require(isinstance(sentences, list) and len(sentences) == 2
             and all(isinstance(sentence, str) for sentence in sentences)
             and len(_json(sentences)) <= cpu.MAX_OUTPUT, "Invalid reply")
    checked = [cpu._verify(req, cpu._proposal(req, sentence))
               for req, sentence in zip(requests, sentences)]
    return sum(answer["status"] == "verified" and _json(answer) == _json(control[arm])
               for arm, answer in zip(ARMS, checked))


def _matrix(folder, host, model, control, rows, check_current):
    words, contexts, weights = _weights(model)
    request = cpu._request(control["evidence"])
    requests = [dict(request, example=None), request]
    prompts = [("divider" if request["divider"] else "selection", "alone"),
               ("divider" if request["example"]["check"] == "ideal_divider" else "selection", "example")]
    for precision in PRECISIONS:
        pins = dict(weights=model.model.sha256, tokenizer=model.tokenizer.sha256,
                    runtime=model.runtime.sha256, converter=CONVERTER, minimum_macos=MIN_OS,
                    input_shape=[1, len(contexts)], output_shape=[1, len(words)],
                    io_precision="float32", weight_precision=precision)
        build = _run(folder, task="convert", weights=weights, precision=precision)
        check_current()
        for unit in UNITS:
            row = dict(pins=pins, requested_units=unit, compute_plan=UNKNOWN, observed_devices=UNKNOWN,
                       package=build.get("package", UNKNOWN), compiled=build.get("compiled", UNKNOWN),
                       peak_rss_bytes=UNKNOWN, status="refused", verified=0, refusals=2)
            rows.append(row)
            if "reason" in build or unit not in host["units"]:
                row["reason"] = build.get("reason", "Unsupported compute units")
                continue
            result = _run(folder, task="predict", unit=unit, precision=precision, words=words,
                          contexts=contexts, prompts=prompts, compiled=build["compiled"])
            check_current()
            row.update(peak_rss_bytes=result.get("peak_rss_bytes", UNKNOWN),
                       compute_plan=result.get("compute_plan", UNKNOWN))
            if "reason" in result:
                row["reason"] = result["reason"]
                continue
            _require(result.keys() <= {"sentences", "compute_plan", "peak_rss_bytes", "network_attempts"},
                     "Unexpected prediction fields")
            count = _check(requests, result["sentences"], control)
            row.update(verified=count, refusals=2 - count)
            if count == 2:
                row["status"] = "verified"
            else:
                row["reason"] = "Lost or changed verified answer"


def compare(memory, source, revision, refs, *, model, authoritative):
    """Read route hashes and all reference verdicts from a trusted caller at each boundary."""
    selection = (source, revision, refs)
    host = availability()
    rows = []
    report = dict(status=UNKNOWN, host=host, variants=rows)
    try:
        evidence = memory.query(*selection)
        report["evidence"] = evidence
        if host["status"] != "available":
            return report
        baseline = _authority(authoritative)

        def check_current():
            fresh = memory.query(*selection)
            report["evidence"] = fresh
            _require(_json(evidence) == _json(fresh), "Obsolete selection")
            _require(_authority(authoritative) == baseline, "Route hashes or verdicts changed")

        control = cpu.explain_selection(memory, *selection, model=model)
        check_current()
        _require(control["status"] == "verified" and control["without_example"]["status"] == "verified"
                 and _json(control["evidence"]) == _json(evidence), "No verified portable control")
        report["control_verified"] = 2
        report["authority_sha256"] = cpu._digest(baseline)
        with tempfile.TemporaryDirectory() as folder:
            _matrix(folder, host, model, control, rows, check_current)
        check_current()
        if all(row["status"] == "verified" for row in rows):
            report.update(status="verified", **{arm: control[arm] for arm in ARMS})
    except (OSError, sqlite3.Error, subprocess.SubprocessError, ValueError, TypeError, RuntimeError,
            RecursionError, KeyError) as exc:
        report["reason"] = str(exc)
        try:
            report["evidence"] = memory.query(*selection)
        except (OSError, sqlite3.Error, ValueError, RecursionError) as error:
            return dict(status=UNKNOWN, reason=type(error).__name__)
    return report
