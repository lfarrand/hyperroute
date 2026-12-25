# Item 254. Via and neck-down heating against published coupons

This record compares HyperRoute's coupled thermal and DC solver (`solve_coupled_thermal_dc`) and its standalone via current check (`check_via_currents`, item 306) against published via-heating coupon measurements.

**Result:** Via heating and neck-down heating are **not validated**. The published coupon articles omit critical geometric inputs, the narrow-trace coupons exceed the 15% temperature-rise target on the hot (conservative) side, and no published measured neck-down coupon with full geometry was found.

## 1. Sources and licence terms

Three publications describe the same two-layer FR-4 test coupon fabricated and microsectioned by Prototron Circuits and measured for dielectric thermal conductivity by C-Therm Technologies:

1. D. G. Brooks, "Empirical Confirmation of Via Temperatures", *Printed Circuit Design & Fab* (PCD&F), 29 January 2016: `https://www.pcdandf.com/pcdesign/index.php/magazine/10604-thermal-modeling-1602`
2. J. Adam and D. Brooks, "TRM Case Study No. 2: Electric Current and VIA Temperature - Experiment vs. Simulation", ADAM Research / UltraCAD Design, February 2016: `https://www.adam-research.de/pdfs/TRM_CaseStudy2.pdf`
3. D. Brooks and J. Adam, "Vias Are Cooler Than We Think", *Signal Integrity Journal*, 26 November 2019 (cited as reference `[4]` in `docs/research/parallel-deep-research-2026-12-22/REPORT-02-insulation-high-current.md`): `https://www.signalintegrityjournal.com/articles/1459-vias-are-cooler-than-we-think`

All three publications are copyrighted articles. This repository copies no text, figure, or table layout from them. It cites only the published factual dimensions and thermocouple readings with attribution.

## 2. Published geometry versus omitted geometry

### Published parameters used without fitting

| Parameter | Published value | Source |
|---|---|---|
| Board area | 165 mm x 53 mm | TRM Case Study No. 2, p. 1-2 |
| Board thickness | Approximately 60 mil (1524 um) FR-4 | PCD&F, TRM Case Study No. 2, SIJ |
| FR-4 in-plane thermal conductivity | 0.679 W/(m*K) | C-Therm measurement (PCD&F, TRM Case Study No. 2) |
| FR-4 through-plane thermal conductivity | 0.512 W/(m*K) | C-Therm measurement (PCD&F, TRM Case Study No. 2) |
| Microsectioned outer copper thickness | Top 2.1 mil (53.34 um), bottom 2.9 mil (73.66 um) | PCD&F footnote 2, TRM Case Study No. 2 |
| Trace widths | 27 mil (685.8 um) and 200 mil (5080.0 um) | PCD&F, TRM Case Study No. 2, SIJ |
| Trace length | 6.0 in (152.4 mm): 3.0 in (76.2 mm) top + 3.0 in (76.2 mm) bottom | PCD&F, TRM Case Study No. 2, SIJ |
| Via drill diameter | 10 mil (254 um; 0.26 mm in SIJ) | PCD&F, TRM Case Study No. 2, SIJ |
| Mounting and air | Horizontal, 2.5 in above plywood, still air, 25 C ambient | PCD&F, TRM Case Study No. 2 |
| Thermocouple location | Trace at 2/3 of distance from end pad to via; 30 Ga tip at via | PCD&F, TRM Case Study No. 2 |
| Measured currents | 4.75 A, 6.65 A (27 mil); 4.75 A, 8.55 A (200 mil) | PCD&F, TRM Case Study No. 2, SIJ |

### Parameters omitted from the published papers

These inputs are not published as measured values and trigger the item 254 kill criterion:

