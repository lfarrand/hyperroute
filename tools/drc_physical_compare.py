# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Compare raw KiCad JSON before reducing it to roundtrip statistics.

Single source of truth for measured KiCad 10.0.9 DRC limits, report completeness,
physical finding comparison, and saved-comparison reading across tools/ and
kicad_plugin/.

Use both error and warning severities. Gate on ci_pass / passes_gate, never on an
empty new_violations list. Connectivity floors still need their own check.
"""
from __future__ import annotations

from collections import Counter
from dataclasses import asdict, dataclass, field
from decimal import Decimal
from enum import Enum
import json
import re

# Measured on live KiCad 10.0.9 (isolated undersized tracks and clearance pairs):
# clearance and unconnected_items stop at 499; every other DRC type stops at 199
# across both error and warning severities combined. No truncation flag distinguishes
# the exact boundary from a longer list, so reaching a limit marks the report unknown.
KICAD_LIMITS_VERSION = "10.0.9"
DRC_TYPE_CAP = 199
CLEARANCE_CAP = 499
OPEN_CAP = 499
DRC_LIMITS = {"clearance": CLEARANCE_CAP, "unconnected_items": OPEN_CAP}

_ALLOWED_INCLUDED_SEVERITIES = frozenset({"error", "warning", "exclusion", "ignore"})
_REQUIRED_SEVERITIES = frozenset({"error", "warning"})
_INCOMPLETE_FLAGS = (
    "truncated", "drc_truncated", "incomplete", "malformed", "missing",
    "timed_out", "error", "saturated", "refusal_code", "unconnected_truncated",
)
_SCALE = {"mm": 1_000_000, "mils": 25_400, "in": 25_400_000, "nm": 1}
# KiCad formats length labels with four decimals in mm/in and two in mils.
# Compare intersecting display intervals across units, positions at full precision.
_LABEL_STEP_NM = {"mm": 100, "in": 2540, "mils": 254, "nm": 1}
_UUID = re.compile(r"(?i)(?:uuid\s*[:=]?\s*)?\{?\b[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}\b\}?")
_LENGTH = re.compile(r", length (\d+(?:\.\d+)?) (mm|mils|in|nm)$")


def drc_limit(kind):
    """Measured KiCad 10.0.9 per-list reporting limit for `kind`."""
    return DRC_LIMITS.get(kind, DRC_TYPE_CAP)


def physical_signature(key):
    """Serialize a Finding.physical_key to the canonical physical signature string."""
    return key[0] + "|" + json.dumps(key[1:], separators=(",", ":"))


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
    capped_types: list[str] = field(default_factory=list)
    new_indices: list[int] = field(default_factory=list)
    existing_indices: list[int] = field(default_factory=list)
    resolved_indices: list[int] = field(default_factory=list)

    @property
    def verdict(self):
        return self.new_physical_verdict

    @property
    def clean(self):
        return self.new_physical_verdict == Verdict.CLEAN

    @property
    def ci_pass(self):
        return self.clean

    def audit_dict(self):
        return {
            "old_uuid_verdict": self.old_uuid_verdict.value,
            "new_physical_verdict": self.new_physical_verdict.value,
            "reasons": list(self.reasons),
            "capped_types": list(self.capped_types),
        }

    def as_dict(self):
        return dict(asdict(self), clean=self.clean, ci_pass=self.ci_pass)


@dataclass
class DrcEvidence:
    """Unified physical DRC evidence returned to every result reader and gate."""
    verdict: Verdict
    count: int | None
    new_violations: list | None
    capped_types: list[str]
    reasons: list[str]
    audit: dict | None = None
    legacy_signature_only: bool = False
    qualified: bool = False
    legacy_floor: int | None = None

    @property
    def clean(self):
        return self.verdict == Verdict.CLEAN

    @property
    def unknown(self):
        return self.verdict == Verdict.UNKNOWN

    @property
    def capped(self):
        return bool(self.capped_types)

    @property
    def passes_gate(self):
        return self.qualified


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


def _unwrap_raw(report):
    """Return `(outer_summary_or_None, raw_report)` without masking missing/invalid dicts."""
    if not isinstance(report, dict):
        return None, report
    if "physical_report" in report:
        return report, report["physical_report"]
    return None, report


def _check_severities(raw, side, reasons):
    if "included_severities" not in raw:
        reasons.append(f"{side} report is missing included_severities")
        return
    sevs = raw["included_severities"]
    if (not isinstance(sevs, list)
            or not all(isinstance(s, str) for s in sevs)
            or not (_REQUIRED_SEVERITIES <= set(sevs) <= _ALLOWED_INCLUDED_SEVERITIES)):
        reasons.append(f"{side} report does not cover errors and warnings")


def read_report(report, side, reasons, caps, previous, observed):
    """Validate one raw KiCad DRC report (or `drc_summary` wrapper) under the shared rule.

    Returns `(findings_or_None, connectivity_or_None)`. Populates `reasons` and `caps`
    whenever the report is missing, malformed, missing severity scope, from an unverified
    KiCad version, flagged incomplete/truncated, or at any measured KiCad 10.0.9 limit.
    """
    initial = len(reasons)
    findings = []
    connectivity = None
    try:
        if not isinstance(report, dict):
            raise ValueError("no report")
        outer, raw = _unwrap_raw(report)
        if not isinstance(raw, dict):
            raise ValueError("invalid report")
        if "kicad_version" in raw and raw["kicad_version"] != KICAD_LIMITS_VERSION:
            reasons.append(f"{side} has unverified KiCad limits")
        sources = (outer, raw) if outer is not None and outer is not raw else (raw,)
        for source in sources:
            if (source.get("complete", True) is not True
                    or source.get("status", "ok") not in ("ok", "complete")
                    or any(source.get(flag) for flag in _INCOMPLETE_FLAGS)):
                detail = f" ({source['error']})" if source.get("error") else ""
                reasons.append(f"{side} report is incomplete{detail}")
        _check_severities(raw, side, reasons)
        incomplete = len(reasons) > initial
        scale = _SCALE[raw["coordinate_units"]]
        rows = raw["violations"]
        opens = raw["unconnected_items"]
        if not isinstance(rows, list) or not isinstance(opens, list):
            raise ValueError("invalid finding lists")
        for row in rows:
            findings.append(_finding(row, scale, previous, observed))
        for item in opens:
            _finding(item, scale, {}, {})
        counts = Counter(f.physical_key[0] for f in findings)
        counts["unconnected_items"] += len(opens)
        if "schematic_parity" in raw and isinstance(raw["schematic_parity"], list):
            if len(raw["schematic_parity"]) >= drc_limit("schematic_parity"):
                counts["schematic_parity"] += len(raw["schematic_parity"])
        side_capped = False
        for kind, count in sorted(counts.items()):
            if count >= drc_limit(kind):
                caps.add(kind)
                side_capped = True
                reasons.append(f"{side} reached the {kind} limit ({count})")
        open_capped = len(opens) >= drc_limit("unconnected_items") or bool(raw.get("unconnected_truncated"))
        if outer is not None and outer.get("unconnected_truncated"):
            open_capped = True
        connectivity = Connectivity(len(opens), None if (open_capped or incomplete or side_capped) else len(opens))
        return findings, connectivity
    except (KeyError, TypeError, ValueError, ArithmeticError, AttributeError) as exc:
        reasons.append(f"{side} report is missing or invalid ({exc})")
        return None, None


def _read(report, side, reasons, previous, observed):
    """Backward-compatible wrapper returning `(findings_list, connectivity)`."""
    caps = set()
    findings, connectivity = read_report(report, side, reasons, caps, previous, observed)
    return (findings if findings is not None else []), connectivity


def compare_reports(before, after):
    """Compare two decoded KiCad DRC reports (or `drc_summary` wrappers) using one shared rule.

    Observations on incomplete inputs are diagnostic only; any completeness, severity,
    version, or KiCad 10.0.9 list-limit violation yields `Verdict.UNKNOWN`.
    """
    reasons = []
    caps = set()
    lengths = {}
    first, start = read_report(before, "input", reasons, caps, {}, lengths)
    last, end = read_report(after, "output", reasons, caps, lengths, {})

    if first is None or last is None:
        return Comparison(
            Verdict.UNKNOWN,
            Verdict.UNKNOWN,
            reasons,
            first or [],
            last or [],
            [],
            [],
            {"before": start, "after": end},
            capped_types=sorted(caps),
        )

    # Reproduce the old error-only gate, including its UUID fallback and multiplicity.
    def signatures(rows):
        return Counter(f.uuid_signature for f in rows if f.physical_key[1] == "error")

    old = list((signatures(last) - signatures(first)).elements())

    # Cancel earliest matching occurrences from before against after (retaining excess rows).
    remaining_before = Counter(f.physical_key for f in first)
    existing_indices = []
    new_indices = []
    new = []
    for index, finding in enumerate(last):
        key = finding.physical_key
        if remaining_before[key]:
            remaining_before[key] -= 1
            existing_indices.append(index)
        else:
            new_indices.append(index)
            new.append(finding)

    remaining_after = Counter(f.physical_key for f in last)
    resolved_indices = []
    for index, finding in enumerate(first):
        key = finding.physical_key
        if remaining_after[key]:
            remaining_after[key] -= 1
        else:
            resolved_indices.append(index)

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
    return Comparison(
        Verdict.NEW if old else Verdict.CLEAN,
        verdict,
        reasons,
        first,
        last,
        new,
        old,
        {"before": start, "after": end},
        capped_types=sorted(caps),
        new_indices=new_indices,
        existing_indices=existing_indices,
        resolved_indices=resolved_indices,
    )


def _is_nonneg_int(value):
    return type(value) is int and value >= 0


def _capped_from_counts(counts):
    if not isinstance(counts, dict):
        return []
    return sorted(
        k for k, n in counts.items()
        if isinstance(k, str) and k and type(n) is int and n >= drc_limit(k)
    )


def capped_types_for_report(drc_report, *, check_unconnected=False):
    """Return sorted categories that reached KiCad 10.0.9's measured reporting limit."""
    if not isinstance(drc_report, dict):
        return []
    _, raw = _unwrap_raw(drc_report)
    caps = set()
    if isinstance(raw, dict) and isinstance(raw.get("violations"), list):
        counts = Counter(str(v.get("type", "")) for v in raw["violations"] if isinstance(v, dict))
        for kind, count in counts.items():
            if kind and count >= drc_limit(kind):
                caps.add(kind)
        opens = raw.get("unconnected_items")
        if check_unconnected and isinstance(opens, list) and len(opens) >= drc_limit("unconnected_items"):
            caps.add("unconnected_items")
    else:
        vtypes = drc_report.get("violation_types")
        if isinstance(vtypes, dict):
            caps.update(_capped_from_counts(vtypes))
        elif isinstance(drc_report.get("signatures"), list):
            counts = Counter(
                s.split("|", 1)[0] for s in drc_report["signatures"] if isinstance(s, str) and s
            )
            caps.update(_capped_from_counts(counts))
    if check_unconnected and (drc_report.get("unconnected_truncated")
                              or (isinstance(raw, dict) and raw.get("unconnected_truncated"))):
        caps.add("unconnected_items")
    return sorted(caps)


