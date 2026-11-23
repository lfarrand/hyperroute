#!/usr/bin/env python3
"""Plan item 24: Differential study runner against pcb-routing and fastroute (KiCad 10.0.8).

Run with KiCad 10.0.8's Python (needs pcbnew):
  "C:/Program Files/KiCad/10.0/bin/python.exe" D:/hr-item24/run_study.py [--stage all|route|compare|legality]
"""
import argparse
import json
import os
import shutil
import subprocess
import sys
import time

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "..", ".."))
if os.path.isdir(os.path.join(REPO, "tools")):
    sys.path.insert(0, os.path.join(REPO, "tools"))
else:
    REPO = r"D:\github\hyperroute"
    sys.path.insert(0, os.path.join(REPO, "tools"))
import compare_routes as cr  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

KICAD_PY = "C:/Program Files/KiCad/10.0/bin/python.exe"
KICAD_CLI = "C:/Program Files/KiCad/10.0/bin/kicad-cli.exe"
DEMOS_DIR = "C:/Program Files/KiCad/10.0/share/kicad/demos"
HR_BIN = "D:/hr-stdmax/b_base/hyperroute.exe"
PCB_ROUTE_PY = "D:/hr-other-routers/pcb-routing/tools/kicad_route.py"
PCB_ENGINE_CMD = "D:/hr-other-routers/pcb-routing-wsl.cmd"
FASTROUTE_CMD = "D:/hr-other-routers/fastroute-wsl.cmd"
OUT_ROOT = "D:/hr-item24/study_out"

BOARDS = {
    "interf_u": os.path.join(DEMOS_DIR, "interf_u", "interf_u.kicad_pcb"),
    "StickHub": os.path.join(DEMOS_DIR, "stickhub", "StickHub.kicad_pcb"),
    "pic_programmer": os.path.join(DEMOS_DIR, "pic_programmer", "pic_programmer.kicad_pcb"),
    "kit-dev-coldfire-xilinx_5213": os.path.join(
        DEMOS_DIR, "kit-dev-coldfire-xilinx_5213", "kit-dev-coldfire-xilinx_5213.kicad_pcb"
    ),
    "video": os.path.join(DEMOS_DIR, "video", "video.kicad_pcb"),
    "multichannel_mixer-unrouted": os.path.join(
        DEMOS_DIR, "multichannel", "multichannel_mixer-unrouted.kicad_pcb"
    ),
}


def run_roundtrip(board_name, router_label, router_spec, extra_args=(), timeout=1200):
    outdir = os.path.join(OUT_ROOT, router_label, board_name)
    os.makedirs(outdir, exist_ok=True)
    res_json = os.path.join(outdir, "roundtrip_result.json")
    routed_pcb = os.path.join(outdir, f"{board_name}.routed.kicad_pcb")
    if os.path.exists(res_json) and os.path.exists(routed_pcb):
        print(f"[skip] {router_label} / {board_name} already exists", flush=True)
        with open(res_json, encoding="utf-8") as f:
            return json.load(f)
    cmd = [
        KICAD_PY,
        os.path.join(REPO, "tools", "kicad_roundtrip.py"),
        "run",
        BOARDS[board_name],
        outdir,
        router_spec,
        "--route-timeout",
        str(timeout),
        *extra_args,
    ]
    print(f"[run] {router_label} / {board_name} ...", flush=True)
    t0 = time.monotonic()
    p = subprocess.run(cmd, capture_output=True, text=True)
    dt = time.monotonic() - t0
    with open(os.path.join(outdir, "runner_stdout.txt"), "w", encoding="utf-8") as f:
        f.write(p.stdout)
    with open(os.path.join(outdir, "runner_stderr.txt"), "w", encoding="utf-8") as f:
        f.write(p.stderr)
    lines = [ln.strip() for ln in p.stdout.splitlines() if ln.strip().startswith("{")]
    if not lines:
        print(f"  FAILED ({p.returncode}) in {dt:.1f}s: {p.stderr[-500:]}", flush=True)
        return {"error": p.stderr[-1000:], "returncode": p.returncode, "wall_s": dt}
    data = json.loads(lines[-1])
    data["wall_s"] = dt
    with open(res_json, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2)
    sc = data.get("score") or {}
    cu = data.get("copper") or {}
    print(
        f"  done in {dt:.1f}s: routed={sc.get('routed')}/{sc.get('connections')} "
        f"vias={cu.get('vias')} new_drc={len(data.get('new_violations') or [])}",
        flush=True,
    )
    return data


