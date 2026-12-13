from pathlib import Path
import hashlib
import json
import os
import sys

arm = sys.argv[1]
root = Path.cwd()
source = root / "combined" if arm == "ulx3s-combined" else root
sys.path.insert(0, str(source / "tools"))
import bench
import kicad_roundtrip as rt


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(board, name, mask, glyph_boxes=False):
    os.environ["KR_DIAGNOSTIC_ISOLATED_MASK"] = mask
    os.environ["KR_DIAGNOSTIC_COPPER_TEXT_BBOX"] = "1" if glyph_boxes else ""
    output = root / "evidence" / board.stem / name
    result = rt.run(str(board), str(output), str(root / "build" / "hyperroute"),
                    ["--large-pages", "--threads", "2"], route_timeout=1200)
    if result.get("error") or result.get("timed_out") or result.get("router_exit") not in (0, 2):
        raise RuntimeError((board, name, result.get("error"), result.get("router_stderr")))
    report = result["router"]
    row = dict(board=board.stem, arm=name, native=result["score"],
               router_routed=report["connections_routed"], router_total=report["connections"],
               expansions=report["expansions"], new_drc=result["new_violations"],
               dsn_sha256=digest(output / (board.stem + ".dsn")),
               ses_sha256=digest(output / (board.stem + ".ses")))
    (output / "comparison.json").write_text(json.dumps(row, indent=2) + "\n")
    print({**row, "new_drc": len(row["new_drc"])}, flush=True)


if arm == "demos-bbox":
    demos = [Path(p) for p in bench.demo_boards()]
    if len(demos) != 8:
        raise RuntimeError(f"Expected eight demos: {demos}")
    for board in demos:
        run(board, "bbox", "bbox")
elif arm == "pic-glyphs":
    board, = [Path(p) for p in bench.demo_boards() if Path(p).stem == "pic_programmer"]
    run(board, "glyph-outlines", "bbox")
    run(board, "glyph-bounding-boxes", "bbox", glyph_boxes=True)
elif arm == "ulx3s-combined":
    board = source / "bench" / "corpus" / "krt" / "ulx3s.kicad_pcb"
    run(board, "current", "")
    run(board, "bbox", "bbox")
else:
    raise ValueError(arm)
