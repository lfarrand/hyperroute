# Forced-Air Thermal Fixtures (Plan Item 304)

This folder holds clean-room board fixtures for the forced-air comparison in plan item 304.
It stays separate from `tests/fixtures/thermal_validation/` so still-air and forced-air comparisons do not interfere with each other.

## Source and licence

All measurements come from the [2003 Ph.D. thesis by Valérie C. Eveloy](https://doras.dcu.ie/17432/1/valerie_c._eveloy_20120702111458.pdf) at Dublin City University (DCU DORAS record `17432`).
The repository lists the thesis under the Creative Commons Attribution-NonCommercial-No Derivative Works 3.0 License (`CC BY-NC-ND 3.0`).
These fixtures cite only published factual dimensions, test conditions and measured junction temperatures. No thesis text, table or figure is copied.

## Boards and air speeds

- `eveloy_semi_g42_88_pqfp160_forced`: single 3.0 W PQFP-160 (Design II) on the `116 x 78 x 1.6 mm` SEMI G42-88 vertical board at 1.0, 2.0 and 4.0 m/s across the 78 mm width (Table 3.13, p. 53; `17.0 °C` ambient). It reuses the still-air (`0 m/s`) package resistances with no fitting to forced air.
- `eveloy_stage1_pqfp160_h_forced`: single 3.0 W PQFP-160 at centre position `H` on the `233 x 178 x 1.6 mm` vertical board at 2.0 and 4.0 m/s along the 233 mm length (Table 3.5, p. 48; `19.6 °C` ambient), plus the Stage 2 upstream-wake control at the same speeds.
- `eveloy_stage3_15pqfp_array_forced`: fifteen PQFP-160 parts (`A` to `O`) on the `233 x 178 x 1.6 mm` non-insulated vertical board, powered one at a time at 2.0 and 4.0 m/s (Tables 3.6 and 3.7, p. 49; `15.8 °C` ambient) and all fifteen together at 4.0 m/s (Table 3.8, p. 50; 45.0 W total, `13.2 °C` ambient, 14 junction probes).
- `eveloy_so8_jesd51_3_1s0p_forced`: single 0.5 W SO-8 on the `114.3 x 76.2 x 1.6 mm` EIA/JESD51-3 (1s0p) board at 2.0 and 5.0 m/s across the 76.2 mm width (Table 3.19, p. 86; `20.0 °C` ambient).
- `eveloy_so8_jesd51_7_2s2p_forced`: single 0.5 W SO-8 on the `114.3 x 76.2 x 1.6 mm` EIA/JESD51-7 (2s2p) board at 2.0 and 5.0 m/s across the 76.2 mm width (Table 3.19, p. 86; `20.0 °C` ambient).

## Result

The laminar flat-plate model exceeds the 15% temperature-rise limit at 4.0 m/s on every PQFP-160 board (`+22.3%` to `+68.9%`) and at 2.0 m/s on the 233 mm board and populated array (`+16.3%` to `+24.4%`).
Forced-air cooling is not validated. See `bench/sweeps/2026-12-25_item304-forced-air/README.md` for all numbers and limits.
