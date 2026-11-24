#!/usr/bin/env python3
"""Hosted four-arm isolation for OrangeCrab (9557422 vs #103 23b06be vs #100 3cc3823).

Runs on ubuntu-24.04 with KiCad 10.0.8. Pins source commits/trees, corpus board
SHA-256, absence of project/rule sidecars, built binaries, exported DSN bodies,
and deterministic router options (--threads N --large-pages). Scores native and
router connectivity, exact ECP5_VREF pad-component grouping, SES/copper geometry,
phase/edge_val divergence, and native DRC, and compares every arm against both
saved Windows PC references before reporting disposition.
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

BOARD_REL = Path("bench/corpus/krt/orangecrab_ext_pll.kicad_pcb")
BOARD_NAME = "orangecrab_ext_pll"
EXPECTED_PCB_SHA256 = "1d2fe889430ccfe48a72d3054ae92f04893ba59d2e70e8b7c1d809843741f0ec"

PC_REFS = {
    "pc_control_9557422": {
        "commit": "95574227d20cfbbda0810b9f8bbf12538c22bdce",
        "native_routed": 494,
        "native_total": 735,
        "native_opens": 241,
        "router_routed": 518,
        "router_total": 760,
        "router_missing": 242,
        "nets_complete": 28,
        "expansions": 256191093,
        "iterations": 19,
        "edge_val_bytes": 8836352,
        "kStaticNear_cells": 276136,
        "drc_before": 205,
        "drc_after": 205,
        "new_drc": 0,
        "ecp5_vref_opens": 4,
        "ecp5_vref_component_sizes": [12, 1, 1, 1, 1],
        "ecp5_vref_group_pads": sorted([
            "C1-1", "C10-2", "C19-1", "C20-1", "C25-1", "C26-1",
            "C4-1", "C44-2", "C45-2", "TP28-1", "U3-C15", "U8-6",
        ]),
        "dsn_body_sha256": "2e01540e40c80de0ecb1f587434568b4a0bbc5d6523fb280cae996a82279d05b",
        "ses_sha256": "c91ea3a0ba36ef7efd1c6fbd4f42aabf51b2dcfc59a51543abeeaf4a5cb69c16",
    },
    "pc_candidate_815c83b": {
        "commit": "815c83b852a21fbbaa755bfc38fd2cd0f7c1cbfb",
        "native_routed": 484,
        "native_total": 735,
        "native_opens": 251,
        "router_routed": 508,
        "router_total": 760,
        "router_missing": 252,
        "nets_complete": 33,
        "expansions": 202475449,
        "iterations": 14,
        "edge_val_bytes": 8848288,
        "kStaticNear_cells": 276509,
        "drc_before": 205,
        "drc_after": 205,
        "new_drc": 0,
        "ecp5_vref_opens": 15,
        "ecp5_vref_component_sizes": [1] * 16,
        "ecp5_vref_group_pads": [],
        "dsn_body_sha256": "77cb34e11b6802191db7c1a25d9da7019c93060ba09e20281748cbdccab70704",
        "ses_sha256": "1ce68e5ea9ae85772aacca913e300b5a7022a7d995b52ff63ca839642b875cd9",
    },
}

FIDUCIALS = [
    ("FID1", "B.Cu", 750.0, 137427.0, -97425.0),
    ("FID2", "F.Cu", 750.0, 144527.0, -94350.0),
    ("FID3", "B.Cu", 750.0, 181002.0, -92525.0),
    ("FID4", "F.Cu", 750.0, 181902.0, -109775.0),
    ("FID5", "B.Cu", 750.0, 180602.0, -111100.0),
    ("FID6", "F.Cu", 750.0, 180977.0, -95300.0),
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


def dsn_fingerprints(dsn_path: Path):
    text = dsn_path.read_text(encoding="utf-8")
    lines = text.splitlines(keepends=True)
    if not lines or not lines[0].startswith("(pcb "):
        raise ValueError(f"Unexpected DSN header in {dsn_path}")
    body_lines = lines[1:]
    body = "".join(body_lines)
    hr_lines = [l.strip() for l in body_lines if "(constant HR_PAD_V1_" in l]
    body_no_hr = "".join(l for l in body_lines if "(constant HR_PAD_V1_" not in l)
    win_count = len(re.findall(r"\(window\b", body))
    return {
        "raw_sha256": sha256_file(dsn_path),
        "body_sha256": sha256_bytes(body.encode("utf-8")),
        "body_without_hr_pad_v1_sha256": sha256_bytes(body_no_hr.encode("utf-8")),
        "hr_pad_v1_count": len(hr_lines),
        "hr_pad_v1_records": hr_lines,
        "window_count": win_count,
    }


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


def dist_pt_seg(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    if l2 == 0.0:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / l2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def summarize_ses(ses_path: Path):
    raw_bytes = ses_path.read_bytes()
    lf_bytes = raw_bytes.replace(b"\r\n", b"\n")
    tree = parse_sexpr(lf_bytes.decode("utf-8"))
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
    total_wires = 0
    total_vias = 0
    total_len_um = 0.0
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
        total_wires += len(wires)
        total_vias += len(vias)
        total_len_um += nlen

    min_fid_gap = None
    under_385 = 0
    for fname, flayer, fdiam, fx, fy in FIDUCIALS:
        frad = fdiam / 2.0
        for nname, nd in nets.items():
            for wlayer, ww, pts in nd["wires"]:
                if wlayer != flayer:
                    continue
                for i in range(len(pts) - 1):
                    gap = dist_pt_seg(fx, fy, pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1]) - frad - ww / 2.0
                    if gap < 385.0:
                        under_385 += 1
                    if min_fid_gap is None or gap < min_fid_gap["gap_um"]:
                        min_fid_gap = {"fid": fname, "net": nname, "kind": "wire", "gap_um": round(gap, 2)}
            for vp, vx, vy in nd["vias"]:
                vd = via_diams.get(vp, {}).get(flayer, 0.0)
                if vd > 0:
                    gap = math.hypot(fx - vx, fy - vy) - frad - vd / 2.0
                    if gap < 385.0:
                        under_385 += 1
                    if min_fid_gap is None or gap < min_fid_gap["gap_um"]:
                        min_fid_gap = {"fid": fname, "net": nname, "kind": "via", "gap_um": round(gap, 2)}

    ecp5 = nets.get("ECP5_VREF", {"wires": [], "vias": [], "length_mm": 0.0})
    return {
        "raw_sha256": sha256_bytes(raw_bytes),
        "lf_sha256": sha256_bytes(lf_bytes),
        "bytes": len(raw_bytes),
        "nets_with_copper": len(nets),
        "wires": total_wires,
        "vias": total_vias,
        "length_mm": round(total_len_um / 1000.0, 2),
        "ecp5_vref_copper": {
            "wires": len(ecp5["wires"]),
            "vias": len(ecp5["vias"]),
            "length_mm": ecp5["length_mm"],
        },
        "fiducial_gaps_under_385um": under_385,
        "closest_fiducial_copper": min_fid_gap,
    }


def extract_native_pad_components(board_path: Path):
    """Exact copper-connected physical pad components per net via KiCad 10 pcbnew."""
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

    parent = {}

    def find(x):
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    def union(a, b):
        ra, rb = find(a), find(b)
        if ra != rb:
            parent[ra] = rb

    for net, uids in items_by_net.items():
        for u in uids:
            parent[u] = u

    all_items = tracks + [pad for fp in board.GetFootprints() for pad in fp.Pads()]
    for it in all_items:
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

    components_by_net = {}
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
        components_by_net[net] = sorted_groups
        counts_by_net[net] = [pad_count, len(sorted_groups)]

    recomputed_opens = sum(max(0, len(g) - 1) for g in components_by_net.values())
    if recomputed_opens != unconnected_count:
        raise RuntimeError(
            f"Native pad component open sum ({recomputed_opens}) != GetUnconnectedCount ({unconnected_count}) on {board_path}"
        )
    return {
        "unconnected_count": unconnected_count,
        "components_by_net": components_by_net,
        "counts_by_net": counts_by_net,
    }


def drc_multiset_diff(unrouted_drc_path: Path, routed_drc_path: Path):
    u = json.loads(unrouted_drc_path.read_text(encoding="utf-8"))
    r = json.loads(routed_drc_path.read_text(encoding="utf-8"))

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
        "before_types": dict(sorted(Counter(v["type"] for v in u.get("violations", [])).items())),
        "after_types": dict(sorted(Counter(v["type"] for v in r.get("violations", [])).items())),
        "new_signatures": [f"{k[0]}|{k[2]}" for k, n in added.items() for _ in range(n)],
        "gone_signatures": [f"{k[0]}|{k[2]}" for k, n in gone.items() for _ in range(n)],
    }


def run_bench_arm(arm_name: str, src_dir: Path, bin_path: Path, out_dir: Path, threads: int, timeout_s: int):
    out_dir.mkdir(parents=True, exist_ok=True)
    pcb_path = src_dir / BOARD_REL
    bench_json = out_dir / "bench.json"
    bench_md = out_dir / "bench.md"
    cmd = [
        sys.executable,
        str(src_dir / "tools" / "bench.py"),
        "--router",
        f"hyperroute={bin_path}",
        "--route-timeout",
        str(timeout_s),
        "--out",
        str(out_dir),
        "--json",
        str(bench_json),
        "--md",
        str(bench_md),
        str(pcb_path),
        "--",
        "--large-pages",
        "--threads",
        str(threads),
    ]
    proc = subprocess.run(cmd, check=False, capture_output=True, text=True)
    (out_dir / "bench.stdout.txt").write_text(proc.stdout, encoding="utf-8")
    (out_dir / "bench.stderr.txt").write_text(proc.stderr, encoding="utf-8")
    if proc.returncode != 0 or not bench_json.exists():
        raise RuntimeError(f"{arm_name}: bench.py failed (rc={proc.returncode})\n{proc.stderr[-1000:]}")
    rows = json.loads(bench_json.read_text(encoding="utf-8"))
    if len(rows) != 1 or rows[0].get("board") != BOARD_NAME:
        raise RuntimeError(f"{arm_name}: unexpected bench.json rows: {len(rows)}")
    return cmd, rows[0]


def run_cross_input_arm(arm_name: str, src_pr100: Path, bin_pr100: Path, arm_a_dir: Path, out_dir: Path, threads: int, timeout_s: int):
    """Experimental control: PR #100 binary routing Arm A's exported Control DSN (0 HR_PAD_V1)."""
    out_dir.mkdir(parents=True, exist_ok=True)
    dsn_path = out_dir / f"{BOARD_NAME}.dsn"
    stripped_pcb = out_dir / f"{BOARD_NAME}.kicad_pcb"
    unrouted_drc = out_dir / f"{BOARD_NAME}.unrouted.drc.json"
    ses_path = out_dir / f"{BOARD_NAME}.ses"
    route_json = out_dir / f"{BOARD_NAME}.route.json"
    routed_pcb = out_dir / f"{BOARD_NAME}.routed.kicad_pcb"
    routed_drc = out_dir / f"{BOARD_NAME}.routed.drc.json"

    shutil.copyfile(arm_a_dir / f"{BOARD_NAME}.dsn", dsn_path)
    shutil.copyfile(arm_a_dir / f"{BOARD_NAME}.kicad_pcb", stripped_pcb)
    shutil.copyfile(arm_a_dir / f"{BOARD_NAME}.unrouted.drc.json", unrouted_drc)

    kr = load_module("kr_pr100", src_pr100 / "tools" / "kicad_roundtrip.py")
    rules_args = kr.project_rules(str(stripped_pcb))
    if rules_args:
        raise RuntimeError(f"{arm_name}: unexpected project_rules: {rules_args}")

    cmd = [
        str(bin_pr100),
        "--input",
        str(dsn_path),
        "--output",
        str(ses_path),
        "--report",
        str(route_json),
        "--large-pages",
        "--threads",
        str(threads),
    ]
    proc = subprocess.run(cmd, check=False, capture_output=True, text=True, timeout=timeout_s)
    (out_dir / "router.stdout.txt").write_text(proc.stdout, encoding="utf-8")
    (out_dir / "router.stderr.txt").write_text(proc.stderr, encoding="utf-8")
    if proc.returncode not in (0, 2) or not ses_path.exists() or not route_json.exists():
        raise RuntimeError(f"{arm_name}: hyperroute failed (rc={proc.returncode})\n{proc.stderr[-1000:]}")

    kr.import_ses(str(stripped_pcb), str(ses_path), str(routed_pcb))
    kr.drc(str(routed_pcb), report=str(routed_drc), refill=False)
    score_dict, off_board = kr.scored(str(stripped_pcb), str(routed_pcb), False, False, json.loads(route_json.read_text(encoding="utf-8")))
    cstats = kr.copper_stats(str(routed_pcb))
    return cmd, {"score": score_dict, "off_board": off_board, "copper": cstats, "router_exit": proc.returncode}


