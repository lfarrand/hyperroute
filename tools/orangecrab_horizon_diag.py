#!/usr/bin/env python3
"""Hosted OrangeCrab horizon & first-divergence diagnostic (3cc3823, all 6 x 375 um floors).

Diagnostic only (not a global iteration change). Uses archived DSNs from Run 45345672034
(artifact 14898441483) and the pinned 3cc3823 Release binary (-ffp-contract=off, KiCad 10.0.8,
--large-pages --threads 2):
  1. diag_control_profile:     Arm A archived Control DSN (0 HR_PAD_V1), default + --profile-nets
  2. diag_candidate_profile:   Arm C archived #100 DSN (6 HR_PAD_V1), default + --profile-nets
  3. diag_candidate_horizon19: Arm C archived #100 DSN (6 HR_PAD_V1), --stall-iterations 0 --max-iterations 19 --profile-nets

Scores native and router connectivity, exact ECP5_VREF and all-net physical pad components,
SES/copper geometry, fiducial clearance gaps, DRC multiset, expansion cost, and exact first
differing net/geometry in Pass 1..3 via --profile-nets.
"""

import argparse
import hashlib
import importlib.util
import json
import math
import os
import re
import shutil
import subprocess
import sys
from collections import Counter, defaultdict
from pathlib import Path

BOARD_NAME = "orangecrab_ext_pll"
BOARD_REL = Path("bench/corpus/krt/orangecrab_ext_pll.kicad_pcb")
EXPECTED_PCB_SHA256 = "1d2fe889430ccfe48a72d3054ae92f04893ba59d2e70e8b7c1d809843741f0ec"
EXPECTED_CTRL_DSN_BODY = "70f20335a5b5ee8bca342b0acca9afdde6a2c11fc7d94dc7c9bb7780fac4f484"
EXPECTED_CAND_DSN_BODY = "659208b559b6fcdb8dd92cc48a9e82295f7ec7833dddd1273a9511a91cd5f779"
EXPECTED_CTRL_SES_SHA = "c91ea3a0ba36ef7efd1c6fbd4f42aabf51b2dcfc59a51543abeeaf4a5cb69c16"
EXPECTED_CAND_SES_SHA = "1ce68e5ea9ae85772aacca913e300b5a7022a7d995b52ff63ca839642b875cd9"

GRID_ORIGIN = (134250.0, -114650.0)
GRID_UM = 100.0
FIDUCIALS = [
    {"ref": "FID1", "layer": "B.Cu", "diam_um": 750.0, "x_um": 137427.0, "y_um": -97425.0, "floor_um": 375.0},
    {"ref": "FID2", "layer": "F.Cu", "diam_um": 750.0, "x_um": 144527.0, "y_um": -94350.0, "floor_um": 375.0},
    {"ref": "FID3", "layer": "B.Cu", "diam_um": 750.0, "x_um": 181002.0, "y_um": -92525.0, "floor_um": 375.0},
    {"ref": "FID4", "layer": "F.Cu", "diam_um": 750.0, "x_um": 181902.0, "y_um": -109775.0, "floor_um": 375.0},
    {"ref": "FID5", "layer": "B.Cu", "diam_um": 750.0, "x_um": 180602.0, "y_um": -111100.0, "floor_um": 375.0},
    {"ref": "FID6", "layer": "F.Cu", "diam_um": 750.0, "x_um": 180977.0, "y_um": -95300.0, "floor_um": 375.0},
]


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    return sha256_bytes(path.read_bytes())


def load_module(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, str(path))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def parse_sexpr(text: str):
    tokens = re.findall(r'"[^"]*"|\(|\)|[^\s()]+', text)
    stack = [[]]
    for t in tokens:
        if t == "(":
            lst = []
            stack[-1].append(lst)
            stack.append(lst)
        elif t == ")":
            stack.pop()
        else:
            if len(t) >= 2 and t[0] == '"' and t[-1] == '"':
                t = t[1:-1]
            stack[-1].append(t)
    return stack[0][0]


def fc(node, head):
    return next((x for x in node[1:] if isinstance(x, list) and x and x[0] == head), None)


def fa(node, head):
    return [x for x in node[1:] if isinstance(x, list) and x and x[0] == head]


def dsn_body_sha256(dsn_path: Path):
    lines = dsn_path.read_text(encoding="utf-8").splitlines(keepends=True)
    if not lines or not lines[0].startswith("(pcb "):
        raise ValueError(f"Unexpected DSN header in {dsn_path}")
    return sha256_bytes("".join(lines[1:]).encode("utf-8"))


def dsn_net_names(dsn_path: Path):
    tree = parse_sexpr(dsn_path.read_text(encoding="utf-8"))
    nw = fc(tree, "network")
    return [n[1] for n in fa(nw, "net")]


