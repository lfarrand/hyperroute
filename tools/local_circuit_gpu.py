# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Opt-in Vulkan and CUDA comparison for the approved item 587 word model."""
from functools import partial
import os
from pathlib import Path
import platform
import subprocess
from typing import NamedTuple

from local_circuit_compare import _check, compare_backend, prompts_for
import local_circuit_llm as cpu
from local_circuit_llm import _require


class GpuHelper(NamedTuple):
    backend: str
    path: Path
    sha256: str

    def read(self):
        """The caller approves the executable separately from the model and project."""
        _require(self.backend in ("vulkan", "cuda"), "Unknown GPU backend")
        path = Path(self.path)
        _require(path.is_absolute() and not str(path).replace("\\", "/").startswith("//")
                 and not path.is_symlink() and path.is_file(), "Expected a local helper")
        limit = 64 * 1024 * 1024
        with path.open("rb") as stream:
            data = stream.read(limit + 1)
        _require(0 < len(data) <= limit and cpu._digest(data) == self.sha256, "Unapproved helper")
        return data


def _packet(triples):
    # Send only numeric candidates. No pin data, words, prompts, file names or circuit identifiers.
    groups = {}
    for left, right, token, count in triples:
        groups.setdefault((left, right), []).append((token, count))
    fields = [len(groups)]
    for candidates in groups.values():
        fields.append(len(candidates))
        for token, count in candidates:
            fields.extend((token, count))
    return groups, (" ".join(map(str, fields)) + "\n").encode("ascii")


def _dispatch(folder, helper, packet):
    # Run the checked bytes from a private directory. A changed source cannot replace this copy.
    path = Path(folder) / ("advice.exe" if os.name == "nt" else "advice")
    path.write_bytes(helper.read())
    path.chmod(0o700)
    env = {k: os.environ[k] for k in ("SystemRoot", "CUDA_VISIBLE_DEVICES") if k in os.environ}
    env.update(HOME=folder, TMPDIR=folder, TEMP=folder, TMP=folder, CUDA_CACHE_DISABLE="1")
    result = subprocess.run([str(path)], cwd=folder, env=env, input=packet, capture_output=True,
                            timeout=30, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if result.returncode:
        reason = result.stderr[:512].decode("utf-8", errors="replace").strip()
        raise RuntimeError(reason or f"Helper exited with code {result.returncode}")
    _require(len(result.stdout) <= 32768, "Oversize GPU response")
    return result.stdout.decode("utf-8").splitlines()


def _predict(helper, folder, host, model, control, rows, check_current):
    requests, prompts = prompts_for(control["evidence"])
    triples = model.model.read("trigrams")
    words = model.tokenizer.read("words")
    cpu._decode(prompts[0], triples, words)  # Validate all indices and counts.
    groups, packet = _packet(triples)
    row = dict(backend=helper.backend, helper_sha256=helper.sha256, weights=model.model.sha256,
               tokenizer=model.tokenizer.sha256, runtime=model.runtime.sha256, precision="uint32",
               status="refused", verified=0, refusals=2)
    rows.append(row)
    try:
        lines = _dispatch(folder, helper, packet)
    except (OSError, RuntimeError, subprocess.SubprocessError, ValueError):
        host["status"] = "unavailable"
        raise
    check_current()
    _require(len(lines) == len(groups) + 1, "Incorrect number of GPU results")
    backend, kind, driver, name = lines[0].split(" ", 3)
    _require(backend == helper.backend and driver.isdecimal() and name
             and (kind == "gpu" or (kind == "software" and backend == "vulkan")),
             "Unexpected device report")
    host["status"] = "available"
    row.update(device=name, device_type=kind, driver=driver)
    reduced = []
    for ((left, right), candidates), answer in zip(groups.items(), lines[1:]):
        # Verify all contexts, even those outside these two prompt paths.
        expected = max(candidates, key=lambda pair: (pair[1], -pair[0]))[0]
        _require(answer == str(expected), "GPU and CPU disagree on next word")
        reduced.append([left, right, int(answer), 1])
    sentences = [cpu._decode(prompt, reduced, words) for prompt in prompts]
    count = _check(requests, sentences, control)
    _require(count == 2, "Lost or changed verified answer")
    row.update(status="verified", verified=count, refusals=0, contexts=len(groups))


def compare(memory, source, revision, refs, *, model, authoritative, helper):
    """Run one explicitly selected backend. Never substitute a different backend on failure."""
    system = platform.system()
    host = dict(os=system, version=platform.release(), status="unavailable")
    if system in ("Windows", "Linux") and type(helper) is GpuHelper:
        host.update(status="unprobed", backend=helper.backend)
    return compare_backend(memory, (source, revision, refs), model, authoritative, host,
                           partial(_predict, helper))
