#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Independent KLayout (`klayout.db`) IC Process DRC adapter for HyperRoute Item 1078.

Runs a HyperRoute JSON (`kr.ic-drc-deck.v1`) or text DRC deck directly on a GDSII (`.gds`) or
OASIS (`.oas`) layout stream using `klayout.db.Region` geometric checks (`width_check`,
`space_check`, `separation_check`, `enclosing_check`, window density, latch-up tap distance, and
antenna ratio), verifying exact `stream_sha256` binding and enforcing fail-closed qualification
gates (capped report, unsupported rule, incomplete run, stream hash mismatch, unwaived error).
"""
from __future__ import annotations

import argparse
import hashlib
import json
import math
import os
import sys
from typing import Any, Dict, List, Optional, Tuple


def sha256_file(path: str) -> Tuple[str, int]:
    h = hashlib.sha256()
    total = 0
    with open(path, "rb") as f:
        while True:
            chunk = f.read(65536)
            if not chunk:
                break
            h.update(chunk)
            total += len(chunk)
    return h.hexdigest(), total


def parse_deck(path: str) -> Dict[str, Any]:
    with open(path, "rb") as f:
        raw = f.read()
    deck_sha = hashlib.sha256(raw).hexdigest()
    text = raw.decode("utf-8").strip()
    if text.startswith("{"):
        d = json.loads(text)
        d["deck_sha256"] = deck_sha
        return d

    # Text deck parser matching kr::ic_drc::parse_drc_deck
    deck: Dict[str, Any] = {
        "schema": "kr.ic-drc-deck.v1",
        "name": os.path.splitext(os.path.basename(path))[0],
        "version": "1.0.0",
        "unit": "um",
        "layers": [],
        "rules": [],
        "deck_sha256": deck_sha,
    }
    unit_scale = 1.0
    for line in text.splitlines():
        line = line.split("#", 1)[0].strip()
        if not line:
            continue
        toks = line.split()
        kw = toks[0].lower()
        if kw == "unit" and len(toks) >= 2:
            deck["unit"] = toks[1].lower()
            unit_scale = 1e-3 if deck["unit"] == "nm" else 1.0
        elif kw == "version" and len(toks) >= 2:
            deck["version"] = toks[1]
        elif kw == "name" and len(toks) >= 2:
            deck["name"] = toks[1]
        elif kw == "layer" and len(toks) >= 4:
            deck["layers"].append({
                "name": toks[1],
                "gds_layer": int(toks[2]),
                "gds_datatype": int(toks[3]),
            })
        elif kw == "rule" and len(toks) >= 3:
            if len(toks) == 3 and "." in toks[1]:
                lname, rkind = toks[1].split(".", 1)
                rkind_l = rkind.lower()
                cls = "min_width" if rkind_l == "min_width" else (
                    "min_spacing" if rkind_l in ("min_space", "min_spacing") else "unsupported"
                )
                deck["rules"].append({
                    "id": toks[1],
                    "rule_class": cls,
                    "layer": lname,
                    "value_um": float(toks[2]) * unit_scale,
                })
                continue
            rid = toks[1]
            kind = toks[2].lower()
            if kind in ("min_width", "min_space", "min_spacing", "well_min_width", "well_space") and len(toks) >= 5:
                r: Dict[str, Any] = {"id": rid, "layer": toks[3], "value_um": float(toks[4]) * unit_scale}
                if kind == "min_width":
                    r["rule_class"] = "min_width"
                elif kind in ("min_space", "min_spacing"):
                    r["rule_class"] = "min_spacing"
                elif kind == "well_min_width":
                    r["rule_class"] = "well_latchup"
                    r["well_kind"] = "well_min_width"
                else:
                    r["rule_class"] = "well_latchup"
                    r["well_kind"] = "well_spacing"
                deck["rules"].append(r)
            elif kind in ("min_space_cross", "min_spacing_cross", "enclosure", "gate_extension") and len(toks) >= 6:
                cls = "min_spacing_cross" if kind.startswith("min_spac") else kind
                r = {
                    "id": rid,
                    "rule_class": cls,
                    "layer": toks[3],
                    "secondary_layer": toks[4],
                    "value_um": float(toks[5]) * unit_scale,
                    "allow_overlap": any(t.lower() == "allow_overlap" for t in toks[6:]),
                    "only_overlapping": any(t.lower() == "only_overlapping" for t in toks[6:]),
                }
                deck["rules"].append(r)
            elif kind == "well_tap_distance" and len(toks) >= 7:
                deck["rules"].append({
                    "id": rid,
                    "rule_class": "well_latchup",
                    "well_kind": "well_tap_distance",
                    "layer": toks[3],
                    "secondary_layer": toks[4],
                    "tertiary_layer": toks[5],
                    "value_um": float(toks[6]) * unit_scale,
                })
            elif kind == "density" and len(toks) >= 8:
                req_fill = not any(t.lower() == "requires_final_fill=false" for t in toks[8:])
                deck["rules"].append({
                    "id": rid,
                    "rule_class": "density",
                    "layer": toks[3],
                    "min_density_pct": float(toks[4]),
                    "max_density_pct": float(toks[5]),
                    "window_um": float(toks[6]) * unit_scale,
                    "step_um": float(toks[7]) * unit_scale,
                    "requires_final_fill": req_fill,
                })
            elif kind == "antenna" and len(toks) >= 8:
                deck["rules"].append({
                    "id": rid,
                    "rule_class": "antenna",
                    "layer": toks[3],
                    "secondary_layer": toks[4],
                    "tertiary_layer": toks[5],
                    "contact_layer": toks[6],
                    "max_antenna_ratio": float(toks[7]),
                })
            else:
                deck["rules"].append({"id": rid, "rule_class": "unsupported", "unsupported_token": kind})
    return deck


def box_dist(a: Any, b: Any) -> float:
    dx = 0
    if a.right < b.left:
        dx = b.left - a.right
    elif b.right < a.left:
        dx = a.left - b.right
    dy = 0
    if a.top < b.bottom:
        dy = b.bottom - a.top
    elif b.top < a.bottom:
        dy = a.bottom - b.top
    return math.hypot(dx, dy)


def run_klayout_drc(
    stream_path: str,
    deck_path: str,
    audit_path: Optional[str] = None,
    pdk_manifest_path: Optional[str] = None,
    top_cell_override: Optional[str] = None,
    max_findings: int = 0,
) -> Dict[str, Any]:
    import klayout.db as db

    actual_sha, actual_bytes = sha256_file(stream_path)
    deck = parse_deck(deck_path)
    blockers: List[str] = []
    findings: List[Dict[str, Any]] = []
    stream_binding_verified = True

    if audit_path:
        with open(audit_path, encoding="utf-8") as f:
            audit = json.load(f)
        if audit.get("stream_sha256") != actual_sha or int(audit.get("stream_bytes", -1)) != actual_bytes:
            stream_binding_verified = False
            blockers.append("stream_binding_mismatch")
            findings.append({
                "code": "ic_drc.stream_binding_mismatch",
                "deck_rule_id": "",
                "rule_class": "unsupported",
                "cell": audit.get("top_cell", ""),
                "requires_final_fill": False,
                "message": f"stream_sha256 mismatch: expected={audit.get('stream_sha256')} actual={actual_sha}",
            })
            return {
                "schema": "kr.ic-drc-report.v1",
                "checker_tool": "klayout.db",
                "qualified": False,
                "status": "blocked",
                "run_complete": False,
                "report_capped": False,
                "has_unsupported_rules": False,
                "stream_binding_verified": False,
                "stream_sha256": actual_sha,
                "stream_bytes": actual_bytes,
                "deck_sha256": deck["deck_sha256"],
                "qualification_blockers": blockers,
                "findings": findings,
            }

    layout = db.Layout()
    layout.read(stream_path)
    dbu_per_um = int(round(1.0 / layout.dbu))
    inv_dbu = 1.0 / float(dbu_per_um)

    top_cell = None
    if top_cell_override:
        top_cell = layout.cell(top_cell_override)
    else:
        tops = layout.top_cells()
        top_cell = tops[0] if tops else None

    if top_cell is None:
        return {
            "schema": "kr.ic-drc-report.v1",
            "checker_tool": "klayout.db",
            "qualified": False,
            "status": "blocked",
            "run_complete": False,
            "report_capped": False,
            "has_unsupported_rules": False,
            "stream_binding_verified": True,
            "stream_sha256": actual_sha,
            "stream_bytes": actual_bytes,
            "deck_sha256": deck["deck_sha256"],
            "qualification_blockers": ["incomplete_run"],
            "findings": [{
                "code": "ic_drc.incomplete_run",
                "deck_rule_id": "",
                "rule_class": "unsupported",
                "cell": top_cell_override or "",
                "requires_final_fill": False,
                "message": "top cell not found in stream",
            }],
        }

    # Build layer name -> (gds_layer, gds_datatype) map
    lmap: Dict[str, Tuple[int, int]] = {}
    if pdk_manifest_path:
        with open(pdk_manifest_path, encoding="utf-8") as f:
            pm = json.load(f)
        for lp in pm.get("layer_purposes", []):
            if lp.get("purpose") == "drawing":
                lmap[lp["name"].lower()] = (int(lp["gds_layer"]), int(lp["gds_datatype"]))
    for ld in deck.get("layers", []):
        lmap[ld["name"].lower()] = (int(ld["gds_layer"]), int(ld["gds_datatype"]))

    region_cache: Dict[Tuple[int, int], Any] = {}

    def get_region(name: str) -> Optional[Tuple[Any, int, int]]:
        key = lmap.get(name.lower())
        if key is None:
            return None
        if key not in region_cache:
            li = layout.find_layer(key[0], key[1])
            if li is None:
                region_cache[key] = db.Region()
            else:
                r = db.Region(top_cell.begin_shapes_rec(li))
                r.merge()
                region_cache[key] = r
        return region_cache[key], key[0], key[1]

    def emit(code: str, rid: str, rcls: str, gl: int, gd: int, box: Any, req_fill: bool, msg: str) -> None:
        wb = {"x1": int(box.left), "y1": int(box.bottom), "x2": int(box.right), "y2": int(box.top)}
        wum = {k: v * inv_dbu for k, v in wb.items()}
        findings.append({
            "code": code,
            "deck_rule_id": rid,
            "rule_class": rcls,
            "cell": top_cell.name,
            "gds_layer": gl,
            "gds_datatype": gd,
            "witness_dbu": wb,
            "witness_um": wum,
            "requires_final_fill": req_fill,
            "message": msg,
        })

    overall_bbox = top_cell.bbox()
    has_unsupported = False
    rules_checked = 0

    for rule in deck.get("rules", []):
        rid = rule["id"]
        rcls = rule.get("rule_class", "unsupported").lower()
        if rcls == "unsupported":
            has_unsupported = True
            emit("ic_drc.unsupported_rule", rid, "unsupported", -1, -1, db.Box(0, 0, 0, 0), False,
                 f"unsupported rule {rid}")
            continue

        val_dbu = int(round(float(rule.get("value_um", 0.0)) * dbu_per_um))
        rules_checked += 1

        if rcls == "min_width" or (rcls == "well_latchup" and rule.get("well_kind") == "well_min_width"):
            res = get_region(rule["layer"])
            if res is None:
                has_unsupported = True
                emit("ic_drc.unsupported_rule", rid, rcls, -1, -1, db.Box(0, 0, 0, 0), False,
                     f"unmapped layer {rule['layer']}")
                continue
            reg, gl, gd = res
            ep = reg.width_check(val_dbu)
            code = "ic_drc.min_width" if rcls == "min_width" else "ic_drc.well_latchup"
            for pair in ep.each():
                emit(code, rid, rcls, gl, gd, pair.bbox(), False, f"{rid} width violation")

        elif rcls == "min_spacing" or (rcls == "well_latchup" and rule.get("well_kind") == "well_spacing"):
            res = get_region(rule["layer"])
            if res is None:
                has_unsupported = True
                emit("ic_drc.unsupported_rule", rid, rcls, -1, -1, db.Box(0, 0, 0, 0), False,
                     f"unmapped layer {rule['layer']}")
                continue
            reg, gl, gd = res
            ep = reg.space_check(val_dbu, False, db.Region.Euclidian)
            code = "ic_drc.min_spacing" if rcls == "min_spacing" else "ic_drc.well_latchup"
            for pair in ep.each():
                emit(code, rid, rcls, gl, gd, pair.bbox(), False, f"{rid} spacing violation")

        elif rcls == "min_spacing_cross":
            r1 = get_region(rule["layer"])
            r2 = get_region(rule["secondary_layer"])
            if r1 is None or r2 is None:
                has_unsupported = True
                continue
            reg1, gl1, gd1 = r1
            reg2, _, _ = r2
            if not rule.get("allow_overlap", False):
                ov = reg1 & reg2
                for poly in ov.each():
                    emit("ic_drc.min_spacing_cross", rid, rcls, gl1, gd1, poly.bbox(), False,
                         f"{rid} illegal cross-layer overlap")
            ep = reg1.separation_check(reg2, val_dbu, False, db.Region.Euclidian)
            for pair in ep.each():
                emit("ic_drc.min_spacing_cross", rid, rcls, gl1, gd1, pair.bbox(), False,
                     f"{rid} cross-layer spacing violation")

        elif rcls == "enclosure":
            r_out = get_region(rule["layer"])
            r_in = get_region(rule["secondary_layer"])
            if r_out is None or r_in is None:
                has_unsupported = True
                continue
            outer, gl, gd = r_out
            inner, _, _ = r_in
            if not rule.get("only_overlapping", False):
                uncovered = inner - outer
                for poly in uncovered.each():
                    emit("ic_drc.enclosure", rid, rcls, gl, gd, poly.bbox(), False,
                         f"{rid} inner shape not enclosed by {rule['layer']}")
            ep = outer.enclosing_check(inner, val_dbu)
            for pair in ep.each():
                emit("ic_drc.enclosure", rid, rcls, gl, gd, pair.bbox(), False,
                     f"{rid} enclosure violation")

        elif rcls == "gate_extension":
            r_poly = get_region(rule["layer"])
            r_act = get_region(rule["secondary_layer"])
            if r_poly is None or r_act is None:
                has_unsupported = True
                continue
            poly_reg, gl, gd = r_poly
            act_reg, _, _ = r_act
            gates = poly_reg & act_reg
            for gp in gates.each():
                gb = gp.bbox()
                # Probe each side for whether active continues (S/D) or ends (endcap)
                probes = [
                    (db.Box(gb.left - 1, gb.bottom, gb.left, gb.top),
                     db.Box(gb.left - val_dbu, gb.bottom, gb.left, gb.top)),
                    (db.Box(gb.right, gb.bottom, gb.right + 1, gb.top),
                     db.Box(gb.right, gb.bottom, gb.right + val_dbu, gb.top)),
                    (db.Box(gb.left, gb.bottom - 1, gb.right, gb.bottom),
                     db.Box(gb.left, gb.bottom - val_dbu, gb.right, gb.bottom)),
                    (db.Box(gb.left, gb.top, gb.right, gb.top + 1),
                     db.Box(gb.left, gb.top, gb.right, gb.top + val_dbu)),
                ]
                violated = False
                for pbox, ext_box in probes:
                    if (act_reg & db.Region(pbox)).area() > 0:
                        continue
                    if (poly_reg & db.Region(ext_box)).area() < ext_box.area():
                        violated = True
                if violated:
                    emit("ic_drc.gate_extension", rid, rcls, gl, gd, gb, False,
                         f"{rid} gate endcap extension violation")

        elif rcls == "well_latchup" and rule.get("well_kind") == "well_tap_distance":
            has_well = bool(rule.get("layer")) and rule["layer"].lower() not in ("substrate", "psub")
            r_act = get_region(rule["secondary_layer"])
            r_tap = get_region(rule["tertiary_layer"])
            r_well = get_region(rule["layer"]) if has_well else None
            if r_act is None or r_tap is None or (has_well and r_well is None):
                has_unsupported = True
                continue
            act_reg, gl, gd = r_act
            tap_reg, _, _ = r_tap
            well_reg = r_well[0] if r_well else None
            if r_well:
                gl, gd = r_well[1], r_well[2]
            taps = [p.bbox() for p in tap_reg.each() if well_reg is None or (well_reg & db.Region(p)).area() > 0]
            for ap in act_reg.each():
                if well_reg is not None and (well_reg & db.Region(ap)).area() == 0:
                    continue
                ab = ap.bbox()
                best = min((box_dist(ab, tb) for tb in taps), default=float("inf"))
                if best > val_dbu + 1e-9:
                    emit("ic_drc.well_latchup", rid, rcls, gl, gd, ab, False,
                         f"{rid} well tap distance violation")

        elif rcls == "density":
            res = get_region(rule["layer"])
            if res is None:
                has_unsupported = True
                continue
            reg, gl, gd = res
            win_dbu = max(1, int(round(float(rule.get("window_um", 10.0)) * dbu_per_um)))
            step_dbu = max(1, int(round(float(rule.get("step_um", 5.0)) * dbu_per_um)))
            mn = float(rule.get("min_density_pct", 0.0))
            mx = float(rule.get("max_density_pct", 100.0))
            req_fill = bool(rule.get("requires_final_fill", True))

            def spans(lo: int, hi: int) -> List[Tuple[int, int]]:
                if hi - lo <= win_dbu:
                    return [(lo, hi)]
                out = []
                p = lo
                while p + win_dbu <= hi:
                    out.append((p, p + win_dbu))
                    p += step_dbu
                if not out or out[-1][1] < hi:
                    out.append((hi - win_dbu, hi))
                return out

            if not overall_bbox.empty():
                for wy1, wy2 in spans(overall_bbox.bottom, overall_bbox.top):
                    for wx1, wx2 in spans(overall_bbox.left, overall_bbox.right):
                        wb = db.Box(wx1, wy1, wx2, wy2)
                        pct = 100.0 * float((reg & db.Region(wb)).area()) / float(wb.area())
                        if pct < mn - 1e-9 or pct > mx + 1e-9:
                            emit("ic_drc.density", rid, rcls, gl, gd, wb, req_fill,
                                 f"{rid} density {pct:.2f}% outside [{mn}, {mx}]%")

        elif rcls == "antenna":
            r_met = get_region(rule["layer"])
            r_gate = get_region(rule["secondary_layer"])
            r_cont = get_region(rule["contact_layer"])
            has_act = bool(rule.get("tertiary_layer")) and rule["tertiary_layer"].lower() != "none"
            r_act = get_region(rule["tertiary_layer"]) if has_act else None
            if r_met is None or r_gate is None or r_cont is None or (has_act and r_act is None):
                has_unsupported = True
                continue
            met_reg, gl, gd = r_met
            gate_reg, _, _ = r_gate
            cont_reg, _, _ = r_cont
            ox_reg = (gate_reg & r_act[0]) if r_act else gate_reg
            max_ratio = float(rule.get("max_antenna_ratio", 0.0))

            # Connected islands over metal -> contact -> poly -> gate oxide
            m_polys = list(met_reg.each())
            c_polys = list(cont_reg.each())
            p_polys = list(gate_reg.each())
            o_polys = list(ox_reg.each())
            nodes = [("m", p) for p in m_polys] + [("c", p) for p in c_polys] + \
                    [("p", p) for p in p_polys] + [("o", p) for p in o_polys]
            parent = list(range(len(nodes)))

            def find(x: int) -> int:
                while parent[x] != x:
                    parent[x] = parent[parent[x]]
                    x = parent[x]
                return x

            def unite(a: int, b: int) -> None:
                ra, rb = find(a), find(b)
                if ra != rb:
                    parent[ra] = rb

            for i in range(len(nodes)):
                ki, pi = nodes[i]
                bi = pi.bbox()
                for j in range(i + 1, len(nodes)):
                    kj, pj = nodes[j]
                    if not bi.touches(pj.bbox()):
                        continue
                    pair = {ki, kj}
                    if ki == kj or pair == {"m", "c"} or pair == {"c", "p"} or pair == {"p", "o"}:
                        if not (db.Region(pi) & db.Region(pj)).is_empty():
                            unite(i, j)

            groups: Dict[int, Dict[str, Any]] = {}
            for i, (k, p) in enumerate(nodes):
                rt = find(i)
                g = groups.setdefault(rt, {"m_area": 0, "o_area": 0, "bbox": None})
                if k == "m":
                    g["m_area"] += p.area()
                    g["bbox"] = p.bbox() if g["bbox"] is None else (g["bbox"] + p.bbox())
                elif k == "o":
                    g["o_area"] += p.area()
            for g in groups.values():
                if g["m_area"] > 0 and g["o_area"] > 0:
                    ratio = float(g["m_area"]) / float(g["o_area"])
                    if ratio > max_ratio + 1e-9:
                        emit("ic_drc.antenna", rid, rcls, gl, gd, g["bbox"], False,
                             f"{rid} antenna ratio {ratio:.2f} > max {max_ratio:.2f}")

    report_capped = False
    if max_findings > 0 and len(findings) > max_findings:
        findings = findings[:max_findings]
        report_capped = True
        findings.append({
            "code": "ic_drc.report_capped",
            "deck_rule_id": "",
            "rule_class": "unsupported",
            "cell": top_cell.name,
            "requires_final_fill": False,
            "message": f"report capped at {max_findings} findings",
        })

    if has_unsupported:
        blockers.append("unsupported_rules")
    if report_capped:
        blockers.append("report_capped")
    if findings:
        blockers.append("unwaived_errors")
    if any(f.get("requires_final_fill") for f in findings):
        blockers.append("requires_final_fill")

    qualified = len(blockers) == 0
    status = "pass" if qualified else ("blocked" if (has_unsupported or report_capped) else "fail")
    return {
        "schema": "kr.ic-drc-report.v1",
        "checker_tool": "klayout.db",
        "qualified": qualified,
        "status": status,
        "run_complete": True,
        "report_capped": report_capped,
        "has_unsupported_rules": has_unsupported,
        "stream_binding_verified": stream_binding_verified,
        "requires_final_fill": any(f.get("requires_final_fill") for f in findings),
        "stream_sha256": actual_sha,
        "stream_bytes": actual_bytes,
        "top_cell": top_cell.name,
        "dbu_per_um": dbu_per_um,
        "deck_sha256": deck["deck_sha256"],
        "rules_checked": rules_checked,
        "qualification_blockers": blockers,
        "findings": findings,
    }


def main(argv: List[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("stream", help="Path to .gds or .oas stream file")
    ap.add_argument("--deck", required=True, help="Path to DRC deck (.drc or .json)")
    ap.add_argument("--audit", help="Optional kr.ic-stream-audit.v1 JSON file")
    ap.add_argument("--pdk-manifest", help="Optional kr.pdk.v1 manifest JSON for layer names")
    ap.add_argument("--top-cell", help="Optional top cell override")
    ap.add_argument("--max-findings", type=int, default=0, help="Optional cap (triggers fail-closed block)")
    args = ap.parse_args(argv)
    try:
        rep = run_klayout_drc(
            args.stream,
            args.deck,
            audit_path=args.audit,
            pdk_manifest_path=args.pdk_manifest,
            top_cell_override=args.top_cell,
            max_findings=args.max_findings,
        )
    except Exception as exc:
        print(json.dumps({"qualified": False, "status": "blocked", "error": str(exc)}, indent=2))
        return 1
    print(json.dumps(rep, indent=2))
    return 0 if rep["qualified"] else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