def dist_pt_seg(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    if l2 == 0.0:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / l2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def summarize_ses(ses_path: Path):
    raw = ses_path.read_bytes()
    tree = parse_sexpr(raw.decode("utf-8"))
    routes = fc(tree, "routes")
    res = fc(routes, "resolution")
    scale = 1.0 / float(res[2]) if res[1] == "um" else 1000.0 / float(res[2])
    lib = fc(routes, "library_out")
    via_diams = {}
    if lib:
        for ps in fa(lib, "padstack"):
            diams = {}
            for sh in fa(ps, "shape"):
                for elem in sh[1:]:
                    if isinstance(elem, list) and elem[0] == "circle":
                        diams[elem[1]] = float(elem[2]) * scale
            via_diams[ps[1]] = diams
    net_out = fc(routes, "network_out")
    nets = {}
    tot_w = tot_v = 0
    tot_len = 0.0
    for item in fa(net_out, "net"):
        wires, vias = [], []
        nlen = 0.0
        for sub in item[2:]:
            if isinstance(sub, list) and sub[0] == "wire":
                p = fc(sub, "path")
                w = float(p[2]) * scale
                coords = [float(v) * scale for v in p[3:]]
                pts = [(coords[i], coords[i + 1]) for i in range(0, len(coords), 2)]
                wires.append((p[1], w, pts))
                for i in range(len(pts) - 1):
                    nlen += math.hypot(pts[i + 1][0] - pts[i][0], pts[i + 1][1] - pts[i][1])
            elif isinstance(sub, list) and sub[0] == "via":
                vias.append((sub[1], float(sub[2]) * scale, float(sub[3]) * scale))
        nets[item[1]] = {"wires": wires, "vias": vias, "length_mm": round(nlen / 1000.0, 2)}
        tot_w += len(wires)
        tot_v += len(vias)
        tot_len += nlen

    min_gap = None
    under_385 = 0
    for f in FIDUCIALS:
        frad = f["diam_um"] / 2.0
        for nname, nd in nets.items():
            for wlayer, ww, pts in nd["wires"]:
                if wlayer != f["layer"]:
                    continue
                for i in range(len(pts) - 1):
                    gap = dist_pt_seg(f["x_um"], f["y_um"], pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1]) - frad - ww / 2.0
                    if gap < 385.0:
                        under_385 += 1
                    if min_gap is None or gap < min_gap["gap_um"]:
                        min_gap = {"fid": f["ref"], "net": nname, "kind": "wire", "gap_um": round(gap, 2)}
            for vp, vx, vy in nd["vias"]:
                vd = via_diams.get(vp, {}).get(f["layer"], 0.0)
                if vd > 0:
                    gap = math.hypot(f["x_um"] - vx, f["y_um"] - vy) - frad - vd / 2.0
                    if gap < 385.0:
                        under_385 += 1
                    if min_gap is None or gap < min_gap["gap_um"]:
                        min_gap = {"fid": f["ref"], "net": nname, "kind": "via", "gap_um": round(gap, 2)}

    ecp5 = nets.get("ECP5_VREF", {"wires": [], "vias": [], "length_mm": 0.0})
    return {
        "raw_sha256": sha256_bytes(raw),
        "bytes": len(raw),
        "nets_with_copper": len(nets),
        "wires": tot_w,
        "vias": tot_v,
        "length_mm": round(tot_len / 1000.0, 2),
        "ecp5_vref_copper": {"wires": len(ecp5["wires"]), "vias": len(ecp5["vias"]), "length_mm": ecp5["length_mm"]},
        "fiducial_gaps_under_385um": under_385,
        "closest_fiducial_copper": min_gap,
    }


def extract_native_pad_components(board_path: Path):
    import pcbnew

    board = pcbnew.LoadBoard(str(board_path))
    board.BuildConnectivity()
    conn = board.GetConnectivity()
    unconnected_count = conn.GetUnconnectedCount(False)

    items_by_net = defaultdict(list)
    pad_meta = {}
    uuid_to_net = {}
    for fp in board.GetFootprints():
        ref = fp.GetReference()
        for pad in fp.Pads():
            net = pad.GetNetname()
            if not net:
                continue
            uid = pad.m_Uuid.AsString()
            items_by_net[net].append(uid)
            pad_meta[uid] = [f"{ref}-{pad.GetNumber()}", uid]
            uuid_to_net[uid] = net
    tracks = list(board.GetTracks())
    for t in tracks:
        net = t.GetNetname()
        if not net:
            continue
        uid = t.m_Uuid.AsString()
        items_by_net[net].append(uid)
        uuid_to_net[uid] = net

    parent = {u: u for uids in items_by_net.values() for u in uids}

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    def union(a, b):
        ra, rb = find(a), find(b)
        if ra != rb:
            parent[ra] = rb

    for it in tracks + [pad for fp in board.GetFootprints() for pad in fp.Pads()]:
        uid = it.m_Uuid.AsString()
        net = uuid_to_net.get(uid)
        if net is None:
            continue
        touching = list(conn.GetConnectedPads(it))
        if it.GetClass() != "PAD":
            touching += list(conn.GetConnectedTracks(it))
        for other in touching:
            ouid = other.m_Uuid.AsString()
            if uuid_to_net.get(ouid) == net:
                union(uid, ouid)

    comps_by_net = {}
    counts_by_net = {}
    for net in sorted(items_by_net):
        groups = defaultdict(list)
        pad_count = 0
        for u in items_by_net[net]:
            if u in pad_meta:
                pad_count += 1
                groups[find(u)].append(pad_meta[u])
        if pad_count == 0:
            continue
        sorted_groups = sorted(
            (sorted(g, key=lambda x: (x[0], x[1])) for g in groups.values()),
            key=lambda g: (-len(g), g[0][0], g[0][1]),
        )
        comps_by_net[net] = sorted_groups
        counts_by_net[net] = [pad_count, len(sorted_groups)]

    recomputed = sum(max(0, len(g) - 1) for g in comps_by_net.values())
    if recomputed != unconnected_count:
        raise RuntimeError(f"Open sum mismatch: {recomputed} != {unconnected_count}")
    return {"unconnected_count": unconnected_count, "components_by_net": comps_by_net, "counts_by_net": counts_by_net}


