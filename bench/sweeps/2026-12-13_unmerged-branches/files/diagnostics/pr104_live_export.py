import json
from pathlib import Path
import re
import sys

root = Path.cwd()
sys.path.insert(0, str(root / "tools"))
sys.path.insert(0, str(root / "bench/sweeps/2026-11-23_krt-drc-reproduction"))
sys.path.insert(0, str(root / "bench/sweeps/2026-11-23_per-pad-clearance-qualification"))
import kicad_roundtrip as rt
import native_inputs as ni
import reproduce

out = Path("evidence")
out.mkdir()
fixtures = reproduce.verify_fixtures(str(out / "fixtures"))
for name, row in fixtures.items():
    case = out / "fixtures" / name
    board = rt._pcbnew().LoadBoard(str(case / (name + ".kicad_pcb")))
    row["tagged_zones"] = sum(rt._temporary_graphic_zone(z) for z in board.Zones())
    row["graphics"] = sorted(re.findall(r'\(keepout "(kr_graphic\|[^"]+)"', (case / (name + ".dsn")).read_text()))
(out / "fixtures.json").write_text(json.dumps(fixtures, indent=2))
stripped, _ = rt.prepare("bench/corpus/krt/esp_prog.kicad_pcb", str(out))
stripped = Path(stripped)
rp = out / "esp_prog.unrouted.drc.json"
rt.drc(str(stripped), str(rp))
board, = rt.sexpr_parse(stripped.read_text())
zones = []
for zone in ni.nodes(board, "zone"):
    names, uuids = ni.nodes(zone, "name"), ni.nodes(zone, "uuid")
    if ni.nodes(zone, "keepout") and len(names) == len(uuids) == 1 and names[0][1] == rt.TMP_KEEPOUT + ":" + uuids[0][1]:
        zone.remove(uuids[0])
        names[0][1] = rt.TMP_KEEPOUT
        zones.append(zone)
esp = {"stripped_structure": ni.digest(sorted(ni.digest(x) for x in board[1:])),
       "stripped_report_profile": ni.report_identity(rp), "tagged_zones": len(zones)}
(out / "esp-pin.json").write_text(json.dumps(esp, indent=2))
print(json.dumps({"fixtures": {n: {k: v[k] for k in ("tagged_zones", "graphics", "new_by_cause", "dsn_has_clearance_1016")} for n, v in fixtures.items()}, "esp_prog": esp}, indent=2))
