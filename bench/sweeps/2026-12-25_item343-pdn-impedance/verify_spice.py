#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run ngspice AC sweeps on the Item 343 PDN RLC networks and compare with the closed-form model."""
import cmath
import json
import math
import os
import re
import shutil
import subprocess
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))

NETWORKS = {
    "single_cap_avx_sierra": {
        "description": "Single 0.1 uF 0603 capacitor (AVX 0.87 nH + Sierra Circuits 1.53 nH via pair, ESR 30 mohm)",
        "pin_r": 0.0,
        "pin_l": 0.0,
        "vrm": None,
        "plane": None,
        "caps": [
            {"ref": "C1", "c": 100.0e-9, "r": 0.030, "l": 2.40e-9},
        ],
        "f_min": 1e3,
        "f_max": 5e8,
        "ppd": 50,
    },
    "two_cap_antiresonance": {
        "description": "Two capacitors in parallel (10 uF / 10 mohm / 1.25 nH and 0.1 uF / 30 mohm / 0.60 nH)",
        "pin_r": 0.0,
        "pin_l": 0.0,
        "vrm": None,
        "plane": None,
        "caps": [
            {"ref": "C1", "c": 10.0e-6, "r": 0.010, "l": 1.25e-9},
            {"ref": "C2", "c": 0.1e-6, "r": 0.030, "l": 0.60e-9},
        ],
        "f_min": 1e3,
        "f_max": 5e8,
        "ppd": 50,
    },
    "three_cap_vrm_plane": {
        "description": "Full lumped PDN: VRM + 1.2 nF plane pair + 3 capacitors (10 uF, 1 uF, 0.1 uF) + pin escape",
        "pin_r": 0.002,
        "pin_l": 0.35e-9,
        "vrm": {"r": 0.005, "l": 100.0e-9},
        "plane": {"c": 1.2e-9, "r": 0.001, "l": 0.0},
        "caps": [
            {"ref": "C1", "c": 10.0e-6, "r": 0.013, "l": 2.40e-9},
            {"ref": "C2", "c": 1.0e-6, "r": 0.017, "l": 1.65e-9},
            {"ref": "C3", "c": 0.1e-6, "r": 0.032, "l": 1.40e-9},
        ],
        "f_min": 1e3,
        "f_max": 3e8,
        "ppd": 50,
    },
}


def eval_complex_z(spec, freq_hz):
    w = 2.0 * math.pi * freq_hz
    y_bus = 0j
    if spec["vrm"] is not None:
        z_vrm = complex(spec["vrm"]["r"], w * spec["vrm"]["l"])
        y_bus += 1.0 / z_vrm
    if spec["plane"] is not None:
        p = spec["plane"]
        z_pln = complex(p["r"], w * p["l"] - 1.0 / (w * p["c"]))
        y_bus += 1.0 / z_pln
    for cap in spec["caps"]:
        z_c = complex(cap["r"], w * cap["l"] - 1.0 / (w * cap["c"]))
        y_bus += 1.0 / z_c
    return complex(spec["pin_r"], w * spec["pin_l"]) + 1.0 / y_bus


def build_spice_netlist(name, spec, out_txt):
    lines = [
        f"* HyperRoute Item 343 SPICE verification: {name}",
        "I_probe 0 pin AC 1",
    ]
    has_pin = spec["pin_r"] > 0.0 or spec["pin_l"] > 0.0
    bus = "bus" if has_pin else "pin"
    if has_pin:
        r_pin = max(spec["pin_r"], 1e-12)
        if spec["pin_l"] > 0.0:
            lines.append(f"R_pin pin pin_m {r_pin:.9e}")
            lines.append(f"L_pin pin_m bus {spec['pin_l']:.9e}")
        else:
            lines.append(f"R_pin pin bus {r_pin:.9e}")
    if spec["vrm"] is not None:
        r_vrm = max(spec["vrm"]["r"], 1e-12)
        lines.append(f"R_vrm {bus} vrm_m {r_vrm:.9e}")
        lines.append(f"L_vrm vrm_m 0 {spec['vrm']['l']:.9e}")
    if spec["plane"] is not None:
        p = spec["plane"]
        prev = bus
        if p["r"] > 0.0:
            lines.append(f"R_plane {prev} pln_r {p['r']:.9e}")
            prev = "pln_r"
        if p["l"] > 0.0:
            lines.append(f"L_plane {prev} pln_l {p['l']:.9e}")
            prev = "pln_l"
        lines.append(f"C_plane {prev} 0 {p['c']:.9e}")
    for i, cap in enumerate(spec["caps"]):
        tag = f"c{i}"
        prev = bus
        if cap["r"] > 0.0:
            lines.append(f"R_{tag} {prev} {tag}_r {cap['r']:.9e}")
            prev = f"{tag}_r"
        if cap["l"] > 0.0:
            lines.append(f"L_{tag} {prev} {tag}_l {cap['l']:.9e}")
            prev = f"{tag}_l"
        lines.append(f"C_{tag} {prev} 0 {cap['c']:.9e}")
    lines.extend([
        ".control",
        "set wr_vecnames",
        "set wr_singlescale",
        f"ac dec {spec['ppd']} {spec['f_min']:.6e} {spec['f_max']:.6e}",
        f"wrdata {out_txt} vm(pin) vp(pin)",
        "quit",
        ".endc",
        ".end",
    ])
    return "\n".join(lines) + "\n"


