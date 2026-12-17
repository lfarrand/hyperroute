# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare a selected session with KiCad DRC under the original project rules."""

from collections import Counter
import json
from pathlib import Path
import re

import kicad_roundtrip as kr


def same_rules(source, *copies):
    """Check both the presence and the bytes of each companion file."""
    for ext in (".kicad_pro", ".kicad_dru"):
        paths = [Path(p).with_suffix(ext) for p in (source, *copies)]
        original = paths[0].read_bytes() if paths[0].exists() else None
        if any((p.read_bytes() if p.exists() else None) != original for p in paths[1:]):
            return False
    return True


def selected_changes(report):
    """Ignore refused requests and the nets of a discarded pass."""
    selected = {kr.plain_net_name(n) for n in report["escalated_nets"]}
    changes = {}
    for entry in report.get("escalation_report", {}).get("entries", []):
        name = kr.plain_net_name(entry["net_name"])
        if not entry["accepted"] or name not in selected:
            continue
        dims = {}
        for dim in ("width", "clearance", "via_diameter", "via_drill"):
            before = entry["original_" + dim + "_um"]
            after = entry["effective_" + dim + "_um"]
            if before != after:
                dims[dim] = [before, after]
        if dims:
            changes[name] = dims
    return changes


def attribute(violation, changes):
    """A dimension match explains an error. It never removes the error."""
    kind = violation["type"]
    nets = sorted({kr.plain_net_name(m[1]) for item in violation["items"]
                   if (m := kr._ITEM_NET.search(item["description"]))})
    related = [name for name in nets if name in changes]
    dim = {"track_width": "width", "clearance": "clearance"}.get(kind)
    actual = re.search(r"\bactual (\d+(?:\.\d+)?) mm\b", violation["description"])
    matches = []
    if dim and actual:
        um = float(actual[1]) * 1000
        # KiCad prints four decimal places in mm. Allow half of the last digit.
        for name in related:
            if dim in changes[name]:
                before, after = changes[name][dim]
                if after - 0.05 <= um < before and after < before:
                    matches.append(name)
    return {"type": kind, "description": violation["description"], "nets": nets,
            "changed_nets": related, "dimension": dim, "matches": matches,
            "cause": "disclosed-size" if matches else "rule-breach"}


def evaluate(row, tier, rules_match):
    """Keep the CLI result separate from the result of the native check."""
    report = row.get("router") or {}
    result = {"requested_tier": tier, "original_kicad_drc": "unchecked",
              "verdict": "incomplete", "exit_code": 2, "changes_um": {}, "findings": []}
    if not rules_match or "drc" not in row or "unrouted_baseline" not in row:
        return result
    for key in ("drc", "unrouted_baseline"):
        path = row[key].get("report")
        if not path or not Path(path).is_file():
            return result
        with open(path, encoding="utf-8") as f:
            errors = json.load(f).get("violations")
        if errors is None or [kr.violation_signature(v) for v in errors] != row[key].get("signatures"):
            return result
        if key == "drc":
            routed = errors
    fresh = kr.new_violations(row["drc"], row["unrouted_baseline"])
    if row.get("new_violations") != fresh:
        return result
    result["original_kicad_drc"] = "failed" if fresh else "passed"
    disclosed = "escalated_nets" in report and "used_fab_floor_escalation" in report
    if disclosed:
        result["changes_um"] = selected_changes(report)
    remaining = Counter(fresh)
    for violation in routed:
        signature = kr.violation_signature(violation)
        if remaining[signature]:
            remaining[signature] -= 1
            result["findings"].append(dict(attribute(violation, result["changes_um"]), signature=signature))
    if fresh or row.get("router_exit") == 3:
        result.update(verdict="drc-failed", exit_code=3)
    elif (disclosed and bool(report["used_fab_floor_escalation"]) == bool(report["escalated_nets"])
          and report.get("rule_checks", {}).get("requested_tier", tier) == tier
          and report.get("escalation_report", {}).get("fab_tier", tier) == tier
          and len(result["changes_um"]) == len(report["escalated_nets"])
          and not row.get("error") and not row.get("timed_out") and row.get("router_exit") in (0, 2)
          and not report.get("stopped_early") and not report.get("pins_not_found") and not report.get("connections_not_attempted")
          and report.get("connections") is not None and report["connections"] == report.get("connections_routed")
          and row.get("off_board", {}).get("router_agrees") is not False and row.get("score", {}).get("unconnected") == 0):
        result.update(verdict="complete-escalated" if result["changes_um"] else "complete-clean", exit_code=0)
    return result
