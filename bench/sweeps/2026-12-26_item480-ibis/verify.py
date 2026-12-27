#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Compare the two native waveforms with independent ngspice equations."""

import argparse
import hashlib
import json
import math
from pathlib import Path
import subprocess
import tempfile

HERE = Path(__file__).resolve().parent


def levels(samples, slow):
    """Return initial and high levels, then delays from the two control midpoints."""
    lo = samples[0][1]
    hi = min(samples, key=lambda p: abs(p[0] - 4e-9))[1]
    half = (lo + hi) / 2

    def crossing(up):
        for (t, a), (u, b) in zip(samples, samples[1:]):
            if (a < half <= b) if up else (a > half >= b):
                return t + (u - t) * (half - a) / (b - a)
        raise ValueError("Missing half amplitude crossing")

    return (lo, hi, crossing(True) - (1.75 if slow else 1.5) * 1e-9,
            crossing(False) - (6.1 if slow else 5.4) * 1e-9)


def reference(ngspice, work, slow, step):
    source = (HERE / "reference.cir").read_text().replace("slow=0", f"slow={slow}")
    deck = work / "reference.cir"
    deck.write_text(source.replace("0.25p", f"{step}p"))
    data = work / "receiver.dat"
    data.unlink(missing_ok=True)
    subprocess.run([ngspice, "-n", "-b", deck], check=True, cwd=work, stdout=subprocess.DEVNULL)
    samples = [tuple(map(float, line.split())) for line in data.read_text().splitlines()]
    if not math.isclose(samples[-1][0], 9e-9):
        raise ValueError("Incomplete ngspice transient")
    return levels(samples, slow)


def native(router, work, corner, step):
    source = (HERE / "pair.cir").read_text().replace("typ", corner)
    deck = work / "pair.cir"
    deck.write_text(source.replace("2p", f"{step}p"))
    model = HERE / "pair.ibs"
    result = json.loads(subprocess.check_output(
        [router, "--spice", deck, "--spice-pex", HERE / "line.spice", "--spice-ibis", model]))
    if (result["ibis"]["sha256"] != hashlib.sha256(model.read_bytes()).hexdigest()
            or [p["corner"] for p in result["ibis"]["pins"]] != [corner, corner]
            or result["convergence"]["max_scaled_residual"] > 1 or not result["passed"]):
        raise ValueError("Incorrect IBIS provenance or solver failure")
    probe = next(p for p in result["probes"] if p["node"] == "die:u2.2")
    samples = [(t, v[0]) for t, v in zip(result["axis"], probe["samples"], strict=True)]
    return levels(samples, corner == "min")


def errors(actual, expected, supply):
    return [abs(a - b) / d for a, b, d in zip(actual, expected, (supply, supply, *expected[2:]))]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("router", type=Path)
    parser.add_argument("ngspice", type=Path)
    args = parser.parse_args()
    ng = args.ngspice.resolve()
    print(next(s.strip() for s in subprocess.check_output([ng, "--version"], text=True).splitlines()
               if "ngspice-" in s))
    print("corner engine step_ps low_V high_V rise_delay_s fall_delay_s max_level_%Vcc max_delay_%")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        for slow, corner in enumerate(("typ", "min")):
            supply = 3.0 if slow else 3.3
            ref = reference(ng, work, slow, 0.25)
            saved = (HERE / "reference.txt").read_text().splitlines()[slow].split()
            if (saved[0] != corner or any(not math.isclose(x, float(y), rel_tol=1e-5)
                                          for x, y in zip(ref, saved[1:], strict=True))):
                raise ValueError(f"Different reference result for {corner}: {ref}")
            for engine, steps in (("ngspice", (0.5, 0.25)), ("native", (4, 2, 1))):
                previous = None
                for step in steps:
                    actual = (reference(ng, work, slow, step) if engine == "ngspice"
                              else native(args.router.resolve(), work, corner, step))
                    diff = errors(actual, ref, supply)
                    print(corner, engine, step, *(f"{x:.10g}" for x in actual),
                          f"{100 * max(diff[:2]):.6g}", f"{100 * max(diff[2:]):.6g}")
                    if max(diff[:2]) > 0.01 or max(diff[2:]) > 0.05:
                        raise ValueError("Receiver error exceeds the limit")
                    if previous and step == steps[-1] and max(errors(actual, previous, supply)) > 0.005:
                        raise ValueError("The last two steps differ by more than 0.5%")
                    previous = actual


if __name__ == "__main__":
    main()
