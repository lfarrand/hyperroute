#!/usr/bin/python3
"""E: on OUR routed board, rip up a named set of nets and route them again together with the
incomplete nets, everything else fixed (hyperroute --reroute-nets, incremental routing).
usage: e_reroute.py OUR_ROUTED.kicad_pcb STRIPPED.kicad_pcb OUTDIR SPEC.json   (SPEC: {tag: [nets]})
Not imported back into KiCad and not DRC-checked: the counts are the router's own, after its verifier."""
import json, os, subprocess, sys
sys.path.insert(0, "/home/claude/wt/item-24-differential-study/tools")
import kicad_roundtrip as kr
routed, stripped, outdir, spec = sys.argv[1:5]
os.makedirs(outdir, exist_ok=True)
dsn = os.path.join(outdir, "board.dsn")
kr.export_for_routing(routed, dsn, keep_pours=False)
for tag, nets in json.load(open(spec)).items():
    d = os.path.join(outdir, tag); os.makedirs(d, exist_ok=True)
    cmd = ["/tmp/hr-build/hyperroute", "--input", dsn, "--output", os.path.join(d, "board.ses"), "--report", os.path.join(d, "report.json")] + kr.project_rules(stripped) + ["--explain-unrouted"]
    if nets:
        open(os.path.join(d, "nets.txt"), "w").write("\n".join(nets) + "\n")
        cmd += ["--reroute-nets", "@" + os.path.join(d, "nets.txt")]
    p = subprocess.run(cmd, capture_output=True, text=True)
    open(os.path.join(d, "stderr.txt"), "w").write(p.stderr)
    r = json.load(open(os.path.join(d, "report.json"))) if p.returncode in (0, 2) else {}
    print(json.dumps({"tag": tag, "rerouted": len(nets), "exit": p.returncode, "connections": r.get("connections"),
                      "existing": r.get("connections_existing"), "routed": r.get("connections_routed"),
                      "unrouted_nets": r.get("unrouted_nets"), "expansions": r.get("expansions"), "seconds": r.get("seconds"),
                      "existing_violations": len(r.get("existing_violations", [])), "notes": r.get("notes")}), flush=True)
