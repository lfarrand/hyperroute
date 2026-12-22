#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Replay historical KRT connection losses by physical pad against item 127 (Plan item 183).

Reads only tracked repository inputs:
- Corpus boards under `bench/corpus/krt/*.kicad_pcb` (via `tools/kicad_noswig.py`)
- Archived PR #100, PR #104, and PR #98 evidence under
  `bench/sweeps/2026-12-13_unmerged-branches/files/` and
  `bench/sweeps/2026-11-23_krt-drc-reproduction/`
- Benchmark history records under `bench/history/krt-boards/`
- Current item 127 open-connection ledger under `bench/sweeps/2026-12-19_item127-pad-access/`

Usage:
  python3 bench/sweeps/2026-12-20_item183-krt-pad-losses/trace_losses.py --write
  python3 bench/sweeps/2026-12-20_item183-krt-pad-losses/trace_losses.py --check
"""
import argparse
from collections import Counter, defaultdict
import csv
import hashlib
import io
import json
from pathlib import Path
import sys
import zipfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[2]
TOOLS = REPO / "tools"
if str(TOOLS) not in sys.path:
    sys.path.insert(0, str(TOOLS))

import connectivity_diff as cd  # noqa: E402
import kicad_noswig as kn  # noqa: E402

SCHEMA_VERSION = 1
CSV_FIELDS = [
    "loss_id",
    "pr",
    "board",
    "net",
    "pad",
    "pad_uuid",
    "x_mm",
    "y_mm",
    "layers",
    "historical_event",
    "disposition",
    "disposition_reason",
    "item127_edge",
    "item127_cause",
    "item127_access",
    "item127_blockers",
    "first_changed_settlement",
    "rule_retained",
    "notes",
]


def _sha256(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def _load_board_pads(repo, board_name):
    pcb_path = repo / "bench/corpus/krt" / f"{board_name}.kicad_pcb"
    brd = kn.parse_board(pcb_path.read_text(encoding="utf-8", errors="replace"))
    by_uuid = {}
    by_ref_pin = defaultdict(list)
    by_net = defaultdict(list)
    for fp in brd["footprints"]:
        ref = fp["ref"]
        for p in fp["pads"]:
            rec = {
                "ref": ref,
                "pin": str(p["number"]),
                "ref_pin": f"{ref}-{p['number']}",
                "x_mm": round(p["pos_nm"][0] / 1e6, 4),
                "y_mm": round(p["pos_nm"][1] / 1e6, 4),
                "net": str(p["net"]),
                "uuid": str(p.get("uuid") or ""),
                "layers": sorted(str(l) for l in (p.get("layers") or ())),
            }
            if rec["uuid"]:
                by_uuid[rec["uuid"]] = rec
            by_ref_pin[rec["ref_pin"]].append(rec)
            by_net[rec["net"]].append(rec)
    return {
        "pcb_sha256": _sha256(pcb_path),
        "by_uuid": by_uuid,
        "by_ref_pin": by_ref_pin,
        "by_net": by_net,
    }


def _load_krt_record(repo, prefix):
    path = next((repo / "bench/history/krt-boards").glob(f"{prefix}_*.json"))
    data = json.loads(path.read_text(encoding="utf-8"))
    by_board = {row["board"]: row for row in data["routers"]["hyperroute"]}
    return path.name, data.get("commit", ""), by_board


def _load_item127(repo):
    base = repo / "bench/sweeps/2026-12-19_item127-pad-access"
    with open(base / "ledger.csv", encoding="utf-8", newline="") as f:
        ledger_rows = list(csv.DictReader(f))
    with open(base / "interference.csv", encoding="utf-8", newline="") as f:
        inter_by_edge = {(r["board"], r["edge"]): r for r in csv.DictReader(f)}
    with open(base / "boards.csv", encoding="utf-8", newline="") as f:
        boards_127 = {r["board"]: r for r in csv.DictReader(f)}
    with open(base / "opposite.csv", encoding="utf-8", newline="") as f:
        opposite_127 = list(csv.DictReader(f))
    return ledger_rows, inter_by_edge, boards_127, opposite_127


def _fmt_pad_coords(rec):
    if not rec:
        return ("", "", "", "")
    return (
        rec["uuid"],
        f"{rec['x_mm']:.4f}",
        f"{rec['y_mm']:.4f}",
        "|".join(rec["layers"]),
    )


def _fmt_blockers(blockers_dict):
    if not blockers_dict:
        return ""
    return "; ".join(f"{k}:{v}" for k, v in sorted(blockers_dict.items()))


def _resolve_unique_pad(pad_db, ref_pin, net):
    matches = [p for p in pad_db["by_ref_pin"].get(ref_pin, ()) if p["net"] == net]
    if len(matches) == 1:
        return matches[0]
    if len(pad_db["by_ref_pin"].get(ref_pin, ())) == 1:
        return pad_db["by_ref_pin"][ref_pin][0]
    return None


def build_ledger(repo=REPO):
    """Build the complete Item 183 historical KRT pad-level disposition ledger."""
    repo = Path(repo)
    ub = repo / "bench/sweeps/2026-12-13_unmerged-branches/files"
    ledger_rows, inter_by_edge, boards_127, opposite_127 = _load_item127(repo)

    krt_0001_name, krt_0001_sha, krt_0001 = _load_krt_record(repo, "0001")
    krt_0002_name, krt_0002_sha, krt_0002 = _load_krt_record(repo, "0002")
    krt_0003_name, krt_0003_sha, krt_0003 = _load_krt_record(repo, "0003")
    krt_0004_name, krt_0004_sha, krt_0004 = _load_krt_record(repo, "0004")
    krt_0005_name, krt_0005_sha, krt_0005 = _load_krt_record(repo, "0005")
    krt_0006_name, krt_0006_sha, krt_0006 = _load_krt_record(repo, "0006")
    krt_0027_name, krt_0027_sha, krt_0027 = _load_krt_record(repo, "0027")

    pad_dbs = {
        b: _load_board_pads(repo, b)
        for b in ("orangecrab_ext_pll", "esp_prog", "watchy", "ulx3s", "rp2350_fpga_eensy_prePlane")
    }

    entries = []

    # ------------------------------------------------------------------
    # 1. PR #100 (15674e8a): OrangeCrab 10 net losses (33 gross splits)
    # ------------------------------------------------------------------
    oc_zip = ub / "bench/sweeps/2026-11-23_glasgow-fid8/pc-qualification-815c83b.zip"
    with zipfile.ZipFile(oc_zip) as zf:
        oc_ep = json.loads(zf.read("pc-qualification-815c83b/orangecrab-endpoints.json"))
    oc_pass3 = json.loads((ub / "receipts/pass3-d1pad4/pass3-d1pad4-summary.json").read_text(encoding="utf-8"))
    oc_attr = json.loads(
        (ub / "bench/sweeps/2026-11-23_glasgow-fid8/orangecrab-attribution/attribution-data.json").read_text(
            encoding="utf-8"
        )
    )
    oc_per_net = {item["net"]: item for item in oc_ep["per_net"]}
    oc_pad_db = pad_dbs["orangecrab_ext_pll"]
    oc_first_div = (
        "static build (+373 kStaticNear cells from 6x375um fiducial floors) -> "
        "negotiate 3 Net-(D1-Pad4) via refused at FID1 (350.258um < 385um) -> "
        "stall stop at negotiate 14 instead of 19"
    )

    for net, comp in sorted(oc_ep["changed_physical_pad_components"].items()):
        pn = oc_per_net[net]
        before_groups = [[uid for _, uid in grp] for grp in comp["control"]]
        after_groups = [[uid for _, uid in grp] for grp in comp["candidate"]]
        splits = cd.extract_historical_pad_splits(
            before_groups,
            after_groups,
            pad_metadata=oc_pad_db["by_uuid"],
            preferred_detached=pn.get("newly_missing") or (),
        )
        for sp in splits:
            det_uid = sp["detached_pad_ids"][0]
            det_pad = oc_pad_db["by_uuid"][det_uid]
            _ = cd.physical_pad_key(
                det_pad["ref"], det_pad["pin"], det_pad["x_mm"], det_pad["y_mm"], det_pad["net"]
            )
            res = cd.classify_historical_pad_loss(
                "orangecrab_ext_pll",
                net,
                current_open_rows=ledger_rows,
                historical_pads=sp["detached_labels"],
                baseline_group_pads=sp["baseline_group_labels"],
                interference_by_edge=inter_by_edge,
            )
            uid_s, x_s, y_s, lay_s = _fmt_pad_coords(det_pad)
            net_delta = int(pn["delta"])
            event_desc = (
                f"PR #100 split ({det_pad['ref_pin']} from {len(sp['baseline_group_labels'])}-pad group; "
                f"net open delta {net_delta:+d})"
            )
            note = (
                "Intra-net split on net with overall -1 open gain in #100."
                if net_delta < 0
                else (
                    "Net open count rose from 18 to 22 later, but detached pad C59-1 rejoined the connected group."
                    if net == "P1.1V"
                    else (
                        "Pre-existing open RN10-7 stayed open while #100-lost J2-6<->U9-7 reconnected."
                        if net == "/sheetIO/A1"
                        else ""
                    )
                )
            )
            entries.append({
                "loss_id": f"pr100-orangecrab-{len(entries) + 1:02d}",
                "pr": "#100",
                "board": "orangecrab_ext_pll",
                "net": net,
                "pad": det_pad["ref_pin"],
                "pad_uuid": uid_s,
                "x_mm": x_s,
                "y_mm": y_s,
                "layers": lay_s,
                "historical_event": event_desc,
                "disposition": res["disposition"],
                "disposition_reason": res["reason"],
                "item127_edge": "|".join(res["matched_edges"]),
                "item127_cause": "|".join(res["item127_causes"]),
                "item127_access": "|".join(res["item127_access"]),
                "item127_blockers": _fmt_blockers(res["blockers"]),
                "first_changed_settlement": oc_first_div,
                "rule_retained": "local pad clearance 375um on FID1..FID6",
                "notes": note,
            })

    # ------------------------------------------------------------------
    # 2. PR #104 (4b6d8c1a): 4 net losses on esp_prog (-1), watchy (-2), ulx3s (-1)
    # ------------------------------------------------------------------
    esp_pad = _resolve_unique_pad(pad_dbs["esp_prog"], "U2-2", "Net-(C1-Pad1)")
    esp_res = cd.classify_historical_pad_loss(
        "esp_prog",
        "Net-(C1-Pad1)",
        current_open_rows=ledger_rows,
        historical_pads=["U2-2"],
        interference_by_edge=inter_by_edge,
    )
    uid_s, x_s, y_s, lay_s = _fmt_pad_coords(esp_pad)
    entries.append({
        "loss_id": "pr104-esp_prog-01",
        "pr": "#104",
        "board": "esp_prog",
        "net": "Net-(C1-Pad1)",
        "pad": "U2-2",
        "pad_uuid": uid_s,
        "x_mm": x_s,
        "y_mm": y_s,
        "layers": lay_s,
        "historical_event": "PR #104 esp_prog 46/46 -> 45/46 (-1): Case 1b pad enclosed in <no net> F.Cu fp_poly",
        "disposition": esp_res["disposition"],
        "disposition_reason": esp_res["reason"],
        "item127_edge": "|".join(esp_res["matched_edges"]),
        "item127_cause": "|".join(esp_res["item127_causes"]),
        "item127_access": "|".join(esp_res["item127_access"]),
        "item127_blockers": _fmt_blockers(esp_res["blockers"]),
        "first_changed_settlement": "static build: footprint U2 F.Cu copper graphic 977551d5 encloses pad U2-2",
        "rule_retained": "footprint copper graphic obstacle (Case 1b, 0 new DRC)",
        "notes": "Structural footprint DRC conflict present on unrouted board; cannot route without DRC error.",
    })

    for idx_w, (w_net, w_pad, w_poly) in enumerate(
        [
            ("Net-(AE1-FEED)", "AE1-1", "843e22ef-d095-4b83-a60d-d1593958c352"),
            ("GND", "AE1-2", "a1acf0ac-9b9b-4103-aa0f-4719ff0f9f80"),
        ],
        start=1,
    ):
        pad_rec = _resolve_unique_pad(pad_dbs["watchy"], w_pad, w_net)
        w_res = cd.classify_historical_pad_loss(
            "watchy",
            w_net,
            current_open_rows=ledger_rows,
            historical_pads=[w_pad],
            interference_by_edge=inter_by_edge,
        )
        uid_s, x_s, y_s, lay_s = _fmt_pad_coords(pad_rec)
        entries.append({
            "loss_id": f"pr104-watchy-{idx_w:02d}",
            "pr": "#104",
            "board": "watchy",
            "net": w_net,
            "pad": w_pad,
            "pad_uuid": uid_s,
            "x_mm": x_s,
            "y_mm": y_s,
            "layers": lay_s,
            "historical_event": f"PR #104 watchy 159/192 -> 157/192 (-2): Case 1b pad {w_pad} enclosed in <no net> F.Cu fp_poly",
            "disposition": w_res["disposition"],
            "disposition_reason": w_res["reason"],
            "item127_edge": "|".join(w_res["matched_edges"]),
            "item127_cause": "|".join(w_res["item127_causes"]),
            "item127_access": "|".join(w_res["item127_access"]),
            "item127_blockers": _fmt_blockers(w_res["blockers"]),
            "first_changed_settlement": f"static build: footprint AE1 F.Cu copper graphic {w_poly} encloses pad {w_pad}",
            "rule_retained": "footprint copper graphic obstacle (Case 1b, 0 new DRC)",
            "notes": "Structural footprint DRC conflict present on unrouted board; cannot route without DRC error.",
        })

    r453 = json.loads((ub / "reports/45351018933/routes.json").read_text(encoding="utf-8"))
    ulx_rows_453 = {r["name"]: r for r in r453["ulx3s"]["rows"]}
    ulx_base_unr = set(ulx_rows_453["base"]["unrouted_nets"])
    ulx_comb_unr = set(ulx_rows_453["combined-ce25e6b"]["unrouted_nets"])
    ulx_newly_unr = sorted(ulx_comb_unr - ulx_base_unr)
    ulx_newly_complete = sorted(ulx_base_unr - ulx_comb_unr)
    ulx_shared_unr = sorted(ulx_base_unr & ulx_comb_unr)
    ulx_pad_db = pad_dbs["ulx3s"]

    opp_ant = [r for r in opposite_127 if r.get("board") == "ulx3s" and r.get("net") == "/usb/ANT_433MHz"]

    for idx_u, u_net in enumerate(ulx_newly_unr, start=1):
        net_pads = ulx_pad_db["by_net"][u_net]
        assert len(net_pads) == 2, f"Expected 2-pad net on ulx3s PR #104, got {u_net}: {len(net_pads)}"
        pair_labels = sorted(p["ref_pin"] for p in net_pads)
        u_res = cd.classify_historical_pad_loss(
            "ulx3s",
            u_net,
            current_open_rows=ledger_rows,
            historical_pads=pair_labels,
            baseline_group_pads=pair_labels,
            interference_by_edge=inter_by_edge,
        )
        rep_label = u_res["matched_pads"][0] if u_res["matched_pads"] else pair_labels[0]
        rep_rec = _resolve_unique_pad(ulx_pad_db, rep_label, u_net)
        uid_s, x_s, y_s, lay_s = _fmt_pad_coords(rep_rec)
        extra_note = ""
        if u_net == "/usb/ANT_433MHz" and opp_ant:
            extra_note = (
                "AE1-1 samples clear; opposite pad U1-G1 blocked 15/64 by CLK_25MHz in item 127 opposite.csv. "
                "Also listed in PR #98."
            )
        elif u_net == "FTDI_TXD":
            extra_note = "Blocked 13/30 by FTDI_nDTR in item 127. Also listed in PR #98."
        entries.append({
            "loss_id": f"pr104-ulx3s-{idx_u:02d}",
            "pr": "#104",
            "board": "ulx3s",
            "net": u_net,
            "pad": rep_label,
            "pad_uuid": uid_s,
            "x_mm": x_s,
            "y_mm": y_s,
            "layers": lay_s,
            "historical_event": (
                f"PR #104 ulx3s 609/827 -> 608/827 (-1 net: 5 newly unrouted 2-pad nets vs 4 newly complete); "
                f"pair {pair_labels[0]}<->{pair_labels[1]}"
            ),
            "disposition": u_res["disposition"],
            "disposition_reason": u_res["reason"],
            "item127_edge": "|".join(u_res["matched_edges"]),
            "item127_cause": "|".join(u_res["item127_causes"]),
            "item127_access": "|".join(u_res["item127_access"]),
            "item127_blockers": _fmt_blockers(u_res["blockers"]),
            "first_changed_settlement": "RP1-RP3 copper/mask obstacles shifted ulx3s negotiation and repair; per-pass trace not archived for #104",
            "rule_retained": "footprint copper and solder-mask obstacles (RP1-RP3, 0 new DRC)",
            "notes": extra_note,
        })

    unm_u = cd.classify_historical_pad_loss(
        "ulx3s",
        "<140 already-incomplete nets>",
        current_open_rows=ledger_rows,
        historical_pads=None,
        unmatchable_reason="pr104_routes_json_omits_per_net_pad_groups_for_shared_unrouted_nets",
    )
    entries.append({
        "loss_id": "pr104-ulx3s-residual",
        "pr": "#104",
        "board": "ulx3s",
        "net": "<140 shared unrouted nets>",
        "pad": "",
        "pad_uuid": "",
        "x_mm": "",
        "y_mm": "",
        "layers": "",
        "historical_event": (
            f"PR #104 ulx3s: {len(ulx_shared_unr)} nets remained in unrouted_nets before and after; "
            f"5 newly unrouted minus 4 newly complete already equals net -1"
        ),
        "disposition": unm_u["disposition"],
        "disposition_reason": unm_u["reason"],
        "item127_edge": "",
        "item127_cause": "",
        "item127_access": "",
        "item127_blockers": "",
        "first_changed_settlement": "unobserved: #104 ulx3s .ses (000c4e9beb2a...) is not stored in repository",
        "rule_retained": "footprint copper and solder-mask obstacles (RP1-RP3, 0 new DRC)",
        "notes": "Balanced intra-set pad swaps among the 140 already-incomplete nets cannot be resolved without the archived #104 SES.",
    })

    # ------------------------------------------------------------------
    # 3. PR #98 (cf53e5e5): explicit DSN pad deduplication & settlement order
    # ------------------------------------------------------------------
    pr98_per_net = json.loads(
        (ub / "bench/sweeps/2026-11-23_pr98-ulx3s-connectivity/per-net.json").read_text(encoding="utf-8")
    )
    pr98_ord = json.loads(
        (ub / "bench/sweeps/2026-11-23_pr98-ulx3s-connectivity/ordering.json").read_text(encoding="utf-8")
    )
    pr98_cbs = json.loads(
        (ub / "bench/sweeps/2026-11-23_pr98-ulx3s-connectivity/cross-board-screen.json").read_text(encoding="utf-8")
    )

    pr98_settlement = (
        "settle_conflicts victim index 25: BTN_L rank dropped 3 -> 2 (tying SD_D1 with 1 conflict), "
        "evicting BTN_L instead of SD_D1; diverged on BTN_L, SD_D1, +3V3"
    )
    idx_98 = 0
    for item in pr98_per_net["detail"]:
        if int(item["delta"]) <= 0:
            continue
        idx_98 += 1
        u_net = item["net"]
        w_text = item["witness"][0]
        w_pad = w_text.split(":")[-1].strip()
        pad_rec = _resolve_unique_pad(ulx_pad_db, w_pad, u_net)
        u_res = cd.classify_historical_pad_loss(
            "ulx3s",
            u_net,
            current_open_rows=ledger_rows,
            historical_pads=[w_pad],
            baseline_group_pads=item["pads"],
            interference_by_edge=inter_by_edge,
        )
        uid_s, x_s, y_s, lay_s = _fmt_pad_coords(pad_rec)
        first_stage = pr98_ord["per_net"][u_net]["first_reader_geometry_change"]
        note = (
            f"First geometry divergence on this net occurred in {first_stage}. "
            "Pre-#104 loss (-4 net); post-#104 #98 net delta on ulx3s was 0 (608->608)."
        )
        if u_net == "/usb/ANT_433MHz" and opp_ant:
            note += " Opposite pad U1-G1 blocked 15/64 by CLK_25MHz."
        entries.append({
            "loss_id": f"pr98-ulx3s-{idx_98:02d}",
            "pr": "#98",
            "board": "ulx3s",
            "net": u_net,
            "pad": w_pad,
            "pad_uuid": uid_s,
            "x_mm": x_s,
            "y_mm": y_s,
            "layers": lay_s,
            "historical_event": f"PR #98 ulx3s pre-#104 609/827 -> 605/827 (-4 net: 5 lost, 1 gained FTDI_nDTR); witness {w_pad}",
            "disposition": u_res["disposition"],
            "disposition_reason": u_res["reason"],
            "item127_edge": "|".join(u_res["matched_edges"]),
            "item127_cause": "|".join(u_res["item127_causes"]),
            "item127_access": "|".join(u_res["item127_access"]),
            "item127_blockers": _fmt_blockers(u_res["blockers"]),
            "first_changed_settlement": f"{pr98_settlement}; reached {u_net} in {first_stage}",
            "rule_retained": "unique physical pad membership per net (PR #98 + item 183 repeated-token fix)",
            "notes": note,
        })

    rp_gc = pr98_cbs["boards"]["rp2350_fpga_eensy_prePlane"]["comparisons"]["reader_vs_main"]["gap_changes"]
    rp_pad_db = pad_dbs["rp2350_fpga_eensy_prePlane"]
    idx_rp = 0
    for r_net, info in sorted(rp_gc.items()):
        if int(info["delta"]) <= 0:
            continue
        idx_rp += 1
        net_pads = rp_pad_db["by_net"][r_net]
        cur_open = [r for r in ledger_rows if r["board"] == "rp2350_fpga_eensy_prePlane" and r["net"] == r_net]
        if not cur_open:
            r_res = cd.classify_historical_pad_loss(
                "rp2350_fpga_eensy_prePlane",
                r_net,
                current_open_rows=ledger_rows,
                historical_pads=[p["ref_pin"] for p in net_pads],
                interference_by_edge=inter_by_edge,
            )
            rep_rec = net_pads[0]
            uid_s, x_s, y_s, lay_s = _fmt_pad_coords(rep_rec)
            pad_col = "|".join(sorted({p["ref_pin"] for p in net_pads}))
            note = f"Net has {len(net_pads)} physical pads (including distinct shared-number pads); all connected in item 127."
        else:
            r_res = cd.classify_historical_pad_loss(
                "rp2350_fpga_eensy_prePlane",
                r_net,
                current_open_rows=ledger_rows,
                historical_pads=None,
                unmatchable_reason="pr98_cross_board_screen_omits_rp2350_pad_level_witness",
            )
            uid_s, x_s, y_s, lay_s = ("", "", "", "")
            pad_col = ""
            open_desc = ", ".join(f"edge {r['edge']} ({r['pad']})" for r in cur_open)
            note = (
                f"Net has {len(net_pads)} physical pads (U2-G6 and two distinct SW1-1 pads); "
                f"item 127 reports {open_desc} open, but cross-board-screen.json recorded net count 0->1 only."
            )
        entries.append({
            "loss_id": f"pr98-rp2350-{idx_rp:02d}",
            "pr": "#98",
            "board": "rp2350_fpga_eensy_prePlane",
            "net": r_net,
            "pad": pad_col,
            "pad_uuid": uid_s,
            "x_mm": x_s,
            "y_mm": y_s,
            "layers": lay_s,
            "historical_event": f"PR #98 rp2350 139/227 -> 140/227 (+1 net): {r_net} opens {info['from']} -> {info['to']}",
            "disposition": r_res["disposition"],
            "disposition_reason": r_res["reason"],
            "item127_edge": "|".join(r_res["matched_edges"]),
            "item127_cause": "|".join(r_res["item127_causes"]),
            "item127_access": "|".join(r_res["item127_access"]),
            "item127_blockers": _fmt_blockers(r_res["blockers"]),
            "first_changed_settlement": "explicit pad deduplication removed 30 duplicate memberships on rp2350 (+56.36% expansions)",
            "rule_retained": "unique physical pad membership per net (PR #98 + item 183 repeated-token fix)",
            "notes": note,
        })

    overall_counts = Counter(e["disposition"] for e in entries)
    by_pr = defaultdict(Counter)
    by_pr_board = defaultdict(Counter)
    for e in entries:
        by_pr[e["pr"]][e["disposition"]] += 1
        by_pr_board[f"{e['pr']}::{e['board']}"][e["disposition"]] += 1

    priority_experiments = {
        "clean_branch_priority_a09a4026": {
            "branch": "experiment/pr98-settlement-priority",
            "commit": "a09a4026ddf13147ca71bebc9c0b0d7019d7cd06",
            "change": "Replaced states_[n].connections with clean routed branch count (conn_conflicts(n, branch) == 0) in src/router_endgame.cpp",
            "archived_files": [
                "bench/sweeps/2026-12-13_unmerged-branches/files/diagnostics/settlement-pr98/README.md",
                "bench/sweeps/2026-12-13_unmerged-branches/files/diagnostics/settlement-pr98/capture.py",
                "bench/sweeps/2026-12-13_unmerged-branches/files/diagnostics/settlement-pr98/compare.py",
            ],
            "status": "archived unmerged with no qualifying 29-board pass record",
            "decision": "do_not_propose_new_priority_heuristic",
        },
        "installed_step_tie_break_823bb9b9": {
            "branch": "evidence/pr98-copper-tie-candidate",
            "commit": "823bb9b9cb2d9576b0e9226e4ed28a73bccdd075",
            "change": "Broke exact connection-count and conflict-count ties by removing the route with fewer grid steps in src/router_endgame.cpp",
            "run_id": pr98_cbs["run"],
            "outcome": "Recovered ulx3s (605 -> 609/827) but regressed required CI board interf_u (198/200 -> 197/200) and added +19,524 expansions on rp2350.",
            "decision": "rejected",
        },
        "item183_decision": (
            "Do not change endgame priority heuristics. Enforce per-net physical pad deduplication in "
            "src/dsn_reader.cpp so repeated DSN pad tokens cannot inflate connection counts or perturb "
            "settle_conflicts(), while keeping distinct physical pads that share a printed pin number separate."
        ),
    }

    return {
        "schema_version": SCHEMA_VERSION,
        "item": 183,
        "date": "2026-12-20",
        "provenance": {
            "krt_history_records": {
                "0001_baseline": {"file": krt_0001_name, "commit": krt_0001_sha},
                "0002_pr98_pre104": {"file": krt_0002_name, "commit": krt_0002_sha},
                "0003_pr100": {"file": krt_0003_name, "commit": krt_0003_sha},
                "0004_pr103": {"file": krt_0004_name, "commit": krt_0004_sha},
                "0005_pr104": {"file": krt_0005_name, "commit": krt_0005_sha},
                "0006_pr98_post104": {"file": krt_0006_name, "commit": krt_0006_sha},
                "0027_current": {"file": krt_0027_name, "commit": krt_0027_sha},
            },
            "corpus_pcb_sha256": {b: db["pcb_sha256"] for b, db in sorted(pad_dbs.items())},
            "item127_boards": {
                b: {
                    "open": int(boards_127[b]["open"]),
                    "walled": int(boards_127[b]["walled"]),
                    "other": int(boards_127[b]["other"]),
                    "krt0027_routed": krt_0027[b]["routed"],
                    "krt0027_connections": krt_0027[b]["connections"],
                    "krt0027_new_drc": krt_0027[b]["new_violations"],
                }
                for b in sorted(pad_dbs)
            },
            "orangecrab_pass3_verdict": oc_pass3.get("verdict"),
            "orangecrab_fid1_copper_gap_um": oc_pass3.get("min_new_rejection_fid1_copper_gap_um"),
            "orangecrab_static_near_delta": oc_attr["static_grid_divergence"]["net_new_kStaticNear_cells"],
            "pr104_ulx3s_newly_unrouted": ulx_newly_unr,
            "pr104_ulx3s_newly_complete": ulx_newly_complete,
            "pr104_ulx3s_shared_unrouted_count": len(ulx_shared_unr),
        },
        "summary": {
            "total_records": len(entries),
            "by_disposition": {k: int(overall_counts.get(k, 0)) for k in cd.HISTORICAL_DISPOSITIONS},
            "by_pr": {
                pr: {k: int(cnt.get(k, 0)) for k in cd.HISTORICAL_DISPOSITIONS}
                for pr, cnt in sorted(by_pr.items())
            },
            "by_pr_and_board": {
                key: {k: int(cnt.get(k, 0)) for k in cd.HISTORICAL_DISPOSITIONS}
                for key, cnt in sorted(by_pr_board.items())
            },
            "historical_board_totals": {
                "orangecrab_ext_pll": {
                    "0001": [krt_0001["orangecrab_ext_pll"]["routed"], krt_0001["orangecrab_ext_pll"]["connections"]],
                    "0003_pr100": [krt_0003["orangecrab_ext_pll"]["routed"], krt_0003["orangecrab_ext_pll"]["connections"]],
                    "0005_pr104": [krt_0005["orangecrab_ext_pll"]["routed"], krt_0005["orangecrab_ext_pll"]["connections"]],
                    "0027_current": [krt_0027["orangecrab_ext_pll"]["routed"], krt_0027["orangecrab_ext_pll"]["connections"]],
                },
                "esp_prog": {
                    "0004": [krt_0004["esp_prog"]["routed"], krt_0004["esp_prog"]["connections"]],
                    "0005_pr104": [krt_0005["esp_prog"]["routed"], krt_0005["esp_prog"]["connections"]],
                    "0027_current": [krt_0027["esp_prog"]["routed"], krt_0027["esp_prog"]["connections"]],
                },
                "watchy": {
                    "0004": [krt_0004["watchy"]["routed"], krt_0004["watchy"]["connections"]],
                    "0005_pr104": [krt_0005["watchy"]["routed"], krt_0005["watchy"]["connections"]],
                    "0027_current": [krt_0027["watchy"]["routed"], krt_0027["watchy"]["connections"]],
                },
                "ulx3s": {
                    "0001": [krt_0001["ulx3s"]["routed"], krt_0001["ulx3s"]["connections"]],
                    "0002_pr98": [krt_0002["ulx3s"]["routed"], krt_0002["ulx3s"]["connections"]],
                    "0004": [krt_0004["ulx3s"]["routed"], krt_0004["ulx3s"]["connections"]],
                    "0005_pr104": [krt_0005["ulx3s"]["routed"], krt_0005["ulx3s"]["connections"]],
                    "0006_pr98": [krt_0006["ulx3s"]["routed"], krt_0006["ulx3s"]["connections"]],
                    "0027_current": [krt_0027["ulx3s"]["routed"], krt_0027["ulx3s"]["connections"]],
                },
                "rp2350_fpga_eensy_prePlane": {
                    "0001": [krt_0001["rp2350_fpga_eensy_prePlane"]["routed"], krt_0001["rp2350_fpga_eensy_prePlane"]["connections"]],
                    "0002_pr98": [krt_0002["rp2350_fpga_eensy_prePlane"]["routed"], krt_0002["rp2350_fpga_eensy_prePlane"]["connections"]],
                    "0027_current": [krt_0027["rp2350_fpga_eensy_prePlane"]["routed"], krt_0027["rp2350_fpga_eensy_prePlane"]["connections"]],
                },
            },
        },
        "priority_experiments": priority_experiments,
        "entries": entries,
    }


def render_csv(entries):
    buf = io.StringIO()
    writer = csv.DictWriter(buf, fieldnames=CSV_FIELDS, lineterminator="\n")
    writer.writeheader()
    for row in entries:
        writer.writerow({k: row.get(k, "") for k in CSV_FIELDS})
    return buf.getvalue()


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--write", action="store_true", help="Write ledger.json and ledger.csv beside this script")
    parser.add_argument("--check", action="store_true", help="Verify stored ledger.json and ledger.csv match replay")
    args = parser.parse_args(argv)

    ledger = build_ledger(REPO)
    json_text = json.dumps(ledger, indent=2) + "\n"
    csv_text = render_csv(ledger["entries"])

    json_path = HERE / "ledger.json"
    csv_path = HERE / "ledger.csv"

    if args.write:
        json_path.write_text(json_text, encoding="utf-8")
        csv_path.write_text(csv_text, encoding="utf-8")
        print(f"Wrote {json_path.name} and {csv_path.name} ({len(ledger['entries'])} records).")
        return 0

    if args.check:
        ok = True
        if not json_path.exists() or json_path.read_text(encoding="utf-8") != json_text:
            print(f"MISMATCH: {json_path}", file=sys.stderr)
            ok = False
        if not csv_path.exists() or csv_path.read_text(encoding="utf-8") != csv_text:
            print(f"MISMATCH: {csv_path}", file=sys.stderr)
            ok = False
        if not ok:
            return 1
        print(f"OK: stored ledger matches replay ({len(ledger['entries'])} records).")
        return 0

    print(json.dumps(ledger["summary"], indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
