# Item 303. Root-cause diagnosis of still-air errors on SO-8 and PQFP-160

27 December 2026. This record documents the input-by-input audit, the controlled one-input ablations,
and the two physical model limits enforced by default in `src/thermal_dc.cpp`.
All measurements come from the [2003 Ph.D. thesis by Valérie C. Eveloy](https://doras.dcu.ie/17432/1/valerie_c._eveloy_20120702111458.pdf)
at Dublin City University (`CC BY-NC-ND 3.0`) and the six Texas Instruments JEDEC JESD51-7 data-sheet controls
listed in [PROVENANCE.json](../../../tests/fixtures/thermal_validation/PROVENANCE.json).

## 1. Input-by-input comparison against JEDEC and Eveloy (2003)

### SO-8 on EIA/JESD51-3 (1s0p) and EIA/JESD51-7 (2s2p)

- **Board dimensions.** Eveloy Figure 3.50 (p. 85) specifies `114.3 x 76.2 x 1.6 mm` FR-4.
  Both fixtures match these dimensions.
  In Figure 3.50(a), the package sits near one end (`~25 mm` from the edge) instead of at board center.
  Moving `U1` to `25.15 mm` from the edge changes `SO-8 1s0p` by `-0.27 K` and `SO-8 2s2p` by `-0.09 K`.
- **Copper stackup and trace geometry.** Eveloy Figure 3.50(b) gives `70 um` signal copper on FR-4 #1 (`1s0p`)
  and `70 / 35 / 35 / 70 um` with `360 / 710 / 360 um` dielectric on FR-4 #2 (`2s2p`).
  Eveloy Figure 4.12 (p. 120) models `71 um` tracking at `385 W/(m*K)` with local copper volume ratios of
  `25%`, `20%`, and `14.3%` (`k_1 = 96.3`, `k_2 = 77.0`, `k_3 = 55.0 W/(m*K)`).
  Changing top copper from `70 um` to `71 um` moves `SO-8 1s0p` by `-0.20 K`.
  JESD51-3 specifies `0.254 mm` (`+/-10%`) traces over at least `25 mm`.
  The fixture uses eight `0.25 mm x 25 mm` traces.
  Replacing `0.25 mm` with `0.254 mm` moves `SO-8 1s0p` by `-0.03 K`.
- **Substrate conductivity.** Eveloy Table 4.16 (p. 120) uses `k_in = 0.81 W/(m*K)` and `k_tp = 0.29 W/(m*K)`
  for FR-4 and `385 W/(m*K)` for copper. Both fixtures use these exact values.
- **Convection and radiation.** Eveloy Section 3.5.1 (pp. 83-85) tests horizontally in a `0.02832 m^3`
  EIA/JESD51-2 box at `0.5 W`, `20.0 C` ambient, and `0.92` coated emissivity.
  HyperRoute uses uniform horizontal-plate natural convection (`h_conv = 4.78` top, `2.36 W/(m^2*K)` bottom)
  and linearized radiation (`5.34 W/(m^2*K)` per face) at the board-mean rise (`3.17 K` top, `3.04 K` bottom).
  Evaluating a higher film coefficient at the hot spot (`12` or `15 W/(m^2*K)`) lowers `SO-8 1s0p` further
  to `-22.51 K` or `-26.34 K`.
  Board surface loss directly under the `4.9 x 3.9 mm` package body is `0.0089 W` (`1.77%` of `0.5 W`) on `1s0p`
  and `0.0024 W` (`0.48%`) on `2s2p`.
- **Board temperature profile check.** HyperRoute predicts a board surface temperature at the SO-8 pads (`x = 2.7 mm`)
  of `73.48 C` on `1s0p` and `40.43 C` on `2s2p` (`41.76 C` at `250 um`).
  From `x = 2.7 mm` to `15.0 mm`, the HyperRoute profile (`sweep_303 --profile`) matches Eveloy Figure 5.10 (p. 172) within `1` to `6 K`:

| Distance `x` from center (mm) | `1s0p` IR measured (Fig. 5.10a) | `1s0p` Flotherm CFD (Fig. 5.10a) | `1s0p` HyperRoute | `2s2p` IR measured (Fig. 5.10b) | `2s2p` Flotherm CFD (Fig. 5.10b) | `2s2p` HyperRoute |
|---:|---:|---:|---:|---:|---:|---:|
| 2.7 (lead foot) | ~77 C | ~74 C | 73.48 C | ~41-45 C | ~44-45 C | 40.43 C |
| 5.0 | ~63 C | ~62 C | 68.99 C | ~34 C | ~36 C | 36.85 C |
| 7.5 | ~53 C | ~52 C | 56.71 C | ~31 C | ~31 C | 30.16 C |
| 10.0 | ~45 C | ~45 C | 45.93 C | ~29 C | ~29 C | 26.53 C |
| 15.0 | ~36 C | ~37 C | 35.45 C | ~27 C | ~27 C | 24.86 C |
| **Junction `T_j`** | **124.3 C** | **117.6 (det.) / 109.8 (CTM)** | **106.58 C** | **84.9 C** | **90.4 (det.) / 80.9 (CTM)** | **74.24 C** |

- **Package heat paths (primary cause).** Eveloy Table 4.7 (p. 113) gives a six-node DELPHI shunted network:
  `R(J-TI) = 131.11`, `R(TI-TO*) = 12.49`, `R(TI-L) = 60.05`, `R(J-BI) = 118.40`, `R(BI-L) = 138.20`,
  `R(J-BO) = 154.48`, and `R(BO-L) = 44.47 C/W`.
  Its exact Thevenin resistance from `J` to `L` with adiabatic top and bottom is `70.65 C/W` (`70.66 C/W` in the fixture).
  Eveloy Table 5.5 and Table 5.8 (p. 171) show that this six-node CTM inside 3D Flotherm CFD already predicts
  `-14.5 K` (`-14.0%`, `109.8 C` compared to `124.3 C`) on `1s0p`, `-4.0 K` (`-6.2%`) on `2s2p`, and `-7.5 K` (`-14.6%`) on `IMS`.
  Compared to Eveloy's detailed 3D solid SO-8 model, the Table 4.7 CTM is low by `-7.8 K` on `1s0p`, `-9.5 K` on `2s2p`,
  and `-11.6 K` on `IMS`.
  HyperRoute (`106.58 C`) sits only `3.2 K` below Eveloy's 3D Flotherm CTM on `1s0p`.
  Also, the three independent Texas Instruments non-exposed leaded controls on standard JESD51-7 `2s2p` boards
  show the same unsafe low bias with verbatim vendor `RthetaJB` values and `250 um` grids:
  `DRV8833 PW` (`-23.78 K` at `1000 um`, `-21.96 K` at `250 um`),
  `OPA170 D` (`-26.03 K` at `1000 um`, `-23.10 K` at `250 um`), and
  `OPA170 DBV` (`-103.11 K` at `1000 um`, `-92.30 K` at `250 um`, `-81.82 K` even with zero tracks).
  All three exposed-pad JEDEC controls (`PWP16`, `RTY16`, `DDA8`) stay within `-0.13 K` to `-5.69 K`.
  In `add_package`, a two-resistor model without an exposed pad injects all `theta_jb` heat equally across all perimeter lead pads.
  It does not model internal leadframe asymmetry, lead-to-lead resistance, or the bottom-of-body air gap (`14.1%` to `16.5%` in Table 5.9).

### PQFP-160 on SEMI G42-88, Stage 1, and Stage 3

- **Vertical rising warm air (primary cause).** Eveloy Table 3.4 (p. 47) measures `8.6 K` to `11.2 K` higher
  temperatures on the top row (`A` to `E`) than on the bottom row (`K` to `O`) in every column:
  `A - K = +9.0 K` (both Design I) and `C - M = +11.2 K` (both Design III).
  Table 6.3 (p. 183) confirms `+17.8 K` thermal interaction at top `C` compared to `+9.0 K` at bottom `M`.
  HyperRoute applies one uniform Churchill-Chu vertical film at ambient air temperature (`13.2 C`) to all rows,
  giving `0.00 K` difference between `C` and `M` (`93.33 C` each).
- **Mixed package designs (secondary cause).** Eveloy Section 3.3.2 (p. 37) states that positions `B` to `E`
  and `L` to `O` use Design III (`20 mm` circular heat slug), while `A`, `F` to `I`, and `K` use Design I and `J` uses Design II.
  Table 3.13 (p. 53) measures Design III at `74.4 C` (`57.4 K` rise) compared to `80.6 C` (`63.6 K` rise) for Design II on SEMI G42-88.
  Calibrating Design III strictly on SEMI G42-88 (`theta_jb = 1.70 C/W`, predicting `74.39 C`) and applying it to `B` to `E`
  and `L` to `O` lowers `M` from `+16.63 K` (`+26.19%`) to `+9.18 K` (`+14.45%`), but three bottom-row probes (`L`, `M`, `N`)
  still exceed `10%` because the uniform film does not model rising warm air between rows.
- **Stage 1 H case path.** Measured `dT_jc` at Stage 1 `H` is `5.3 K` (thermistor) and `5.7 K` (IR, Table 3.2, p. 46).
  Changing `theta_jc` from `0.5` to `2.0 C/W` changes Stage 1 `H` by only `+0.10 K` (`72.35` to `72.45 K`).
  At half cell size (`750 um`), Stage 1 `H` moves from `+9.61%` to `+11.12%`.

## 2. Controlled one-input-at-a-time ablations

All trials ran with GCC 13 `-O3 -Werror -ffp-contract=off` on native WSL ext4 storage using [sweep.cpp](sweep.cpp).
Every run converged with relative energy-balance error below `1.5e-11`.
[results.csv](results.csv) records `153` data rows (`154` lines including the header) across all `11` fixtures and `20` trials.
Running `sweep_303 <fixtures> --profile` reproduces the `T(x)` profile table, surface film values, and under-body heat loss in Section 1 directly from the `reference` solves.
The table lists signed errors (`predicted - measured`, in K) and percentage of measured rise.

| Trial | `SO-8 1s0p U1` | `SO-8 2s2p U1` | `Stage 1 H` | `Stage 3 M` | `OPA170 D8` | `OPA170 DBV5` | `DRV8833 PW16` |
|---|---:|---:|---:|---:|---:|---:|---:|
| `reference` (`1000` / `1500 um`) | -17.72 (-17.0%) | -10.66 (-16.4%) | +6.35 (+9.6%) | +16.63 (+26.2%) | -26.03 (-17.4%) | -103.11 (-41.9%) | -23.78 (-23.1%) |
| `cell_500um` | -16.87 (-16.2%) | -9.62 (-14.8%) | — | — | -24.00 (-16.1%) | -92.97 (-37.8%) | -21.02 (-20.4%) |
| `cell_250um` | -17.14 (-16.4%) | -9.16 (-14.1%) | — | — | -23.10 (-15.5%) | -92.30 (-37.5%) | -21.96 (-21.3%) |
| `cell_500um_sub3` (360 um sublayers) | — | -8.66 (-13.3%) | — | — | -22.12 (-14.8%) | -89.13 (-36.3%) | -20.11 (-19.5%) |
| `no_tracks` | +10.67 (+10.2%) | -3.61 (-5.6%) | +24.93 (+37.8%) | +20.19 (+31.8%) | -11.93 (-8.0%) | -81.82 (-33.3%) | — |
| `fr4_iso_029` | +1.54 (+1.5%) | -9.15 (-14.1%) | +19.22 (+29.1%) | +27.92 (+44.0%) | -23.14 (-15.5%) | -99.15 (-40.3%) | — |
| `sublayers_0` | -20.82 (-20.0%) | -10.66 (-16.4%) | +4.05 (+6.1%) | +14.39 (+22.7%) | -26.04 (-17.4%) | -103.13 (-42.0%) | — |
| `emissivity_0` | -3.82 (-3.7%) | -6.57 (-10.1%) | +44.55 (+67.5%) | +58.21 (+91.7%) | -18.68 (-12.5%) | -96.37 (-39.2%) | — |
| `cu_71um` (Fig. 4.12) | -17.93 (-17.2%) | -10.71 (-16.5%) | — | — | — | — | — |
| `cu_35um` (diagnostic) | -8.14 (-7.8%) | -8.14 (-12.5%) | — | — | — | — | — |
| `axis_tracks_1000um` | -19.62 (-18.8%) | -10.94 (-16.9%) | — | — | — | — | — |
| `offcenter_25mm` (Fig. 3.50) | -17.99 (-17.3%) | -10.75 (-16.6%) | — | — | — | — | — |
| `case_top_plus_sides` | -21.06 (-20.2%) | -12.01 (-18.5%) | — | — | — | — | — |
| `trace_0254mm` (JESD51-3) | -17.75 (-17.0%) | -10.66 (-16.4%) | — | — | — | — | — |
| `fixed_h_12` (hot-spot film) | -22.51 (-21.6%) | — | — | — | — | — | — |
| `fixed_h_15` (hot-spot film) | -26.34 (-25.3%) | — | — | — | — | — | — |
| `theta_jb_101_87` (BI+BO only) | -3.18 (-3.0%) | +4.24 (+6.5%) | — | — | — | — | — |
| `cell_750um` (Stage 1) | — | — | +7.34 (+11.1%) | — | — | — | — |
| `theta_jc_2_0` | — | — | +6.45 (+9.8%) | — | — | — | — |
| `design3_semi_jb_1_70` | — | — | — | +9.18 (+14.5%) | — | — | — |

On `eveloy_semi_g42_88_pqfp160_cal`, the `design3_semi_jb_1_70` row in [results.csv](results.csv) calibrates `theta_jb = 1.70 C/W` against Eveloy Table 3.13 (`57.4 K` measured rise, `57.39 K` predicted, `-0.01 K` error).

## 3. Enforced still-air model limits and default refusals

No standard-supported change to one model input puts both `SO-8 1s0p` and `PQFP-160 Stage 3` within `10%`
without unphysical parameter fitting.
For this reason, `check_still_air_model_scope()` in `src/thermal_dc.cpp` now enforces two physical model limits
whenever `surface_loss` is active at zero air speed (`air_speed_m_s == 0.0`):

1. **`still_air.non_exposed_leaded_package`.** Refuses a powered two-resistor package (`power_w > 0`, `theta_jb` set)
   that has no usable exposed thermal pad contact and connects through two or more usable pad contacts on its mounting face.
   The check uses the exact same rasterized board-mask and positive-area contact filter as `add_package()`.
   An exposed pad over a board cutout or with zero area has no usable board contact and does not keep the package in scope.
   This excludes `SO-8 1s0p`, `SO-8 2s2p`, `PQFP-160` (`SEMI`, `Stage 1`, `Stage 3`), `DRV8833 PW16`, `OPA170 D8`,
   and `OPA170 DBV5`, while accepting exposed-pad packages with usable board contact (`DRV8833 PWP16`, `DRV8833 RTY16`, `TPS5430 DDA8`),
   single-pad packages, and direct copper heat loads.
2. **`still_air.vertical_stacked_heat_sources`.** Refuses a vertical still-air board when two or more powered heat sources
   have non-overlapping vertical `Y` intervals (one sits strictly above another along gravity).
   This excludes `Stage 3` and any vertically stacked natural-convection array, while accepting single-row or side-by-side
   vertical layouts.

Both `solve_thermal_steady()` and `solve_coupled_thermal_dc()` refuse excluded boards by default (`ok = false`)
and record every exclusion in `assumptions.still_air_exclusions` and JSON `"still_air_scope_exclusions"`.
Setting `ThermalDcOptions::allow_out_of_scope_still_air = true` permits diagnostic or regression runs while
still reporting all exclusions in the output JSON.
Default routing, golden sessions, forced-air runs, fixed-film runs, and all numerical solver equations stay unchanged.

## 4. Repeat this sweep

Build `kr_core` with GCC 13 `-O3 -Werror` in a directory outside the source tree on native Linux storage,
then compile and run [sweep.cpp](sweep.cpp):

```sh
g++-13 -std=c++20 -O3 -Wall -Wextra -Wpedantic -Werror -ffp-contract=off \
  -Iinclude -Ibuild/generated \
  bench/sweeps/2026-12-27_item303-so8-pqfp-diagnosis/sweep.cpp \
  build/libkr_core.a -pthread -o build/sweep_303
build/sweep_303 tests/fixtures/thermal_validation > results.csv
build/sweep_303 tests/fixtures/thermal_validation --profile
```
