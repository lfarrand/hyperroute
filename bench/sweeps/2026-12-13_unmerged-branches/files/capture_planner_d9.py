from collections import Counter
from pathlib import Path
import hashlib, json, sys
import pcbnew
from native_contacts import copper, difference, key, report_views, sha
from graphics_verdict import adjudicate, repaired

dest=Path(__file__).parent
planner=Path("D:/hr-item29-9557422-20261123-191858/krt-on")
default=Path("D:/hr-krt-9557422-2026-11-23/boards")
graphic_id="54576c0f-86b5-4e25-8667-63c0707c74c0"
track_id="5ef4c723-390f-4407-90ec-12a632434468"

def d9(pair):
    return {w:n for w,n in pair.items() if any(i[0]=="fixed" and i[1]==graphic_id for i in json.loads(w)[2])}

def first_collision(shape, trace):
    lo,hi=0,200000
    assert not shape.Collide(trace,lo) and shape.Collide(trace,hi)
    while lo+1<hi:
        mid=(lo+hi)//2
        if shape.Collide(trace,mid):hi=mid
        else:lo=mid
    return hi

result={"board":"ulx3s","kicad":pcbnew.Version(),"d9_uuid":graphic_id,"samples":{}}
for mode,folder in [("planner_on",planner),("filed_default",default)]:
    sides=[]
    for label,board_ext,report_ext in [("stripped",".kicad_pcb",".unrouted.drc.json"),("routed",".routed.kicad_pcb",".routed.drc.json")]:
        board_path=folder/("ulx3s"+board_ext)
        report=folder/("ulx3s"+report_ext)
        b=pcbnew.LoadBoard(str(board_path));geometry=copper(b)
        violations=json.loads(report.read_text(encoding="utf-8"))["violations"]
        views,shorts=report_views(violations,geometry)
        sides.append((Counter(d9(views["physical"])),geometry,sha(board_path),sha(report)))
    where,geometry,b_hash,r_hash=sides[1]
    sample=dict(stripped_d9_count=sum(sides[0][0].values()),routed_d9_count=sum(where.values()),
                physical_d9_difference=difference(sides[0][0],where),stripped_board_sha256=sides[0][2],
                stripped_report_sha256=sides[0][3],routed_board_sha256=b_hash,routed_report_sha256=r_hash,
                ses_sha256=sha(folder/"ulx3s.ses"))
    if mode=="planner_on":
        d9_fp=next(f for f in b.GetFootprints() if f.GetReference()=="D9")
        g=next(g for g in d9_fp.GraphicalItems() if g.m_Uuid.AsString()==graphic_id)
        t=next(t for t in b.GetTracks() if t.m_Uuid.AsString()==track_id)
        assert g.GetLayer()==t.GetLayer()==pcbnew.B_Cu and g.GetNetCode()==0 and t.GetNetname()=="+5V"
        a=g.GetEffectiveShape(pcbnew.B_Cu); c=t.GetEffectiveShape(pcbnew.B_Cu)
        hit=next(v for v in violations if set(i["uuid"] for i in v["items"])=={graphic_id,track_id})
        sample.update(native_violation=hit,track=geometry[track_id],track_length_nm=t.GetLength(),
                      physical_copper_contact=a.Collide(c,0),violates_200um=a.Collide(c,200000),
                      first_colliding_clearance_nm=dict(graphic_to_track=first_collision(a,c),track_to_graphic=first_collision(c,a)))
        signature,=sample["physical_d9_difference"]["only_right"]
        trace=geometry[track_id]
    else:
        sample["same_track_geometry_count"]=sum(shape==trace for shape in geometry.values())
    result["samples"][mode]=sample
assert result["samples"]["filed_default"]["physical_d9_difference"]=={"only_left":{},"only_right":{}}
added=result["samples"]["planner_on"]["physical_d9_difference"]
assert added=={"only_left":{},"only_right":{signature:1}}
# Hold the rule and count fixed and substitute the actual D9 physical witness
# for one of the residual BAT1 clearance witnesses in a graphics-only control.
pc=json.loads((dest/"windows-views.json").read_text())["ulx3s"]
ref=pc["profiles"]["windows"]
targets=set(pc["target_graphics"])
test={"views":{v:{d:{w:n for w,n in pairs.items() if not repaired(w,v,"graphics",targets,pc["pad"])}
                 for d,pairs in dirs.items()} for v,dirs in ref["views"].items()},
      "native_graphic_contacts":{uuid:{} for uuid in targets},"copper_sha256":ref["copper_sha256"]}
valid=adjudicate(test,{"windows":ref},"graphics",targets,pc["pad"])
assert valid["matching_controls"]==["windows"]
for view in test["views"].values():
    added=view["only_right"]
    old=next(w for w in added if json.loads(w)[0]=="clearance" and pc["pad"] in w)
    added[old]-=1
    if not added[old]:del added[old]
    added[signature]=1
bad=adjudicate(test,{"windows":ref},"graphics",targets,pc["pad"])
assert not bad["matching_controls"]
result["scorer_probe"]={"scorer":"6ca5b94706efc58ef3f659f7d34d21098da94611","source":"constructed equal-count substitution using one measured D9 witness","before":valid,"after":bad}
result["router_provenance"]=json.loads((planner.parent/"binary-provenance.json").read_text())["source"]
(dest/"ulx3s-planner-d9.json").write_text(json.dumps(result,indent=2)+"\n")
print(json.dumps({k:{j:v for j,v in row.items() if j in ("stripped_d9_count","routed_d9_count","track","track_length_nm","physical_copper_contact","first_colliding_clearance_nm","same_track_geometry_count")} for k,row in result["samples"].items()}))
