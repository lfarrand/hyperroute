#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the C10 demo pads with KiCad 10.0.9. Use a separate output directory."""
import argparse
from collections import Counter
import csv
import hashlib
import json
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
SWEEPS = HERE.parent
SOURCE = SWEEPS / "2026-12-17_c10-final-access/demo_pads.csv"
BASE = SWEEPS / "2026-12-19_item94-escape-lanes/results.json"
sys.path.insert(0, str(SWEEPS.parents[1] / "tools"))


def targets():
    groups = {}
    with SOURCE.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            if row["status"] == "open":
                groups.setdefault(row["board"], {}).setdefault(row["net"], []).append(row["pad"])
    return groups


def check_copper_trace(name, row, nets, expected):
    """Verify the offline copper-diff trace for changed target nets."""
    trace = row.get("copper_trace")
    if not isinstance(trace, dict):
        raise ValueError(f"{name}: missing copper_trace")
    for field in ("clearance_um", "grid_um", "x_phase_um", "nets"):
        if field not in trace:
            raise ValueError(f"{name}: copper_trace missing {field}")
    clr = trace["clearance_um"]
    if not isinstance(clr, (int, float)) or isinstance(clr, bool) or clr <= 0:
        raise ValueError(f"{name}: invalid copper_trace clearance_um")
    if not isinstance(trace["grid_um"], dict) or not isinstance(trace["x_phase_um"], dict):
        raise ValueError(f"{name}: invalid copper_trace grid metadata")
    for mode in ("fixed", "narrow"):
        g = trace["grid_um"].get(mode)
        xp = trace["x_phase_um"].get(mode)
        if not isinstance(g, (int, float)) or isinstance(g, bool) or g <= 0:
            raise ValueError(f"{name}: invalid copper_trace grid_um for {mode}")
        if not isinstance(xp, (int, float)) or isinstance(xp, bool):
            raise ValueError(f"{name}: invalid copper_trace x_phase_um for {mode}")
    traced = trace["nets"]
    if not isinstance(traced, dict):
        raise ValueError(f"{name}: copper_trace nets must be a mapping")
    changed = {
        n for n in nets
        if row["fixed"]["open_by_target"][n] != expected[n]
        or row["narrow"]["open_by_target"][n] != expected[n]
    }
    if not changed.issubset(traced.keys()) or not set(traced.keys()).issubset(nets.keys()):
        raise ValueError(f"{name}: copper_trace net set mismatch")
    for net, rec in traced.items():
        all_pads = None
        for key, open_count in (
            ("groups_ref", expected[net]),
            ("groups_fixed", row["fixed"]["open_by_target"][net]),
            ("groups_narrow", row["narrow"]["open_by_target"][net]),
        ):
            grp = rec.get(key)
            if not isinstance(grp, list) or not grp or any(not g for g in grp):
                raise ValueError(f"{name} {net}: invalid {key}")
            if len(grp) - 1 != open_count:
                raise ValueError(f"{name} {net}: {key} open count mismatch")
            flat = [p for g in grp for p in g]
            if len(flat) != len(set(flat)):
                raise ValueError(f"{name} {net}: duplicate pad in {key}")
            pad_set = set(flat)
            if not pad_set.issuperset(nets[net]):
                raise ValueError(f"{name} {net}: target pad missing in {key}")
            if all_pads is None:
                all_pads = pad_set
            elif pad_set != all_pads:
                raise ValueError(f"{name} {net}: pad set changed in {key}")
        for count_key in (
            "segments_ref", "vias_ref", "segments_fixed", "vias_fixed",
            "segments_narrow", "vias_narrow",
        ):
            val = rec.get(count_key)
            if not isinstance(val, int) or isinstance(val, bool) or val < 0:
                raise ValueError(f"{name} {net}: invalid {count_key}")
        for map_key in (
            "removed_ref_conflicts_in_fixed_um",
            "added_fixed_conflicts_in_ref_um",
            "added_fixed_conflicts_in_narrow_um",
            "nearest_fixed_copper_to_removed_ref_um",
        ):
            val = rec.get(map_key)
            if not isinstance(val, dict) or any(
                not isinstance(v, (int, float)) or isinstance(v, bool) for v in val.values()
            ):
                raise ValueError(f"{name} {net}: invalid {map_key}")


