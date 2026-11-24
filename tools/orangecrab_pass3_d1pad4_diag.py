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


def run_router(binary: Path, dsn: Path, ses: Path, rjson: Path, threads: int, timeout: int, extra_env: dict):
    cmd = [
        str(binary),
        str(dsn),
        "-o",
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
    if proc.returncode not in (0, 2):
        raise RuntimeError(f"hyperroute failed rc={proc.returncode}:\nSTDOUT:\n{proc.stdout}\nSTDERR:\n{proc.stderr}")
    return proc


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
    if dsn_body_sha256(ctrl_dsn) != EXPECTED_CTRL_DSN_BODY:
        raise RuntimeError(f"Control DSN body SHA mismatch: {dsn_body_sha256(ctrl_dsn)}")
    if dsn_body_sha256(cand_dsn) != EXPECTED_CAND_DSN_BODY:
        raise RuntimeError(f"Candidate DSN body SHA mismatch: {dsn_body_sha256(cand_dsn)}")

    # Step 1: Capture Control Passes 1..3 for Net-(D1-Pad4)
    ctrl_dump = evidence / "ctrl_d1pad4_passes1to3.ndjson"
    if ctrl_dump.exists():
        ctrl_dump.unlink()
    ctrl_ses = work / "ctrl.ses"
    ctrl_rj = work / "ctrl.route.json"
    run_router(
        binary, ctrl_dsn, ctrl_ses, ctrl_rj, args.threads, args.timeout,
        {"KR_DIAG_NET": TARGET_NET, "KR_DIAG_DUMP_PATH": str(ctrl_dump)},
    )
    ctrl_ses_sha = sha256_file(ctrl_ses)
    if ctrl_ses_sha != EXPECTED_CTRL_SES_SHA:
        raise RuntimeError(f"INVARIANCE VIOLATION (Control capture): got {ctrl_ses_sha}, want {EXPECTED_CTRL_SES_SHA}")

    ctrl_recs = {r["pass"]: r for r in load_ndjson(ctrl_dump)}
    if 3 not in ctrl_recs:
        raise RuntimeError(f"Control dump missing pass 3: got passes {sorted(ctrl_recs)}")

    # Write Control Pass-3 nodes file for Pass-3 entry predicate evaluation
    ref_nodes_path = evidence / "ctrl_pass3_nodes.txt"
    lines = []
    for ci, nodes in enumerate(ctrl_recs[3]["conns"]):
        if ci > 0:
            lines.append("-1 -1 -1 0")
        for _, l, x, y, _, _, nar in nodes:
            lines.append(f"{l} {x} {y} {nar}")
    ref_nodes_path.write_text("\n".join(lines) + "\n", encoding="utf-8")

    # Step 2: Capture Candidate Passes 1..3 AND evaluate Control Pass-3 path against Candidate state at Pass-3 entry
    cand_dump = evidence / "cand_d1pad4_passes1to3.ndjson"
    cand_eval_path = evidence / "cand_eval_ctrl_pass3.json"
    for p in (cand_dump, cand_eval_path):
        if p.exists():
            p.unlink()
    cand_ses = work / "cand.ses"
    cand_rj = work / "cand.route.json"
    run_router(
        binary, cand_dsn, cand_ses, cand_rj, args.threads, args.timeout,
        {
            "KR_DIAG_NET": TARGET_NET,
            "KR_DIAG_DUMP_PATH": str(cand_dump),
            "KR_DIAG_EVAL_NODES": str(ref_nodes_path),
            "KR_DIAG_EVAL_OUT": str(cand_eval_path),
        },
    )
    cand_ses_sha = sha256_file(cand_ses)
    if cand_ses_sha != EXPECTED_CAND_SES_SHA:
        raise RuntimeError(f"INVARIANCE VIOLATION (Candidate capture+eval): got {cand_ses_sha}, want {EXPECTED_CAND_SES_SHA}")

    # Step 3: Evaluate Control Pass-3 path against Control state at Pass-3 entry (side-by-side baseline)
    ctrl_eval_path = evidence / "ctrl_eval_ctrl_pass3.json"
    if ctrl_eval_path.exists():
        ctrl_eval_path.unlink()
    ctrl_ses2 = work / "ctrl_eval.ses"
    ctrl_rj2 = work / "ctrl_eval.route.json"
    run_router(
        binary, ctrl_dsn, ctrl_ses2, ctrl_rj2, args.threads, args.timeout,
        {
            "KR_DIAG_NET": TARGET_NET,
            "KR_DIAG_EVAL_NODES": str(ref_nodes_path),
            "KR_DIAG_EVAL_OUT": str(ctrl_eval_path),
        },
    )
    ctrl_ses2_sha = sha256_file(ctrl_ses2)
    if ctrl_ses2_sha != EXPECTED_CTRL_SES_SHA:
        raise RuntimeError(f"INVARIANCE VIOLATION (Control eval): got {ctrl_ses2_sha}, want {EXPECTED_CTRL_SES_SHA}")

    cand_recs = {r["pass"]: r for r in load_ndjson(cand_dump)}
    ctrl_eval = json.loads(ctrl_eval_path.read_text(encoding="utf-8"))
    cand_eval = json.loads(cand_eval_path.read_text(encoding="utf-8"))

    pass1_identical = ctrl_recs.get(1, {}).get("conns") == cand_recs.get(1, {}).get("conns")
    pass2_identical = ctrl_recs.get(2, {}).get("conns") == cand_recs.get(2, {}).get("conns")
    pass3_identical = ctrl_recs.get(3, {}).get("conns") == cand_recs.get(3, {}).get("conns")

    ctrl_p3_geom = summarize_path_geometry(ctrl_recs[3])
    cand_p3_geom = summarize_path_geometry(cand_recs[3])

    # Cross-check every node, edge, and via of Control Pass-3 path between Control eval and Candidate eval
    rejected_edges = []
    rejected_vias = []
    cost_or_occ_diffs = []
    for ci, (ce, ke) in enumerate(zip(ctrl_eval["conns"], cand_eval["conns"])):
        for cn, kn in zip(ce["nodes"], ke["nodes"]):
            if cn["count"] != kn["count"] or cn["count_m"] != kn["count_m"] or cn["hist"] != kn["hist"] or cn["site_occ"] != kn["site_occ"]:
                cost_or_occ_diffs.append({"conn": ci, "k": cn["k"], "ctrl": cn, "cand": kn})
        for ce_e, ke_e in zip(ce["edges"], ke["edges"]):
            if not ke_e["router_edge_legal"] or ke_e["verifier_violations"] or ce_e["router_edge_legal"] != ke_e["router_edge_legal"]:
                rejected_edges.append({"conn": ci, "ctrl": ce_e, "cand": ke_e})
        for ce_v, ke_v in zip(ce["vias"], ke["vias"]):
            if (
                not ke_v["via_static_legal"]
                or not ke_v["dest_cell_track_ok"]
                or ke_v["verifier_violations"]
                or ce_v["via_static_legal"] != ke_v["via_static_legal"]
            ):
                rejected_vias.append({"conn": ci, "ctrl": ce_v, "cand": ke_v})

    # Determine definitive verdict
    any_router_rejection = any(not x["cand"]["router_edge_legal"] for x in rejected_edges) or any(
        (not x["cand"]["via_static_legal"]) or (not x["cand"]["dest_cell_track_ok"]) for x in rejected_vias
    )
    any_verifier_violation = any(bool(x["cand"]["verifier_violations"]) for x in rejected_edges) or any(
        bool(x["cand"]["verifier_violations"]) for x in rejected_vias
    )
    min_seg_gap = ctrl_p3_geom["min_b_cu_segment_to_fid1"]["fid1_copper_gap_um"] if ctrl_p3_geom["min_b_cu_segment_to_fid1"] else None
    min_via_gap = ctrl_p3_geom["min_via_to_fid1"]["fid1_copper_gap_um"] if ctrl_p3_geom["min_via_to_fid1"] else None
    gaps = [g for g in (min_seg_gap, min_via_gap) if g is not None]
    overall_min_gap_fid1 = min(gaps) if gaps else None

    if any_router_rejection and (not any_verifier_violation) and (overall_min_gap_fid1 is None or overall_min_gap_fid1 >= 385.0 - 1e-6):
        verdict = "CONSERVATIVE_OVERBLOCK"
    elif any_router_rejection and (any_verifier_violation or (overall_min_gap_fid1 is not None and overall_min_gap_fid1 < 385.0 - 1e-6)):
        if overall_min_gap_fid1 is not None and overall_min_gap_fid1 < 375.0 - 1e-6:
            verdict = "LEGITIMATELY_BLOCKED_BELOW_375UM_PHYSICAL_FLOOR"
        else:
            verdict = "LEGITIMATELY_BLOCKED_IN_375_TO_385UM_MARGIN_BAND"
    else:
        verdict = "UNEXPECTED_NO_STATIC_REJECTION"

    summary = {
        "target_net": TARGET_NET,
        "fid1": FID1,
        "invariance": {
            "control_dsn_body_sha256": EXPECTED_CTRL_DSN_BODY,
            "candidate_dsn_body_sha256": EXPECTED_CAND_DSN_BODY,
            "control_capture_ses_sha256": ctrl_ses_sha,
            "control_eval_ses_sha256": ctrl_ses2_sha,
            "candidate_capture_eval_ses_sha256": cand_ses_sha,
            "control_ses_exact_match": ctrl_ses_sha == EXPECTED_CTRL_SES_SHA and ctrl_ses2_sha == EXPECTED_CTRL_SES_SHA,
            "candidate_ses_exact_match": cand_ses_sha == EXPECTED_CAND_SES_SHA,
        },
        "pass_identity": {
            "pass1_identical": pass1_identical,
            "pass2_identical": pass2_identical,
            "pass3_identical": pass3_identical,
        },
        "pass3_entry_state_equal": {
            "batch_nets_equal": ctrl_eval["batch_nets"] == cand_eval["batch_nets"],
            "batch_clip_equal": ctrl_eval["batch_clip"] == cand_eval["batch_clip"],
            "node_count_hist_site_occ_diffs": len(cost_or_occ_diffs),
        },
        "control_pass3_geometry": ctrl_p3_geom,
        "candidate_pass3_geometry": cand_p3_geom,
        "predicate_cross_check": {
            "rejected_edges_count": len(rejected_edges),
            "rejected_vias_count": len(rejected_vias),
            "rejected_edges": rejected_edges,
            "rejected_vias": rejected_vias,
            "any_router_rejection": any_router_rejection,
            "any_verifier_violation": any_verifier_violation,
            "overall_min_gap_to_fid1_um": overall_min_gap_fid1,
        },
        "verdict": verdict,
    }

    (evidence / "pass3-d1pad4-summary.json").write_text(json.dumps(summary, indent=2) + "\n", encoding="utf-8")

    md = [
        f"# Pass-3 `{TARGET_NET}` Geometry & Predicate Diagnostic",
        "",
        f"- **Verdict:** `{verdict}`",
        f"- **Invariance check (Control SES):** `{ctrl_ses_sha}` (matches `{EXPECTED_CTRL_SES_SHA}`: `{summary['invariance']['control_ses_exact_match']}`)",
        f"- **Invariance check (Candidate SES):** `{cand_ses_sha}` (matches `{EXPECTED_CAND_SES_SHA}`: `{summary['invariance']['candidate_ses_exact_match']}`)",
        f"- **Pass identity:** Pass 1 identical=`{pass1_identical}`, Pass 2 identical=`{pass2_identical}`, Pass 3 identical=`{pass3_identical}`",
        f"- **Pass-3 entry dynamic state diffs (`count`/`count_m`/`hist`/`site_occ`):** `{len(cost_or_occ_diffs)}`",
        f"- **Control Pass-3 `Net-(D1-Pad4)`:** `{ctrl_p3_geom['node_count']}` nodes, `{ctrl_p3_geom['segment_count']}` segments (`{ctrl_p3_geom['b_cu_segment_count']}` on `B.Cu`), `{ctrl_p3_geom['via_count']}` vias",
        f"- **Candidate Pass-3 `Net-(D1-Pad4)`:** `{cand_p3_geom['node_count']}` nodes, `{cand_p3_geom['segment_count']}` segments (`{cand_p3_geom['b_cu_segment_count']}` on `B.Cu`), `{cand_p3_geom['via_count']}` vias",
        f"- **Overall minimum copper gap of Control Pass-3 path to `FID1` (`B.Cu`, r=375 um @ (137427, -97425) um):** `{overall_min_gap_fid1}` um (vs 375.0 um physical floor, 385.0 um with 10 um routing margin)",
        f"- **Rejected edges in Candidate:** `{len(rejected_edges)}`",
        f"- **Rejected vias in Candidate:** `{len(rejected_vias)}`",
        f"- **Verifier (`StaticChecker`) violations on Control Pass-3 path under Candidate rules:** `{any_verifier_violation}`",
        "",
    ]
    if ctrl_p3_geom["min_b_cu_segment_to_fid1"]:
        md.append("## Closest `B.Cu` Segment to `FID1` (Control Pass 3)")
        md.append("```json")
        md.append(json.dumps(ctrl_p3_geom["min_b_cu_segment_to_fid1"], indent=2))
        md.append("```")
    if ctrl_p3_geom["min_via_to_fid1"]:
        md.append("## Closest Via to `FID1` (Control Pass 3)")
        md.append("```json")
        md.append(json.dumps(ctrl_p3_geom["min_via_to_fid1"], indent=2))
        md.append("```")
    if rejected_edges:
        md.append("## Rejected Edges in Candidate")
        md.append("```json")
        md.append(json.dumps(rejected_edges, indent=2))
        md.append("```")
    if rejected_vias:
        md.append("## Rejected Vias in Candidate")
        md.append("```json")
        md.append(json.dumps(rejected_vias, indent=2))
        md.append("```")

    (evidence / "pass3-d1pad4-summary.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    print(f"DONE verdict={verdict} min_gap_fid1={overall_min_gap_fid1} rejected_edges={len(rejected_edges)} rejected_vias={len(rejected_vias)}")


if __name__ == "__main__":
    main()
