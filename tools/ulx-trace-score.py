import hashlib
import json
import os
import shutil
import sys
from collections import Counter
from pathlib import Path
root = Path.cwd()
sys.path.insert(0, str(root/"tools"))
import kicad_roundtrip as rt
import pcbnew
arm = os.environ["ULX_ARM"]
board = "ulx3s"
out = root/"evidence"/board
out.mkdir(exist_ok=True, parents=True)
exe = root/"build"/"hyperroute"
src = root/"bench"/"corpus"/"krt"/(board+".kicad_pcb")
row = rt.run(str(src), str(out), str(exe), ["--large-pages"], keep_pours=False, route_timeout=1200)
if row.get("error") or row["timed_out"] or row["router"]["stopped_early"]:
    raise ValueError(row.get("error","routing incomplete"))
rr = row["router"]
sha = lambda p: hashlib.sha256(p.read_bytes()).hexdigest()
rec = dict(arm=arm,board=board,kicad=pcbnew.Version(),source_sha=sha(src),dsn_sha=sha(out/(board+".dsn")),exe_sha=sha(exe),
           ses_sha=sha(out/(board+".ses")),native=row["score"],gaps=row["drc"]["unconnected_nets"],
           missing={v["net"]:v["missing"] for v in rr["unrouted_details"]},
           router=[rr["connections_routed"],rr["connections"]],drc=len(row["new_violations"]),
           new_violations=row["new_violations"],expansions=rr["expansions"])
dest = root/"counts"/arm
dest.mkdir(exist_ok=True,parents=True)
(dest/"result.json").write_text(json.dumps(rec,indent=2)+"\n")
for name in ["ulx-state.tsv","ulx-victims.tsv"]:
    shutil.copyfile(root/name, dest/name)
if arm in ("main","alias"):
    expected = (609,645,867,20,517951907) if arm=="main" else (605,609,831,17,502798015)
    got = (row["score"]["routed"],*rec["router"],rec["drc"],rec["expansions"])
    if got!=expected:
        raise ValueError((got,expected))
    expected_ses=json.loads((root/"archive"/arm/board/"result.json").read_text())
    if rec["ses_sha"]!=expected_ses["ses_sha256"] or rec["dsn_sha"]!=expected_ses["dsn_sha256"]:
        raise ValueError("archived control did not reproduce its input/session")
print(arm,rec["native"],rec["router"],rec["drc"],flush=True)
