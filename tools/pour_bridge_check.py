#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Fail-closed KiCad 10.0.9 DRC completeness, physical diff, and pour-island accounting.

Mirrors the measured KiCad 10.0.9 reporting limits (499 for clearance and
unconnected_items, 199 for every other DRC type across error + warning
severities combined) and evaluates before-vs-after refill island pad accounting
for `--pour-bridges` sweeps and regression tests.
"""
from __future__ import annotations

from collections import Counter
from dataclasses import dataclass, field
from decimal import Decimal
import hashlib
import json
import os
import re
import subprocess
from typing import Any

KICAD_REQUIRED_PREFIX = "10.0.9"
DRC_TYPE_CAP = 199
CLEARANCE_CAP = 499
OPEN_CAP = 499
DRC_LIMITS = {"clearance": CLEARANCE_CAP, "unconnected_items": OPEN_CAP}

ALLOWED_INCLUDED_SEVERITIES = frozenset({"error", "warning", "exclusion", "ignore"})
REQUIRED_SEVERITIES = frozenset({"error", "warning"})
INCOMPLETE_FLAGS = (
    "truncated",
    "drc_truncated",
    "incomplete",
    "malformed",
    "missing",
    "timed_out",
    "error",
    "saturated",
    "refusal_code",
    "unconnected_truncated",
)
_SCALE = {"mm": 1_000_000, "mils": 25_400, "in": 25_400_000, "nm": 1}
_UUID_RE = re.compile(r"(?i)(?:uuid\s*[:=]?\s*)?\{?\b[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}\b\}?")


def sha256_file(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def drc_limit(kind: str) -> int:
    return DRC_LIMITS.get(kind, DRC_TYPE_CAP)


def _norm_text(value: Any) -> str:
    if not isinstance(value, str) or not value.strip():
        raise ValueError("empty or invalid text")
    return " ".join(_UUID_RE.sub("", value.strip()).split())


def _to_nm(value: Any, scale: int) -> int:
    if type(value) not in (int, float, Decimal):
        raise ValueError("invalid coordinate")
    num = Decimal(str(value))
    if not num.is_finite() or num.copy_abs() > 10**15:
        raise ValueError("coordinate out of range")
    if num.is_zero() or num.adjusted() < -9:
        return 0
    a, b = num.as_integer_ratio()
    return (-1 if a < 0 else 1) * ((2 * abs(a) * scale + b) // (2 * b))


def _finding_key(row: dict[str, Any], scale: int) -> tuple[Any, ...]:
    kind = _norm_text(row["type"])
    sev = _norm_text(row["severity"]).lower()
    if sev not in ("error", "warning"):
        raise ValueError(f"invalid severity: {sev}")
    items = row["items"]
    if not isinstance(items, list) or not items:
        raise ValueError("missing items")
    objs = []
    for item in items:
        desc = _norm_text(item["description"])
        pos = item["pos"]
        xy = (_to_nm(pos["x"], scale), _to_nm(pos["y"], scale))
        layers = item.get("layers", [])
        if isinstance(layers, str):
            layers = [layers]
        if "layer" in item:
            layers = list(layers) + [item["layer"]]
        objs.append((desc, tuple(sorted({_norm_text(x) for x in layers})), xy))
    row_layers = row.get("layers", [])
    if isinstance(row_layers, str):
        row_layers = [row_layers]
    if "layer" in row:
        row_layers = list(row_layers) + [row["layer"]]
    return (kind, sev, tuple(sorted({_norm_text(x) for x in row_layers})), tuple(sorted(objs)))


@dataclass
class DrcCheckResult:
    verdict: str  # "clean", "new", "unknown"
    complete: bool
    kicad_version: str
    reasons: list[str] = field(default_factory=list)
    capped_types: list[str] = field(default_factory=list)
    before_errors: int = 0
    before_warnings: int = 0
    after_errors: int = 0
    after_warnings: int = 0
    unconnected_before: int | None = None
    unconnected_after: int | None = None
    new_errors: list[dict[str, Any]] = field(default_factory=list)
    new_warnings: list[dict[str, Any]] = field(default_factory=list)

    @property
    def passes(self) -> bool:
        return self.complete and self.verdict == "clean" and not self.new_errors and not self.new_warnings


def _validate_single_drc(report: Any, side: str, reasons: list[str], capped: list[str]) -> tuple[str, list[tuple[Any, ...]], int | None]:
    if not isinstance(report, dict):
        reasons.append(f"{side} missing or non-object report")
        return "", [], None
    for flag in INCOMPLETE_FLAGS:
        if report.get(flag):
            reasons.append(f"{side} flagged {flag}")
    if report.get("complete", True) is not True:
        reasons.append(f"{side} complete=false")
    if report.get("status", "ok") not in ("ok", "complete"):
        reasons.append(f"{side} incomplete status")
    ver = str(report.get("kicad_version", ""))
    if not (ver == KICAD_REQUIRED_PREFIX or ver.startswith(KICAD_REQUIRED_PREFIX + "-") or ver.startswith(KICAD_REQUIRED_PREFIX + "+")):
        reasons.append(f"{side} unsupported kicad_version '{ver}'")
    inc = report.get("included_severities")
    if inc is not None:
        if not isinstance(inc, list) or not all(isinstance(x, str) for x in inc):
            reasons.append(f"{side} invalid included_severities")
        else:
            inc_set = set(inc)
            if not (REQUIRED_SEVERITIES <= inc_set <= ALLOWED_INCLUDED_SEVERITIES):
                reasons.append(f"{side} incomplete severity scope ({sorted(inc_set)})")
    ignored = report.get("ignored_checks")
    if isinstance(ignored, list):
        for entry in ignored:
            if isinstance(entry, dict) and entry.get("key") == "unconnected_items":
                reasons.append(f"{side} ignored unconnected_items")
    try:
        scale = _SCALE[report["coordinate_units"]]
        viols = report["violations"]
        opens = report["unconnected_items"]
        if not isinstance(viols, list) or not isinstance(opens, list):
            raise ValueError("violations or unconnected_items not a list")
        keys = [_finding_key(v, scale) for v in viols]
        for u in opens:
            _finding_key(u, scale)
    except (KeyError, TypeError, ValueError, ArithmeticError) as exc:
        reasons.append(f"{side} malformed report ({exc})")
        return ver, [], None

    counts = Counter(k[0] for k in keys)
    for kind, count in sorted(counts.items()):
        lim = drc_limit(kind)
        if count >= lim:
            capped.append(f"{side}:{kind}({count}>={lim})")
            reasons.append(f"{side} saturated {kind} ({count} >= {lim})")
    if len(opens) >= OPEN_CAP:
        capped.append(f"{side}:unconnected_items({len(opens)}>={OPEN_CAP})")
        reasons.append(f"{side} saturated unconnected_items ({len(opens)} >= {OPEN_CAP})")
    return ver, keys, len(opens)


def compare_drc_reports(before: Any, after: Any) -> DrcCheckResult:
    """Compare raw KiCad 10.0.9 DRC JSON reports fail-closed across errors and warnings."""
    reasons: list[str] = []
    capped: list[str] = []
    _, before_keys, before_opens = _validate_single_drc(before, "before", reasons, capped)
    after_ver, after_keys, after_opens = _validate_single_drc(after, "after", reasons, capped)

    b_err = sum(1 for k in before_keys if k[1] == "error")
    b_warn = sum(1 for k in before_keys if k[1] == "warning")
    a_err = sum(1 for k in after_keys if k[1] == "error")
    a_warn = sum(1 for k in after_keys if k[1] == "warning")

    extra = Counter(after_keys) - Counter(before_keys)
    new_errors: list[dict[str, Any]] = []
    new_warnings: list[dict[str, Any]] = []
    for key, mult in sorted(extra.items()):
        entry = {"type": key[0], "severity": key[1], "count": mult, "layers": list(key[2]), "items": [o[0] for o in key[3]]}
        if key[1] == "error":
            new_errors.append(entry)
        else:
            new_warnings.append(entry)

    complete = len(reasons) == 0
    if not complete:
        verdict = "unknown"
    elif new_errors or new_warnings:
        verdict = "new"
        reasons.append(f"{len(new_errors)} new error type(s), {len(new_warnings)} new warning type(s)")
    else:
        verdict = "clean"

    return DrcCheckResult(
        verdict=verdict,
        complete=complete,
        kicad_version=after_ver,
        reasons=reasons,
        capped_types=capped,
        before_errors=b_err,
        before_warnings=b_warn,
        after_errors=a_err,
        after_warnings=a_warn,
        unconnected_before=before_opens,
        unconnected_after=after_opens,
        new_errors=new_errors,
        new_warnings=new_warnings,
    )


def summarize_island_accounting(pour_bridges_report: dict[str, Any]) -> dict[str, Any]:
    """Verify before-vs-after refill island pad accounting from `--report` JSON."""
    before = pour_bridges_report.get("before_islands") or {}
    after = pour_bridges_report.get("after_islands") or {}
    per_net: dict[str, Any] = {}
    lost_connections: list[dict[str, Any]] = []
    open_pad_groups: list[dict[str, Any]] = []

    for net in sorted(set(before.keys()) | set(after.keys())):
        b_isls = [i for i in before.get(net, []) if i.get("pads")]
        a_isls = [i for i in after.get(net, []) if i.get("pads")]
        after_group = {}
        for idx, isl in enumerate(a_isls):
            for pad in isl["pads"]:
                after_group[pad] = idx
        for isl in b_isls:
            pads = isl["pads"]
            groups = {after_group.get(p) for p in pads}
            if len(groups) > 1 or None in groups:
                lost_connections.append({"net": net, "pads": pads, "after_groups": sorted(str(g) for g in groups)})
        net_opens = []
        if len(a_isls) > 1:
            primary_pads = a_isls[0]["pads"]
            for isl in a_isls[1:]:
                entry = {
                    "net": net,
                    "primary_island_pads": primary_pads,
                    "open_island_pads": isl["pads"],
                    "fill_count": isl.get("fill_count", 0),
                    "cause": isl.get("cause", ""),
                }
                net_opens.append(entry)
                open_pad_groups.append(entry)
        per_net[net] = {
            "before_pad_islands": len(b_isls),
            "after_pad_islands": len(a_isls),
            "connections_gained": max(0, len(b_isls) - len(a_isls)),
            "before_total_fills": sum(i.get("fill_count", 0) for i in before.get(net, [])),
            "after_total_fills": sum(i.get("fill_count", 0) for i in after.get(net, [])),
            "remaining_open_islands": net_opens,
        }

    return {
        "per_net": per_net,
        "connections_lost": len(lost_connections),
        "lost_details": lost_connections,
        "remaining_open_count": len(open_pad_groups),
        "remaining_open_islands": open_pad_groups,
        "all_opens_explained": all(bool(o["cause"].strip()) for o in open_pad_groups),
    }


def run_kicad_drc_checked(kicad_cli: str, pcb_path: str, drc_out: str, *, save_board: bool = True) -> dict[str, Any]:
    """Run live KiCad 10.0.9 refill + DRC with fail-closed validation."""
    cmd = [kicad_cli, "pcb", "drc", "--refill-zones", "--all-track-errors", "--severity-all", "--format", "json", "--units", "mm"]
    if save_board:
        cmd.append("--save-board")
    cmd += ["--output", drc_out, pcb_path]
    proc = subprocess.run(cmd, capture_output=True, text=True, check=False)
    if proc.returncode != 0:
        raise RuntimeError(f"kicad-cli exited {proc.returncode}: {(proc.stderr or proc.stdout).strip()}")
    if not os.path.isfile(drc_out):
        raise RuntimeError(f"kicad-cli did not create DRC report: {drc_out}")
    with open(drc_out, encoding="utf-8") as fh:
        data = json.load(fh)
    reasons: list[str] = []
    capped: list[str] = []
    _validate_single_drc(data, "drc", reasons, capped)
    if reasons:
        raise RuntimeError("Incomplete KiCad DRC report: " + "; ".join(reasons))
    return data
