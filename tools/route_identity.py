#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Record one salted build or compare the six small-gate artifacts. No KiCad import."""
import argparse
import hashlib
import itertools
import json
from pathlib import Path
import re
import tempfile

from ci_regression import BASELINES
from determinism import report_problems, route_once
from kicad_roundtrip import project_rules

SYSTEMS = ("Linux", "Windows", "macOS")
SALTS = (1, 2)
# Sort only sets of complete records. Do not sort a path, a ranking or the viewer stream.
SETS = {"existing_violations", "router_original_findings", "router_disclosed_findings",
        "findings", "refusals", "off_board_pads", "pins_not_found", "unrouted_nets",
        "unrouted_details", "escalated_nets", "removed_copper"}
FIELDS = SETS | {"connections", "connections_routed", "expansions", "searches", "iterations",
                 "nets_dropped_by_verifier", "rule_checks", "verdict", "exit_code",
                 "escalation_report", "refusal_code", "chosen", "witness", "diagnostics"}


def canonical(value, key=""):
    """Use exact values before choosing a witness. Pairwise tolerance is not transitive."""
    if isinstance(value, dict):
        return {k: canonical(v, k) for k, v in value.items() if k not in ("seconds", "elapsed_ms")}
    if isinstance(value, list):
        rows = [canonical(v) for v in value]
        if key in SETS:
            rows.sort(key=lambda v: json.dumps(v, sort_keys=True, allow_nan=False))
        return rows
    return value


def diagnostics(report):
    return canonical({k: report[k] for k in FIELDS if k in report})


def record(router, dsn, salt, work, route=route_once):
    args = project_rules(str(dsn)) + ["--stage-hashes", "--explain-unrouted"]
    result = route(router, str(dsn), work, dsn.stem, 1, args, timeout=600)
    if "error" in result:
        raise ValueError(result["error"])
    report = result["report"]
    problems = report_problems(report)
    if problems:
        raise ValueError(", ".join(problems))
    if report["stopped_early"]:
        raise ValueError("stopped early")
    if type(report.get("test_hash_salt")) is not int or report["test_hash_salt"] != salt:
        raise ValueError(f"expected salt {salt}, got {report.get('test_hash_salt')}")
    return {"dsn": hashlib.sha256(dsn.read_bytes()).hexdigest(), "args": args,
            "session": result["sha256"], "stages": report["stage_hashes"],
            "diagnostics": diagnostics(report)}


def validate(row):
    if not isinstance(row, dict):
        raise ValueError("invalid board record")
    if "error" in row:
        raise ValueError(row["error"])
    for k in ("dsn", "session"):
        if not re.fullmatch("[0-9a-f]{64}", row[k]):
            raise ValueError("invalid " + k)
    if (not isinstance(row["args"], list) or not all(isinstance(a, str) for a in row["args"])
            or row["args"][-2:] != ["--stage-hashes", "--explain-unrouted"]):
        raise ValueError("invalid arguments")
    diag = row["diagnostics"]
    # These fields are always written, even when no nets or findings are listed.
    counts = ("connections", "connections_routed", "nets_dropped_by_verifier", "expansions", "searches")
    lists = ("existing_violations", "unrouted_nets", "unrouted_details", "off_board_pads",
             "removed_copper", "pins_not_found", "escalated_nets")
    if not isinstance(diag, dict) or not isinstance(diag.get("rule_checks"), dict):
        raise ValueError("missing diagnostics")
    rules = diag["rule_checks"]
    if (any(type(diag.get(k)) is not int or diag[k] < 0 for k in counts)
            or any(not isinstance(diag.get(k), list) for k in lists)
            or any(not isinstance(rules.get(k), str) or not rules[k]
                   for k in ("requested_tier", "routing_rules", "original_kicad_drc"))):
        raise ValueError("invalid diagnostics")
    stages = row["stages"]
    passes = diag["iterations"]
    if not isinstance(stages, list) or type(passes) is not int or passes < 1 or passes > len(stages):
        raise ValueError("invalid pass count")
    repairs = sum(s["stage"] == "repair" for s in stages)
    # Gate jobs use the default three repair rounds and stop after the first without a gain.
    if not 1 <= repairs <= 3:
        raise ValueError("invalid repair count")
    expected = ([("escape", 0)] + [("negotiate", i + 1) for i in range(passes)] +
                [("endgame", 0)] + [("repair", i + 1) for i in range(repairs)] +
                [("cleanup", 0), ("verify", passes), ("done", passes)])
    for s, label in itertools.zip_longest(stages, expected):
        if label is None:
            raise ValueError("extra stage after done")
        name, number = label
        if s is None or type(s["pass"]) is not int or (s["stage"], s["pass"]) != label:
            raise ValueError(f"incomplete stage trace: expected {name}[{number}]")
        for key in ("copper", "airlines"):
            if not re.fullmatch("[0-9]{1,20}", s[key]) or int(s[key]) >= 2**64:
                raise ValueError("invalid " + key + " hash")


