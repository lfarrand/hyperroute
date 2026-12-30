# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare raw KiCad JSON before reducing it to roundtrip statistics.

Use both error and warning severities. Gate on ci_pass, never on an empty
new_violations list. Connectivity floors still need their own check.
"""
from collections import Counter
from dataclasses import asdict, dataclass
from decimal import Decimal
from enum import Enum
import re

# Live 10.0.9, isolated undersized tracks. 210 / 501 tracks gave 199 width
# errors AND 199 dangling warnings each, with 209 / 499 opens respectively.
# No truncation flag distinguishes the exact boundary from a longer list.
DRC_TYPE_CAP = 199
OPEN_CAP = 499
_SCALE = {"mm": 1_000_000, "mils": 25_400, "in": 25_400_000, "nm": 1}
# KiCad formats length labels with four decimals in mm/in and two in mils.
# Compare intersecting display intervals across units, positions at full precision.
_LABEL_STEP_NM = {"mm": 100, "in": 2540, "mils": 254, "nm": 1}
_UUID = re.compile(r"(?i)(?:uuid\s*[:=]?\s*)?\{?\b[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}\b\}?")
_LENGTH = re.compile(r", length (\d+(?:\.\d+)?) (mm|mils|in|nm)$")


class Verdict(str, Enum):
    CLEAN = "clean"
    NEW = "new"
    UNKNOWN = "unknown"


@dataclass(frozen=True)
class Finding:
    physical_key: tuple
    uuids: tuple
    uuid_signature: str


@dataclass
class Connectivity:
    listed: int
    exact: int | None


@dataclass
class Comparison:
    old_uuid_verdict: Verdict
    new_physical_verdict: Verdict
    reasons: list[str]
    before: list[Finding]
    after: list[Finding]
    new_violations: list[Finding]
    old_new_signatures: list[str]
    connectivity: dict[str, Connectivity | None]

    @property
    def verdict(self):
        return self.new_physical_verdict

    @property
    def clean(self):
        return self.new_physical_verdict == Verdict.CLEAN

    @property
    def ci_pass(self):
        return self.clean

    def as_dict(self):
        return dict(asdict(self), clean=self.clean, ci_pass=self.ci_pass)


def _text(value):
    if not isinstance(value, str) or not value.strip():
        raise ValueError("empty or invalid text")
    return value.strip()


def _layers(record):
    names = record.get("layers", [])
    if isinstance(names, str):
        names = [names]
    if not isinstance(names, list):
        raise ValueError("invalid layers")
    if "layer" in record:
        names = names + [record["layer"]]
    return tuple(sorted({_text(name) for name in names}))


def _nm(value, scale):
    if type(value) not in (int, float, Decimal):
        raise ValueError("invalid coordinate")
    number = Decimal(str(value))
    if not number.is_finite() or number.copy_abs() > 10**15:
        raise ValueError("coordinate out of range")
    if number.is_zero() or number.adjusted() < -9:
        return 0
    # Integer ratios avoid dependence on the caller's decimal context.
    a, b = number.as_integer_ratio()
    return (-1 if a < 0 else 1) * ((2 * abs(a) * scale + b) // (2 * b))


def _position(record, scale):
    pos = record["pos"]
    return _nm(pos["x"], scale), _nm(pos["y"], scale)


def _description(text, position, previous, observed):
    text = _text(" ".join(_UUID.sub("", _text(text)).split()))
    match = _LENGTH.search(text)
    if not match:
        return text
    value, unit = match.groups()
    nm = _nm(Decimal(value), _SCALE[unit])
    base = text[:match.start()]
    key = base, position
    observed.setdefault(key, set()).add((nm, unit))
    # Rounding a rounded label again can move it across a boundary. A length
    # reported in two units can agree iff their display intervals overlap.
    candidates = [(abs(old - nm), old) for old, other in previous.get(key, ())
                  if unit != other and 2 * abs(old - nm) <= _LABEL_STEP_NM[unit] + _LABEL_STEP_NM[other]]
    if candidates:
        nm = min(candidates)[1]
    return f"{base}, length {nm} nm"


def _finding(row, scale, previous, observed):
    kind, severity = _text(row["type"]), _text(row["severity"]).lower()
    if severity not in ("error", "warning"):
        raise ValueError("invalid severity")
    if not isinstance(row["items"], list) or not row["items"]:
        raise ValueError("missing affected objects")
    objects, ids, evidence = [], [], []
    for item in row["items"]:
        description = item["description"]
        position = _position(item, scale)
        objects.append((_description(description, position, previous, observed), _layers(item), position))
        uid = _text(item["uuid"]) if "uuid" in item else None
        ids.append(uid or description)
        evidence.append(item.get("uuid"))
    location = _position(row, scale) if "pos" in row else ()
    key = kind, severity, _layers(row), location, tuple(sorted(objects))
    return Finding(key, tuple(evidence), "|".join([kind] + sorted(ids)))


def _read(report, side, reasons, previous, observed):
    initial = len(reasons)
    findings = []
    connectivity = None
    try:
        if not isinstance(report, dict):
            raise ValueError("missing report")
        for flag in ("truncated", "drc_truncated", "incomplete", "malformed", "missing",
                     "timed_out", "error", "saturated"):
            if report.get(flag):
                reasons.append(f"{side} {flag}")
        if report.get("complete", True) is not True or report.get("status", "ok") not in ("ok", "complete"):
            reasons.append(f"{side} incomplete status")
        if set(report.get("included_severities", ("error", "warning"))) != {"error", "warning"}:
            reasons.append(f"{side} incomplete severity scope")
        incomplete = len(reasons) > initial
        scale = _SCALE[report["coordinate_units"]]
        if not isinstance(report["violations"], list):
            raise ValueError("invalid violations")
        for row in report["violations"]:
            findings.append(_finding(row, scale, previous, observed))
        counts = Counter(f.physical_key[0] for f in findings)
        for kind, count in sorted(counts.items()):
            if count >= DRC_TYPE_CAP:
                reasons.append(f"{side} saturated {kind} ({count})")
        opens = report["unconnected_items"]
        if not isinstance(opens, list):
            raise ValueError("invalid unconnected_items")
        for row in opens:
            _finding(row, scale, {}, {})
        capped = len(opens) >= OPEN_CAP or report.get("unconnected_truncated")
        if capped:
            reasons.append(f"{side} incomplete unconnected_items ({len(opens)})")
        connectivity = Connectivity(len(opens), None if capped or incomplete else len(opens))
    except (KeyError, TypeError, ValueError, ArithmeticError, AttributeError) as exc:
        reasons.append(f"{side} malformed report ({exc})")
    return findings, connectivity


def compare_reports(before, after):
    """Compare decoded JSON. Observations on incomplete inputs are diagnostic only."""
    reasons = []
    lengths = {}
    first, start = _read(before, "before", reasons, {}, lengths)
    last, end = _read(after, "after", reasons, lengths, {})

    # Reproduce the old error-only gate, including its UUID fallback and multiplicity.
    def signatures(rows):
        return Counter(f.uuid_signature for f in rows if f.physical_key[1] == "error")

    old = list((signatures(last) - signatures(first)).elements())
    extra = Counter(f.physical_key for f in last) - Counter(f.physical_key for f in first)
    new = []
    # Cancel the earliest occurrences, retaining the actual excess rows as evidence.
    for finding in reversed(last):
        if extra[finding.physical_key]:
            new.append(finding)
            extra[finding.physical_key] -= 1
    new.reverse()
    verdict = Verdict.UNKNOWN if reasons else (Verdict.NEW if new else Verdict.CLEAN)
    if new:
        prior = {f.physical_key for f in first}
        changes = set()
        for f in new:
            if f.physical_key in prior:
                changes.add("increased multiplicity")
                continue
            # Classify differences by physical fields, independently of UUIDs.
            kind, severity, layers, pos, items = f.physical_key
            same_type = [key for key in prior if key[0] == kind]
            if not same_type:
                changes.add("new violation type")
                continue
            if any(key[1] != severity and key[2:] == f.physical_key[2:] for key in same_type):
                changes.add("severity changed")
            elif any(key[2] != layers and key[3:] == (pos, items) for key in same_type):
                changes.add("layers changed")
            elif any(tuple(o[:2] for o in key[4]) == tuple(o[:2] for o in items) for key in same_type):
                changes.add("position changed")
            else:
                changes.add("affected objects or layers changed")
        reasons.append(f"{len(new)} additional physical findings ({', '.join(sorted(changes))})")
    if old and not new:
        reasons.append("UUID-only change without additional physical findings")
    if new and not old:
        reasons.append("physical change missed by error-only UUID comparison")
    return Comparison(Verdict.NEW if old else Verdict.CLEAN, verdict, reasons, first, last,
                      new, old, {"before": start, "after": end})
