#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 Lee Farrand
"""Generate the six item 307 loop fixtures and solve partial inductance with PyPEEC 5.8.0."""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

HERE = Path(__file__).resolve().parent
FIXTURES_DIR = HERE / "fixtures"

COPPER_THICKNESS_MM = 0.035
COPPER_RESISTIVITY_OHM_M = 1.724e-8
BOARD_X_MM = 42.0
BOARD_Y_MM = 32.0
PLANE_MIN_MM = (1.0, 1.0)
PLANE_MAX_MM = (41.0, 31.0)
X0_MM = 10.0
Y_VIN_MM = 18.0
Y_GND_MM = 21.0
TRACE_WIDTH_MM = 2.0
VIA_DRILL_MM = 0.3
VIA_SIZE_MM = 0.6

FIXTURES = [
    {"id": "loop_small_4l",  "four_layer": True,  "h_mm": 0.210, "lx_mm": 6.0,  "h_detour_mm": 0.0, "w_mm": TRACE_WIDTH_MM},
    {"id": "loop_medium_4l", "four_layer": True,  "h_mm": 0.210, "lx_mm": 12.0, "h_detour_mm": 4.0, "w_mm": TRACE_WIDTH_MM},
    {"id": "loop_large_4l",  "four_layer": True,  "h_mm": 0.210, "lx_mm": 20.0, "h_detour_mm": 8.0, "w_mm": TRACE_WIDTH_MM},
    {"id": "loop_small_2l",  "four_layer": False, "h_mm": 1.540, "lx_mm": 6.0,  "h_detour_mm": 0.0, "w_mm": TRACE_WIDTH_MM},
    {"id": "loop_medium_2l", "four_layer": False, "h_mm": 1.540, "lx_mm": 12.0, "h_detour_mm": 4.0, "w_mm": TRACE_WIDTH_MM},
    {"id": "loop_large_2l",  "four_layer": False, "h_mm": 1.540, "lx_mm": 20.0, "h_detour_mm": 8.0, "w_mm": TRACE_WIDTH_MM},
]


