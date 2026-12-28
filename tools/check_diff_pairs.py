#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare HyperRoute pair intent with a private KiCad 10.0.9 gap test (item 447)."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import uuid

from kicad_roundtrip import run_hidden
from review_record import _parse_dru_sexpr

VERSION = "10.0.9"
GAP = "diff_pair_gap_out_of_range"
LIMIT = "(constraint diff_pair_gap (min 0.4mm))"
ERRORS = (OSError, ValueError, KeyError, TypeError, subprocess.SubprocessError)


def command(args, **kwargs):
    result = run_hidden(args, capture_output=True, timeout=120, **kwargs)
    if result.returncode:
        raise ValueError((result.stderr or result.stdout).decode("utf-8", "replace").strip()
                         or f"{args[0]} returned {result.returncode}")
    return result.stdout.decode("utf-8").strip()


def candidates(inventory):
    """Keep both sources. Add candidates for KiCad without changing the native name matcher."""
    nets = set(inventory["nets"])
    rows = [dict(pair) for pair in inventory["pairs"]]
    known = {(p["net_p"], p["net_n"]) for p in rows}

    def add(stem, pos, neg, digits=""):
        p, n = stem + pos + digits, stem + neg + digits
        if (p, n) not in known:
            known.add((p, n))
            rows.append(dict(net_p=p, net_n=n, name=stem + digits, source="candidate", convention=pos + "/" + neg))

    for name in sorted(nets):
        # Look from either leg so a lone negative leg can identify its missing mate.
        # A lone _DP has two possible mates. If either exists, the negative
        # legs below supply all real matches, including a shared positive leg.
        if name.endswith("DP") and {name[:-1] + "N", name[:-1] + "M"} & nets:
            continue
        for pos, neg in (("_POS", "_NEG"), ("_pos", "_neg"), ("_DP", "_DN"),
                         ("DP", "DM"), ("_T", "_C"), ("_t", "_c")):
            if name.endswith(pos):
                add(name[:-len(pos)], pos, neg)
            elif name.endswith(neg):
                add(name[:-len(neg)], pos, neg)
        match = re.fullmatch(r"(.*?)([PpNn+-])([0-9]*)", name)
        if match:
            stem, sign, digits = match.groups()
            pos, neg = "+-" if sign in "+-" else ("pn" if sign.islower() else "PN")
            # Avoid a missing-mate warning for every word that ends in n.
            if digits or stem.endswith("_") or sign in "+-" or {stem + pos, stem + neg} <= nets:
                add(stem, pos, neg, digits)
    for row in rows:
        key = row["net_p"], row["net_n"]
        row["missing"] = [name for name in key if name not in nets]
        row["recognition"] = "unknown"
        row["difference"] = "missing_mate" if row["missing"] else "unknown"
        row["rule_scope"] = []
    return sorted(rows, key=lambda r: (r["net_p"], r["net_n"], r["source"], r["name"]))


def quote(name):
    return json.dumps(name, ensure_ascii=False)


def board_text(pairs, gap_um):
    # Stable IDs let us check both tracks independently of DRC order and locality.
    lines = ['(kicad_pcb (version 20260206) (generator "pcbnew")',
             '(layers (0 "F.Cu" signal) (2 "B.Cu" signal) (25 "Edge.Cuts" user))',
             f'(gr_rect (start 0 0) (end 30 {5 * len(pairs) + 5}) (stroke (width 0.1) (type solid)) '
             '(fill no) (layer "Edge.Cuts"))']
    tracks = {}
    for i, pair in enumerate(pairs):
        for leg, name in enumerate(pair):
            y = 5 * (1 + i) + leg * (200 + gap_um) / 1000
            uid = str(uuid.UUID(int=2 * i + leg + 1, version=4))
            tracks[uid] = (pair, name)
            lines.append(f'(segment (start 3 {y}) (end 25 {y}) (width 0.2) (layer "F.Cu") '
                         f'(net {quote(name)}) (uuid "{uid}"))')
    return "\n".join(lines) + ")\n", tracks


def gap_hits(report, tracks):
    """A negative result needs evidence that KiCad checked both tracks with the exact names."""
    if report["kicad_version"] != VERSION or report["source"] != "gap.kicad_pcb":
        raise ValueError("Unexpected KiCad version or DRC source")
    seen, hits = set(), set()
    for violation in report["violations"]:
        kind = violation["type"]
        if kind == "track_dangling":
            continue
        if kind not in ("track_width", GAP):
            raise ValueError(f"Unexpected DRC violation: {kind}")
        items = violation["items"]
        ids = {item["uuid"] for item in items}
        if kind == "track_width":
            for item in items:
                uid = item["uuid"]
                if f'[{tracks[uid][1]}]' not in item["description"]:
                    raise ValueError("KiCad changed a track name")
                seen.add(uid)
        else:
            pairs = {tracks[uid][0] for uid in ids}
            if len(ids) != 2 or len(pairs) != 1:
                raise ValueError("The gap violation does not identify both mates")
            hits.update(pairs)
    if seen != tracks.keys():
        raise ValueError("Incomplete DRC track evidence")
    return hits


