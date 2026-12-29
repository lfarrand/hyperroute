#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the analytical references, replay the Antmicro coupon and test phase A offline."""

import argparse
from bisect import bisect_left
import cmath
import csv
import hashlib
import html
import importlib.util
import json
import math
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

import kicad_noswig

ROOT = Path(__file__).resolve().parents[1]
FIXTURES = ROOT / "tests/fixtures/em3d_validation"
BOARD = ROOT / "bench/corpus/power/hw/c1/moteus_c1.kicad_pcb"
# Pin the reviewed sources, licences, file hashes, comparison limits and uncertainty fields
# together. A replacement CSV or deck cannot supply its own new credentials.
MANIFEST_SHA256 = "ebb9dd27d662dbd3906bf1986e74e80819edc0ae952c941aab841c37fa27993b"


def checked(data, digest, name):
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"Unverified fixture or provenance: {name}")
    return data


def load_fixtures(folder=FIXTURES):
    raw = (folder / "manifest.json").read_bytes()
    manifest = json.loads(checked(raw, MANIFEST_SHA256, "manifest.json"))
    files = {}
    for name, record in manifest["fixtures"].items():
        if (set(record) != {"tier", "source", "license", "sha256"} or record["license"] != "Apache-2.0"
                or record["tier"] not in (1, 2, 3) or not record["source"]):
            raise ValueError(f"Invalid fixture provenance: {name}")
        path = BOARD if name == BOARD.name else folder / name
        files[name] = checked(path.read_bytes(), record["sha256"], name)
    return manifest, files


def analytical(spec):
    line = spec["microstrip"]
    ref = spec["reference_ohm"]
    # Wide, zero-thickness microstrip. Convert the lossless line ABCD matrix to S21.
    u = line["width_mm"] / line["height_mm"]
    er = line["relative_permittivity"]
    eff = (er + 1 + (er - 1) / math.sqrt(1 + 12 / u)) / 2
    z0 = 120 * math.pi / (math.sqrt(eff) * (u + 1.393 + 0.667 * math.log(u + 1.444)))
    delay = 0.001 * line["length_mm"] * math.sqrt(eff) / 299792458
    errors = {"z0_ohm": abs(z0 - ref), "phase_deg": 0, "line_s21": 0,
              "rlc_s11": 0, "rlc_s21": 0, "passivity_excess": 0}
    for row in line["samples"]:
        angle = math.tau * row["hz"] * delay
        s21 = 2 / (2 * math.cos(angle) + 1j * math.sin(angle) * (z0 / ref + ref / z0))
        errors["phase_deg"] = max(errors["phase_deg"], abs(math.degrees(cmath.phase(s21)) - row["phase_deg"]))
        errors["line_s21"] = max(errors["line_s21"], abs(s21 - complex(*row["s21"])))

    rlc = spec["series_rlc"]
    for row in rlc["samples"]:
        omega = math.tau * row["hz"]
        z = complex(rlc["r_ohm"], omega * rlc["l_h"] - 1 / (omega * rlc["c_f"]))
        s11, s21 = z / (2 * ref + z), 2 * ref / (2 * ref + z)
        errors["rlc_s11"] = max(errors["rlc_s11"], abs(s11 - complex(*row["s11"])))
        errors["rlc_s21"] = max(errors["rlc_s21"], abs(s21 - complex(*row["s21"])))
        # For this symmetric two-port the singular values are |S11 +/- S21|.
        excess = max(abs(s11 + s21), abs(s11 - s21)) - 1
        errors["passivity_excess"] = max(errors["passivity_excess"], excess)
    limits = spec["absolute_limits"]
    passed = all(value <= limits[key] for key, value in errors.items())
    return {"status": "pass" if passed else "fail", "max_absolute_error": errors,
            "absolute_limits": limits, "z0_ohm": z0, "delay_s": delay}


def coupon(sim, vna, metadata):
    """Compare only the published S11 magnitude. Unknown launch delay affects phase."""
    bands = {"simulated_uncertainty", "laboratory_measurement_uncertainty"}
    if (set(metadata) != {"name", "calibration", "de_embedding"} | bands
            or any(set(metadata[k]) != {"s11_absolute", "reason"} for k in bands)):
        raise ValueError("Keep the simulation and laboratory uncertainty fields separate")
    frequencies, magnitude = [], []
    for row in csv.DictReader(sim.decode("ascii").splitlines(), skipinitialspace=True):
        frequencies.append(float(row["Frequency [Hz]"]))
        magnitude.append(float(row["|S00| [-]"]))
    residuals = []
    for row in csv.DictReader(vna.decode("ascii").splitlines()):
        hz = float(row["Freq (MHz)"]) * 1e6
        if not frequencies[0] <= hz <= frequencies[-1]:
            continue
        i = max(1, bisect_left(frequencies, hz))
        t = (hz - frequencies[i - 1]) / (frequencies[i] - frequencies[i - 1])
        predicted = (1 - t) * magnitude[i - 1] + t * magnitude[i]
        measured = math.hypot(float(row["re(S11)"]), float(row["im(S11)"]))
        residuals.append((hz, predicted - measured))
    if not residuals:
        raise ValueError("No common coupon frequencies")
    rms = math.sqrt(math.fsum(d * d for _, d in residuals) / len(residuals))
    peak_hz, peak = max(residuals, key=lambda pair: abs(pair[1]))
    return {**metadata, "status": "compared", "samples": len(residuals),
            "range_hz": [residuals[0][0], residuals[-1][0]],
            "s11_magnitude_difference": {"rms": rms, "max_absolute": abs(peak), "worst_hz": peak_hz}}