def drc_multiset_diff(unrouted_drc: Path, routed_drc: Path):
    u = json.loads(unrouted_drc.read_text(encoding="utf-8"))
    r = json.loads(routed_drc.read_text(encoding="utf-8"))

    def sig(v):
        items = tuple(sorted((it.get("uuid", ""), it.get("description", "")) for it in v.get("items", [])))
        return (v.get("type", ""), v.get("severity", ""), v.get("description", ""), items)

    uc = Counter(sig(v) for v in u.get("violations", []))
    rc = Counter(sig(v) for v in r.get("violations", []))
    added = rc - uc
    gone = uc - rc
    return {
        "before_count": len(u.get("violations", [])),
        "after_count": len(r.get("violations", [])),
        "new_count": sum(added.values()),
        "gone_count": sum(gone.values()),
        "new_signatures": [f"{k[0]}|{k[2]}" for k, n in added.items() for _ in range(n)],
        "gone_signatures": [f"{k[0]}|{k[2]}" for k, n in gone.items() for _ in range(n)],
    }


def box_um_from_grid(gbox):
    if not gbox or gbox[2] < gbox[0] or gbox[3] < gbox[1]:
        return None
    ox, oy = GRID_ORIGIN
    return [ox + gbox[0] * GRID_UM, oy + gbox[1] * GRID_UM, ox + gbox[2] * GRID_UM, oy + gbox[3] * GRID_UM]


def fiducials_overlapping_um_box(ubox, pad_radius_um=931.0):
    if not ubox:
        return []
    hits = []
    for f in FIDUCIALS:
        if (
            f["x_um"] + pad_radius_um >= ubox[0]
            and f["x_um"] - pad_radius_um <= ubox[2]
            and f["y_um"] + pad_radius_um >= ubox[1]
            and f["y_um"] - pad_radius_um <= ubox[3]
        ):
            hits.append(f["ref"])
    return hits


