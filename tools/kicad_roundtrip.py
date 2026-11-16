#!/usr/bin/env python3
"""KiCad round-trip harness for kicad-router.

Uses KiCad's own Python API (pcbnew) and kicad-cli, so results are judged by KiCad itself.

Sub-commands
  prepare BOARD OUTDIR        strip tracks/vias/zones, save <name>.kicad_pcb + export <name>.dsn
  import  BOARD SES OUT       import a Specctra session into BOARD and save as OUT
  drc     BOARD [REPORT]      run kicad-cli DRC, print a JSON summary
  pads    BOARD               dump pad centres (nm, DSN axis convention) as JSON - ground truth for tests
  run     BOARD OUTDIR ROUTER [router args...]
                              prepare -> route -> import -> DRC, prints one JSON summary line

Never modifies BOARD: every output goes to OUTDIR / OUT.
"""
import json
import os
import shutil
import subprocess
import sys
import time


TMP_KEEPOUT = "kr_tmp_keepout"


def _pcbnew():
    import pcbnew  # noqa: imported lazily so --help works without KiCad
    return pcbnew


def prepare(board_path, outdir):
    pcbnew = _pcbnew()
    os.makedirs(outdir, exist_ok=True)
    name = os.path.splitext(os.path.basename(board_path))[0]
    board = pcbnew.LoadBoard(board_path)
    for item in list(board.GetTracks()):
        board.Delete(item)
    for zone in list(board.Zones()):
        # Drop copper pours. Keep rule areas that restrict routing; drop the rest
        # (e.g. placement areas), because KiCad's DSN export writes every rule area
        # as a routing keepout regardless of its "do not allow" flags.
        restricts = zone.GetIsRuleArea() and (zone.GetDoNotAllowTracks() or zone.GetDoNotAllowVias())
        if not restricts:
            board.Delete(zone)
    add_graphic_keepouts(pcbnew, board)
    stripped = os.path.join(outdir, name + ".kicad_pcb")
    dsn = os.path.join(outdir, name + ".dsn")
    if os.path.abspath(stripped) == os.path.abspath(board_path):
        raise SystemExit("refusing to overwrite the input board")
    if not pcbnew.SaveBoard(stripped, board):
        raise SystemExit("SaveBoard failed")
    if not pcbnew.ExportSpecctraDSN(board, dsn):
        raise SystemExit("ExportSpecctraDSN failed")
    # Bring the project's design rules along so DRC judges with the right settings.
    src_stem = os.path.splitext(board_path)[0]
    for ext in (".kicad_pro", ".kicad_dru"):
        if os.path.exists(src_stem + ext):
            shutil.copyfile(src_stem + ext, os.path.join(outdir, name + ext))
    return stripped, dsn


def project_rules(board_path):
    """Router options implied by the KiCad project's board design rules."""
    pro = os.path.splitext(board_path)[0] + ".kicad_pro"
    args = []
    try:
        with open(pro) as f:
            rules = json.load(f)["board"]["design_settings"]["rules"]
    except (OSError, KeyError, ValueError):
        return args
    if "min_copper_edge_clearance" in rules:
        args += ["--edge-clearance-um", str(rules["min_copper_edge_clearance"] * 1000.0)]
    if "min_clearance" in rules:
        args += ["--min-clearance-um", str(rules["min_clearance"] * 1000.0)]
    if "min_hole_clearance" in rules:
        args += ["--hole-clearance-um", str(rules["min_hole_clearance"] * 1000.0)]
    if "min_hole_to_hole" in rules:
        args += ["--hole-to-hole-um", str(rules["min_hole_to_hole"] * 1000.0)]
    return args


def _graphic_items(pcbnew, board):
    """Yield (item, footprint-or-None) for graphics on copper or solder-mask layers."""
    for item in board.GetDrawings():
        yield item, None
    for fp in board.GetFootprints():
        for item in fp.GraphicalItems():
            yield item, fp
        for text in (fp.Reference(), fp.Value()):
            if text.IsVisible():
                yield text, fp


