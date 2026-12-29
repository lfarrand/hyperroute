"""Fixed tool calls emitted as text. Never pass model output to an interpreter."""

import math
import re
import subprocess

from ai_dpo_synthetic import _independent, circuit, digest
from intake import HOME, sha


def impedance(parameters):
    w = 2 * math.pi * parameters["frequency_Hz"]
    return complex(
        parameters["r_ohm"],
        w * parameters.get("l_mH", 0) / 1000 - 1e9 / (w * parameters["c_nF"]),
    )


def instrument(i):
    family = ("rc_low", "rlc_band", "inverting", "noninverting")[i % 4]
    row = circuit(family, 531800 + i, bool(i // 4 % 2))
    assert row["native"] and row["license"] == "Apache-2.0"
    p, value = row["parameters"], row["value"]
    native = _independent(family, p, value)
    folder = HOME / "circuits" / str(i)
    folder.mkdir(exist_ok=True)
    ac = "frequency_Hz" in p
    call = "ngspice -b case.cir"
    command = "op"
    if ac:
        hz = p["frequency_Hz"]
        z = impedance(p)
        gain = abs(
            (1e9 / (2 * math.pi * hz * p["c_nF"]) if family == "rc_low" else p["r_ohm"])
            / z
        )
        assert math.isclose(gain, value, rel_tol=1e-9)
        call = "impedance(parameters)\n" + call
        command = f"ac lin 1 {hz} {hz}"
    deck = "Ideal case\n" + native.split(".probe")[0] + ".control\n" + command
    deck += "\nprint " + ("mag(v(out))" if ac else "v(out)") + "\nquit\n.endc\n.end\n"
    (folder / "case.cir").write_text(deck)
    exe = HOME / "ng/usr/bin/ngspice"
    assert (
        sha(exe) == "25b6a73fafd9b489b92347a6c55fe307db502c1638f53d7d0bf439b5f7c65e38"
    )
    proc = subprocess.run(
        [exe, "-b", "case.cir"],
        cwd=folder,
        text=True,
        capture_output=True,
        check=True,
        timeout=20,
    )
    (folder / "result.txt").write_text(proc.stdout + proc.stderr)
    measurements = re.findall(
        r"^(?:mag\(v\(out\)\)|v\(out\)) = ([-+0-9.eE]+)\s*$", proc.stdout, re.MULTILINE
    )
    assert len(measurements) == 1, proc.stdout
    measure = float(measurements[0])
    assert math.isclose(value, measure, rel_tol=1e-5)
    row.update(
        kind="synthetic",
        deck_sha256=digest(deck),
        ngspice=measure,
        prompt=row["prompt"]
        + " Emit "
        + call.replace("\n", " then ")
        + " on separate lines before accept or refute and the calculated value in parentheses.",
    )
    for key in ("chosen", "rejected"):
        row[key] = call + "\n" + row[key]
    return row