def score_arm(arm_name: str, meta: dict, out_dir: Path, ev_arm_dir: Path):
    ev_arm_dir.mkdir(parents=True, exist_ok=True)
    dsn_path = out_dir / f"{BOARD_NAME}.dsn"
    ses_path = out_dir / f"{BOARD_NAME}.ses"
    route_json_path = out_dir / f"{BOARD_NAME}.route.json"
    stripped_pcb = out_dir / f"{BOARD_NAME}.kicad_pcb"
    routed_pcb = out_dir / f"{BOARD_NAME}.routed.kicad_pcb"
    unrouted_drc = out_dir / f"{BOARD_NAME}.unrouted.drc.json"
    routed_drc = out_dir / f"{BOARD_NAME}.routed.drc.json"

    for p in (dsn_path, ses_path, route_json_path, unrouted_drc, routed_drc):
        shutil.copyfile(p, ev_arm_dir / p.name)

    rj = json.loads(route_json_path.read_text(encoding="utf-8"))
    dsn_info = dsn_fingerprints(dsn_path)
    ses_info = summarize_ses(ses_path)
    stripped_native = extract_native_pad_components(stripped_pcb)
    routed_native = extract_native_pad_components(routed_pcb)
    drc_info = drc_multiset_diff(unrouted_drc, routed_drc)

    (ev_arm_dir / "native-stripped-counts.json").write_text(
        json.dumps(stripped_native["counts_by_net"], indent=2) + "\n", encoding="utf-8"
    )
    (ev_arm_dir / "native-pad-components.json").write_text(
        json.dumps(routed_native["components_by_net"], indent=2) + "\n", encoding="utf-8"
    )

    arr_bytes = {a["name"]: a["bytes"] for a in rj.get("large_pages", {}).get("arrays", [])}
    edge_val_bytes = arr_bytes.get("edge_val")

    neg_passes = []
    post_phases = {}
    for p in rj.get("phases", []):
        pname = p["phase"]
        if pname.startswith("negotiate "):
            neg_passes.append({
                "pass": int(pname.split()[1]),
                "expansions": p["expansions"],
                "searches": p["searches"],
                "conflict_nets": p["conflict_nets"],
                "failed": p["repeats"]["failed"],
                "failed_expansions": p["repeats"]["failed_expansions"],
            })
        else:
            post_phases[pname] = {
                "expansions": p["expansions"],
                "searches": p["searches"],
                "failed": p["repeats"]["failed"],
            }

    ecp5_comps = routed_native["components_by_net"].get("ECP5_VREF", [])
    ecp5_sizes = sorted((len(g) for g in ecp5_comps), reverse=True)
    ecp5_group_pads = sorted(p[0] for g in ecp5_comps if len(g) > 1 for p in g)
    ecp5_router = next((d for d in rj.get("unrouted_details", []) if d["net"] == "ECP5_VREF"), None)

    native_total = stripped_native["unconnected_count"]
    native_opens = routed_native["unconnected_count"]
    native_routed = native_total - native_opens
    native_opens_by_net = {
        n: len(g) - 1 for n, g in routed_native["components_by_net"].items() if len(g) > 1
    }
    router_missing_by_net = {d["net"]: d["missing"] for d in rj.get("unrouted_details", [])}

    return {
        "arm": arm_name,
        "meta": meta,
        "dsn": dsn_info,
        "native": {
            "routed": native_routed,
            "total": native_total,
            "opens": native_opens,
            "opens_by_net": native_opens_by_net,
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
            "searches": rj["searches"],
            "iterations": rj["iterations"],
            "workers": rj["workers"],
            "ecp5_vref_detail": ecp5_router,
            "missing_by_net": router_missing_by_net,
            "notes_non_terminal": [n for n in rj.get("notes", []) if "has no legal grid terminal" not in n],
            "no_legal_grid_terminal_count": sum(1 for n in rj.get("notes", []) if "has no legal grid terminal" in n),
        },
        "static_grid": {
            "grid_um": rj["grid_um"],
            "grid_nx": rj["grid_nx"],
            "grid_ny": rj["grid_ny"],
            "edge_val_bytes": edge_val_bytes,
            "kStaticNear_cells": edge_val_bytes // 32 if edge_val_bytes is not None else None,
        },
        "phases": {
            "negotiation": neg_passes,
            "post": post_phases,
        },
        "ses": ses_info,
        "drc": drc_info,
    }


