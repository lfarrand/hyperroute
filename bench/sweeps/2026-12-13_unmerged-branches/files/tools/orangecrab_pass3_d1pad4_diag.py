#!/usr/bin/env python3
"""Hosted invariant Pass-3 Net-(D1-Pad4) geometry & predicate diagnostic.

Reuses archived Linux Control DSN (0 HR_PAD_V1) and Candidate #100 DSN (6 HR_PAD_V1)
from Run 45345672034 (artifact 14898441483), builds pinned 3cc3823 with read-only
`const` Pass-3 capture/evaluation hooks, enforces byte-identical final SES invariance
on every run, and determines definitively whether Control's Pass-3 Net-(D1-Pad4) path
actually violates FID1's 375 um floor (+10 um routing margin = 385 um) or was
conservatively overblocked by a grid/disk predicate.
"""

import argparse
import hashlib
import json
import math
import os
import subprocess
from pathlib import Path

TARGET_NET = "Net-(D1-Pad4)"
EXPECTED_CTRL_DSN_BODY = "70f20335a5b5ee8bca342b0acca9afdde6a2c11fc7d94dc7c9bb7780fac4f484"
EXPECTED_CAND_DSN_BODY = "659208b559b6fcdb8dd92cc48a9e82295f7ec7833dddd1273a9511a91cd5f779"
EXPECTED_CTRL_SES_SHA = "c91ea3a0ba36ef7efd1c6fbd4f42aabf51b2dcfc59a51543abeeaf4a5cb69c16"
EXPECTED_CAND_SES_SHA = "1ce68e5ea9ae85772aacca913e300b5a7022a7d995b52ff63ca839642b875cd9"

FID1 = {
    "ref": "FID1",
    "uuid": "448985f5-8c7f-449c-8c42-b3fbafd36487",
    "layer_index": 5,
    "layer_name": "B.Cu",
    "x_um": 137427.0,
    "y_um": -97425.0,
    "diam_um": 750.0,
    "radius_um": 375.0,
    "physical_floor_um": 375.0,
    "routing_margin_um": 10.0,
    "required_gap_um": 385.0,
}


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def sha256_file(path: Path) -> str:
    return sha256_bytes(path.read_bytes())


def dsn_body_sha256(dsn_path: Path) -> str:
    lines = dsn_path.read_text(encoding="utf-8").splitlines(keepends=True)
    if not lines or not lines[0].startswith("(pcb "):
        raise ValueError(f"Unexpected DSN header in {dsn_path}")
    return sha256_bytes("".join(lines[1:]).encode("utf-8"))


def dist_pt_seg(px: float, py: float, ax: float, ay: float, bx: float, by: float) -> float:
    dx, dy = bx - ax, by - ay
    l2 = dx * dx + dy * dy
    if l2 == 0.0:
        return math.hypot(px - ax, py - ay)
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / l2))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


# Trace counters that do not depend on the machine or the thread count (seconds and the
# shared edge cache's misses excluded: cli.cpp's comment says misses can vary between workers).
TRACE_KEYS = ("expansions", "searches", "iterations", "connections", "connections_routed", "nets_complete",
              "nets_to_route", "grid_nx", "grid_ny", "grid_um", "nets_dropped_by_verifier")
WORK_KEYS = ("stamps", "conflict_checks", "exact_edge_checks", "edge_cache_lookups", "via_checks",
             "search_table_inserts", "search_table_drops", "search_table_content_drops")


def strip_volatile(obj):
    if isinstance(obj, dict):
        return {k: strip_volatile(v) for k, v in obj.items()
                if "second" not in k and "miss" not in k and k not in ("workers", "large_pages")}
    if isinstance(obj, list):
        return [strip_volatile(v) for v in obj]
    return obj


def trace_signature(route_json: Path) -> dict:
    r = json.loads(route_json.read_text(encoding="utf-8"))
    sig = {k: r.get(k) for k in TRACE_KEYS}
    sig["work"] = {k: r.get("work", {}).get(k) for k in WORK_KEYS}
    sig["phases"] = strip_volatile(r.get("phases"))
    return sig


