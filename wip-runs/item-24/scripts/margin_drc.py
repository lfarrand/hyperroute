#!/usr/bin/python3
"""Is the other router's copper inside our margin? Copy its routed board with every net class
clearance (and the board minimum) raised by ADD mm, run KiCad's DRC, list clearance violations.
usage: margin_drc.py ROUTED.kicad_pcb OUTDIR ADD_MM"""
import json, os, shutil, subprocess, sys
routed, outdir, add = sys.argv[1], sys.argv[2], float(sys.argv[3])
os.makedirs(outdir, exist_ok=True)
stem = os.path.splitext(routed)[0]
dst = os.path.join(outdir, "board")
shutil.copyfile(routed, dst + ".kicad_pcb")
if os.path.exists(stem + ".kicad_dru"): shutil.copyfile(stem + ".kicad_dru", dst + ".kicad_dru")
pro = json.load(open(stem + ".kicad_pro"))
cl = []
for c in pro["net_settings"]["classes"]:
    if "clearance" in c:
        cl.append((c.get("name"), c["clearance"])); c["clearance"] = round(c["clearance"] + add, 6)
rules = pro["board"]["design_settings"]["rules"]
rules["min_clearance"] = round(rules.get("min_clearance", 0) + add, 6)
json.dump(pro, open(dst + ".kicad_pro", "w"))
rep = dst + ".drc.json"
p = subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json", "--severity-all", "-o", rep, dst + ".kicad_pcb"], capture_output=True, text=True)
r = json.load(open(rep))
types = {}
rows = []
for v in r.get("violations", []):
    types[v["type"]] = types.get(v["type"], 0) + 1
    if v["type"] == "clearance":
        rows.append({"desc": v["description"], "items": [i["description"] for i in v["items"]], "pos": v["items"][0].get("pos")})
print(json.dumps({"classes_before": cl, "add_mm": add, "exit": p.returncode, "types": types, "clearance": rows}, indent=1))