def compare_against_pc_ref(arm_data: dict, ref_name: str, ref: dict):
    mismatches = []
    checks = [
        ("native_routed", arm_data["native"]["routed"], ref["native_routed"]),
        ("native_total", arm_data["native"]["total"], ref["native_total"]),
        ("native_opens", arm_data["native"]["opens"], ref["native_opens"]),
        ("router_routed", arm_data["router"]["routed"], ref["router_routed"]),
        ("router_total", arm_data["router"]["total"], ref["router_total"]),
        ("router_missing", arm_data["router"]["missing"], ref["router_missing"]),
        ("nets_complete", arm_data["router"]["nets_complete"], ref["nets_complete"]),
        ("expansions", arm_data["router"]["expansions"], ref["expansions"]),
        ("iterations", arm_data["router"]["iterations"], ref["iterations"]),
        ("edge_val_bytes", arm_data["static_grid"]["edge_val_bytes"], ref["edge_val_bytes"]),
        ("drc_before", arm_data["drc"]["before_count"], ref["drc_before"]),
        ("drc_after", arm_data["drc"]["after_count"], ref["drc_after"]),
        ("new_drc", arm_data["drc"]["new_count"], ref["new_drc"]),
        ("ecp5_vref_opens", arm_data["native"]["ecp5_vref_opens"], ref["ecp5_vref_opens"]),
        ("ecp5_vref_component_sizes", arm_data["native"]["ecp5_vref_component_sizes"], ref["ecp5_vref_component_sizes"]),
        ("ecp5_vref_group_pads", arm_data["native"]["ecp5_vref_group_pads"], ref["ecp5_vref_group_pads"]),
        ("dsn_body_sha256", arm_data["dsn"]["body_sha256"], ref["dsn_body_sha256"]),
        ("ses_sha256", arm_data["ses"]["raw_sha256"], ref["ses_sha256"]),
    ]
    for key, actual, expected in checks:
        if actual != expected:
            mismatches.append({"field": key, "actual": actual, "expected": expected})
    return {"reference": ref_name, "exact_match": not mismatches, "mismatches": mismatches}


