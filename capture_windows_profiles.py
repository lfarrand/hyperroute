import json
from pathlib import Path
import os
from collections import Counter
import hashlib
import sys
import pcbnew
from native_contacts import report_views, difference, copper, key
from graphics_verdict import native_contacts_on_graphics, geometry_hash
sys.path.insert(0, str(Path.cwd() / "tools"))
import kicad_roundtrip as rt

dest = Path(__file__).parent
base = Path(os.environ["HR_ARCHIVED_BOARDS"])
imports = Path(os.environ["HR_ARCHIVED_ULX3S_IMPORTS"])
rows = json.loads((dest/"windows-ids.json").read_text())
for name, pc in rows.items():
    pcb = base / (name + ".kicad_pcb")
    source = base / (name + ".unrouted.drc.json")
    before = json.loads(source.read_text(encoding="utf-8"))["violations"]
    left, _ = report_views(before, copper(pcbnew.LoadBoard(str(pcb))))
    pc["stripped_signatures_sha256"] = hashlib.sha256(key(sorted(map(rt.violation_signature,before))).encode()).hexdigest()
    pc["stripped_physical_sha256"] = hashlib.sha256(key(sorted(left["physical"].items())).encode()).hexdigest()
    pc["profiles"] = {}
    pairs = [("windows",base/(name+".routed.kicad_pcb"),base/(name+".routed.drc.json"))]
    if name == "ulx3s":
        pairs += [(s,imports/(s+".kicad_pcb"),imports/(s+".json")) for s in ("reimport-1","reimport-2","reimport-3")]
    for tag, board, report in pairs:
        after = json.loads(report.read_text(encoding="utf-8"))["violations"]
        native = pcbnew.LoadBoard(str(board))
        geometry = copper(native)
        right,_ = report_views(after, geometry)
        pc["profiles"][tag] = dict(views={k:difference(left[k],right[k]) for k in left},
            contacts=native_contacts_on_graphics(native,set(pc["target_graphics"]),geometry),
            copper_sha256=geometry_hash(geometry),
            report_sha256=hashlib.sha256(report.read_bytes()).hexdigest(),
            board_sha256=hashlib.sha256(board.read_bytes()).hexdigest())
(dest/"windows-views.json").write_text(json.dumps(rows,indent=2)+"\n", encoding="utf-8")
