#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""KiCad round-trip harness for HyperRoute (`hyperroute`) and the benchmark.

Uses KiCad's own Python API (pcbnew) and kicad-cli, so results are judged by KiCad itself.

Sub-commands
  prepare BOARD OUTDIR        strip tracks/vias/zones, save <name>.kicad_pcb + export <name>.dsn
  import  BOARD SES OUT       import a Specctra session into BOARD and save as OUT
  drc     BOARD [REPORT]      run kicad-cli DRC, print a JSON summary
  rescore RESULTS.json        recompute the scores of saved `run`/bench results from their boards
  pads    BOARD               dump pad centres (nm, DSN axis convention) as JSON - ground truth for tests
  run     BOARD OUTDIR ROUTER [--keep-pours] [--route-timeout S] [router args...]
                              prepare -> route -> import -> DRC, prints one JSON summary line.
                              --keep-pours keeps copper pours, leaves their nets to them
                              (--skip-net) and refills zones before DRC. --route-timeout stops
                              the router after S seconds; a session it has already written
                              (some routers keep the best result so far) is still scored.

ROUTER is the hyperroute binary, a Freerouting .jar (run with $KR_JAVA, default `java`,
headless), a command template containing {dsn} and {ses} (and optionally {report}) for any
other DSN -> SES router, e.g. "/opt/fastroute -de {dsn} -do {ses}", or a template containing
{pcb} and {pcb_out} for a router that reads and writes .kicad_pcb files directly.

