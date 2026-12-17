#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Check the tier sessions against PR #263 and its original KiCad projects."""
import argparse
from collections import Counter, defaultdict
import hashlib
import json
from pathlib import Path
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import bench
import kicad_roundtrip as kr

LEDGER = HERE.parent / "2026-12-16_open-connection-ledger"
TIERS = ("standard", "advanced", "hdi")


def read(path):
    return json.loads(path.read_bytes())


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def require(condition, why):
    if not condition:
        raise ValueError(why)


def sources():
    boards = [Path(b) for b in bench.demo_boards()] + list((ROOT / "bench/corpus/krt").glob("*.kicad_pcb"))
    mapping = {b.stem: b for b in boards}
    require(len(mapping) == 29, "Expected 29 source boards")
    return mapping


def strict_rows():
    return {row["board"]: (suite, row) for suite in ("demos", "krt")
            for row in read(LEDGER / f"bench_{suite}.json")}


def replay_complete(args):
    # The router stops before the tier pass on complete boards. Check the session bytes.
    boards = sources()
    out = args.work / ("complete-" + args.tier)
    out.mkdir(parents=True, exist_ok=True)
    for name, (suite, row) in strict_rows().items():
        if row["score"]["unconnected"] or (args.board and name not in args.board):
            continue
        ses = out / (name + ".ses")
        report = out / (name + ".route.json")
        dsn = args.runs / ("out-" + suite) / (name + ".dsn")
        _, cmd = kr.router_command(str(args.router), str(dsn), str(ses), str(report),
                                   kr.project_rules(str(boards[name])), ["--explain-unrouted", "--fab-tier", args.tier])
        code, stdout, stderr = kr.run_tree(cmd, 3600)
        require(code == 2, (name, code, stdout, stderr))
        current = read(report)
        require(current["rule_checks"]["requested_tier"] == args.tier, name)
        require(current["rule_checks"]["router_original_findings"] == [], name)
        require(not current["used_fab_floor_escalation"] and sha(ses) == row["ses_sha256"], name)
        (out / (name + ".exit")).write_text(str(code), encoding="ascii")
        print(name, args.tier, sha(ses), flush=True)


def check_cli(args, boards, rows):
    """Keep the repeat checks separate from the 116 board and tier results."""
    controls = []
    for name, tier, expected in (("watchy", "hdi", 3), ("ecc83-pp", "none", 0)):
        folder = args.work / ("smoke-" + name)
        row, = read(folder / "bench.json")
        code = int((folder / "bench.exit").read_text())
        require(row["board"] == name and row["router_exit"] == code == expected, name)
        original = next(r for r in rows if r["board"] == name and r["requested_tier"] == tier)
        ses = sha(folder / (name + ".ses"))
        dsn = hashlib.sha256((folder / (name + ".dsn")).read_bytes().split(b"\n", 1)[1]).hexdigest()
        require(ses == original["ses_sha256"] and dsn == original["dsn_body_sha256"], name)
        source = boards[name]
        copies = [folder / (name + suffix) for suffix in (".kicad_pcb", ".routed.kicad_pcb")]
        require(kr.same_project_rules(source, *copies), name)
        for field, suffix in (("drc", ".routed.drc.json"), ("unrouted_baseline", ".unrouted.drc.json")):
            path = folder / (name + suffix)
            require(read(path)["kicad_version"] == "10.0.9", name)
            row[field]["report"] = str(path)
        result = kr.evaluate_fab_rules(row, tier, True)
        require(result == row["fab_check"] and result["exit_code"] == expected, name)
        require(result["changes_um"] == original["changes_um"], name)
        checks = row["router"]["rule_checks"]
        require(checks["requested_tier"] == tier and checks["original_kicad_drc"] == "unchecked", name)
        controls.append(dict(board=name, dsn_body_sha256=dsn, ses_sha256=ses, router_exit=row["router_exit"],
                             bench_exit=code, rule_checks=checks, score=row["score"], fab_check=result))
    (args.dest / "controls.json").write_text(json.dumps(controls, indent=1) + "\n", encoding="utf-8")


