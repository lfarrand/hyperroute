#!/usr/bin/env python3
"""Place and route each board with and without datasheet layout templates, and compare the KiCad findings.

python3 run.py ROUTER TEMPLATES BOARD_DIR OUT_DIR [--jobs N] [--only TEXT]
"""
import argparse
import concurrent.futures
import hashlib
import json
import shutil
import subprocess
import sys
from collections import Counter
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
from incremental_check import unmatched_by_place  # noqa: E402
from kicad_roundtrip import violation_signature  # noqa: E402


def compare(control, layout):
    # Rewriting a track can give it a different UUID. Match each finding at most once.
    new, advisory = Counter(), Counter()
    before = json.loads(control.read_text())["violations"]
    after = json.loads(layout.read_text())["violations"]

    # A library mismatch belongs to the footprint even if it moves.
    def library(rows):
        return Counter((v["severity"], v["description"], violation_signature(v))
                       for v in rows if v["type"] == "lib_footprint_mismatch")

    added = library(after) - library(before)
    if added:
        new["lib_footprint_mismatch"] = sum(added.values())
    for v in unmatched_by_place(after, before, match_severity=True):
        kind = v["type"]
        if kind == "lib_footprint_mismatch":
            continue
        if (v["severity"] == "warning" and kind in {"silk_over_copper", "silk_overlap"}
                and any(i.get("description", "").startswith("Reference field of ") for i in v.get("items", []))):
            advisory[kind] += 1
        else:
            new[kind] += 1
    return dict(sorted(new.items())), dict(sorted(advisory.items()))


def drc(board, source):
    for ext in (".kicad_pro", ".kicad_dru"):
        rules = source.with_suffix(ext)
        if rules.is_file():
            shutil.copyfile(rules, board.with_suffix(ext))
    out = board.with_suffix(".drc.json")
    subprocess.run(["kicad-cli", "pcb", "drc", "--refill-zones", "--severity-all", "--all-track-errors",
                    "--format", "json", "-o", str(out), str(board)], check=True, capture_output=True, timeout=300)
    data = json.loads(out.read_text())
    rows = Counter((v["severity"], v["type"]) for v in data["violations"])
    return {"kicad": data["kicad_version"], "open": len(data["unconnected_items"]),
            "findings": {f"{s}:{t}": n for (s, t), n in sorted(rows.items())}}


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def one(router, templates, board, out):
    name = board.stem
    row = {"board": name}
    reports = []
    for label, extra in (("control", []), ("layout", ["--layout-templates", str(templates)])):
        hashes, report_hashes, codes = set(), set(), set()
        for threads in (1, 4):
            pcb = out / f"{name}.{label}.t{threads}.kicad_pcb"
            report = out / f"{name}.{label}.t{threads}.json"
            if pcb.exists() or report.exists():
                raise FileExistsError("Use a fresh output directory")
            run = subprocess.run([str(router), "--pcb-in", str(board), "--place", "missing", "--place-rounds", "1",
                                  "--threads", str(threads), "--pcb-out", str(pcb), "--place-report", str(report), *extra],
                                 capture_output=True, text=True, timeout=600)
            if run.returncode not in (0, 3) or not pcb.exists() or not report.exists():
                return {**row, "error": run.stderr[-400:]}
            hashes.add(digest(pcb))
            report_hashes.add(digest(report))
            codes.add(run.returncode)
        data = json.loads(report.read_text())["rounds"][-1]
        reports.append(pcb.with_suffix(".drc.json"))
        cell = {"same_for_1_and_4_threads": len(hashes) == len(report_hashes) == len(codes) == 1,
                "sha256": sorted(hashes)[0], "report_sha256": sorted(report_hashes)[0], "exit": sorted(codes),
                "routed": [data["connections_routed"], data["connections"]], **drc(pcb, board)}
        if label == "layout":
            cell["ics"] = [{"ref": ic["ref"], "state": ic["state"], "template": ic.get("template", {}).get("mpn"),
                            "parts": {p["id"]: p["ref"] for p in ic["parts"]},
                            "distances_mm": {p["id"]: [d["mm"] for d in p["placement"]["distances"]]
                                             for p in ic["parts"] if "placement" in p}}
                           for ic in data["datasheet_layout"]["ics"]]
            cell["released"] = data["datasheet_layout"]["released"]
            cell["release_reason"] = data["datasheet_layout"].get("release_reason", "")
            cell["copper"] = []
            for rule in data.get("datasheet_copper", []):
                keys = ("type", "node", "outcome", "reason", "paths", "vias", "length_mm", "measured_mm")
                if rule["type"] == "thermal_vias":
                    keys += ("requested_vias", "omitted_vias")
                cell["copper"].append({key: rule[key] for key in keys})
        row[label] = cell
    row["new_findings"], row["new_cosmetic"] = compare(*reports)
    row["new_open"] = max(0, row["layout"]["open"] - row["control"]["open"])
    return row


def main():
    ap = argparse.ArgumentParser()
    for name in ("router", "templates", "boards", "out"):
        ap.add_argument(name, type=Path)
    ap.add_argument("--jobs", type=int, default=4)
    ap.add_argument("--only", default="")
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    boards = [b for b in sorted(args.boards.glob("*.kicad_pcb")) if args.only in b.name]
    if not boards:
        ap.error("no matching boards")
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        rows = list(pool.map(lambda b: one(args.router.resolve(), args.templates.resolve(), b.resolve(), args.out), boards))
    (args.out / "result.json").write_text(json.dumps({"router_sha256": digest(args.router), "rows": rows}, indent=1) + "\n")
    for r in rows:
        if "error" in r:
            print(r["board"], "ERROR", r["error"])
            continue
        kept = Counter(c["outcome"] for c in r["layout"]["copper"])
        print(r["board"], "routed", r["control"]["routed"], r["layout"]["routed"], "new", r["new_findings"], "cosmetic", r["new_cosmetic"], "new open", r["new_open"],
              "threads", r["control"]["same_for_1_and_4_threads"], r["layout"]["same_for_1_and_4_threads"],
              [i["state"] for i in r["layout"]["ics"]], dict(kept), "released" if r["layout"]["released"] else "")
    if any("error" in r or r["new_findings"] or r["new_open"]
           or any(not r[arm]["same_for_1_and_4_threads"] for arm in ("control", "layout")) for r in rows):
        raise SystemExit(1)


if __name__ == "__main__":
    main()