def first_stage(a, b, field):
    def label(s):
        return "end of trace" if s is None else f"{s['stage']}[{s['pass']}]"

    for x, y in itertools.zip_longest(a, b):
        if label(x) != label(y):
            return f"{label(x)} vs {label(y)}"
        if x[field] != y[field]:
            return label(x)
    return "agree"


def compare(a, b):
    if (a["dsn"], a["args"]) != (b["dsn"], b["args"]):
        return "unverified (input or rules differ)"
    left, right = a["diagnostics"], b["diagnostics"]
    keys = sorted(k for k in left.keys() | right.keys()
                  if k not in left or k not in right or left[k] != right[k])
    copper = first_stage(a["stages"], b["stages"], "copper")
    lines = first_stage(a["stages"], b["stages"], "airlines")
    session = "agree" if a["session"] == b["session"] else "different"
    if copper == lines == session == "agree" and not keys:
        return "agree"
    return (f"copper={copper}, airlines={lines}, session={session}, "
            f"diagnostics={','.join(keys) or 'agree'}")


def unique_object(pairs):
    """Reject ambiguous evidence before the JSON decoder discards the earlier value."""
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate key: {key}")
        result[key] = value
    return result


def matrix(folder, boards=BASELINES):
    """Report every board even if one runner or one board failed."""
    artifacts = {}
    for system, salt in itertools.product(SYSTEMS, SALTS):
        label = f"{system}-{salt}"
        try:
            data = json.loads((folder / f"{label}.json").read_text(encoding="utf-8"),
                              object_pairs_hook=unique_object)
            # Missing boards fail individually below. Keep the other comparisons.
            if (data["system"] != system or type(data["salt"]) is not int or data["salt"] != salt
                    or not isinstance(data["boards"], dict) or set(data["boards"]) - set(boards)):
                raise ValueError("wrong system, salt or board set")
            artifacts[label] = data["boards"]
        except (OSError, ValueError, KeyError, TypeError) as e:
            artifacts[label] = {board: {"error": str(e)} for board in boards}
    for board in boards:
        valid = {}
        for label, rows in artifacts.items():
            try:
                if board not in rows:
                    raise ValueError("missing board")
                validate(rows[board])
                valid[label] = rows[board]
            except (ValueError, KeyError, TypeError) as e:
                yield f"{board} {label} unverified ({e})"
        for x, y in itertools.combinations(valid, 2):
            yield f"{board} {x} vs {y} {compare(valid[x], valid[y])}"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    capture = commands.add_parser("record")
    capture.add_argument("router")
    capture.add_argument("folder", type=Path)
    capture.add_argument("system", choices=SYSTEMS)
    capture.add_argument("salt", type=int, choices=SALTS)
    commands.add_parser("compare").add_argument("folder", type=Path)
    args = parser.parse_args()
    if args.command == "compare":
        failed = False
        for line in matrix(args.folder):
            print("    " + line.replace("\n", " "))
            failed |= not line.endswith(" agree")
        return int(failed)
    rows = {}
    with tempfile.TemporaryDirectory() as work:
        for board in BASELINES:
            try:
                rows[board] = record(args.router, args.folder / (board + ".dsn"), args.salt, work)
                validate(rows[board])
            except (OSError, ValueError, KeyError, TypeError) as e:
                rows[board] = {"error": str(e)}
    Path(f"{args.system}-{args.salt}.json").write_text(
        json.dumps({"system": args.system, "salt": args.salt, "boards": rows},
                   sort_keys=True, indent=2, allow_nan=False) + "\n", encoding="utf-8")
    return int(any("error" in row for row in rows.values()))


if __name__ == "__main__":
    raise SystemExit(main())
