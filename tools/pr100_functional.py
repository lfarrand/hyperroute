import hashlib
import json
import os
import shutil
import sys
from collections import Counter
from pathlib import Path

root = Path.cwd()
sys.path.insert(0, str(root / "tools"))
import kicad_roundtrip as rt
import pcbnew

out = root / "evidence"
work = root / "work"
side = os.environ["SIDE"]
src = root / "bench/corpus/krt/ulx3s.kicad_pcb"
exe = root / "build/hyperroute"
row = rt.run(str(src), str(work), str(exe), ["--large-pages"], keep_pours=False)
assert not row.get("error") and not row["timed_out"], row.get("router_stderr")
def sha(f):
    return hashlib.sha256(f.read_bytes()).hexdigest()

# Subtract baseline violations with their multiplicities, then identify the physical pad.
remaining = Counter(row["unrouted_baseline"]["signatures"])
raw = json.loads(Path(row["drc"]["report"]).read_text())
added = []
for v in raw["violations"]:
    sig = rt.violation_signature(v)
    if remaining[sig]:
        remaining[sig] -= 1
    else:
        added.append(v)
bat = {"a2d75067-fbca-4c65-865e-f568533b472c", "21cf6b4c-e743-45c8-845d-22fe3575b9e2"}
hits = [v for v in added if any(i.get("uuid") in bat for i in v["items"])]
report = row["router"]
result = dict(side=side, kicad=pcbnew.Version(), board_sha256=sha(src), exe_sha256=sha(exe),
              dsn_sha256=sha(work/"ulx3s.dsn"), ses_sha256=sha(work/"ulx3s.ses"),
              connections=report["connections"], routed=report["connections_routed"], score=row["score"],
              expansions=report["expansions"], baseline=row["unrouted_baseline"]["violations"],
              new_drc=dict(Counter(v["type"] for v in added)), bat1=dict(Counter(v["type"] for v in hits)),
              timed_out=row["timed_out"], router_exit=row["router_exit"])
print(json.dumps(result, indent=2))
(out/"result.json").write_text(json.dumps(result, indent=2)+"\n")
(out/"new-drc.json").write_text(json.dumps(added, indent=2)+"\n")
for f in work.iterdir():
    if f.suffix in (".dsn", ".ses", ".json"): shutil.copyfile(f,out/f.name)
assert result["baseline"] == 283 and len(added) == len(row["new_violations"])
if side == "main":
    assert result["bat1"] == {"hole_clearance":2, "clearance":4} and len(added) == 20
else:
    assert not hits and len(added) <= 20
