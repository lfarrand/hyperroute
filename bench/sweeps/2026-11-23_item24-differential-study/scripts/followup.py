#!/usr/bin/env python3
"""Follow-up checks for Item 24:
1. Full summary of video cross-tab, video vias, pic_programmer phases, interf_u +10um details.
2. T1 with exact full-board --grid-um on coldfire (84.6667) and StickHub (71.4286).
3. +1 um (0.001 mm) margin DRC on pcb-routing/fastroute to separate pad (+10um) vs track (+1um) margins.
4. StickHub fastroute +1V8 track width check & video fastroute 0-margin clearance violation inspection.
5. Quick E-test (--reroute-nets on HyperRoute's own board) for interf_u (2 nets) and StickHub (+1V8 + +3.3V).
"""
import json
import os
import shutil
import subprocess
import sys

ROOT = "D:/hr-item24/study_out"
REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", "..", ".."))
if not os.path.isdir(os.path.join(REPO, "tools")):
    REPO = "D:/github/hyperroute"
HR_BIN = "D:/hr-stdmax/b_base/hyperroute.exe"
KICAD_CLI = "C:/Program Files/KiCad/10.0/bin/kicad-cli.exe"


def video_width_crosstab(router_report, width_audit):
    """Cross-tabulate HyperRoute `--explain-unrouted` pad causes (`unrouted_details[].explain`)
    against whether fastroute's copper has a legal-width path for each missed connection."""
    pad_cause = {}
    for det in router_report.get("unrouted_details", []):
        net = det["net"]
        for entry in det.get("explain") or []:
            cc = entry.get("conflict_cells", 0)
            rc = entry.get("reverse_cells", 0)
            blks = entry.get("blockers") or []
            if cc == 0 and rc == 0 and not blks:
                cls = "no_blocker"
            elif cc == 0 and rc > 0:
                cls = "reverse_only"
            else:
                cls = "copper_blocked"
            pad_cause[(net, entry["pad"])] = cls
    xtab = {}
    for pc in width_audit.get("per_conn", []):
        net = pc["net"]
        cause = pad_cause.get((net, pc["pad_a"])) or pad_cause.get((net, pc["pad_b"])) or "other"
        has_legal = pc.get("has_legal_width_path", pc.get("sub_min_segs", 0) == 0)
        wcat = "legal_>=0.20mm" if has_legal else "illegal_<0.20mm"
        xtab[(cause, wcat)] = xtab.get((cause, wcat), 0) + 1
    return xtab


def run_hyperroute_checked(cmd, stale_paths=()):
    """Remove any stale output files before invoking hyperroute, and reject error exits
    (allowing only 0 = routed and 2 = partial session; see include/kr/cli.hpp)."""
    for path in stale_paths:
        if os.path.exists(path):
            os.remove(path)
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode not in (0, 2):
        raise RuntimeError(f"hyperroute exited with {p.returncode}: {(p.stderr or p.stdout).strip()[-400:]}")
    return p