def analyze_first_divergence(ctrl_rj: dict, cand_rj: dict, net_names: list):
    """Compare --profile-nets records pass-by-pass to find exact first differing net & geometry."""
    # Verify net_names index matches conflicts table
    for rj in (ctrl_rj, cand_rj):
        for p in rj.get("phases", []):
            for row in p.get("conflicts", []):
                nidx, nname = row[0], row[1]
                if net_names[nidx] != nname:
                    raise RuntimeError(f"Net index mismatch: dsn[{nidx}]={net_names[nidx]} vs report={nname}")

    c_neg = [p for p in ctrl_rj["phases"] if p["phase"].startswith("negotiate ")]
    k_neg = [p for p in cand_rj["phases"] if p["phase"].startswith("negotiate ")]

    pass_diffs = []
    for pi in range(min(3, len(c_neg), len(k_neg))):
        cp, kp = c_neg[pi], k_neg[pi]
        cols = cp.get("net_columns", [])
        idx_map = {c: i for i, c in enumerate(cols)}
        cnets = cp.get("nets", [])
        knets = kp.get("nets", [])
        diff_nets = []
        for row_i in range(max(len(cnets), len(knets))):
            cr = cnets[row_i] if row_i < len(cnets) else None
            kr = knets[row_i] if row_i < len(knets) else None
            if cr != kr:
                nid = cr[idx_map["net"]] if cr else kr[idx_map["net"]]
                nname = net_names[nid]
                c_read_um = box_um_from_grid(cr[idx_map["read"]]) if cr else None
                k_read_um = box_um_from_grid(kr[idx_map["read"]]) if kr else None
                c_new_um = box_um_from_grid(cr[idx_map["route_new"]]) if cr else None
                k_new_um = box_um_from_grid(kr[idx_map["route_new"]]) if kr else None
                diff_nets.append({
                    "row_index": row_i,
                    "order": cr[idx_map["order"]] if cr else kr[idx_map["order"]],
                    "net_index": nid,
                    "net_name": nname,
                    "batch_ctrl": cr[idx_map["batch"]] if cr else None,
                    "batch_cand": kr[idx_map["batch"]] if kr else None,
                    "expansions_ctrl": cr[idx_map["expansions"]] if cr else None,
                    "expansions_cand": kr[idx_map["expansions"]] if kr else None,
                    "expansions_delta": (kr[idx_map["expansions"]] - cr[idx_map["expansions"]]) if (cr and kr) else None,
                    "solo_exp_ctrl": cr[idx_map["solo_expansions"]] if cr else None,
                    "solo_exp_cand": kr[idx_map["solo_expansions"]] if kr else None,
                    "complete_ctrl": cr[idx_map["complete"]] if cr else None,
                    "complete_cand": kr[idx_map["complete"]] if kr else None,
                    "read_grid_ctrl": cr[idx_map["read"]] if cr else None,
                    "read_grid_cand": kr[idx_map["read"]] if kr else None,
                    "route_new_grid_ctrl": cr[idx_map["route_new"]] if cr else None,
                    "route_new_grid_cand": kr[idx_map["route_new"]] if kr else None,
                    "read_box_fids_ctrl": fiducials_overlapping_um_box(c_read_um),
                    "read_box_fids_cand": fiducials_overlapping_um_box(k_read_um),
                    "route_new_box_fids_ctrl": fiducials_overlapping_um_box(c_new_um),
                    "route_new_box_fids_cand": fiducials_overlapping_um_box(k_new_um),
                })

        # Conflict diff at end of pass
        cc_map = {row[1]: {"vertices": row[2], "box": row[3:7], "hash": row[7]} for row in cp.get("conflicts", [])}
        kc_map = {row[1]: {"vertices": row[2], "box": row[3:7], "hash": row[7]} for row in kp.get("conflicts", [])}
        only_ctrl_conf = sorted(set(cc_map) - set(kc_map))
        only_cand_conf = sorted(set(kc_map) - set(cc_map))
        changed_conf = sorted(n for n in (set(cc_map) & set(kc_map)) if cc_map[n] != kc_map[n])
        pass_diffs.append({
            "pass": pi + 1,
            "total_routed_nets_ctrl": len(cnets),
            "total_routed_nets_cand": len(knets),
            "differing_routed_nets_count": len(diff_nets),
            "first_differing_net": diff_nets[0] if diff_nets else None,
            "first_10_differing_nets": diff_nets[:10],
            "conflicts_ctrl": len(cc_map),
            "conflicts_cand": len(kc_map),
            "conflicts_only_ctrl": only_ctrl_conf,
            "conflicts_only_cand": only_cand_conf,
            "conflicts_changed_hash_or_box": changed_conf,
        })

    # Track ECP5_VREF across all passes in control, candidate default, etc.
    def ecp5_trace(rj):
        out = []
        for p in rj["phases"]:
            if not p["phase"].startswith("negotiate "):
                continue
            pnum = int(p["phase"].split()[1])
            cols = {c: i for i, c in enumerate(p.get("net_columns", []))}
            nrow = next((r for r in p.get("nets", []) if net_names[r[cols["net"]]] == "ECP5_VREF"), None)
            crow = next((r for r in p.get("conflicts", []) if r[1] == "ECP5_VREF"), None)
            out.append({
                "pass": pnum,
                "routed": nrow is not None,
                "expansions": nrow[cols["expansions"]] if nrow else 0,
                "solo_expansions": nrow[cols["solo_expansions"]] if nrow else 0,
                "complete": nrow[cols["complete"]] if nrow else None,
                "route_new_grid": nrow[cols["route_new"]] if nrow else None,
                "in_conflict": crow is not None,
                "conflict_vertices": crow[2] if crow else 0,
                "conflict_hash": crow[7] if crow else None,
            })
        return out

    return {
        "passes_1_to_3": pass_diffs,
        "ecp5_vref_trace_ctrl": ecp5_trace(ctrl_rj),
        "ecp5_vref_trace_cand": ecp5_trace(cand_rj),
    }


