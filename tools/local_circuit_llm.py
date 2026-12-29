# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Opt-in, read-only circuit advice for a selection (item 587).

The CPU regression helpers decode a word trigram model, and only the resident
control uses the native binding. An optional GGUF runtime uses an embedded
tokenizer and a pinned local package.
Project data never supply code, paths, prompts or commands to the decoder.
"""
from fractions import Fraction
import hashlib
import json
import os
from pathlib import Path
import re
import sqlite3
import subprocess
import sys
from typing import NamedTuple


VERSION = 1
LICENSE = "AGPL-3.0-or-later"
MAX_FILE = 128 * 1024
MAX_INPUT = 16 * 1024
MAX_OUTPUT = 8192
MAX_WORDS = 16
MAX_PIPE = 3 * MAX_FILE


def _require(ok, reason):
    if not ok:
        raise ValueError(reason)


def _json(value):
    return json.dumps(value, sort_keys=True, separators=(",", ":"), allow_nan=False).encode()


def _unique(pairs):
    result = dict(pairs)
    _require(len(result) == len(pairs), "Duplicate field")
    return result


def _digest(data):
    return hashlib.sha256(data).hexdigest()


class ApprovedFile(NamedTuple):
    path: Path
    sha256: str
    version: int
    license: str

    def read(self, kind):
        """Approval comes from the caller, never from the project or the file."""
        path = Path(self.path)
        _require(path.is_absolute() and not str(path).replace("\\", "/").startswith("//")
                 and not path.is_symlink() and path.is_file(), "Expected a local file")
        with path.open("rb") as stream:
            data = stream.read(MAX_FILE + 1)
        _require(len(data) <= MAX_FILE and _digest(data) == self.sha256, "Unapproved file")
        _require(type(self.version) is int and self.version == VERSION
                 and self.license in (LICENSE, "MIT", "CC0-1.0", "Apache-2.0"), "Unapproved terms")
        if kind == "runtime":
            _require(path.resolve() == Path(__file__).resolve() and self.license == LICENSE,
                     "Unexpected runtime")
            return data.decode("utf-8")
        doc = json.loads(data, object_pairs_hook=_unique)
        _require(isinstance(doc, dict) and doc.keys() == {"version", "license", kind}
                 and type(doc["version"]) is int and doc["version"] == self.version
                 and doc["license"] == self.license, "Incorrect file metadata")
        return doc[kind]


class GgufModel(NamedTuple):
    runtime: ApprovedFile
    model: ApprovedFile

    @property
    def tokenizer(self):
        return self.model  # GGUF binds the vocabulary and weights in one digest.

    def predict(self, request):
        from local_circuit_runtime import Target, run
        example = request["example"]
        divider = example["check"] == "ideal_divider" if example else request["divider"]
        prompt = ("divider" if divider else "selection") + (" example" if example else " alone")
        row = run(self.model, Target("cpu"), prompt, runtime=self.runtime)
        _require(row["status"] == "ran", row.get("reason", "Local model failed"))
        return _proposal(request, row["output"])


class CpuModel(NamedTuple):
    runtime: ApprovedFile
    model: ApprovedFile
    tokenizer: ApprovedFile

    def predict(self, request):
        """One isolated interpreter per arm. No inherited model cache or service."""
        _require(len(_json(request)) <= MAX_INPUT, "Selection too large")
        code = self.runtime.read("runtime")
        packet = _json([request, self.model.read("trigrams"), self.tokenizer.read("words")])
        _require(len(packet) <= MAX_PIPE, "Model too large")
        # Use the checked bytes. Do not reopen a path after its digest check.
        run = subprocess.run([sys.executable, "-I", "-B", "-S", "-c", code],
                             input=packet, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                             env={k: os.environ[k] for k in ("SystemRoot",) if k in os.environ},
                             timeout=5, check=True)
        _require(len(run.stdout) <= MAX_OUTPUT, "Reply too large")
        return json.loads(run.stdout, object_pairs_hook=_unique)


class ResidentModel:
    """Optional item 620 control. The trusted host supplies all four file pins."""

    def __init__(self, binding, project, runtime, model, tokenizer):
        from ai_worker import Client
        self.project = project
        self.runtime, self.model, self.tokenizer = runtime, model, tokenizer
        try:
            self._client = Client(binding)
        except (OSError, ValueError, AttributeError):
            self._client = None

    def __enter__(self):
        if self._client is not None:
            self._client.open(self.project, self.runtime, self.model, self.tokenizer)
        return self

    def __exit__(self, *exc):
        self.close()

    def close(self):
        if self._client is not None:
            self._client.close()

    def predict(self, request):
        from ai_worker import Grant
        example = request["example"]
        divider = example["check"] == "ideal_divider" if example else request["divider"]
        if divider:
            grant = Grant.DIVIDER_EXAMPLE if example else Grant.DIVIDER
        else:
            grant = Grant.SELECTION_EXAMPLE if example else Grant.SELECTION
        _require(self._client is not None, "Unapproved worker binding")
        sentence = self._client.predict(self.project, grant)
        _require(sentence is not None, "Offline worker unavailable")
        return _proposal(request, sentence)


def _decode(prompt, trigrams, words):
    """Greedy maximum-likelihood decoding with two words of context."""
    _require(isinstance(words, list) and 1 <= len(words) <= 1024
             and all(isinstance(w, str) and re.fullmatch(r"[a-z.]{1,32}", w) for w in words)
             and len(set(words)) == len(words), "Invalid vocabulary")
    _require(isinstance(trigrams, list) and 1 <= len(trigrams) <= 4096, "Invalid model")
    next_word = {}
    for left, right, token, count in trigrams:
        _require(all(type(i) is int and 0 <= i < len(words) for i in (left, right, token))
                 and type(count) is int and 0 < count <= 2**31, "Invalid trigram")
        context = (words[left], words[right])
        # Smaller vocabulary index wins equal counts.
        next_word[context] = max(next_word.get(context, (0, 0)), (count, -token))
    output = []
    for _ in range(MAX_WORDS):
        if prompt not in next_word:
            return "unknown"
        word = words[-next_word[prompt][1]]
        if word == ".":
            return " ".join(output)
        output.append(word)
        prompt = (prompt[1], word)
    return "unknown"


def _proposal(request, sentence):
    """Closed grammar. An instruction or a number in generated prose is invalid."""
    example = request["example"]
    action = "compare" if example else "check"
    if sentence == action + " the upper resistor" and request["divider"]:
        check = "ideal_divider"
        prerequisites = ["fitted resistors", "unloaded tap", "zero volt return"]
        refute_if = "The upper resistance or the ideal tap voltage differs."
    elif sentence == ("review selected pins" if example else "inspect selected pins"):
        check = "selected_pin_map"
        prerequisites = ["same physical pins", "same nets and fitted values"]
        refute_if = "A pin, net connection, fitted state or value differs."
    else:
        return {"status": "unknown"}
    return {"action": action, "check": check, "prerequisites": prerequisites, "refute_if": refute_if,
            "sources": [request["current"]] + ([example["id"]] if example else []),
            "objects": request["pins"], "divider": request["divider"] if check == "ideal_divider" else None}


def _worker(reader, writer):
    data = reader.read(MAX_PIPE + 1)
    _require(len(data) <= MAX_PIPE, "Input too large")
    request, trigrams, words = json.loads(data, object_pairs_hook=_unique)
    example = request["example"]
    divider = example["check"] == "ideal_divider" if example else request["divider"]
    prompt = ("divider" if divider else "selection",
              "example" if request["example"] else "alone")
    reply = _json(_proposal(request, _decode(prompt, trigrams, words)))
    _require(len(reply) <= MAX_OUTPUT, "Output too large")
    writer.write(reply)


def _divider(graph):
    """Check the ideal, unloaded divider law only. Never infer an ADC rating."""
    parts, nets = graph["parts"], graph["nets"]
    resistors = {r: p for r, p in parts.items() if not p["external"]}
    if len(resistors) != 2 or len(nets) != 3:
        return None
    ports = {(n["role"], n["polarity"]): name for name, n in nets.items()}
    high = ports.get(("reference", "+"))
    tap = ports.get(("output", "+"))
    low = ports.get(("return", "-"))
    if None in (high, tap, low):
        return None
    limits = nets[high].get("limits")
    if not limits or limits["unit"] != "V" or limits["min"] < 0:
        return None
    ends = {}
    for ref, part in resistors.items():
        pins = part["pins"]
        if (part["role"] != "resistor" or not part["fitted"] or part["unit"] != "ohm"
                or part["value"] <= 0 or len(pins) != 2
                or any((p["role"], p["polarity"]) != ("terminal", "passive") for p in pins.values())):
            return None
        ends[frozenset(p["net"] for p in pins.values())] = ref
    top, bottom = ends.get(frozenset((high, tap))), ends.get(frozenset((tap, low)))
    if not top or not bottom:
        return None
    a, b = (Fraction(str(parts[r]["value"])) for r in (top, bottom))
    voltage = Fraction(str(limits["max"])) * b / (a + b)
    return {"upper": top, "lower": bottom, "upper_ohm": parts[top]["value"],
            "lower_ohm": parts[bottom]["value"], "reference_max_V": limits["max"],
            "ideal_tap_max_V": str(voltage)}


def _example(match, divider):
    """Recognize only corrections that the current mapped objects can support."""
    source = match["source"]
    note = source["correction"]
    value = re.fullmatch(r"Use ([0-9]+(?:\.[0-9]+)?) (k?Ω) above the tap", note)
    if value and divider:
        ohms = Fraction(value[1]) * (1000 if value[2] == "kΩ" else 1)
        old = _divider(source["graph"])
        if (old and match["objects"]["parts"][old["upper"]] == divider["upper"]
                and ohms == Fraction(str(divider["upper_ohm"])) == Fraction(str(old["upper_ohm"]))):
            return {"id": match["id"], "check": "ideal_divider",
                    "previous_upper": old["upper"], "upper_ohm": old["upper_ohm"]}
    pins = [pair["current"] for pair in match["objects"]["pins"]
            if pair["source"][0] in source["refs"]
            and note == "Check {} pin {}".format(*pair["source"])]
    if len(pins) == 1:
        return {"id": match["id"], "check": "selected_pin_map", "pin": pins[0]}
    return None


def _request(report):
    current = report["current"]
    graph = current["graph"]
    pins = [[ref, key, pin["net"], part["value"], part["unit"], part["fitted"]]
            for ref, part in sorted(graph["parts"].items()) if not part["external"]
            for key, pin in sorted(part["pins"].items())]
    divider = _divider(graph)
    return {"current": _digest(_json(current)), "pins": pins, "divider": divider,
            "example": _example(report["candidates"][0], divider)}


def _verify(request, reply):
    """Reconstruct every allowed field from fresh evidence. Do not return model text."""
    action = "compare" if request["example"] else "check"
    for sentence in (action + " the upper resistor",
                     "review selected pins" if request["example"] else "inspect selected pins"):
        expected = _proposal(request, sentence)
        if ("check" in expected and _json(expected) == _json(reply)
                and (not request["example"] or request["example"]["check"] == expected["check"])):
            explanation = ("For an unloaded divider, the maximum reference voltage times the lower "
                           "resistance divided by the total resistance gives the ideal tap voltage."
                           if expected["divider"] else "The current selection gives the physical pins and nets.")
            if request["example"]:
                explanation += (" Both circuits have the same upper resistance, pin map and reference limits."
                                if expected["divider"] else " The cited pin maps to the same connection.")
            return {"status": "verified", "proposal": sentence, "sources": expected["sources"],
                    "explanation": explanation, "refute_if": expected["refute_if"],
                    "prerequisites": expected["prerequisites"], "check": expected["check"],
                    "facts": {"pins": expected["objects"], "divider": expected["divider"],
                              "example": request["example"]}}
    return {"status": "unknown", "reason": "Unsupported proposal"}


def explain_selection(memory, source, revision, refs, *, model=None, revision_sha256=None):
    """Return a private comparison, separate from all routing and review reports."""
    def evidence():
        return memory.query(source, revision, refs, for_use=model is not None)

    try:
        report = evidence()
        if model is None or report["status"] != "match":
            return {"status": "unknown", "reason": "Disabled" if model is None else "No exact match",
                    "evidence": report}
        request = _request(report)
        if revision_sha256 is not None:
            if report["current"]["revision_sha256"] != revision_sha256:
                return {"status": "unknown", "reason": "Obsolete selection"}
            # The inspector accepts identifiers only, never instructions in names.
            identifiers = [name for row in request["pins"] for name in row[:3]]
            if request["example"] and "previous_upper" in request["example"]:
                identifiers.append(request["example"]["previous_upper"])
            if any(not re.fullmatch(r"[a-zA-Z0-9_./+:-]{1,128}", name) for name in identifiers):
                return {"status": "unknown", "reason": "Unsupported identifier"}
        if not request["example"]:
            return {"status": "unknown", "reason": "Unsupported correction", "evidence": report}
        try:
            if type(model) is ResidentModel:
                _require(memory.project == model.project.directory
                         and report["current"]["revision_sha256"] == model.project.revision,
                         "Obsolete project or revision")
            else:
                _require(type(model) in (CpuModel, GgufModel) and all(type(f) is ApprovedFile for f in model),
                         "Expected the offline CPU helper")
            alone = model.predict(dict(request, example=None))
            fresh = evidence()
            if _json(report) != _json(fresh):
                return {"status": "unknown", "reason": "Obsolete selection", "evidence": fresh}
            assisted = model.predict(request)
        except (OSError, subprocess.SubprocessError, ValueError, RecursionError) as exc:
            return {"status": "unknown", "reason": type(exc).__name__, "evidence": evidence()}
        fresh = evidence()
        if fresh["status"] != "match" or _json(report) != _json(fresh):
            return {"status": "unknown", "reason": "Obsolete selection", "evidence": fresh}
        checked = _request(fresh)
        without = _verify(dict(checked, example=None), alone)
        with_example = _verify(checked, assisted)
        return {"status": with_example["status"], "evidence": fresh,
                "without_example": without, "with_example": with_example,
                "variability": {"model": model.model.sha256, "tokenizer": model.tokenizer.sha256,
                                "runtime": model.runtime.sha256, "without_example": _digest(_json(alone)),
                                "with_example": _digest(_json(assisted))}}
    except (OSError, sqlite3.Error, ValueError, RecursionError) as exc:
        return {"status": "unknown", "reason": type(exc).__name__}


def inspector_reply(memory, files, source, revision, refs, digest):
    """Only verified display fields cross the pipe. Keep project text and paths private."""
    model = CpuModel(*(ApprovedFile(Path(path), sha, version, license_name)
                       for path, sha, version, license_name in files))
    view = explain_selection(memory, source, revision, refs, model=model, revision_sha256=digest)
    control = view.get("without_example", {})
    if view["status"] != "verified" or control.get("status") != "verified":
        return {"reason": view.get("reason", "Unsupported proposal")}
    checked = view["with_example"]
    result = {k: checked[k] for k in ("sources", "explanation", "check", "prerequisites", "refute_if")}
    example = checked["facts"]["example"]
    if checked["check"] == "ideal_divider":
        divider = checked["facts"]["divider"]
        result["explanation"] += (
            f" {example['previous_upper']} maps to {divider['upper']} at {divider['upper_ohm']} ohm."
            f" The ideal maximum tap voltage is {divider['ideal_tap_max_V']} V.")
    else:
        ref, pin = example["pin"]
        result["explanation"] += f" Check {ref} pin {pin}."
    return dict(result, without_example=control["explanation"])


def preview_feedback(memory, view, collection, *, reason, evidence, correction=None):
    """Prepare a designer decision. Only a separate CircuitMemory.save can persist it."""
    report = view["evidence"]
    current = report["current"]
    selection = (current["source"], current["revision"], current["refs"])
    _require(view["status"] == "verified" and _json(memory.query(*selection)) == _json(report),
             "Obsolete proposal")
    preview = memory.preview(collection, *selection, reason=reason, evidence=evidence,
                             correction=correction if correction is not None else report["candidates"][0]["id"],
                             decision="approved" if correction is not None else "rejected")
    _require(preview["source_sha256"] == current["source_sha256"]
             and preview["revision_sha256"] == current["revision_sha256"], "Obsolete feedback")
    return preview


if __name__ == "__main__":
    if sys.platform == "linux":
        import resource
        resource.setrlimit(resource.RLIMIT_AS, (128 * 1024**2, 128 * 1024**2))
    _worker(sys.stdin.buffer, sys.stdout.buffer)
