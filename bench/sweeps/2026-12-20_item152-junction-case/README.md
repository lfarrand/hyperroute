# Item 152. Before and after comparison on Item 49 gate boards and real KiCad footprints, 20 December 2026

All temperatures in this report are simulation results. No hardware measurement validates them.
This check does not measure wall-clock speed.

## Environment and inputs

- Base ("before"): `origin/main` commit `6e7fa7dfeb233f15d7f6b43985fcc911d992d0e6` (footprint flux with `θJA` fallback).
- Candidate ("after"): branch `item-152-junction-case` (junction and case nodes from `θJB` and `θJC`, heat entering through pads, exposed-pad priority, and fallback reporting).
- Compiler: Clang `18.1.3` (`clang++-18`, `-std=c++20`, `-ffp-contract=off`) in native WSL Ubuntu ext4 storage.
- KiCad DRC: `kicad-cli version` reported `10.0.9`.
- Replay driver: [compare_gate_boards.cpp](compare_gate_boards.cpp).
- Unit test replay: `tests/test_place_route_loop.cpp` (`[place_route_loop][item152]`).

## Unchanged controls without θJB

Each control board omits `θJB` and `θJC`. The candidate reproduces the base placement, route, wire length, via count, and solved board temperatures bit for bit. The candidate report names `footprint_flux` for every part. KiCad `10.0.9` DRC found zero errors and zero unconnected items on every exported board.

| Gate board | Mode | Rounds | Routed | Vias | Length (mm) | HPWL (mm) | Movable pose (mm) | Board rise (°C) | Model reported (after) | KiCad 10.0.9 DRC errors |
| --- | --- | ---: | --- | ---: | ---: | ---: | --- | ---: | --- | ---: |
| `gate1_thermal_replace_ctrl` | `missing` | 2 | 2/2 | 0 | 74.8723 | 304.8275 | `C1` `(47.00, 19.25)` | `L1` 444.98 / `C1` 7.43 | `footprint_flux` (all) | 0 |
| `gate2_cache_missing_ctrl` | `missing` | 1 | 4/4 | 2 | 33.1841 | 16.6222 | `C1` `(15.50, 12.00)` | `U1` 28.80 | `footprint_flux` (all) | 0 |
| `gate3_live_drc_ctrl` | `missing` | 1 | 3/3 | 2 | 46.0456 | 125.1250 | `C1` `(36.50, 14.00)` `B.Cu` | `J1` 19.96 / `R1` 5.25 | `footprint_flux` (all) | 0 |

## Before and after on Item 49 gate boards with package data

Each loaded gate board supplies `θJB`, `θJC`, `θJA`, and `t_j_max_c` on its active packages and omits `θJB` on passive parts to test fallback reporting. The base build ignores `θJB` and `θJC` and uses footprint flux plus `P × θJA`. The candidate uses `junction_pads` where `θJB` and mounting-face pads exist, splits heat between the board and the case film, and reports `footprint_flux` for each fallback part.

Every board converged (`verdict = 0`) with legal placement, zero verifier violations, 100% routed connections, zero KiCad `10.0.9` DRC errors, and zero unconnected items. Every candidate board gave bit-identical JSON and `.kicad_pcb` output at 1 thread and 4 threads (`1t == 4t`).

