"""Compare one combined native route to the retained #103-only Glasgow result."""
import collections
import hashlib
import json
import math
import pathlib
import sys

import pcbnew as k

sys.path.insert(0, "source/tools")
import kicad_roundtrip as kr

def load(p):
    return json.loads(pathlib.Path(p).read_text())

def sha(data):
    return hashlib.sha256(data).hexdigest()

uid = "b1ba89ce-7dfb-4149-877c-f2f327f505e7"
net = "/IO_Banks/Z11_N"
layer = k.F_Cu
control = load("control/native.json")
replay = load("history/fid8-replay.json")
base, = load("control/bench.json")
row, = load("evidence/bench.json")
assert row.get("error") is None and not row["timed_out"] and not row["router"]["stopped_early"]
assert replay["historical_ses_sha256"] == replay["replay_ses_sha256"] == control["hashes"]["glasgow_revC.ses"] == "9c0fc9fe7a0863c55aa42b25e747c0c311e3ec72979f7f9ebbe4e11ea32c49c4"
assert base["score"] == control["score"] == replay["score"]
assert {v["type"] for v in control["new_violations"]} == {"clearance", "solder_mask_bridge"}
assert all(any(i["uuid"] == uid for i in v["items"]) for v in control["new_violations"])
assert [base["router"][x] for x in ("connections_routed","expansions","searches")] == [791,251218556,28397]
assert pathlib.Path("control/source.txt").read_text().splitlines()[0] == "23b06be8545568f9b93c338a4311c935632461e6"
stem = pathlib.Path("out/glasgow_revC")
dsn = stem.with_suffix(".dsn").read_bytes()
lines = dsn.splitlines(keepends=True)
records = [line for line in lines if line.lstrip().startswith(b"(constant HR_PAD_V1_")]
plain = b"".join(line for line in lines if not line.lstrip().startswith(b"(constant HR_PAD_V1_"))
record, = [l.decode().strip() for l in records if uid.encode() in l]
board = k.LoadBoard(str(stem.with_suffix(".routed.kicad_pcb")))
pad, = [p for p in board.GetPads() if p.m_Uuid.AsString() == uid]
assert pad.GetShape(layer) == k.PAD_SHAPE_CIRCLE and pad.GetSize(layer).x == pad.GetSize(layer).y == 500000
assert pad.GetLocalClearance() == 250000
assert record == '(constant HR_PAD_V1_' + uid + ' "(250 - (circle 0 500 78600 -90400))")'

def gap(a,b,width):
    c = pad.ShapePos(layer)
    dx,dy = b[0]-a[0], b[1]-a[1]
    den = dx*dx + dy*dy
    u = min(1,max(0,((c.x-a[0])*dx + (c.y-a[1])*dy)/den)) if den else 0
    return math.hypot(c.x-a[0]-u*dx,c.y-a[1]-u*dy) - (width+pad.GetSize(layer).x)/2

def xy(v):
    return (v.x,v.y)

def describe(t):
    if t.GetClass()=="PCB_VIA":
        a=b=xy(t.GetPosition())
        w=t.GetWidth(layer)
    else:
        assert t.GetClass()=="PCB_TRACK"
        a,b,w=xy(t.GetStart()),xy(t.GetEnd()),t.GetWidth()
    return {"net":t.GetNetname(),"class":t.GetClass(),"start_nm":a,"end_nm":b,"width_nm":w,"copper_gap_nm":gap(a,b,w)}

track, = [i for i in replay["violations"][0]["objects"] if i["class"]=="PCB_TRACK"]
oldgap = gap(track["start_nm"],track["end_nm"],track["width_nm"])
assert round(oldgap/1e6,4)==0.2157
front=[describe(t) for t in board.GetTracks() if t.IsOnLayer(layer)]
nearest=min(front,key=lambda x:x["copper_gap_nm"])
same_net=[t for t in front if t["net"]==net]
assert board.BuildConnectivity()
pads={p.GetParentFootprint().GetReference()+"-"+p.GetNumber():p for p in board.GetPads() if p.GetNetname()==net}
assert set(pads)=={"U30-K1","J5-3"}
queue=[pads["U30-K1"]]
seen=set()
while queue:
    item=queue.pop()
    identity=item.m_Uuid.AsString()
    if identity in seen:
        continue
    seen.add(identity)
    queue.extend(i for i in board.GetConnectivity().GetConnectedItems(item) if i.GetNetname()==net and i.m_Uuid.AsString() not in seen)
connected=pads["J5-3"].m_Uuid.AsString() in seen
remaining=collections.Counter(row["new_violations"])
new=[]
for v in load(stem.with_suffix(".routed.drc.json"))["violations"]:
    sig=kr.violation_signature(v)
    if remaining[sig]:
        remaining[sig]-=1
        new.append(v)
assert not any(remaining.values())
result=dict(control_source=pathlib.Path("control/source.txt").read_text().splitlines(),source=pathlib.Path("evidence/source.txt").read_text().splitlines(),
            record=record,exported_floor_records=len(records),dsn=sha(dsn),dsn_without_floor_records=sha(plain),control_dsn=control["hashes"]["glasgow_revC.dsn"],
            historical_track=track,historical_copper_gap_nm=oldgap,nearest_front_copper=nearest,
            nearest_front_on_net=min(same_net,key=lambda x:x["copper_gap_nm"]) if same_net else None,
            pins=sorted(pads),pins_connected=connected,new_native_violations=new,control_score=control["score"],score=row["score"],
            router_routed=row["router"]["connections_routed"],expansions=row["router"]["expansions"],searches=row["router"]["searches"],
            no_terminal_notes=sum("has no legal grid terminal" in n for n in row["router"].get("notes",[])),
            control_ses=control["hashes"]["glasgow_revC.ses"],ses=sha(stem.with_suffix(".ses").read_bytes()))
pathlib.Path("evidence/comparison.json").write_text(json.dumps(result,indent=2))
print(json.dumps(result,indent=2))
assert result["dsn_without_floor_records"]==result["control_dsn"]
assert connected and nearest["copper_gap_nm"] >= pad.GetLocalClearance()
assert not new, "Glasgow still has a new native DRC violation"
