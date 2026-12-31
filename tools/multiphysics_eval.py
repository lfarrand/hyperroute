#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Grade offline solver exports. Each JSONL row is a Benchmark from physics_eval_harness.hpp.
Encode reference as A/B/C in each probe, scale as linear/amplitude_db/power_db,
and sample as [real, imaginary]. Include provenance.engine_sha, mesh_sha,
assumptions and missing. spec_sha is computed from all frozen inputs.

Run the offline examples with the published thermal and NAFEMS exports.
  multiphysics_eval.py --suite --jsonl results.jsonl --markdown results.md
Use domain EM, thermal, mechanics, moisture, magnetics or acoustics.
Use point or nodal_max with zero extent. Give radius and ring in m and volume in m^3.

For Class B, register id, source, scale, reference and tolerance before the run.
You can include domain and resonance. Omit observed_hz. Keep locks.jsonl under review.
  multiphysics_eval.py specs.jsonl --register --jsonl locks.jsonl
  multiphysics_eval.py runs.jsonl --locks locks.jsonl --jsonl first.jsonl
  multiphysics_eval.py runs.jsonl --check-tier-slip first.jsonl --markdown report.md

Keep ledger_sha256 in a separate reviewed file. Pass its value with
--expect-sha256 to check the baseline or, without a baseline, the locks.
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


DOMAINS = ("EM", "thermal", "mechanics", "moisture", "magnetics", "acoustics")
LOCAL = ("point", "nodal_max")
ROOT = Path(__file__).resolve().parents[1]
THERMAL_EXPORT = ROOT / "bench/sweeps/2026-12-20_item155-thermal-validation/results.json"
THERMAL_BOARDS = {name: ROOT / "tests/fixtures/thermal_validation/boards" / (name + ".json")
                  for name in ("eveloy_so8_jesd51_3_1s0p", "eveloy_so8_jesd51_7_2s2p")}


def sha256(obj):
    return hashlib.sha256(canonical(obj).encode()).hexdigest()


def tolerance_lock(name, spec_sha, tolerance):
    prefix = f"{name}\n{spec_sha}\n".encode()
    return hashlib.sha256(prefix + struct.pack(">d", tolerance)).hexdigest()


def linear(field, scale):
    probe = field["probe"]
    kind = probe["support"]
    extent = number(probe["extent"])
    require(kind in (*LOCAL, "ring", "radius", "volume") and
            (extent == 0 if kind in LOCAL else extent > 0), "invalid support")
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
    if "domain" in row:
        require(row["domain"] in DOMAINS, "invalid physics domain")
        frozen["domain"] = row["domain"]
    require(row.get("tolerance") is not None, "missing tolerance")
    tolerance = number(row["tolerance"])
    require(tolerance > 0, "nonpositive tolerance")
    if "resonance" in row:
        pole = row["resonance"]
        keys = ("reference_hz", "linewidth_hz", "spacing_hz")
        frozen["resonance"] = {k: number(pole[k]) for k in keys}
        require(not blind or set(pole) == set(keys), "observed pole in registration")
    if blind:
        require(group == "B" and set(row) == set(frozen) | {"tolerance"}, "expected blind Class B")
        require(set(ref) == {"probe", "sample", "sample_hz"} and
                set(ref["probe"]) == {"reference", "location", "excitation", "support", "extent",
                                      "metallic_corner", "low_hz", "high_hz"}, "unexpected reference data")
    sha = sha256(frozen)
    return dict(id=name, reference_class=group, spec_sha=sha,
                tolerance_sha=tolerance_lock(name, sha, tolerance), tolerance=tolerance)


def richardson(h):
    a, b, c, r = (number(h[k]) for k in ("coarse", "medium", "fine", "ratio"))
    if r > 1 and b != c:
        factor = (a - b) / (b - c)
        if math.isfinite(factor) and factor > 1:
            uncertainty = abs(b - c) / (factor - 1)
            if math.isfinite(uncertainty):
                return dict(order=math.log(factor) / math.log(r), uncertainty=uncertainty)
    return None


