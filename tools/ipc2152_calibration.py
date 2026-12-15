#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""IPC-2152 steady-state ampacity calibration, underestimate audit, and CLI preview (plan item 17 / Step W2).

Cross-checks both the conservative IPC-2152 Universal Chart model and the Plan Item 17
empirical fit (`I = K * sqrt(t_mm) * w_mm^0.64 * sqrt(delta_t_c)`) against tabulated
IPC-2152 Figure 5-1 reference points across currents (0.5 A .. 10 A), copper weights
(0.5 oz, 1 oz, 2 oz, 3 oz), outer vs inner layers, and temperature rises (10, 20, 30, 60 C).

Also acts as a standalone pre-route CLI width preview tool (`--preview`) that enforces
hard width floors and SES tick ceiling rounding per docs/POWER_CURRENT.md.
"""

from __future__ import annotations

import argparse
from dataclasses import asdict, dataclass
import json
import math
import sys
from typing import Any

# Physical and model constants (kept in exact sync with include/kr/current_sizing.hpp).
COPPER_OZ_TO_UM = 35.0
UM_PER_MIL = 25.4
COPPER_RHO_20C_OHM_M = 1.7241e-8
COPPER_TEMP_COEFF_PER_C = 0.00393

IPC2152_UNIVERSAL_K = 0.0470
IPC2152_UNIVERSAL_DT_EXP = 0.44
IPC2152_UNIVERSAL_AREA_EXP = 0.63
IPC2152_OUTER_COOLING = 1.0
IPC2152_INNER_COOLING = 0.85

ITEM17_EMPIRICAL_K = 3.3
ITEM17_EMPIRICAL_W_EXP = 0.64

DEFAULT_AMBIENT_C = 25.0
DEFAULT_DELTA_T_C = 10.0

VALID_RANGE = {
    "min_current_a": 0.01,
    "max_current_a": 50.0,
    "min_thickness_um": 8.75,
    "max_thickness_um": 210.0,
    "min_area_mil2": 1.0,
    "max_area_mil2": 2000.0,
    "min_delta_t_c": 1.0,
    "max_delta_t_c": 100.0,
    "min_ambient_c": -40.0,
    "max_ambient_c": 125.0,
    "max_copper_temp_c": 150.0,
}

# Tabulated IPC-2152 Figure 5-1 Universal Chart reference cross-sectional areas (mil^2)
# for still air, 1.6 mm FR-4, no adjacent copper plane: (delta_t_c, current_a) -> area_mil2.
IPC2152_FIG51_REFERENCE_AREA_MIL2: dict[tuple[float, float], float] = {
    (10.0, 0.5): 8.5,
    (10.0, 1.0): 25.0,
    (10.0, 2.0): 75.0,
    (10.0, 3.0): 145.0,
    (10.0, 5.0): 315.0,
    (10.0, 10.0): 950.0,
    (20.0, 0.5): 5.2,
    (20.0, 1.0): 15.5,
    (20.0, 2.0): 46.0,
    (20.0, 3.0): 88.0,
    (20.0, 5.0): 195.0,
    (20.0, 10.0): 585.0,
    (30.0, 0.5): 3.9,
    (30.0, 1.0): 11.6,
    (30.0, 2.0): 35.0,
    (30.0, 3.0): 66.0,
    (30.0, 5.0): 148.0,
    (30.0, 10.0): 440.0,
    (60.0, 0.5): 2.4,
    (60.0, 1.0): 7.2,
    (60.0, 2.0): 21.5,
    (60.0, 3.0): 41.0,
    (60.0, 5.0): 92.0,
    (60.0, 10.0): 272.0,
}

AUDIT_CURRENTS_A = (0.5, 1.0, 2.0, 3.0, 5.0, 10.0)
AUDIT_COPPER_OZ = (0.5, 1.0, 2.0, 3.0)
AUDIT_DELTA_T_C = (10.0, 20.0, 30.0, 60.0)
AUDIT_LAYER_ROLES = ("outer", "inner")


def copper_resistivity_ohm_m(temp_c: float) -> float:
    """Copper electrical resistivity rho(T) in ohm*m for T in [-55, 260] C."""
    if not math.isfinite(temp_c) or temp_c < -55.0 or temp_c > 260.0:
        raise ValueError(f"temperature {temp_c} C is outside valid range [-55, 260] C")
    return COPPER_RHO_20C_OHM_M * (1.0 + COPPER_TEMP_COEFF_PER_C * (temp_c - 20.0))


def resistive_loss_w_per_m(
    current_a: float,
    width_um: float,
    thickness_um: float,
    ambient_c: float = DEFAULT_AMBIENT_C,
    delta_t_c: float = DEFAULT_DELTA_T_C,
) -> float:
    """Steady-state resistive loss I^2 * rho(T_amb + delta_t_c) / (w * t) in SI W/m."""
    if not math.isfinite(current_a) or current_a < 0.0:
        raise ValueError("current_a must be finite and non-negative")
    if not math.isfinite(width_um) or width_um <= 0.0:
        raise ValueError("width_um must be finite and positive")
    if not math.isfinite(thickness_um) or thickness_um <= 0.0:
        raise ValueError("thickness_um must be finite and positive")
    if not math.isfinite(delta_t_c) or delta_t_c < 0.0:
        raise ValueError("delta_t_c must be finite and non-negative")
    rho = copper_resistivity_ohm_m(ambient_c + delta_t_c)
    area_m2 = (width_um * 1e-6) * (thickness_um * 1e-6)
    return (current_a * current_a) * rho / area_m2


def _validate_inputs(
    current_a: float,
    thickness_um: float,
    delta_t_c: float,
    ambient_c: float,
) -> str | None:
    if not math.isfinite(current_a) or current_a <= 0.0:
        return "current_a must be finite and strictly positive"
    if current_a < VALID_RANGE["min_current_a"] or current_a > VALID_RANGE["max_current_a"]:
        return (
            f"current_a {current_a} A outside valid range "
            f"[{VALID_RANGE['min_current_a']}, {VALID_RANGE['max_current_a']}] A"
        )
    if not math.isfinite(thickness_um) or thickness_um <= 0.0:
        return "thickness_um must be finite and strictly positive"
    if thickness_um < VALID_RANGE["min_thickness_um"] or thickness_um > VALID_RANGE["max_thickness_um"]:
        return (
            f"thickness_um {thickness_um} um outside valid range "
            f"[{VALID_RANGE['min_thickness_um']}, {VALID_RANGE['max_thickness_um']}] um"
        )
    if not math.isfinite(delta_t_c) or delta_t_c <= 0.0:
        return "delta_t_c must be finite and strictly positive"
    if delta_t_c < VALID_RANGE["min_delta_t_c"] or delta_t_c > VALID_RANGE["max_delta_t_c"]:
        return (
            f"delta_t_c {delta_t_c} C outside valid range "
            f"[{VALID_RANGE['min_delta_t_c']}, {VALID_RANGE['max_delta_t_c']}] C"
        )
    if (
        not math.isfinite(ambient_c)
        or ambient_c < VALID_RANGE["min_ambient_c"]
        or ambient_c > VALID_RANGE["max_ambient_c"]
    ):
        return (
            f"ambient_c {ambient_c} C outside valid range "
            f"[{VALID_RANGE['min_ambient_c']}, {VALID_RANGE['max_ambient_c']}] C"
        )
    if ambient_c + delta_t_c > VALID_RANGE["max_copper_temp_c"]:
        return (
            f"copper temperature {ambient_c + delta_t_c} C exceeds "
            f"{VALID_RANGE['max_copper_temp_c']} C"
        )
    return None


def ipc2152_universal_width_um(
    current_a: float,
    thickness_um: float,
    is_outer: bool = True,
    delta_t_c: float = DEFAULT_DELTA_T_C,
    outer_cooling: float = IPC2152_OUTER_COOLING,
    inner_cooling: float = IPC2152_INNER_COOLING,
) -> float:
    """Required finished trace width (um) under the conservative IPC-2152 Universal Chart model."""
    err = _validate_inputs(current_a, thickness_um, delta_t_c, DEFAULT_AMBIENT_C)
    if err is not None:
        raise ValueError(err)
    cool = outer_cooling if is_outer else inner_cooling
    if not math.isfinite(cool) or cool <= 0.0 or cool > 2.0:
        raise ValueError("cooling factor must be finite and in (0, 2.0]")
    denom = IPC2152_UNIVERSAL_K * cool * (delta_t_c ** IPC2152_UNIVERSAL_DT_EXP)
    area_mil2 = (current_a / denom) ** (1.0 / IPC2152_UNIVERSAL_AREA_EXP)
    if area_mil2 < VALID_RANGE["min_area_mil2"] or area_mil2 > VALID_RANGE["max_area_mil2"]:
        raise ValueError(
            f"cross-section {area_mil2:.3f} mil^2 outside IPC-2152 valid range "
            f"[{VALID_RANGE['min_area_mil2']}, {VALID_RANGE['max_area_mil2']}] mil^2"
        )
    return (area_mil2 * UM_PER_MIL * UM_PER_MIL) / thickness_um


def ipc2152_universal_ampacity_a(
    width_um: float,
    thickness_um: float,
    is_outer: bool = True,
    delta_t_c: float = DEFAULT_DELTA_T_C,
    outer_cooling: float = IPC2152_OUTER_COOLING,
    inner_cooling: float = IPC2152_INNER_COOLING,
) -> float:
    """Steady-state ampacity (A) under the conservative IPC-2152 Universal Chart model."""
    if not math.isfinite(width_um) or width_um <= 0.0:
        raise ValueError("width_um must be finite and positive")
    if not math.isfinite(thickness_um) or thickness_um <= 0.0:
        raise ValueError("thickness_um must be finite and positive")
    if not math.isfinite(delta_t_c) or delta_t_c <= 0.0:
        raise ValueError("delta_t_c must be finite and positive")
    cool = outer_cooling if is_outer else inner_cooling
    if not math.isfinite(cool) or cool <= 0.0 or cool > 2.0:
        raise ValueError("cooling factor must be finite and in (0, 2.0]")
    area_mil2 = (width_um * thickness_um) / (UM_PER_MIL * UM_PER_MIL)
    return (
        IPC2152_UNIVERSAL_K
        * cool
        * (delta_t_c ** IPC2152_UNIVERSAL_DT_EXP)
        * (area_mil2 ** IPC2152_UNIVERSAL_AREA_EXP)
    )


def empirical_item17_ampacity_a(
    width_mm: float,
    thickness_mm: float,
    delta_t_c: float,
    k: float = ITEM17_EMPIRICAL_K,
) -> float:
    """Plan Item 17 empirical fit: I = K * sqrt(t_mm) * w_mm^0.64 * sqrt(delta_t_c)."""
    if not math.isfinite(width_mm) or width_mm <= 0.0:
        raise ValueError("width_mm must be finite and positive")
    if not math.isfinite(thickness_mm) or thickness_mm <= 0.0:
        raise ValueError("thickness_mm must be finite and positive")
    if not math.isfinite(delta_t_c) or delta_t_c <= 0.0:
        raise ValueError("delta_t_c must be finite and positive")
    if not math.isfinite(k) or k <= 0.0:
        raise ValueError("k must be finite and positive")
    return k * math.sqrt(thickness_mm) * (width_mm ** ITEM17_EMPIRICAL_W_EXP) * math.sqrt(delta_t_c)


def empirical_item17_width_mm(
    current_a: float,
    thickness_mm: float,
    delta_t_c: float,
    k: float = ITEM17_EMPIRICAL_K,
) -> float:
    """Exact inverse of Plan Item 17 empirical fit returning width in mm."""
    if not math.isfinite(current_a) or current_a <= 0.0:
        raise ValueError("current_a must be finite and positive")
    if not math.isfinite(thickness_mm) or thickness_mm <= 0.0:
        raise ValueError("thickness_mm must be finite and positive")
    if not math.isfinite(delta_t_c) or delta_t_c <= 0.0:
        raise ValueError("delta_t_c must be finite and positive")
    if not math.isfinite(k) or k <= 0.0:
        raise ValueError("k must be finite and positive")
    denom = k * math.sqrt(thickness_mm) * math.sqrt(delta_t_c)
    return (current_a / denom) ** (1.0 / ITEM17_EMPIRICAL_W_EXP)


def apply_width_floors_ses_ceil(
    nominal_um: float,
    hard_floor_um: float,
    electrical_width_um: float,
    units_per_um: float = 10.0,
) -> dict[str, Any]:
    """Combine floors via max() and round UP to integer SES resolution ticks."""
    if any(not math.isfinite(v) or v < 0.0 for v in (nominal_um, hard_floor_um, electrical_width_um)):
        raise ValueError("width inputs must be finite and non-negative")
    if not math.isfinite(units_per_um) or units_per_um <= 0.0:
        raise ValueError("units_per_um must be finite and positive")
    required_um = max(nominal_um, hard_floor_um, electrical_width_um)
    if required_um <= 0.0:
        raise ValueError("at least one width input must be strictly positive")
    raw_ticks = required_um * units_per_um
    ticks = max(1, math.ceil(raw_ticks - 1e-12))
    encoded_um = ticks / units_per_um
    while encoded_um < required_um:
        ticks += 1
        encoded_um = ticks / units_per_um
    if electrical_width_um >= hard_floor_um and electrical_width_um >= nominal_um and electrical_width_um > 0.0:
        source = "electrical"
    elif hard_floor_um >= nominal_um and hard_floor_um > 0.0:
        source = "hard_floor"
    else:
        source = "nominal"
    return {
        "required_um": required_um,
        "ses_ticks": ticks,
        "encoded_um": encoded_um,
        "units_per_um": units_per_um,
        "governing_source": source,
    }


@dataclass(frozen=True)
class AuditRow:
    current_a: float
    copper_oz: float
    thickness_um: float
    layer_role: str
    delta_t_c: float
    ref_area_mil2: float
    ref_width_um: float
    ipc2152_width_um: float
    ipc2152_rel_error_pct: float
    ipc2152_underestimate_pct: float
    empirical_width_um: float
    empirical_rel_error_pct: float
    empirical_underestimate_pct: float
    ipc2152_loss_w_per_m: float
    empirical_loss_w_per_m: float


def reference_width_um(
    current_a: float,
    thickness_um: float,
    is_outer: bool,
    delta_t_c: float,
) -> tuple[float, float]:
    """Tabulated IPC-2152 Fig 5-1 reference area (mil^2) and width (um) for a calibration point."""
    key = (float(delta_t_c), float(current_a))
    if key not in IPC2152_FIG51_REFERENCE_AREA_MIL2:
        raise KeyError(f"no tabulated IPC-2152 reference point for delta_t={delta_t_c} C, I={current_a} A")
    base_area_mil2 = IPC2152_FIG51_REFERENCE_AREA_MIL2[key]
    if is_outer:
        eff_area_mil2 = base_area_mil2
    else:
        # Conservative internal still-air no-plane cooling factor applied to the Universal Chart area.
        inner_area_scale = (IPC2152_OUTER_COOLING / IPC2152_INNER_COOLING) ** (
            1.0 / IPC2152_UNIVERSAL_AREA_EXP
        )
        eff_area_mil2 = base_area_mil2 * inner_area_scale
    width_um = (eff_area_mil2 * UM_PER_MIL * UM_PER_MIL) / thickness_um
    return eff_area_mil2, width_um


def run_calibration_audit(ambient_c: float = DEFAULT_AMBIENT_C) -> dict[str, Any]:
    """Run the full IPC-2152 & Plan Item 17 empirical-fit calibration and underestimate audit."""
    rows: list[AuditRow] = []
    for delta_t_c in AUDIT_DELTA_T_C:
        for layer_role in AUDIT_LAYER_ROLES:
            is_outer = layer_role == "outer"
            for copper_oz in AUDIT_COPPER_OZ:
                thickness_um = copper_oz * COPPER_OZ_TO_UM
                thickness_mm = thickness_um / 1000.0
                for current_a in AUDIT_CURRENTS_A:
                    ref_area, ref_w = reference_width_um(current_a, thickness_um, is_outer, delta_t_c)
                    ipc_w = ipc2152_universal_width_um(current_a, thickness_um, is_outer, delta_t_c)
                    emp_w = empirical_item17_width_mm(current_a, thickness_mm, delta_t_c) * 1000.0

                    ipc_rel = (ipc_w - ref_w) / ref_w * 100.0
                    emp_rel = (emp_w - ref_w) / ref_w * 100.0
                    ipc_under = max(0.0, -ipc_rel)
                    emp_under = max(0.0, -emp_rel)

                    ipc_loss = resistive_loss_w_per_m(current_a, ipc_w, thickness_um, ambient_c, delta_t_c)
                    emp_loss = resistive_loss_w_per_m(current_a, emp_w, thickness_um, ambient_c, delta_t_c)

                    rows.append(
                        AuditRow(
                            current_a=current_a,
                            copper_oz=copper_oz,
                            thickness_um=thickness_um,
                            layer_role=layer_role,
                            delta_t_c=delta_t_c,
                            ref_area_mil2=ref_area,
                            ref_width_um=ref_w,
                            ipc2152_width_um=ipc_w,
                            ipc2152_rel_error_pct=ipc_rel,
                            ipc2152_underestimate_pct=ipc_under,
                            empirical_width_um=emp_w,
                            empirical_rel_error_pct=emp_rel,
                            empirical_underestimate_pct=emp_under,
                            ipc2152_loss_w_per_m=ipc_loss,
                            empirical_loss_w_per_m=emp_loss,
                        )
                    )

    worst_ipc = max(rows, key=lambda r: r.ipc2152_underestimate_pct)
    worst_emp = max(rows, key=lambda r: r.empirical_underestimate_pct)
    worst_emp_outer = max((r for r in rows if r.layer_role == "outer"), key=lambda r: r.empirical_underestimate_pct)
    worst_emp_inner = max((r for r in rows if r.layer_role == "inner"), key=lambda r: r.empirical_underestimate_pct)

    # Plan Item 17 arithmetic fixture verification.
    fixture_i = empirical_item17_ampacity_a(1.0, 0.070, 60.0, ITEM17_EMPIRICAL_K)
    fixture_w_mm = empirical_item17_width_mm(fixture_i, 0.070, 60.0, ITEM17_EMPIRICAL_K)

    return {
        "schema_version": "1",
        "conditions": {
            "stackup": "1.6 mm FR-4 (IPC-2152 Fig 5-1 reference board)",
            "nearby_planes": "none (conservative worst-case no-plane baseline)",
            "cooling": "still air, natural convection",
            "ambient_temp_c": ambient_c,
            "outer_cooling_factor": IPC2152_OUTER_COOLING,
            "inner_cooling_factor": IPC2152_INNER_COOLING,
        },
        "valid_range": dict(VALID_RANGE),
        "audit_grid": {
            "currents_a": list(AUDIT_CURRENTS_A),
            "copper_oz": list(AUDIT_COPPER_OZ),
            "delta_t_c": list(AUDIT_DELTA_T_C),
            "layer_roles": list(AUDIT_LAYER_ROLES),
            "point_count": len(rows),
        },
        "item17_fixture": {
            "k": ITEM17_EMPIRICAL_K,
            "thickness_mm": 0.070,
            "width_mm": 1.0,
            "delta_t_c": 60.0,
            "computed_current_a": fixture_i,
            "inverse_width_mm": fixture_w_mm,
            "inverse_abs_error_mm": abs(fixture_w_mm - 1.0),
        },
        "summary": {
            "ipc2152_worst_underestimate_pct": worst_ipc.ipc2152_underestimate_pct,
            "ipc2152_max_overestimate_pct": max(r.ipc2152_rel_error_pct for r in rows),
            "ipc2152_worst_case_point": asdict(worst_ipc),
            "empirical_worst_underestimate_pct": worst_emp.empirical_underestimate_pct,
            "empirical_worst_case_point": asdict(worst_emp),
            "empirical_outer_worst_underestimate_pct": worst_emp_outer.empirical_underestimate_pct,
            "empirical_inner_worst_underestimate_pct": worst_emp_inner.empirical_underestimate_pct,
        },
        "rows": [asdict(r) for r in rows],
    }


def preview_trace_width(
    current_a: float,
    thickness_um: float,
    is_outer: bool = True,
    delta_t_c: float = DEFAULT_DELTA_T_C,
    ambient_c: float = DEFAULT_AMBIENT_C,
    model: str = "ipc2152",
    nominal_um: float = 0.0,
    hard_floor_um: float = 0.0,
    units_per_um: float = 10.0,
) -> dict[str, Any]:
    """Pre-route width preview combining electrical sizing, resistive loss, and SES tick ceiling."""
    err = _validate_inputs(current_a, thickness_um, delta_t_c, ambient_c)
    if err is not None:
        return {"resolved": False, "unresolved_reason": err}
    if model not in ("ipc2152", "empirical"):
        return {"resolved": False, "unresolved_reason": f"unknown model '{model}' (use ipc2152 or empirical)"}
    try:
        if model == "ipc2152":
            elec_w_um = ipc2152_universal_width_um(current_a, thickness_um, is_outer, delta_t_c)
        else:
            elec_w_um = empirical_item17_width_mm(current_a, thickness_um / 1000.0, delta_t_c) * 1000.0
        floors = apply_width_floors_ses_ceil(nominal_um, hard_floor_um, elec_w_um, units_per_um)
        loss_elec = resistive_loss_w_per_m(current_a, elec_w_um, thickness_um, ambient_c, delta_t_c)
        loss_enc = resistive_loss_w_per_m(current_a, floors["encoded_um"], thickness_um, ambient_c, delta_t_c)
    except ValueError as exc:
        return {"resolved": False, "unresolved_reason": str(exc)}

    return {
        "resolved": True,
        "model": model,
        "current_a": current_a,
        "thickness_um": thickness_um,
        "layer_role": "outer" if is_outer else "inner",
        "ambient_c": ambient_c,
        "delta_t_c": delta_t_c,
        "electrical_width_um": elec_w_um,
        "electrical_loss_w_per_m": loss_elec,
        "encoded_loss_w_per_m": loss_enc,
        **floors,
    }


def format_markdown_report(report: dict[str, Any]) -> str:
    """Format the calibration audit dictionary as a concise Markdown summary."""
    s = report["summary"]
    fx = report["item17_fixture"]
    c = report["conditions"]
    lines = [
        "# IPC-2152 & Plan Item 17 Empirical-Fit Calibration Audit",
        "",
        f"- **Stackup:** {c['stackup']}",
        f"- **Nearby planes:** {c['nearby_planes']}",
        f"- **Cooling:** {c['cooling']} (ambient {c['ambient_temp_c']:.1f} C; "
        f"outer factor {c['outer_cooling_factor']:.2f}, inner factor {c['inner_cooling_factor']:.2f})",
        f"- **Grid:** {report['audit_grid']['point_count']} points "
        f"(0.5-10 A, 0.5-3 oz, outer/inner, 10-60 C)",
        f"- **Item 17 fixture:** K={fx['k']}, t={fx['thickness_mm']} mm, w={fx['width_mm']} mm, "
        f"dT={fx['delta_t_c']} K -> I={fx['computed_current_a']:.6f} A, "
        f"inverse w={fx['inverse_width_mm']:.6f} mm",
        f"- **IPC-2152 model worst underestimate:** {s['ipc2152_worst_underestimate_pct']:.2f}% "
        f"(max conservative margin +{s['ipc2152_max_overestimate_pct']:.2f}%)",
        f"- **Empirical fit worst underestimate:** {s['empirical_worst_underestimate_pct']:.2f}% "
        f"(outer: {s['empirical_outer_worst_underestimate_pct']:.2f}%, "
        f"inner: {s['empirical_inner_worst_underestimate_pct']:.2f}%)",
        "",
        "| dT (C) | Layer | Copper (oz) | I (A) | Ref (um) | IPC-2152 (um) | Emp (um) | Emp under (%) |",
        "|---:|---|---:|---:|---:|---:|---:|---:|",
    ]
    for r in report["rows"]:
        if r["delta_t_c"] in (10.0, 60.0) and r["current_a"] in (1.0, 2.0, 5.0, 10.0) and r["copper_oz"] in (0.5, 1.0, 2.0):
            lines.append(
                f"| {r['delta_t_c']:.0f} | {r['layer_role']} | {r['copper_oz']:.1f} | "
                f"{r['current_a']:.1f} | {r['ref_width_um']:.1f} | {r['ipc2152_width_um']:.1f} | "
                f"{r['empirical_width_um']:.1f} | {r['empirical_underestimate_pct']:.1f} |"
            )
    return "\n".join(lines) + "\n"


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="IPC-2152 steady-state ampacity calibration audit and pre-route width preview."
    )
    parser.add_argument("--json", action="store_true", help="Emit structured JSON output")
    parser.add_argument("--markdown", action="store_true", help="Emit Markdown audit summary")
    parser.add_argument("--preview", action="store_true", help="Run single-trace pre-route width preview")
    parser.add_argument("--current", type=float, default=1.0, help="Continuous current in A (--preview)")
    parser.add_argument("--copper-oz", type=float, default=None, help="Copper weight in oz/ft^2 (--preview)")
    parser.add_argument("--thickness-um", type=float, default=None, help="Finished copper thickness in um (--preview)")
    parser.add_argument("--inner", action="store_true", help="Treat layer as inner copper (--preview)")
    parser.add_argument("--delta-t", type=float, default=DEFAULT_DELTA_T_C, help="Allowed temperature rise in C")
    parser.add_argument("--ambient", type=float, default=DEFAULT_AMBIENT_C, help="Ambient temperature in C")
    parser.add_argument("--nominal-um", type=float, default=0.0, help="Nominal track width in um (--preview)")
    parser.add_argument("--floor-um", type=float, default=0.0, help="Hard fabricator width floor in um (--preview)")
    parser.add_argument("--units-per-um", type=float, default=10.0, help="SES ticks per um (--preview)")
    parser.add_argument(
        "--model",
        choices=("ipc2152", "empirical"),
        default="ipc2152",
        help="Sizing model for --preview",
    )
    args = parser.parse_args(argv)

    if args.preview:
        if args.thickness_um is not None:
            thickness_um = args.thickness_um
        elif args.copper_oz is not None:
            thickness_um = args.copper_oz * COPPER_OZ_TO_UM
        else:
            thickness_um = 17.5 if args.inner else 35.0
        res = preview_trace_width(
            current_a=args.current,
            thickness_um=thickness_um,
            is_outer=not args.inner,
            delta_t_c=args.delta_t,
            ambient_c=args.ambient,
            model=args.model,
            nominal_um=args.nominal_um,
            hard_floor_um=args.floor_um,
            units_per_um=args.units_per_um,
        )
        if args.json:
            print(json.dumps(res, indent=2, sort_keys=True))
        elif res["resolved"]:
            print(
                f"{res['model']} ({res['layer_role']}, t={res['thickness_um']:.1f} um, "
                f"dT={res['delta_t_c']:.1f} C): I={res['current_a']:.3f} A -> "
                f"electrical={res['electrical_width_um']:.2f} um, "
                f"encoded={res['encoded_um']:.2f} um ({res['ses_ticks']} ticks, "
                f"governed by {res['governing_source']}), "
                f"loss={res['encoded_loss_w_per_m']:.3f} W/m"
            )
        else:
            print(f"UNRESOLVED: {res['unresolved_reason']}", file=sys.stderr)
        return 0 if res["resolved"] else 2

    report = run_calibration_audit(ambient_c=args.ambient)
    if args.json:
        print(json.dumps(report, indent=2, sort_keys=True))
    elif args.markdown:
        print(format_markdown_report(report), end="")
    else:
        s = report["summary"]
        fx = report["item17_fixture"]
        print(
            f"IPC-2152 calibration audit: {report['audit_grid']['point_count']} points "
            f"(0.5..10 A, 0.5..3 oz, outer/inner, 10..60 C)"
        )
        print(
            f"  Item 17 fixture: I={fx['computed_current_a']:.6f} A (~6.8 A), "
            f"inverse w={fx['inverse_width_mm']:.6f} mm"
        )
        print(
            f"  IPC-2152 conservative model worst underestimate: "
            f"{s['ipc2152_worst_underestimate_pct']:.2f}% "
            f"(max margin +{s['ipc2152_max_overestimate_pct']:.2f}%)"
        )
        print(
            f"  Empirical fit worst underestimate: "
            f"{s['empirical_worst_underestimate_pct']:.2f}% "
            f"(outer {s['empirical_outer_worst_underestimate_pct']:.2f}%, "
            f"inner {s['empirical_inner_worst_underestimate_pct']:.2f}%)"
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
