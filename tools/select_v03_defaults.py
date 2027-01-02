#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Item 225. Screen the four opt-ins on the public benchmark only."""

import argparse
from itertools import combinations
import json
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import bench  # noqa: E402
import determinism  # noqa: E402
import kicad_roundtrip as kr  # noqa: E402

BASE = "2829a362f608ff4308aba81e9cd347aa33ee9af8"
KICAD = "10.0.9"
LABEL = ("ub-2 Linux — deterministic connectivity, expansion, via, 1t==Nt SHA-256 determinism, "
         "and KiCad 10.0.9 DRC ablation record (no PC wall-clock speed claim)")
FIXED = "--pass-rollback"
OPTIONS = {"C": "--conflict-repair", "R": "--post-smooth-recovery",
           "T": "--route-tidy", "P": "--pour-layer-cost"}
MIN_GAIN = 10
METRICS = ("routed", "vias", "expansions", "recovery_expansions", "total_expansions", "new_drc")


def work_counts(report):
    """As in item 94, the main count omits the post-smoothing searches."""
    main = report["expansions"]
    extra = report.get("clear_path_recovery", {}).get("expansions", 0)
    return {"expansions": main, "recovery_expansions": extra, "total_expansions": main + extra}


def summarize(rows, baseline):
    """Compare each board with itself before aggregating. Missing evidence is fatal."""
    if not rows or rows.keys() != baseline.keys():
        raise ValueError("incomplete board set")
    boards = {}
    for name, row in rows.items():
        ref = baseline[name]
        if (any(type(row[key]) is not int or row[key] < 0 for key in (*METRICS, "connections"))
                or row["connections"] != ref["connections"] or row["routed"] > row["connections"]
                or row["total_expansions"] != row["expansions"] + row["recovery_expansions"]
                or not re.fullmatch("[0-9a-f]{64}", row["ses_sha256"])):
            raise ValueError(f"{name}: invalid measurement")
        delta = {key: row[key] - ref[key] for key in METRICS}
        boards[name] = dict(row, delta=delta)
    totals = {key: sum(r[key] for r in rows.values()) for key in (*METRICS, "connections")}
    losses = [name for name, row in boards.items() if row["delta"]["routed"] < 0]
    return {"boards": boards, "totals": totals, "losses": losses,
            "gain": sum(r["delta"]["routed"] for r in boards.values()),
            "passes": not losses and totals["new_drc"] == 0}


def select(measure, replay):
    """Callbacks take a tuple of option keys. Only measure each distinct arm once."""
    base = measure(())
    arms = {}

    def evaluate(keys):
        name = "".join(keys) or "default"
        if name not in arms:
            rows = measure(keys) if keys else base
            arms[name] = {"flags": [FIXED, *(OPTIONS[k] for k in keys)], **summarize(rows, base)}
        return name

    evaluate(())
    if not arms["default"]["passes"]:
        raise ValueError("default has new DRC violations")
    for key in OPTIONS:
        evaluate((key,))
    eligible = tuple(k for k in OPTIONS if arms[k]["passes"])
    combined = evaluate(eligible)
    omissions = {k: evaluate(tuple(x for x in eligible if x != k)) for k in eligible}

    # If even the one-option removals fail, test each smaller size exhaustively.
    # Within the largest passing size prefer more connections, then declaration order.
    for size in range(len(eligible), -1, -1):
        candidates = [keys for keys in combinations(eligible, size) if arms[evaluate(keys)]["passes"]]
        if candidates:
            break
    keys = max(candidates, key=lambda ks: arms["".join(ks) or "default"]["gain"])
    winner = evaluate(keys)
    selected = arms[winner]
    single = replay(keys)
    if single.keys() != base.keys():
        raise ValueError("incomplete one-thread replay")
    proof = {}
    for name, row in selected["boards"].items():
        if single[name] != row["ses_sha256"]:
            raise ValueError(f"{name}: 1t != Nt")
        proof[name] = {"sha256_1t": single[name], "sha256_nt": row["ses_sha256"]}
    gain = selected["gain"]
    return {"arms": arms, "eligible": list(eligible), "combined": combined, "leave_one_out": omissions,
            "winner": winner, "determinism": proof, "net_clean_connections": gain,
            "min_gain": MIN_GAIN, "sealed_opened": False,
            "verdict": "KEEP_CURRENT_DEFAULTS" if gain < MIN_GAIN else "CANDIDATE_READY_FOR_SEALED_CHECK"}