def check(data):
    """Cross-check the evidence against pc/0034 and the C10 pad list."""
    groups = targets()
    baseline = {r["board"]: r for r in json.loads(BASE.read_text(encoding="utf-8"))}
    if data.keys() != groups.keys():
        raise ValueError("Wrong set of boards")
    for name, nets in groups.items():
        row = data[name]
        ref = baseline[name]
        expected = ref["open_by_net"]
        if (row["targets"] != nets or {n: len(p) for n, p in nets.items()} != expected
                or row["default_open"] != expected or row["reference_sha256"] != ref["ses_sha256"]):
            raise ValueError(f"{name}: the pad list or the session differs from the reference")
        if row["selected"]["open_by_target"] != dict.fromkeys(nets, 0):
            raise ValueError(f"{name}: a selected net is missing or open")
        gains = [n for n in nets if row["fixed"]["open_by_target"][n] == 0]
        if ("narrow" in row) != bool(gains):
            raise ValueError(f"{name}: check the narrow run")
        for mode in ("selected", "fixed", "narrow"):
            if mode not in row:
                continue
            trial = row[mode]
            counts = trial["open_by_target"]
            if (trial["router_exit"] not in (0, 2) or trial["new_violations"] != []
                    or trial["class_width_issues"] != []
                    or trial["dsn_body_sha256"] != ref["dsn_body_sha256"]
                    or counts.keys() != nets.keys() or any(v < 0 for v in counts.values())):
                raise ValueError(f"{name} {mode}: check input, exit, net counts and DRC")
            if mode == "selected":
                if trial["router_exit"] != 0 or trial["routed"] != trial["target_connections"]:
                    raise ValueError(f"{name}: the selected counts differ")
            else:
                chosen = gains if mode == "narrow" else sorted(nets)
                explained = {}
                for net, pads in trial["explain"].items():
                    if len({entry["pad"] for entry in pads}) != len(pads):
                        raise ValueError(f"{name} {mode}: duplicate pad on {net}")
                    explained[net] = len(pads)
                if explained != {n: counts[n] for n in chosen if counts[n]}:
                    raise ValueError(f"{name} {mode}: check the explanations")
                if (trial["rerouted"] != chosen or trial["other_copper_changed"] != []
                        or trial["routed"] != ref["connections"] - sum(counts.values())
                        or any(counts[n] != expected[n] for n in nets if n not in chosen)):
                    raise ValueError(f"{name} {mode}: check other copper and the board total")
        if "narrow" in row:
            check_copper_trace(name, row, nets, expected)


def count_opens(path, nets):
    """Count the groups of pads that KiCad connects on each target net."""
    import pcbnew

    board = pcbnew.LoadBoard(str(path))
    if board is None:
        raise ValueError(f"Cannot load {path}")
    board.BuildConnectivity()
    graph = board.GetConnectivity()
    pads = {net: {} for net in nets}
    names = {net: set() for net in nets}
    for fp in board.GetFootprints():
        for pad in fp.Pads():
            net = pad.GetNetname()
            if net in pads:
                names[net].add(f"{fp.GetReference()}-{pad.GetNumber()}")
                pads[net][pad.m_Uuid.AsString()] = pad
    counts = {}
    for net, members in pads.items():
        if len(members) < 2 or not names[net].issuperset(nets[net]):
            raise ValueError(f"{path}: check the pads on {net}")
        groups = set()
        for uid, pad in members.items():
            connected = {p.m_Uuid.AsString() for p in graph.GetConnectedItems(pad)
                         if p.Type() == pcbnew.PCB_PAD_T}
            groups.add(frozenset(connected | {uid}))
        if set().union(*groups) != members.keys() or sum(map(len, groups)) != len(members):
            raise ValueError(f"{path}: inconsistent pad groups on {net}")
        counts[net] = len(groups) - 1
    return counts


