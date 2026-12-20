# Item 156. Verify heat paths and thermal edits on power fixture and KiCad 10.0.9 demos

All temperatures in this record are simulated. The solver output carries the
decision 39 disclaimer: `simulation, not validated against a measurement`.
No private power board with independently measured currents from item 5 is
included.

## Scope and toolchain

- Native WSL Ubuntu `ext4`, `clang++-18` (18.1.3), Release, `-DKR_WERROR=ON`,
  `-DKR_COVERAGE=ON`, `-ffp-contract=off`.
- KiCad CLI version on the host: `10.0.9`.
- Replay binary: [verify_gate.cpp](verify_gate.cpp) linked against `libkr_core.a`.
- Full JSON output: [results.json](results.json).

## Verified cases

1. **Item 44/49 known-current `+5V_PWR` power fixture (`place_route_loop`):**
   - Two-layer 40 × 24 mm board with `J1` (0.10 W), `R1` (0.50 W), and 2.5 A
     known load current on `+5V_PWR`.
   - The loop converged in 2 rounds with 0 verifier violations and passing
     real-copper checks on an 80 × 48 grid.
   - Coupled Joule heating was `0.038294 W` (`q_in = 0.638294358565401 W`,
     `q_out = 0.6382943585643202 W`).
   - Largest per-part heat-path sum error: `3.02 × 10⁻¹³ W`.
   - All four edits cooled `R1` (simulated mean / peak rise delta):
     - `four_vias_R1` (2 × 2 vias, 300/600 µm): `-2.5208 °C` / `-2.6010 °C`.
     - `front_fill` (`F.Cu` full-board fill): `-41.6950 °C` / `-51.6761 °C`.
     - `copper_2oz` (`F.Cu` 2 oz): `-9.4813 °C` / `-10.2714 °C`.
     - `half_load_R1` (`R1` set to 0.25 W): `-39.3621 °C` / `-45.2754 °C`.
   - 1-thread and 4-thread JSON and `.kicad_pcb` outputs matched byte for byte.
   - Removing `thermal_analysis` matched the default unset-option loop JSON byte for byte.

2. **KiCad 10.0.9 `pic_programmer.kicad_pcb` saved copper (`63` footprints, `370` tracks, `6` vias):**
   - Input SHA-256: `aba03b4359e8bf162fe00b27b0d3394f2141acfbd3d43d9cf8e05bf0845d9bd5`.
   - Synthetic test loads: `U4` (LT1373) `0.25 W`, `U5` `0.10 W`, `U1` `0 W` probe, on a 64 × 40 grid.
   - Energy balance: `q_in = 0.35 W`, `q_out = 0.34999999999786124 W`; largest per-part path sum error `1.05 × 10⁻¹³ W`.
   - `U4` simulated heat paths: `0.114754 W` barrel, `0.077038 W` laminate, `0.045376 W` lateral, `0.012832 W` face, `0 W` fixed.
   - All four edits (`via_U4`, `front_fill`, `copper_2oz`, `reduced_U4`) matched independent cold-copy subtraction exactly.
   - Repeat solves and stripped-analysis default JSON matched byte for byte.

3. **KiCad 10.0.9 `multichannel_mixer.kicad_pcb` saved copper (`114` footprints, `576` tracks, `29` vias):**
   - Input SHA-256: `6e89432d585d6870372c721c0babab2926815e4226de88a2b5d582bb75952854`.
   - Synthetic test loads: `IC1` `0.125 W`, `IC5` `0 W` probe, `R1` `0.0625 W`, on a 44 × 44 grid.
   - Energy balance: `q_in = 0.1875 W`, `q_out = 0.18750000000007566 W`; largest per-part path sum error `4.32 × 10⁻¹⁴ W`.
   - All four edits matched independent cold-copy subtraction and stripped-analysis default JSON matched byte for byte.

4. **KiCad 10.0.9 `multichannel_mixer-unrouted.kicad_pcb` in `missing` mode (`place_route_loop`):**
   - Input SHA-256: `c67047cd400b5ac498b5a94b41a5b597ce5ff1f9508181679dd12eb12fd4ba9d`.
   - The `missing` classifier found 19 off-board parts. The loop placed them and routed 200 of 200 connections with 0 verifier violations (1-round verdict `uncorrectable` due to pre-existing board placement constraints outside thermal analysis).
   - With synthetic test loads (`IC1` `0.125 W`, `IC5` `0 W`, `R1` `0.0625 W`, 44 × 44 grid): `q_in = 0.1875 W`, `q_out = 0.18750000000664596 W`; largest per-part path sum error `1.49 × 10⁻¹⁴ W`.
   - All four edits (`via_IC1`, `front_fill`, `copper_2oz`, `half_load_IC1`) cooled `IC1`.
   - 1-thread and 4-thread loop JSON matched byte for byte. Stripped-analysis JSON matched the default unset-option loop JSON byte for byte.

## Summary table

| Case | Grid | `q_in` (W) | `q_out` (W) | Max path error (W) | `1t == 4t` / repeat | Default JSON identical |
|---|---|---:|---:|---:|---|---|
| `+5V_PWR` power fixture (`place_route_loop`) | 80 × 48 | 0.638294 | 0.638294 | 3.02 × 10⁻¹³ | pass (`1t == 4t`) | pass |
| `pic_programmer` saved copper | 64 × 40 | 0.350000 | 0.350000 | 1.05 × 10⁻¹³ | pass (repeat + cold copy) | pass |
| `multichannel_mixer` saved copper | 44 × 44 | 0.187500 | 0.187500 | 4.32 × 10⁻¹⁴ | pass (repeat + cold copy) | pass |
| `multichannel_mixer-unrouted` (`missing` mode) | 44 × 44 | 0.187500 | 0.187500 | 1.49 × 10⁻¹⁴ | pass (`1t == 4t`) | pass |

## Repeat the check

Build `libkr_core.a` in a native Linux `ext4` directory with `clang++-18`, then compile and run [verify_gate.cpp](verify_gate.cpp):

```bash
clang++-18 -std=c++20 -O2 -ffp-contract=off -Wall -Wextra -Wpedantic -Werror \
  -Iinclude -Ibuild/generated \
  bench/sweeps/2026-12-20_item156-verify/verify_gate.cpp build/libkr_core.a \
  -pthread -o verify_gate
./verify_gate \
  <kicad-demos>/pic_programmer/pic_programmer.kicad_pcb \
  <kicad-demos>/multichannel/multichannel_mixer.kicad_pcb \
  <kicad-demos>/multichannel/multichannel_mixer-unrouted.kicad_pcb
```