def _extract_capped_flag(flag):
    if isinstance(flag, list):
        return sorted(str(x) for x in flag if isinstance(x, str) and x)
    return []


def evaluate_saved_drc(row, *, allow_legacy=False, records=False, verify_saved=False):
    """Read DRC evidence from any benchmark row, condensed history row, or saved comparison.

    Rules shared across every result reader:
    1. When raw/summary `drc` or `unrouted_baseline` reports are present, replay them through
       `compare_reports()`. When `verify_saved=True` and the replayed reports are clean, also
       verify that any saved `new_violations` / `drc_comparison` fields match the replay.
    2. When a condensed row carries `drc_comparison`, verify its verdict, `capped_types`,
       `reasons`, and `new_violations` consistency.
    3. When a row carries only archived signature-only counts (no raw reports and no
       `drc_comparison`), mark `legacy_signature_only=True, qualified=False`. By default
       (`allow_legacy=False`), current qualification treats signature-only records as `UNKNOWN`.
       With `allow_legacy=True` (for historical display/tables), valid integer counts are
       preserved while missing/null/truncated counts still evaluate to `UNKNOWN` (never `0`).
    """
    if not isinstance(row, dict):
        return DrcEvidence(
            verdict=Verdict.UNKNOWN,
            count=None,
            new_violations=None,
            capped_types=[],
            reasons=["result row is missing or invalid"],
        )

    # Case 1: Full row with baseline/routed DRC reports -> always replay physical comparison.
    if "drc" in row or "unrouted_baseline" in row:
        comp = compare_reports(row.get("unrouted_baseline"), row.get("drc"))
        audit = comp.audit_dict()
        if comp.verdict == Verdict.UNKNOWN:
            return DrcEvidence(
                verdict=Verdict.UNKNOWN,
                count=None,
                new_violations=None,
                capped_types=list(comp.capped_types),
                reasons=list(comp.reasons),
                audit=audit,
                legacy_signature_only=False,
                qualified=False,
            )
        if records:
            _, raw_after = _unwrap_raw(row.get("drc"))
            fresh = [raw_after["violations"][idx] for idx in comp.new_indices]
        else:
            fresh = [physical_signature(f.physical_key) for f in comp.new_violations]
        if verify_saved and comp.verdict == Verdict.CLEAN:
            # Cross-check saved summary fields when present so stale/tampered clean rows fail.
            inconsistencies = []
            if "new_violations" in row:
                saved = row["new_violations"]
                if saved is None:
                    inconsistencies.append("saved new_violations is null")
                elif isinstance(saved, list):
                    expected_sigs = [physical_signature(f.physical_key) for f in comp.new_violations]
                    if not records and saved != expected_sigs:
                        inconsistencies.append("saved new_violations differs from the reports")
                    elif records and len(saved) != len(fresh):
                        inconsistencies.append("saved new_violations count differs from the reports")
                elif _is_nonneg_int(saved):
                    if saved != len(fresh):
                        inconsistencies.append("saved new_violations count differs from the reports")
                else:
                    inconsistencies.append("saved new_violations has invalid type")
            if "drc_comparison" in row:
                saved_audit = row["drc_comparison"]
                if not isinstance(saved_audit, dict) or saved_audit != audit:
                    inconsistencies.append("saved drc_comparison differs from the reports")
            if row.get("drc_truncated"):
                inconsistencies.append("saved row marks DRC truncated")
            if inconsistencies:
                return DrcEvidence(
                    verdict=Verdict.UNKNOWN,
                    count=None,
                    new_violations=None,
                    capped_types=list(comp.capped_types),
                    reasons=list(comp.reasons) + inconsistencies,
                    audit=audit,
                    legacy_signature_only=False,
                    qualified=False,
                )
        return DrcEvidence(
            verdict=comp.verdict,
            count=len(fresh),
            new_violations=fresh,
            capped_types=[],
            reasons=list(comp.reasons),
            audit=audit,
            legacy_signature_only=False,
            qualified=(comp.verdict == Verdict.CLEAN),
        )

    # Case 2: Condensed row carrying a saved `drc_comparison` block.
    if "drc_comparison" in row:
        saved_audit = row.get("drc_comparison")
        if not isinstance(saved_audit, dict):
            return DrcEvidence(
                verdict=Verdict.UNKNOWN,
                count=None,
                new_violations=None,
                capped_types=_extract_capped_flag(row.get("drc_truncated")),
                reasons=["saved drc_comparison is missing or invalid"],
            )
        v_str = saved_audit.get("new_physical_verdict")
        capped = saved_audit.get("capped_types")
        reasons = saved_audit.get("reasons")
        if (v_str not in ("clean", "new", "unknown")
                or not isinstance(capped, list)
                or not isinstance(reasons, list)):
            return DrcEvidence(
                verdict=Verdict.UNKNOWN,
                count=None,
                new_violations=None,
                capped_types=_extract_capped_flag(row.get("drc_truncated")),
                reasons=["saved drc_comparison is malformed"],
                audit=saved_audit,
            )
        trunc_flag = row.get("drc_truncated")
        all_caps = sorted(set(str(c) for c in capped if isinstance(c, str) and c)
                          | set(_extract_capped_flag(trunc_flag)))
        vtypes = row.get("violation_types")
        if isinstance(vtypes, dict):
            all_caps = sorted(set(all_caps) | set(_capped_from_counts(vtypes)))
        if v_str == "unknown" or all_caps or bool(trunc_flag):
            return DrcEvidence(
                verdict=Verdict.UNKNOWN,
                count=None,
                new_violations=None,
                capped_types=all_caps,
                reasons=list(reasons) or ["physical DRC verdict is unknown"],
                audit=saved_audit,
                legacy_signature_only=False,
                qualified=False,
            )
        if "new_violations" not in row or row["new_violations"] is None:
            return DrcEvidence(
                verdict=Verdict.UNKNOWN,
                count=None,
                new_violations=None,
                capped_types=all_caps,
                reasons=list(reasons) + ["saved new_violations is missing or null"],
                audit=saved_audit,
            )
        saved_new = row["new_violations"]
        if isinstance(saved_new, list):
            if not all(isinstance(s, str) and s for s in saved_new):
                return DrcEvidence(
                    verdict=Verdict.UNKNOWN, count=None, new_violations=None,
                    capped_types=all_caps, reasons=["invalid signature entry in new_violations"],
                    audit=saved_audit,
                )
            n = len(saved_new)
            new_list = list(saved_new)
        elif _is_nonneg_int(saved_new):
            n = saved_new
            new_list = None
        else:
            return DrcEvidence(
                verdict=Verdict.UNKNOWN, count=None, new_violations=None,
                capped_types=all_caps, reasons=["invalid new_violations value"],
                audit=saved_audit,
            )
        if (v_str == "clean" and n != 0) or (v_str == "new" and n <= 0):
            return DrcEvidence(
                verdict=Verdict.UNKNOWN, count=None, new_violations=None,
                capped_types=all_caps,
                reasons=list(reasons) + ["saved new_violations disagrees with physical verdict"],
                audit=saved_audit,
            )
        if vtypes is not None:
            if (not isinstance(vtypes, dict)
                    or not all(isinstance(k, str) and k and _is_nonneg_int(v) for k, v in vtypes.items())
                    or sum(vtypes.values()) != n):
                return DrcEvidence(
                    verdict=Verdict.UNKNOWN, count=None, new_violations=None,
                    capped_types=all_caps,
                    reasons=list(reasons) + ["saved violation_types disagrees with new_violations"],
                    audit=saved_audit,
                )
        return DrcEvidence(
            verdict=Verdict(v_str),
            count=n,
            new_violations=new_list,
            capped_types=[],
            reasons=list(reasons),
            audit=saved_audit,
            legacy_signature_only=False,
            qualified=(v_str == "clean"),
        )

    # Case 3: Archived / signature-only row without raw reports or `drc_comparison`.
    trunc_flag = row.get("drc_truncated")
    vtypes = row.get("violation_types")
    all_caps = sorted(set(_extract_capped_flag(trunc_flag)) | set(_capped_from_counts(vtypes)))
    if "new_violations" not in row or row["new_violations"] is None:
        return DrcEvidence(
            verdict=Verdict.UNKNOWN,
            count=None,
            new_violations=None,
            capped_types=all_caps,
            reasons=["missing or null new_violations"],
            legacy_signature_only=True,
            qualified=False,
        )
    if bool(trunc_flag) or all_caps:
        floor = None
        if allow_legacy:
            saved_new = row["new_violations"]
            if isinstance(saved_new, list) and saved_new and all(isinstance(s, str) and s for s in saved_new):
                floor = len(saved_new)
            elif _is_nonneg_int(saved_new) and saved_new > 0:
                floor = saved_new
        return DrcEvidence(
            verdict=Verdict.UNKNOWN,
            count=None,
            new_violations=None,
            capped_types=all_caps,
            reasons=["DRC report reached a reporting limit or was truncated"],
            legacy_signature_only=True,
            qualified=False,
            legacy_floor=floor,
        )
    saved_new = row["new_violations"]
    if isinstance(saved_new, list):
        if not all(isinstance(s, str) and s for s in saved_new):
            return DrcEvidence(
                verdict=Verdict.UNKNOWN, count=None, new_violations=None,
                capped_types=all_caps, reasons=["invalid signature entry in new_violations"],
                legacy_signature_only=True, qualified=False,
            )
        n = len(saved_new)
        new_list = list(saved_new)
    elif _is_nonneg_int(saved_new):
        n = saved_new
        new_list = None
    else:
        return DrcEvidence(
            verdict=Verdict.UNKNOWN, count=None, new_violations=None,
            capped_types=all_caps, reasons=["invalid new_violations value"],
            legacy_signature_only=True, qualified=False,
        )
    if vtypes is not None:
        if (not isinstance(vtypes, dict)
                or not all(isinstance(k, str) and k and _is_nonneg_int(v) for k, v in vtypes.items())
                or sum(vtypes.values()) != n):
            return DrcEvidence(
                verdict=Verdict.UNKNOWN, count=None, new_violations=None,
                capped_types=all_caps, reasons=["saved violation_types disagrees with new_violations"],
                legacy_signature_only=True, qualified=False,
            )
    if not allow_legacy:
        return DrcEvidence(
            verdict=Verdict.UNKNOWN,
            count=None,
            new_violations=None,
            capped_types=[],
            reasons=["archived signature-only DRC record lacks physical comparison evidence"],
            legacy_signature_only=True,
            qualified=False,
        )
    return DrcEvidence(
        verdict=Verdict.NEW if n > 0 else Verdict.CLEAN,
        count=n,
        new_violations=new_list,
        capped_types=[],
        reasons=[],
        audit=None,
        legacy_signature_only=True,
        qualified=False,
    )