def evaluate(row, locks):
    score = registration(row)
    notes = []
    ref, obs = row["reference"], row["observed"]
    expected, actual = (linear(field, row["scale"]) for field in (ref, obs))
    residual = actual - expected
    error = number(abs(residual) / abs(expected))
    score["residual"] = [residual.real, residual.imag]
    if "domain" in row:
        score["domain"] = row["domain"]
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
        if (any(lock.get(k) != score[k] for k in ("id", "reference_class", "spec_sha",
                                                   "tolerance", "tolerance_sha"))
                or "tolerance_lock_mismatch" in lock.get("diagnostics", [])
                or row.get("tolerance_sha", score["tolerance_sha"]) != score["tolerance_sha"]):
            notes.append("tolerance_lock_mismatch")
    mismatch = ref["probe"] != obs["probe"] or ref["sample_hz"] != obs["sample_hz"]
    singular = any(q["metallic_corner"] and q["support"] in LOCAL for q in (ref["probe"], obs["probe"]))
    if mismatch:
        notes.append("probe_mismatch")
    if singular:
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

        def covered(field, centre):
            probe = field["probe"]
            return probe["low_hz"] <= centre - width / 2 and centre + width / 2 <= probe["high_hz"]

        if not (0 < step <= width / 2 and covered(ref, f) and covered(obs, g)):
            notes.append("unresolved_linewidth")
        if fraction is not None and fraction > score["tolerance"]:
            notes.append("resonance_shift")
    if "refinement" in row:
        score["convergence"] = None if mismatch or singular else richardson(row["refinement"])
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


def ledger_sha256(rows):
    # Each row carries the same digest. A surviving row detects a deletion.
    return sha256([{k: v for k, v in rows[name].items() if k != "ledger_sha256"}
                   for name in sorted(rows)])


def verify_ledger(rows, expected=None):
    # Old scorecards have no seal, residual or miss history.
    if expected is not None or any({"ledger_sha256", "misses", "residual"} & row.keys()
                                   for row in rows.values()):
        actual = ledger_sha256(rows)
        require(rows and (expected is None or digest(expected) == actual)
                and all(row.get("ledger_sha256") == actual for row in rows.values()),
                "ledger SHA-256 mismatch")


def preserve_misses(score, previous):
    # Keep the original fields and provenance. Do not nest prior ledgers.
    if score["reference_class"] != "B":
        return
    history = list(previous.get("misses", []))
    for run in (previous, score):
        if run.get("passed") is False:
            miss = {k: run[k] for k in ("inputs", "raw_error", "band", "diagnostics")}
            if miss not in history:
                history.append(miss)
    score["misses"] = history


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
    lines = ["Bands (relative error)  1 ≤ 0.1%, 2 ≤ 1%, 3 ≤ 10%, 4 > 10%.", "",
             "| Benchmark | Domain | Class | Raw error | Band | Shift (Hz) | Linewidth fraction | "
             "Order | Uncertainty | Recorded misses | Verdict |",
             "|---|---|---|---:|---:|---:|---:|---:|---:|---:|---|"]
    for row in rows:
        name = row["id"].replace("|", r"\|")
        verdict = ", ".join(row["diagnostics"]) or "pass"
        h = row.get("convergence") or {}
        lines.append(f"| {name} | {row.get('domain', '-')} | {row['reference_class']} | {row['raw_error']:.9g} | "
                     f"{row['band']} | {row.get('displacement_hz', '-')} | "
                     f"{row.get('linewidth_fraction', '-')} | {h.get('order', '-')} | "
                     f"{h.get('uncertainty', '-')} | {len(row.get('misses', []))} | {verdict} |")
    return "\n".join(lines) + "\n"