def make_kicad_pcb(spec: dict) -> str:
    four_layer = spec["four_layer"]
    h_mm = spec["h_mm"]
    lx_mm = spec["lx_mm"]
    h_det = spec["h_detour_mm"]
    w_mm = spec["w_mm"]
    x0 = X0_MM
    x1 = x0 + lx_mm
    y_vin = Y_VIN_MM
    y_gnd = Y_GND_MM
    plane_layer = "In1.Cu" if four_layer else "B.Cu"
    board_thick = (2.0 * h_mm + 1.065 + 4.0 * COPPER_THICKNESS_MM) if four_layer else (h_mm + 2.0 * COPPER_THICKNESS_MM)

    lines = [
        '(kicad_pcb (version 20240108) (generator "item307")',
        f"  (general (thickness {board_thick:.4f}))",
        "  (layers",
        '    (0 "F.Cu" signal)',
    ]
    if four_layer:
        lines += [
            '    (4 "In1.Cu" power)',
            '    (6 "In2.Cu" signal)',
        ]
    lines += [
        '    (31 "B.Cu" signal)',
        '    (44 "Edge.Cuts" user)',
        "  )",
        "  (setup",
        "    (stackup",
        f'      (layer "F.Cu" (type "copper") (thickness {COPPER_THICKNESS_MM:.3f}))',
    ]
    if four_layer:
        lines += [
            f'      (layer "dielectric 1" (type "prepreg") (thickness {h_mm:.4f}) (material "FR4") (epsilon_r 4.2))',
            f'      (layer "In1.Cu" (type "copper") (thickness {COPPER_THICKNESS_MM:.3f}))',
            '      (layer "dielectric 2" (type "core") (thickness 1.0650) (material "FR4") (epsilon_r 4.4))',
            f'      (layer "In2.Cu" (type "copper") (thickness {COPPER_THICKNESS_MM:.3f}))',
            f'      (layer "dielectric 3" (type "prepreg") (thickness {h_mm:.4f}) (material "FR4") (epsilon_r 4.2))',
        ]
    else:
        lines += [
            f'      (layer "dielectric 1" (type "core") (thickness {h_mm:.4f}) (material "FR4") (epsilon_r 4.4))',
        ]
    lines += [
        f'      (layer "B.Cu" (type "copper") (thickness {COPPER_THICKNESS_MM:.3f}))',
        "    )",
        "  )",
        '  (net 0 "")',
        '  (net 1 "VIN")',
        '  (net 2 "SW")',
        '  (net 3 "GND")',
        f'  (gr_rect (start 0 0) (end {BOARD_X_MM:.1f} {BOARD_Y_MM:.1f}) (stroke (width 0.1)) (layer "Edge.Cuts"))',
        f'  (footprint "Capacitor_SMD:C_1206" (layer "F.Cu") (at {x0:.1f} 19.5)',
        '    (property "Reference" "C1")',
        '    (property "Value" "10uF X7R")',
        '    (pad "1" smd rect (at 0 -1.5) (size 1.2 1.2) (layers "F.Cu") (net 1 "VIN"))',
        '    (pad "2" smd rect (at 0 1.5) (size 1.2 1.2) (layers "F.Cu") (net 3 "GND"))',
        "  )",
        f'  (footprint "Package_SO:SOIC-8" (layer "F.Cu") (at {x1:.1f} 19.5)',
        '    (property "Reference" "U1")',
        '    (property "Value" "BUCK")',
        '    (pad "1" smd rect (at 0 -1.5) (size 1.2 1.2) (layers "F.Cu") (net 1 "VIN") (pinfunction "VIN"))',
        '    (pad "2" smd rect (at 0 0) (size 1.2 1.2) (layers "F.Cu") (net 2 "SW") (pinfunction "SW"))',
        '    (pad "3" smd rect (at 0 1.5) (size 1.2 1.2) (layers "F.Cu") (net 3 "GND") (pinfunction "GND"))',
        "  )",
    ]
    if h_det > 0.0:
        lines += [
            f'  (segment (start {x0:.1f} {y_vin:.1f}) (end {x0:.1f} {y_vin - h_det:.1f}) (width {w_mm:.1f}) (layer "F.Cu") (net 1))',
            f'  (segment (start {x0:.1f} {y_vin - h_det:.1f}) (end {x1:.1f} {y_vin - h_det:.1f}) (width {w_mm:.1f}) (layer "F.Cu") (net 1))',
            f'  (segment (start {x1:.1f} {y_vin - h_det:.1f}) (end {x1:.1f} {y_vin:.1f}) (width {w_mm:.1f}) (layer "F.Cu") (net 1))',
        ]
    else:
        lines += [
            f'  (segment (start {x0:.1f} {y_vin:.1f}) (end {x1:.1f} {y_vin:.1f}) (width {w_mm:.1f}) (layer "F.Cu") (net 1))',
        ]
    lines += [
        f'  (via (at {x0:.1f} {y_gnd:.1f}) (size {VIA_SIZE_MM:.1f}) (drill {VIA_DRILL_MM:.1f}) (layers "F.Cu" "B.Cu") (net 3))',
        f'  (via (at {x1:.1f} {y_gnd:.1f}) (size {VIA_SIZE_MM:.1f}) (drill {VIA_DRILL_MM:.1f}) (layers "F.Cu" "B.Cu") (net 3))',
        f'  (zone (net 3) (net_name "GND") (layer "{plane_layer}") (min_thickness 0.2)',
        "    (connect_pads yes (clearance 0.2))",
        f"    (polygon (pts (xy {PLANE_MIN_MM[0]:.1f} {PLANE_MIN_MM[1]:.1f}) (xy {PLANE_MAX_MM[0]:.1f} {PLANE_MIN_MM[1]:.1f}) (xy {PLANE_MAX_MM[0]:.1f} {PLANE_MAX_MM[1]:.1f}) (xy {PLANE_MIN_MM[0]:.1f} {PLANE_MAX_MM[1]:.1f})))",
        f'    (filled_polygon (layer "{plane_layer}") (pts (xy {PLANE_MIN_MM[0]:.1f} {PLANE_MIN_MM[1]:.1f}) (xy {PLANE_MAX_MM[0]:.1f} {PLANE_MIN_MM[1]:.1f}) (xy {PLANE_MAX_MM[0]:.1f} {PLANE_MAX_MM[1]:.1f}) (xy {PLANE_MIN_MM[0]:.1f} {PLANE_MAX_MM[1]:.1f})))',
        "  )",
        ")",
    ]
    return "\n".join(lines) + "\n"


