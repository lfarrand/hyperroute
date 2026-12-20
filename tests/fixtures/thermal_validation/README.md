# Thermal Validation Fixtures (Plan Item 155)

This folder stores clean-room board fixtures rebuilt from primary published thermal sources for Plan Item 155 and Decision 39.
No file or code is copied from FYTA or any other third-party thermal tool.

## Fixture groups

1. **Published measured validation boards (`measured_validation`, `calibration_only: false`, `plausibility_only: false`)**
   - `eveloy_so8_jesd51_3_1s0p`: SO-8 on EIA/JESD51-3 (1s0p) low-K test PCB in still air (`0.5 W`, `20.0 C` ambient, measured `124.3 C`; Eveloy 2003, Table 3.19, p. 86). Uses un-fitted Table 4.7 compact thermal model resistances.
   - `eveloy_so8_jesd51_7_2s2p`: SO-8 on EIA/JESD51-7 (2s2p) high-K test PCB in still air (`0.5 W`, `20.0 C` ambient, measured `84.9 C`; Eveloy 2003, Table 3.19, p. 86). Uses the same un-fitted Table 4.7 resistances.
   - `eveloy_stage1_pqfp160_h`: Single `3.0 W` PQFP-160 at center position `H` on the `233 x 178 x 1.6 mm` vertical populated PCB in still air (`19.6 C` ambient, measured `85.6 C`; Eveloy 2003, Table 3.2, p. 46). Reuses the PQFP-160 package resistances from the SEMI hold-out with zero refitting.
   - `eveloy_stage3_15pqfp_array`: Fifteen `3.0 W` PQFP-160 components (`A` through `O`, `45.0 W` total) on the `233 x 178 x 1.6 mm` vertical populated PCB in still air (`13.2 C` ambient, 15 measured junction probes from `76.7 C` to `96.1 C`; Eveloy 2003, Table 3.4, p. 47). Reuses the same un-refitted PQFP-160 package resistances.

2. **Calibration hold-out board (`measured_calibration`, `calibration_only: true`)**
   - `eveloy_semi_g42_88_pqfp160_cal`: Single `3.0 W` PQFP-160 (Design II) on the `116 x 78 x 1.6 mm` SEMI G42-88 vertical PCB in still air (`17.0 C` ambient, measured `80.6 C`; Eveloy 2003, Table 3.13, p. 53).
   - Because the PQFP-160 two-resistor values were fitted to this single point, this case is marked `calibration_only: true` and excluded from all validation error scores.

3. **JEDEC package-board plausibility checks (`jedec_plausibility`, `plausibility_only: true`)**
   - Six Texas Instruments packages on the standard JEDEC JESD51-7 4-layer (`2s2p`) board (`DRV8833` PWP/RTY/PW, `TPS5430` DDA, `OPA170` D/DBV) compared against verbatim datasheet `RthetaJA` values.
   - These boards are separated as plausibility checks only because vendor datasheet `RthetaJA` tables are standardized simulations rather than hardware measurements.

## Deferred forced-air cases

Forced-air measured cases (`1`, `2`, and `4 m/s` in Eveloy 2003, Table 3.13 and Stage 3) wait for Plan Item 154.

## Provenance and limits

`PROVENANCE.json` records the primary publication, authors, year, page numbers, table and figure citations, fitted inputs, and assumptions for every fixture.
Signed differences (`T_pred - T_meas`) are recorded for regression tracking only.
No temperature is stated as a pass against a part limit (Decision 39).