def add_graphic_keepouts(pcbnew, board):
    """KiCad's DSN export omits copper text/graphics and solder-mask openings.

    Represent each as a temporary keepout rule area (its bounding box) on the matching
    copper layer so the router avoids it; import_ses() removes them again. Graphics that
    touch a pad of their own footprint are skipped (they are usually part of that pad).
    Returns the number of keepouts added.
    """
    mask_to_cu = {pcbnew.F_Mask: pcbnew.F_Cu, pcbnew.B_Mask: pcbnew.B_Cu}
    added = 0
    for item, fp in list(_graphic_items(pcbnew, board)):
        layers = []
        for layer in item.GetLayerSet().Seq():
            if pcbnew.IsCopperLayer(layer):
                layers.append(layer)
            elif layer in mask_to_cu:
                layers.append(mask_to_cu[layer])
        if not layers:
            continue
        bb = item.GetBoundingBox()
        if bb.GetWidth() <= 0 and bb.GetHeight() <= 0:
            continue
        if fp is not None and any(pad.GetBoundingBox().Intersects(bb) for pad in fp.Pads()):
            continue
        for layer in set(layers):
            zone = pcbnew.ZONE(board)
            zone.SetIsRuleArea(True)
            zone.SetDoNotAllowTracks(True)
            zone.SetDoNotAllowVias(True)
            zone.SetDoNotAllowPads(False)
            zone.SetDoNotAllowFootprints(False)
            zone.SetLayer(layer)
            zone.SetZoneName(TMP_KEEPOUT)
            outline = zone.Outline()
            outline.NewOutline()
            for x, y in ((bb.GetLeft(), bb.GetTop()), (bb.GetRight(), bb.GetTop()),
                         (bb.GetRight(), bb.GetBottom()), (bb.GetLeft(), bb.GetBottom())):
                outline.Append(int(x), int(y))
            board.Add(zone)
            added += 1
    return added


def import_ses(board_path, ses_path, out_path):
    pcbnew = _pcbnew()
    if os.path.abspath(out_path) == os.path.abspath(board_path):
        raise SystemExit("refusing to overwrite the input board")
    board = pcbnew.LoadBoard(board_path)
    if not pcbnew.ImportSpecctraSES(board, ses_path):
        raise SystemExit("ImportSpecctraSES failed")
    for zone in list(board.Zones()):
        if zone.GetZoneName() == TMP_KEEPOUT:
            board.Delete(zone)
    if not pcbnew.SaveBoard(out_path, board):
        raise SystemExit("SaveBoard failed")
    return out_path


def drc(board_path, report=None):
    report = report or os.path.splitext(board_path)[0] + ".drc.json"
    subprocess.run(["kicad-cli", "pcb", "drc", "--format", "json", "--severity-error",
                    "--output", report, board_path],
                   check=False, capture_output=True, text=True)
    with open(report) as f:
        data = json.load(f)
    by_type = {}
    for v in data.get("violations", []):
        by_type[v["type"]] = by_type.get(v["type"], 0) + 1
    return {
        "violations": len(data.get("violations", [])),
        "violation_types": by_type,
        "unconnected": len(data.get("unconnected_items", [])),
        "report": report,
    }


def pads(board_path):
    """Pad centres in DSN orientation (y up), micrometres, keyed REF-PIN."""
    pcbnew = _pcbnew()
    board = pcbnew.LoadBoard(board_path)
    out = {}
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        for pad in fp.Pads():
            num = pad.GetNumber()
            if not num:
                continue
            p = pad.GetPosition()
            out.setdefault(f"{ref}-{num}", []).append([p.x / 1000.0, -p.y / 1000.0])
    return out


def run(board_path, outdir, router, router_args):
    stripped, dsn = prepare(board_path, outdir)
    name = os.path.splitext(os.path.basename(board_path))[0]
    ses = os.path.join(outdir, name + ".ses")
    t0 = time.perf_counter()
    report = os.path.join(outdir, name + ".route.json")
    cmd = [router, "--input", dsn, "--output", ses, "--report", report] + project_rules(board_path) + list(router_args)
    proc = subprocess.run(cmd,
                          capture_output=True, text=True)
    elapsed = time.perf_counter() - t0
    result = {"board": name, "router_exit": proc.returncode, "route_seconds": round(elapsed, 3),
              "router_stderr": proc.stderr[-2000:]}
    if os.path.exists(report):
        with open(report) as f:
            result["router"] = json.load(f)
    if os.path.exists(ses):
        routed = os.path.join(outdir, name + ".routed.kicad_pcb")
        import_ses(stripped, ses, routed)
        result["drc"] = drc(routed)
    baseline = drc(stripped, os.path.join(outdir, name + ".unrouted.drc.json"))
    result["unrouted_baseline"] = baseline
    return result


def main(argv):
    if len(argv) < 2 or argv[1] in ("-h", "--help"):
        print(__doc__)
        return 0
    cmd = argv[1]
    if cmd == "prepare" and len(argv) == 4:
        print(json.dumps(dict(zip(("board", "dsn"), prepare(argv[2], argv[3])))))
    elif cmd == "import" and len(argv) == 5:
        print(import_ses(argv[2], argv[3], argv[4]))
    elif cmd == "drc" and len(argv) in (3, 4):
        print(json.dumps(drc(argv[2], argv[3] if len(argv) == 4 else None)))
    elif cmd == "pads" and len(argv) == 3:
        print(json.dumps(pads(argv[2])))
    elif cmd == "run" and len(argv) >= 5:
        print(json.dumps(run(argv[2], argv[3], argv[4], argv[5:])))
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