def _rect_poly(x0: float, y0: float, x1: float, y1: float) -> list[list[float]]:
    return [[x0 * 1e-3, y0 * 1e-3], [x1 * 1e-3, y0 * 1e-3], [x1 * 1e-3, y1 * 1e-3], [x0 * 1e-3, y1 * 1e-3]]


def solve_pypeec(spec: dict, dx_mm: float = 0.5, freq_hz: float = 100e6, pure_vertical: bool = False) -> float:
    import pypeec  # type: ignore

    h_mm = spec["h_mm"]
    lx_mm = spec["lx_mm"]
    h_det = spec["h_detour_mm"]
    w_mm = spec["w_mm"]
    n_diel = int(round(h_mm / COPPER_THICKNESS_MM))
    x0 = X0_MM
    x1 = x0 + lx_mm
    y_vin = Y_VIN_MM
    y_gnd = Y_GND_MM
    hw = 0.5 * w_mm
    ox = PLANE_MIN_MM[0] - 0.5 * dx_mm
    oy = PLANE_MIN_MM[1] - 0.5 * dx_mm
    vr = 0.45 * dx_mm

    shapes_cu = [
        {
            "shape_layer": ["plane"],
            "shape_operation": "add",
            "shape_type": "polygon",
            "shape_data": {"buffer": 0.0, "coord_shell": _rect_poly(PLANE_MIN_MM[0], PLANE_MIN_MM[1], PLANE_MAX_MM[0], PLANE_MAX_MM[1]), "coord_holes": []},
        }
    ]
    if h_det > 0.0:
        for shell in (
            _rect_poly(x0 - hw, y_vin - h_det - hw, x0 + hw, y_vin + hw),
            _rect_poly(x0 - hw, y_vin - h_det - hw, x1 + hw, y_vin - h_det + hw),
            _rect_poly(x1 - hw, y_vin - h_det - hw, x1 + hw, y_vin + hw),
        ):
            shapes_cu.append({"shape_layer": ["top"], "shape_operation": "add", "shape_type": "polygon",
                              "shape_data": {"buffer": 0.0, "coord_shell": shell, "coord_holes": []}})
    else:
        shapes_cu.append({"shape_layer": ["top"], "shape_operation": "add", "shape_type": "polygon",
                          "shape_data": {"buffer": 0.0, "coord_shell": _rect_poly(x0 - hw, y_vin - hw, x1 + hw, y_vin + hw), "coord_holes": []}})

    if pure_vertical:
        shapes_cu.append({"shape_layer": ["plane", "diel", "top"], "shape_operation": "add", "shape_type": "polygon",
                          "shape_data": {"buffer": 0.0, "coord_shell": _rect_poly(x1 - vr, y_vin - vr, x1 + vr, y_vin + vr), "coord_holes": []}})
        src_shapes = [{"shape_layer": ["top"], "shape_operation": "add", "shape_type": "polygon",
                       "shape_data": {"buffer": 0.0, "coord_shell": _rect_poly(x0 - vr, y_vin - vr, x0 + vr, y_vin + vr), "coord_holes": []}}]
        sink_shapes = [{"shape_layer": ["plane"], "shape_operation": "add", "shape_type": "polygon",
                        "shape_data": {"buffer": 0.0, "coord_shell": _rect_poly(x0 - vr, y_vin - vr, x0 + vr, y_vin + vr), "coord_holes": []}}]
    else:
        shapes_cu.append({"shape_layer": ["top"], "shape_operation": "add", "shape_type": "polygon",
                          "shape_data": {"buffer": 0.0, "coord_shell": _rect_poly(x1 - hw, y_vin, x1 + hw, y_gnd + 0.5), "coord_holes": []}})
        shapes_cu.append({"shape_layer": ["top"], "shape_operation": "add", "shape_type": "polygon",
                          "shape_data": {"buffer": 0.0, "coord_shell": _rect_poly(x0 - 0.6, y_gnd - 0.6, x0 + 0.6, y_gnd + 0.6), "coord_holes": []}})
        shapes_cu.append({"shape_layer": ["plane", "diel", "top"], "shape_operation": "add", "shape_type": "polygon",
                          "shape_data": {"buffer": 0.0, "coord_shell": _rect_poly(x1 - vr, y_gnd - vr, x1 + vr, y_gnd + vr), "coord_holes": []}})
        shapes_cu.append({"shape_layer": ["plane", "diel", "top"], "shape_operation": "add", "shape_type": "polygon",
                          "shape_data": {"buffer": 0.0, "coord_shell": _rect_poly(x0 - vr, y_gnd - vr, x0 + vr, y_gnd + vr), "coord_holes": []}})
        src_shapes = [{"shape_layer": ["top"], "shape_operation": "add", "shape_type": "polygon",
                       "shape_data": {"buffer": 0.0, "coord_shell": _rect_poly(x0 - vr, y_vin - vr, x0 + vr, y_vin + vr), "coord_holes": []}}]
        sink_shapes = [{"shape_layer": ["top"], "shape_operation": "add", "shape_type": "polygon",
                        "shape_data": {"buffer": 0.0, "coord_shell": _rect_poly(x0 - vr, y_gnd - vr, x0 + vr, y_gnd + vr), "coord_holes": []}}]

    data_geometry = {
        "mesh_type": "shape",
        "data_voxelize": {
            "param": {
                "dx": dx_mm * 1e-3,
                "dy": dx_mm * 1e-3,
                "dz": COPPER_THICKNESS_MM * 1e-3,
                "cz": 0.0,
                "simplify": 1.0e-6,
                "construct": None,
                "xy_min": [ox * 1e-3, oy * 1e-3],
                "xy_max": [(PLANE_MAX_MM[0] + 0.5 * dx_mm) * 1e-3, (PLANE_MAX_MM[1] + 0.5 * dx_mm) * 1e-3],
            },
            "layer_stack": [
                {"n_layer": 1, "tag_layer": "plane"},
                {"n_layer": n_diel, "tag_layer": "diel"},
                {"n_layer": 1, "tag_layer": "top"},
            ],
            "geometry_shape": {"copper": shapes_cu, "src": src_shapes, "sink": sink_shapes},
        },
        "data_point": {"check_cloud": True, "filter_cloud": True, "pts_cloud": []},
        "data_resampling": {"use_reduce": False, "use_resample": False, "resampling_factor": [1, 1, 1]},
        "data_conflict": {
            "resolve_rules": True,
            "resolve_random": False,
            "conflict_rules": [
                {"domain_resolve": ["copper"], "domain_keep": ["src"]},
                {"domain_resolve": ["copper"], "domain_keep": ["sink"]},
            ],
        },
        "data_integrity": {
            "check_integrity": True,
            "domain_connected": {"c": {"domain_group": [["copper"], ["src"], ["sink"]], "connected": True}},
            "domain_adjacent": {"t": {"domain_group": [["src"], ["sink"]], "connected": False}},
        },
    }
    data_problem = {
        "material_def": {"cu": {"domain_list": ["copper", "src", "sink"], "material_type": "electric", "orientation_type": "isotropic", "var_type": "lumped"}},
        "source_def": {
            "src": {"domain_list": ["src"], "source_type": "current", "var_type": "lumped"},
            "sink": {"domain_list": ["sink"], "source_type": "voltage", "var_type": "lumped"},
        },
        "sweep_solver": {
            "f": {
                "init": None,
                "param": {
                    "freq": freq_hz,
                    "material_val": {"cu": {"rho_re": COPPER_RESISTIVITY_OHM_M, "rho_im": 0.0}},
                    "source_val": {
                        "src": {"I_re": 1.0, "I_im": 0.0, "Y_re": 1.0e-6, "Y_im": 0.0},
                        "sink": {"V_re": 0.0, "V_im": 0.0, "Z_re": 1.0e-6, "Z_im": 0.0},
                    },
                },
            }
        },
    }
    data_tolerance = {
        "green_options": {"simplify": 1.0e-6, "use_exact": True},
        "coupling_options": {"method": "fft", "split": True, "fft_options": {"library": "SciPy", "scipy_worker": -1, "fftw_thread": -1, "fftw_cache": True, "fftw_timeout": 100.0, "fftw_byte_align": 16}},
        "factorization_options": {"schur": True, "library": "SuperLU", "pyamg_options": {"tol": 1.0e-6, "solver": "root", "krylov": None}, "pardiso_options": {"thread_pardiso": -1, "thread_mkl": -1}},
        "condition_options": {"check": False, "norm_options": {"t_est": 2, "itmax": 5}},
        "solver_options": {
            "coupling": "direct",
            "status_options": {"ignore_status": False, "ignore_res": True, "rel_tol": 1.0e-3, "abs_tol": 1.0e-9},
            "power_options": {"stop": True, "n_min": 4, "n_cmp": 3, "rel_tol": 1.0e-4, "abs_tol": 1.0e-10},
            "direct_options": {"solver": "gmres", "rel_tol": 1.0e-6, "abs_tol": 1.0e-12, "n_inner": 20, "n_outer": 20},
        },
    }
    data_voxel = pypeec.run_mesher_data(data_geometry)
    data_sol = pypeec.run_solver_data(data_voxel, data_problem, data_tolerance)
    sv = data_sol["data_sweep"]["f"]["source_values"]
    z = (sv["src"]["V"] - sv["sink"]["V"]) / sv["src"]["I"]
    return float((z.imag / (2.0 * math.pi * freq_hz)) * 1e9)


