import json
from pathlib import Path
import sys

out = Path(__file__).resolve().parent
sys.path.insert(0, str(out.parents[2] / "tools"))
import kicad_roundtrip as kr

board = "D:/hr-item16-demos/video/video.kicad_pcb"
baseline = kr.drc(board, str(out/"before.drc.json"))
routed = str(out/"checked.kicad_pcb")
kr.import_ses(board,sys.argv[1],routed)
after = kr.drc(routed,str(out/"after.drc.json"))
new = kr.new_violations(after,baseline)
summary = dict(before=baseline["violations"],after=after["violations"],new_violations=len(new),
               before_unconnected=baseline["unconnected"],after_unconnected=after["unconnected"])
(out/"drc.json").write_text(json.dumps(summary,indent=2))
assert not new, summary