| Gate board | Arm | Rounds | Routed | Vias | Length (mm) | HPWL (mm) | Placed poses (mm) | Active junction / case / margin_used | Heat split (board / air, W) | Fallback parts | DRC errors |
| --- | --- | ---: | --- | ---: | ---: | ---: | --- | --- | --- | --- | ---: |
| `gate1_thermal_replace_pkg` | Before | 1 | 2/2 | 0 | 77.5233 | 328.0650 | `C1` `(47.00, 22.50)` | `L1` board 446.01 °C (no junction) | 2.0000 / 0.0000 | — | 0 |
| `gate1_thermal_replace_pkg` | After | 1 | 2/2 | 0 | 77.5233 | 328.0650 | `C1` `(47.00, 22.50)` | `L1` `Tj` 452.22 / `Tc` 451.31 / `4.5222` | 1.9090 / 0.0910 | `C1` (`footprint_flux`) | 0 |
| `gate2_cache_missing_pkg` | Before | 2 | 4/4 | 0 | 61.2184 | 21.5640 | `C1` `(35.00, 12.00)` | `U1` board 96.42 °C (no junction) | 0.5000 / 0.0000 | — | 0 |
| `gate2_cache_missing_pkg` | After | 2 | 4/4 | 0 | 62.2184 | 21.7140 | `C1` `(35.50, 12.00)` | `U1` (`EP`) `Tj` 111.36 / `Tc` 111.11 / `1.1136` | 0.4792 / 0.0208 | `R1`, `C1` (`footprint_flux`) | 0 |
| `gate3_live_drc_pkg` | Before | 1 | 3/3 | 2 | 45.9395 | 127.4643 | `C1` `(36.25, 14.00)` `B.Cu` | `J1` 77.60 / `C1` 74.82 °C (board only) | 0.7000 / 0.0000 | — | 0 |
| `gate3_live_drc_pkg` | After | 1 | 3/3 | 2 | 46.0456 | 127.4361 | `C1` `(36.50, 14.00)` `B.Cu` | `J1` `Tj` 75.18 / `0.7518`; `C1` `Tj` 80.80 / `1.0100` | `J1` 0.3790/0.0210; `C1` 0.2856/0.0144 | `R1` (`footprint_flux`) | 0 |
| `gate4_power_qfn_all` | Before | 2 | 9/9 | 0 | 88.9024 | 197.9067 | `U1` `(16.25, 16.75)`; `U2` `(44.00, 16.75)`; `C1` `(31.50, 16.50)` | `U1` 86.25 / `U2` 63.06 / `C1` 38.16 °C (board) | 0.9500 / 0.0000 | — | 0 |
| `gate4_power_qfn_all` | After | 3 | 9/9 | 3 | 151.4975 | 347.9191 | `U1` `(34.25, 16.25)`; `U2` `(45.00, 21.00)`; `C1` `(13.25, 6.75)` | `U1` (`EP`) `Tj` 102.04 / `1.0204`; `U2` `Tj` 74.85 / `0.7485` | `U1` 0.5583/0.0417; `U2` 0.3300/0.0200 | `C1` (`footprint_flux`, 25.95 °C) | 0 |

Key observations on the gate boards:

- On `gate2_cache_missing_pkg`, the loop reads `θJB`, `θJC`, and `t_j_max_c` for `U1` from `PartDataCache` and detects pad `EP` from `(pinfunction "Exposed_Pad")`. The junction model shifts `C1` by `0.50 mm` away from `U1` and lowers the simulated board rise at `C1` from `8.55 °C` to `7.91 °C`.
- On `gate3_live_drc_pkg`, `C1` sits on `B.Cu` and starts off-board. After `PlacementMode::Missing` moves `C1` onto the board, `C1` uses `junction_pads` on `B.Cu` with back-side case film loss (`0.0144 W`).
- On `gate4_power_qfn_all` under `PlacementMode::All`, `U1` routes its heat through its exposed thermal pad (`exposed = true`), `U2` shares `1/θJB` across its four unequal SMD pads (`exposed = false`), and `C1` falls back to `footprint_flux`. The junction-based placement separates `C1` from the hot packages and lowers the simulated board rise at `C1` from `38.16 °C` to `25.95 °C`.

## Real KiCad footprint pad and case area extraction

These checks run placement and thermal solves only. They do not run full-board routing.

| Real board | Ref | Footprint | Total copper pads | Mounting-face pads | Opposite-face pads | Explicit EP pads | Mounting-face area (mm²) | EP area (mm²) | Courtyard case area (mm²) | Model (synthetic load) |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `glasgow_revC` | `U1` | `Cypress_QFN-56-1EP_8x8mm_P0.5mm_EP6.22x6.22mm_ThermalVias` | 83 | 82 | 1 (`B.Cu`) | 26 | 60.4948 | 45.7570 | 78.4996 | `junction_pads` (`exposed = true`) |
| `glasgow_revC` | `U8` | `DFN-6-1EP_2x2mm_P0.65mm_EP1x1.6mm_ThermalVias` | 10 | 9 | 1 (`B.Cu`) | 0 | 2.8027 | 0.0000 | 8.2500 | `junction_pads` (`exposed = false`) |
| `glasgow_revC` | `U14` | `SOT-23-5` | 5 | 5 | 0 | 0 | 3.4450 | 0.0000 | 13.6800 | `footprint_flux` (missing `θJB`) |
| `multichannel_mixer-unrouted` | `IC1` | `SOIC127P600X175-8N` | 8 | 8 (`B.Cu`) | 0 | 0 | 7.4400 | 0.0000 | 41.2500 | `junction_pads` (`exposed = false`) |
| `lvds_converter_dualclk` | `IC2`, `IC3` | `SOP65P780X200-14N` | 14 | 14 | 0 | 0 | 11.3400 | 0.0000 | 65.8000 | `junction_pads` |
| `lvds_converter_dualclk` | `IC4` | `SOP65P640X120-16N` | 16 | 16 | 0 | 0 | 10.6200 | 0.0000 | 43.9600 | `junction_pads` |