def _board_snapshot(pcb_path, nets):
    """Load connected pad groups and all track/via geometry from a KiCad board."""
    import pcbnew

    board = pcbnew.LoadBoard(str(pcb_path))
    if board is None:
        raise ValueError(f"Cannot load {pcb_path}")
    board.BuildConnectivity()
    graph = board.GetConnectivity()
    pads_by_net = {n: {} for n in nets}
    labels = {}
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        for pad in fp.Pads():
            net = pad.GetNetname()
            if net in pads_by_net:
                uid = pad.m_Uuid.AsString()
                pads_by_net[net][uid] = pad
                labels[uid] = f"{ref}-{pad.GetNumber()}"
    groups = {}
    for net, members in pads_by_net.items():
        seen = set()
        parts = []
        for uid, pad in members.items():
            if uid in seen:
                continue
            linked = {
                p.m_Uuid.AsString()
                for p in graph.GetConnectedItems(pad)
                if p.Type() == pcbnew.PCB_PAD_T
            } | {uid}
            seen |= linked
            parts.append(sorted(labels[u] for u in linked if u in labels))
        parts.sort(key=lambda g: (-len(g), g))
        groups[net] = parts
    copper = {}
    for trk in board.GetTracks():
        net = trk.GetNetname()
        if trk.Type() == pcbnew.PCB_VIA_T:
            pos = trk.GetPosition()
            item = ("via", "via", trk.GetWidth(pcbnew.F_Cu), (pos.x, pos.y), (pos.x, pos.y))
        else:
            s, e = trk.GetStart(), trk.GetEnd()
            a, b = sorted(((s.x, s.y), (e.x, e.y)))
            item = ("seg", board.GetLayerName(trk.GetLayer()), trk.GetWidth(), a, b)
        copper.setdefault(net, []).append(item)
    pro = json.loads(pcb_path.with_suffix(".kicad_pro").read_text(encoding="utf-8"))
    default_clr_nm = 200000
    for cls in pro.get("net_settings", {}).get("classes", []):
        if cls.get("name") == "Default":
            default_clr_nm = int(round(cls.get("clearance", 0.2) * 1e6))
            break
    return groups, copper, default_clr_nm


def _piece_conflicts(pieces, net, other_copper, limit_nm):
    import pcbnew

    hits = {}
    for _kind, layer, width, a, b in pieces:
        seg = pcbnew.SEG(*a, *b)
        left, right = min(a[0], b[0]), max(a[0], b[0])
        low, high = min(a[1], b[1]), max(a[1], b[1])
        for onet, oitems in other_copper.items():
            if onet == net:
                continue
            for _okind, olayer, owidth, oa, ob in oitems:
                if olayer != layer and "via" not in (layer, olayer):
                    continue
                radii = (width + owidth) // 2
                box = radii + limit_nm + 50000
                if (max(oa[0], ob[0]) < left - box or min(oa[0], ob[0]) > right + box
                        or max(oa[1], ob[1]) < low - box or min(oa[1], ob[1]) > high + box):
                    continue
                gap = seg.Distance(pcbnew.SEG(*oa, *ob)) - radii
                if gap < limit_nm:
                    if onet not in hits or gap < hits[onet]:
                        hits[onet] = gap
    return {k: round(v / 1000.0, 1) for k, v in sorted(hits.items(), key=lambda kv: (kv[1], kv[0]))}


def _x_phase_um(copper, chosen, grid_um):
    pitch_nm = grid_um * 1000.0
    mods = []
    for net in chosen:
        for kind, _layer, _w, a, b in copper.get(net, []):
            if kind == "seg":
                for x in (a[0], b[0]):
                    m = (x % pitch_nm) / 1000.0
                    if abs(m - grid_um) < 0.1:
                        m = 0.0
                    mods.append(round(m, 1))
    if not mods:
        return 0.0
    return Counter(mods).most_common(1)[0][0]