def stage_route():
    pcb_default = f'"{KICAD_PY}" "{PCB_ROUTE_PY}" {{pcb}} -o {{pcb_out}} --engine "{PCB_ENGINE_CMD}"'
    pcb_cf = (
        f'"{KICAD_PY}" "{PCB_ROUTE_PY}" {{pcb}} -o {{pcb_out}} '
        f'--engine "{PCB_ENGINE_CMD}" --coarse-first --max-states 60000000'
    )
    fastroute_tpl = f'"{FASTROUTE_CMD}" -de {{dsn}} -do {{ses}} --max-time=1200'

    summary = {}
    for b in BOARDS:
        summary[(b, "hyperroute")] = run_roundtrip(
            b, "hyperroute", HR_BIN, extra_args=["--explain-unrouted", "--large-pages"]
        )
    for b in ("interf_u", "StickHub", "pic_programmer", "multichannel_mixer-unrouted"):
        summary[(b, "pcb-routing")] = run_roundtrip(b, "pcb-routing", pcb_default, timeout=1800)
    summary[("kit-dev-coldfire-xilinx_5213", "pcb-routing")] = run_roundtrip(
        "kit-dev-coldfire-xilinx_5213", "pcb-routing", pcb_cf, timeout=1800
    )
    for b in ("interf_u", "StickHub", "pic_programmer", "kit-dev-coldfire-xilinx_5213", "video"):
        summary[(b, "fastroute")] = run_roundtrip(b, "fastroute", fastroute_tpl, timeout=1800)

    out_sum = {f"{b}__{r}": v for (b, r), v in summary.items()}
    with open(os.path.join(OUT_ROOT, "route_summary.json"), "w", encoding="utf-8") as f:
        json.dump(out_sum, f, indent=2)


def dump_board(pcb_path, dump_path, loader=None):
    """Regenerate the copper dump from `pcb_path` using the current loader so rerouted boards
    or loader schema updates never silently reuse a stale dump."""
    os.makedirs(os.path.dirname(dump_path), exist_ok=True)
    if os.path.exists(dump_path):
        os.remove(dump_path)
    load_fn = cr.load_board if loader is None else loader
    data = load_fn(pcb_path)
    with open(dump_path, "w", encoding="utf-8") as f:
        json.dump(data, f)
    print(f"[dump] {dump_path}", flush=True)


def run_compare_checked(cmd, out_paths=()):
    """Remove stale comparison outputs before running compare_routes.py, and remove any partial
    outputs and raise RuntimeError on a nonzero exit so later stages never consume incomplete
    or stale comparisons."""
    for path in out_paths:
        if os.path.exists(path):
            os.remove(path)
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        for path in out_paths:
            if os.path.exists(path):
                os.remove(path)
        raise RuntimeError(
            f"compare_routes failed ({p.returncode}): {(p.stderr or p.stdout).strip()[-400:]}"
        )
    return p


def run_drc_checked(cmd, report_path):
    """Remove any stale DRC report before invoking kicad-cli, reject nonzero exits or missing
    output (matching tools/kicad_roundtrip.py:drc()), and return (returncode, parsed_json)."""
    if os.path.exists(report_path):
        os.remove(report_path)
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0 or not os.path.exists(report_path):
        raise RuntimeError(
            f"kicad-cli drc failed ({p.returncode}): {(p.stderr or p.stdout).strip()[-400:]}"
        )
    with open(report_path, encoding="utf-8") as f:
        return p.returncode, json.load(f)


