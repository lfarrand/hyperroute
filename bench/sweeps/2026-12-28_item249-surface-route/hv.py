# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the imported session and direct board for each item 249 fixture."""
from pathlib import Path
import hashlib
import json
import re
import subprocess
import sys

import creepage_kicad_compare as ckc
import kicad_roundtrip as rt


def fixture(folder, case):
    inner = case == "inner-track"
    slot = case not in ("unslotted", "inner-track")
    back = case in ("via-crossing", "four-layer")
    side = "B.Cu" if back else "F.Cu"
    extra = f"""
      (footprint "Test:Pad" (layer "{side}") (at 17 2) (property "Reference" "J3")
        (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "{side}") (net 1 "HV1")))
      (footprint "Test:Pad" (layer "F.Cu") (at 3 15) (property "Reference" "J4")
        (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "F.Cu") (net 3 "AUX")))
      (footprint "Test:Pad" (layer "F.Cu") (at 17 15) (property "Reference" "J5")
        (pad "1" smd rect (at 0 0) (size 0.8 1) (layers "F.Cu") (net 3 "AUX")))
    """
    if slot:
        y0, y1 = (3.75, 4.25) if case == "undersized" else (3.5, 4.5)
        extra += f'(gr_rect (start 5 {y0}) (end 15 {y1}) (stroke (width 0.1) (type solid)) (layer "Edge.Cuts"))'
    text = ckc._base_board(extra, j1_at="3 2", j2_at="10 6", pad_size="0.8 1")
    text = text.replace("(end 40 40)", "(end 20 18)").replace('(net 2 "LV")\n', '(net 2 "LV") (net 3 "AUX")\n', 1)
    if inner:
        # Two outer pads block the entire height. Their nets share the HV potential.
        text = text.replace("(end 20 18)", "(end 20 24)").replace("(at 10 6)", "(at 16 11)")
        text = text.replace("(at 3 15)", "(at 13 20)").replace("(at 17 15)", "(at 18 20)")
        text = text.replace('(net 3 "AUX")', '(net 3 "AUX") (net 4 "W1") (net 5 "W2")', 1)
        for n, layer in enumerate(("F.Cu", "B.Cu"), 1):
            text = text.rstrip()[:-1] + f"""
              (footprint "Test:Wall" (layer "{layer}") (at 6 12) (property "Reference" "W{n}")
                (pad "1" smd rect (at 0 0) (size 1 23.6) (layers "{layer}") (net {n+3} "W{n}"))))
            """
    if case == "four-layer" or inner:
        text = text.replace('(2 "B.Cu"', '(4 "In1.Cu" signal) (6 "In2.Cu" signal) (2 "B.Cu"')
    pcb = folder / "fixture.kicad_pcb"
    pcb.write_text(text)
    project = ckc.build_kicad_project(0.8)
    project["board"]["design_settings"]["rules"]["min_track_width"] = 0.2
    pcb.with_suffix(".kicad_pro").write_text(json.dumps(project))
    pcb.with_suffix(".kicad_dru").write_text(ckc.build_kicad_dru(5.5))
    spec = ckc.build_insulation_spec(0.5, 5.5, 0.8)
    if inner:
        spec["domains"]["HV"] += ["W1", "W2"]
    spec["domains"]["AUX"] = ["AUX"]
    spec["pairs"][0]["min_inner_clearance_mm"] = 1.0
    for other in ("HV", "LV"):
        spec["pairs"].append(dict(spec["pairs"][0], between=["AUX", other]))
    record = folder / "domains.json"
    record.write_text(json.dumps(spec))
    return pcb, record


def audit(router, pcb, spec):
    dest = pcb.with_suffix(".audit.json")
    proc = subprocess.run([router, "--pcb-in", pcb, "--insulation-domains", spec, "--audit-json", dest],
                          capture_output=True, text=True)
    assert dest.exists(), proc.stderr
    report = json.loads(dest.read_bytes())
    ins = report.get("insulation") or report["board_audit"]["insulation"]
    pairs = ins["pairs"]
    assert len(pairs) == 3 and all(p["result"] == "pass" for p in pairs), pairs
    return len(pairs)


def run(router, root, case):
    folder = root / case
    folder.mkdir(exist_ok=True, parents=True)
    pcb, spec = fixture(folder, case)
    runs = []
    for mode in ("proxy", "1", "4"):
        out = folder / mode
        native = out / "native.kicad_pcb"
        args = [] if mode == "proxy" else ["--route-surface", "--insulation-domains", str(spec),
                                           "--threads", mode, "--pcb-out", str(native)]
        row = rt.run(str(pcb), str(out), router, args)
        assert "error" not in row, (case, mode, row["router_stderr"])
        assert row["new_violations"] == [], row["new_violations"]
        routed = out / "fixture.routed.kicad_pcb"
        pairs = audit(router, routed, spec)
        r = row["router"]
        ses = (out / "fixture.ses").read_bytes()
        connected = sorted(re.findall(r"\(net (\w+)\s", ses.decode()))
        assert len(connected) == r["connections_routed"] and row["drc"]["unconnected"] == 2 - len(connected)
        result = dict(routed=r["connections_routed"], connected=connected, queries=r.get("surface_queries", 0),
                      rejected=r.get("surface_rejections", 0), imported_pass=pairs, new_drc=0,
                      ses_sha256=hashlib.sha256(ses).hexdigest())
        if mode != "proxy":
            rt.copy_project_rules(str(pcb), str(native))
            result["native_pass"] = audit(router, native, spec)
            new = rt.new_violations(rt.drc(str(native)), rt.drc(str(pcb)))
            assert not new, new
            result["native_new_drc"] = len(new)
            result["vias"] = r["copper_audit"]["vias"]
            assert result["vias"] == ses.count(b"(via ") == len(re.findall(r"\(via\s", native.read_text()))
            if case == "inner-track":
                assert result["vias"] == 2 and re.search(rb"\(path In[12]\.Cu ", ses)
            else:
                assert result["vias"] == int(case in ("four-layer", "via-crossing"))
        print(case, mode, result, flush=True)
        runs.append(result)
    assert runs[1] == runs[2]
    before, after = (set(r["connected"]) for r in runs[:2])
    assert before <= after
    return dict(case=case, proxy=runs[0], surface=runs[1], identical_1t_4t=True,
                recovered=len(after - before))


if __name__ == "__main__":
    root = Path(sys.argv[2]).resolve()
    cases = ["slotted", "unslotted", "undersized", "four-layer", "via-crossing", "inner-track"]
    results = [run(str(Path(sys.argv[1]).resolve()), root, case) for case in cases]
    (root / "hv.json").write_text(json.dumps(results, indent=2) + "\n")