def collect(args):
    boards = sources()
    strict = strict_rows()
    require(set(boards) == set(strict), "The source board names differ from the ledger")
    filed = {(arm["router_args"].split()[-1], b["board"]): b
             for arm in read(LEDGER / "screens_krt.json") if arm["router_args"].startswith("--fab-tier ")
             for b in arm["boards"]}
    results = {}
    for tier in TIERS:
        files = [args.runs / ("krt-screen-fab-" + tier) / "bench.json"]
        files.extend(sorted(args.work.glob(tier + "-*/bench.json")))
        for path in files:
            for row in read(path):
                key = (tier, row["board"])
                require(key not in results, ("Duplicate", key))
                results[key] = (path.parent, row)

    summary = []
    details = []
    for name, (suite, base) in strict.items():
        source = boards[name]
        original = args.runs / ("out-" + suite)
        for tier in ("none", *TIERS):
            key = (tier, name)
            duplicate = tier != "none" and not base["score"]["unconnected"]
            if duplicate or tier == "none":
                folder, row = original, dict(base)
            elif key in results:
                folder, row = results.pop(key)
            else:
                require(args.partial, ("Missing run", key))
                continue

            def artifact(ext):
                return folder / (name + ext)

            if duplicate:
                same = args.work / ("complete-" + tier)
                if args.partial and not (same / (name + ".exit")).exists():
                    continue
                require(sha(same / (name + ".ses")) == base["ses_sha256"], key)
                row["router"] = read(same / (name + ".route.json"))
                row["router_exit"] = int((same / (name + ".exit")).read_text(encoding="ascii"))
                require(row["router_exit"] == 2, key)
                require(not row["router"]["rule_checks"]["router_original_findings"], key)
            else:
                report = read(artifact(".route.json"))
                for field in ("connections", "connections_routed", "escalated_nets", "escalation_report"):
                    require(report.get(field) == row["router"].get(field), (key, field))
            require(not row.get("timed_out") and not row["router"]["stopped_early"], key)
            require(row["score"]["connections"] == base["score"]["connections"], key)
            dsn = hashlib.sha256(artifact(".dsn").read_bytes().split(b"\n", 1)[1]).hexdigest()
            require(dsn == base["dsn_body_sha256"], ("DSN", key))
            ses = sha(artifact(".ses"))
            if key in filed:
                require(filed[key]["ses_sha256"] == ses, ("Session", key))
                require(filed[key]["new_violations"] == len(row["new_violations"]), key)
            if tier == "none":
                require(ses == base["ses_sha256"], key)
            for field, ext in (("drc", ".routed.drc.json"), ("unrouted_baseline", ".unrouted.drc.json")):
                row[field]["report"] = str(artifact(ext))
                raw = read(artifact(ext))
                expected = name + (".routed" if field == "drc" else "") + ".kicad_pcb"
                require(raw["source"] == expected and raw["kicad_version"] == "10.0.9", (key, field))
            require(kr.same_project_rules(source, artifact(".kicad_pcb"), artifact(".routed.kicad_pcb")), key)
            check = kr.evaluate_fab_rules(row, tier, True)
            require(check["original_kicad_drc"] != "unchecked", key)
            require(len(check["findings"]) == len(row["new_violations"]), key)
            require(len(check["changes_um"]) == len(row["router"]["escalated_nets"]), key)
            require(row["router"].get("rule_checks", {}).get("requested_tier", tier) == tier, key)
            if row["router"].get("escalation_report"):
                require(row["router"]["escalation_report"]["fab_tier"] == tier, key)
            errors = check.pop("findings")
            details.extend(dict(board=name, tier=tier, **error) for error in errors)
            rules = {ext: sha(source.with_suffix(ext)) if source.with_suffix(ext).exists() else None
                     for ext in (".kicad_pro", ".kicad_dru")}
            summary.append(dict(board=name, suite=suite, source_sha256=sha(source), rules_sha256=rules,
                                dsn_body_sha256=dsn, ses_sha256=ses, reused_strict_drc=duplicate,
                                baseline_drc_sha256=sha(artifact(".unrouted.drc.json")),
                                routed_drc_sha256=sha(artifact(".routed.drc.json")),
                                router_exit=row["router_exit"], score=row["score"],
                                errors=Counter(e["type"] for e in errors), **check))
    require(not results, ("Unexpected rows", list(results)))
    require(args.partial or len(summary) == 116, len(summary))
    for tier in ("none", *TIERS):
        rows = [r for r in summary if r["requested_tier"] == tier]
        print(tier, len(rows), Counter(r["verdict"] for r in rows),
              Counter(e["type"] for e in details if e["tier"] == tier))
    args.dest.mkdir(parents=True, exist_ok=True)
    (args.dest / "checks.json").write_text(json.dumps(summary, indent=1) + "\n", encoding="utf-8")
    with (args.dest / "findings.jsonl").open("w", encoding="utf-8") as f:
        for detail in details:
            f.write(json.dumps(detail, separators=(",", ":")) + "\n")
    if not args.partial or (args.work / "smoke-ecc83-pp/bench.exit").exists():
        check_cli(args, boards, summary)