- On `glasgow_revC`, `U1` has 26 mounting-face exposed pads marked `(pinfunction "EP")` (one `6.22 × 6.22 mm` `F.Cu` pad plus 25 `0.6 mm` plated thermal vias). The solver excludes the `6.1 × 6.1 mm` `B.Cu` pad from the mounting face and bypasses the 56 perimeter signal pads. Under a synthetic `1.0 W` load (`θJB = 12`, `θJC = 6`, `t_j_max = 125 °C`), `U1` gives `Tj = 105.28 °C` rise (`0.9177 W` board, `0.0823 W` air, `margin_used = 1.0528`). Clearing `exposed` on `U1` shares conductance across all 82 mounting-face pads and changes `Tj` rise to `103.94 °C` (`0.9188 W` board, `0.0812 W` air). Total energy balance on `glasgow_revC` closes at `q_in = q_out = 1.4500 W` (`q_case = 0.0895 W`).
- On `multichannel_mixer-unrouted` (Item 49 demo board, placement-only under `PlacementMode::Missing` with synthetic `0.10 W` on each `TL072CD` using datasheet `θJB = 91.4`, `θJC = 88.2`, `θJA = 112.6`, `t_j_max = 150 °C`):
  - Before (`6e7fa7df`): saved peak rise `16.3011 °C`, placed peak rise `14.4519 °C`, placed thermal penalty `1.4368`, state hash `6696141935397969224`.
  - After (Item 152): saved peak rise `17.7825 °C`, placed peak rise `16.3786 °C`, placed thermal penalty `9.7421`, state hash `9970354303233513008`.
  - Before placement, `IC3` sits off-board and reports `footprint_flux` while `IC1`, `IC2`, `IC4`, and `IC5` report `junction_pads`. After `PlacementMode::Missing` moves `IC3` onto the board at `(110.75, -102.50) mm`, all five parts report `junction_pads` (`IC3` `Tj` rise `15.7989 °C`, `Tc` rise `15.5166 °C`, `margin_used = 0.1264`).
  - Placement HPWL drops from `3,349,640 µm` to `2,062,235 µm` in both arms. Courtyard overlaps on the unrouted mixer remain a known placement constraint from the earlier fallback check.

## Changed-line C++ coverage

Clang `18.1.3` with `-DKR_COVERAGE=ON` instrumented `kr_tests` in native WSL Ubuntu ext4. Running `[thermal_dc],[thermal_placement],[place_route_loop]` passed 1,046 assertions in 40 test cases. Intersecting `llvm-cov-18 export --format=lcov` with `git diff -U0 origin/main...HEAD -- src include` gave:

| Source file | Covered changed lines | Executable changed lines | Coverage |
| --- | ---: | ---: | ---: |
| `src/thermal_dc.cpp` | 142 | 142 | 100.00% |
| `src/thermal_placement.cpp` | 52 | 52 | 100.00% |
| `src/place_route_loop.cpp` | 26 | 26 | 100.00% |
| **Total** | **220** | **220** | **100.00%** |

## Repeat the checks

Build `kr_core` for `origin/main` (`6e7fa7df`) and `item-152-junction-case` in native WSL Ubuntu ext4, then link and run [compare_gate_boards.cpp](compare_gate_boards.cpp) with `-DBEFORE` for base and without `-DBEFORE` for candidate. Run the Catch2 replay tests with:

```bash
./build-cov/tests/kr_tests "[item152]" -r compact
./build-cov/tests/kr_tests "[thermal_dc],[thermal_placement],[place_route_loop]" -r compact
```