def run_ngspice(ngspice_exe, name, spec):
    with tempfile.TemporaryDirectory(prefix="hr_pdn_spice_") as td:
        cir = os.path.join(td, f"{name}.cir")
        out_txt = os.path.join(td, f"{name}.dat").replace("\\", "/")
        with open(cir, "w", encoding="utf-8", newline="\n") as f:
            f.write(build_spice_netlist(name, spec, out_txt))
        proc = subprocess.run([ngspice_exe, "-b", cir], capture_output=True, text=True, check=False)
        if proc.returncode != 0 or not os.path.isfile(out_txt):
            raise RuntimeError(f"ngspice failed for {name}: rc={proc.returncode}\n{proc.stderr}\n{proc.stdout}")
        points = []
        with open(out_txt, encoding="utf-8") as f:
            for line in f:
                toks = line.strip().split()
                if len(toks) < 3:
                    continue
                try:
                    freq = float(toks[0])
                    vm = float(toks[1])
                    vp_rad = float(toks[2])
                except ValueError:
                    continue
                z_exact = eval_complex_z(spec, freq)
                z_mag = abs(z_exact)
                rel_err = abs(vm - z_mag) / max(z_mag, 1e-18)
                points.append({
                    "freq_hz": freq,
                    "ngspice_z_ohm": vm,
                    "model_z_ohm": z_mag,
                    "rel_err": rel_err,
                    "ngspice_phase_deg": math.degrees(vp_rad),
                    "model_phase_deg": math.degrees(cmath.phase(z_exact)),
                })
        return points


def main():
    exe = shutil.which("ngspice_con") or shutil.which("ngspice")
    if not exe:
        raise SystemExit("error: ngspice / ngspice_con not found on PATH")
    ver_proc = subprocess.run([exe, "--version"], capture_output=True, text=True, check=False)
    ver_line = next((ln.strip() for ln in ver_proc.stdout.splitlines() if "ngspice-" in ln), "unknown")

    summary = {"ngspice_version": ver_line, "networks": {}}
    sample_freqs = [1e3, 1e4, 1e5, 1e6, 5e6, 1e7, 5e7, 1e8, 3e8]
    for name, spec in NETWORKS.items():
        pts = run_ngspice(exe, name, spec)
        max_rel = max(p["rel_err"] for p in pts)
        # Pick closest sweep point to each canonical frequency for compact reference table.
        refs = []
        for target_f in sample_freqs:
            if target_f < spec["f_min"] or target_f > spec["f_max"]:
                continue
            best = min(pts, key=lambda p: abs(math.log10(p["freq_hz"]) - math.log10(target_f)))
            refs.append({
                "freq_hz": best["freq_hz"],
                "ngspice_z_ohm": best["ngspice_z_ohm"],
                "model_z_ohm": best["model_z_ohm"],
                "rel_err": best["rel_err"],
            })
        summary["networks"][name] = {
            "description": spec["description"],
            "point_count": len(pts),
            "max_rel_err": max_rel,
            "reference_points": refs,
        }
        print(f"{name}: {len(pts)} points, max_rel_err = {max_rel:.3e}")

    out_path = os.path.join(HERE, "spice_results.json")
    with open(out_path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(summary, f, indent=2)
        f.write("\n")
    print(f"Wrote {out_path}")


if __name__ == "__main__":
    main()
