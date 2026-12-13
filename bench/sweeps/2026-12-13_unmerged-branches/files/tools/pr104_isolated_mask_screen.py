from pathlib import Path
import json
import os

import kicad_roundtrip as rt

root = Path.cwd()
stickhubs = list(Path("/usr/share/kicad/demos").rglob("StickHub.kicad_pcb"))
if len(stickhubs) != 1:
    raise RuntimeError(f"Expected one installed StickHub demo: {stickhubs}")
corpus = root / "bench" / "corpus" / "krt"
boards = [stickhubs[0], *(corpus / (name + ".kicad_pcb") for name in ("ulx3s", "esp_prog", "watchy"))]
for board in boards:
    for label, mode in (("current", ""), ("exact", "exact"), ("bbox", "bbox")):
        os.environ["KR_DIAGNOSTIC_ISOLATED_MASK"] = mode
        out = root / "evidence" / board.stem / label
        result = rt.run(str(board), str(out), str(root / "build" / "hyperroute"),
                        ["--large-pages", "--threads", "2"], route_timeout=1200)
        if result.get("error") or result.get("timed_out") or result.get("router_exit") not in (0, 2):
            raise RuntimeError((board, label, result.get("error"), result.get("router_stderr")))
        report = result["router"]
        row = dict(board=board.stem, variant=label, score=result["score"],
                   new_violations=len(result["new_violations"]),
                   router_routed=report["connections_routed"], router_total=report["connections"],
                   expansions=report["expansions"], notes=report["notes"])
        (out / "result.json").write_text(json.dumps(row, indent=2) + "\n")
        print({key: value for key, value in row.items() if key != "notes"}, flush=True)