def stage_compare():
    dumps_dir = os.path.join(OUT_ROOT, "dumps")
    cmp_dir = os.path.join(OUT_ROOT, "compare")
    os.makedirs(dumps_dir, exist_ok=True)
    os.makedirs(cmp_dir, exist_ok=True)

    for b, orig in BOARDS.items():
        dump_board(orig, os.path.join(dumps_dir, f"{b}__orig.routes.json"))
        for r in ("hyperroute", "pcb-routing", "fastroute"):
            routed = os.path.join(OUT_ROOT, r, b, f"{b}.routed.kicad_pcb")
            dump_path = os.path.join(dumps_dir, f"{b}__{r}.routes.json")
            if os.path.exists(routed):
                dump_board(routed, dump_path)
            elif os.path.exists(dump_path):
                os.remove(dump_path)

    pairs = [
        ("interf_u", "hyperroute", "pcb-routing", False),
        ("interf_u", "hyperroute", "fastroute", False),
        ("StickHub", "hyperroute", "pcb-routing", True),
        ("StickHub", "hyperroute", "fastroute", True),
        ("pic_programmer", "hyperroute", "fastroute", True),
        ("pic_programmer", "hyperroute", "pcb-routing", True),
        ("kit-dev-coldfire-xilinx_5213", "hyperroute", "pcb-routing", True),
        ("kit-dev-coldfire-xilinx_5213", "hyperroute", "fastroute", True),
        ("video", "hyperroute", "fastroute", True),
        ("multichannel_mixer-unrouted", "hyperroute", "pcb-routing", False),
    ]
    for b, ra, rb, with_planes in pairs:
        da = os.path.join(dumps_dir, f"{b}__{ra}.routes.json")
        db = os.path.join(dumps_dir, f"{b}__{rb}.routes.json")
        if not (os.path.exists(da) and os.path.exists(db)):
            print(f"[skip cmp] missing {da} or {db}", flush=True)
            continue
        md_out = os.path.join(cmp_dir, f"{b}__{ra}_vs_{rb}.md")
        json_out = os.path.join(cmp_dir, f"{b}__{ra}_vs_{rb}.cmp.json")
        argv = [
            da,
            db,
            "--labels",
            f"{ra},{rb}",
            "--paths",
            "--vias",
            "--md",
            md_out,
            "--json",
            json_out,
        ]
        if with_planes:
            argv += ["--planes-from", os.path.join(dumps_dir, f"{b}__orig.routes.json")]
        print(f"[cmp] {b}: {ra} vs {rb}", flush=True)
        run_compare_checked(
            [KICAD_PY, os.path.join(REPO, "tools", "compare_routes.py"), *argv],
            out_paths=(md_out, json_out),
        )


def run_margin_drc(routed_pcb, outdir, add_mm=0.01):
    os.makedirs(outdir, exist_ok=True)
    stem = os.path.splitext(routed_pcb)[0]
    dst = os.path.join(outdir, "board")
    shutil.copyfile(routed_pcb, dst + ".kicad_pcb")
    if os.path.exists(stem + ".kicad_dru"):
        shutil.copyfile(stem + ".kicad_dru", dst + ".kicad_dru")
    pro_src = stem + ".kicad_pro"
    if not os.path.exists(pro_src):
        base_stem = stem[:-len(".routed")] if stem.endswith(".routed") else stem
        pro_src = base_stem + ".kicad_pro"
    with open(pro_src, encoding="utf-8") as f:
        pro = json.load(f)
    classes_before = []
    for c in pro.get("net_settings", {}).get("classes", []):
        if "clearance" in c:
            classes_before.append((c.get("name"), c["clearance"]))
            c["clearance"] = round(c["clearance"] + add_mm, 6)
    rules = pro.get("board", {}).get("design_settings", {}).get("rules", {})
    min_cl_before = rules.get("min_clearance", 0.0)
    rules["min_clearance"] = round(min_cl_before + add_mm, 6)
    with open(dst + ".kicad_pro", "w", encoding="utf-8") as f:
        json.dump(pro, f)
    rep = dst + ".drc.json"
    exit_code, d = run_drc_checked(
        [KICAD_CLI, "pcb", "drc", "--format", "json", "--severity-all", "-o", rep, dst + ".kicad_pcb"],
        rep,
    )
    types = {}
    clearance_rows = []
    for v in d.get("violations", []):
        types[v["type"]] = types.get(v["type"], 0) + 1
        if v["type"] == "clearance":
            clearance_rows.append(
                {
                    "desc": v["description"],
                    "items": [i["description"] for i in v.get("items", [])],
                    "pos": v["items"][0].get("pos") if v.get("items") else None,
                }
            )
    return {
        "classes_before": classes_before,
        "min_clearance_before": min_cl_before,
        "add_mm": add_mm,
        "exit": exit_code,
        "types": types,
        "clearance": clearance_rows,
    }


