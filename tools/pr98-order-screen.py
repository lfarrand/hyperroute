"""Collect native board scores and position-based DRC witnesses for the PR 98 ordering screen."""
from collections import Counter
import hashlib
import json
from pathlib import Path
import subprocess
import sys

root = Path.cwd()
sys.path.insert(0, str(root / "tools"))
import bench
import kicad_roundtrip as rt
import pcbnew

arm, suite = sys.argv[1:]
corpus = root / "bench/corpus/krt"
boards = [Path(p) for p in bench.demo_boards()] if suite == "demos" else []
if suite == "demos":
    assert len(boards) == 8
    stick = next(p for p in boards if p.stem == "StickHub")
    made = subprocess.check_output([sys.executable, "tools/rule_corpus.py", "rules", str(stick)], text=True).strip()
    boards.append(Path(made))
else:
    boards = [corpus / (n + ".kicad_pcb") for n in ["ulx3s","rp2350_fpga_eensy_prePlane","glasgow_revC","esp_prog"]]
def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()
exe = root / "build/hyperroute"
dest = root / "counts" / arm
dest.mkdir(parents=True, exist_ok=True)
for src in boards:
    out = root / "evidence" / src.stem
    args = [] if suite == "demos" else ["--large-pages"]
    row = rt.run(str(src), str(out), str(exe), args, route_timeout=1800)
    if row.get("error") or row["timed_out"] or row["router"]["stopped_early"]:
        raise ValueError((src.stem, row.get("error"), row.get("timed_out")))
    rr = row["router"]
    drc = json.loads((out / (src.stem + ".routed.drc.json")).read_text())
    new = Counter(row["new_violations"])
    contacts = []
    for v in drc["violations"]:
        sig = rt.violation_signature(v)
        if new[sig] > 0:
            new[sig] -= 1
            contacts.append({"type":v["type"], "items":sorted(
                ((x.get("description"),x.get("pos")) for x in v["items"]), key=lambda x:json.dumps(x,sort_keys=True))})
    assert not any(new.values())
    rec = dict(board=src.stem, arm=arm, commit=subprocess.check_output(["git","rev-parse","HEAD"],text=True).strip(),
               kicad=pcbnew.Version(),args=args,source_sha=digest(src),exe_sha=digest(exe),
               dsn_sha=digest(out/(src.stem+".dsn")),ses_sha=digest(out/(src.stem+".ses")),
               router=[rr["connections_routed"],rr["connections"]],native=row["score"],
               expansions=rr["expansions"],drc=len(row["new_violations"]),contacts=contacts,gaps=row["drc"]["unconnected_nets"])
    (dest / (src.stem + ".json")).write_text(json.dumps(rec,indent=2)+"\n")
    print(arm,src.stem,rec["router"],rec["native"]["routed"],rec["drc"],flush=True)