def compare_trace(label: str, got: Path, want: Path) -> dict:
    g, w = trace_signature(got), trace_signature(want)
    diffs = [k for k in g if g[k] != w[k]]
    return {"label": label, "reference": str(want), "match": not diffs, "differing_fields": diffs,
            "expansions": g["expansions"], "searches": g["searches"], "iterations": g["iterations"],
            "connections_routed": g["connections_routed"]}


def run_router(binary: Path, dsn: Path, out_dir: Path, threads: int, timeout: int, extra_env: dict):
    """Route into out_dir/orangecrab_ext_pll.ses: the session header carries the output
    file's name, so the archived hashes only reproduce under the archived name."""
    out_dir.mkdir(parents=True, exist_ok=True)
    ses = out_dir / "orangecrab_ext_pll.ses"
    rjson = out_dir / "orangecrab_ext_pll.route.json"
    for p in (ses, rjson):
        if p.exists():
            p.unlink()
    cmd = [
        str(binary),
        "--input",
        str(dsn),
        "--output",
        str(ses),
        "--report",
        str(rjson),
        "--large-pages",
        "--threads",
        str(threads),
    ]
    env = os.environ.copy()
    env.update(extra_env)
    proc = subprocess.run(cmd, env=env, capture_output=True, text=True, timeout=timeout)
    (out_dir / "router.stdout.txt").write_text(proc.stdout, encoding="utf-8")
    (out_dir / "router.stderr.txt").write_text(proc.stderr, encoding="utf-8")
    (out_dir / "command.json").write_text(json.dumps({"cmd": cmd, "env": extra_env, "rc": proc.returncode}, indent=2) + "\n",
                                          encoding="utf-8")
    if proc.returncode not in (0, 2):
        raise RuntimeError(f"hyperroute failed rc={proc.returncode}:\nSTDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}")
    return ses, rjson


def load_ndjson(path: Path):
    return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]


def summarize_path_geometry(rec: dict):
    """Independently compute exact segments, vias, and FID1 Euclidean clearances."""
    layers = rec["grid"]["layers"]
    w_def = rec["grid"]["w_def"]
    w_net = rec["plan"]["w"]
    dv = rec["plan"]["via_diameter"]
    dr = rec["plan"]["via_drill"]

    segments = []
    vias = []
    for ci, nodes in enumerate(rec["conns"]):
        for k in range(len(nodes) - 1):
            _, l0, x0, y0, cx0, cy0, nar0 = nodes[k]
            _, l1, x1, y1, cx1, cy1, nar1 = nodes[k + 1]
            if l0 == l1:
                w = w_def if (nar0 or nar1) else w_net
                d_ctr = dist_pt_seg(FID1["x_um"], FID1["y_um"], cx0, cy0, cx1, cy1)
                gap_fid1 = (d_ctr - FID1["radius_um"] - w / 2.0) if l0 == FID1["layer_index"] else None
                segments.append({
                    "conn": ci,
                    "k": k,
                    "layer_index": l0,
                    "layer_name": layers[l0],
                    "x0": x0, "y0": y0, "x1": x1, "y1": y1,
                    "cx0": cx0, "cy0": cy0, "cx1": cx1, "cy1": cy1,
                    "width_um": w,
                    "dist_to_fid1_center_um": round(d_ctr, 6),
                    "fid1_same_layer": l0 == FID1["layer_index"],
                    "fid1_copper_gap_um": round(gap_fid1, 6) if gap_fid1 is not None else None,
                })
            else:
                d_ctr = math.hypot(cx0 - FID1["x_um"], cy0 - FID1["y_um"])
                c_gap = d_ctr - FID1["radius_um"] - dv / 2.0
                h_gap = d_ctr - FID1["radius_um"] - dr / 2.0
                vias.append({
                    "conn": ci,
                    "k": k,
                    "l_from": l0, "l_from_name": layers[l0],
                    "l_to": l1, "l_to_name": layers[l1],
                    "x": x0, "y": y0,
                    "cx": cx0, "cy": cy0,
                    "diameter_um": dv, "drill_um": dr,
                    "dist_to_fid1_center_um": round(d_ctr, 6),
                    "fid1_copper_gap_um": round(c_gap, 6),
                    "fid1_hole_gap_um": round(h_gap, 6),
                    "margin_vs_375_um": round(c_gap - 375.0, 6),
                    "margin_vs_385_um": round(c_gap - 385.0, 6),
                })

    same_layer_segs = [s for s in segments if s["fid1_same_layer"]]
    min_seg = min(same_layer_segs, key=lambda s: s["fid1_copper_gap_um"]) if same_layer_segs else None
    min_via = min(vias, key=lambda v: v["fid1_copper_gap_um"]) if vias else None
    return {
        "node_count": sum(len(c) for c in rec["conns"]),
        "segment_count": len(segments),
        "via_count": len(vias),
        "b_cu_segment_count": len(same_layer_segs),
        "min_b_cu_segment_to_fid1": min_seg,
        "min_via_to_fid1": min_via,
        "segments": segments,
        "vias": vias,
    }


