#!/usr/bin/env python3
"""PR #104 evidence: route one board's DSN with graphic keepout lines filtered, then score it
natively (KiCad 10 import, DRC, connectivity), and record which nets touch each mask graphic.

  variants.py --tools DIR --router BIN --board ORIGINAL.kicad_pcb --stripped STRIPPED.kicad_pcb
              --dsn IN.dsn --name NAME --out DIR [--drop REGEX ...] [--keep-only REGEX]

--drop removes every `kr_graphic` keepout line matching REGEX; --keep-only removes every
`kr_graphic` line that does not match. Lines that are not `kr_graphic` keepouts are never touched.
Prints one JSON object and writes it to OUT/NAME.json."""
import argparse
import json
import os
import re
import shutil
import subprocess
import sys
import time


def filter_dsn(text, drop, keep_only):
    out, removed, kept = [], [], 0
    for line in text.splitlines(keepends=True):
        if '"kr_graphic|' in line and line.lstrip().startswith("(keepout"):
            label = re.search(r'"(kr_graphic\|[^"]*)"', line).group(1)
            gone = any(re.search(p, label) for p in drop) or (keep_only and not re.search(keep_only, label))
            if gone:
                removed.append(label)
                continue
            kept += 1
        out.append(line)
    counts = {}
    for label in removed:
        counts[label] = counts.get(label, 0) + 1
    return "".join(out), counts, kept


def graphic_contacts(pcbnew, board_path):
    """{graphic id: sorted nets of routed tracks/vias whose copper touches it} for every footprint
    or board graphic on a mask layer, using KiCad's effective shapes and the board's
    solder-mask-to-copper clearance. A tented via's copper counts: it is exposed if it meets
    the aperture."""
    board = pcbnew.LoadBoard(board_path)
    ds = board.GetDesignSettings()
    clr = ds.m_SolderMaskToCopperClearance
    mask_to_cu = {pcbnew.F_Mask: pcbnew.F_Cu, pcbnew.B_Mask: pcbnew.B_Cu}
    items = [(it, None) for it in board.GetDrawings()]
    for fp in board.GetFootprints():
        items += [(it, fp) for it in fp.GraphicalItems()]
    out = {}
    for it, fp in items:
        for ml, cl in mask_to_cu.items():
            if not it.IsOnLayer(ml):
                continue
            shape = it.GetEffectiveShape(ml)
            nets = set()
            for t in board.GetTracks():
                if not t.IsOnLayer(cl):
                    continue
                if shape.Collide(t.GetEffectiveShape(cl), clr):
                    nets.add(t.GetNetname())
            key = "%s|%s|%s|%s" % (fp.GetReference() if fp else "board", board.GetLayerName(ml),
                                   it.GetClass(), it.m_Uuid.AsString())
            out[key] = sorted(nets)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tools", required=True)
    ap.add_argument("--router", required=True)
    ap.add_argument("--board", required=True)
    ap.add_argument("--stripped", required=True)
    ap.add_argument("--dsn", required=True)
    ap.add_argument("--name", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--drop", action="append", default=[])
    ap.add_argument("--keep-only", default="")
    a = ap.parse_args()
    sys.path.insert(0, os.path.abspath(a.tools))
    import kicad_roundtrip as kr
    pcbnew = kr._pcbnew()

    os.makedirs(a.out, exist_ok=True)
    stem = os.path.join(a.out, a.name)
    with open(a.dsn, encoding="utf-8") as f:
        text, removed, kept = filter_dsn(f.read(), a.drop, a.keep_only)
    dsn = stem + ".dsn"
    with open(dsn, "w", encoding="utf-8") as f:
        f.write(text)
    # The stripped board is shared by every variant of a board: copy it, and its project
    # files, so each import starts from the same bytes.
    stripped = stem + ".stripped.kicad_pcb"
    shutil.copyfile(a.stripped, stripped)
    kr.copy_project_rules(a.stripped, stripped)
    ses, report, routed = stem + ".ses", stem + ".route.json", stem + ".routed.kicad_pcb"
    rules = kr.project_rules(a.board)
    cmd = [a.router, "--input", dsn, "--output", ses, "--report", report] + rules
    t0 = time.perf_counter()
    proc = subprocess.run(cmd, capture_output=True, text=True)
    res = {"name": a.name, "router": a.router, "rules": rules, "router_exit": proc.returncode,
           "route_seconds_hosted": round(time.perf_counter() - t0, 2),
           "removed_graphic_lines": removed, "kept_graphic_lines": kept,
           "router_stderr_tail": proc.stderr[-1500:]}
    if proc.returncode not in (0, 2) or not os.path.exists(ses):
        res["error"] = "router failed"
        print(json.dumps(res))
        json.dump(res, open(stem + ".json", "w"), indent=2)
        return 1
    with open(report) as f:
        rr = json.load(f)
    res["router_report"] = {k: rr.get(k) for k in ("connections", "connections_routed", "expansions", "searches",
                                                   "unrouted_nets", "unrouted_details", "iterations",
                                                   "nets_dropped_by_verifier")}
    res["router_notes"] = [n for n in rr.get("notes", []) if "terminal" in n or "stub" in n or "escape" in n]
    kr.import_ses(stripped, ses, routed)
    base = kr.drc(stripped, stem + ".unrouted.drc.json")
    after = kr.drc(routed, stem + ".routed.drc.json")
    res["new_violations"] = kr.new_violations(after, base)
    res["routed_violation_types"] = after["violation_types"]
    res["baseline_violation_types"] = base["violation_types"]
    res["score"], res["off_board"] = kr.scored(stripped, routed, False, False, rr)
    res["copper"] = kr.copper_stats(routed)
    contacts = graphic_contacts(pcbnew, routed)
    res["mask_graphic_contacts"] = {k: v for k, v in contacts.items() if v}
    res["mask_graphics_multi_net"] = {k: v for k, v in contacts.items() if len(v) > 1}
    json.dump(res, open(stem + ".json", "w"), indent=2)
    short = {k: res[k] for k in ("name", "score", "new_violations", "mask_graphics_multi_net")}
    short["router"] = "%s/%s exp %s" % (rr.get("connections_routed"), rr.get("connections"), rr.get("expansions"))
    short["contacts"] = res["mask_graphic_contacts"]
    print(json.dumps(short))
    return 0


if __name__ == "__main__":
    sys.exit(main())
