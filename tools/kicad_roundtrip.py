#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""KiCad round-trip harness for kicad-router.

Uses KiCad's own Python API (pcbnew) and kicad-cli, so results are judged by KiCad itself.

Sub-commands
  prepare BOARD OUTDIR        strip tracks/vias/zones, save <name>.kicad_pcb + export <name>.dsn
  import  BOARD SES OUT       import a Specctra session into BOARD and save as OUT
  drc     BOARD [REPORT]      run kicad-cli DRC, print a JSON summary
  pads    BOARD               dump pad centres (nm, DSN axis convention) as JSON - ground truth for tests
  run     BOARD OUTDIR ROUTER [--keep-pours] [router args...]
                              prepare -> route -> import -> DRC, prints one JSON summary line.
                              --keep-pours keeps copper pours, leaves their nets to them
                              (--skip-net) and refills zones before DRC.

Never modifies BOARD: every output goes to OUTDIR / OUT.
"""
import json
import os
import shutil
import subprocess
import sys
import time


TMP_KEEPOUT = "kr_tmp_keepout"


def same_file(a, b):
    """True if two paths name the same file, resolving symlinks and directory aliases."""
    if os.path.exists(a) and os.path.exists(b):
        return os.path.samefile(a, b)
    return os.path.normcase(os.path.realpath(a)) == os.path.normcase(os.path.realpath(b))


def _remove(path):
    try:
        os.remove(path)
    except FileNotFoundError:
        pass


def copy_project_rules(board_path, dest_board_path):
    """Copy <board>.kicad_pro/.kicad_dru next to dest so KiCad applies the same rules to it."""
    src_stem = os.path.splitext(board_path)[0]
    dst_stem = os.path.splitext(dest_board_path)[0]
    for ext in (".kicad_pro", ".kicad_dru"):
        _remove(dst_stem + ext)
        if os.path.exists(src_stem + ext):
            shutil.copyfile(src_stem + ext, dst_stem + ext)


def _pcbnew():
    import pcbnew  # noqa: imported lazily so --help works without KiCad
    return pcbnew


def strip_for_routing(pcbnew, board, keep_pours=False, keep_tracks=False):
    """Get a loaded board ready for DSN export; returns the nets of kept copper pours.

    Tracks and vias are deleted unless keep_tracks. Rule areas that restrict neither tracks
    nor vias (e.g. placement areas) are deleted, because KiCad's DSN export writes every rule
    area as a routing keepout regardless of its "do not allow" flags. Copper pours are deleted,
    or with keep_pours kept and their nets returned so they can be left to the pour. Copper and
    mask graphics become temporary keepouts (see add_graphic_keepouts).
    """
    if not keep_tracks:
        for item in list(board.GetTracks()):
            board.Delete(item)
    pour_nets = []
    for zone in list(board.Zones()):
        if zone.GetIsRuleArea():
            if not (zone.GetDoNotAllowTracks() or zone.GetDoNotAllowVias()):
                board.Delete(zone)
        elif keep_pours and zone.GetNetname():
            if zone.GetNetname() not in pour_nets:
                pour_nets.append(zone.GetNetname())
        else:
            board.Delete(zone)
    add_graphic_keepouts(pcbnew, board)
    return pour_nets


def export_dsn(pcbnew, board, dsn):
    """Export a DSN with partial rule areas (tracks only, or vias only) written as
    wire_keepout/via_keepout instead of KiCad's blanket keepout. Removes those rule areas from
    `board`, so save any copy that should keep them first."""
    partial = partial_rule_area_keepouts(pcbnew, board)
    if not pcbnew.ExportSpecctraDSN(board, dsn):
        raise SystemExit("ExportSpecctraDSN failed")
    if partial:
        with open(dsn, encoding="utf-8") as f:
            text = f.read()
        with open(dsn, "w", encoding="utf-8") as f:
            f.write(inject_structure(text, partial))


def prepare(board_path, outdir, keep_pours=False):
    pcbnew = _pcbnew()
    os.makedirs(outdir, exist_ok=True)
    name = os.path.splitext(os.path.basename(board_path))[0]
    board = pcbnew.LoadBoard(board_path)
    pour_nets = strip_for_routing(pcbnew, board, keep_pours=keep_pours)
    stripped = os.path.join(outdir, name + ".kicad_pcb")
    dsn = os.path.join(outdir, name + ".dsn")
    for out in (stripped, dsn):
        if same_file(out, board_path):
            raise SystemExit("refusing to overwrite the input board")
    # The stripped board keeps every rule area for DRC; the DSN gets the partial ones (tracks
    # only, or vias only) as wire_keepout/via_keepout instead of KiCad's blanket keepout.
    if not pcbnew.SaveBoard(stripped, board):
        raise SystemExit("SaveBoard failed")
    export_dsn(pcbnew, board, dsn)
    # Bring the project's design rules along so DRC judges with the right settings.
    copy_project_rules(board_path, stripped)
    if keep_pours:
        return stripped, dsn, pour_nets
    return stripped, dsn


def export_for_routing(board_path, dsn, keep_pours=True):
    """Export a DSN for routing the saved board at board_path as it stands: existing tracks
    stay (the router keeps them), pours are kept if keep_pours, graphics become keepouts.
    Works on a copy loaded from disk; board_path isn't touched. Returns the pour nets."""
    pcbnew = _pcbnew()
    if same_file(dsn, board_path):
        raise SystemExit("refusing to overwrite the input board")
    board = pcbnew.LoadBoard(board_path)
    pour_nets = strip_for_routing(pcbnew, board, keep_pours=keep_pours, keep_tracks=True)
    export_dsn(pcbnew, board, dsn)
    return pour_nets