def verify(dest):
    """Check the filed results without KiCad or the PC work directories."""
    strict = strict_rows()
    rows = read(dest / "checks.json")
    keys = {(name, tier) for name in strict for tier in ("none", *TIERS)}
    errors = defaultdict(list)
    signatures = Counter()
    with (dest / "findings.jsonl").open(encoding="utf-8") as f:
        for line in f:
            issue = json.loads(line)
            errors[issue["board"], issue["tier"]].append(issue)
            signatures[issue["board"], issue["tier"], issue["signature"]] += 1
    for row in rows:
        name, tier = key = row["board"], row["requested_tier"]
        require(key in keys, ("Duplicate or unexpected result", key))
        keys.remove(key)
        _, baseline = strict[name]
        require(row["dsn_body_sha256"] == baseline["dsn_body_sha256"], key)
        if tier == "none" or row["reused_strict_drc"]:
            require(row["ses_sha256"] == baseline["ses_sha256"] and not row["changes_um"], key)
        details = errors.pop(key, [])
        require(Counter(e["type"] for e in details) == row["errors"], key)
        require(row["original_kicad_drc"] == ("failed" if details else "passed"), key)
        for detail in details:
            nets = set(detail["nets"]) & row["changes_um"].keys()
            require(nets and sorted(nets) == detail["changed_nets"], (key, detail))
            require(detail["signature"].startswith(detail["type"] + "|"), (key, detail))
            if detail["type"] == "solder_mask_bridge":
                require(detail["cause"] == "rule-breach" and not detail["matches"], (key, detail))
            else:
                require(detail["matches"] and detail["cause"] == "disclosed-size", (key, detail))
                for net in detail["matches"]:
                    require(net in nets and detail["dimension"] in row["changes_um"][net], (key, detail))
        code = row["exit_code"]
        if details or row["class_width_issues"] or row["router_exit"] == 3:
            require(code == 3 and row["verdict"] == "drc-failed", key)
        elif row["score"]["unconnected"]:
            require(code == 2 and row["verdict"] == "incomplete", key)
        else:
            verdict = "complete-escalated" if row["changes_um"] else "complete-clean"
            require(code == 0 and row["verdict"] == verdict, key)
    require(not errors and not keys, ("Unmatched errors or missing results", list(errors), sorted(keys)))
    controls = read(dest / "controls.json")
    require(len(controls) == 2 and {c["board"] for c in controls} == {"watchy", "ecc83-pp"}, "CLI controls")
    for control in controls:
        expected = 3 if control["board"] == "watchy" else 0
        check = control["fab_check"]
        require(control["router_exit"] == control["bench_exit"] == check["exit_code"] == expected, control["board"])
        require(check["original_kicad_drc"] == ("failed" if expected else "passed"), control["board"])
        require(bool(check["findings"]) == bool(expected), control["board"])
    print(f"Verified {len(rows)} results for {len(strict)} boards.")
    print(f"{sum(signatures.values())} new entries, {len(signatures)} distinct signatures by board and tier.")
    repeats = Counter()
    for (_, _, signature), count in signatures.items():
        if count > 1:
            repeats[signature.partition("|")[0]] += count - 1
    print(f"{sum(n > 1 for n in signatures.values())} signatures occur more than once.")
    for kind, count in sorted(repeats.items()):
        print(f"{count} additional entries for {kind}.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="?", type=Path, help="PR #263 output directory")
    parser.add_argument("work", nargs="?", type=Path, help="Directory with the additional tier runs")
    parser.add_argument("--dest", type=Path, default=HERE)
    parser.add_argument("--tier", choices=TIERS, help="Replay complete boards with this tier")
    parser.add_argument("--router", type=Path)
    parser.add_argument("--board", action="append")
    parser.add_argument("--partial", action="store_true")
    parser.add_argument("--verify", action="store_true", help="Check the filed results")
    arguments = parser.parse_args()
    if arguments.verify:
        verify(arguments.dest)
    elif not arguments.runs or not arguments.work:
        parser.error("Specify the PR #263 directory and the work directory")
    elif arguments.tier:
        if not arguments.router:
            parser.error("--tier requires --router")
        replay_complete(arguments)
    else:
        collect(arguments)
        if not arguments.partial:
            verify(arguments.dest)
