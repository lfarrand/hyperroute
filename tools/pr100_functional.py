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

name = sys.argv[1]
out = root / "evidence" / name
out.mkdir()
work = root / "work" / name
side = os.environ["SIDE"]
src = root / "bench/corpus/krt" / (name + ".kicad_pcb")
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
if name == "esp_prog":
    previously_hit = "a66154ca-f352-4c46-85cc-f8f40e022877"
    other = "2d155a1a-f657-42da-b8d5-213c35dcb349"
    baseline, expected_total, expected_types = 1, 6, {"clearance": 2}
else:
    previously_hit = "21cf6b4c-e743-45c8-845d-22fe3575b9e2"
    other = "a2d75067-fbca-4c65-865e-f568533b472c"
    baseline, expected_total, expected_types = 283, 20, {"clearance": 4, "hole_clearance": 2}
def touching(uuid):
    return [v for v in added if any(i.get("uuid") == uuid for i in v["items"])]
hits = touching(previously_hit)
other_hits = touching(other)

report = row["router"]
result = dict(board=name, side=side, kicad=pcbnew.Version(), board_sha256=sha(src), exe_sha256=sha(exe),
              dsn_sha256=sha(work/(name+".dsn")), ses_sha256=sha(work/(name+".ses")),
              connections=report["connections"], routed=report["connections_routed"], score=row["score"],
              expansions=report["expansions"], baseline=row["unrouted_baseline"]["violations"],
              new_drc=dict(Counter(v["type"] for v in added)), target_uuid=previously_hit, target_hits=dict(Counter(v["type"] for v in hits)),
              second_uuid=other, second_hits=dict(Counter(v["type"] for v in other_hits)),
              timed_out=row["timed_out"], router_exit=row["router_exit"])
print(json.dumps(result, indent=2))
(out/"result.json").write_text(json.dumps(result, indent=2)+"\n")
(out/"new-drc.json").write_text(json.dumps(added, indent=2)+"\n")
for f in work.iterdir():
    if f.suffix in (".dsn", ".ses", ".json"): shutil.copyfile(f,out/f.name)
assert result["baseline"] == baseline and len(added) == len(row["new_violations"])
assert not other_hits, "the other physical pad acquired a DRC violation"
if name == "esp_prog":
    assert result["score"]["routed"] == result["score"]["connections"] == 46
if side == "main":
    assert result["target_hits"] == expected_types and len(added) == expected_total
else:
    assert not hits and len(added) <= expected_total