def fid1_item_index(eval_doc: dict):
    """The static item that is FID1: a pad on B.Cu centred on FID1's position."""
    best = None
    for it in eval_doc.get("pad_floor_items", []):
        if it["layer_name"] != FID1["layer_name"]:
            continue
        d = math.hypot(it["a"][0] - FID1["x_um"], it["a"][1] - FID1["y_um"])
        if d < 1.0 and (best is None or d < best[0]):
            best = (d, it["item_idx"])
    return best[1] if best else None


def classify_edge(e: dict, fid1_idx) -> dict:
    """Why the router rejects (or accepts) one edge of the reference path, from the measured
    gaps: the grid cell test (cell_track_ok) is conservative; exact_ok_ro is the exact test
    at the router's required gap (floor + 10 um margin); the verifier is the physical floor."""
    blockers = [it for it in e["nearby_items"] if it["margin"] < -1e-6]
    fid1 = next((it for it in e["nearby_items"] if fid1_idx is not None and it["item_idx"] == fid1_idx), None)
    if e["router_edge_legal"]:
        reason = "legal"
    elif not e["exact_ok_ro"] or e["verifier_violations"]:
        reason = "exact_geometry"  # the segment really is closer than the required gap
    else:
        reason = "grid_cell_only"  # exact test passes, the conservative cell stamp refuses it
    return {
        "k": e["k"], "layer": e["layer_name"], "from": [e["x0"], e["y0"]], "to": [e["x1"], e["y1"]],
        "width_um": e["w_used"], "router_edge_legal": e["router_edge_legal"], "cell_track_ok_b": e["cell_track_ok_b"],
        "term_b": e["term_b"], "near": e["sc_or_near"], "exact_ok_ro": e["exact_ok_ro"],
        "verifier_violations": e["verifier_violations"], "reason": reason,
        "fid1_copper_gap_um": fid1["copper_gap"] if fid1 else None,
        "fid1_required_gap_um": fid1["required_gap"] if fid1 else None,
        "blocking_items": [{"item_idx": it["item_idx"], "kind": it["kind"], "net": it["net"], "pad_floor": it["pad_floor"],
                            "copper_gap_um": it["copper_gap"], "required_gap_um": it["required_gap"],
                            "is_fid1": it["item_idx"] == fid1_idx} for it in blockers],
    }