def trace_board(ref_pcb, fixed_pcb, narrow_pcb, fixed_route_json, narrow_route_json, nets, row):
    """Compute offline pad-group diffs and copper conflicts for changed target nets."""
    g_ref, c_ref, clr_nm = _board_snapshot(ref_pcb, nets)
    g_fix, c_fix, _ = _board_snapshot(fixed_pcb, nets)
    g_nar, c_nar, _ = _board_snapshot(narrow_pcb, nets)
    r_fix = json.loads(fixed_route_json.read_text(encoding="utf-8"))
    r_nar = json.loads(narrow_route_json.read_text(encoding="utf-8"))
    grid_fix = round(float(r_fix["grid_um"]), 4)
    grid_nar = round(float(r_nar["grid_um"]), 4)
    traced = {}
    for net in sorted(nets):
        if g_ref[net] == g_fix[net] and g_ref[net] == g_nar[net]:
            continue
        items_ref = c_ref.get(net, [])
        items_fix = c_fix.get(net, [])
        items_nar = c_nar.get(net, [])
        set_ref = set(items_ref)
        set_fix = set(items_fix)
        removed_rf = [it for it in items_ref if it not in set_fix]
        added_rf = [it for it in items_fix if it not in set_ref]
        near_all = _piece_conflicts(removed_rf, net, c_fix, 400_000)
        near_clean = {k: v for k, v in near_all.items() if v >= clr_nm / 1000.0}
        traced[net] = {
            "groups_ref": g_ref[net],
            "groups_fixed": g_fix[net],
            "groups_narrow": g_nar[net],
            "segments_ref": sum(1 for it in items_ref if it[0] == "seg"),
            "vias_ref": sum(1 for it in items_ref if it[0] == "via"),
            "segments_fixed": sum(1 for it in items_fix if it[0] == "seg"),
            "vias_fixed": sum(1 for it in items_fix if it[0] == "via"),
            "segments_narrow": sum(1 for it in items_nar if it[0] == "seg"),
            "vias_narrow": sum(1 for it in items_nar if it[0] == "via"),
            "removed_ref_conflicts_in_fixed_um": _piece_conflicts(removed_rf, net, c_fix, clr_nm + 1000),
            "added_fixed_conflicts_in_ref_um": _piece_conflicts(added_rf, net, c_ref, clr_nm + 1000),
            "added_fixed_conflicts_in_narrow_um": _piece_conflicts(added_rf, net, c_nar, clr_nm + 1000),
            "nearest_fixed_copper_to_removed_ref_um": dict(list(near_clean.items())[:4]),
        }
    return {
        "clearance_um": round(clr_nm / 1000.0, 1),
        "grid_um": {"fixed": grid_fix, "narrow": grid_nar},
        "x_phase_um": {
            "fixed": _x_phase_um(c_fix, row["fixed"]["rerouted"], grid_fix),
            "narrow": _x_phase_um(c_nar, row["narrow"]["rerouted"], grid_nar),
        },
        "nets": traced,
    }


def other_copper_changed(reference, candidate, chosen):
    import session_copper as sc

    before, after = (p.read_text(encoding="utf-8") for p in (reference, candidate))
    a, pads_a = sc.session_items(before)
    b, pads_b = sc.session_items(after)
    if sc.resolution(before) != sc.resolution(after) or pads_a != pads_b:
        raise ValueError("Session units or via definitions differ")
    return sorted(n for n in (a.keys() | b.keys()) - set(chosen)
                  if Counter(a.get(n, [])) != Counter(b.get(n, [])))


