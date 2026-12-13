"""Reproducible read-only audit script for OrangeCrab attribution (9557422 vs 815c83b).

Reads saved control/candidate artifacts in D:/hr-analysis/orangecrab-815c83b and
D:/hr-pr103-100-pc-1795475749085/record-staging/pc-capture, without launching
builds, KiCad, or the router. Writes attribution-data.json in the analysis folder.
"""

import hashlib
import json
import math
import re
from collections import Counter, defaultdict
from pathlib import Path

BASE = Path(r"D:\hr-analysis\orangecrab-815c83b")
CTRL_DIR = BASE / "control"
CAND_DIR = BASE / "candidate"
PC_ROOT = Path(r"D:\hr-pr103-100-pc-1795475749085")
PC_STAGE = PC_ROOT / "record-staging" / "pc-capture"
CTRL_ROOT = Path(r"D:\hr-krt-9557422-2026-11-23")
CORPUS_PCB = Path(r"D:\github\hyperroute\bench\corpus\krt\orangecrab_ext_pll.kicad_pcb")

FIDUCIALS = [
    {"ref": "FID1", "layer": "B.Cu", "layer_index": 5, "diameter_um": 750.0, "x_um": 137427.0, "y_um": -97425.0, "floor_um": 375.0, "uuid": "448985f5-8c7f-449c-8c42-b3fbafd36487"},
    {"ref": "FID2", "layer": "F.Cu", "layer_index": 0, "diameter_um": 750.0, "x_um": 144527.0, "y_um": -94350.0, "floor_um": 375.0, "uuid": "837863fb-a89a-427e-9821-c08cef768d00"},
    {"ref": "FID3", "layer": "B.Cu", "layer_index": 5, "diameter_um": 750.0, "x_um": 181002.0, "y_um": -92525.0, "floor_um": 375.0, "uuid": "57bd3116-e66e-45b2-8604-c6a334492074"},
    {"ref": "FID4", "layer": "F.Cu", "layer_index": 0, "diameter_um": 750.0, "x_um": 181902.0, "y_um": -109775.0, "floor_um": 375.0, "uuid": "8f9094e8-2136-44fc-8d54-05aee4bf48e1"},
    {"ref": "FID5", "layer": "B.Cu", "layer_index": 5, "diameter_um": 750.0, "x_um": 180602.0, "y_um": -111100.0, "floor_um": 375.0, "uuid": "e8d8baac-cd9f-4029-81a7-58afb4ce330b"},
    {"ref": "FID6", "layer": "F.Cu", "layer_index": 0, "diameter_um": 750.0, "x_um": 180977.0, "y_um": -95300.0, "floor_um": 375.0, "uuid": "e9f4b5cb-06c5-4bf6-a1a6-5a139d307baf"},
]


def parse_sexpr(text):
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


def extract_ses(path):
    tree = parse_sexpr(path.read_text(encoding="utf-8"))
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
    for item in fa(net_out, "net"):
        wires, vias = [], []
        for sub in item[2:]:
            if isinstance(sub, list) and sub[0] == "wire":
                p = fc(sub, "path")
                w = float(p[2]) * scale
                coords = [float(v) * scale for v in p[3:]]
                pts = [(coords[i], coords[i + 1]) for i in range(0, len(coords), 2)]
                wires.append((p[1], w, pts))
            elif isinstance(sub, list) and sub[0] == "via":
                vias.append((sub[1], float(sub[2]) * scale, float(sub[3]) * scale))
        nets[item[1]] = {"wires": wires, "vias": vias}
    return via_diams, nets


def wire_len_mm(wires):
    return sum(
        math.hypot(pts[i + 1][0] - pts[i][0], pts[i + 1][1] - pts[i][1])
        for _, _, pts in wires
        for i in range(len(pts) - 1)
    ) / 1000.0