def classify_via(v: dict, fid1_idx) -> dict:
    blockers = [it for it in v["nearby_items"] if it["copper_margin"] < -1e-6 or it["hole_margin"] < -1e-6]
    fid1 = next((it for it in v["nearby_items"] if fid1_idx is not None and it["item_idx"] == fid1_idx), None)
    static_ok = v["via_static_legal"] and (v["dest_is_term"] or v["dest_cell_track_ok"])
    if static_ok:
        reason = "legal"
    elif v["no_via"]:
        reason = "no_via_cell"
    elif v["verifier_violations"] or blockers:
        reason = "exact_geometry"
    else:
        reason = "via_disk_grid_only"  # every item clears exactly, the disk/cell stamp refuses it
    failing = {pl["layer_name"]: len(pl["failing_offsets"]) for pl in v["per_layer"] if pl["failing_offsets"]}
    return {
        "k": v["k"], "at": [v["x"], v["y"]], "centre_um": [v["cx"], v["cy"]], "layers": [v["l_from_name"], v["l_to_name"]],
        "diameter_um": v["dv"], "drill_um": v["dr"], "no_via": v["no_via"], "vc_free": v["vc_free"],
        "all_layers_static_ok": v["all_layers_static_ok"], "dest_cell_track_ok": v["dest_cell_track_ok"],
        "verifier_violations": v["verifier_violations"], "reason": reason,
        "failing_disk_offsets_by_layer": failing,
        "fid1_copper_gap_um": fid1["via_copper_gap"] if fid1 else None,
        "fid1_required_copper_gap_um": fid1["req_copper_gap"] if fid1 else None,
        "fid1_hole_gap_um": fid1["via_hole_gap"] if fid1 else None,
        "blocking_items": [{"item_idx": it["item_idx"], "kind": it["kind"], "layer": it["layer_name"], "net": it["net"],
                            "pad_floor": it["pad_floor"], "copper_gap_um": it["via_copper_gap"],
                            "required_copper_gap_um": it["req_copper_gap"], "hole_gap_um": it["via_hole_gap"],
                            "required_hole_gap_um": it["req_hole_gap"], "is_fid1": it["item_idx"] == fid1_idx}
                           for it in blockers],
    }


