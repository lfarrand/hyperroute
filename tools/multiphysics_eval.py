#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Grade offline solver exports. Each JSONL row is a Benchmark from physics_eval_harness.hpp.
Encode reference as A/B/C in each probe, scale as linear/amplitude_db/power_db,
and sample as [real, imaginary]. Include provenance.engine_sha, mesh_sha,
assumptions and missing. spec_sha is computed from all frozen inputs.

Before observing Class B, supply only id, source, scale, reference, tolerance
and optional resonance (without observed_hz). Keep locks.jsonl under review.
  multiphysics_eval.py specs.jsonl --register --jsonl locks.jsonl
  multiphysics_eval.py runs.jsonl --locks locks.jsonl --jsonl first.jsonl
  multiphysics_eval.py runs.jsonl --check-tier-slip first.jsonl --markdown report.md

Prior scorecards also serve as locks. Exit 2 on invalid input, changed locks,
omissions, new failures or worse bands. Ordinary misses stay in the scorecard.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import struct
import sys
from concurrent.futures import ThreadPoolExecutor


def require(condition, message):
    if not condition:
        raise ValueError(message)


def number(x):
    require(type(x) in (float, int) and math.isfinite(x), "expected finite number")
    return float(x)


def label(x):
    require(isinstance(x, str) and x.strip() and "\n" not in x and "\r" not in x, "invalid label")
    return x


def digest(s):
    require(len(label(s)) == 64 and all(c in "0123456789abcdef" for c in s), "invalid SHA-256")
    return s


def canonical(obj):
    return json.dumps(obj, sort_keys=True, separators=(",", ":"), allow_nan=False)


def tolerance_lock(name, spec_sha, tolerance):
    prefix = f"{name}\n{spec_sha}\n".encode()
    return hashlib.sha256(prefix + struct.pack(">d", tolerance)).hexdigest()


def linear(field, scale):
    probe = field["probe"]
    kind = probe["support"]
    extent = number(probe["extent"])
    require(kind in ("point", "ring", "radius", "volume") and
            (extent == 0 if kind == "point" else extent > 0), "invalid support")
    require(probe["reference"] in ("A", "B", "C") and
            type(probe["metallic_corner"]) is bool, "invalid class or corner")
    label(probe["excitation"])
    label(probe["location"])
    require(0 <= number(probe["low_hz"]) <= number(field["sample_hz"]) <=
            number(probe["high_hz"]), "invalid window")
    require(isinstance(field["sample"], list), "expected complex pair")
    re, im = map(number, field["sample"])
    if scale == "linear":
        return complex(re, im)
    require(scale in ("amplitude_db", "power_db") and im == 0, "invalid dB sample")
    result = 10 ** (re / (10 if scale == "power_db" else 20))
    require(result > 0, "dB underflow")
    return result


def registration(row, blind=False):
    frozen = {key: row[key] for key in ("id", "source", "scale", "reference")}
    name = label(row["id"])
    label(row["source"])
    ref = row["reference"]
    require(number(abs(linear(ref, row["scale"]))) > 0, "zero relative reference")
    group = ref["probe"]["reference"]
    tolerance = number(row["tolerance"])
    require(tolerance > 0, "nonpositive tolerance")
    if "resonance" in row:
        pole = row["resonance"]
        keys = ("reference_hz", "linewidth_hz", "spacing_hz")
        frozen["resonance"] = {k: number(pole[k]) for k in keys}
        require(not blind or set(pole) == set(keys), "observed pole in registration")
    if blind:
        require(group == "B" and set(row) == set(frozen) | {"tolerance"}, "expected blind Class B")
    sha = hashlib.sha256(canonical(frozen).encode()).hexdigest()
    return dict(id=name, reference_class=group, spec_sha=sha,
                tolerance_sha=tolerance_lock(name, sha, tolerance), tolerance=tolerance)


def richardson(h):
    a, b, c, r = (number(h[k]) for k in ("coarse", "medium", "fine", "ratio"))
    if r > 1 and b != c:
        factor = (a - b) / (b - c)
        if math.isfinite(factor) and factor > 1:
            return dict(order=math.log(factor) / math.log(r), uncertainty=abs(b - c) / (factor - 1))
    return None


