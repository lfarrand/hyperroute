"""Check the common session once: every accepted trial has the same SES hash."""
import json
import os
from pathlib import Path
import sys

OUT = Path(__file__).resolve().parent
sys.path.insert(0, str(OUT.parents[2] / "tools"))
import kicad_roundtrip as kr

board = "D:/hr-item16-demos/video/video.kicad_pcb"
os.environ["PATH"] = str(Path(sys.executable).parent) + os.pathsep + os.environ["PATH"]
baseline = kr.drc(board, str(OUT / "before.drc.json"))
routed = str(OUT / "checked.kicad_pcb")
kr.import_ses(board, sys.argv[1], routed)
after = kr.drc(routed, str(OUT / "after.drc.json"))
new = kr.new_violations(after, baseline)
result = dict(before_violations=baseline["violations"], after_violations=after["violations"], new_violations=len(new),
              before_unconnected=baseline["unconnected"], after_unconnected=after["unconnected"])
(OUT / "drc.json").write_text(json.dumps(result, indent=2))
assert not new, result
