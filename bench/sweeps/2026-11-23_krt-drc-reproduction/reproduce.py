#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Reproduce and classify KRT corpus DRC violations (roadmap steps 08 and 13).

Separates:
  * stable physical violation identities (rule family, nets, item kinds/descriptions without
    transient UUIDs, coordinates to 0.002 mm) from KiCad UUID-only differences generated on
    every Specctra session import;
  * KiCad 10.0.8 zero-clearance type flips (`shorting_items` vs `clearance` with actual
    `0.0000 mm` on the same physical pair);
  * original-board vs stripped-board vs routed-board DRC at matched settings;
  * independent root causes on esp_prog, watchy, and ulx3s.

Sub-commands:
  compare   --unrouted U.drc.json --routed R.drc.json [--original O.drc.json]
            Print a JSON comparison of original, stripped, and routed violations.
  diff-runs --run-a A.routed.drc.json --base-a A.unrouted.drc.json
            --run-b B.routed.drc.json --base-b B.unrouted.drc.json
            Compare two routed DRC runs, separating stable matches, zero-clearance type
            flips, UUID-only differences, and true geometric deltas.
  verify-fixtures [--out DIR]
            Run KiCad DRC and `prepare()` DSN export checks on the synthetic reduced cases
            under `fixtures/` (requires KiCad 10 `pcbnew` and `kicad-cli`).
