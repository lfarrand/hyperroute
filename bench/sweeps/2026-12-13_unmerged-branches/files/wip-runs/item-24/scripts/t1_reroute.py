#!/usr/bin/python3
"""T1: can HyperRoute route net X among the other router's routes of every other net?
usage: t1_reroute.py OTHER_ROUTED.kicad_pcb STRIPPED.kicad_pcb OUTDIR NET [NET...]  (one run per NET)
       t1_reroute.py ... --together NET NET...   (one run, all the nets removed and routed at once)
The other router's copper of the named net(s) is deleted, the rest stays as existing copper
(fixed, 10 um margin), and hyperroute routes --only-nets with --explain-unrouted."""
import json, os, subprocess, sys
sys.path.insert(0, "/home/claude/wt/item-24-differential-study/tools")
import kicad_roundtrip as kr
import pcbnew

def one(routed, stripped, outdir, nets, tag):
    d = os.path.join(outdir, tag); os.makedirs(d, exist_ok=True)
    board = pcbnew.LoadBoard(routed)
    removed = 0
    for t in list(board.GetTracks()):
        if t.GetNetname() in nets:
            board.Delete(t); removed += 1
    b = os.path.join(d, "board.kicad_pcb")
    pcbnew.SaveBoard(b, board)
    kr.copy_project_rules(stripped, b)
    dsn, ses, rep = (os.path.join(d, n) for n in ("board.dsn", "board.ses", "report.json"))
    kr.export_for_routing(b, dsn, keep_pours=False)
    with open(os.path.join(d, "nets.txt"), "w") as f:
        f.write("\n".join(nets) + "\n")
    cmd = ["/tmp/hr-build/hyperroute", "--input", dsn, "--output", ses, "--report", rep] + kr.project_rules(stripped) + \
          ["--only-nets", "@" + os.path.join(d, "nets.txt"), "--explain-unrouted"] + os.environ.get("T1_EXTRA", "").split()
    p = subprocess.run(cmd, capture_output=True, text=True)
    open(os.path.join(d, "stderr.txt"), "w").write(p.stderr)
    r = json.load(open(rep)) if os.path.exists(rep) else {}
    return {"nets": nets, "removed_items": removed, "exit": p.returncode,
            "connections": r.get("connections"), "routed": r.get("connections_routed", r.get("routed")),
            "unrouted_nets": r.get("unrouted_nets"), "existing_violations": len(r.get("existing_violations", [])),
            "extra": os.environ.get("T1_EXTRA", ""), "grid_um": r.get("grid_um"), "details": r.get("unrouted_details"), "notes": r.get("notes"), "seconds": r.get("seconds"), "keys": sorted(r)[:60]}

routed, stripped, outdir = sys.argv[1:4]
rest = sys.argv[4:]
if rest[0] == "--together":
    print(json.dumps(one(routed, stripped, outdir, rest[1:], "together")))
else:
    for k, n in enumerate(rest):
        print(json.dumps(one(routed, stripped, outdir, [n], f"net{k}")), flush=True)