def run(args):
    import pcbnew
    import kicad_roundtrip as rt

    if (pcbnew.GetBuildVersion() != "10.0.9"
            or subprocess.check_output(["kicad-cli", "version"], text=True).strip() != "10.0.9"):
        raise ValueError("Use KiCad 10.0.9")
    if args.trace_only:
        data = json.loads(args.trace_only.read_text(encoding="utf-8"))
        for name, nets in targets().items():
            row = data[name]
            if "narrow" not in row:
                continue
            ref_ses = args.reference / (name + ".ses")
            fix_ses = args.out / "fixed" / name / (name + ".ses")
            nar_ses = args.out / "narrow" / name / (name + ".ses")
            if (sha256(ref_ses) != row["reference_sha256"]
                    or sha256(fix_ses) != row["fixed"]["ses_sha256"]
                    or sha256(nar_ses) != row["narrow"]["ses_sha256"]):
                raise ValueError(f"{name}: saved session SHA-256 mismatch")
            row["copper_trace"] = trace_board(
                args.reference / (name + ".routed.kicad_pcb"),
                args.out / "fixed" / name / (name + ".routed.kicad_pcb"),
                args.out / "narrow" / name / (name + ".routed.kicad_pcb"),
                args.out / "fixed" / name / (name + ".route.json"),
                args.out / "narrow" / name / (name + ".route.json"),
                nets,
                row,
            )
        check(data)
        args.trace_only.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n",
                                   encoding="utf-8")
        return
    data = {}
    for name, nets in targets().items():
        source = args.demos / name.lower() / (name + ".kicad_pcb")
        ses = args.reference / (name + ".ses")
        row = data[name] = {"targets": nets, "reference_sha256": sha256(ses)}
        for mode in ("selected", "fixed", "narrow"):
            chosen = sorted(nets)
            if mode == "narrow":
                chosen = [n for n in nets if row["fixed"]["open_by_target"][n] == 0]
                if not chosen:
                    continue
            out = args.out / mode / name
            out.mkdir(parents=True, exist_ok=True)
            flags = ["--only-nets", ",".join(chosen)]
            if mode != "selected":
                flags = ["--initial-session", str(ses), *flags,
                         "--reroute-nets", ",".join(chosen), "--explain-unrouted"]
            result = rt.run(str(source), str(out), str(args.router), flags, route_timeout=3600)
            if result.get("error") or result["timed_out"]:
                raise RuntimeError(f"{name}: {result.get('error')} {result['router_stderr']}")
            trial = row[mode] = measure(out, name, nets, result)
            if mode != "selected":
                trial["rerouted"] = chosen
                trial["other_copper_changed"] = other_copper_changed(ses, out / (name + ".ses"), chosen)
            if mode == "fixed":
                original = out / (name + ".default.kicad_pcb")
                rt.import_ses(str(out / (name + ".kicad_pcb")), str(ses), str(original))
                row["default_open"] = count_opens(original, nets)
        if "narrow" in row:
            row["copper_trace"] = trace_board(
                args.reference / (name + ".routed.kicad_pcb"),
                args.out / "fixed" / name / (name + ".routed.kicad_pcb"),
                args.out / "narrow" / name / (name + ".routed.kicad_pcb"),
                args.out / "fixed" / name / (name + ".route.json"),
                args.out / "narrow" / name / (name + ".route.json"),
                nets,
                row,
            )
    check(data)
    (args.out / "results.json").write_text(json.dumps(data, indent=2, sort_keys=True) + "\n",
                                           encoding="utf-8")


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def measure(out, name, nets, result):
    # The first DSN line contains the export path.
    body = (out / (name + ".dsn")).read_bytes().split(b"\n", 1)[1]
    return {
        "dsn_body_sha256": hashlib.sha256(body).hexdigest(),
        "ses_sha256": sha256(out / (name + ".ses")),
        "router_exit": result["router_exit"],
        "new_violations": result["new_violations"],
        "class_width_issues": result["class_width_issues"],
        "routed": result["score"]["routed"],
        "target_connections": result["router"]["connections"],
        "explain": {
            item["net"]: [{"pad": e["pad"], "kind": e["kind"],
                           "blockers": [b["net"] for b in e["blockers"]]} for e in item["explain"]]
            for item in result["router"]["unrouted_details"]
        },
        "open_by_target": count_opens(out / (name + ".routed.kicad_pcb"), nets),
    }


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("router", type=Path)
    parser.add_argument("demos", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("out", type=Path)
    parser.add_argument("--trace-only", type=Path, default=None,
                        help="Update copper_trace in an existing results.json from saved KiCad boards.")
    run(parser.parse_args())