def run_t1_one(other_routed_pcb, stripped_pcb, outdir, nets, tag):
    import pcbnew

    d = os.path.join(outdir, tag)
    os.makedirs(d, exist_ok=True)
    board = pcbnew.LoadBoard(other_routed_pcb)
    net_set = set(nets)
    removed = 0
    for t in list(board.GetTracks()):
        if t.GetNetname() in net_set:
            board.Delete(t)
            removed += 1
    b = os.path.join(d, "board.kicad_pcb")
    pcbnew.SaveBoard(b, board)
    kr.copy_project_rules(stripped_pcb, b)
    dsn = os.path.join(d, "board.dsn")
    ses = os.path.join(d, "board.ses")
    rep = os.path.join(d, "report.json")
    kr.export_for_routing(b, dsn, keep_pours=False)
    nets_file = os.path.join(d, "nets.txt")
    with open(nets_file, "w", encoding="utf-8") as f:
        f.write("\n".join(nets) + "\n")
    cmd = (
        [HR_BIN, "--input", dsn, "--output", ses, "--report", rep]
        + kr.project_rules(stripped_pcb)
        + ["--only-nets", "@" + nets_file, "--explain-unrouted", "--large-pages"]
    )
    for stale in (ses, rep):
        if os.path.exists(stale):
            os.remove(stale)
    p = subprocess.run(cmd, capture_output=True, text=True)
    with open(os.path.join(d, "stderr.txt"), "w", encoding="utf-8") as f:
        f.write(p.stderr)
    if p.returncode not in (0, 2):
        raise RuntimeError(f"hyperroute T1 failed ({p.returncode}) for {nets}: {p.stderr[-400:]}")
    with open(rep, encoding="utf-8") as f:
        r = json.load(f)
    return {
        "nets": nets,
        "removed_items": removed,
        "exit": p.returncode,
        "connections": r.get("connections"),
        "routed": r.get("connections_routed"),
        "unrouted_nets": r.get("unrouted_nets"),
        "existing_violations": len(r.get("existing_violations", [])),
        "grid_um": r.get("grid_um"),
        "details": r.get("unrouted_details"),
        "notes": r.get("notes"),
        "seconds": r.get("seconds"),
    }


def audit_width_legality(cmp_result, other_dump, min_width_mm=0.1995):
    """For each connection A misses and B routes, check whether B's copper still joins the two
    pads after excluding sub-minimum-width tracks (< min_width_mm), as well as inspecting B's
    unconstrained shortest path."""
    audit = {
        "min_width_mm": min_width_mm,
        "total_missed_by_hr": 0,
        "routed_by_fr": 0,
        "requires_sub_min_width": 0,
        "has_legal_width_path": 0,
        "fr_path_has_sub_min_width": 0,
        "fr_path_all_legal_width": 0,
        "width_hist_all_tracks": {},
        "per_conn": [],
    }
    for net in other_dump["nets"].values():
        for t in net["tracks"]:
            w = f"{t['width']:.4f}"
            audit["width_hist_all_tracks"][w] = audit["width_hist_all_tracks"].get(w, 0) + 1
    for m in cmp_result["missed"]:
        if m["missed_by"] != 0:
            continue
        audit["total_missed_by_hr"] += 1
        if not m["other_routed"]:
            continue
        audit["routed_by_fr"] += 1
        nb = other_dump["nets"][m["net"]]
        bad_tracks = {f"t{k}" for k, t in enumerate(nb["tracks"]) if t["width"] < min_width_mm}
        legal_net = dict(nb, links=[[a, b] for a, b in nb.get("links", []) if a not in bad_tracks and b not in bad_tracks])
        has_legal = cr.joined(legal_net, m["i"], m["j"])
        if has_legal:
            audit["has_legal_width_path"] += 1
        else:
            audit["requires_sub_min_width"] += 1
        path = cr.copper_path(nb, m["i"], m["j"]) or []
        widths = [cr.item(nb, nm)["width"] for nm in path if nm[0] == "t"]
        sub = [w for w in widths if w < min_width_mm]
        if sub:
            audit["fr_path_has_sub_min_width"] += 1
        else:
            audit["fr_path_all_legal_width"] += 1
        audit["per_conn"].append(
            {
                "net": m["net"],
                "pad_a": m["pad_a"],
                "pad_b": m["pad_b"],
                "has_legal_width_path": has_legal,
                "min_w_mm": min(widths) if widths else None,
                "sub_min_segs": len(sub),
                "total_segs": len(widths),
                "vias": sum(1 for nm in path if nm[0] == "v"),
            }
        )
    return audit