- **Microsectioned via barrel wall thickness:** The papers report microsectioned outer copper thicknesses (2.1 mil top, 2.9 mil bottom) from nominal 0.5 oz base plus 1.0 oz plating, but describe the via barrel only as nominal 1.0 oz or 0.03 mm (30 um).
- **Via pad (annular ring) diameter:** Not stated numerically.
- **End-pad geometry and trace Y coordinates:** Shown only in a photograph without dimensions.
- **Measured surface emissivity:** Not measured (TRM Case Study No. 2 assumed 0.95).
- **Measured neck-down coupons:** No published thermocouple or IR measurement dataset for a trace neck-down with full geometry was found in the cited sources or public literature.

## 3. Four-coupon comparison (4.75 A to 8.55 A)

HyperRoute ran `solve_coupled_thermal_dc` at commit `8df7a18c` with `NaturalSurfaceLoss` (`TopUp`, emissivity `0.90`), `cell_size_um = 685.8` (one exact cell width for the 27 mil trace), `max_dielectric_sublayers = 3`, `via_plating_um = 30.0` (SIJ nominal `0.03 mm`), `via_pad_um = 600.0`, and `ambient_c = 25.0`. No parameter was fitted.

| Coupon | Current (A) | Measured trace (C) | Measured via (C) | Measured hot spot | HR trace (C) | HR trace dT err | HR via top (C) | HR via mean (C) | HR via mean dT err | Hot-spot order (mean) | Item 306 @ 10 K (A) | Item 306 @ meas dT (A) |
|---|---:|---:|---:|---|---:|---:|---:|---:|---:|---|---:|---:|
| (a) 27 mil | 4.75 | 66.0 | 64.5 | Trace | 73.36 | +17.95% | 73.53 | 72.48 | +20.19% | Match | 1.07 | 1.96 |
| (b) 27 mil | 6.65 | 114.0 | 109.0 | Trace | 132.73 | +21.05% | 132.53 | 129.98 | +24.97% | Match | 1.07 | 2.73 |
| (c) 200 mil | 4.75 | 30.5 | 31.5 | Via | 29.61 | -16.20% | 31.23 | 31.10 | -6.20% | Match | 1.07 | 0.89 |
| (d) 200 mil | 8.55 | 40.5 | 44.5 | Via | 39.46 | -6.72% | 44.98 | 44.53 | +0.18% | Match | 1.07 | 1.44 |

Key observations:

1. **Hot-spot order:** Using the via barrel mean temperature (`0.5 * (ViaTop + ViaBot)`), HyperRoute gives the measured hot-spot order on all 4 coupons at `30 um` plating (`Trace > Via` on 27 mil, `Via > Trace` on 200 mil). On `(a)`, `ViaTop` (`73.53 C`) is `0.17 C` above the trace (`73.36 C`) because the solver deposits half of the barrel Joule heat on the thinner `2.1 mil` top layer and does not couple the barrel directly to internal FR-4 sub-layers.
2. **Trace heat-sinking confirmed:** At `8.55 A` on the `200 mil` trace, HyperRoute predicts a via temperature of `44.53 C` (`+0.18%` rise error vs `44.5 C` measured). At a lower current (`6.65 A`) on the `27 mil` trace, HyperRoute predicts `129.98 C` at the identical via.
3. **Why narrow hot traces exceed the 15% target:** HyperRoute evaluates radiation and convection once per board face at the board-wide mean surface temperature (`~28-31 C`) rather than local `T^3` radiation at the hot trace (`66-114 C`). TRM Case Study No. 2 (p. 2) explicitly reported the same `+20%` overprediction on coupon `(b)` when radiation is plate-averaged instead of local.
4. **Item 306 standalone via check (`check_via_currents`):** Item 306 gives one fixed current limit (`1.07 A` at `10 K` rise) for all four coupons regardless of trace width. At the measured via rise of each coupon, Item 306 is conservative by `2.42x` to `5.94x`.

## 4. Sensitivity to undisclosed geometry and solver settings