def suite():
    """Run normalized checks and replay archived exports. No network or solver install is necessary."""
    rows, locks = {}, {}
    engine = hashlib.sha256(Path(__file__).read_bytes()).hexdigest()

    def add(name, domain, group, source, location, excitation, expected, observed, tolerance,
            *, support="point", extent=0, corner=False, hz=0, window=None, mesh="scalar"):
        low, high = window or (hz, hz)
        probe = dict(reference=group, location=location, excitation=excitation, support=support,
                     extent=extent, metallic_corner=corner, low_hz=low, high_hz=high)

        def field(value):
            return dict(probe=probe.copy(), sample=[value.real, value.imag], sample_hz=hz)

        provenance = dict(engine_sha=engine, mesh_sha=sha256(mesh), assumptions=[mesh], missing=[])
        row = dict(id=name, domain=domain, source=source, scale="linear", tolerance=tolerance,
                   reference=field(expected), observed=field(observed), provenance=provenance)
        rows[name] = row
        return row

    # Integrate the field over a fixed volume. Halve the cell width twice.
    def average(name, domain, source, excitation, exact, integrand, *,
                location="unit cube", volume=1, corner=False, hz=0):
        def midpoint(n):
            return math.fsum(integrand((i + 0.5) / n) for i in range(n)) / n

        row = add(name, domain, "A", source, location,
                  excitation, exact, midpoint(32), 0.02, support="volume", extent=volume,
                  corner=corner, hz=hz, mesh="8, 16 and 32 equal midpoint cells")
        row["refinement"] = dict(coarse=midpoint(8), medium=midpoint(16),
                                 fine=row["observed"]["sample"][0], ratio=2)

    average("wedge", "EM", "Conducting wedge, exterior angle 3 pi/2", "E = r^(-1/3)",
            6 / 5, lambda r: 2 * r**(2 / 3), location="unit sector",
            volume=3 * math.pi / 4, corner=True)
    # Even exact agreement at the nearest node cannot bound the corner peak.
    peak = add("wedge-peak", "EM", "A", "Conducting wedge, first node at r = h",
               "corner", "E = r^(-1/3)", 32**(1 / 3), 32**(1 / 3), 0.02,
               support="nodal_max", corner=True, mesh="8, 16 and 32 radial cells")
    peak["refinement"] = dict(coarse=2, medium=16**(1 / 3), fine=32**(1 / 3), ratio=2)
    average("slab", "thermal", "Steady slab with both faces at zero", "Unit generation and conductivity",
            1 / 12, lambda x: x * (1 - x) / 2)
    average("beam", "mechanics", "Euler-Bernoulli cantilever, unit EI", "Unit tip force",
            1 / 8, lambda x: x * x * (3 - x) / 6)
    average("diffusion", "moisture", "Semi-infinite Fick solution at Dt = 1/4", "Unit surface step",
            math.erfc(1) + (1 - math.exp(-1)) / math.sqrt(math.pi), math.erfc)
    # H = 1/r. Average H squared with the cylindrical volume weight.
    average("wire", "magnetics", "Infinite wire, mean squared H", "2 pi A DC",
            2 * math.log(2) / 3, lambda x: 2 / (3 * (1 + x)),
            location="annulus from 1 to 2 m, height 1 m", volume=3 * math.pi)
    average("wave", "acoustics", "Plane wave, speed 340 m/s", "Unit pressure at x = 0",
            2 / math.pi, lambda x: math.cos(math.pi * x / 2), hz=85)

    # Compare the modal solution of the slab with a finite difference solve.
    # The odd sine modes of the unit source give a mean of 8/(n*pi)^4 per mode.
    modal = math.fsum(8 / (n * math.pi)**4 for n in range(1, 128, 2))
    n = 32
    # Solve -T'' = 1 with zero end values by forward and backward substitution.
    rhs = [0.0] + [1 / n**2] * (n - 1) + [0.0]
    for i in range(1, n):
        rhs[i] += rhs[i - 1] * (i - 1) / i
    for i in range(n - 1, 0, -1):
        rhs[i] = (rhs[i] + rhs[i + 1]) * i / (i + 1)
    add("slab-parity", "thermal", "C", "Sine expansion vs central differences",
        "unit cube", "Unit generation and conductivity", modal, math.fsum(rhs) / n, 0.01,
        support="volume", extent=1, mesh="64 odd modes and 32 intervals")

    f, shifted, width = 1000, 1000.0009, 0.1
    current = 1 / complex(1, (f - shifted**2 / f) / width)
    rlc = add("rlc", "EM", "A", "Series RLC, R = 1 ohm", "resistor", "1 V", 1, current,
              0.01, hz=f, window=(990, 1010))
    rlc["resonance"] = dict(reference_hz=f, observed_hz=shifted, linewidth_hz=width, spacing_hz=0.001)

    # Export from test_phase_dc_mech_moisture_gasket.cpp at cc7cdce8.
    # Evaluate corner(ellipse(n, n/4, 0, true), 0, 1) for each mesh.
    le1 = add("le1", "mechanics", "A", "NAFEMS TNSB LE1, stress yy in MPa",
              "D", "10 MPa normal traction", 92.7, 92.63024231167219, 0.001,
              mesh="Quadratic ellipse 24x6, 48x12, 96x24, export at cc7cdce8")
    le1["refinement"] = dict(coarse=91.40650368519269, medium=92.45231132838595,
                             fine=le1["observed"]["sample"][0], ratio=2)
    le1["provenance"]["engine_sha"] = "458bda665457c5f0ab8920e4409a6761f803c07e51c2fa50209fcb1578798b1e"

    # These published measurements exercise registration replay. The original
    # run predates this harness. It cannot establish a new blind prediction.
    cases = {c["id"]: c for c in json.loads(THERMAL_EXPORT.read_text(encoding="utf-8"))["cases"]}
    for board, board_file in THERMAL_BOARDS.items():
        case = cases[board]
        probe, = case["probes"]
        require(case["category"] == "measured_validation" and case["converged"] and
                probe["ref"] == "U1" and probe["quantity"] == "junction_temp_c",
                "invalid thermal export")
        row = add(board, "thermal", "B", "Eveloy (2003), Table 3.19, p. 86", "U1 junction rise (K)",
                  "0.5 W in still air at 20 C", probe["measured_rise_k"], probe["predicted_rise_k"],
                  0.1, mesh="Item 155 replay at adc69b76, 1 mm cells. No part limit claim.")
        row["provenance"].update(
            engine_sha="6bd907b7924d91c20c64a61b3f8905d2cb13198dee84c8b49db47ae7147ecefa",
            mesh_sha=hashlib.sha256(board_file.read_bytes()).hexdigest())
        locks[board] = registration({k: v for k, v in row.items() if k not in ("observed", "provenance")},
                                    blind=True)
    require(ledger_sha256(locks) == "f238822778f0c8465d76449ae70b67765de1eb4288d7971a57df70b969deb5ab",
            "changed thermal registrations")
    return rows, locks


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("input", type=Path, nargs="?")
    parser.add_argument("--suite", action="store_true")
    parser.add_argument("--expect-sha256")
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
        if args.suite:
            paths.extend(p.resolve() for p in (THERMAL_EXPORT, *THERMAL_BOARDS.values(), Path(__file__)))
        require(len(set(paths)) == len(paths), "inputs and outputs must be distinct")
        existing = [p for p in paths if p.exists()]
        require(not any(p.samefile(q) for i, p in enumerate(existing) for q in existing[:i]),
                "input and output share a file")
        require(args.suite != bool(args.input), "choose an input or --suite")
        old, locks = read(args.check_tier_slip), read(args.locks)
        verify_ledger(old, args.expect_sha256 if old else None)
        verify_ledger(locks, None if old else args.expect_sha256)
        if args.suite:
            require(not (args.register or locks), "the suite has fixed registrations")
            rows, locks = suite()
        else:
            rows = read(args.input)
        require(not args.register or not (old or locks or args.markdown), "incompatible registration options")

        def run(name):
            if args.register:
                return registration(rows[name], blind=True)
            return evaluate(rows[name], locks or old)

        with ThreadPoolExecutor(max_workers=args.threads) as pool:
            scores = {row["id"]: row for row in pool.map(run, sorted(rows))}
        slips = [] if args.register else list(regressions(scores, old, locks))
        if not args.register:
            for name, score in scores.items():
                preserve_misses(score, old.get(name, locks.get(name, {})))
        seal = ledger_sha256(scores)
        for score in scores.values():
            score["ledger_sha256"] = seal
        report = "".join(canonical(s) + "\n" for s in scores.values())
        if args.jsonl:
            with args.jsonl.open("x" if args.register else "w", encoding="utf-8", newline="\n") as out:
                out.write(report)
        else:
            sys.stdout.write(report)
        if args.markdown:
            args.markdown.write_bytes((markdown(scores.values()) + f"\nLedger SHA-256 `{seal}`\n").encode())
        for slip in slips:
            print(slip, file=sys.stderr)
        return 2 if slips else 0
    except (ValueError, KeyError, TypeError, OSError, OverflowError) as error:
        print(f"multiphysics_eval: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
