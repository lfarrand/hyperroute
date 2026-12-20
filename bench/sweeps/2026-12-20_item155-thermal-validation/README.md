# Plan Item 155: Thermal Validation Against Published Measured Boards and JEDEC Package Boards

**Date:** 2026-12-20
**Solver configuration:** Merged Item 152 (junction and case nodes through mounting-face pads) and Item 153 (temperature-dependent natural convection by board orientation and linearized radiation), geometric multigrid enabled.
**Raw data:** `bench/sweeps/2026-12-20_item155-thermal-validation/results.json`
**Fixtures and provenance:** `tests/fixtures/thermal_validation/PROVENANCE.json`

> **Notice (Decision 39):** Every comparison records signed simulation-minus-reference differences (`T_pred - T_meas` in `K`) only. No temperature is stated as a pass against a part limit.

## 1. Published measured boards (still air)

Primary source: Valérie C. Eveloy (2003), *An Experimental Assessment of Computational Fluid Dynamics Predictive Accuracy for Electronic Component Operational Temperature*, Ph.D. Thesis, Dublin City University (`https://doras.dcu.ie/17432/1/valerie_c._eveloy_20120702111458.pdf`), incorporating experimental measurements by J. Lohan, P. Rodgers, M. R. D. Davies, P. Tiilikka, C.-M. Fager, and J. Rantala.

| Board ID | Role | Source table | Probes | Grid (`nx × ny × L`) | Termination | Mean signed error (K) | MAE (K) | RMSE (K) | Worst probe error (K) |
|---|---|---|---:|---|---|---:|---:|---:|---:|
| `eveloy_so8_jesd51_3_1s0p` | Validation (un-fitted) | Table 3.19, p. 86; Table 4.7, p. 113 | 1 | `114 × 76 × 2` (`1.0 mm`) | `converged` | `-24.66` | `24.66` | `24.66` | `-24.66` (`U1`) |
| `eveloy_so8_jesd51_7_2s2p` | Validation (un-fitted) | Table 3.19, p. 86; Table 4.7, p. 113 | 1 | `114 × 76 × 4` (`1.0 mm`) | `converged` | `-11.35` | `11.35` | `11.35` | `-11.35` (`U1`) |
| `eveloy_semi_g42_88_pqfp160_cal` | **Calibration hold-out** (`calibration_only: true`) | Table 3.13, p. 53 | 1 | `116 × 78 × 2` (`1.0 mm`) | `converged` | `-0.01` | `0.01` | `0.01` | `-0.01` (`U1`) |
| `eveloy_stage1_pqfp160_h` | Validation (out-of-sample) | Table 3.2, p. 46 | 1 | `155 × 119 × 2` (`1.5 mm`) | `converged` | `+3.60` | `3.60` | `3.60` | `+3.60` (`H`) |
| `eveloy_stage3_15pqfp_array` | Validation (out-of-sample) | Table 3.4, p. 47 | 15 | `155 × 119 × 2` (`1.5 mm`) | `converged` | `+3.30` | `5.45` | `7.32` | `+14.36` (`M`) |

**Measured validation aggregate (4 boards, 18 probes; `eveloy_semi_g42_88_pqfp160_cal` excluded, 0 disqualified runs):**
- Mean signed error: `+0.95 K`
- MAE: `6.74 K`
- RMSE: `9.29 K`
- Worst probe: `-24.66 K` (`eveloy_so8_jesd51_3_1s0p:U1`)

### Calibration hold-out and physical sources of error

- Eveloy (2003) models the Amkor PowerQuad 2 PQFP-160 as a 3D solid rather than a two-resistor network. `theta_jb_c_per_w = 5.63 C/W` and `theta_jc_c_per_w = 0.5 C/W` were calibrated once to `eveloy_semi_g42_88_pqfp160_cal` (`80.6 C`, Table 3.13). That board is marked `calibration_only: true` and excluded from all validation scores.
- On `eveloy_stage3_15pqfp_array`, the physical vertical board develops a buoyant plume that cools the bottom row (`K`–`O`: `76.7`–`85.9 C`) and warms the middle and top rows (`85.3`–`96.1 C`). Item 153 applies one uniform vertical-plate film per face, so bottom-row probes show the largest positive error (`+14.36 K` at `M`).
- On `eveloy_so8_jesd51_3_1s0p` and `eveloy_so8_jesd51_7_2s2p`, single-step through-dielectric discretization (Plan Item 151 remains open) and coarse `1.0 mm` copper cell averaging under-predict local pad spreading resistance (`-24.66 K` on 1s0p and `-11.35 K` on 2s2p).
- Forced-air cases (`1`, `2`, and `4 m/s` in Eveloy 2003 Table 3.13 and Stage 3) wait for Plan Item 154.

## 2. JEDEC JESD51-7 (2s2p) package-board plausibility checks (separate from measured validation)

Primary sources: Texas Instruments data sheets `SLVSAR1E` (DRV8833, p. 5), `SLVS632L` (TPS5430, pp. 4–5), and `SBOS557E` (OPA170, p. 8). All inputs are un-fitted datasheet values. Because vendor `RthetaJA` values are standardized JESD51-7 simulations rather than hardware measurements, these six boards are marked `plausibility_only: true` and excluded from the measured validation aggregate.

| Board ID | Package | Datasheet `RthetaJA` (C/W) | Predicted rise at 1 W (K) | Signed error (K) | Termination |
|---|---|---:|---:|---:|---|
| `jedec_jesd51_7_drv8833_pwp16` | HTSSOP-16 PowerPAD (exposed pad) | `40.5` | `35.36` | `-5.14` | `converged` |
| `jedec_jesd51_7_drv8833_rty16` | WQFN-16 PowerPAD (exposed pad) | `37.2` | `37.06` | `-0.14` | `converged` |
| `jedec_jesd51_7_drv8833_pw16` | TSSOP-16 (no exposed pad) | `103.1` | `78.83` | `-24.27` | `converged` |
| `jedec_jesd51_7_tps5430_dda8` | HSOIC-8 PowerPAD (exposed pad) | `42.3` | `36.60` | `-5.70` | `converged` |
| `jedec_jesd51_7_opa170_d8` | SOIC-8 (no exposed pad) | `149.5` | `122.09` | `-27.41` | `converged` |
| `jedec_jesd51_7_opa170_dbv5` | SOT-23-5 (no exposed pad) | `245.8` | `142.63` | `-103.17` | `converged` |

**JEDEC plausibility aggregate (6 boards, 6 probes, 0 disqualified runs):** MAE `27.64 K`, RMSE `44.80 K`, mean signed error `-27.64 K`, worst `-103.17 K` (`jedec_jesd51_7_opa170_dbv5:U1`). Exposed-pad packages (`RTY16`, `PWP16`, `DDA8`) match datasheet `RthetaJA` within `-0.14` to `-5.70 K`, while small non-exposed packages under-predict due to `1.0 mm` cell averaging of narrow leads, single-step dielectric coupling (Item 151), and uniform face-film cooling beneath the package footprint.

## 3. Regression gate

`tests/test_thermal_validation.cpp` runs all 11 fixtures in CI and fails if any run does not converge or if any probe's signed error drifts by more than `0.25 K` from `results.json`. The test tracks solver drift only and does not assert agreement with physical measurements.
