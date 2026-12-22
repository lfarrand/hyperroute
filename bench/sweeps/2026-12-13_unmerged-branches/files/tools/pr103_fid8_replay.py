"""Match the archived SES digest before identifying the replayed DRC pair."""
import collections
import hashlib
import json
import pathlib
import sys
import pcbnew
sys.path.insert(0, "source/tools")
import kicad_roundtrip as kr

def load(p):
    return json.loads(pathlib.Path(p).read_text())

def digest(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()

def xy(point):
    return [int(point.x), int(point.y)]

def native_item(item):
    kind = item.GetClass()
    desc = {"class": kind, "uuid": item.m_Uuid.AsString(), "net": item.GetNetname(),
            "layer": item.GetLayerName(), "position_nm": xy(item.GetPosition())}
    if kind == "PAD":
        desc.update(footprint=item.GetParentFootprint().GetReference(), number=item.GetNumber())
    elif kind == "PCB_VIA":
        desc.update(diameter_by_layer_nm={board.GetLayerName(l): item.GetWidth(l) for l in board.GetEnabledLayers().CuStack() if item.IsOnLayer(l)}, drill_nm=item.GetDrillValue(),
                    span=[board.GetLayerName(item.TopLayer()), board.GetLayerName(item.BottomLayer())])
    else:
        desc.update(width_nm=item.GetWidth(), start_nm=xy(item.GetStart()), end_nm=xy(item.GetEnd()))
    return desc

old = load("historical/glasgow-summary.json")
row, = load("evidence/bench.json")
stem = pathlib.Path("bench-out/glasgow_revC")
ses = stem.with_suffix(".ses")
baseline = stem.with_suffix(".unrouted.drc.json")
after = stem.with_suffix(".routed.drc.json")
board = pcbnew.LoadBoard(str(stem.with_suffix(".routed.kicad_pcb")))
original = pcbnew.LoadBoard("source/bench/corpus/krt/glasgow_revC.kicad_pcb")
report = load(stem.with_suffix(".route.json"))
ref, = old["determinism"]["rows"]
ref_uuid = "b1ba89ce-7dfb-4149-877c-f2f327f505e7"
def indexed(b):
    return {i.m_Uuid.AsString(): i for i in [*b.GetPads(), *b.GetTracks()]}
items, before = indexed(board), indexed(original)
remaining = collections.Counter(row["new_violations"])
details = []
for v in load(after)["violations"]:
    sig = kr.violation_signature(v)
    if remaining[sig]:
        remaining[sig] -= 1
        details.append({"native_drc": v,
                        "objects": [dict(native_item(items[i["uuid"]]), present_on_source=i["uuid"] in before)
                                    for i in v["items"]]})
record = {"source": "cf2d5beedaa0305e9ae7b8e31b86bfe6b7f755a6", "kicad": pcbnew.Version(),
          "source_run": 45238762397, "historical_ses_sha256": ref["sha256"], "replay_ses_sha256": digest(ses),
          "score": row["score"], "router_routed": report["connections_routed"], "expansions": report["expansions"],
          "searches": report["searches"], "violations": details, "drc_sha256": [digest(baseline), digest(after)]}
pathlib.Path("evidence/fid8-replay.json").write_text(json.dumps(record, indent=2))
print(json.dumps(record, indent=2))
assert not row["timed_out"] and not row.get("error") and not report["stopped_early"]
assert old["determinism"]["failures"] == [] and ref["ok"]
assert digest(ses) == ref["sha256"] == "9c0fc9fe7a0863c55aa42b25e747c0c311e3ec72979f7f9ebbe4e11ea32c49c4"
assert [report[k] for k in ("connections_routed", "expansions", "searches")] == [ref[k] for k in ("connections_routed", "expansions", "searches")]
assert (row["score"]["routed"], row["score"]["connections"]) == (old["kicad_routed"], old["kicad_connections"])
assert not any(remaining.values()) and sorted(v["native_drc"]["type"] for v in details) == ["clearance", "solder_mask_bridge"]
pairs = [{i["uuid"] for i in v["objects"]} for v in details]
assert pairs[0] == pairs[1] and len(pairs[0]) == 2 and ref_uuid in pairs[0]
assert native_item(items[ref_uuid])["footprint"] == "FID8"
peer, = pairs[0] - {ref_uuid}
assert peer not in before and items[peer].GetClass() in ("PCB_TRACK", "PCB_ARC", "PCB_VIA")
