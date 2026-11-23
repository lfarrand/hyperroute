from pathlib import Path
from collections import Counter
import hashlib
import json
import os
import subprocess
import sys

root = Path.cwd()
evidence = root / "evidence"
sys.path.insert(0, str(root / "main-src" / "tools"))
import kicad_roundtrip as rt
import pcbnew

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

def out(*args):
    return subprocess.check_output(args, text=True).strip()

for board in ("rp2350_fpga_eensy_prePlane", "glasgow_revC"):
    src = root / "main-src" / "bench" / "corpus" / "krt" / (board + ".kicad_pcb")
    workdir = root / "roundtrip" / board
    workdir.mkdir(parents=True, exist_ok=True)
    sides = []
    for label in ("main", "candidate"):
        checkout = root / (label + "-src")
        binary = evidence / label / "hyperroute"
        extra = ["--large-pages", "--threads", "32"]
        project = src.with_suffix(".kicad_pro")
        settings = rt.project_rules(str(src))
        result = rt.run(str(src), str(workdir), str(binary), extra, keep_pours=False, route_timeout=1200)
        if result.get("error") or result["timed_out"]:
            raise RuntimeError((label, board, result.get("error"), result["router_stderr"]))
        report = result["router"]
        warnings = [note for note in report["notes"] if "has no legal grid terminal" in note]
        off = result["off_board"]
        argv = rt.router_command(str(binary), str(workdir / (board + ".dsn")), str(workdir / (board + ".ses")), str(workdir / (board + ".route.json")), settings, extra)[1]
        row = dict(board=board, variant=label, source=out("git","-C",str(checkout),"rev-parse","HEAD"),
                   source_tree=out("git","-C",str(checkout),"rev-parse","HEAD^{tree}"),
                   executable_sha256=sha(binary), argv=argv, keep_pours=False, route_timeout=1200,
                   kicad=pcbnew.Version(), kicad_cli=out("kicad-cli","version"),
                   input_board_sha256=sha(src), input_project_sha256=sha(project) if project.exists() else None,
                   dsn_sha256=sha(workdir/(board+".dsn")), ses_sha256=sha(workdir/(board+".ses")),
                   kicad_score=result["score"], new_violations=len(result["new_violations"]),
                   drc_types=result["drc"]["violation_types"], baseline_drc_types=result["unrouted_baseline"]["violation_types"],
                   off_board_agrees=off.get("router_agrees"), kicad_off_board_pads=len(off["pads"]),
                   router_off_board_pads=len(report["off_board_pads"]), router_off_board_connections=report["connections_off_board"],
                   terminal_warnings=len(warnings), repeated_terminal_warnings=sum(n-1 for n in Counter(warnings).values()),
                   router_routed=report["connections_routed"], router_connections=report["connections"],
                   expansions=report["expansions"], requested_workers=32, actual_workers=report["workers"],
                   large_pages=report["large_pages"], router_exit=result["router_exit"])
        (evidence / label / (board+".json")).write_text(json.dumps(row, indent=2)+"\n")
        print(board, label, row["kicad_score"], row["new_violations"], flush=True)
        sides.append(row)
    assert sides[0]["dsn_sha256"] == sides[1]["dsn_sha256"], board+" exported different DSNs"
    assert sides[0]["argv"][1:] == sides[1]["argv"][1:], board+" router arguments differ"
