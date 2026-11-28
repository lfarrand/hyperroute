#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Extract net-level leads for via-pair and through-hole investigation from saved item-24 and PC evidence.

Reads only committed repository evidence (no router execution, no build, no benchmark run):
  * bench/history/pc/0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json
  * bench/history/krt-boards/0001_2026-11-23_first-krt-baseline-on-windows_9557422.json
  * bench/sweeps/2026-11-23_item24-differential-study/compare/*.md
  * bench/sweeps/2026-11-23_item24-differential-study/legality/route_and_margin_summary.json

Sub-commands:
  generate [--out FILE]     Write candidates.json (default beside this script).
  check    [--file FILE]    Verify FILE matches freshly extracted data (exit 0 on match, 1 on diff).
"""
import argparse
import hashlib
import json
import math
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))

PC_RECORD = os.path.join(
    ROOT,
    "bench",
    "history",
    "pc",
    "0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json",
)
KRT_RECORD = os.path.join(
    ROOT,
    "bench",
    "history",
    "krt-boards",
    "0001_2026-11-23_first-krt-baseline-on-windows_9557422.json",
)
ITEM24_DIR = os.path.join(ROOT, "bench", "sweeps", "2026-11-23_item24-differential-study")
ITEM24_COMPARE = os.path.join(ITEM24_DIR, "compare")
ITEM24_SUMMARY = os.path.join(ITEM24_DIR, "legality", "route_and_margin_summary.json")

# Primary reference comparison per board for item 16's net-level lead ledger.
# Clean reference routers are preferred wherever available; video has only fastroute
# (which leaves track_width + 1 clearance violations, recorded explicitly in each entry).
PRIMARY_COMPARISONS = (
    ("interf_u", "fastroute", "interf_u__hyperroute_vs_fastroute.md", True),
    ("interf_u", "pcb-routing", "interf_u__hyperroute_vs_pcb-routing.md", False),
    ("pic_programmer", "fastroute", "pic_programmer__hyperroute_vs_fastroute.md", True),
    ("pic_programmer", "pcb-routing", "pic_programmer__hyperroute_vs_pcb-routing.md", False),
    ("kit-dev-coldfire-xilinx_5213", "pcb-routing", "kit-dev-coldfire-xilinx_5213__hyperroute_vs_pcb-routing.md", True),
    ("kit-dev-coldfire-xilinx_5213", "fastroute", "kit-dev-coldfire-xilinx_5213__hyperroute_vs_fastroute.md", False),
    ("multichannel_mixer-unrouted", "pcb-routing", "multichannel_mixer-unrouted__hyperroute_vs_pcb-routing.md", True),
    ("StickHub", "pcb-routing", "StickHub__hyperroute_vs_pcb-routing.md", True),
    ("StickHub", "fastroute", "StickHub__hyperroute_vs_fastroute.md", False),
    ("video", "fastroute", "video__hyperroute_vs_fastroute.md", True),
)

_VIA_CELL_RE = re.compile(r"^(\d+)(?:\s*\((\d+),\s*(\d+)\))?(\s+th only)?$")
_NET_ROUTE_RE = re.compile(r"^(\d+)/(\d+),\s*(\d+),\s*([0-9.]+),\s*(.+)$")


def sha256_file(path):
    """Cross-platform LF-normalized UTF-8 SHA-256 so Windows autocrlf matches Linux/macOS."""
    with open(path, encoding="utf-8") as f:
        return hashlib.sha256(f.read().encode("utf-8")).hexdigest()


def rel_posix(path, root=ROOT):
    return os.path.relpath(path, root).replace(os.sep, "/")


def parse_via_cell(cell):
    """Parse a compare_routes markdown cell like `6 (1, 5)`, `4 (0, 0) th only`, or `0`."""
    m = _VIA_CELL_RE.match(cell.strip())
    if not m:
        raise ValueError(f"unrecognised via cell: {cell!r}")
    return {
        "vias": int(m.group(1)),
        "escape": int(m.group(2)) if m.group(2) is not None else 0,
        "mid_route": int(m.group(3)) if m.group(3) is not None else 0,
        "th_only": bool(m.group(4)),
    }


def parse_route_cell(cell):
    """Parse a compare_routes `routed, vias, mm, layers` cell."""
    m = _NET_ROUTE_RE.match(cell.strip())
    if not m:
        raise ValueError(f"unrecognised net-route cell: {cell!r}")
    return {
        "routed": int(m.group(1)),
        "connections": int(m.group(2)),
        "vias": int(m.group(3)),
        "track_mm": float(m.group(4)),
        "layers": m.group(5).strip(),
    }


def _markdown_tables_by_heading(text):
    """Return {heading_text: [table_rows, ...]} where each table is a list of cell lists."""
    sections = {}
    current = ""
    cur_table = []
    for raw in text.splitlines():
        line = raw.strip()
        if line.startswith("#"):
            if cur_table:
                sections.setdefault(current, []).append(cur_table)
                cur_table = []
            current = line.lstrip("#").strip()
            continue
        if line.startswith("|") and line.endswith("|"):
            cells = [c.strip() for c in line.split("|")[1:-1]]
            if all(re.fullmatch(r":?-+:?", c) for c in cells):
                continue
            cur_table.append(cells)
        elif cur_table:
            sections.setdefault(current, []).append(cur_table)
            cur_table = []
    if cur_table:
        sections.setdefault(current, []).append(cur_table)
    return sections


def parse_compare_markdown(path):
    """Extract summary totals, via-cause table, per-net via diffs, and per-net route diffs."""
    with open(path, encoding="utf-8") as f:
        text = f.read()
    sections = _markdown_tables_by_heading(text)

    # Top overview table under `# <board>: hyperroute against <other>`
    overview = {}
    for heading, tables in sections.items():
        if " against " in heading and tables:
            for row in tables[0][1:]:
                if len(row) >= 3:
                    overview[row[0]] = {"hyperroute": row[1], "reference": row[2]}
            break

    via_section = sections.get("Vias by cause", [])
    via_causes = []
    per_net_vias = []
    if via_section:
        for row in via_section[0][1:]:
            if len(row) >= 4:
                via_causes.append({
                    "kind": row[0],
                    "cause": row[1],
                    "hyperroute": int(row[2]),
                    "reference": int(row[3]),
                })
    if len(via_section) >= 2:
        for row in via_section[1][1:]:
            if len(row) >= 4:
                hr = parse_via_cell(row[2])
                ref = parse_via_cell(row[3])
                per_net_vias.append({
                    "net": row[0],
                    "kind": row[1],
                    "hyperroute": hr,
                    "reference": ref,
                    "via_excess": hr["vias"] - ref["vias"],
                })

    route_diffs = {}
    for heading, tables in sections.items():
        if heading.startswith("Nets routed differently") and tables:
            for row in tables[0][1:]:
                if len(row) >= 4:
                    route_diffs[row[0]] = {
                        "pads": int(row[1]),
                        "hyperroute": parse_route_cell(row[2]),
                        "reference": parse_route_cell(row[3]),
                    }
            break

    return {
        "overview": overview,
        "via_causes": via_causes,
        "per_net_vias": per_net_vias,
        "route_diffs": route_diffs,
    }


def classify_candidate(kind, hr_cell):
    """Group net-level leads by parity, SMD proximity and plane membership."""
    if hr_cell["th_only"]:
        if hr_cell["vias"] >= 2 and hr_cell["vias"] % 2 == 0:
            return "th_only_even_pair"
        return "th_only_odd_pin_switch"
    if kind == "plane":
        return "plane_daisy_chain"
    if hr_cell["mid_route"] >= 2:
        return "signal_mid_route_trunk"
    if hr_cell["mid_route"] == 1:
        return "signal_mid_route_single"
    return "signal_escape_consolidation"


def extract_pc_record(path):
    """Summarize the 8-demo PC baseline (pc/0006) including cleanup phase work and target math."""
    with open(path, encoding="utf-8") as f:
        rec = json.load(f)
    boards = []
    for b in rec["routers"]["hyperroute"]:
        cleanup = next((p for p in b.get("phases", []) if p.get("phase") == "cleanup"), {})
        repeats = cleanup.get("repeats") or {}
        orig = b.get("original") or {}
        boards.append({
            "board": b["board"],
            "routed": b["routed"],
            "connections": b["connections"],
            "off_board": b.get("off_board", 0),
            "new_violations": b["new_violations"],
            "vias": b["vias"],
            "tracks": b["tracks"],
            "track_mm": b["track_mm"],
            "original_vias": orig.get("vias"),
            "original_track_mm": orig.get("track_mm"),
            "original_unconnected": orig.get("unconnected"),
            "expansions": b["expansions"],
            "router_seconds": b.get("router_seconds", b["seconds"]),
            "cleanup_seconds": cleanup.get("seconds", 0.0),
            "cleanup_expansions": cleanup.get("expansions", 0),
            "cleanup_searches": cleanup.get("searches", 0),
            "cleanup_failed_searches": repeats.get("failed", 0),
            "cleanup_failed_expansions": repeats.get("failed_expansions", 0),
        })
    total_vias = sum(b["vias"] for b in boards)
    total_exp = sum(b["expansions"] for b in boards)
    total_sec = round(sum(b["router_seconds"] for b in boards), 3)
    cleanup_sec = round(sum(b["cleanup_seconds"] for b in boards), 3)
    cleanup_exp = sum(b["cleanup_expansions"] for b in boards)
    cleanup_failed_exp = sum(b["cleanup_failed_expansions"] for b in boards)
    interf_u = next(b for b in boards if b["board"] == "interf_u")
    return {
        "source": rel_posix(path),
        "sha256": sha256_file(path),
        "commit": rec["commit"],
        "date": rec["date"],
        "machine": rec["machine"],
        "kicad": rec["kicad"],
        "settings": rec["settings"],
        "boards": boards,
        "totals": {
            "vias": total_vias,
            "expansions": total_exp,
            "router_seconds": total_sec,
            "cleanup_seconds": cleanup_sec,
            "cleanup_expansions": cleanup_exp,
            "cleanup_failed_expansions": cleanup_failed_exp,
            "cleanup_expansion_share": round(cleanup_exp / total_exp, 4) if total_exp else 0.0,
        },
        "item16_reference_math_against_pc0006": {
            "note": (
                "Reference arithmetic against saved pc/0006 only; step 26 acceptance is gated on "
                "step 23 (item 13) and must be measured against post-step-23 main on Lee's PC."
            ),
            "interf_u_baseline_vias": interf_u["vias"],
            "interf_u_target_max_vias": 48,
            "interf_u_min_via_reduction": interf_u["vias"] - 48,
            "eight_demo_baseline_vias": total_vias,
            "eight_demo_ten_percent_max_vias": int(math.floor(total_vias * 0.90)),
            "eight_demo_min_via_reduction": total_vias - int(math.floor(total_vias * 0.90)),
            "five_percent_router_seconds_reference": round(total_sec * 0.05, 3),
        },
    }


def extract_krt_record(path):
    """Summarize the 21-board KRT PC baseline (krt-boards/0001) for post-step-23 monitoring."""
    with open(path, encoding="utf-8") as f:
        rec = json.load(f)
    boards = []
    for b in rec["routers"]["hyperroute"]:
        cleanup = next((p for p in b.get("phases", []) if p.get("phase") == "cleanup"), {})
        orig = b.get("original") or {}
        boards.append({
            "board": b["board"],
            "routed": b["routed"],
            "connections": b["connections"],
            "complete": b["routed"] == b["connections"] and b["connections"] > 0,
            "new_violations": b["new_violations"],
            "vias": b["vias"],
            "tracks": b["tracks"],
            "track_mm": b["track_mm"],
            "original_vias": orig.get("vias"),
            "cleanup_seconds": cleanup.get("seconds", 0.0),
            "cleanup_expansions": cleanup.get("expansions", 0),
        })
    clean_with_vias = [b for b in boards if b["new_violations"] == 0 and b["vias"] > 0]
    clean_complete_with_vias = [b for b in clean_with_vias if b["complete"]]
    drc_open = [b["board"] for b in boards if b["new_violations"] > 0]
    return {
        "source": rel_posix(path),
        "sha256": sha256_file(path),
        "commit": rec["commit"],
        "date": rec["date"],
        "kicad": rec["kicad"],
        "total_vias": sum(b["vias"] for b in boards),
        "boards_with_vias": len([b for b in boards if b["vias"] > 0]),
        "clean_complete_monitoring_boards": sorted(
            [
                {"board": b["board"], "vias": b["vias"], "connections": b["connections"], "track_mm": b["track_mm"]}
                for b in clean_complete_with_vias
            ],
            key=lambda x: (-x["vias"], x["board"]),
        ),
        "clean_partial_high_via_boards": sorted(
            [
                {
                    "board": b["board"],
                    "vias": b["vias"],
                    "routed": b["routed"],
                    "connections": b["connections"],
                    "original_vias": b["original_vias"],
                }
                for b in clean_with_vias
                if not b["complete"]
            ],
            key=lambda x: (-x["vias"], x["board"]),
        ),
        "drc_open_boards": sorted(drc_open),
        "boards": boards,
    }


def extract_all(root=ROOT):
    pc_path = os.path.join(root, rel_posix(PC_RECORD))
    krt_path = os.path.join(root, rel_posix(KRT_RECORD))
    sum_path = os.path.join(root, rel_posix(ITEM24_SUMMARY))
    cmp_dir = os.path.join(root, rel_posix(ITEM24_COMPARE))

    with open(sum_path, encoding="utf-8") as f:
        item24_summary = json.load(f)
    routes_meta = item24_summary["routes"]

    comparisons = {}
    primary_candidates = []
    category_summary = {}

    for board, ref_router, fname, is_primary in PRIMARY_COMPARISONS:
        fpath = os.path.join(cmp_dir, fname)
        parsed = parse_compare_markdown(fpath)
        ref_meta = routes_meta.get(f"{board}__{ref_router}", {})
        hr_meta = routes_meta.get(f"{board}__hyperroute", {})
        ref_clean = ref_meta["new_drc"] == 0

        key = f"{board}__vs__{ref_router}"
        comparisons[key] = {
            "board": board,
            "reference_router": ref_router,
            "is_primary": is_primary,
            "reference_drc_clean": ref_clean,
            "reference_new_drc": ref_meta["new_drc"],
            "reference_new_drc_types": ref_meta.get("new_drc_types", {}),
            "hyperroute_vias": hr_meta.get("vias"),
            "reference_vias": ref_meta.get("vias"),
            "source": rel_posix(fpath, root),
            "sha256": sha256_file(fpath),
            "via_causes": parsed["via_causes"],
        }

        if not is_primary:
            continue

        for entry in parsed["per_net_vias"]:
            hr = entry["hyperroute"]
            ref = entry["reference"]
            if hr["vias"] <= 0 or entry["via_excess"] <= 0:
                continue
            rd = parsed["route_diffs"].get(entry["net"])
            if rd is not None and rd["hyperroute"]["routed"] == 0:
                continue
            cand_class = classify_candidate(entry["kind"], hr)
            item = {
                "board": board,
                "net": entry["net"],
                "kind": entry["kind"],
                "candidate_class": cand_class,
                "reference_router": ref_router,
                "reference_drc_clean": ref_clean,
                "hr_vias": hr["vias"],
                "hr_escape": hr["escape"],
                "hr_mid_route": hr["mid_route"],
                "hr_th_only": hr["th_only"],
                "ref_vias": ref["vias"],
                "via_excess": entry["via_excess"],
                "pads": rd["pads"] if rd else None,
                "hr_routed": f"{rd['hyperroute']['routed']}/{rd['hyperroute']['connections']}" if rd else None,
                "ref_routed": f"{rd['reference']['routed']}/{rd['reference']['connections']}" if rd else None,
                "hr_track_mm": rd["hyperroute"]["track_mm"] if rd else None,
                "hr_layers": rd["hyperroute"]["layers"] if rd else None,
                "ref_track_mm": rd["reference"]["track_mm"] if rd else None,
                "ref_layers": rd["reference"]["layers"] if rd else None,
            }
            primary_candidates.append(item)
            bucket = category_summary.setdefault(
                cand_class,
                {"nets": 0, "hr_vias_sum": 0, "ref_vias_sum": 0, "via_excess_sum": 0, "boards": set()},
            )
            bucket["nets"] += 1
            bucket["hr_vias_sum"] += hr["vias"]
            bucket["ref_vias_sum"] += ref["vias"]
            bucket["via_excess_sum"] += entry["via_excess"]
            bucket["boards"].add(board)

    primary_candidates.sort(key=lambda x: (-x["via_excess"], -x["hr_vias"], x["board"], x["net"]))
    for bucket in category_summary.values():
        bucket["boards"] = sorted(bucket["boards"])

    # Board-level cause summary across the primary item-24 comparisons.
    cause_totals = {}
    for comp in comparisons.values():
        if not comp["is_primary"]:
            continue
        for row in comp["via_causes"]:
            if row["kind"] == "all":
                continue
            ckey = f"{row['kind']}|{row['cause']}"
            tot = cause_totals.setdefault(ckey, {"hyperroute": 0, "reference": 0, "excess": 0})
            tot["hyperroute"] += row["hyperroute"]
            tot["reference"] += row["reference"]
            tot["excess"] += row["hyperroute"] - row["reference"]

    return {
        "schema": 2,
        "plan_item": 16,
        "roadmap_step": 26,
        "prerequisite_step": 23,
        "status": "prep_only_no_router_change",
        "sources": {
            "pc_record": {"path": rel_posix(pc_path, root), "sha256": sha256_file(pc_path)},
            "krt_record": {"path": rel_posix(krt_path, root), "sha256": sha256_file(krt_path)},
            "item24_summary": {"path": rel_posix(sum_path, root), "sha256": sha256_file(sum_path)},
        },
        "pc_demo_baseline": extract_pc_record(pc_path),
        "krt_baseline": extract_krt_record(krt_path),
        "item24_via_cause_totals_primary": cause_totals,
        "item24_comparisons": comparisons,
        "candidate_class_summary": category_summary,
        "lead_scope": "Net-level via differences. Missing routed counts are unknown for both routers. "
                      "Physical pairs and legal savings require route geometry and preserved connections.",
        "net_leads": primary_candidates,
    }


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    g = sub.add_parser("generate", help="Write candidates.json from saved evidence.")
    g.add_argument("--out", default=os.path.join(HERE, "candidates.json"))

    c = sub.add_parser("check", help="Verify saved candidates.json matches current evidence.")
    c.add_argument("--file", default=os.path.join(HERE, "candidates.json"))

    args = ap.parse_args(argv)
    data = extract_all()
    rendered = json.dumps(data, indent=2, sort_keys=True) + "\n"

    if args.cmd == "generate":
        with open(args.out, "w", encoding="utf-8", newline="\n") as f:
            f.write(rendered)
        print(f"wrote {args.out} ({len(data['net_leads'])} net leads)")
        return 0

    with open(args.file, encoding="utf-8") as f:
        existing = f.read()
    if existing != rendered:
        print(f"MISMATCH: {args.file} differs from extracted evidence", file=sys.stderr)
        return 1
    print(f"OK: {args.file} matches saved evidence ({len(data['net_leads'])} net leads)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
