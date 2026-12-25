# Item 304. Forced-air cooling comparison at 1, 2 and 4 m/s

**Date:** 25 December 2026.
**Verdict:** Forced-air cooling is **not validated** across 1, 2 and 4 m/s against the 15% temperature-rise limit.

## Source and licence

All wind-tunnel measurements come from the [2003 Ph.D. thesis by Valérie C. Eveloy](https://doras.dcu.ie/17432/1/valerie_c._eveloy_20120702111458.pdf) at Dublin City University (DCU DORAS record `17432`, incorporating measurements by J. Lohan, P. Rodgers, M. R. D. Davies, P. Tiilikka, C.-M. Fager and J. Rantala).
DCU DORAS lists the thesis under the Creative Commons Attribution-NonCommercial-No Derivative Works 3.0 License (`CC BY-NC-ND 3.0`).
The fixtures under `tests/fixtures/thermal_forced_air/` record only published board dimensions, test conditions and measured junction temperatures. No thesis text, table or figure is copied.

## Method

Each board runs with the laminar flat-plate forced-air model (`src/thermal_airflow.cpp`, `MixedWithNatural` convection, radiation enabled, package junction and case nodes active, `pcg_rtol = 1e-12`).
The signed error is `T_pred - T_meas`. The percentage error is `100 * (T_pred - T_meas) / (T_meas - T_amb)`.
All 18 cases converged with surface residuals `<= 1e-6 K` and board and air energy-balance errors `< 1e-5`.
No package or airflow parameter was fitted to any forced-air measurement.
The PQFP-160 package model reuses the Item 155 still-air (`0 m/s`) resistances (`theta_jb = 5.63 K/W`, `theta_jc = 0.5 K/W`).
The SO-8 boards use the un-fitted Table 4.7 resistances (`theta_jb = 70.66 K/W`, `theta_jc = 131.11 K/W`).

## Comparison results

| Case ID | Board and condition | Source | Speed (m/s) | Ambient (°C) | Measured T_j (°C) | Measured rise (K) | Predicted T_j (°C) | Signed error (K) | % of rise | Within 15%? |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---|
| `semi_pqfp160_1ms` | SEMI G42-88 PQFP-160 Design II, 3 W, flow along 78 mm | Table 3.13, p. 53 | 1.0 | 17.0 | 67.30 | 50.30 | 67.41 | +0.11 | +0.22% | Yes |
| `semi_pqfp160_2ms` | SEMI G42-88 PQFP-160 Design II, 3 W, flow along 78 mm | Table 3.13, p. 53 | 2.0 | 17.0 | 58.80 | 41.80 | 61.49 | +2.69 | +6.43% | Yes |
| `semi_pqfp160_4ms` | SEMI G42-88 PQFP-160 Design II, 3 W, flow along 78 mm | Table 3.13, p. 53 | 4.0 | 17.0 | 48.20 | 31.20 | 55.54 | +7.34 | +23.51% | No |
| `stage1_pqfp160_h_2ms` | Stage 1 single PQFP-160 H, 3 W, flow along 233 mm | Table 3.5, p. 48 | 2.0 | 19.6 | 65.60 | 46.00 | 73.09 | +7.49 | +16.29% | No |
| `stage1_pqfp160_h_4ms` | Stage 1 single PQFP-160 H, 3 W, flow along 233 mm | Table 3.5, p. 48 | 4.0 | 19.6 | 58.20 | 38.60 | 66.81 | +8.61 | +22.31% | No |
| `stage2_pqfp160_h_wake_2ms` | Stage 2 PQFP-160 H with unpowered upstream parts, 3 W | Table 3.5, p. 48 | 2.0 | 19.6 | 62.60 | 43.00 | 73.09 | +10.49 | +24.41% | No |
| `stage2_pqfp160_h_wake_4ms` | Stage 2 PQFP-160 H with unpowered upstream parts, 3 W | Table 3.5, p. 48 | 4.0 | 19.6 | 54.20 | 34.60 | 66.81 | +12.61 | +36.46% | No |
| `so8_1s0p_2ms` | SO-8 on EIA/JESD51-3 (1s0p), 0.5 W, flow along 76.2 mm | Table 3.19, p. 86 | 2.0 | 20.0 | 100.20 | 80.20 | 92.54 | -7.66 | -9.55% | Yes |
| `so8_1s0p_5ms` | SO-8 on EIA/JESD51-3 (1s0p), 0.5 W, flow along 76.2 mm | Table 3.19, p. 86 | 5.0 | 20.0 | 88.60 | 68.60 | 86.72 | -1.88 | -2.74% | Yes |
| `so8_2s2p_2ms` | SO-8 on EIA/JESD51-7 (2s2p), 0.5 W, flow along 76.2 mm | Table 3.19, p. 86 | 2.0 | 20.0 | 77.20 | 57.20 | 70.59 | -6.61 | -11.55% | Yes |
| `so8_2s2p_5ms` | SO-8 on EIA/JESD51-7 (2s2p), 0.5 W, flow along 76.2 mm | Table 3.19, p. 86 | 5.0 | 20.0 | 74.30 | 54.30 | 69.02 | -5.28 | -9.73% | Yes |
| `stage3_indiv_f_2ms` | Stage 3 individually powered leading-edge F, 3 W | Table 3.6, p. 49 | 2.0 | 15.8 | 57.00 | 41.20 | 61.90 | +4.90 | +11.89% | Yes |
| `stage3_indiv_h_2ms` | Stage 3 individually powered centre H, 3 W | Table 3.6, p. 49 | 2.0 | 15.8 | 60.20 | 44.40 | 65.29 | +5.09 | +11.47% | Yes |
| `stage3_indiv_j_2ms` | Stage 3 individually powered trailing-edge J, 3 W | Table 3.6, p. 49 | 2.0 | 15.8 | 60.70 | 44.90 | 69.89 | +9.19 | +20.46% | No |
| `stage3_indiv_f_4ms` | Stage 3 individually powered leading-edge F, 3 W | Table 3.7, p. 49 | 4.0 | 15.8 | 48.70 | 32.90 | 56.73 | +8.03 | +24.41% | No |
| `stage3_indiv_h_4ms` | Stage 3 individually powered centre H, 3 W | Table 3.7, p. 49 | 4.0 | 15.8 | 52.40 | 36.60 | 60.34 | +7.94 | +21.69% | No |
| `stage3_indiv_j_4ms` | Stage 3 individually powered trailing-edge J, 3 W | Table 3.7, p. 49 | 4.0 | 15.8 | 51.90 | 36.10 | 64.25 | +12.35 | +34.22% | No |
| `stage3_simult_15pqfp_4ms` | Stage 3 15-PQFP array (14 probes A–L, N–O), 45 W total | Table 3.8, p. 50 | 4.0 | 13.2 | 44.80–59.00 | 31.60–45.80 | 59.74–73.69 | +12.14 to +23.46 | +29.66% to +68.93% | No |

Note on `stage3_simult_15pqfp_4ms`: the physical outer rows (`B`–`E` and `L`–`O`) used PQFP-160 Design III (approximately 10% lower thermal resistance than Design I and II), whereas the fixture applies Design II resistances to all 15 packages. Even on the central row (`F`–`I`, Design I), errors stay between `+31.18%` and `+36.91%`.
Channel-height sensitivity on SEMI (`10`, `62`, `245 mm`) and Stage 1 (`10`, `50`, `245 mm`) is less than `0.25 K`.

## Why no wake model was added

Plan item 304 permits a wake model only if the fixtures show an error that a wake explains. The measurements show three reasons not to add a wake heuristic:

1. **Single-part boards with no upstream parts already exceed 15%.** On SEMI G42-88 at `4.0 m/s` (`+23.51%`) and Stage 1 at `2.0` and `4.0 m/s` (`+16.29%`, `+22.31%`), no upstream part exists.
2. **Upstream parts cooled the downstream part in the experiment.** Comparing Stage 2 against Stage 1 (Table 3.5), unpowered upstream PQFP-160 parts lowered `H` by `-3.0 K` at `2.0 m/s` and `-4.0 K` at `4.0 m/s` through horseshoe vortices and turbulent mixing. A blocked-flow wake heuristic would move the prediction in the wrong direction.
3. **The flat-plate laminar equation underpredicts convection at higher speed and on long boards.** The solver applies `Nu_x = 0.332 Re_x^(1/2) Pr^(1/3)` from the board leading edge without turbulent transition, unheated starting length, or package-protrusion boundary layers, and uses the board-mean film with ambient air temperature on package cases. In Eveloy (2003), Tables 7.3 and 7.6, even 3.9-million-cell 3D laminar CFD exceeded 15% on Stage 3 at `4.0 m/s` (`+15%` to `+28%`).

## Regression check

`tests/test_thermal_forced_air.cpp` checks provenance, convergence, energy balance, determinism, the 15% limit outcomes and a `0.25 K` regression band against [results.json](results.json).

```sh
KR_DUMP_THERMAL_FORCED_AIR_JSON=forced_air_results.json build/tests/kr_tests '[thermal_forced_air]'
```
