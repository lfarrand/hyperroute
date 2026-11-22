"""Seeded-order experiment: route the nets HyperRoute leaves incomplete FIRST and alone, keep that
copper as existing wiring, then route the rest with the default settings. KiCad counts and checks.
usage: seeded.py NAME STRIPPED.kicad_pcb STRIPPED.dsn ROUTER NET[,NET...] [extra router args for stage 2]"""
import sys, os, json, subprocess
import os; sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "..", "tools"))
import kicad_roundtrip as k
name, board, dsn, router, nets = sys.argv[1:6]; extra = sys.argv[6:]
pcbnew = k._pcbnew()
rules = k.project_rules(board)
base_unc = k.unconnected_count(board)
s1 = f"{name}.s1.ses"
subprocess.run([router, "--input", dsn, "--output", s1, "--report", f"{name}.s1.json", "--only-nets", nets] + rules, check=False, capture_output=True)
b1 = f"{name}.s1.kicad_pcb"; k.import_ses(board, s1, b1)
d2 = f"{name}.s2.dsn"; k.export_dsn(pcbnew, pcbnew.LoadBoard(b1), d2)
p = subprocess.run([router, "--input", d2, "--output", f"{name}.s2.ses", "--report", f"{name}.s2.json", "--explain-unrouted"] + rules + extra, capture_output=True, text=True)
b2 = f"{name}.s2.kicad_pcb"; k.import_ses(b1, f"{name}.s2.ses", b2)
unc = k.unconnected_count(b2)
base = k.drc(board, f"{name}.base.drc.json"); routed = k.drc(b2, f"{name}.s2.drc.json")
r1 = json.load(open(f"{name}.s1.json")); r2 = json.load(open(f"{name}.s2.json"))
out = {"board": name, "rules": rules, "stage1_unrouted": r1.get("unrouted_nets"), "seed_nets": nets, "stage1_routed": [r1["connections_routed"], r1["connections"]],
       "kicad_connections": base_unc, "kicad_routed": base_unc - unc, "kicad_unconnected": unc,
       "violations_stripped": base.get("violations"), "violations_routed": routed.get("violations"),
       "stage2_expansions": r2["expansions"], "stage1_expansions": r1["expansions"],
       "stage2_unrouted": [(n["net"], n["missing"], n["reasons"]) for n in r2.get("unrouted_details") or []]}
print(json.dumps(out)); json.dump(out, open(f"{name}.result.json", "w"), indent=1)