def classify_eval(eval_doc: dict):
    fid1_idx = fid1_item_index(eval_doc)
    edges, vias = [], []
    for c in eval_doc["conns"]:
        edges += [classify_edge(e, fid1_idx) for e in c["edges"]]
        vias += [classify_via(v, fid1_idx) for v in c["vias"]]
    return fid1_idx, edges, vias


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", required=True)
    ap.add_argument("--archived", required=True)
    ap.add_argument("--work", required=True)
    ap.add_argument("--evidence", required=True)
    ap.add_argument("--threads", type=int, default=2)
    ap.add_argument("--timeout", type=int, default=1800)
    args = ap.parse_args()

    binary = Path(args.binary).resolve()
    archived = Path(args.archived).resolve()
    work = Path(args.work).resolve()
    evidence = Path(args.evidence).resolve()
    work.mkdir(parents=True, exist_ok=True)
    evidence.mkdir(parents=True, exist_ok=True)

    ctrl_dsn = archived / "arm_a_control_9557422" / "orangecrab_ext_pll.dsn"
    cand_dsn = archived / "arm_c_pr100_3cc3823" / "orangecrab_ext_pll.dsn"
    # The same 3cc3823 binary on each DSN: arm d (control DSN) and arm c (candidate DSN).
    ctrl_ref_route = archived / "arm_d_pr100_bin_on_control_dsn" / "orangecrab_ext_pll.route.json"
    cand_ref_route = archived / "arm_c_pr100_3cc3823" / "orangecrab_ext_pll.route.json"
    if dsn_body_sha256(ctrl_dsn) != EXPECTED_CTRL_DSN_BODY:
        raise RuntimeError(f"Control DSN body SHA mismatch: {dsn_body_sha256(ctrl_dsn)}")
    if dsn_body_sha256(cand_dsn) != EXPECTED_CAND_DSN_BODY:
        raise RuntimeError(f"Candidate DSN body SHA mismatch: {dsn_body_sha256(cand_dsn)}")

    # Step 1: capture Control passes 1..3 for Net-(D1-Pad4).
    ctrl_dump = evidence / "ctrl_d1pad4_passes1to3.ndjson"
    if ctrl_dump.exists():
        ctrl_dump.unlink()
    ctrl_ses, ctrl_rj = run_router(binary, ctrl_dsn, work / "ctrl_capture", args.threads, args.timeout,
                                   {"KR_DIAG_NET": TARGET_NET, "KR_DIAG_DUMP_PATH": str(ctrl_dump)})
    ctrl_ses_sha = sha256_file(ctrl_ses)
    if ctrl_ses_sha != EXPECTED_CTRL_SES_SHA:
        raise RuntimeError(f"INVARIANCE VIOLATION (Control capture): got {ctrl_ses_sha}, want {EXPECTED_CTRL_SES_SHA}")
    trace = [compare_trace("control_capture", ctrl_rj, ctrl_ref_route)]

    ctrl_recs = {r["pass"]: r for r in load_ndjson(ctrl_dump)}
    if 3 not in ctrl_recs:
        raise RuntimeError(f"Control dump missing pass 3: got passes {sorted(ctrl_recs)}")

    ref_nodes_path = evidence / "ctrl_pass3_nodes.txt"
    lines = []
    for ci, nodes in enumerate(ctrl_recs[3]["conns"]):
        if ci > 0:
            lines.append("-1 -1 -1 0")
        for _, l, x, y, _, _, nar in nodes:
            lines.append(f"{l} {x} {y} {nar}")
    ref_nodes_path.write_text("\n".join(lines) + "\n", encoding="utf-8")

    # Step 2: capture Candidate passes 1..3 and evaluate Control's pass-3 path against the
    # Candidate's state at pass-3 entry.
    cand_dump = evidence / "cand_d1pad4_passes1to3.ndjson"
    cand_eval_path = evidence / "cand_eval_ctrl_pass3.json"
    for p in (cand_dump, cand_eval_path):
        if p.exists():
            p.unlink()
    cand_ses, cand_rj = run_router(binary, cand_dsn, work / "cand_capture_eval", args.threads, args.timeout, {
        "KR_DIAG_NET": TARGET_NET,
        "KR_DIAG_DUMP_PATH": str(cand_dump),
        "KR_DIAG_EVAL_NODES": str(ref_nodes_path),
        "KR_DIAG_EVAL_OUT": str(cand_eval_path),
    })
    cand_ses_sha = sha256_file(cand_ses)
    if cand_ses_sha != EXPECTED_CAND_SES_SHA:
        raise RuntimeError(f"INVARIANCE VIOLATION (Candidate capture+eval): got {cand_ses_sha}, want {EXPECTED_CAND_SES_SHA}")
    trace.append(compare_trace("candidate_capture_eval", cand_rj, cand_ref_route))

    # Step 3: the same evaluation against Control's own pass-3 entry state (the baseline).
    ctrl_eval_path = evidence / "ctrl_eval_ctrl_pass3.json"
    if ctrl_eval_path.exists():
        ctrl_eval_path.unlink()
    ctrl_ses2, ctrl_rj2 = run_router(binary, ctrl_dsn, work / "ctrl_eval", args.threads, args.timeout, {
        "KR_DIAG_NET": TARGET_NET,
        "KR_DIAG_EVAL_NODES": str(ref_nodes_path),
        "KR_DIAG_EVAL_OUT": str(ctrl_eval_path),
    })
    ctrl_ses2_sha = sha256_file(ctrl_ses2)
    if ctrl_ses2_sha != EXPECTED_CTRL_SES_SHA:
        raise RuntimeError(f"INVARIANCE VIOLATION (Control eval): got {ctrl_ses2_sha}, want {EXPECTED_CTRL_SES_SHA}")
    trace.append(compare_trace("control_eval", ctrl_rj2, ctrl_ref_route))
    for p in (cand_eval_path, ctrl_eval_path):
        if not p.exists():
            raise RuntimeError(f"{p.name} was not written: {TARGET_NET} was not routed in the ordinary pass 3")

    cand_recs = {r["pass"]: r for r in load_ndjson(cand_dump)}
    ctrl_eval = json.loads(ctrl_eval_path.read_text(encoding="utf-8"))
    cand_eval = json.loads(cand_eval_path.read_text(encoding="utf-8"))

    pass_identity = {f"pass{i}_identical": ctrl_recs.get(i, {}).get("conns") == cand_recs.get(i, {}).get("conns")
                     for i in (1, 2, 3)}

    ctrl_p3_geom = summarize_path_geometry(ctrl_recs[3])
    cand_p3_geom = summarize_path_geometry(cand_recs[3])
    plan = ctrl_recs[3]["plan"]
    # The reconstruction in diag_eval_ref_path is the fast track loop (router_search.cpp):
    # exact for a single-cell track disk without neck-down, which this checks.
    model_exact = plan["track_disk_size"] == 1 and not plan["has_neck"] and plan["w"] == ctrl_recs[3]["grid"]["w_def"]

    cost_or_occ_diffs = []
    for ci, (ce, ke) in enumerate(zip(ctrl_eval["conns"], cand_eval["conns"])):
        for cn, kn in zip(ce["nodes"], ke["nodes"]):
            if (cn["count"], cn["count_m"], cn["hist"], cn["site_occ"]) != (kn["count"], kn["count_m"], kn["hist"], kn["site_occ"]):
                cost_or_occ_diffs.append({"conn": ci, "k": cn["k"], "ctrl": cn, "cand": kn})

    fid1_idx_c, ctrl_edges, ctrl_vias = classify_eval(ctrl_eval)
    fid1_idx_k, cand_edges, cand_vias = classify_eval(cand_eval)
    rejected_edges = [e for e in cand_edges if e["reason"] != "legal"]
    rejected_vias = [v for v in cand_vias if v["reason"] != "legal"]
    newly_rejected_edges = [k for c, k in zip(ctrl_edges, cand_edges) if c["reason"] == "legal" and k["reason"] != "legal"]
    newly_rejected_vias = [k for c, k in zip(ctrl_vias, cand_vias) if c["reason"] == "legal" and k["reason"] != "legal"]
    new_rej = newly_rejected_edges + newly_rejected_vias

    def blamed(x):
        return x["blocking_items"]

    only_fid1 = bool(new_rej) and all(blamed(x) and all(b["is_fid1"] for b in blamed(x)) for x in new_rej)
    other_floor_items = sorted({b["item_idx"] for x in new_rej for b in blamed(x) if not b["is_fid1"] and b["pad_floor"] > 0})
    fid1_gaps = [g for x in new_rej for g in (x.get("fid1_copper_gap_um"),) if g is not None]
    min_fid1_gap = min(fid1_gaps) if fid1_gaps else None

    if not new_rej:
        verdict = "NOT_REJECTED_AT_PASS3_ENTRY"
    elif all(x["reason"] in ("grid_cell_only", "via_disk_grid_only") for x in new_rej):
        verdict = "CONSERVATIVE_GRID_OVERBLOCK"
    elif min_fid1_gap is not None and min_fid1_gap < FID1["physical_floor_um"] - 1e-6:
        verdict = "GENUINELY_BLOCKED_BELOW_375UM_FLOOR"
    elif min_fid1_gap is not None and min_fid1_gap < FID1["required_gap_um"] - 1e-6:
        verdict = "GENUINELY_BLOCKED_IN_375_TO_385UM_MARGIN_BAND"
    else:
        verdict = "BLOCKED_BY_OTHER_ITEMS"
    if not model_exact:
        verdict += "_PREDICATE_MODEL_APPROXIMATE"

    trace_ok = all(t["match"] for t in trace)
    summary = {
        "target_net": TARGET_NET,
        "fid1": FID1,
        "fid1_item_index": {"control": fid1_idx_c, "candidate": fid1_idx_k},
        "candidate_pad_floor_items": cand_eval.get("pad_floor_items"),
        "control_pad_floor_items": ctrl_eval.get("pad_floor_items"),
        "invariance": {
            "control_dsn_body_sha256": EXPECTED_CTRL_DSN_BODY,
            "candidate_dsn_body_sha256": EXPECTED_CAND_DSN_BODY,
            "control_capture_ses_sha256": ctrl_ses_sha,
            "control_eval_ses_sha256": ctrl_ses2_sha,
            "candidate_capture_eval_ses_sha256": cand_ses_sha,
            "control_ses_exact_match": ctrl_ses_sha == EXPECTED_CTRL_SES_SHA and ctrl_ses2_sha == EXPECTED_CTRL_SES_SHA,
            "candidate_ses_exact_match": cand_ses_sha == EXPECTED_CAND_SES_SHA,
            "trace_matches_archived": trace_ok,
            "trace": trace,
        },
        "pass_identity": pass_identity,
        "pass3_entry_state": {
            "control": {k: ctrl_eval[k] for k in ("pass", "pres", "hard", "batch_size", "batch_clipped", "batch_clip", "batch_nets")},
            "candidate": {k: cand_eval[k] for k in ("pass", "pres", "hard", "batch_size", "batch_clipped", "batch_clip", "batch_nets")},
            "node_count_hist_site_occ_diffs": len(cost_or_occ_diffs),
            "node_diffs": cost_or_occ_diffs,
        },
        "predicate_model": {"track_disk_size": plan["track_disk_size"], "has_neck": plan["has_neck"], "w": plan["w"],
                            "w_def": ctrl_recs[3]["grid"]["w_def"], "exact_reconstruction": model_exact,
                            "not_modelled": "own-net via spacing (Ctx::sites.own) and occupancy costs"},
        "control_pass3_geometry": ctrl_p3_geom,
        "candidate_pass3_geometry": cand_p3_geom,
        "control_path_under_control_state": {"edges": ctrl_edges, "vias": ctrl_vias},
        "control_path_under_candidate_state": {"edges": cand_edges, "vias": cand_vias},
        "newly_rejected": {"edges": newly_rejected_edges, "vias": newly_rejected_vias},
        "attribution": {
            "only_fid1_blocks_new_rejections": only_fid1,
            "other_pad_floor_items_blocking": other_floor_items,
            "min_fid1_copper_gap_of_new_rejections_um": min_fid1_gap,
            "note": "Individual pad geometry is FID1 alone if only_fid1_blocks_new_rejections; the six-record "
                    "intervention as a whole was isolated by the four-arm run 45345672034.",
        },
        "verdict": verdict,
    }
    (evidence / "pass3-d1pad4-summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")

    md = [
        f"# Pass-3 `{TARGET_NET}` geometry and predicate diagnostic",
        "",
        f"- **Verdict:** `{verdict}`",
        f"- **Control SES:** capture `{ctrl_ses_sha}`, eval `{ctrl_ses2_sha}`; expected `{EXPECTED_CTRL_SES_SHA}`: "
        f"`{summary['invariance']['control_ses_exact_match']}`",
        f"- **Candidate SES:** `{cand_ses_sha}`; expected `{EXPECTED_CAND_SES_SHA}`: `{summary['invariance']['candidate_ses_exact_match']}`",
        f"- **Trace counters equal to the archived run 45345672034 (arms d and c):** `{trace_ok}` "
        + ", ".join(f"{t['label']}={t['match']} ({t['expansions']} exp)" for t in trace),
        f"- **Pass identity:** {pass_identity}",
        f"- **Pass-3 entry node state diffs (count/count_m/hist/site_occ along the reference path):** `{len(cost_or_occ_diffs)}`",
        f"- **Predicate reconstruction exact (single-cell disk, no neck, default width):** `{model_exact}`",
        f"- **Control pass 3:** {ctrl_p3_geom['node_count']} nodes, {ctrl_p3_geom['segment_count']} segments "
        f"({ctrl_p3_geom['b_cu_segment_count']} on B.Cu), {ctrl_p3_geom['via_count']} vias",
        f"- **Candidate pass 3:** {cand_p3_geom['node_count']} nodes, {cand_p3_geom['segment_count']} segments "
        f"({cand_p3_geom['b_cu_segment_count']} on B.Cu), {cand_p3_geom['via_count']} vias",
        f"- **Control path, rejected under Candidate state:** {len(rejected_edges)} edges, {len(rejected_vias)} vias; "
        f"newly rejected (legal under Control): {len(newly_rejected_edges)} edges, {len(newly_rejected_vias)} vias",
        f"- **Only FID1 blocks the new rejections:** `{only_fid1}`; other floored pads blocking: `{other_floor_items}`",
        f"- **Least FID1 copper gap among new rejections:** `{min_fid1_gap}` um (floor 375, required with margin 385)",
        "",
        "## Newly rejected elements",
        "```json",
        json.dumps(summary["newly_rejected"], indent=2),
        "```",
    ]
    (evidence / "pass3-d1pad4-summary.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    print(f"DONE verdict={verdict} trace_ok={trace_ok} new_rejected_edges={len(newly_rejected_edges)} "
          f"new_rejected_vias={len(newly_rejected_vias)} min_fid1_gap={min_fid1_gap} only_fid1={only_fid1}")
    if not trace_ok:
        raise SystemExit("trace counters differ from the archived run; see pass3-d1pad4-summary.json")


if __name__ == "__main__":
    main()
