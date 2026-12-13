"""Audit the recorded Windows comparison without rerouting."""
import collections
import hashlib
import json
import math
from pathlib import Path
import sys

def load(p):
    return json.loads(Path(p).read_text(encoding="utf-8-sig"))

def signed_new(row, kr):
    pending = collections.Counter(row["new_violations"])
    findings = []
    for v in load(row["drc"]["report"])["violations"]:
        key = kr.violation_signature(v)
        if pending[key]:
            findings.append(v)
            pending[key] -= 1
    if any(pending.values()):
        raise ValueError(f"DRC count/identity mismatch on {row['board']}")
    return findings

def glasgow(root, k):
    board = k.LoadBoard(str(root / "krt/glasgow_revC.routed.kicad_pcb"))
    pads = list(board.GetPads())
    fid, = [p for p in pads if p.m_Uuid.AsString() == "b1ba89ce-7dfb-4149-877c-f2f327f505e7"]
    assert fid.GetShape(k.F_Cu) == k.PAD_SHAPE_CIRCLE and fid.GetSize(k.F_Cu).x == fid.GetSize(k.F_Cu).y == 500000
    assert fid.GetLocalClearance() == 250000 and board.BuildConnectivity()
    net = "/IO_Banks/Z11_N"
    terminals = {p.GetParentFootprint().GetReference()+"-"+p.GetNumber():p for p in pads if p.GetNetname()==net}
    assert set(terminals) == {"J5-3","U30-K1"}
    pending = [terminals["J5-3"]]
    seen = set()
    while pending:
        item = pending.pop()
        uuid = item.m_Uuid.AsString()
        if uuid in seen:
            continue
        seen.add(uuid)
        pending.extend(i for i in board.GetConnectivity().GetConnectedItems(item) if i.GetNetname()==net and i.m_Uuid.AsString() not in seen)
    pos = fid.ShapePos(k.F_Cu)
    closest = None
    for t in board.GetTracks():
        if not t.IsOnLayer(k.F_Cu):
            continue
        if t.GetClass()=="PCB_VIA":
            a=b=t.GetPosition()
            width=t.GetWidth(k.F_Cu)
        else:
            assert t.GetClass()=="PCB_TRACK"
            a,b,width=t.GetStart(),t.GetEnd(),t.GetWidth()
        dx,dy=b.x-a.x,b.y-a.y
        length_sq=dx*dx+dy*dy
        u=min(1,max(0,((pos.x-a.x)*dx+(pos.y-a.y)*dy)/length_sq)) if length_sq else 0
        gap=math.hypot(pos.x-a.x-u*dx,pos.y-a.y-u*dy)-(width+500000)/2
        if closest is None or gap<closest["gap_nm"]:
            closest=dict(gap_nm=gap,net=t.GetNetname(),width_nm=width,start_nm=[a.x,a.y],end_nm=[b.x,b.y])
    return dict(nearest_front_copper=closest,pins=sorted(terminals),connected=terminals["U30-K1"].m_Uuid.AsString() in seen)

def main():
    root=Path(sys.argv[1]).resolve()
    sys.path.insert(0,str(root/"source/tools"))
    import pcbnew
    import kicad_roundtrip as kr
    import incremental_check as ic
    baseline=Path("D:/hr-krt-9557422-2026-11-23")
    result={"boards": {}, "holds":[]}
    for suite, prior in (("demos","demo-complete.json"),("krt","run.json")):
        reference={r["board"]:r for r in load(baseline/prior)}
        rows=load(root/(suite+".json"))
        assert len(rows)==len(reference)==(8 if suite=="demos" else 21)
        assert set(reference)=={r["board"] for r in rows}
        for r in rows:
            name=r["board"]
            before=reference[name]
            findings=signed_new(r,kr)
            old=signed_new(before,kr)
            for tag,vs in (("before",old),("after",findings)):
                (root/(name+"."+tag+".new-drc.json")).write_text(json.dumps({"violations":vs},indent=2))
            novel=ic.new_violations_by_place(str(root/(name+".after.new-drc.json")), str(root/(name+".before.new-drc.json")))
            ses=(root/suite/(name+".ses")).read_bytes()
            result["boards"][name]=dict(control=before["score"],candidate=r["score"],
                router=[before["router"]["connections_routed"],r["router"]["connections_routed"]],
                expansions=[before["router"]["expansions"],r["router"]["expansions"]],
                new_drc=[len(old),len(findings)],unmatched_physical_signatures=novel,ses_sha256=hashlib.sha256(ses).hexdigest())
            if novel or len(findings)>len(old) or (name not in {"esp_prog","ulx3s","watchy"} and findings):
                result["holds"].append(name+": reconcile native DRC")
            if r["score"]["routed"]<before["score"]["routed"] or r["score"]["connections"]!=before["score"]["connections"]:
                result["holds"].append(name+": reconcile native connectivity")
    g=result["glasgow"]=glasgow(root,pcbnew)
    if not g["connected"] or g["nearest_front_copper"]["gap_nm"]<250000 or result["boards"]["glasgow_revC"]["candidate"]["routed"]<657:
        result["holds"].append("Glasgow physical/score threshold")
    (root/"per-board-audit.json").write_text(json.dumps(result,indent=2))
    if result["holds"]:
        raise SystemExit("Review the individual findings in per-board-audit.json")

if __name__=="__main__":
    main()