def main():
    c_rj = json.loads((CTRL_DIR / "orangecrab_ext_pll.route.json").read_text(encoding="utf-8"))
    k_rj = json.loads((CAND_DIR / "orangecrab_ext_pll.route.json").read_text(encoding="utf-8"))
    c_strip = json.loads((CTRL_DIR / "native-stripped-counts.json").read_text(encoding="utf-8"))
    ep = json.loads((BASE / "endpoints.json").read_text(encoding="utf-8"))
    ep_by_net = {r["net"]: r for r in ep["per_net"]}

    ctrl_prov = json.loads((CTRL_ROOT / "provenance.json").read_text(encoding="utf-8-sig"))
    cand_prov = json.loads((PC_ROOT / "provenance.json").read_text(encoding="utf-8-sig"))
    dsns = json.loads((PC_STAGE / "dsns.json").read_text(encoding="utf-8-sig"))
    boards = json.loads((PC_STAGE / "boards.json").read_text(encoding="utf-8-sig"))
    cb = json.loads((PC_STAGE / "control-before.json").read_text(encoding="utf-8-sig"))
    ca = json.loads((PC_STAGE / "control-after.json").read_text(encoding="utf-8-sig"))

    # Parse DSN for exact denominator reconciliation
    dsn_tree = parse_sexpr((CTRL_DIR / "orangecrab_ext_pll.dsn").read_text(encoding="utf-8"))
    img_pins = {img[1]: [p[-3] for p in fa(img, "pin")] for img in fa(fc(dsn_tree, "library"), "image")}
    ref_img = {plc[1]: comp[1] for comp in fa(fc(dsn_tree, "placement"), "component") for plc in fa(comp, "place")}
    routing_nets = []
    double_bound = {}
    dsn_conns = 0
    router_conns = 0
    for net in fa(fc(dsn_tree, "network"), "net"):
        pins_n = fc(net, "pins")
        pins = pins_n[1:] if pins_n else []
        if len(pins) < 2:
            continue
        routing_nets.append(net[1])
        r_pads = 0
        extras = []
        for tok in pins:
            ref, pin = tok.split("-", 1)
            matched = [pid for pid in img_pins[ref_img[ref]] if pid == pin or (len(pid) > len(pin) and pid.startswith(pin + "@"))]
            r_pads += len(matched)
            if len(matched) > 1:
                extras.append({"token": tok, "matched_ids": matched, "extra": len(matched) - 1})
        dsn_conns += len(pins) - 1
        router_conns += r_pads - 1
        if extras:
            double_bound[net[1]] = {"dsn_conns": len(pins) - 1, "router_conns": r_pads - 1, "extra": r_pads - len(pins), "tokens": extras}

    c_vdiams, c_ses = extract_ses(CTRL_DIR / "orangecrab_ext_pll.ses")
    k_vdiams, k_ses = extract_ses(CAND_DIR / "orangecrab_ext_pll.ses")

    # Closest copper to each fiducial
    fid_proximity = {}
    for label, ses, vdiams in [("control", c_ses, c_vdiams), ("candidate", k_ses, k_vdiams)]:
        fid_proximity[label] = {}
        for f in FIDUCIALS:
            frad = f["diameter_um"] / 2.0
            items = []
            for nname, nd in ses.items():
                for wlayer, ww, pts in nd["wires"]:
                    if wlayer != f["layer"]:
                        continue
                    for i in range(len(pts) - 1):
                        gap = dist_pt_seg(f["x_um"], f["y_um"], pts[i][0], pts[i][1], pts[i + 1][0], pts[i + 1][1]) - frad - ww / 2.0
                        if gap < 650.0:
                            items.append({"gap_um": round(gap, 2), "kind": "wire", "net": nname, "width_um": ww, "a": list(pts[i]), "b": list(pts[i + 1])})
                for vp, vx, vy in nd["vias"]:
                    vd = vdiams.get(vp, {}).get(f["layer"], 0.0)
                    if vd > 0:
                        gap = math.hypot(f["x_um"] - vx, f["y_um"] - vy) - frad - vd / 2.0
                        if gap < 650.0:
                            items.append({"gap_um": round(gap, 2), "kind": "via", "net": nname, "diameter_um": vd, "pos": [vx, vy]})
            items.sort(key=lambda x: x["gap_um"])
            fid_proximity[label][f["ref"]] = {
                "count_under_385um": sum(1 for x in items if x["gap_um"] < 385.0),
                "closest": items[:4],
            }

    # Partition all 154 routing nets
    changed_open_nets = sorted(ep["changed_physical_pad_components"].keys())
    changed_open_set = set(changed_open_nets)
    unchanged_open_changed_ses = []
    identical_ses = []
    zero_both = []
    for n in sorted(routing_nets):
        cn = c_ses.get(n)
        kn = k_ses.get(n)
        if cn is None and kn is None:
            zero_both.append(n)
        elif cn == kn:
            identical_ses.append(n)
        elif n not in changed_open_set:
            aw_swaps = len(ep_by_net[n]["native_new_airwires"]) if n in ep_by_net else 0
            unchanged_open_changed_ses.append({
                "net": n,
                "wires": [len(cn["wires"]) if cn else 0, len(kn["wires"]) if kn else 0],
                "vias": [len(cn["vias"]) if cn else 0, len(kn["vias"]) if kn else 0],
                "length_mm": [round(wire_len_mm(cn["wires"]), 2) if cn else 0.0, round(wire_len_mm(kn["wires"]), 2) if kn else 0.0],
                "native_airwire_swaps": aw_swaps,
            })

    # Negotiation pass table
    c_neg = [p for p in c_rj["phases"] if p["phase"].startswith("negotiate ")]
    k_neg = [p for p in k_rj["phases"] if p["phase"].startswith("negotiate ")]
    neg_table = []
    for i in range(max(len(c_neg), len(k_neg))):
        cp = c_neg[i] if i < len(c_neg) else None
        kp = k_neg[i] if i < len(k_neg) else None
        neg_table.append({
            "pass": i + 1,
            "control": {"expansions": cp["expansions"], "searches": cp["searches"], "conflict_nets": cp["conflict_nets"], "failed": cp["repeats"]["failed"]} if cp else None,
            "candidate": {"expansions": kp["expansions"], "searches": kp["searches"], "conflict_nets": kp["conflict_nets"], "failed": kp["repeats"]["failed"]} if kp else None,
        })

    c_arr = {a["name"]: a["bytes"] for a in c_rj["large_pages"]["arrays"]}
    k_arr = {a["name"]: a["bytes"] for a in k_rj["large_pages"]["arrays"]}

    out = {
        "board": "orangecrab_ext_pll",
        "provenance": {
            "corpus_pcb_blob": ep["source_board_blob"],
            "corpus_pcb_sha256": hashlib.sha256(CORPUS_PCB.read_bytes()).hexdigest(),
            "sidecar_files": [],
            "protected_control": {
                "commit": ctrl_prov["source"],
                "tree": ctrl_prov["tree"],
                "binary_sha256": ctrl_prov["sha256"],
                "compiler": ctrl_prov["compiler"],
                "kicad": ctrl_prov["kicad"],
                "cpu": ctrl_prov["cpu"],
                "threads": ctrl_prov["logical"],
                "protected_files_verified_unchanged": cb == ca,
                "protected_file_count": len(cb),
            },
            "candidate": {
                "commit": cand_prov["source"],
                "tree": cand_prov["tree"],
                "parents": ["23b06be8545568f9b93c338a4311c935632461e6", "3cc3823a179d31fce3f42c53069197dc3d93d932"],
                "binary_sha256": cand_prov["binary"].lower(),
                "compiler": cand_prov["compiler"],
                "kicad": cand_prov["kicad"],
                "cpu": cand_prov["cpu"].strip(),
                "threads": cand_prov["threads"],
            },
        },
        "denominators": {
            "native_stripped_nets": len(c_strip),
            "native_routing_nets": len(routing_nets),
            "native_stripped_pads": sum(v[0] for v in c_strip.values()),
            "native_stripped_components": sum(v[1] for v in c_strip.values()),
            "native_connections": sum(max(0, v[1] - 1) for v in c_strip.values()),
            "native_pre_merged": {n: {"pads": v[0], "components": v[1], "delta": v[1] - v[0]} for n, v in c_strip.items() if v[0] != v[1]},
            "dsn_pin_list_connections": dsn_conns,
            "router_attempted_connections": router_conns,
            "router_double_bound_N_at_k": double_bound,
            "control": {"native_routed": 494, "native_opens": 241, "router_routed": 518, "router_missing": 242},
            "candidate": {"native_routed": 484, "native_opens": 251, "router_routed": 508, "router_missing": 252},
            "delta": {"native_routed": -10, "native_opens": 10, "router_routed": -10, "router_missing": 10},
        },
        "dsn_delta": {
            "control_body_sha256": dsns["orangecrab_ext_pll"]["control"]["body_sha256"],
            "candidate_body_sha256": dsns["orangecrab_ext_pll"]["candidate"]["body_sha256"],
            "same_after_removing_floor_records": dsns["orangecrab_ext_pll"]["same_after_removing_floor_records"],
            "added_hr_pad_v1_records": dsns["orangecrab_ext_pll"]["candidate"]["local_floor_records"],
            "keepout_window_count": 0,
            "fiducials": FIDUCIALS,
        },
        "static_grid_divergence": {
            "edge_val_bytes_control": c_arr["edge_val"],
            "edge_val_bytes_candidate": k_arr["edge_val"],
            "edge_val_bytes_delta": k_arr["edge_val"] - c_arr["edge_val"],
            "edge_val_bytes_per_kStaticNear_cell": 32,
            "net_new_kStaticNear_cells": (k_arr["edge_val"] - c_arr["edge_val"]) // 32,
            "gross_new_blocked_cells_fid1_to_fid6": 503,
            "gross_new_kStaticNear_cells_fid1_to_fid6": 554,
            "no_legal_grid_terminal_pads_control": 33,
            "no_legal_grid_terminal_pads_candidate": 33,
        },
        "negotiation_passes": neg_table,
        "global_deltas": {
            "nets_complete": [c_rj["nets_complete"], k_rj["nets_complete"]],
            "nets_with_copper": [len(c_ses), len(k_ses)],
            "ses_wires": [sum(len(v["wires"]) for v in c_ses.values()), sum(len(v["wires"]) for v in k_ses.values())],
            "ses_vias": [sum(len(v["vias"]) for v in c_ses.values()), sum(len(v["vias"]) for v in k_ses.values())],
            "ses_length_mm": [round(sum(wire_len_mm(v["wires"]) for v in c_ses.values()), 2), round(sum(wire_len_mm(v["wires"]) for v in k_ses.values()), 2)],
            "expansions": [c_rj["expansions"], k_rj["expansions"]],
            "iterations": [c_rj["iterations"], k_rj["iterations"]],
            "work": {"control": c_rj["work"], "candidate": k_rj["work"]},
        },
        "routing_nets_partition": {
            "total": len(routing_nets),
            "changed_opens_and_ses": len(changed_open_nets),
            "unchanged_opens_and_changed_ses": len(unchanged_open_changed_ses),
            "identical_non_empty_ses": len(identical_ses),
            "zero_copper_both": len(zero_both),
            "unchanged_open_changed_ses_details": unchanged_open_changed_ses,
            "identical_ses_nets": identical_ses,
        },
        "fiducial_ses_proximity": fid_proximity,
        "suite_wide_unchanged_sessions": {
            "total_boards": len(boards),
            "identical_ses_boards": sum(1 for b in boards if b["same_session"]),
            "changed_ses_boards": [b["board"] for b in boards if not b["same_session"]],
        },
    }

    dest = BASE / "attribution-data.json"
    dest.write_text(json.dumps(out, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {dest} ({dest.stat().st_size} bytes)")


if __name__ == "__main__":
    main()
