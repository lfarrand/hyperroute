# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Run from this folder. Supply the path to hyperroute. See refine.py for ngspice."""
import gzip
import hashlib
import json
import math
from pathlib import Path
import subprocess
import sys
import tempfile

from refine import references, standard

fixture = Path("../../../tests/fixtures/pdn_cavity")
base = (fixture / "rail.kicad_pcb").read_text()
cutout = "(polygon (pts (xy 45 22.5) (xy 75 22.5) (xy 75 52.5) (xy 45 52.5)))\n"
cases = {
    "near": base,
    "far": base.replace("(at 12 15)", "(at 42 15)"),
    "removed": base[:base.index('(footprint "Capacitor')] + base[base.index("(zone "):],
    "cutout": base.replace("(filled_polygon", cutout+"(filled_polygon", 1),
}
results = {}
for name, board in cases.items():
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        pcb = root / "rail.kicad_pcb"
        pcb.write_text(board)
        audit, html = root / "audit.json", root / "audit.html"
        previous = None
        spec = "+3V3=U1.1:U2.1:" + ("1550" if name == "cutout" else "1500:10:50:3.135:3.465")
        for _ in range(2):
            run = subprocess.run([sys.argv[1], "--pcb-in", pcb, "--plan", fixture / "plan.json",
                                  "--pdn-cavity", spec,
                                  "--audit-json", audit, "--report-html", html], capture_output=True, text=True)
            if run.returncode != 0 or not audit.exists():
                raise RuntimeError(run.stderr + run.stdout)
            current = [hashlib.sha256(path.read_bytes()).hexdigest() for path in (audit, html)]
            assert previous is None or previous == current
            assert pcb.read_text() == board
            previous = current
        report = json.loads(audit.read_text())["pdn_cavity"]
        print(name, "sha256 json html", *current)
        Path(name+".json.gz").write_bytes(gzip.compress(json.dumps(report).encode(), mtime=0))
        ac, step = report["ac"], report["step"]
        print(ac.get("modes", ac.get("reason")), step.get("dv_min_v", step.get("reason")))
        assert ac["status"] == "assessed", ac
        if name != "cutout":
            assert step["status"] == "assessed", step
        results[name] = report
        if name == "near":
            assert step["settling_status"] == "unconfirmed" and step["settling_s"] is None
            # The two periods both exceed the observation window. Check all
            # components and the pulse through the end of the hold interval.
            assert step["spice_deck"].split(".tran")[0].rsplit(" ", 1)[0] == standard.rsplit(" ", 1)[0]
            print("sampling", step["max_step_s"], step["refinement_error_v"], step["settling_reason"])
            for mhz in (1000, 1250, 1500, 1750, 1875, 2000):
                changed = spec.replace(":1500:", f":{mhz}:")
                subprocess.run([sys.argv[1], "--pcb-in", pcb, "--plan", fixture / "plan.json",
                                "--pdn-cavity", changed, "--audit-json", audit], check=True, capture_output=True)
                variant = json.loads(audit.read_text())["pdn_cavity"]
                assert variant["ac"]["sweep"][-1][0] == mhz*1e6
                assert variant["step"] == step
                print("AC MHz", mhz, "same step", step["dv_min_v"], step["dv_max_v"])
modes = results["near"]["ac"]["modes"]
assert len(modes) == 4
for m in modes:
    a, b = map(int, m["mode"].split(","))
    exact = 299792458/4*math.hypot(a/0.12, b/0.075)
    print(m["mode"], "analytical", exact, "relative error", abs(m["hz"]/exact-1))
    assert abs(m["hz"]/exact-1) <= 0.02
reference = Path("meep.txt").read_text().split("resolution 24\n")[1]
freqs = [float(line.split()[1]) for line in reference.splitlines() if line and line[0].isdigit()]
mesh = results["cutout"]["ac"]["modes"]
for m, f in zip(mesh, freqs):
    print(m["mode"], "Meep", f, "relative error", abs(m["hz"]/f-1))
assert len(mesh) == len([f for f in freqs if f <= results["cutout"]["f_max_hz"]]) > 0
assert all(abs(m["hz"]/f-1) <= 0.10 for m, f in zip(mesh, freqs))
dv = results["near"]["step"]["dv_min_v"]
for name, (low, high) in references().items():
    if name.startswith(("tight-", "guard-")):
        error = abs(-dv/(3.3-low)-1)
        over = abs(results["near"]["step"]["dv_max_v"]/(high-3.3)-1)
        print(name, "reference droop", 3.3-low, "relative error", error, "overshoot error", over)
        assert error <= 0.02 and over <= 0.02
assert dv > max(results[x]["step"]["dv_min_v"] for x in ("removed", "far"))