def check_tools(router):
    pcbnew = kr._pcbnew()

    version = subprocess.check_output(["kicad-cli", "version"], text=True).strip()
    pcb_version = pcbnew.GetBuildVersion().split("-")[0]
    if version != KICAD or pcb_version != KICAD or kr.use_no_swig():
        raise ValueError(f"require kicad-cli and pcbnew {KICAD} with KR_NO_SWIG=0")
    build = subprocess.check_output([router, "--version"], text=True)
    if f"commit: {BASE}" not in build.splitlines():
        raise ValueError(f"build the router at {BASE}")
    usage = subprocess.check_output([router, "--help"], text=True)
    for flag in (FIXED, "--threads", *OPTIONS.values()):
        if flag not in usage.split():
            raise ValueError(f"missing option {flag}")


def public_boards():
    demos = bench.demo_boards()
    _, krt = bench.corpus_boards(str(ROOT / "bench/corpus/krt"))
    paths = [*demos, *(path for path, _ in krt)]
    if len(demos) != 8 or len(krt) != 21 or len({Path(p).stem for p in paths}) != 29:
        raise ValueError("require all eight demos and 21 KRT boards")
    return paths


def drc(path):
    report = kr.drc(path)
    if report.get("kicad_version") != KICAD:
        raise ValueError(f"{path}: expected a KiCad {KICAD} DRC report")
    return report


def study(router, work, threads):
    if not 2 <= threads <= 256:
        raise ValueError("N must be between 2 and 256")
    check_tools(router)
    work.mkdir(parents=True, exist_ok=False)
    inputs = {}
    boards = {}
    for source in public_boards():
        name = Path(source).stem
        folder = str(work / "inputs" / name)
        print("prepare", name, flush=True)
        stripped, dsn = kr.prepare(source, folder)
        rules = kr.project_rules(source)
        before = drc(stripped)
        inputs[name] = {"dsn_sha256": kr.canonical_dsn_sha256(dsn), "rules": rules,
                        "stripped_drc": before["violations"]}
        boards[name] = (stripped, dsn, rules, before)

    def route(keys, count):
        tag = ("".join(keys) or "default") + f"-{count}t"
        flags = [FIXED, *(OPTIONS[k] for k in keys)]
        rows = {}
        for name, (stripped, dsn, rules, before) in boards.items():
            print(tag, name, flush=True)
            run = determinism.route_once(router, dsn, str(work), tag, count, rules + flags)
            errors = determinism.compare(name, {tag: run})
            if errors:
                raise ValueError("\n".join(errors))
            if count == 1:
                rows[name] = run["sha256"]
                continue
            folder = work / tag
            routed = str(folder / (name + ".routed.kicad_pcb"))
            kr.import_ses(stripped, str(folder / (name + ".ses")), routed)
            after = drc(routed)
            new_v, drc_audit = kr.drc_comparison({"drc": after, "unrouted_baseline": before})
            if new_v is None:
                raise ValueError(f"{name}: incomplete KiCad DRC evidence: {' '.join(drc_audit['reasons'])}")
            score, _ = kr.scored(stripped, routed, False, False, run["report"])
            rows[name] = {"connections": score["connections"], "routed": score["routed"],
                          "vias": kr.copper_stats(routed)["vias"], **work_counts(run["report"]),
                          "new_drc": len(new_v), "ses_sha256": run["sha256"]}
            print("  routed", score["routed"], "new DRC", rows[name]["new_drc"], flush=True)
        (work / tag / "counts.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
        return rows

    result = select(lambda keys: route(keys, threads), lambda keys: route(keys, 1))
    return {"label": LABEL, "commit": BASE, "kicad": KICAD, "threads": threads,
            "options": OPTIONS, "inputs": inputs, **result}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--router", required=True)
    parser.add_argument("--work", type=Path, required=True, help="new directory for intermediate files")
    parser.add_argument("--threads", type=int, default=12)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv)
    result = study(args.router, args.work, args.threads)
    args.output.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8", newline="\n")
    print(result["verdict"])


if __name__ == "__main__":
    main()
