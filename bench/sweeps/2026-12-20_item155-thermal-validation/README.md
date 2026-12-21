# Item 155. Thermal validation in still air

On 21 December 2026, the solver from `main` at `b63f69ec` gave a new [baseline](results.json) for all 11 fixtures.
[PR #364](https://github.com/lfarrand/hyperroute/pull/364) corrected the track width in `rasterize_copper()`.
The cell test now uses the track centerline. The old test added copper to adjacent cells.
The change moved 11 probes on six boards by 0.4415 K to 3.8331 K beyond their previous values.
The regression limit stays at 0.25 K.

The solver uses junction and case nodes, natural convection, radiation and geometric multigrid.
The [fixture records](../../../tests/fixtures/thermal_validation/PROVENANCE.json) give the sources, assumptions and fitted inputs.
All 11 runs converged. The signed error equals the predicted temperature minus the reference temperature.
No result certifies a part against its temperature limit (decision 39).

## Published measurements

The measurements come from the [2003 thesis by Valérie C. Eveloy](https://doras.dcu.ie/17432/1/valerie_c._eveloy_20120702111458.pdf) at Dublin City University.
The table gives the grid dimensions in cells and layers. The cell size is 1 mm for the first three boards and 1.5 mm for the last two.

| Board ID | Role | Table and page | Probes | Grid | Mean signed error (K) | MAE (K) | RMSE (K) | Worst probe error (K) |
|---|---|---|---:|---|---:|---:|---:|---:|
| `eveloy_so8_jesd51_3_1s0p` | Validation | 3.19, p. 86 and 4.7, p. 113 | 1 | 114 × 76 × 2 | -20.8241 | 20.8241 | 20.8241 | -20.8241 (U1) |
| `eveloy_so8_jesd51_7_2s2p` | Validation | 3.19, p. 86 and 4.7, p. 113 | 1 | 114 × 76 × 4 | -10.6631 | 10.6631 | 10.6631 | -10.6631 (U1) |
| `eveloy_semi_g42_88_pqfp160_cal` | Calibration only | 3.13, p. 53 | 1 | 116 × 78 × 2 | -0.0133 | 0.0133 | 0.0133 | -0.0133 (U1) |
| `eveloy_stage1_pqfp160_h` | Validation | 3.2, p. 46 | 1 | 155 × 119 × 2 | +4.0455 | 4.0455 | 4.0455 | +4.0455 (H) |
| `eveloy_stage3_15pqfp_array` | Validation | 3.4, p. 47 | 15 | 155 × 119 × 2 | +3.6487 | 5.4647 | 7.3433 | +14.3933 (M) |

The four validation boards have 18 probes. The mean signed error is +1.5160 K.
The mean absolute error (MAE) is 6.5280 K. The root mean square error (RMSE) is 8.7323 K.
The largest error occurs at U1 on the SO-8 1s0p board. The solver gives 20.8241 K less than the measurement.

### Calibration and limits

The PQFP-160 model uses two thermal resistances. The calibration used the 80.6 °C measurement on the SEMI G42-88 board.
The fitted values are 5.63 °C/W for θJB and 0.5 °C/W for θJC.
The score excludes this board. Both PQFP-160 validation boards use the same resistances without adjustment.

On the vertical array, warm air from the lower row moves past the upper rows.
The model uses one film coefficient per face. Probe M in the lower row has the largest positive error.
On both SO-8 boards, the grid and the single dielectric layer between copper sheets can affect the local heat flow.
The fixtures exclude the forced-air measurements at 1, 2 and 4 m/s in Table 3.13 and Stage 3.

## JEDEC JESD51-7 package boards

The six reference values come from Texas Instruments data sheets.
The sources are SLVSAR1E (DRV8833, page 5), SLVS632L (TPS5430, pages 4–5) and SBOS557E (OPA170, page 8).
These values come from simulations. The validation score excludes these plausibility checks.

| Board ID | Package | Data sheet θJA (°C/W) | Predicted rise at 1 W (K) | Signed error (K) |
|---|---|---:|---:|---:|
| `jedec_jesd51_7_drv8833_pwp16` | HTSSOP-16 PowerPAD | 40.5 | 35.3580 | -5.1420 |
| `jedec_jesd51_7_drv8833_rty16` | WQFN-16 PowerPAD | 37.2 | 37.0592 | -0.1408 |
| `jedec_jesd51_7_drv8833_pw16` | TSSOP-16 | 103.1 | 79.3094 | -23.7906 |
| `jedec_jesd51_7_tps5430_dda8` | HSOIC-8 PowerPAD | 42.3 | 36.6017 | -5.6983 |
| `jedec_jesd51_7_opa170_d8` | SOIC-8 | 149.5 | 123.4628 | -26.0372 |
| `jedec_jesd51_7_opa170_dbv5` | SOT-23-5 | 245.8 | 142.6745 | -103.1255 |

The mean signed error is -27.3224 K. The MAE is 27.3224 K. The RMSE is 44.6052 K.
The largest error occurs at U1 on the SOT-23-5 board. All three packages with exposed pads differ by less than 5.7 K.

## Regression check

The test in `tests/test_thermal_validation.cpp` checks convergence and the signed error at each probe.
A change of more than 0.25 K from the baseline fails the test. This limit applies to solver changes only.
To save a new comparison, set `KR_DUMP_THERMAL_VALIDATION_JSON` to a separate file before the test.

```sh
KR_DUMP_THERMAL_VALIDATION_JSON=validation.json build/tests/kr_tests '[thermal_validation]'
```
