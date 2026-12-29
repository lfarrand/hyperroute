#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run two segmentations of one external wire antenna offline. See docs/ARCHITECTURE.md."""

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import shutil
import subprocess
import sys


LIMITS = dict(impedance_relative=.05, feed_current_relative=.05, field_relative=.05,
              s11_absolute=.02, peak_gain_db=.5, efficiency_points=2)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def save(path, data):
    path.write_bytes((json.dumps(data, sort_keys=True, allow_nan=False, indent=2) + "\n").encode())


def invoke(command, folder, timeout, data=b""):
    process = subprocess.run(command, input=data, cwd=folder, capture_output=True, timeout=timeout,
                             env=dict(os.environ, LC_ALL="C"))
    if process.returncode:
        raise ValueError(process.stderr.decode(errors="replace").strip() or
                         f"{Path(command[0]).name} exited with {process.returncode}")
    return process.stdout


def audit_response(deck, result, hz):
    # The printed frequency is rounded to five significant figures.
    require(math.isclose(result["frequency_hz"], hz, rel_tol=5e-5), "wrong frequency")
    cards = [line.split() for line in deck.decode("ascii").splitlines()]
    segments = [int(c[2]) for c in cards if c[0] == "GW"]
    feed = next(c for c in cards if c[0] == "EX")
    index = sum(segments[:int(feed[2])-1]) + int(feed[3])
    require(len(result["currents_a"]) == sum(segments) and result["feed_segment"] == index,
            "missing segment currents or wrong feed")
    current = complex(*result["currents_a"][index-1])
    require(abs(current*complex(*result["impedance_ohm"])-1) < .001, "inconsistent 1 V feed")
    rp = next(c for c in cards if c[0] == "RP")
    angles = [(i*int(rp[7]), j*int(rp[8])) for j in range(int(rp[3])) for i in range(int(rp[2]))]
    require([(p["theta_deg"], p["phi_deg"]) for p in result["pattern"]] == angles,
            "incomplete or misordered pattern")
    result["peak_gain_dbi"] = max(p["gain_dbi"] for p in result["pattern"])
    result["s11_db"] = 20*math.log10(abs(complex(*result["s11"]))) if any(result["s11"]) else None


def refinement(a, b):
    def feed(r):
        return complex(*r["currents_a"][r["feed_segment"]-1])

    def fields(p):
        return complex(*p["r_e_theta_v"]), complex(*p["r_e_phi_v"])

    # Normalise to the fine grid peak, so a small change at a null stays small.
    peak = max(math.hypot(abs(t), abs(p)) for t, p in map(fields, b["pattern"]))
    require(peak > 0, "no radiated field")
    error = max(math.hypot(abs(t-u), abs(p-v)) for (t, p), (u, v) in
                zip(map(fields, a["pattern"]), map(fields, b["pattern"])))
    z = complex(*b["impedance_ohm"])
    return dict(impedance_relative=abs(complex(*a["impedance_ohm"])-z)/abs(z),
                feed_current_relative=abs(feed(a)-feed(b))/abs(feed(b)),
                field_relative=error/peak, s11_absolute=abs(complex(*a["s11"])-complex(*b["s11"])),
                peak_gain_db=abs(a["peak_gain_dbi"]-b["peak_gain_dbi"]),
                efficiency_points=abs(a["efficiency_percent"]-b["efficiency_percent"]))


def run(args):
    folder = args.output
    folder.mkdir(parents=True, exist_ok=True)
    require(not any(folder.iterdir()), "need a new or empty output folder")
    report = dict(schema="kr.em3d.wire_mom", schema_version=1, verdict="fail", limits=LIMITS,
                  normalization="1 V peak delta gap, accepted-power gain, rE in V, complex [real, imaginary]")
    try:
        require(args.timeout > 0, "timeout must be positive")
        raw = args.model.read_bytes()
        model = json.loads(raw)
        require(isinstance(model, dict), "expected a wire manifest")
        json.dumps(model, allow_nan=False)
        require(not {"stackup", "substrate", "dielectric", "pcb_traces", "Er"}.intersection(model),
                "unsupported dielectric or PCB fields, use full-wave FDTD/FEM (openEMS or Palace)")
        reference = model.get("reference_ohm", 50)
        require(type(reference) in (int, float) and math.isfinite(reference) and reference > 0,
                "invalid reference impedance")
        report.update(model_sha256=hashlib.sha256(raw).hexdigest(), reference_ohm=reference)
        helper = shutil.which(args.helper)
        require(helper, "build kr_wire_antenna and pass its path with --helper")
        helper = str(Path(helper).resolve())
        decks = {}
        # Validate both meshes before launching a solver or exporting either deck.
        for level in ("coarse", "fine"):
            decks[level] = invoke([helper, level], folder, args.timeout, raw).replace(b"\r\n", b"\n")
        (folder / "model.json").write_bytes(raw)
        for level, deck in decks.items():
            (folder / level).mkdir()
            (folder / level / "model.nec").write_bytes(deck)
        if args.prepare:
            report["verdict"] = "prepared"
            return report
        solver = shutil.which(args.nec2c)
        if not solver:
            report["verdict"] = "unavailable"
            raise ValueError("local nec2c executable unavailable")
        solver = Path(solver).resolve()
        report["solver_sha256"] = hashlib.sha256(solver.read_bytes()).hexdigest()
        for level, deck in decks.items():
            work = folder / level
            invoke([str(solver), "-i", "model.nec", "-o", "model.out"], work, args.timeout)
            output = (work / "model.out").read_bytes()
            result = json.loads(invoke([helper, "parse", str(reference)], work, args.timeout, output))
            audit_response(deck, result, model["frequency_hz"])
            report[level] = result
        delta = refinement(report["coarse"], report["fine"])
        report["delta"] = delta
        failed = [key for key in LIMITS if delta[key] > LIMITS[key]]
        require(not failed, "refinement failed for " + ", ".join(failed))
        re, im = report["fine"]["s11"]
        line = f'# Hz S RI R {reference}\n{model["frequency_hz"]} {re} {im}\n'
        (folder / "antenna.s1p").write_bytes(line.encode("ascii"))
        report["verdict"] = "pass"
    except (ValueError, ArithmeticError, OSError, subprocess.TimeoutExpired) as error:
        report["diagnostic"] = str(error)
    finally:
        save(folder / "run.json", report)
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("model", type=Path)
    parser.add_argument("output", type=Path, help="New or empty run folder")
    parser.add_argument("--em-solver", choices=["wire-mom"], default="wire-mom")
    parser.add_argument("--helper", default="kr_wire_antenna")
    parser.add_argument("--nec2c", default="nec2c")
    parser.add_argument("--timeout", type=int, default=120, help="Seconds per process")
    parser.add_argument("--prepare", action="store_true", help="Only validate and export both decks")
    args = parser.parse_args(argv)
    try:
        report = run(args)
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(json.dumps(report, sort_keys=True, allow_nan=False))
    return 0 if report["verdict"] in ("pass", "prepared") else 2


if __name__ == "__main__":
    sys.exit(main())
