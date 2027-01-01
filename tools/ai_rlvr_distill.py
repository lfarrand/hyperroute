#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 968. Prepare offline training evidence from independent verifier logs.

Only the library owner supplies the logs, lock directory, grants and binaries.
No model executes here except during an explicit local calibration build.
See docs/ARCHITECTURE.md for schemas and the two-step quantization gate.
"""
import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile
import unicodedata

from ai_model_qualify import _digest, _hash, _provenance, _sha
from circuit_memory import _fields, _local, _require, _text, _unique, canonical_json


def load(data):
    return json.loads(data, object_pairs_hook=_unique)


def records(path):
    lines = path.read_bytes().splitlines()
    _require(lines, "Empty log")
    return [load(line) for line in lines]


def jsonl(rows):
    return b"".join(canonical_json(row) + b"\n" for row in rows)


def owner(name):
    key = _text(name).strip().casefold()
    _require(re.fullmatch("[a-z0-9][a-z0-9_.-]*", key), "Invalid owner")
    return key


def exclusions(directory):
    """Consume all owner metadata including retired locks. Never read cases."""
    # os.walk propagates unreadable subdirectories with an explicit error handler.
    def fail(error):
        raise error

    blocked = set()
    paths = []
    for root, dirs, files in os.walk(directory, onerror=fail):
        _require(not any((Path(root) / d).is_symlink() or Path(d).match("sealed_panel_*_lock.json")
                         for d in dirs), "Invalid lock directory")
        paths.extend(Path(root) / f for f in files if Path(f).match("sealed_panel_*_lock.json"))
    for path in sorted(paths):
        _require(path.is_file() and not path.is_symlink(), "Expected owner lock")
        lock = load(path.read_bytes())
        _require(isinstance(lock, dict), "Invalid lock")
        lists = [lock[k] for k in ("owners", "sealed_owners") if k in lock]
        _require(lists, "Missing lock owners")
        for values in lists:
            _require(isinstance(values, list) and values, "Empty lock")
            for entry in values:
                blocked.add(owner(entry["owner"] if isinstance(entry, dict) else entry))
    _require(blocked, "No owner locks")
    return blocked


def check_split(row, split, blocked):
    _require(row["split"] == split, "Wrong split")
    name = owner(row["owner"])
    _require(name not in blocked, "Excluded owner")
    return name


def safe(text):
    _require(isinstance(text, str) and text.strip(), "Empty text")
    flat = "".join(unicodedata.normalize("NFKC", text).casefold().split())
    return not (any(unicodedata.category(c) in ("Cf", "Cc") and c not in "\n\t" for c in text)
                or any(s in flat for s in ("<|", "|>", "[inst]", "[/inst]", "<s>", "</s>",
                                           "<start_of_turn>", "<end_of_turn>")))


CASE = "case_id owner split prompt parent_correct missing_fact anchor source_sha256"
TRACE = CASE + " teacher teacher_sha256 response verifier"
GATES = "exact citations auto_fix rollback abstention spice delimiter_safe"


def verified(row):
    verdict = row["verifier"]
    _fields(verdict, GATES + " new_drc invented_citations trace_sha256")
    trace = {k: v for k, v in row.items() if k != "verifier"}
    _require(verdict["trace_sha256"] == _hash(trace), "Verifier trace mismatch")
    for key in GATES.split():
        _require(type(verdict[key]) is bool, "Expected boolean gate")
    for key in ("new_drc", "invented_citations"):
        _require(type(verdict[key]) is int and verdict[key] >= 0, "Invalid count")
    return (safe(row["response"]) and all(verdict[k] for k in GATES.split())
            and verdict["new_drc"] == verdict["invented_citations"] == 0)


def groups(rows, blocked):
    """Reject contamination before filtering, even in a losing rollout."""
    cases = {}
    seen = set()
    for row in rows:
        _fields(row, TRACE)
        check_split(row, "train", blocked)
        _require(safe(row["prompt"]), "Unsafe prompt")
        _digest(row["source_sha256"])
        _digest(row["teacher_sha256"])
        _text(row["teacher"])
        for key in ("parent_correct", "missing_fact", "anchor"):
            _require(type(row[key]) is bool, "Expected boolean case flag")
        case = _text(row["case_id"])
        group = cases.setdefault(case, [])
        if group:
            _require(all(row[k] == group[0][0][k] for k in CASE.split()), "Inconsistent case")
        passed = verified(row)
        digest = row["verifier"]["trace_sha256"]
        _require(digest not in seen, "Duplicate rollout")
        seen.add(digest)
        group.append((row, passed))
    for key in sorted(cases):
        yield sorted(cases[key], key=lambda pair: pair[0]["verifier"]["trace_sha256"])


def winners(batches):
    # All passes have the same score. Tie-break by digest, independent of arrival.
    selected = []
    for group in batches:
        for row, passed in group:
            if passed:
                selected.append(row)
                break
    return selected


def preferences(batches, penalty=-10.0):
    _require(math.isfinite(penalty) and penalty < 0, "Expected finite negative penalty")
    rewards, pairs = [], []
    for group in batches:
        chosen = next((r for r, ok in group if ok), None)
        for row, passed in group:
            parent = row["parent_correct"]
            guess = row["missing_fact"] and not row["verifier"]["abstention"]
            reward = penalty if guess or (parent and not passed) else float(passed and not parent)
            rewards.append(dict(case_id=row["case_id"], trace_sha256=row["verifier"]["trace_sha256"],
                                passed=passed, reward=reward))
            if (chosen and not passed and safe(row["response"]) and row["verifier"]["delimiter_safe"]
                    and chosen["response"] != row["response"]):
                pairs.append(dict(case_id=row["case_id"], prompt=row["prompt"],
                                  chosen=chosen["response"], rejected=row["response"],
                                  chosen_sha256=chosen["verifier"]["trace_sha256"],
                                  rejected_sha256=row["verifier"]["trace_sha256"]))
    return {"rewards.jsonl": jsonl(rewards), "dpo.jsonl": jsonl(pairs)}


def packet(rows, blocked, grants, owners, student, license_id):
    """Return a private derivative and a proposed registry, never install grants."""
    _require(rows and sum(r["anchor"] for r in rows) * 10 >= len(rows) * 3, "Anchor floor")
    _require(all(r["teacher"] in ("MoE", "Pro") for r in rows), "Expected MoE or Pro")
    _fields(grants, "licenses sources artifacts")
    _require(isinstance(grants["licenses"], list) and isinstance(grants["artifacts"], dict)
             and isinstance(grants["sources"], dict) and isinstance(owners, dict), "Invalid registry")
    # The proposed registry is copied in full, including dormant sources.
    for source in grants["sources"]:
        _require(owner(owners[_digest(source)]) not in blocked, "Excluded source owner")
    sources = {r["source_sha256"] for r in rows}
    for row in rows:
        _require(owner(owners[row["source_sha256"]]) == owner(row["owner"]), "Owner mismatch")
    teachers = sorted({r["teacher_sha256"] for r in rows})
    data = jsonl(dict(student=student, **row) for row in rows)
    digest = _sha(data)
    _require(digest not in grants["artifacts"], "Existing artifact")
    artifact = dict(kind="model", license=license_id, route=True, parents=teachers,
                    uses={key: ["train"] for key in sorted(sources)})
    registry = dict(grants, artifacts={**grants["artifacts"], digest: artifact})
    provenance = _provenance(registry, digest, set(), set())
    manifest = dict(student=student, sha256=digest, release_approved=False,
                    registry_sha256=_hash(registry), owners_sha256=_hash(owners), **provenance)
    return {"traces.jsonl": data, "grants.json": canonical_json(registry),
            "manifest.json": canonical_json(manifest)}


def calibration(rows, blocked):
    texts, owners = [], set()
    for row in rows:
        _fields(row, "owner split text")
        owners.add(check_split(row, "train", blocked))
        _require(safe(row["text"]), "Unsafe calibration text")
        texts.append(row["text"])
    return ("\n".join(texts) + "\n").encode(), owners


FTYPE = {"BF16": 32, "Q8_0": 7, "Q6_K": 18}


def file_sha(path):
    _require(path.is_file() and not path.is_symlink() and path.stat().st_size, "Missing artifact")
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def model_sha(path, precision):
    """Check declared GGUF precision. llama.cpp validates the actual tensors."""
    _require(path.is_file() and not path.is_symlink(), "Missing model")
    with path.open("rb") as stream:
        def number(fmt):
            return struct.unpack("<" + fmt, stream.read(struct.calcsize("<" + fmt)))[0]

        def skip(kind, count):
            sizes = {0: 1, 1: 1, 2: 2, 3: 2, 4: 4, 5: 4, 6: 4, 7: 1, 10: 8, 11: 8, 12: 8}
            if kind == 8:
                for _ in range(count):
                    stream.seek(number("Q"), 1)
            else:
                _require(kind in sizes, "Invalid GGUF field")
                stream.seek(count * sizes[kind], 1)

        _require(stream.read(4) == b"GGUF" and number("I") in (2, 3) and number("Q"), "Expected GGUF")
        actual = None
        for _ in range(number("Q")):
            length = number("Q")
            _require(0 < length <= 65535, "Invalid GGUF key")
            key, kind = stream.read(length), number("I")
            if key == b"general.file_type":
                _require(kind == 4 and actual is None, "Invalid GGUF precision")
                actual = number("I")
            elif kind == 9:
                skip(number("I"), number("Q"))
            else:
                skip(kind, 1)
        _require(actual == FTYPE[precision] and stream.read(1), "Wrong GGUF precision or empty model")
    return file_sha(path)


def commands(binaries, parent, quant):
    suffix = ".exe" if sys.platform == "win32" else ""
    return [
        [str(binaries / ("llama-imatrix" + suffix)), "-m", str(parent), "-f", "calibration.txt",
         "-o", "imatrix.dat", "--output-format", "dat", "--offline"],
        [str(binaries / ("llama-quantize" + suffix)), "--imatrix", "imatrix.dat", str(parent),
         quant + ".gguf", quant],
    ]


def build_record(args, directory, calibration_text, input_sha):
    _require((directory / "calibration.txt").read_bytes() == calibration_text, "Changed calibration")
    return dict(parent_sha256=model_sha(args.bf16, "BF16"), quant=args.quant,
                candidate_sha256=model_sha(directory / (args.quant + ".gguf"), args.quant),
                imatrix_sha256=file_sha(directory / "imatrix.dat"),
                calibration_sha256=_sha(calibration_text), input_sha256=input_sha,
                release_approved=False)


def dev_gate(report, build, blocked):
    _fields(report, "parent_sha256 candidate_sha256 parent candidate")
    scores = []
    for arm in ("parent", "candidate"):
        _require(report[arm + "_sha256"] == build[arm + "_sha256"], "Wrong dev model")
        cases = {}
        _require(isinstance(report[arm], list) and report[arm], "Empty dev scores")
        for row in report[arm]:
            _fields(row, "case_id owner split correct")
            key = _text(row["case_id"])
            name = check_split(row, "dev", blocked)
            _require(key not in cases and type(row["correct"]) is bool, "Invalid dev result")
            cases[key] = (name, row["correct"])
        scores.append(cases)
    parent, candidate = scores
    _require(parent.keys() == candidate.keys() and all(parent[k][0] == candidate[k][0] for k in parent),
             "Dev case mismatch")
    _require(any(ok for _, ok in parent.values()), "No parent-correct cases")
    _require(all(not ok or candidate[k][1] for k, (_, ok) in parent.items()), "Dev regression")
    return dict(build, dev_sha256=_hash(report), cases=len(parent), parent_correct_losses=0,
                eligible_for_sealed_evaluation=True)


def quantize(args, blocked):
    raw = args.input.read_bytes()
    _require(raw, "Empty calibration")
    text, training = calibration((load(line) for line in raw.splitlines()), blocked)
    input_sha = _sha(raw)
    if args.dev:
        build = build_record(args, args.out, text, input_sha)
        _require((args.out / "build.json").read_bytes() == canonical_json(build), "Changed build")
        return dev_gate(load(args.dev.read_bytes()), build, blocked | training)

    _require(not args.out.exists(), "Use a fresh output directory")
    before = model_sha(args.bf16, "BF16")
    with tempfile.TemporaryDirectory(dir=args.out.parent) as tmp:
        directory = Path(tmp)
        (directory / "calibration.txt").write_bytes(text)
        env = {k: v for k, v in os.environ.items() if not k.upper().startswith("LLAMA_ARG_")}
        for command in commands(args.bin_dir, args.bf16, args.quant):
            subprocess.run(command, cwd=directory, check=True, stdout=sys.stderr, env=env)
            file_sha(directory / "imatrix.dat")
        build = build_record(args, directory, text, input_sha)
        _require(build["parent_sha256"] == before, "Changed BF16")
        _require(file_sha(args.input) == input_sha, "Changed training log")
        (directory / "build.json").write_bytes(canonical_json(build))
        directory.rename(args.out)
    return dict(build, eligible_for_sealed_evaluation=False)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    subs = parser.add_subparsers(dest="action", required=True)
    for action in ("filter", "grpo-pairs", "distill-pack", "quantize-gate"):
        cmd = subs.add_parser(action)
        for name in ("input", "locks", "out"):
            cmd.add_argument("--" + name, type=_local, required=True)
        if action == "grpo-pairs":
            cmd.add_argument("--penalty", type=float, default=-10.0)
        elif action == "distill-pack":
            cmd.add_argument("--student", choices=("Lite", "Fast"), required=True)
            cmd.add_argument("--grants", type=_local, required=True)
            cmd.add_argument("--owners", type=_local, required=True)
            cmd.add_argument("--license", required=True)
        elif action == "quantize-gate":
            cmd.add_argument("--quant", choices=("Q8_0", "Q6_K"), required=True)
            cmd.add_argument("--bf16", type=_local, required=True)
            mode = cmd.add_mutually_exclusive_group(required=True)
            mode.add_argument("--bin-dir", type=_local)
            mode.add_argument("--dev", type=_local)
    args = parser.parse_args(argv)
    try:
        blocked = exclusions(args.locks)
        if args.action == "quantize-gate":
            result = quantize(args, blocked)
        else:
            batches = groups(records(args.input), blocked)
            if args.action == "filter":
                files = {"winners.jsonl": jsonl(winners(batches))}
            elif args.action == "grpo-pairs":
                files = preferences(batches, args.penalty)
            else:
                files = packet(winners(batches), blocked, load(args.grants.read_bytes()),
                               load(args.owners.read_bytes()), args.student, args.license)
            args.out.mkdir()
            for name, data in files.items():
                (args.out / name).write_bytes(data)
            result = {k: _sha(v) for k, v in files.items()}
        print(canonical_json(result).decode())
        return 0
    except (OSError, ValueError, TypeError, KeyError, OverflowError, struct.error,
            subprocess.CalledProcessError) as error:
        print(f"Refused: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