def evaluate(row, locks):
    score = registration(row)
    notes = []
    ref, obs = row["reference"], row["observed"]
    expected, actual = (linear(field, row["scale"]) for field in (ref, obs))
    error = number(abs(actual - expected) / abs(expected))
    score.update(raw_error=error, band=1 + sum(error > x for x in (0.001, 0.01, 0.1)))
    p = row["provenance"]
    for key in ("engine_sha", "mesh_sha"):
        digest(p[key])
    for key in ("assumptions", "missing"):
        require(isinstance(p[key], list) and all(label(s) for s in p[key]), "invalid ledger")
    require(p.get("spec_sha", score["spec_sha"]) == score["spec_sha"], "wrong spec_sha")
    score["provenance"] = dict(p, spec_sha=score["spec_sha"])
    if score["reference_class"] == "B":
        lock = locks.get(score["id"], {})
        if (lock.get("reference_class") != "B" or lock.get("tolerance_sha") != score["tolerance_sha"]
                or row.get("tolerance_sha", score["tolerance_sha"]) != score["tolerance_sha"]):
            notes.append("tolerance_lock_mismatch")
    if ref["probe"] != obs["probe"] or ref["sample_hz"] != obs["sample_hz"]:
        notes.append("probe_mismatch")
    if any(q["metallic_corner"] and q["support"] == "point" for q in (ref["probe"], obs["probe"])):
        notes.append("singular_point")
    if p["missing"]:
        notes.append("missing_inputs")
    if "resonance" in row:
        pole = row["resonance"]
        f, g, width, step = (number(pole[k]) for k in
                             ("reference_hz", "observed_hz", "linewidth_hz", "spacing_hz"))
        score["displacement_hz"] = abs(f - g)
        fraction = abs(f - g) / width if width > 0 else None
        score["linewidth_fraction"] = fraction
        probe = ref["probe"]
        if not (0 < step <= width / 2 and probe["low_hz"] <= min(f, g) - width / 2
                and max(f, g) + width / 2 <= probe["high_hz"]):
            notes.append("unresolved_linewidth")
        if fraction is not None and fraction > score["tolerance"]:
            notes.append("resonance_shift")
    if "refinement" in row:
        score["convergence"] = richardson(row["refinement"])
        if score["convergence"] is None:
            notes.append("unresolved_refinement")
    if error > score["tolerance"]:
        notes.append("outside_tolerance")
    return dict(score, passed=not notes, diagnostics=notes, inputs=row)


def unique(pairs):
    result = {}
    for key, value in pairs:
        require(key not in result, f"duplicate key {key}")
        result[key] = value
    return result


def read(path):
    if path is None:
        return {}
    rows = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        item = json.loads(line, object_pairs_hook=unique)
        name = label(item["id"])
        require(name not in rows, f"duplicate benchmark {name}")
        rows[name] = item
    require(rows, "empty suite")
    return rows


def regressions(current, baseline, locks):
    for name in sorted(set(baseline) | set(locks)):
        if name not in current:
            yield f"{name} deleted"
            continue
        row = current[name]
        for old in (baseline.get(name), locks.get(name)):
            if old and old["reference_class"] == "B":
                previous = tolerance_lock(name, digest(old["spec_sha"]), number(old["tolerance"]))
                if (row["reference_class"] != "B" or
                        previous != old["tolerance_sha"] or previous != row["tolerance_sha"]):
                    yield f"{name} changed Class B registration"
                    break
        if name in baseline:
            before = baseline[name]
            require(type(before["band"]) is int and 1 <= before["band"] <= 4 and
                    type(before["passed"]) is bool, "invalid baseline")
            if before["spec_sha"] != row["spec_sha"]:
                yield f"{name} changed comparison inputs"
            if row["band"] > before["band"] or (before["passed"] and not row["passed"]):
                yield f"{name} tier slip"
    for name, row in current.items():
        if "tolerance_lock_mismatch" in row["diagnostics"]:
            yield f"{name} missing or changed lock"


def markdown(rows):
    lines = ["| Benchmark | Class | Raw error | Band | Shift (Hz) | Linewidth fraction | Verdict |",
             "|---|---|---:|---:|---:|---:|---|"]
    for row in rows:
        name = row["id"].replace("|", r"\|")
        verdict = ", ".join(row["diagnostics"]) or "pass"
        lines.append(f"| {name} | {row['reference_class']} | {row['raw_error']:.9g} | "
                     f"{row['band']} | {row.get('displacement_hz', '-')} | "
                     f"{row.get('linewidth_fraction', '-')} | {verdict} |")
    return "\n".join(lines) + "\n"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("input", type=Path)
    parser.add_argument("--register", action="store_true")
    parser.add_argument("--locks", type=Path)
    parser.add_argument("--check-tier-slip", type=Path)
    parser.add_argument("--jsonl", type=Path)
    parser.add_argument("--markdown", type=Path)
    parser.add_argument("--threads", type=int, default=1)
    args = parser.parse_args(argv)
    try:
        paths = [p.resolve() for p in (args.input, args.locks, args.check_tier_slip,
                                      args.jsonl, args.markdown) if p]
        require(len(set(paths)) == len(paths), "inputs and outputs must be distinct")
        existing = [p for p in paths if p.exists()]
        require(not any(p.samefile(q) for i, p in enumerate(existing) for q in existing[:i]),
                "input and output share a file")
        rows = read(args.input)
        old, locks = read(args.check_tier_slip), read(args.locks)
        require(not args.register or not (old or locks or args.markdown), "incompatible registration options")

        def run(name):
            if args.register:
                return registration(rows[name], blind=True)
            return evaluate(rows[name], locks or old)

        with ThreadPoolExecutor(max_workers=args.threads) as pool:
            scores = {row["id"]: row for row in pool.map(run, sorted(rows))}
        slips = [] if args.register else list(regressions(scores, old, locks))
        report = "".join(canonical(s) + "\n" for s in scores.values())
        if args.jsonl:
            with args.jsonl.open("x" if args.register else "w", encoding="utf-8", newline="\n") as out:
                out.write(report)
        else:
            sys.stdout.write(report)
        if args.markdown:
            args.markdown.write_bytes(markdown(scores.values()).encode())
        for slip in slips:
            print(slip, file=sys.stderr)
        return 2 if slips else 0
    except (ValueError, KeyError, TypeError, OSError, OverflowError) as error:
        print(f"multiphysics_eval: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