def compare_two_arms(lhs: dict, rhs: dict):
    diffs = []
    pairs = [
        ("native_routed", lhs["native"]["routed"], rhs["native"]["routed"]),
        ("router_routed", lhs["router"]["routed"], rhs["router"]["routed"]),
        ("expansions", lhs["router"]["expansions"], rhs["router"]["expansions"]),
        ("iterations", lhs["router"]["iterations"], rhs["router"]["iterations"]),
        ("edge_val_bytes", lhs["static_grid"]["edge_val_bytes"], rhs["static_grid"]["edge_val_bytes"]),
        ("ecp5_vref_component_sizes", lhs["native"]["ecp5_vref_component_sizes"], rhs["native"]["ecp5_vref_component_sizes"]),
        ("drc_new", lhs["drc"]["new_count"], rhs["drc"]["new_count"]),
        ("dsn_body_sha256", lhs["dsn"]["body_sha256"], rhs["dsn"]["body_sha256"]),
        ("ses_sha256", lhs["ses"]["raw_sha256"], rhs["ses"]["raw_sha256"]),
    ]
    for k, a, b in pairs:
        if a != b:
            diffs.append({"field": k, "lhs": a, "rhs": b})
    # Also find earliest differing negotiation pass
    first_pass_diff = None
    ln, rn = lhs["phases"]["negotiation"], rhs["phases"]["negotiation"]
    for i in range(max(len(ln), len(rn))):
        lp = ln[i] if i < len(ln) else None
        rp = rn[i] if i < len(rn) else None
        if lp != rp:
            first_pass_diff = {"pass": i + 1, "lhs": lp, "rhs": rp}
            break
    # Per-net open deltas (rhs - lhs)
    all_nets = sorted(set(lhs["native"]["opens_by_net"]) | set(rhs["native"]["opens_by_net"]))
    net_deltas = {}
    for n in all_nets:
        d = rhs["native"]["opens_by_net"].get(n, 0) - lhs["native"]["opens_by_net"].get(n, 0)
        if d != 0:
            net_deltas[n] = d
    return {
        "lhs": lhs["arm"],
        "rhs": rhs["arm"],
        "identical_ses": lhs["ses"]["raw_sha256"] == rhs["ses"]["raw_sha256"],
        "diffs": diffs,
        "first_negotiation_pass_diff": first_pass_diff,
        "native_open_delta_by_net": net_deltas,
        "native_open_delta_sum": sum(net_deltas.values()),
    }


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--work", required=True)
    ap.add_argument("--evidence", required=True)
    ap.add_argument("--threads", type=int, default=2)
    ap.add_argument("--timeout", type=int, default=1800)
    args = ap.parse_args()

    work = Path(args.work).resolve()
    ev = Path(args.evidence).resolve()
    ev.mkdir(parents=True, exist_ok=True)
    ws = Path.cwd().resolve()

    src_ctrl = ws / "src-control"
    src_103 = ws / "src-pr103"
    src_100 = ws / "src-pr100"
    bin_ctrl = ws / "build-control" / "hyperroute"
    bin_103 = ws / "build-pr103" / "hyperroute"
    bin_100 = ws / "build-pr100" / "hyperroute"

    # Verify corpus PCB hash and zero sidecars in all 3 checkouts
    for label, sdir in [("control", src_ctrl), ("pr103", src_103), ("pr100", src_100)]:
        pcb = sdir / BOARD_REL
        h = sha256_file(pcb)
        if h != EXPECTED_PCB_SHA256:
            raise RuntimeError(f"{label} corpus PCB SHA-256 mismatch: {h} != {EXPECTED_PCB_SHA256}")
        for ext in (".kicad_pro", ".kicad_dru"):
            sidecar = pcb.with_suffix(ext)
            if sidecar.exists():
                raise RuntimeError(f"{label} unexpected sidecar present: {sidecar}")

    # Run Arms A, B, C, D
    arm_a_dir = work / "arm_a_control_9557422"
    arm_b_dir = work / "arm_b_pr103_23b06be"
    arm_c_dir = work / "arm_c_pr100_3cc3823"
    arm_d_dir = work / "arm_d_pr100_bin_on_control_dsn"

    cmd_a, _ = run_bench_arm("arm_a_control_9557422", src_ctrl, bin_ctrl, arm_a_dir, args.threads, args.timeout)
    cmd_b, _ = run_bench_arm("arm_b_pr103_23b06be", src_103, bin_103, arm_b_dir, args.threads, args.timeout)
    cmd_c, _ = run_bench_arm("arm_c_pr100_3cc3823", src_100, bin_100, arm_c_dir, args.threads, args.timeout)
    cmd_d, _ = run_cross_input_arm("arm_d_pr100_bin_on_control_dsn", src_100, bin_100, arm_a_dir, arm_d_dir, args.threads, args.timeout)

    arms = {
        "arm_a_control_9557422": score_arm(
            "arm_a_control_9557422",
            {"exporter_commit": "95574227d20cfbbda0810b9f8bbf12538c22bdce", "binary_commit": "95574227d20cfbbda0810b9f8bbf12538c22bdce", "binary_sha256": sha256_file(bin_ctrl), "cmd": cmd_a},
            arm_a_dir,
            ev / "arm_a_control_9557422",
        ),
        "arm_b_pr103_23b06be": score_arm(
            "arm_b_pr103_23b06be",
            {"exporter_commit": "23b06be8545568f9b93c338a4311c935632461e6", "binary_commit": "23b06be8545568f9b93c338a4311c935632461e6", "binary_sha256": sha256_file(bin_103), "cmd": cmd_b},
            arm_b_dir,
            ev / "arm_b_pr103_23b06be",
        ),
        "arm_c_pr100_3cc3823": score_arm(
            "arm_c_pr100_3cc3823",
            {"exporter_commit": "3cc3823a179d31fce3f42c53069197dc3d93d932", "binary_commit": "3cc3823a179d31fce3f42c53069197dc3d93d932", "binary_sha256": sha256_file(bin_100), "cmd": cmd_c},
            arm_c_dir,
            ev / "arm_c_pr100_3cc3823",
        ),
        "arm_d_pr100_bin_on_control_dsn": score_arm(
            "arm_d_pr100_bin_on_control_dsn",
            {"exporter_commit": "95574227d20cfbbda0810b9f8bbf12538c22bdce", "binary_commit": "3cc3823a179d31fce3f42c53069197dc3d93d932", "binary_sha256": sha256_file(bin_100), "experimental_control": True, "cmd": cmd_d},
            arm_d_dir,
            ev / "arm_d_pr100_bin_on_control_dsn",
        ),
    }

    pc_checks = {
        "arm_a_vs_pc_control": compare_against_pc_ref(arms["arm_a_control_9557422"], "pc_control_9557422", PC_REFS["pc_control_9557422"]),
        "arm_b_vs_pc_control": compare_against_pc_ref(arms["arm_b_pr103_23b06be"], "pc_control_9557422", PC_REFS["pc_control_9557422"]),
        "arm_c_vs_pc_candidate": compare_against_pc_ref(arms["arm_c_pr100_3cc3823"], "pc_candidate_815c83b", PC_REFS["pc_candidate_815c83b"]),
        "arm_d_vs_pc_control": compare_against_pc_ref(arms["arm_d_pr100_bin_on_control_dsn"], "pc_control_9557422", PC_REFS["pc_control_9557422"]),
    }

    contrasts = {
        "arm_b_vs_arm_a": compare_two_arms(arms["arm_a_control_9557422"], arms["arm_b_pr103_23b06be"]),
        "arm_c_vs_arm_a": compare_two_arms(arms["arm_a_control_9557422"], arms["arm_c_pr100_3cc3823"]),
        "arm_d_vs_arm_a": compare_two_arms(arms["arm_a_control_9557422"], arms["arm_d_pr100_bin_on_control_dsn"]),
        "arm_c_vs_arm_d": compare_two_arms(arms["arm_d_pr100_bin_on_control_dsn"], arms["arm_c_pr100_3cc3823"]),
    }

    all_pc_exact = all(c["exact_match"] for c in pc_checks.values())
    b_eq_a = not contrasts["arm_b_vs_arm_a"]["diffs"] and contrasts["arm_b_vs_arm_a"]["identical_ses"]
    d_eq_a = not contrasts["arm_d_vs_arm_a"]["diffs"] and contrasts["arm_d_vs_arm_a"]["identical_ses"]
    if all_pc_exact and b_eq_a and d_eq_a:
        disposition = "confirmed_pr100_fiducial_floors_sole_cause"
    elif b_eq_a and d_eq_a:
        disposition = "pc_reference_mismatch_requires_review"
    else:
        disposition = "arm_attribution_mismatch_requires_review"

    summary = {
        "board": BOARD_NAME,
        "corpus_pcb_sha256": EXPECTED_PCB_SHA256,
        "workflow_run_id": os.environ.get("GITHUB_RUN_ID"),
        "workflow_commit": os.environ.get("GITHUB_SHA"),
        "threads": args.threads,
        "disposition": disposition,
        "pc_reference_checks": pc_checks,
        "contrasts": contrasts,
        "arms": arms,
    }
    (ev / "summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")

    # Render concise Markdown summary
    md = [
        f"# OrangeCrab Four-Arm Hosted Isolation (`run {summary['workflow_run_id']}`)",
        "",
        f"**Disposition:** `{disposition}`",
        "",
        "| Arm | Native routed | Router routed | Complete | Expansions | Passes | `edge_val` bytes (`kStaticNear`) | `ECP5_VREF` opens (sizes) | New DRC | `HR_PAD_V1` | SES SHA-256 (12) |",
        "|---|---:|---:|---:|---:|---:|---:|---|---:|---:|---|",
    ]
    for key in ("arm_a_control_9557422", "arm_b_pr103_23b06be", "arm_c_pr100_3cc3823", "arm_d_pr100_bin_on_control_dsn"):
        a = arms[key]
        sizes = a["native"]["ecp5_vref_component_sizes"]
        size_str = f"[1x16]" if sizes == [1] * 16 else str(sizes)
        md.append(
            f"| `{key}` | {a['native']['routed']}/{a['native']['total']} | {a['router']['routed']}/{a['router']['total']} "
            f"| {a['router']['nets_complete']}/{a['router']['nets_to_route']} | {a['router']['expansions']:,} | {a['router']['iterations']} "
            f"| {a['static_grid']['edge_val_bytes']:,} ({a['static_grid']['kStaticNear_cells']:,}) "
            f"| {a['native']['ecp5_vref_opens']} ({size_str}) | {a['drc']['new_count']} "
            f"| {a['dsn']['hr_pad_v1_count']} | `{a['ses']['raw_sha256'][:12]}` |"
        )
    md.append("")
    md.append("## Comparison against saved Windows PC references")
    for k, chk in pc_checks.items():
        status = "EXACT MATCH" if chk["exact_match"] else f"MISMATCH ({len(chk['mismatches'])} fields)"
        md.append(f"- `{k}` vs `{chk['reference']}`: **{status}**")
        for m in chk["mismatches"]:
            md.append(f"  - `{m['field']}`: actual=`{m['actual']}` vs expected=`{m['expected']}`")
    md.append("")
    md.append("## Pairwise arm contrasts")
    for k, c in contrasts.items():
        md.append(
            f"- `{k}`: identical_ses=`{c['identical_ses']}`, open_delta_sum=`{c['native_open_delta_sum']:+d}`, "
            f"diffs=`{len(c['diffs'])}`, first_neg_pass_diff=`{c['first_negotiation_pass_diff']['pass'] if c['first_negotiation_pass_diff'] else None}`"
        )
    md_text = "\n".join(md) + "\n"
    (ev / "summary.md").write_text(md_text, encoding="utf-8")
    print(md_text)


if __name__ == "__main__":
    main()