"""
import argparse
import hashlib
import json
import os
import re
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, "..", "..", ".."))
TOOLS = os.path.join(ROOT, "tools")
if TOOLS not in sys.path:
    sys.path.insert(0, TOOLS)

import kicad_roundtrip as kr  # noqa: E402

_NET_RE = re.compile(r"\[([^\]]*)\]")
_ACTUAL_RE = re.compile(r"actual\s+([0-9.]+)\s*mm")
_REQUIRED_RE = re.compile(r"\(([^;)]+?)\s+([0-9.]+)\s*mm;")
_LENGTH_RE = re.compile(r", length [\d.]+ mm")
_PAD_CLEARANCE_RE = re.compile(r"pad clearance\s+([0-9.]+)\s*mm")
_DSN_CLEARANCE_RE = re.compile(r"\(clearance\s+(?:[^()]|\([^()]*\))+\)")


def dsn_clearance_rules(dsn_text):
    """Return sorted unique `(clearance ...)` s-expressions present in a DSN file."""
    return sorted(set(_DSN_CLEARANCE_RE.findall(dsn_text)))


def dsn_has_clearance(dsn_text, um_value):
    """True if a DSN file declares an explicit `(clearance <um_value> ...)` rule."""
    pat = re.compile(rf"\(clearance\s+{re.escape(str(um_value))}(?:\s|\))")
    return pat.search(dsn_text) is not None


def raw_new_violations(routed_raw, unrouted_raw):
    """Return raw routed violation dicts not matched by UUID multiplicity in unrouted_raw."""
    rem = {}
    for x in unrouted_raw:
        s = kr.uuid_violation_signature(x)
        rem[s] = rem.get(s, 0) + 1
    out = []
    for x in routed_raw:
        s = kr.uuid_violation_signature(x)
        if rem.get(s, 0) > 0:
            rem[s] -= 1
        else:
            out.append(x)
    return out


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def parse_violation_metrics(v):
    """Extract rule kind, required/actual mm (if present), and zero-clearance flag."""
    desc = v.get("description", "")
    m_act = _ACTUAL_RE.search(desc)
    m_req = _REQUIRED_RE.search(desc)
    m_pad = _PAD_CLEARANCE_RE.search(desc)
    actual_mm = float(m_act.group(1)) if m_act else None
    required_mm = float(m_req.group(2)) if m_req else None
    rule_label = m_req.group(1).strip() if m_req else v.get("type", "")
    is_zero_contact = v.get("type") == "shorting_items" or (
        v.get("type") == "clearance" and actual_mm is not None and actual_mm == 0.0
    )
    return {
        "type": v.get("type", ""),
        "rule_label": rule_label,
        "required_mm": required_mm,
        "actual_mm": actual_mm,
        "pad_clearance_mm": float(m_pad.group(1)) if m_pad else None,
        "is_zero_contact": is_zero_contact,
    }


def normalized_item(item, round_decimals=4):
    """Stable geometric identity of one DRC item, independent of its KiCad UUID."""
    raw_desc = item.get("description", "")
    desc = _LENGTH_RE.sub("", raw_desc)
    m_net = _NET_RE.search(raw_desc)
    net = m_net.group(1) if m_net else ""
    pos = item.get("pos") or {}
    x = round(float(pos.get("x", 0.0)), round_decimals)
    y = round(float(pos.get("y", 0.0)), round_decimals)
    kind = raw_desc.split(" ", 1)[0] if raw_desc else ""
    return {
        "kind": kind,
        "net": net,
        "description": desc,
        "raw_description": raw_desc,
        "x_mm": x,
        "y_mm": y,
        "uuid": item.get("uuid", ""),
    }


def violation_record(v):
    """Canonical structured view of one KiCad DRC violation."""
    items = sorted(
        (normalized_item(it) for it in v.get("items", [])),
        key=lambda i: (i["raw_description"], i["x_mm"], i["y_mm"], i["uuid"]),
    )
    metrics = parse_violation_metrics(v)
    return {
        "type": v.get("type", ""),
        "severity": v.get("severity", ""),
        "description": v.get("description", ""),
        "uuid_signature": kr.uuid_violation_signature(v),
        "metrics": metrics,
        "items": items,
    }


def _items_match(a_items, b_items, tol_mm=0.002):
    if len(a_items) != len(b_items):
        return False
    return all(
        a["raw_description"] == b["raw_description"]
        and abs(a["x_mm"] - b["x_mm"]) <= tol_mm
        and abs(a["y_mm"] - b["y_mm"]) <= tol_mm
        for a, b in zip(a_items, b_items)
    )


def _same_report(a, b):
    return (a["type"], a["severity"], a["metrics"]) == (b["type"], b["severity"], b["metrics"])


def _uuid_sets_equal(a_items, b_items):
    return sorted(i["uuid"] for i in a_items) == sorted(i["uuid"] for i in b_items)


def _zero_contact_equivalent(a, b):
    """True if one is shorting_items and the other is clearance (actual 0.0000 mm)."""
    return (
        a["metrics"]["is_zero_contact"]
        and b["metrics"]["is_zero_contact"]
        and a["type"] != b["type"]
    )


def diff_violation_lists(after_raw, before_raw, tol_mm=0.002):
    """Compare two violation lists by UUID (harness method) and by stable geometry."""
    after = [violation_record(v) for v in after_raw]
    before = [violation_record(v) for v in before_raw]

    # 1. Exact UUID multiplicity diff (matches tools/kicad_roundtrip.new_violations)
    rem_uuid = {}
    for b in before:
        s = b["uuid_signature"]
        rem_uuid[s] = rem_uuid.get(s, 0) + 1
    new_by_uuid = []
    for a in after:
        s = a["uuid_signature"]
        if rem_uuid.get(s, 0) > 0:
            rem_uuid[s] -= 1
        else:
            new_by_uuid.append(a)

    rem_after_uuid = {}
    for a in after:
        s = a["uuid_signature"]
        rem_after_uuid[s] = rem_after_uuid.get(s, 0) + 1
    gone_by_uuid = []
    for b in before:
        s = b["uuid_signature"]
        if rem_after_uuid.get(s, 0) > 0:
            rem_after_uuid[s] -= 1
        else:
            gone_by_uuid.append(b)

    # 2. Stable geometry match in three passes so UUID-only matches never steal exact UUID matches:
    #    pass A: exact type + geometry + UUIDs
    #    pass B: exact type + geometry, differing UUIDs
    #    pass C: zero-contact type flip (shorting_items <-> clearance 0.0000 mm) on same geometry
    used_before = [False] * len(before)
    matched_exact = []
    matched_uuid_only = []
    matched_type_flip = []
    unmatched_after = []

    pending_b = []
    for a in after:
        hit = None
        for j, b in enumerate(before):
            if used_before[j] or not _same_report(a, b):
                continue
            if _uuid_sets_equal(a["items"], b["items"]) and _items_match(a["items"], b["items"], tol_mm):
                hit = j
                break
        if hit is not None:
            used_before[hit] = True
            matched_exact.append({"after": a, "before": before[hit]})
        else:
            pending_b.append(a)

    pending_c = []
    for a in pending_b:
        hit = None
        for j, b in enumerate(before):
            if used_before[j] or not _same_report(a, b):
                continue
            if _items_match(a["items"], b["items"], tol_mm):
                hit = j
                break
        if hit is not None:
            used_before[hit] = True
            matched_uuid_only.append({"after": a, "before": before[hit]})
        else:
            pending_c.append(a)

    for a in pending_c:
        hit = None
        for j, b in enumerate(before):
            if used_before[j] or a["severity"] != b["severity"] or not _zero_contact_equivalent(a, b):
                continue
            if _items_match(a["items"], b["items"], tol_mm):
                hit = j
                break
        if hit is not None:
            used_before[hit] = True
            matched_type_flip.append({"after": a, "before": before[hit]})
        else:
            unmatched_after.append(a)

    unmatched_before = [b for j, b in enumerate(before) if not used_before[j]]

    return {
        "counts": {
            "before": len(before),
            "after": len(after),
            "new_by_uuid": len(new_by_uuid),
            "gone_by_uuid": len(gone_by_uuid),
            "matched_exact_uuid_and_geometry": len(matched_exact),
            "matched_geometry_uuid_only_diff": len(matched_uuid_only),
            "matched_geometry_zero_contact_type_flip": len(matched_type_flip),
            "new_by_geometry": len(unmatched_after),
            "gone_by_geometry": len(unmatched_before),
        },
        "new_by_uuid": new_by_uuid,
        "gone_by_uuid": gone_by_uuid,
        "matched_uuid_only": matched_uuid_only,
        "matched_type_flip": matched_type_flip,
        "new_by_geometry": unmatched_after,
        "gone_by_geometry": unmatched_before,
    }


def classify_cause(rec):
    """Map one new routed DRC violation record to its independent root-cause code."""
    vtype = rec["type"]
    descs = [it["description"] for it in rec["items"]]
    if vtype == "solder_mask_bridge" and any("Segment of " in d and ".Mask" in d for d in descs):
        return "fp_mask_opening_touching_pad_omitted"
    if rec["metrics"]["pad_clearance_mm"] is not None and any(d.startswith("Pad ") for d in descs):
        return "per_pad_local_clearance_dropped_by_dsn"
    if vtype in ("clearance", "shorting_items") and any(
        d.startswith("Polygon [<no net>] of ") for d in descs
    ):
        return "fp_copper_polygon_touching_pad_omitted"
    return "unclassified"


def load_drc_violations(path, *, include_warnings=False):
    with open(path, encoding="utf-8") as f:
        data = json.load(f)
    rows = data.get("violations", [])
    if not include_warnings:
        rows = [v for v in rows if v.get("severity", "error") == "error"]
    return rows, data


def summarize_stage_counts(violations):
    by_type = {}
    for v in violations:
        t = v.get("type", "")
        by_type[t] = by_type.get(t, 0) + 1
    return {"total": len(violations), "by_type": dict(sorted(by_type.items()))}


def compare_board_stages(unrouted_path, routed_path, original_path=None, tol_mm=0.002):
    """Compare original (optional), stripped/unrouted, and routed DRC JSON files."""
    u_raw, u_doc = load_drc_violations(unrouted_path)
    r_raw, r_doc = load_drc_violations(routed_path)
    out = {
        "kicad_version": r_doc.get("kicad_version", u_doc.get("kicad_version", "")),
        "stripped": summarize_stage_counts(u_raw),
        "routed": summarize_stage_counts(r_raw),
        "routed_vs_stripped": diff_violation_lists(r_raw, u_raw, tol_mm=tol_mm),
    }
    by_cause = {}
    for rec in out["routed_vs_stripped"]["new_by_geometry"]:
        cause = classify_cause(rec)
        rec["cause"] = cause
        by_cause[cause] = by_cause.get(cause, 0) + 1
    out["new_by_cause"] = dict(sorted(by_cause.items()))

    if original_path is not None:
        o_raw, _ = load_drc_violations(original_path)
        out["original"] = summarize_stage_counts(o_raw)
        out["stripped_vs_original"] = diff_violation_lists(u_raw, o_raw, tol_mm=tol_mm)
    return out


def verify_fixtures(outdir=None):
    """Run live KiCad `prepare()` + `drc()` + double `import_ses()` on `fixtures/`."""
    pcbnew = kr._pcbnew()
    fixtures_dir = os.path.join(HERE, "fixtures")
    tmp_ctx = tempfile.TemporaryDirectory() if outdir is None else None
    work = outdir or tmp_ctx.name
    os.makedirs(work, exist_ok=True)
    results = {}
    try:
        for stem in (
            "case1a_fp_copper_poly_crossing",
            "case1b_pad_enclosed_fp_copper_poly",
            "case2_per_pad_local_clearance",
            "case3_fp_mask_opening_touching_pad",
        ):
            unrouted_src = os.path.join(fixtures_dir, stem + ".kicad_pcb")
            routed_src = os.path.join(fixtures_dir, stem + ".routed.kicad_pcb")
            case_dir = os.path.join(work, stem)
            os.makedirs(case_dir, exist_ok=True)
            stripped, dsn = kr.prepare(unrouted_src, case_dir)
            with open(dsn, encoding="utf-8") as f:
                dsn_text = f.read()
            board = pcbnew.LoadBoard(stripped)
            tmp_keepouts = sum(1 for z in board.Zones() if kr._temporary_graphic_zone(z))
            routed_copy = os.path.join(case_dir, stem + ".routed.kicad_pcb")
            shutil.copy2(routed_src, routed_copy)
            u_drc = kr.drc(stripped, os.path.join(case_dir, stem + ".unrouted.drc.json"))
            r_drc = kr.drc(routed_copy, os.path.join(case_dir, stem + ".routed.drc.json"))
            cmp_res = compare_board_stages(u_drc["report"], r_drc["report"], original_path=None)
            entry = {
                "tmp_keepouts_added": tmp_keepouts,
                "dsn_has_keepout": "(keepout " in dsn_text or "(wire_keepout " in dsn_text or "(via_keepout " in dsn_text,
                "dsn_keepouts": re.findall(r'\(keepout ("[^"]*"|[^()\s]+)', dsn_text),
                "dsn_clearance_rules": dsn_clearance_rules(dsn_text),
                "dsn_has_clearance_1016": dsn_has_clearance(dsn_text, 1016),
                "project_rules": kr.project_rules(unrouted_src),
                "unrouted_violations": u_drc["violations"],
                "routed_violations": r_drc["violations"],
                "new_by_uuid": cmp_res["routed_vs_stripped"]["counts"]["new_by_uuid"],
                "new_by_geometry": cmp_res["routed_vs_stripped"]["counts"]["new_by_geometry"],
                "new_by_cause": cmp_res["new_by_cause"],
                "new_types": sorted(v["type"] for v in cmp_res["routed_vs_stripped"]["new_by_geometry"]),
            }
            ses_path = os.path.join(fixtures_dir, stem + ".ses")
            if os.path.exists(ses_path):
                imp1 = kr.import_ses(stripped, ses_path, os.path.join(case_dir, stem + ".imp1.kicad_pcb"))
                imp2 = kr.import_ses(stripped, ses_path, os.path.join(case_dir, stem + ".imp2.kicad_pcb"))
                d1 = kr.drc(imp1, os.path.join(case_dir, stem + ".imp1.drc.json"))
                d2 = kr.drc(imp2, os.path.join(case_dir, stem + ".imp2.drc.json"))
                u_raw, _ = load_drc_violations(u_drc["report"])
                v1, _ = load_drc_violations(d1["report"])
                v2, _ = load_drc_violations(d2["report"])
                n1_raw = raw_new_violations(v1, u_raw)
                n2_raw = raw_new_violations(v2, u_raw)
                reimp = diff_violation_lists(n2_raw, n1_raw)
                entry["reimport_check"] = {
                    "imp1_new_count": len(n1_raw),
                    "imp2_new_count": len(n2_raw),
                    "counts": reimp["counts"],
                }
            results[stem] = entry
    finally:
        if tmp_ctx is not None:
            tmp_ctx.cleanup()
    return results


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)

    c = sub.add_parser("compare")
    c.add_argument("--unrouted", required=True)
    c.add_argument("--routed", required=True)
    c.add_argument("--original")

    d = sub.add_parser("diff-runs")
    d.add_argument("--base-a", required=True)
    d.add_argument("--run-a", required=True)
    d.add_argument("--base-b", required=True)
    d.add_argument("--run-b", required=True)

    v = sub.add_parser("verify-fixtures")
    v.add_argument("--out")

    args = ap.parse_args(argv)
    if args.cmd == "compare":
        print(json.dumps(compare_board_stages(args.unrouted, args.routed, args.original), indent=2))
    elif args.cmd == "diff-runs":
        ua, _ = load_drc_violations(args.base_a)
        ra, _ = load_drc_violations(args.run_a)
        ub, _ = load_drc_violations(args.base_b)
        rb, _ = load_drc_violations(args.run_b)
        res = diff_violation_lists(raw_new_violations(rb, ub), raw_new_violations(ra, ua))
        print(json.dumps(res["counts"], indent=2))
    elif args.cmd == "verify-fixtures":
        print(json.dumps(verify_fixtures(args.out), indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