def main():
    sys.path.insert(0, os.path.join(REPO, "tools"))
    import kicad_roundtrip as kr  # noqa: E402
    import pcbnew  # noqa: E402

    print("=== 1. INTERF_U MARGIN +10um DETAILS ===")
    for r in ("pcb-routing", "fastroute"):
        d = json.load(open(f"{ROOT}/legality/margin_interf_u_{r}.json", encoding="utf-8"))
        pad_h = sum(1 for c in d["clearance"] if any("pad" in x.lower() for x in c["items"]))
        tv_h = len(d["clearance"]) - pad_h
        print(f"  interf_u / {r}: types={d['types']} pad={pad_h} track_via={tv_h}")
        for n in ("/DONE", "/MA10"):
            hits = [c for c in d["clearance"] if any(f"[{n}]" in it for it in c["items"])]
            print(f"    {n}: {len(hits)} hits -> {[(h['desc'], h['items']) for h in hits[:3]]}")

    print("\n=== 2. STICKHUB FASTROUTE +1V8 WIDTH CHECK ===")
    sh_fr = json.load(open(f"{ROOT}/dumps/StickHub__fastroute.routes.json", encoding="utf-8"))
    for nm in ("+1V8", "+3.3V", "/U5D-"):
        ws = sorted({round(t["width"], 4) for t in sh_fr["nets"][nm]["tracks"]})
        sub = [round(t["width"], 4) for t in sh_fr["nets"][nm]["tracks"] if t["width"] < 0.1495]
        print(f"  StickHub fastroute {nm:8s}: widths={ws} sub_0.15mm_segs={len(sub)}")
    sh_pm = json.load(open(f"{ROOT}/legality/margin_StickHub_pcb-routing.json", encoding="utf-8"))
    for c in sh_pm["clearance"]:
        if any("[+1V8]" in it for it in c["items"]):
            print(f"  StickHub pcb-routing +10um +1V8: {c['desc']} | {c['items']}")

    print("\n=== 3. VIDEO FASTROUTE AUDIT CROSS-TAB & VIAS ===")
    va = json.load(open(f"{ROOT}/legality/video_fastroute_width_audit.json", encoding="utf-8"))
    vhr = json.load(open(f"{ROOT}/hyperroute/video/roundtrip_result.json", encoding="utf-8"))
    vorig_drc = json.load(open(f"{ROOT}/fastroute/video/video.routed.drc.json", encoding="utf-8"))
    for v in vorig_drc.get("violations", []):
        if v["type"] == "clearance":
            print(f"  video fastroute 0-margin clearance: {v['description']} | {[i['description'] for i in v.get('items', [])]}")
    xtab = video_width_crosstab(vhr["router"], va)
    for k, v in sorted(xtab.items()):
        print(f"  {k[0]:16s} | {k[1]:16s}: {v}")
    vmd = open(f"{ROOT}/compare/video__hyperroute_vs_fastroute.md", encoding="utf-8").read()
    idx = vmd.find("## Vias by cause")
    print("\n".join(vmd[idx:].splitlines()[:22]))

    print("\n=== 4. PIC_PROGRAMMER PHASE PROFILE ===")
    pic = json.load(open(f"{ROOT}/hyperroute/pic_programmer/roundtrip_result.json", encoding="utf-8"))
    for ph in pic["router"].get("phases", []):
        print(f"  {ph['phase']:22s}: exp={ph.get('expansions', 0):9,d} searches={ph.get('searches', 0):5d} sec={ph.get('seconds', 0):.3f}")

    print("\n=== 5. T1 WITH EXACT FULL-BOARD --grid-um (COLDFIRE 84.6667, STICKHUB 71.4286) ===")

    def run_t1_grid(other_routed_pcb, stripped_pcb, outdir, nets, grid_um, tag):
        d = os.path.join(outdir, tag)
        os.makedirs(d, exist_ok=True)
        board = pcbnew.LoadBoard(other_routed_pcb)
        net_set = set(nets)
        for t in list(board.GetTracks()):
            if t.GetNetname() in net_set:
                board.Delete(t)
        b = os.path.join(d, "board.kicad_pcb")
        pcbnew.SaveBoard(b, board)
        kr.copy_project_rules(stripped_pcb, b)
        dsn = os.path.join(d, "board.dsn")
        ses = os.path.join(d, "board.ses")
        rep = os.path.join(d, "report.json")
        kr.export_for_routing(b, dsn, keep_pours=False)
        nf = os.path.join(d, "nets.txt")
        open(nf, "w", encoding="utf-8").write("\n".join(nets) + "\n")
        cmd = (
            [HR_BIN, "--input", dsn, "--output", ses, "--report", rep, "--grid-um", str(grid_um)]
            + kr.project_rules(stripped_pcb)
            + ["--only-nets", "@" + nf, "--explain-unrouted", "--large-pages"]
        )
        run_hyperroute_checked(cmd, stale_paths=(ses, rep))
        r = json.load(open(rep, encoding="utf-8"))
        return {
            "nets": nets,
            "grid_um": r.get("grid_um"),
            "routed": r.get("connections_routed"),
            "connections": r.get("connections"),
            "unrouted_nets": r.get("unrouted_nets"),
            "existing_violations": len(r.get("existing_violations", [])),
            "details": r.get("unrouted_details"),
        }

    t1g_out = {}
    for b, r, gum in [
        ("StickHub", "pcb-routing", 71.4286),
        ("StickHub", "fastroute", 71.4286),
        ("kit-dev-coldfire-xilinx_5213", "pcb-routing", 84.6667),
        ("kit-dev-coldfire-xilinx_5213", "fastroute", 84.6667),
    ]:
        cmp_d = json.load(open(f"{ROOT}/compare/{b}__hyperroute_vs_{r}.cmp.json", encoding="utf-8"))
        missed = sorted({m["net"] for m in cmp_d["missed"] if m["missed_by"] == 0 and m["other_routed"]})
        routed = f"{ROOT}/{r}/{b}/{b}.routed.kicad_pcb"
        stripped = f"{ROOT}/hyperroute/{b}/{b}.kicad_pcb"
        tdir = f"{ROOT}/legality/t1grid_{b}_{r}"
        print(f"--- T1 fixed-grid {b} / {r} (grid={gum}um, {len(missed)} nets) ---")
        rows = []
        for idx, net in enumerate(missed):
            res = run_t1_grid(routed, stripped, tdir, [net], gum, f"net_{idx}")
            rows.append(res)
            det = [(x.get("net"), x.get("missing"), x.get("reasons")) for x in (res.get("details") or [])]
            print(f"  {net:16s}: {res['routed']}/{res['connections']} ex_v={res['existing_violations']} unr={res['unrouted_nets']} det={det[:1]}")
        tog = None
        if len(missed) > 1:
            tog = run_t1_grid(routed, stripped, tdir, missed, gum, "together")
            print(f"  TOGETHER        : {tog['routed']}/{tog['connections']} ex_v={tog['existing_violations']} unr={tog['unrouted_nets']}")
        t1g_out[f"{b}__{r}"] = {"single": rows, "together": tog}
    json.dump(t1g_out, open(f"{ROOT}/legality/t1_fixed_grid.json", "w", encoding="utf-8"), indent=2)

    print("\n=== 6. E-TESTS (--reroute-nets ON HYPERROUTE'S OWN BOARD, main e5ae357) ===")

    def run_e(board_name, nets, tag):
        d = f"{ROOT}/legality/etest_{board_name}_{tag}"
        os.makedirs(d, exist_ok=True)
        routed = f"{ROOT}/hyperroute/{board_name}/{board_name}.routed.kicad_pcb"
        stripped = f"{ROOT}/hyperroute/{board_name}/{board_name}.kicad_pcb"
        dsn = os.path.join(d, "board.dsn")
        ses = os.path.join(d, "board.ses")
        rep = os.path.join(d, "report.json")
        kr.export_for_routing(routed, dsn, keep_pours=False)
        nf = os.path.join(d, "nets.txt")
        open(nf, "w", encoding="utf-8").write("\n".join(nets) + "\n")
        cmd = (
            [HR_BIN, "--input", dsn, "--output", ses, "--report", rep]
            + kr.project_rules(stripped)
            + ["--reroute-nets", "@" + nf, "--explain-unrouted", "--large-pages"]
        )
        run_hyperroute_checked(cmd, stale_paths=(ses, rep))
        r = json.load(open(rep, encoding="utf-8"))
        routed_out = os.path.join(d, "rerouted.kicad_pcb")
        kr.import_ses(routed, ses, routed_out)
        kr.copy_project_rules(stripped, routed_out)
        unconn = kr.unconnected_count(routed_out)
        drc_res = kr.drc(routed_out, os.path.join(d, "rerouted.drc.json"))
        base_drc = json.load(open(f"{ROOT}/hyperroute/{board_name}/roundtrip_result.json", encoding="utf-8"))["unrouted_baseline"]
        new_v = kr.new_violations(drc_res, base_drc)
        out = {
            "board": board_name,
            "tag": tag,
            "reroute_nets": nets,
            "router_routed": f"{r.get('connections_routed')}/{r.get('connections')}",
            "unrouted_nets": r.get("unrouted_nets"),
            "kicad_unconnected": unconn,
            "new_drc": len(new_v),
            "expansions": r.get("expansions"),
            "seconds": r.get("seconds"),
        }
        print(f"  E {board_name} [{tag}] ({len(nets)} nets): router={out['router_routed']} kicad_unconn={unconn} new_drc={len(new_v)} unr={out['unrouted_nets']} exp={out['expansions']} s={out['seconds']:.2f}")
        return out

    e_results = [
        run_e("StickHub", ["+1V8", "+3.3V"], "plus3v3"),
        run_e("StickHub", ["+1V8", "+3.3V", "/U1D+", "/U1D-", "+5V"], "corner5"),
        run_e("interf_u", ["/MA10", "/OE-", "GND", "/MA0"], "ma10_blockers"),
        run_e("interf_u", ["/DONE", "/SEL_LPT", "/PC-A2"], "done_blockers"),
        run_e("interf_u", ["/MA10", "/OE-", "/MA0", "/WR-", "/CS1-", "/DONE", "/SEL_LPT", "/PC-A2", "/PC-AEN", "/PC-A0", "/PC-A1", "/D1"], "both_12nets"),
    ]
    json.dump(e_results, open(f"{ROOT}/legality/e_tests.json", "w", encoding="utf-8"), indent=2)


if __name__ == "__main__":
    main()