def stage_legality():
    leg_dir = os.path.join(OUT_ROOT, "legality")
    os.makedirs(leg_dir, exist_ok=True)
    cmp_dir = os.path.join(OUT_ROOT, "compare")

    margin_summary = {}
    for b, r in [
        ("interf_u", "pcb-routing"),
        ("interf_u", "fastroute"),
        ("StickHub", "pcb-routing"),
        ("StickHub", "fastroute"),
        ("kit-dev-coldfire-xilinx_5213", "pcb-routing"),
        ("kit-dev-coldfire-xilinx_5213", "fastroute"),
        ("video", "fastroute"),
    ]:
        routed = os.path.join(OUT_ROOT, r, b, f"{b}.routed.kicad_pcb")
        if not os.path.exists(routed):
            continue
        print(f"[margin+10um] {b} / {r}", flush=True)
        res = run_margin_drc(routed, os.path.join(leg_dir, f"margin_{b}_{r}"), add_mm=0.01)
        margin_summary[f"{b}__{r}"] = res
        with open(os.path.join(leg_dir, f"margin_{b}_{r}.json"), "w", encoding="utf-8") as f:
            json.dump(res, f, indent=2)
        print(f"  types={res['types']} clearance_cnt={len(res['clearance'])}", flush=True)

    # T1 tests: for each board/router pair, find nets HyperRoute missed and the other router routed
    t1_all = {}
    for b, r in [
        ("interf_u", "pcb-routing"),
        ("interf_u", "fastroute"),
        ("StickHub", "pcb-routing"),
        ("StickHub", "fastroute"),
        ("kit-dev-coldfire-xilinx_5213", "pcb-routing"),
        ("kit-dev-coldfire-xilinx_5213", "fastroute"),
    ]:
        cmp_p = os.path.join(cmp_dir, f"{b}__hyperroute_vs_{r}.cmp.json")
        routed = os.path.join(OUT_ROOT, r, b, f"{b}.routed.kicad_pcb")
        stripped = os.path.join(OUT_ROOT, "hyperroute", b, f"{b}.kicad_pcb")
        if not (os.path.exists(cmp_p) and os.path.exists(routed) and os.path.exists(stripped)):
            continue
        with open(cmp_p, encoding="utf-8") as f:
            c = json.load(f)
        missed_nets = sorted({m["net"] for m in c["missed"] if m["missed_by"] == 0 and m["other_routed"]})
        print(f"[T1] {b} / {r}: {len(missed_nets)} nets -> {missed_nets}", flush=True)
        t1_out = os.path.join(leg_dir, f"t1_{b}_{r}")
        rows = []
        for idx, net in enumerate(missed_nets):
            res = run_t1_one(routed, stripped, t1_out, [net], f"net_{idx}")
            rows.append(res)
            print(
                f"  T1 {net}: {res['routed']}/{res['connections']} ex_v={res['existing_violations']} unr={res['unrouted_nets']}",
                flush=True,
            )
        together = None
        if len(missed_nets) > 1:
            together = run_t1_one(routed, stripped, t1_out, missed_nets, "together")
            print(
                f"  T1 TOGETHER: {together['routed']}/{together['connections']} ex_v={together['existing_violations']} unr={together['unrouted_nets']}",
                flush=True,
            )
        t1_all[f"{b}__{r}"] = {"single": rows, "together": together}
        with open(os.path.join(leg_dir, f"t1_{b}_{r}.json"), "w", encoding="utf-8") as f:
            json.dump(t1_all[f"{b}__{r}"], f, indent=2)

    # Video fastroute track-width audit on the 111 connections HyperRoute misses
    vid_cmp_p = os.path.join(cmp_dir, "video__hyperroute_vs_fastroute.cmp.json")
    vid_fr_dump_p = os.path.join(OUT_ROOT, "dumps", "video__fastroute.routes.json")
    if os.path.exists(vid_cmp_p) and os.path.exists(vid_fr_dump_p):
        with open(vid_cmp_p, encoding="utf-8") as f:
            vc = json.load(f)
        with open(vid_fr_dump_p, encoding="utf-8") as f:
            vfr = json.load(f)
        # video min_track_width = 0.20 mm
        audit = audit_width_legality(vc, vfr, min_width_mm=0.1995)
        with open(os.path.join(leg_dir, "video_fastroute_width_audit.json"), "w", encoding="utf-8") as f:
            json.dump(audit, f, indent=2)
        print(
            f"[video fastroute audit] missed={audit['total_missed_by_hr']} fr_routed={audit['routed_by_fr']} "
            f"requires_sub_min={audit['requires_sub_min_width']} has_legal={audit['has_legal_width_path']} "
            f"shortest_sub_min={audit['fr_path_has_sub_min_width']} hist={audit['width_hist_all_tracks']}",
            flush=True,
        )


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--stage", choices=("all", "route", "compare", "legality"), default="all")
    args = ap.parse_args()
    os.makedirs(OUT_ROOT, exist_ok=True)
    if args.stage in ("all", "route"):
        stage_route()
    if args.stage in ("all", "compare"):
        stage_compare()
    if args.stage in ("all", "legality"):
        stage_legality()


if __name__ == "__main__":
    main()