| Configuration (`cs = 685.8 um` unless noted) | (a) Trace / ViaAvg (C) | (b) Trace / ViaAvg (C) | (c) Trace / ViaAvg (C) | (d) Trace / ViaAvg (C) | Hot-spot order (Top / Avg) |
|---|---:|---:|---:|---:|---|
| Measured (Brooks & Adam) | 66.0 / 64.5 | 114.0 / 109.0 | 30.5 / 31.5 | 40.5 / 44.5 | Trace, Trace, Via, Via |
| `NatLoss e=0.90`, `p=25 um` (HR default) | 73.45 / 73.88 | 132.98 / 133.53 | 29.70 / 31.50 | 39.77 / 45.91 | 2/4 / 2/4 (27 mil flips) |
| `NatLoss e=0.90`, `p=30 um` (SIJ `0.03 mm`) | 73.36 / 72.48 | 132.73 / 129.98 | 29.61 / 31.10 | 39.46 / 44.53 | 3/4 / 4/4 |
| `NatLoss e=0.95`, `p=35 um` (nominal 1.0 oz) | 72.66 / 70.90 | 131.05 / 126.14 | 29.45 / 30.72 | 38.98 / 43.30 | 4/4 / 4/4 |
| Fixed `h = 10 W/(m^2*K)`, `p=30 um` | 74.67 / 73.50 | 143.94 / 139.60 | 29.19 / 30.65 | 39.10 / 44.10 | 4/4 / 4/4 |
| Fixed `h = 12 W/(m^2*K)`, `p=30 um` | 70.26 / 69.45 | 131.37 / 128.22 | 28.74 / 30.18 | 37.54 / 42.45 | 3/4 / 4/4 |
| `NatLoss e=0.90`, `p=30 um`, `cs = 1000 um` | 92.33 / 89.55 | 184.83 / 175.77 | 30.01 / 31.42 | 40.81 / 45.65 | 4/4 / 4/4 (width quantized to 500 um) |
| `NatLoss e=0.90`, `p=30 um`, `cs = 500 um` | 66.34 / 67.31 | 114.60 / 116.67 | 29.99 / 31.45 | 40.75 / 45.74 | 2/4 / 2/4 (trace straddles 2 rows) |

The `p = 25 um` versus `p = 30-35 um` flip confirms that the hot-spot order on narrow traces depends directly on the undisclosed microsectioned via barrel wall thickness. The `cs = 1000 um` and `cs = 500 um` rows also show that coarse or unaligned grids quantize narrow trace widths through the 4x4 sub-cell rasterizer and can distort both total Joule power and via-entry heating.

## 5. Synthetic neck-down control (unvalidated)

Because no published measured neck-down coupon with full geometry was found, we ran a synthetic control on the same 2-layer board: a `200 mil` trace on `F.Cu` (`53.34 um`) narrowed to `27 mil` at the center for length `L_neck` at `6.65 A` (`cs = 685.8 um`, `NaturalSurfaceLoss` `TopUp`, `e = 0.90`).

| Neck length (mm) | Center temperature (C) | Temperature rise (K) | Wide trace temperature (C) | Total Joule power (W) |
|---:|---:|---:|---:|---:|
| 2.0 | 32.99 | 7.99 | 32.61 | 0.44 |
| 5.0 | 33.74 | 8.74 | 32.66 | 0.45 |
| 10.0 | 47.23 | 22.23 | 33.27 | 0.57 |
| 20.0 | 74.95 | 49.95 | 34.37 | 0.80 |
| 40.0 | 113.58 | 88.58 | 36.68 | 1.33 |
| 152.4 (full narrow) | 131.57 | 106.57 | 128.40 | 4.42 |

The coupled solver shows monotonic lateral heat-sinking for short neck-downs, but this behavior is not validated against hardware measurements.

## 6. Regression tests

- C++ fixtures: `tests/test_via_heating_calibration.cpp` (`kr_tests "[via_heating_calibration]"`)
- Python Item 306 coupon comparison: `python3 tools/ipc2152_calibration.py --via-coupons` and `tests/python/test_current_sizing.py`
