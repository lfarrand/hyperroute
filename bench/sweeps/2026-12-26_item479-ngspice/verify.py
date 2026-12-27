#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare HyperRoute JSON to native ngspice print commands on separate circuits."""

import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


def reference(deck, vectors):
    # Use the control interpreter and printed complex scalars, not the raw file.
    text = f"""* Independent reference
.option sparse reltol=1e-6 abstol=1e-12 vntol=1e-9 temp=27
{deck}
.control
set numdgt=12
run
print {vectors}
quit
.endc
.end
"""
    result = subprocess.run(["ngspice", "-n", "-b"], input=text, text=True,
                            capture_output=True, check=True)
    output = result.stdout + result.stderr
    if any(word in output.lower() for word in ("error", "warning", "failed", "aborted")):
        raise RuntimeError(output)
    values = {}
    for line in result.stdout.splitlines():
        key, _, pair = line.partition(" = ")
        if key in vectors.split():
            values[key] = complex(*map(float, pair.split(",")))
    if set(values) != set(vectors.split()):
        raise RuntimeError(output)
    return values


def simulate(deck, status="converged"):
    with TemporaryDirectory() as tmp:
        path = Path(tmp) / "input.cir"
        path.write_text(deck + "\n", encoding="ascii")
        env = dict(os.environ)
        if status == "unavailable":
            env["PATH"] = tmp
        result = subprocess.run([str(router), "--spice-engine", "ngspice", "--spice", str(path)],
                                text=True, capture_output=True, env=env)
    ok = status == "converged"
    if result.returncode != (0 if ok else 4):
        raise RuntimeError(result.stderr + result.stdout)
    report = json.loads(result.stdout)
    if report["status"] != status or report["passed"] != ok:
        raise RuntimeError(result.stdout)
    if not ok:
        if report["axis"] or report["probes"] or status not in result.stderr:
            raise RuntimeError(result.stdout + result.stderr)
        print(report["analysis"], status, "exit 4, no samples")
    return report


def compare(report, name, expected, tolerance):
    probe = next(p for p in report["probes"] if p["node"] == name)
    value = complex(*probe["samples"][0])
    error = abs(value - expected)
    if not error <= tolerance:
        raise ValueError((name, value, expected, tolerance))
    print(f"{report['analysis']} {name} {value:.10g} reference {expected:.10g} absolute error {error:.3g}")


router = Path(sys.argv[1]).resolve(strict=True)
s_deck = """Rseries a b 50
.port 1 a 0 50
.port 2 b 0 50
.sp lin 3 1k 2k Hz"""
s = simulate(s_deck)
print(s["version"], s["solver"], "first frequency 1000 Hz")
ref = reference("""Vleft src 0 dc 0 ac 1 portnum 1 z0 50
Vright dst 0 dc 0 ac 1 portnum 2 z0 50
Rlink src dst 50
.sp lin 3 1000 2000""", "s_1_1[0] s_2_1[0]")
for i in (1, 2):
    compare(s, f"S{i}1", ref[f"s_{i}_1[0]"], .001)
    compare(s, f"S{i}1", complex(i / 3), .001)

rc = """R1 a b 1k
C1 b 0 1u
Rbias a 0 1meg
.pz a 0 b 0 vol pol rad/s"""
pole = reference("""Rbias src 0 1000000
Rseries src dst 1000
Cload dst 0 1e-6
.pz src 0 dst 0 vol pz""", "all")["all"]
compare(simulate(rc), "pole(1)", pole, .01 * abs(pole))

drive = """V1 a 0 .6
R1 a b 1k
C1 b 0 10n
D1 b 0 dm
.model dm D(IS=1e-14 N=1)
.probe b
.disto dec 2 1k 10k Hz V1 10m """
harmonics = reference("""Vbias src 0 dc 0.6 distof1 0.01
Dload dst 0 junction
.model junction D(is=1e-14 n=1)
Rseries src dst 1000
Cshunt dst 0 1e-8
.disto dec 2 1000 10000""", "disto1.v(dst)[0] disto2.v(dst)[0]")
for order in (2, 3):
    report = simulate(drive + str(order))
    if report["harmonic_order"] != order or report["excitation"]["amplitude"] != .01:
        raise ValueError(report)
    expected = harmonics[f"disto{order-1}.v(dst)[0]"]
    print("H" + str(order), end=" ")
    compare(report, "b", expected, .01 * abs(expected))

simulate(rc.replace("vol pol", "vol zer"), "failed")
for circuit in (s_deck, rc, drive + "2"):
    simulate(circuit, "unavailable")
