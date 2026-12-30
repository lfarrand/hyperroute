# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run a JSON job with python -m pyhyperem.cli_bridge < job.json.

The same execute() path serves direct, CLI and authenticated IPC requests.
The job language accepts data only. Local executable selection and simulation
are explicit Python APIs and cannot be requested over IPC.
"""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile
from typing import Sequence

from .project import (Document, FloquetPort, LumpedPort, Setup, TouchstoneNetwork,
                      WavePort, _positive, assert_passive)


def canonical(document: Document) -> bytes:
    return (json.dumps(document, sort_keys=True, separators=(",", ":"), allow_nan=False)+"\n").encode()


def full_wave_spice(network: TouchstoneNetwork, index: int) -> str:
    """Exact reciprocal two-port pi equivalent at ONE full-wave sample, AC only.

    Y = (I-S)(I+S)^-1 / Z0. Negative branch conductances can occur even for
    passive multiports. Never extrapolate this deck to other frequencies.
    """
    assert_passive(network)
    f, s = network.samples[index]
    _positive(f)
    if len(s) != 2 or abs(s[1][0]-s[0][1]) > 1e-9:
        raise ValueError("expected reciprocal two-port")
    a, b = s[0]
    c, d = s[1]
    det = (1+a)*(1+d)-b*c
    if abs(det) < 1e-12:
        raise ValueError("singular S to Y transform")
    scale = 1/(network.ohm*det)
    bridge = (b+c)*scale
    shunts = ((1-a)*(1+d)+b*c)*scale-bridge, ((1-d)*(1+a)+b*c)*scale-bridge
    deck = ["* PyHyperEM sampled two-port", "Vdrive src 0 AC 2",
            f"Rsource src in {network.ohm:.17g}", f"Rload out 0 {network.ohm:.17g}"]
    for i, (nodes, y) in enumerate(zip(("in 0", "out 0", "in out"), (*shunts, bridge))):
        if y.real:
            deck.append(f"G{i} {nodes} {nodes} {y.real:.17g}")
        if y.imag > 0:
            deck.append(f"C{i} {nodes} {y.imag/(2*math.pi*f):.17g}")
        elif y.imag < 0:
            deck.append(f"L{i} {nodes} {-1/(2*math.pi*f*y.imag):.17g}")
    deck.extend([".control", "set numdgt=16", f"ac lin 1 {f:.17g} {f:.17g}",
                 "wrdata response.dat v(out)", "quit", ".endc", ".end"])
    return "\n".join(deck)+"\n"


def ngspice(network: TouchstoneNetwork, index: int, executable: str = "ngspice") -> complex:
    """Matched source and load. A two-volt Thevenin drive returns S21 in volts."""
    with tempfile.TemporaryDirectory() as work:
        path = Path(work)
        (path/"sample.cir").write_bytes(full_wave_spice(network, index).encode())
        proc = subprocess.run([executable, "-n", "-b", "sample.cir"], cwd=path, timeout=60,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        output = path/"response.dat"
        if proc.returncode or not output.is_file():
            raise RuntimeError(f"ngspice exited {proc.returncode}: {proc.stdout}")
        f, re, im = map(float, output.read_text().split())
        if not math.isclose(f, network.samples[index][0]) or not math.isfinite(math.hypot(re, im)):
            raise ValueError("invalid ngspice response")
        return complex(re, im)


def microstrip(setup: Setup, width_m: float, length_m: float, height_m: float,
               eps_r: float) -> TouchstoneNetwork:
    """Lossless wide-strip quasi-TEM reference for a mesh-independent cross-check."""
    _positive(width_m, length_m, height_m, eps_r)
    u = width_m/height_m
    if u < 1 or eps_r < 1:
        raise ValueError("wide-strip model requires width >= height and eps_r >= 1")
    eff = (eps_r+1+(eps_r-1)/math.sqrt(1+12/u))/2
    z = 120*math.pi/(math.sqrt(eff)*(u+1.393+0.667*math.log(u+1.444)))
    return setup.fdtd(length_m*math.sqrt(eff)/299792458, z)


def execute(job: Document) -> Document:
    """Dispatch local numerical operations only, with bounded FDTD work per job."""
    operation = job["operation"]
    hz = tuple(job["hz"])
    if operation == "palace":
        kinds: dict[str, type[WavePort] | type[LumpedPort] | type[FloquetPort]] = {
            "WavePort": WavePort, "LumpedPort": LumpedPort, "FloquetPort": FloquetPort,
        }
        ports = tuple(kinds[spec["kind"]](**spec["parameters"]) for spec in job["ports"])
        return Setup("Driven", hz, ports, job.get("amr_tol", 0.01),
                     job.get("max_iterations", 5)).palace(job["cutout"], job.get("drive", 1))
    setup = Setup("FDTD", hz)
    if operation == "microstrip":
        network = microstrip(setup, **job["line"])
    elif operation == "antenna":
        network = setup.fdtd(job["delay_s"], job["line_ohm"], job["radiation_ohm"])
        network = network.series_match(**job["match"]).deembed([job["fixture_s"]])
    else:
        raise ValueError("unknown job")
    return dict(ohm=network.ohm, samples=[
        [f, [[[v.real, v.imag] for v in row] for row in matrix]] for f, matrix in network.samples
    ])


def main(argv: Sequence[str] | None = None) -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--em-ipc-server", metavar="ENDPOINT",
                        help="unix:/path, pipe:name or tcp:127.0.0.1:port. Set PYHYPEREM_TOKEN.")
    parser.add_argument("--once", action="store_true", help="Exit after one IPC connection")
    args = parser.parse_args(argv)
    if args.em_ipc_server:
        from .ipc import serve
        serve(args.em_ipc_server, once=args.once)
    else:
        sys.stdout.buffer.write(canonical(execute(json.load(sys.stdin))))


if __name__ == "__main__":
    main()
