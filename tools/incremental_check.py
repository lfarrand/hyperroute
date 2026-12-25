#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Incremental re-route check: route a board, move one part, re-route only that part's nets,
and check the result with KiCad (plan item 6).

Usage:
  python3 tools/incremental_check.py --router build/hyperroute --part C105 --dy -1.5 \\
      [--dx MM] [--routed ROUTED.kicad_pcb] [--out DIR] [--json out.json] [--max-seconds S] \\
      BOARD.kicad_pcb [-- ROUTER ARGS]

Steps: the board is routed in full as the benchmark does it (tracks and pours stripped), unless
--routed gives a routed board already. The part is moved by (dx, dy) mm, the moved board is
exported as it stands (its tracks become the DSN's wiring), and hyperroute re-routes it with
--only-parts PART --drop-dangling and the project's rules. The session is imported and the
result checked. The check fails (exit 1) unless:
  - the router exits 0 or 2, and wasn't stopped early;
  - its routing time is at most --max-seconds, when given;
  - KiCad's DRC finds no violation on the re-routed board that the moved board didn't have;
  - KiCad counts no more unrouted connections than on the fully routed board;
  - the router routes no more new connections than KiCad counts unrouted on the moved board
    (the rest must count as existing: incremental routing at work);
  - every net with no pad on the part has the same tracks and vias as on the routed board,
    in KiCad and in the session (the same numbers as the DSN's wiring).
Prints a summary; --json writes it. Exit status 1 on a failed check.
"""
import argparse
import json
import os
import re
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import kicad_roundtrip as kr  # noqa: E402


def move_part(src, dst, ref, dx_mm, dy_mm, reader=None):
    """Save src as dst with part `ref` moved by (dx, dy) mm (KiCad's y points down). Returns
    the part's nets."""
    if kr.use_no_swig(reader):
        return kr._noswig().move_part(src, dst, ref, dx_mm, dy_mm, copy_rules_fn=kr.copy_project_rules)
    pcbnew = kr._pcbnew()
    board = pcbnew.LoadBoard(src)
    fp = board.FindFootprintByReference(ref)
    if fp is None:
        raise SystemExit(f"no part {ref} on {src}")
    p = fp.GetPosition()
    fp.SetPosition(pcbnew.VECTOR2I(p.x + pcbnew.FromMM(dx_mm), p.y + pcbnew.FromMM(dy_mm)))
    if not pcbnew.SaveBoard(dst, board):
        raise SystemExit("SaveBoard failed")
    kr.copy_project_rules(src, dst)
    return sorted({pad.GetNetname() for pad in fp.Pads() if pad.GetNetname()})


def _violation_items(v):
    """A DRC violation's items as (description without a track's length, x mm, y mm)."""
    return sorted((re.sub(r", length [\d.]+ mm", "", i.get("description", "")), i["pos"]["x"], i["pos"]["y"])
                  for i in v.get("items", []))


def new_violations_by_place(report, baseline_report, tol_mm=0.002):
    """Violations in `report` (a kicad-cli DRC JSON) with no match in `baseline_report`.

    Importing a session gives every track and via a new UUID, so the harness's match by item
    identity would call every violation involving existing copper new. Here a violation matches
    one of the same type whose items have the same descriptions (a track's length aside) at
    the same places, within tol_mm (KiCad's DSN rounding moves copper by up to 0.5 um). Each
    baseline violation matches at most once. Returns the unmatched ones as signatures."""
    def load(path):
        with open(path) as f:
            return json.load(f).get("violations", [])
    unmatched = unmatched_by_place(load(report), load(baseline_report), tol_mm, match_severity=False)
    return [kr.violation_signature(v) + " " + "; ".join(i[0] for i in _violation_items(v)) for v in unmatched]


def unmatched_by_place(violations, baseline, tol_mm=0.002, *, match_severity):
    """Yield unmatched KiCad records, optionally requiring equal severity at the same place."""
    def key(v):
        return (v["type"], v["severity"]) if match_severity else v["type"]

    base = [(key(v), _violation_items(v)) for v in baseline]
    used = [False] * len(base)
    for v in violations:
        t, items = key(v), _violation_items(v)
        for j, (bt, bitems) in enumerate(base):
            if used[j] or bt != t or len(bitems) != len(items):
                continue
            if all(a[0] == b[0] and abs(a[1] - b[1]) <= tol_mm and abs(a[2] - b[2]) <= tol_mm
                   for a, b in zip(items, bitems)):
                used[j] = True
                break
        else:
            yield v


def board_copper(path, reader=None):
    """Tracks and vias of a board by net: {net: sorted [(kind, layer, x0, y0, x1, y1, width)]}."""
    if kr.use_no_swig(reader):
        return kr._noswig().board_copper(path)
    pcbnew = kr._pcbnew()
    board = pcbnew.LoadBoard(path)
    out = {}
    for t in board.GetTracks():
        net = t.GetNetname()
        if t.GetClass() == "PCB_VIA":
            p = t.GetPosition()
            item = ("via", "", p.x, p.y, p.x, p.y, t.GetWidth(pcbnew.F_Cu))
        else:
            a, b = t.GetStart(), t.GetEnd()
            ends = sorted([(a.x, a.y), (b.x, b.y)])
            item = ("track", t.GetLayerName(), ends[0][0], ends[0][1], ends[1][0], ends[1][1], t.GetWidth())
        out.setdefault(net, []).append(item)
    return {net: sorted(items) for net, items in out.items()}


# KiCad's DSN export writes coordinates to about six significant digits, so copper beyond
# 100 mm from the origin comes back from a round trip moved by up to 0.5 um. Untouched copper
# is compared with this tolerance; the session itself repeats the DSN exactly (checked apart).
KICAD_ROUNDING_NM = 1000


def copper_shift(a, b, tol=KICAD_ROUNDING_NM):
    """Largest coordinate difference (nm) pairing every item of `a` with one of `b` of the same
    kind, layer and width, or None if they can't all be paired within `tol`."""
    if len(a) != len(b):
        return None
    used = [False] * len(b)
    worst = 0
    for x in a:
        best = None
        for j, y in enumerate(b):
            if used[j] or x[0] != y[0] or x[1] != y[1] or x[6] != y[6]:
                continue
            d = max(abs(x[k] - y[k]) for k in range(2, 6))
            if d <= tol and (best is None or d < best[0]):
                best = (d, j)
        if best is None:
            return None
        used[best[1]] = True
        worst = max(worst, best[0])
    return worst


_NUM = r"-?[\d.]+"
_WIRE = re.compile(r'\(wire\s+\((?:path|polyline_path)\s+(\S+)\s+(' + _NUM + r')((?:\s+' + _NUM + r')+)\s*\)')
_VIA = re.compile(r'\(via ("[^"]*"|\S+)\s+(' + _NUM + r')\s+(' + _NUM + r')')
_NET = r'("[^"]*"|\S+)'


def _resolution(text):
    """The value of a Specctra file's (resolution UNIT VALUE): coordinates in the session are
    integers of 1/VALUE of the unit the DSN writes them in."""
    m = re.search(r"\(resolution \S+ (" + _NUM + r")\)", text)
    return float(m.group(1)) if m else 1.0


def _items(matches_wires, matches_vias, scale):
    out = [("wire", w.group(1).strip('"'), round(float(w.group(2)) * scale),
            tuple(round(float(c) * scale) for c in w.group(3).split())) for w in matches_wires]
    out += [("via", v.group(1).strip('"'), round(float(v.group(2)) * scale), round(float(v.group(3)) * scale))
            for v in matches_vias]
    return sorted(out)


def session_copper(ses):
    """Wires and vias per net in a session, in its resolution units: {net: sorted [tuple]}."""
    with open(ses) as f:
        text = f.read()
    out = {}
    body = text[text.find("(network_out"):]
    for m in re.finditer(r"\(net " + _NET + r"\n(.*?)\n\s*\)", body, re.S):
        out[m.group(1).strip('"')] = _items(_WIRE.finditer(m.group(2)), _VIA.finditer(m.group(2)), 1.0)
    return out


def dsn_copper(dsn):
    """The DSN's wiring per net, in the session's units: {net: sorted [tuple]}."""
    with open(dsn) as f:
        text = f.read()
    scale = _resolution(text)
    wiring = text[text.find("(wiring"):]
    wires, vias = {}, {}
    # KiCad wraps a long path over several lines.
    for m in re.finditer(r"\(wire\s+(\((?:path|polyline_path)\s.*?\))\s*\(net " + _NET + r"\)", wiring, re.S):
        wires.setdefault(m.group(2).strip('"'), []).append(_WIRE.match("(wire " + m.group(1)))
        if wires[m.group(2).strip('"')][-1] is None:
            raise ValueError("unreadable wire in the DSN: " + m.group(0)[:200])
    for m in re.finditer(r"(\(via (?:\"[^\"]*\"|\S+)\s+" + _NUM + r"\s+" + _NUM + r")\s*\(net " + _NET + r"\)", wiring):
        vias.setdefault(m.group(2).strip('"'), []).append(_VIA.match(m.group(1)))
    return {n: _items(wires.get(n, []), vias.get(n, []), scale) for n in set(wires) | set(vias)}


def run(board, router, part, dx, dy, outdir, routed=None, max_seconds=None, router_args=(),
        reader=None):
    os.makedirs(outdir, exist_ok=True)
    name = os.path.splitext(os.path.basename(board))[0]
    result = {"board": name, "part": part, "dx_mm": dx, "dy_mm": dy, "failures": []}
    fail = result["failures"].append
    if routed is None:
        full = kr.run(board, os.path.join(outdir, "full"), router, list(router_args), reader=reader)
        result["full_route_seconds"] = full.get("route_seconds")
        if "error" in full:
            fail("full route: " + full["error"])
            return result
        routed = os.path.join(outdir, "full", name + ".routed.kicad_pcb")
    moved = os.path.join(outdir, name + ".moved.kicad_pcb")
    nets = move_part(routed, moved, part, dx, dy, reader=reader)
    result["part_nets"] = nets
    dsn = os.path.join(outdir, name + ".moved.dsn")
    ses = os.path.join(outdir, name + ".moved.ses")
    report = os.path.join(outdir, name + ".moved.route.json")
    rerouted = os.path.join(outdir, name + ".rerouted.kicad_pcb")
    for stale in (dsn, ses, report, rerouted):
        kr._remove(stale)
    kr.export_for_routing(moved, dsn, keep_pours=True, reader=reader)
    cmd = [router, "--input", dsn, "--output", ses, "--report", report, "--only-parts", part, "--drop-dangling"]
    cmd += kr.project_rules(moved) + list(router_args)
    t0 = time.perf_counter()
    code, _, err = kr.run_tree(cmd, None)
    result["reroute_wall_seconds"] = round(time.perf_counter() - t0, 3)
    result["router_exit"] = code
    if code not in (0, 2) or not os.path.exists(ses):
        fail(f"router exited with {code}: {(err or '')[-500:]}")
        return result
    with open(report) as f:
        rep = json.load(f)
    for k in ("seconds", "expansions", "connections", "connections_routed", "connections_existing", "removed_copper",
              "existing_violations", "stopped_early"):
        result[k] = rep.get(k)
    if rep.get("stopped_early"):
        fail("the router stopped early")
    if max_seconds is not None and rep["seconds"] > max_seconds:
        fail(f"re-route took {rep['seconds']:.2f} s, over {max_seconds} s")
    kr.import_ses(moved, ses, rerouted, reader=reader)
    # Retained pours must be refilled around the moved part and the new copper before they can be
    # judged: stale fills would report clearance errors, or hide missing connections, that the
    # filled board does not have. Every board is refilled alike (a no-op without zones).
    baseline = kr.drc(moved, os.path.join(outdir, name + ".moved.drc.json"), refill=True, all_track_errors=True)
    after = kr.drc(rerouted, refill=True, all_track_errors=True)
    new = new_violations_by_place(after["report"], baseline["report"])
    result["new_violations"] = new
    if new:
        fail(f"{len(new)} new DRC violations")
    result["unconnected_full"] = kr.unconnected_count(routed, refill=True, reader=reader)
    result["unconnected_moved"] = kr.unconnected_count(moved, refill=True, reader=reader)
    result["unconnected_rerouted"] = kr.unconnected_count(rerouted, refill=True, reader=reader)
    if result["unconnected_rerouted"] > result["unconnected_full"]:
        fail(f"{result['unconnected_rerouted']} unrouted connections, the full route had {result['unconnected_full']}")
    # Incremental: only what the move broke is routed again; the rest counts as existing.
    new = (rep.get("connections_routed") or 0) - (rep.get("connections_existing") or 0)
    result["connections_new"] = new
    if new > result["unconnected_moved"]:
        fail(f"routed {new} connections again; the moved board had only {result['unconnected_moved']} unrouted")
    before, now = board_copper(routed, reader=reader), board_copper(rerouted, reader=reader)
    changed, shift = [], 0
    for n in sorted(set(before) | set(now)):
        if n in nets:
            continue
        d = copper_shift(before.get(n, []), now.get(n, []))
        if d is None:
            changed.append(n)
        else:
            shift = max(shift, d)
    result["untouched_nets_changed"] = changed
    result["untouched_max_shift_nm"] = shift
    if changed:
        fail(f"{len(changed)} nets without a pad on {part} changed in KiCad: {', '.join(changed[:5])}")
    wiring, session = dsn_copper(dsn), session_copper(ses)
    differ = sorted(n for n in set(wiring) | set(session) if n not in nets and wiring.get(n, []) != session.get(n, []))
    result["untouched_nets_differ_in_session"] = differ
    if differ:
        fail(f"{len(differ)} nets without a pad on {part} differ between the DSN and the session: {', '.join(differ[:5])}")
    return result


def main(argv):
    kr.install_cleanup_handler()
    cut = argv.index("--") if "--" in argv else len(argv)
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--router", required=True)
    ap.add_argument("--part", required=True)
    ap.add_argument("--dx", type=float, default=0.0)
    ap.add_argument("--dy", type=float, default=0.0)
    ap.add_argument("--routed", help="a routed board to start from (skips the full route)")
    ap.add_argument("--out", default="incremental-out")
    ap.add_argument("--json")
    ap.add_argument("--max-seconds", type=float)
    ap.add_argument("--no-swig", action="store_true",
                    help="use the SWIG-free pure-Python + kicad-cli backend (no import pcbnew)")
    ap.add_argument("board")
    args = ap.parse_args(argv[:cut])
    r = run(args.board, args.router, args.part, args.dx, args.dy, args.out, args.routed, args.max_seconds,
            argv[cut + 1:], reader=kr.BoardReader(True if args.no_swig else None))
    if args.json:
        with open(args.json, "w") as f:
            json.dump(r, f, indent=2)
    print(f"{r['board']}: moved {args.part} by ({args.dx}, {args.dy}) mm; re-route {r.get('seconds')} s, "
          f"{r.get('expansions')} expansions; unrouted {r.get('unconnected_rerouted')} "
          f"(full route {r.get('unconnected_full')}, moved {r.get('unconnected_moved')}); "
          f"new DRC {len(r.get('new_violations') or [])}")
    for f in r["failures"]:
        print("FAIL: " + f)
    return 1 if r["failures"] else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
