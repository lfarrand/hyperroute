"""Record native copper layers and DRC item details without redistributing the board."""
import collections
import hashlib
import json
import pathlib
import sys
import pcbnew
sys.path.insert(0, "source/tools")
import kicad_roundtrip as kr

def load(path):
    return json.loads(pathlib.Path(path).read_text())

root = pathlib.Path("out")
stem = "glasgow_revC"
board = pcbnew.LoadBoard(str(root / (stem + ".routed.kicad_pcb")))
tracks = collections.Counter()
spans = collections.Counter()
for item in board.GetTracks():
    if item.GetClass() == "PCB_VIA":
        spans[f"{board.GetLayerName(item.TopLayer())} to {board.GetLayerName(item.BottomLayer())}"] += 1
    else:
        tracks[board.GetLayerName(item.GetLayer())] += 1
row, = load("evidence/bench.json")
report = load(root / (stem + ".route.json"))
assert not row.get("error") and not row["timed_out"] and not report["stopped_early"]
details = load(root / (stem + ".routed.drc.json"))["violations"]
counts = collections.Counter(row["new_violations"])
new = []
for violation in details:
    key = kr.violation_signature(violation)
    if counts[key]:
        counts[key] -= 1
        new.append(violation)
assert not any(counts.values())
summary = dict(score=row["score"], new_violations=new, copper=row["copper"], tracks_by_layer=tracks,
               vias_by_span=spans, expansions=report["expansions"], router_routed=report["connections_routed"],
               no_terminal_notes=[n for n in report["notes"] if "has no legal grid terminal" in n],
               hashes={p.name: hashlib.sha256(p.read_bytes()).hexdigest()
                       for p in (root / (stem + ext) for ext in (".dsn", ".ses", ".routed.drc.json", ".unrouted.drc.json"))})
pathlib.Path("evidence/native.json").write_text(json.dumps(summary, indent=2))
print({k: v for k, v in summary.items() if k != "no_terminal_notes"})