def probe(pairs, gap_um, rule):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        board, tracks = board_text(pairs, gap_um)
        (root / "gap.kicad_pcb").write_text(board, encoding="utf-8")
        (root / "gap.kicad_pro").write_text("{}", encoding="utf-8")
        # A width violation on every track proves that KiCad loaded the rules on
        # both passes. KiCad can return success when it discards a rule file.
        width = '(rule "width" (constraint track_width (min 0.3mm)))'
        (root / "gap.kicad_dru").write_text(f"(version 1)\n{width}\n{rule}\n", encoding="utf-8")
        command(["kicad-cli", "pcb", "drc", "--format", "json", "-o", "drc.json", "gap.kicad_pcb"], cwd=root)
        return gap_hits(json.loads((root / "drc.json").read_text(encoding="utf-8")), tracks)


def gap_rules(path):
    try:
        text = path.read_text(encoding="utf-8")
    except FileNotFoundError:
        return
    for rule in _parse_dru_sexpr(text):
        if not isinstance(rule, list) or rule[:1] != ["rule"]:
            continue
        fields = [f for f in rule[2:] if isinstance(f, list) and f]
        if not any(f[:2] == ["constraint", "diff_pair_gap"] for f in fields):
            continue
        scope = []
        for field in fields:
            if field[0] in ("condition", "layer", "severity"):
                key, value = field
                if key != "condition" and not getattr(value, "quoted", False):
                    scope.append(f"({key} {value})")
                else:
                    scope.append(f"({key} {quote(value)})")
        yield rule[1], rule.line, f'(rule "scope" {" ".join(scope)} {LIMIT})'


def check(board, router):
    inventory = json.loads(command([router, "--list-diff-pairs", "--", str(board)]))
    if inventory["schema_version"] != 1:
        raise ValueError("Unsupported pair inventory version")
    rows = candidates(inventory)
    report = dict(schema_version=1, kicad_version=None, control="unknown", pairs=rows, errors=[],
                  min_gap_um=400, test_gaps_um=[300, 500])
    keys = {(r["net_p"], r["net_n"]) for r in rows if not r["missing"] and r["net_p"] != r["net_n"]}
    stem = "HR_CONTROL"
    existing = {name.upper() for name in inventory["nets"]}
    while {stem + "_P", stem + "_N"} & existing:
        stem += "_"
    control = (stem + "_P", stem + "_N")
    pairs = [control] + sorted(keys)
    try:
        report["kicad_version"] = command(["kicad-cli", "version"])
        if report["kicad_version"] != VERSION:
            raise ValueError("The check requires KiCad " + VERSION)
        rule = f'(rule "recognition" {LIMIT})'
        narrow = probe(pairs, 300, rule)
        if control not in narrow:
            raise ValueError("KiCad missed the 0.30 mm control gap")
        wide = probe(pairs, 500, rule)
        if wide:
            raise ValueError("KiCad rejected a 0.50 mm gap")
    except ERRORS as error:
        report["errors"].append(str(error))
        return report

    report["control"] = "verified"
    for row in rows:
        key = row["net_p"], row["net_n"]
        if key not in keys:
            continue
        row["recognition"] = "yes" if key in narrow else "no"
        if row["source"] == "candidate":
            row["difference"] = "kicad_only" if key in narrow else "none"
        else:
            row["difference"] = "none" if key in narrow else "hyperroute_only"

    # Check each selector separately on the same F.Cu tracks. A final rule keeps
    # the positive control in scope even when the selector excludes every net.
    guard = f'''(rule "control" (condition "A.NetName == '{control[0]}' || A.NetName == '{control[1]}'") {LIMIT})'''
    try:
        for name, line, rule in gap_rules(board.with_suffix(".kicad_dru")):
            hits = None
            try:
                scoped = probe(pairs, 300, rule + "\n" + guard)
                if control not in scoped or not scoped <= narrow:
                    raise ValueError("Invalid gap control for the rule")
                hits = scoped
            except ERRORS as error:
                report["errors"].append(f"{name} (line {line}): {error}")
            for row in rows:
                key = row["net_p"], row["net_n"]
                result = "unknown"
                if hits is not None and key in narrow:
                    result = "included" if key in hits else "excluded"
                row["rule_scope"].append(dict(rule=name, line=line, result=result))
    except ERRORS as error:
        report["errors"].append(str(error))
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("board", type=Path)
    parser.add_argument("--router", required=True)
    args = parser.parse_args(argv)
    try:
        report = check(args.board, args.router)
    except ERRORS as error:
        print(error, file=sys.stderr)
        return 2
    print(json.dumps(report, indent=2))
    return 2 if report["errors"] else 0


if __name__ == "__main__":
    sys.exit(main())