def run_local(args, directory):
    proc = subprocess.run(args, cwd=directory, capture_output=True, text=True, errors="replace",
                          timeout=60, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if proc.returncode:
        raise ValueError(f"{args[0]} exited with {proc.returncode}: {proc.stderr or proc.stdout}")
    return proc.stdout


def cutout(router, files, spec):
    if not router:
        return {"status": "skipped", "reason": "Set KR_ROUTER to export the phase A cutout."}
    # The exporter rejects copper graphics anywhere on the board. All seven net-tie
    # polygons on this exact revision lie to the left of the clip. Keep every pad and fill.
    text = files[BOARD.name].decode("utf-8")
    board, = kicad_noswig.parse_sexpr(text)
    for footprint in reversed(board.find_all("footprint")):
        for poly in reversed(footprint.find_all("fp_poly")):
            if poly.find("layer").atom(1).endswith(".Cu"):
                text = text[:poly.start] + text[poly.end:]
    prepared = checked(text.encode(), spec["prepared_board_sha256"], "phase A export input")
    with tempfile.TemporaryDirectory() as work:
        path = Path(work)
        (path / "c1.kicad_pcb").write_bytes(prepared)
        (path / "request.json").write_bytes(files["phase_a.json"])
        run_local([router, "--pcb-in", "c1.kicad_pcb", "--em-cutout", "request.json",
                   "--report", "cutout.json"], work)
        data = json.loads((path / "cutout.json").read_bytes())
    request = json.loads(files["phase_a.json"])
    if (data["board_sha256"] != spec["prepared_board_sha256"] or data["schema"] != "kr.em3d.cutout"
            or data["schema_version"] != 1 or data["clip_nm"] != request["box_nm"]
            or data["request"]["ports"] != request["ports"] or len(data["included"]) != spec["included_records"]):
        raise ValueError("Wrong phase A cutout")
    return {"status": "exported", "clip_nm": data["clip_nm"], "included": len(data["included"]),
            "board_sha256": data["board_sha256"], "request_sha256": data["request_sha256"]}


def spice_peak(exe, deck, damping, step_ps):
    with tempfile.TemporaryDirectory() as work:
        circuit = deck.replace("@DAMPING@", str(damping)).replace("@STEP@", f"{step_ps}p")
        (Path(work) / "bridge.cir").write_text(circuit, encoding="ascii")
        log = run_local([exe, "-n", "-b", "bridge.cir"], work)
    peaks = []
    for name in ("high_peak", "low_peak"):
        match = re.search(rf"^{name}\s*=\s*(\S+)", log, re.MULTILINE)
        if not match or not math.isfinite(float(match[1])):
            raise ValueError(f"Missing or invalid {name}: {log}")
        peaks.append(float(match[1]))
    return max(peaks)


def switching(exe, deck, spec):
    result = {"board": spec["board"], "model": "Reconstructed half bridge with assumed loop inductance",
              "laboratory_measurement_uncertainty": None, "hardware_measurement": "none",
              "simulated_uncertainty": None}
    if not exe:
        return {**result, "status": "skipped", "reason": "ngspice unavailable"}
    coarse, fine = [[spice_peak(exe, deck, r, step) for r in (0.3, 3)] for step in (50, 25)]
    delta = max(abs(a - b) for a, b in zip(coarse, fine))
    drop = fine[0] - fine[1]
    agrees = drop > 0 and abs(drop - spec["reference_drop_v"]) <= spec["model_tolerance_v"]
    result.update(status="pass" if agrees and delta <= spec["max_step_delta_v"] else "fail",
                  damping_ohm=[0.3, 3], peak_50ps_v=coarse, peak_25ps_v=fine, drop_v=drop,
                  reference_drop_v=spec["reference_drop_v"], model_tolerance_v=spec["model_tolerance_v"],
                  solver_error={"max_step_delta_v": delta, "limit_v": spec["max_step_delta_v"]},
                  simulated_uncertainty={"damping_sweep_peak_v": sorted(fine)})
    return result


def ngspice():
    return shutil.which("ngspice_con") or shutil.which("ngspice")


def field_tools():
    # Replay requires no installation. Discovery alone does not count as a fresh solve.
    return {name: "available" if shutil.which(name) or importlib.util.find_spec(name) else "unavailable"
            for name in ("palace", "openEMS", "pypeec")}


def validate(router=None):
    manifest, files = load_fixtures()
    spec = manifest["switching"]
    return {"schema": manifest["schema"], "schema_version": manifest["schema_version"],
            "fixtures": manifest["fixtures"], "field_tools": field_tools(),
            "analytical": analytical(json.loads(files["analytical.json"])),
            "coupon": coupon(files["sim.csv"], files["vna.csv"], manifest["coupon"]),
            "cutout": cutout(router, files, spec),
            "switching": switching(ngspice(), files["bridge.cir"].decode("ascii"), spec)}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--router", default=os.getenv("KR_ROUTER"), help="HyperRoute executable for the cutout")
    parser.add_argument("--format", choices=("json", "html", "text"), default="json")
    args = parser.parse_args(argv)
    try:
        report = validate(str(Path(args.router).resolve()) if args.router else None)
        output = json.dumps(report, indent=2, allow_nan=False)
        if args.format == "html":
            output = ('<!doctype html><meta charset="utf-8"><title>EM validation</title>'
                      f'<pre>{html.escape(output)}</pre>')
        elif args.format == "text":
            output = "\n".join(f"{name}  {json.dumps(value, indent=2)}" for name, value in report.items())
        print(output)
        return int(any(report[k]["status"] == "fail" for k in ("analytical", "switching")))
    except (OSError, ValueError, KeyError, subprocess.TimeoutExpired) as exc:
        print(f"EM validation failed: {exc}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