Never modifies BOARD: every output goes to OUTDIR / OUT.
"""
import json
import os
import re
import shlex
import shutil
import signal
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


_CHILDREN = set()  # pids of process groups run_tree has started and not yet reaped


def _kill_tree(proc, sig):
    if os.name == "nt":
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(proc.pid)], capture_output=True)
        return
    try:
        os.killpg(proc.pid, sig)
    except ProcessLookupError:
        pass


def run_tree(cmd, timeout, grace=5.0):
    """Run cmd in its own process group; on timeout kill the whole tree (router included).

    On POSIX the group first gets SIGTERM and `grace` seconds to clean up (a nested run_tree in
    it kills its own group, see install_cleanup_handler), then SIGKILL.
    Returns (returncode, stdout, stderr), with returncode None on timeout.
    """
    kwargs = {"stdout": subprocess.PIPE, "stderr": subprocess.PIPE, "text": True}
    if os.name == "nt":
        kwargs["creationflags"] = subprocess.CREATE_NEW_PROCESS_GROUP
    else:
        kwargs["start_new_session"] = True
    proc = subprocess.Popen(cmd, **kwargs)
    _CHILDREN.add(proc.pid)
    try:
        out, err = proc.communicate(timeout=timeout)
        return proc.returncode, out, err
    except subprocess.TimeoutExpired:
        if os.name != "nt" and grace > 0:
            _kill_tree(proc, signal.SIGTERM)
            try:
                proc.wait(timeout=grace)
            except subprocess.TimeoutExpired:
                pass
        _kill_tree(proc, signal.SIGKILL if os.name != "nt" else None)
        out, err = proc.communicate()
        return None, out, err
    finally:
        _CHILDREN.discard(proc.pid)


def install_cleanup_handler():
    """On SIGTERM (e.g. bench.py's whole-board timeout) or SIGINT (Ctrl-C), kill the process
    groups run_tree has started, which live in sessions of their own and would otherwise
    outlive this process."""
    if os.name == "nt":  # taskkill /T already takes the whole tree
        return

    def handler(signum, frame):
        for pid in list(_CHILDREN):
            try:
                os.killpg(pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        os._exit(128 + signum)

    signal.signal(signal.SIGTERM, handler)
    signal.signal(signal.SIGINT, handler)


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
    """The JSON object of a `--progress` line from hyperroute, or None for other lines."""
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


FREEROUTING_HEADLESS = ["--gui.enabled=false", "-da"]  # no window, no analytics


def split_command(text, windows=None):
    """Split a command template into arguments. On Windows backslashes are path separators,
    not escapes, so POSIX rules would mangle C:\\tools\\router.exe: split without them and
    drop the quotes around quoted arguments instead."""
    windows = os.name == "nt" if windows is None else windows
    if not windows:
        return shlex.split(text)
    out = []
    for tok in shlex.split(text, posix=False):
        if len(tok) >= 2 and tok[0] == tok[-1] and tok[0] in "\"'":
            tok = tok[1:-1]
        out.append(tok)
    return out


def quote_arg(arg, windows=None):
    """Quote one argument so split_command gives it back whole (paths with spaces)."""
    windows = os.name == "nt" if windows is None else windows
    if windows:
        return f'"{arg}"' if (" " in arg or "\t" in arg) else arg
    return shlex.quote(arg)


def split_label(spec):
    """'label=ROUTER' -> (label, ROUTER). Without a label one is made from the file name.
    The label may use letters, digits, '.', '_' and '-' only, so paths are never split."""
    m = re.match(r"^([A-Za-z0-9_.-]+)=(.+)$", spec)
    if m:
        return m.group(1), m.group(2)
    exe = split_command(spec)[0] if ("{dsn}" in spec or "{pcb_out}" in spec) else spec
    return os.path.splitext(os.path.basename(exe))[0], spec


def router_kind(router):
    if "{pcb_out}" in router:
        return "template-pcb"
    if "{dsn}" in router:
        return "template"
    if router.lower().endswith(".jar"):
        return "freerouting"
    return "hyperroute"


def router_command(router, dsn, ses, report, rules_args, router_args, pcb=None, pcb_out=None):
    """Command line for a router. Returns (kind, argv).

    * a command template containing {pcb} and {pcb_out}: a router working on KiCad boards;
    * a command template containing {dsn} and {ses}: any DSN -> SES router;
    * a path ending in .jar: Freerouting, run headless with $KR_JAVA (default `java`); it reads
      its rules from the DSN;
    * anything else: hyperroute, given the project's rules and a JSON report.
    rules_args go to hyperroute only; router_args are appended for every kind."""
    kind = router_kind(router)
    if kind == "template-pcb":
        if "{pcb}" not in router or pcb is None or pcb_out is None:
            raise ValueError("a board template needs {pcb} and {pcb_out}, and both paths")
        argv = [a.replace("{pcb_out}", pcb_out).replace("{pcb}", pcb).replace("{report}", report)
                for a in split_command(router)]
        return kind, argv + list(router_args)
    if kind == "template":
        if "{ses}" not in router:
            raise ValueError("a router template needs both {dsn} and {ses}")
        argv = [a.replace("{dsn}", dsn).replace("{ses}", ses).replace("{report}", report)
                for a in split_command(router)]
        return kind, argv + list(router_args)
    if kind == "freerouting":
        java = os.environ.get("KR_JAVA", "java")
        return kind, [java, "-jar", router, "-de", dsn, "-do", ses] + FREEROUTING_HEADLESS + list(router_args)
    return kind, [router, "--input", dsn, "--output", ses, "--report", report] + list(rules_args) + list(router_args)


def unconnected_count(board_path, refill=False):
    """Unrouted connections (ratsnest edges) of a board as KiCad's connectivity counts them.

    Used instead of the length of the DRC report's unconnected list, which KiCad truncates on
    big boards (video: 499 listed of 1458)."""
    pcbnew = _pcbnew()
    board = pcbnew.LoadBoard(board_path)
    if refill and board.Zones():
        pcbnew.ZONE_FILLER(board).Fill(board.Zones())
    board.BuildConnectivity()
    return board.GetConnectivity().GetUnconnectedCount(False)


def score(baseline_unconnected, routed_unconnected):
    """Routed connections as KiCad counts them: the stripped board's unrouted connections minus
    those left on the routed board. The same measure for every router."""
    return {"connections": baseline_unconnected, "routed": baseline_unconnected - routed_unconnected,
            "unconnected": routed_unconnected,
            "percent": round(100.0 * (baseline_unconnected - routed_unconnected) / baseline_unconnected, 2)
            if baseline_unconnected else 100.0}


def copper_stats(board_path):
    """Track count, total track length (mm) and via count of a board, read with pcbnew."""
    pcbnew = _pcbnew()
    board = pcbnew.LoadBoard(board_path)
    tracks = vias = 0
    length = 0.0
    for t in board.GetTracks():
        if t.GetClass() == "PCB_VIA":
            vias += 1
        else:
            tracks += 1
            length += t.GetLength() / 1e6
    return {"tracks": tracks, "track_mm": round(length, 1), "vias": vias}


def session_usable(ses):
    return os.path.exists(ses) and os.path.getsize(ses) > 0


def finish_routed_board(stripped, routed):
    """For a router that wrote a board: drop the temporary keepouts the stripped board carried
    (as import_ses does) and give the board the project's rules."""
    pcbnew = _pcbnew()
    board = pcbnew.LoadBoard(routed)
    for zone in list(board.Zones()):
        if zone.GetZoneName() == TMP_KEEPOUT:
            board.Delete(zone)
    if not pcbnew.SaveBoard(routed, board):
        raise SystemExit("SaveBoard failed")
    copy_project_rules(stripped, routed)


def run(board_path, outdir, router, router_args, keep_pours=False, route_timeout=None):
    if keep_pours:
        stripped, dsn, pour_nets = prepare(board_path, outdir, keep_pours=True)
    else:
        stripped, dsn = prepare(board_path, outdir)
        pour_nets = []
    name = os.path.splitext(os.path.basename(board_path))[0]
    ses = os.path.join(outdir, name + ".ses")
    report = os.path.join(outdir, name + ".route.json")
    routed = os.path.join(outdir, name + ".routed.kicad_pcb")
    for stale in (ses, report, routed):  # never score a previous run's artifacts
        _remove(stale)
    skip = [arg for net in pour_nets for arg in ("--skip-net", net)]
    kind, cmd = router_command(router, dsn, ses, report, project_rules(board_path) + skip, router_args,
                               pcb=stripped, pcb_out=routed)
    output = routed if kind == "template-pcb" else ses
    t0 = time.perf_counter()
    code, out, err = run_tree(cmd, route_timeout)
    elapsed = time.perf_counter() - t0
    timed_out = code is None
    result = {"board": name, "router_kind": kind, "router_exit": code, "route_seconds": round(elapsed, 3),
              "timed_out": timed_out, "router_stderr": (err or "")[-2000:], "router_stdout": (out or "")[-2000:]}
    baseline = drc(stripped, os.path.join(outdir, name + ".unrouted.drc.json"), refill=keep_pours)
    result["unrouted_baseline"] = baseline
    # hyperroute: 2 = partial result. Other routers' exit codes vary; their session is the proof.
    ok = code in (0, 2) if kind == "hyperroute" else (code == 0 or kind.startswith("template"))
    if timed_out:
        ok = True  # a router that keeps its best result on disk is scored with what it has
    if not ok or not session_usable(output):
        result["error"] = "timeout" if timed_out else f"router exited with {code}"
        return result
    if kind == "template-pcb":
        finish_routed_board(stripped, routed)
    else:
        import_ses(stripped, ses, routed)
    # Pours a board-writing router added were filled under its own rules: refill them under
    # the project's, as KiCad would before fabrication.
    result["drc"] = drc(routed, refill=keep_pours or kind == "template-pcb")
    result["pour_nets"] = pour_nets
    result["new_violations"] = new_violations(result["drc"], baseline)
    refill = keep_pours or kind == "template-pcb"
    result["score"] = score(unconnected_count(stripped, refill=keep_pours), unconnected_count(routed, refill=refill))
    result["copper"] = copper_stats(routed)
    if kind == "hyperroute" and os.path.exists(report):
        with open(report) as f:
            result["router"] = json.load(f)
    return result


def rescore(rows):
    """Recompute score and copper figures of `run` results from the boards they left on disk
    (for results written before a scoring change). Rows without a routed board are kept as is."""
    for r in rows:
        if "drc" not in r or "unrouted_baseline" not in r:
            continue
        routed = r["drc"]["report"][:-len(".drc.json")] + ".kicad_pcb"
        stripped = r["unrouted_baseline"]["report"][:-len(".unrouted.drc.json")] + ".kicad_pcb"
        if not (os.path.exists(routed) and os.path.exists(stripped)):
            continue
        pours = bool(r.get("pour_nets"))
        r["score"] = score(unconnected_count(stripped, refill=pours),
                           unconnected_count(routed, refill=pours or r.get("router_kind") == "template-pcb"))
        r["copper"] = copper_stats(routed)
    return rows


def split_run_options(extra):
    """Pull --keep-pours and --route-timeout S out of `run`'s extra arguments."""
    keep, timeout, rest = False, None, []
    i = 0
    while i < len(extra):
        a = extra[i]
        if a == "--keep-pours":
            keep = True
        elif a == "--route-timeout" and i + 1 < len(extra):
            timeout = float(extra[i + 1])
            i += 1
        elif a.startswith("--route-timeout="):
            timeout = float(a.split("=", 1)[1])
        else:
            rest.append(a)
        i += 1
    return keep, timeout, rest


def main(argv):
    if len(argv) < 2 or argv[1] in ("-h", "--help"):
        print(__doc__)
        return 0
    cmd = argv[1]
    install_cleanup_handler()
    if cmd == "prepare" and len(argv) == 4:
        print(json.dumps(dict(zip(("board", "dsn"), prepare(argv[2], argv[3])))))
    elif cmd == "import" and len(argv) == 5:
        print(import_ses(argv[2], argv[3], argv[4]))
    elif cmd == "drc" and len(argv) in (3, 4):
        print(json.dumps(drc(argv[2], argv[3] if len(argv) == 4 else None)))
    elif cmd == "rescore" and len(argv) == 3:
        with open(argv[2], encoding="utf-8") as f:
            data = json.load(f)
        single = isinstance(data, dict)  # one `run` result, or a bench.py list of them
        rows = rescore([data] if single else data)
        with open(argv[2], "w", encoding="utf-8") as f:
            json.dump(rows[0] if single else rows, f, indent=2)
        print(json.dumps([{k: r.get(k) for k in ("board", "label", "score")} for r in rows]))
    elif cmd == "pads" and len(argv) == 3:
        print(json.dumps(pads(argv[2])))
    elif cmd == "run" and len(argv) >= 5:
        keep, timeout, extra = split_run_options(argv[5:])
        print(json.dumps(run(argv[2], argv[3], argv[4], extra, keep_pours=keep, route_timeout=timeout)))
    else:
        print(__doc__)
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