def run_arm(arm_name: str, bin_path: Path, kr, dsn_src: Path, stripped_src: Path, unrouted_drc_src: Path,
            out_dir: Path, ev_arm_dir: Path, extra_flags: list, threads: int, timeout_s: int):
    out_dir.mkdir(parents=True, exist_ok=True)
    ev_arm_dir.mkdir(parents=True, exist_ok=True)
    dsn_path = out_dir / f"{BOARD_NAME}.dsn"
    stripped_pcb = out_dir / f"{BOARD_NAME}.kicad_pcb"
    unrouted_drc = out_dir / f"{BOARD_NAME}.unrouted.drc.json"
    ses_path = out_dir / f"{BOARD_NAME}.ses"
    route_json = out_dir / f"{BOARD_NAME}.route.json"
    routed_pcb = out_dir / f"{BOARD_NAME}.routed.kicad_pcb"
    routed_drc = out_dir / f"{BOARD_NAME}.routed.drc.json"

    shutil.copyfile(dsn_src, dsn_path)
    shutil.copyfile(stripped_src, stripped_pcb)
    shutil.copyfile(unrouted_drc_src, unrouted_drc)

    rules_args = kr.project_rules(str(stripped_pcb))
    if rules_args:
        raise RuntimeError(f"{arm_name}: unexpected project_rules: {rules_args}")

    cmd = [
        str(bin_path),
        "--input", str(dsn_path),
        "--output", str(ses_path),
        "--report", str(route_json),
        "--large-pages",
        "--threads", str(threads),
    ] + list(extra_flags)
    proc = subprocess.run(cmd, check=False, capture_output=True, text=True, timeout=timeout_s)
    (out_dir / "router.stdout.txt").write_text(proc.stdout, encoding="utf-8")
    (out_dir / "router.stderr.txt").write_text(proc.stderr, encoding="utf-8")
    if proc.returncode not in (0, 2) or not ses_path.exists() or not route_json.exists():
        raise RuntimeError(f"{arm_name}: hyperroute failed (rc={proc.returncode})\n{proc.stderr[-1000:]}")

    kr.import_ses(str(stripped_pcb), str(ses_path), str(routed_pcb))
    kr.drc(str(routed_pcb), report=str(routed_drc), refill=False)

    for p in (ses_path, route_json, routed_drc):
        shutil.copyfile(p, ev_arm_dir / p.name)

    rj = json.loads(route_json.read_text(encoding="utf-8"))
    stripped_nat = extract_native_pad_components(stripped_pcb)
    routed_nat = extract_native_pad_components(routed_pcb)
    drc_info = drc_multiset_diff(unrouted_drc, routed_drc)
    ses_info = summarize_ses(ses_path)

    (ev_arm_dir / "native-pad-components.json").write_text(
        json.dumps(routed_nat["components_by_net"], indent=2) + "\n", encoding="utf-8"
    )

    arr_bytes = {a["name"]: a["bytes"] for a in rj.get("large_pages", {}).get("arrays", [])}
    edge_val = arr_bytes.get("edge_val")
    ecp5_comps = routed_nat["components_by_net"].get("ECP5_VREF", [])
    ecp5_sizes = sorted((len(g) for g in ecp5_comps), reverse=True)
    ecp5_group_pads = sorted(p[0] for g in ecp5_comps if len(g) > 1 for p in g)
    native_total = stripped_nat["unconnected_count"]
    native_opens = routed_nat["unconnected_count"]
    opens_by_net = {n: len(g) - 1 for n, g in routed_nat["components_by_net"].items() if len(g) > 1}

    neg_passes = [
        {
            "pass": int(p["phase"].split()[1]),
            "expansions": p["expansions"],
            "searches": p["searches"],
            "conflict_nets": p["conflict_nets"],
            "failed": p["repeats"]["failed"],
        }
        for p in rj.get("phases", [])
        if p["phase"].startswith("negotiate ")
    ]
    post_phases = {
        p["phase"]: {"expansions": p["expansions"], "searches": p["searches"], "failed": p["repeats"]["failed"]}
        for p in rj.get("phases", [])
        if not p["phase"].startswith("negotiate ")
    }

    return rj, {
        "arm": arm_name,
        "cmd": cmd,
        "dsn_body_sha256": dsn_body_sha256(dsn_path),
        "native": {
            "routed": native_total - native_opens,
            "total": native_total,
            "opens": native_opens,
            "opens_by_net": opens_by_net,
            "ecp5_vref_opens": len(ecp5_comps) - 1 if ecp5_comps else 0,
            "ecp5_vref_component_sizes": ecp5_sizes,
            "ecp5_vref_group_pads": ecp5_group_pads,
            "ecp5_vref_components": ecp5_comps,
        },
        "router": {
            "routed": rj["connections_routed"],
            "total": rj["connections"],
            "missing": rj["connections"] - rj["connections_routed"],
            "nets_complete": rj["nets_complete"],
            "nets_to_route": rj["nets_to_route"],
            "nets_dropped_by_verifier": rj["nets_dropped_by_verifier"],
            "expansions": rj["expansions"],
            "iterations": rj["iterations"],
            "notes_non_terminal": [n for n in rj.get("notes", []) if "has no legal grid terminal" not in n],
        },
        "static_grid": {"edge_val_bytes": edge_val, "kStaticNear_cells": edge_val // 32 if edge_val else None},
        "phases": {"negotiation": neg_passes, "post": post_phases},
        "ses": ses_info,
        "drc": drc_info,
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", required=True)
    ap.add_argument("--evidence", required=True)
    ap.add_argument("--archived", required=True)
    ap.add_argument("--threads", type=int, default=2)
    ap.add_argument("--timeout", type=int, default=1800)
    args = ap.parse_args()

    ws = Path.cwd().resolve()
    work = Path(args.work).resolve()
    ev = Path(args.evidence).resolve()
    arch = Path(args.archived).resolve()
    work.mkdir(parents=True, exist_ok=True)
    ev.mkdir(parents=True, exist_ok=True)

    src_100 = ws / "src-pr100"
    bin_100 = ws / "build-pr100" / "hyperroute"
    pcb_src = src_100 / BOARD_REL
    if sha256_file(pcb_src) != EXPECTED_PCB_SHA256:
        raise RuntimeError("Corpus PCB SHA-256 mismatch")

    ctrl_dsn_arch = arch / "arm_a_control_9557422" / f"{BOARD_NAME}.dsn"
    cand_dsn_arch = arch / "arm_c_pr100_3cc3823" / f"{BOARD_NAME}.dsn"
    unrouted_drc_arch = arch / "arm_c_pr100_3cc3823" / f"{BOARD_NAME}.unrouted.drc.json"
    if dsn_body_sha256(ctrl_dsn_arch) != EXPECTED_CTRL_DSN_BODY:
        raise RuntimeError(f"Archived control DSN mismatch: {dsn_body_sha256(ctrl_dsn_arch)}")
    if dsn_body_sha256(cand_dsn_arch) != EXPECTED_CAND_DSN_BODY:
        raise RuntimeError(f"Archived candidate DSN mismatch: {dsn_body_sha256(cand_dsn_arch)}")

    # Prepare one clean stripped PCB matching the corpus board (for SES import & native scoring)
    kr = load_module("kr_pr100", src_100 / "tools" / "kicad_roundtrip.py")
    import pcbnew
    prep_dir = work / "prep"
    prep_dir.mkdir(parents=True, exist_ok=True)
    stripped_pcb = prep_dir / f"{BOARD_NAME}.kicad_pcb"
    board = pcbnew.LoadBoard(str(pcb_src))
    kr.strip_for_routing(pcbnew, board, keep_pours=False, keep_tracks=False)
    if not pcbnew.SaveBoard(str(stripped_pcb), board):
        raise RuntimeError("SaveBoard failed for stripped PCB")
    stripped_check = extract_native_pad_components(stripped_pcb)
    if stripped_check["unconnected_count"] != 735:
        raise RuntimeError(f"Unexpected stripped unconnected count: {stripped_check['unconnected_count']}")
    fresh_unrouted_drc = prep_dir / f"{BOARD_NAME}.unrouted.drc.json"
    kr.drc(str(stripped_pcb), report=str(fresh_unrouted_drc), refill=False)
    if drc_multiset_diff(unrouted_drc_arch, fresh_unrouted_drc)["new_count"] != 0 or drc_multiset_diff(unrouted_drc_arch, fresh_unrouted_drc)["gone_count"] != 0:
        raise RuntimeError("Fresh stripped board unrouted DRC differs from archived run 45345672034")

    # Run the 3 diagnostic arms
    ctrl_rj, arm_ctrl = run_arm(
        "diag_control_profile", bin_100, kr, ctrl_dsn_arch, stripped_pcb, fresh_unrouted_drc,
        work / "diag_control_profile", ev / "diag_control_profile", ["--profile-nets"], args.threads, args.timeout,
    )
    cand_rj, arm_cand = run_arm(
        "diag_candidate_profile", bin_100, kr, cand_dsn_arch, stripped_pcb, fresh_unrouted_drc,
        work / "diag_candidate_profile", ev / "diag_candidate_profile", ["--profile-nets"], args.threads, args.timeout,
    )
    hor19_rj, arm_h19 = run_arm(
        "diag_candidate_horizon19", bin_100, kr, cand_dsn_arch, stripped_pcb, fresh_unrouted_drc,
        work / "diag_candidate_horizon19", ev / "diag_candidate_horizon19",
        ["--stall-iterations", "0", "--max-iterations", "19", "--profile-nets"], args.threads, args.timeout,
    )

    # Verify --profile-nets preserved byte-identical SES on both default baselines
    if arm_ctrl["ses"]["raw_sha256"] != EXPECTED_CTRL_SES_SHA:
        raise RuntimeError(f"diag_control_profile SES drift: {arm_ctrl['ses']['raw_sha256']} != {EXPECTED_CTRL_SES_SHA}")
    if arm_cand["ses"]["raw_sha256"] != EXPECTED_CAND_SES_SHA:
        raise RuntimeError(f"diag_candidate_profile SES drift: {arm_cand['ses']['raw_sha256']} != {EXPECTED_CAND_SES_SHA}")

    net_names = dsn_net_names(cand_dsn_arch)
    first_div = analyze_first_divergence(ctrl_rj, cand_rj, net_names)

    # Also trace ECP5_VREF across passes 1..19 in horizon19
    h19_ecp5_trace = []
    for p in hor19_rj["phases"]:
        if not p["phase"].startswith("negotiate "):
            continue
        pnum = int(p["phase"].split()[1])
        cols = {c: i for i, c in enumerate(p.get("net_columns", []))}
        nrow = next((r for r in p.get("nets", []) if net_names[r[cols["net"]]] == "ECP5_VREF"), None)
        crow = next((r for r in p.get("conflicts", []) if r[1] == "ECP5_VREF"), None)
        h19_ecp5_trace.append({
            "pass": pnum,
            "routed": nrow is not None,
            "expansions": nrow[cols["expansions"]] if nrow else 0,
            "complete": nrow[cols["complete"]] if nrow else None,
            "in_conflict": crow is not None,
            "conflict_vertices": crow[2] if crow else 0,
            "conflict_hash": crow[7] if crow else None,
        })

    # Per-net open deltas: horizon19 vs control and horizon19 vs candidate default
    all_nets = sorted(
        set(arm_ctrl["native"]["opens_by_net"])
        | set(arm_cand["native"]["opens_by_net"])
        | set(arm_h19["native"]["opens_by_net"])
    )
    h19_vs_ctrl = {}
    h19_vs_cand = {}
    for n in all_nets:
        c0 = arm_ctrl["native"]["opens_by_net"].get(n, 0)
        k0 = arm_cand["native"]["opens_by_net"].get(n, 0)
        h0 = arm_h19["native"]["opens_by_net"].get(n, 0)
        if h0 != c0:
            h19_vs_ctrl[n] = {"ctrl": c0, "h19": h0, "delta": h0 - c0}
        if h0 != k0:
            h19_vs_cand[n] = {"cand": k0, "h19": h0, "delta": h0 - k0}

    # Check passes 1..14 exact match between diag_candidate_profile and diag_candidate_horizon19
    p14_match = arm_cand["phases"]["negotiation"][:14] == arm_h19["phases"]["negotiation"][:14]

    ecp5_recovered = arm_h19["native"]["ecp5_vref_opens"] <= arm_ctrl["native"]["ecp5_vref_opens"]
    floor_494_recovered = arm_h19["native"]["routed"] >= 494

    summary = {
        "board": BOARD_NAME,
        "diagnostic_note": "Diagnostic only (not a global iteration change); all six 375 um fiducial floors enforced.",
        "source_commit": "3cc3823a179d31fce3f42c53069197dc3d93d932",
        "archived_run_id": 45345672034,
        "archived_artifact_id": 14898441483,
        "workflow_run_id": os.environ.get("GITHUB_RUN_ID"),
        "workflow_commit": os.environ.get("GITHUB_SHA"),
        "profile_nets_control_ses_identical": True,
        "profile_nets_candidate_ses_identical": True,
        "horizon19_passes_1_to_14_identical_to_default_candidate": p14_match,
        "answers": {
            "ecp5_vref_recovered_at_horizon19": ecp5_recovered,
            "ecp5_vref_opens_ctrl_cand_h19": [
                arm_ctrl["native"]["ecp5_vref_opens"],
                arm_cand["native"]["ecp5_vref_opens"],
                arm_h19["native"]["ecp5_vref_opens"],
            ],
            "ecp5_vref_sizes_ctrl_cand_h19": [
                arm_ctrl["native"]["ecp5_vref_component_sizes"],
                arm_cand["native"]["ecp5_vref_component_sizes"],
                arm_h19["native"]["ecp5_vref_component_sizes"],
            ],
            "protected_494_recovered_at_horizon19": floor_494_recovered,
            "native_routed_ctrl_cand_h19": [
                arm_ctrl["native"]["routed"],
                arm_cand["native"]["routed"],
                arm_h19["native"]["routed"],
            ],
            "router_routed_ctrl_cand_h19": [
                arm_ctrl["router"]["routed"],
                arm_cand["router"]["routed"],
                arm_h19["router"]["routed"],
            ],
            "expansions_ctrl_cand_h19": [
                arm_ctrl["router"]["expansions"],
                arm_cand["router"]["expansions"],
                arm_h19["router"]["expansions"],
            ],
            "new_drc_h19": arm_h19["drc"]["new_count"],
        },
        "first_divergence": first_div,
        "ecp5_vref_trace_horizon19": h19_ecp5_trace,
        "horizon19_vs_control_open_deltas": h19_vs_ctrl,
        "horizon19_vs_candidate_default_open_deltas": h19_vs_cand,
        "arms": {
            "diag_control_profile": arm_ctrl,
            "diag_candidate_profile": arm_cand,
            "diag_candidate_horizon19": arm_h19,
        },
    }
    (ev / "horizon-summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")

    # Render concise Markdown report
    p1 = first_div["passes_1_to_3"][0]
    fn1 = p1["first_differing_net"]
    md = [
        f"# OrangeCrab Horizon-19 & First-Divergence Diagnostic (`run {summary['workflow_run_id']}`)",
        "",
        "Diagnostic only (not a global iteration change). Binary: `3cc3823` (`-ffp-contract=off`), KiCad `10.0.8`, `--large-pages --threads 2`, archived DSNs from Run `45345672034` (`14898441483`).",
        "",
        "## Headline comparison",
        "",
        "| Arm | Options | Native routed | Router routed | Complete | Expansions | Passes | `edge_val` B | `ECP5_VREF` opens (sizes) | New DRC | Min fid gap | SES SHA-256 (12) |",
        "|---|---|---:|---:|---:|---:|---:|---:|---|---:|---:|---|",
    ]
    for label, opts, a in [
        ("`diag_control_profile`", "default + `--profile-nets` (0 floors)", arm_ctrl),
        ("`diag_candidate_profile`", "default + `--profile-nets` (6×375 µm)", arm_cand),
        ("`diag_candidate_horizon19`", "`--stall-iterations 0 --max-iterations 19 --profile-nets` (6×375 µm)", arm_h19),
    ]:
        sz = a["native"]["ecp5_vref_component_sizes"]
        sz_s = "[1x16]" if sz == [1] * 16 else str(sz)
        mg = a["ses"]["closest_fiducial_copper"]
        mg_s = f"{mg['gap_um']} µm ({mg['fid']})" if mg else "-"
        md.append(
            f"| {label} | {opts} | {a['native']['routed']}/{a['native']['total']} | {a['router']['routed']}/{a['router']['total']} "
            f"| {a['router']['nets_complete']}/{a['router']['nets_to_route']} | {a['router']['expansions']:,} | {a['router']['iterations']} "
            f"| {a['static_grid']['edge_val_bytes']:,} | {a['native']['ecp5_vref_opens']} ({sz_s}) | {a['drc']['new_count']} | {mg_s} | `{a['ses']['raw_sha256'][:12]}` |"
        )

    md += [
        "",
        "## Direct answers",
        f"- **Profile-nets invariance verified:** Control SES == `{EXPECTED_CTRL_SES_SHA[:12]}`, Candidate default SES == `{EXPECTED_CAND_SES_SHA[:12]}`; Horizon-19 passes 1..14 identical to Candidate default = `{p14_match}`.",
        f"- **Does horizon 19 recover `ECP5_VREF`?** `{ecp5_recovered}` (`ECP5_VREF` opens: ctrl `{arm_ctrl['native']['ecp5_vref_opens']}` -> cand `{arm_cand['native']['ecp5_vref_opens']}` -> h19 `{arm_h19['native']['ecp5_vref_opens']}`; sizes: `{arm_h19['native']['ecp5_vref_component_sizes']}`).",
        f"- **Does horizon 19 recover protected `494/735`?** `{floor_494_recovered}` (native `{arm_h19['native']['routed']}/735`, router `{arm_h19['router']['routed']}/760`, delta vs ctrl `{arm_h19['native']['routed'] - 494:+d}`, delta vs cand `{arm_h19['native']['routed'] - 484:+d}`).",
        f"- **Expansion cost:** `{arm_h19['router']['expansions']:,}` (vs ctrl `{arm_ctrl['router']['expansions']:,}`, `{arm_h19['router']['expansions'] - arm_ctrl['router']['expansions']:+,}`; vs cand `{arm_cand['router']['expansions']:,}`, `{arm_h19['router']['expansions'] - arm_cand['router']['expansions']:+,}`).",
        f"- **DRC & fiducials at horizon 19:** `{arm_h19['drc']['before_count']} -> {arm_h19['drc']['after_count']}` (`{arm_h19['drc']['new_count']}` new, `{arm_h19['drc']['gone_count']}` gone); gaps `< 385 µm` to `FID1..FID6` = `{arm_h19['ses']['fiducial_gaps_under_385um']}`.",
        "",
        "## First differing net / geometry (`--profile-nets`, Control vs Candidate)",
        f"- **Pass 1:** `{p1['differing_routed_nets_count']}` of `{p1['total_routed_nets_ctrl']}` routed nets differed.",
    ]
    if fn1:
        md.append(
            f"  - **Earliest differing net:** order `{fn1['order']}`, batch `{fn1['batch_ctrl']}`, net `{fn1['net_name']}` (idx `{fn1['net_index']}`), "
            f"expansions `{fn1['expansions_ctrl']} -> {fn1['expansions_cand']}` (`{fn1['expansions_delta']:+d}`), "
            f"complete `{fn1['complete_ctrl']} -> {fn1['complete_cand']}`, "
            f"read_box fids ctrl=`{fn1['read_box_fids_ctrl']}` cand=`{fn1['read_box_fids_cand']}`, "
            f"route_new_box fids ctrl=`{fn1['route_new_box_fids_ctrl']}` cand=`{fn1['route_new_box_fids_cand']}`."
        )
    for pd in first_div["passes_1_to_3"]:
        md.append(
            f"- **Pass {pd['pass']} conflicts:** `{pd['conflicts_ctrl']} -> {pd['conflicts_cand']}`; "
            f"only_ctrl=`{pd['conflicts_only_ctrl']}`, only_cand=`{pd['conflicts_only_cand']}`, "
            f"changed_hash_or_box=`{len(pd['conflicts_changed_hash_or_box'])}` (`{pd['conflicts_changed_hash_or_box'][:8]}`)."
        )

    md += [
        "",
        "## Horizon-19 negotiation passes 15..19",
    ]
    for p in arm_h19["phases"]["negotiation"][13:]:
        md.append(f"- Pass {p['pass']}: expansions=`{p['expansions']:,}`, searches=`{p['searches']}`, conflicts=`{p['conflict_nets']}`")

    md_text = "\n".join(md) + "\n"
    (ev / "horizon-summary.md").write_text(md_text, encoding="utf-8")
    print(md_text)


if __name__ == "__main__":
    main()