def apply_session(pcbnew, board, ses, refill=True):
    """Import a Specctra session into `board` (which may be the board open in the editor),
    drop any temporary keepouts, and refill the copper pours."""
    if not pcbnew.ImportSpecctraSES(board, ses):
        raise RuntimeError("ImportSpecctraSES failed")
    for zone in list(board.Zones()):
        if zone.GetZoneName() == TMP_KEEPOUT:
            board.Delete(zone)
    if refill:
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())


def parse_progress(line):
    """The JSON object of a `--progress` line from kicad-router, or None for other lines."""
    line = line.strip()
    if not line.startswith('{"progress":'):
        return None
    try:
        return json.loads(line)
    except ValueError:
        return None


def route_live(board, board_path, router, workdir, router_args=(), keep_pours=True, on_progress=None,
               cancel_file=None):
    """Route the board open in the editor: export from its saved file, run the router, and
    import the result into `board` itself. on_progress(dict) gets each progress line; creating
    cancel_file stops the router early (keeping what it has routed). Returns (exit code,
    router report dict or None, stderr text)."""
    pcbnew = _pcbnew()
    os.makedirs(workdir, exist_ok=True)
    name = os.path.splitext(os.path.basename(board_path))[0]
    dsn = os.path.join(workdir, name + ".dsn")
    ses = os.path.join(workdir, name + ".ses")
    report = os.path.join(workdir, name + ".route.json")
    for stale in (dsn, ses, report):
        _remove(stale)
    pour_nets = export_for_routing(board_path, dsn, keep_pours=keep_pours)
    skip = [arg for net in pour_nets for arg in ("--skip-net", net)]
    _, cmd = router_command(router, dsn, ses, report, project_rules(board_path) + skip, list(router_args) + ["--progress"])
    if cancel_file:
        cmd += ["--cancel-file", cancel_file]
    proc = subprocess.Popen(cmd, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    lines = []
    for line in proc.stderr:
        p = parse_progress(line)
        if p is None:
            lines.append(line)
        elif on_progress:
            on_progress(p)
    code = proc.wait()
    if code not in (0, 2) or not os.path.exists(ses):
        return code, None, "".join(lines)
    apply_session(pcbnew, board, ses, refill=True)
    with open(report) as f:
        return code, json.load(f), "".join(lines)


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


def dsn_token(name):
    """A Specctra token, quoted when it contains anything but plain characters."""
    if name and all(c.isalnum() or c in "._-+[]:" for c in name):
        return name
    return '"' + name.replace('"', "") + '"'


def dsn_keepout_line(kind, layer_name, pts_nm):
    """One Specctra keepout entry for a polygon given in KiCad nanometres (y down).

    kind is "keepout", "wire_keepout" or "via_keepout". KiCad's DSN uses micrometres with
    y pointing up, so y is negated.
    """
    if kind not in ("keepout", "wire_keepout", "via_keepout"):
        raise ValueError("unknown keepout kind: " + kind)
    if len(pts_nm) < 3:
        raise ValueError("a keepout polygon needs at least 3 points")
    pts = list(pts_nm)
    if pts[0] != pts[-1]:
        pts.append(pts[0])
    coords = "  ".join("%g %g" % (x / 1000.0, -y / 1000.0) for x, y in pts)
    return '    (%s "" (polygon %s 0  %s))' % (kind, dsn_token(layer_name), coords)


def inject_structure(dsn_text, lines):
    """Insert lines into the DSN's (structure ...) section, right after its opening line."""
    if not lines:
        return dsn_text
    i = dsn_text.find("(structure")
    if i < 0:
        raise ValueError("DSN has no structure section")
    eol = dsn_text.find("\n", i)
    if eol < 0:
        raise ValueError("DSN structure section is not followed by a newline")
    return dsn_text[:eol + 1] + "\n".join(lines) + "\n" + dsn_text[eol + 1:]


def partial_rule_area_keepouts(pcbnew, board):
    """Turn rule areas that forbid only tracks, or only vias, into Specctra lines.

    KiCad exports every rule area as a full keepout. Those that let vias through (tracks
    forbidden only) become wire_keepout, those that let tracks through become via_keepout,
    and they are removed from `board` so the export doesn't also write a full keepout.
    """
    lines = []
    for zone in list(board.Zones()):
        if not zone.GetIsRuleArea() or zone.GetZoneName() == TMP_KEEPOUT:
            continue
        tracks, vias = zone.GetDoNotAllowTracks(), zone.GetDoNotAllowVias()
        if tracks == vias:
            continue
        kind = "wire_keepout" if tracks else "via_keepout"
        outline = zone.Outline()
        for layer in zone.GetLayerSet().Seq():
            if not pcbnew.IsCopperLayer(layer):
                continue
            for k in range(outline.OutlineCount()):
                chain = outline.Outline(k)
                pts = [(chain.CPoint(j).x, chain.CPoint(j).y) for j in range(chain.PointCount())]
                if len(pts) >= 3:
                    lines.append(dsn_keepout_line(kind, board.GetLayerName(layer), pts))
        board.Delete(zone)
    return lines


def import_ses(board_path, ses_path, out_path):
    pcbnew = _pcbnew()
    if same_file(out_path, board_path) or same_file(out_path, ses_path):
        raise SystemExit("refusing to overwrite an input file")
    board = pcbnew.LoadBoard(board_path)
    if not pcbnew.ImportSpecctraSES(board, ses_path):
        raise SystemExit("ImportSpecctraSES failed")
    for zone in list(board.Zones()):
        if zone.GetZoneName() == TMP_KEEPOUT:
            board.Delete(zone)
    if not pcbnew.SaveBoard(out_path, board):
        raise SystemExit("SaveBoard failed")
    # KiCad finds project rules by the board's file stem: give the routed board the same ones.
    copy_project_rules(board_path, out_path)
    return out_path


def violation_signature(v):
    """Stable identity of a DRC violation: its type plus the UUIDs of the items involved."""
    items = sorted(i.get("uuid") or i.get("description", "") for i in v.get("items", []))
    return v.get("type", "") + "|" + "|".join(items)


def new_violations(routed, baseline):
    """Violations present after routing that were not present before (by identity, with multiplicity)."""
    remaining = {}
    for s in baseline["signatures"]:
        remaining[s] = remaining.get(s, 0) + 1
    new = []
    for s in routed["signatures"]:
        if remaining.get(s, 0) > 0:
            remaining[s] -= 1
        else:
            new.append(s)
    return new


def drc(board_path, report=None, refill=False):
    report = report or os.path.splitext(board_path)[0] + ".drc.json"
    _remove(report)  # never read a previous run's report
    cmd = ["kicad-cli", "pcb", "drc", "--format", "json", "--severity-error", "--output", report]
    if refill:  # pours must be refilled around the new copper before they can be judged
        cmd.append("--refill-zones")
    proc = subprocess.run(cmd + [board_path], check=False, capture_output=True, text=True)
    # Violations alone do not make kicad-cli fail (no --exit-code-violations), so any
    # nonzero exit or a missing report is a real failure.
    if proc.returncode != 0 or not os.path.exists(report):
        raise SystemExit(f"kicad-cli drc failed ({proc.returncode}): {proc.stderr.strip()[-500:]}")
    with open(report) as f:
        data = json.load(f)
    by_type = {}
    for v in data.get("violations", []):
        by_type[v["type"]] = by_type.get(v["type"], 0) + 1
    return {
        "violations": len(data.get("violations", [])),
        "violation_types": by_type,
        "signatures": [violation_signature(v) for v in data.get("violations", [])],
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


def router_command(router, dsn, ses, report, rules_args, router_args):
    """Command line for a router. A path ending in .jar is taken to be Freerouting (which reads
    its rules from the DSN); anything else is kicad-router. Returns (kind, argv)."""
    if router.lower().endswith(".jar"):
        return "freerouting", ["java", "-jar", router, "-de", dsn, "-do", ses] + list(router_args)
    return "kicad-router", [router, "--input", dsn, "--output", ses, "--report", report] + list(rules_args) + list(router_args)


def run(board_path, outdir, router, router_args, keep_pours=False):
    if keep_pours:
        stripped, dsn, pour_nets = prepare(board_path, outdir, keep_pours=True)
    else:
        stripped, dsn = prepare(board_path, outdir)
        pour_nets = []
    name = os.path.splitext(os.path.basename(board_path))[0]
    ses = os.path.join(outdir, name + ".ses")
    t0 = time.perf_counter()
    report = os.path.join(outdir, name + ".route.json")
    routed = os.path.join(outdir, name + ".routed.kicad_pcb")
    for stale in (ses, report, routed):  # never score a previous run's artifacts
        _remove(stale)
    skip = [arg for net in pour_nets for arg in ("--skip-net", net)]
    kind, cmd = router_command(router, dsn, ses, report, project_rules(board_path) + skip, router_args)
    proc = subprocess.run(cmd, capture_output=True, text=True)
    elapsed = time.perf_counter() - t0
    result = {"board": name, "router_kind": kind, "router_exit": proc.returncode, "route_seconds": round(elapsed, 3),
              "router_stderr": proc.stderr[-2000:]}
    baseline = drc(stripped, os.path.join(outdir, name + ".unrouted.drc.json"), refill=keep_pours)
    result["unrouted_baseline"] = baseline
    ok_codes = (0, 2) if kind == "kicad-router" else (0,)  # kicad-router: 2 = partial result
    if proc.returncode not in ok_codes or not os.path.exists(ses):
        result["error"] = f"router exited with {proc.returncode}"
        return result
    import_ses(stripped, ses, routed)
    result["drc"] = drc(routed, refill=keep_pours)
    result["pour_nets"] = pour_nets
    result["new_violations"] = new_violations(result["drc"], baseline)
    if kind == "kicad-router":
        with open(report) as f:
            result["router"] = json.load(f)
    else:
        # Freerouting writes no report: derive the same figures from KiCad's DRC.
        total = baseline["unconnected"]
        result["router"] = {"connections": total, "connections_routed": total - result["drc"]["unconnected"],
                            "seconds": elapsed, "nets_complete": None, "nets_to_route": None}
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
        extra = argv[5:]
        keep = "--keep-pours" in extra
        extra = [a for a in extra if a != "--keep-pours"]
        print(json.dumps(run(argv[2], argv[3], argv[4], extra, keep_pours=keep)))
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