def write_fixtures() -> None:
    FIXTURES_DIR.mkdir(parents=True, exist_ok=True)
    for spec in FIXTURES:
        (FIXTURES_DIR / f"{spec['id']}.kicad_pcb").write_text(make_kicad_pcb(spec), encoding="utf-8", newline="\n")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--write-fixtures-only", action="store_true")
    parser.add_argument("--dx-mm", type=float, default=0.5)
    parser.add_argument("--freq-hz", type=float, default=100e6)
    args = parser.parse_args()
    write_fixtures()
    if args.write_fixtures_only:
        print(f"wrote {len(FIXTURES)} fixtures to {FIXTURES_DIR}")
        return 0
    rows = []
    for spec in FIXTURES:
        l_full = solve_pypeec(spec, dx_mm=args.dx_mm, freq_hz=args.freq_hz, pure_vertical=False)
        l_pure = solve_pypeec(spec, dx_mm=args.dx_mm, freq_hz=args.freq_hz, pure_vertical=True)
        rows.append({"id": spec["id"], "pypeec_full_nh": round(l_full, 4), "pypeec_pure_nh": round(l_pure, 4)})
        print(f"{spec['id']}: full={l_full:.4f} nH, pure={l_pure:.4f} nH", flush=True)
    print(json.dumps(rows, indent=2))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
