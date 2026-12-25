# Item 308: Exact arcs and capacitor values in return-path checks

Date: 2026-12-25
Base commit: `8df7a18c`
KiCad version: `10.0.9`
Compiler: MinGW GCC `16.2.0` (`-O3`, `-ffp-contract=off`, Windows) for the 29-board run and Catch2 suites; Ubuntu GCC `13.3.0` (`-O3 -DKR_WERROR=ON`) compiled `libkr_core.a` with zero warnings before the WSL ext4 volume went read-only because host drive `D:` reached `0.03 GB` free.

## Scope

This record compares `audit_board_signal_integrity()` (`reference_transitions`) across all 29 benchmark boards before (`8df7a18c`) and after Item 308:

- Exact circular arc and circle/shape contact between vias, plated pins, tracks, arcs, pads, and reference pours (`KiCadArc::distance_um`, `edge_intersections`, `arc_distance_um`, `distance_to_shape_um`, and `dist_shape_shape`).
- Stitching capacitor capacitance parsing (`capacitance_f`), reactance calculation `|X_C| = 1 / (2 * pi * f * C)` (`impedance_ohm`) at `10 MHz` (`frequency_hz`, `--return-cap-mhz`) against `10 ohm` (`max_impedance_ohm`, `--return-cap-max-ohm`), and `unknown` status when a candidate stitching capacitor has no parseable value.

## 29-board before and after summary

All 29 boards (8 KiCad `10.0.9` demos and 21 KRT corpus boards) ran with `docs/return_via_check/saved.cpp` at default settings (`max_allowed_mm = 2.5`, `frequency_hz = 10 MHz`, `max_impedance_ohm = 10 ohm`).

- Total transitions before: `1,310` (`17 pass`, `438 fail`, `855 unknown`).
- Total transitions after: `1,310` (`17 pass`, `438 fail`, `855 unknown`).
- Changed transition rows (status, reference layer/net, return part, or distance): `0`.
- Independent `pcbnew` `10.0.9` replay (`docs/return_via_check/check.py`): `0` differences across all 29 boards.

| Suite | Board | Before (pass / fail / unknown) | After (pass / fail / unknown) | Changed rows |
| --- | --- | --- | --- | ---: |
| demo | `ecc83-pp` | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| demo | `interf_u` | 0 / 0 / 81 | 0 / 0 / 81 | 0 |
| demo | `pic_programmer` | 0 / 0 / 11 | 0 / 0 / 11 | 0 |
| demo | `StickHub` | 11 / 1 / 15 | 11 / 1 / 15 | 0 |
| demo | `multichannel_mixer-unrouted` | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| demo | `complex_hierarchy` | 0 / 0 / 0 | 0 / 0 / 0 | 0 |
| demo | `kit-dev-coldfire-xilinx_5213` | 2 / 45 / 122 | 2 / 45 / 122 | 0 |
| demo | `video` | 4 / 392 / 301 | 4 / 392 / 301 | 0 |
| KRT | `fb_t2q_fresh` | 0 / 0 / 9 | 0 / 0 / 9 | 0 |
| KRT | `fb_t2q_human` | 0 / 0 / 97 | 0 / 0 / 97 | 0 |
| KRT | `fb_t2q_pairs` | 0 / 0 / 9 | 0 / 0 / 9 | 0 |
| KRT | `fb_t2q_pairs2` | 0 / 0 / 11 | 0 / 0 / 11 | 0 |
| KRT | `orangecrab_ext_pll` | 0 / 0 / 132 | 0 / 0 / 132 | 0 |
| KRT | `rp2350_fpga_eensy_prePlane` | 0 / 0 / 67 | 0 / 0 / 67 | 0 |
| KRT | 15 other KRT boards | 0 / 0 / 0 | 0 / 0 / 0 | 0 |

## Why zero findings changed on the 29 boards

1. **Exact arc contacts:** Only `StickHub` has curved copper arcs touching audited signal transitions (`11` transitions, `14` arc contacts). None of those arcs lies in the `< 0.5 um` concave chord-sagitta band near a via, pad, or pour edge, so exact arc contact matches the `pcbnew` `10.0.9` copper collision check on all `11` transitions.
2. **Stitching capacitor values and reactance:** All `443` different-net stitching capacitor transitions across the 29 boards occur on `kit-dev-coldfire-xilinx_5213` (`47` rows) and `video` (`396` rows). Every reported stitching capacitor has a parseable capacitance value whose reactance at `10 MHz` is well below the `10 ohm` limit:

| Board | Capacitance | Reactance at 10 MHz (ohm) | Status | Rows |
| --- | ---: | ---: | --- | ---: |
| `kit-dev-coldfire-xilinx_5213` | `100 nF` (`1e-07 F`) | `0.159155` | `pass` | 2 |
| `kit-dev-coldfire-xilinx_5213` | `100 nF` (`1e-07 F`) | `0.159155` | `fail` (distance) | 43 |
| `kit-dev-coldfire-xilinx_5213` | `220 uF` (`0.00022 F`) | `0.000072` | `fail` (distance) | 2 |
| `video` | `100 nF` (`1e-07 F`) | `0.159155` | `pass` | 4 |
| `video` | `100 nF` (`1e-07 F`) | `0.159155` | `fail` (distance) | 374 |
| `video` | `4.7 uF` (`4.7e-06 F`, includes `4,7uF`) | `0.003386` | `fail` (distance) | 18 |

Normalizing KiCad's decimal comma (`4,7uF` on `video`) keeps those `18` transitions parsed as `4.7 uF` instead of misclassifying them as `unknown`.

## Synthetic fixtures that trigger the new rules

In `tests/test_reference_transition.cpp` (`[reference_transition]`, 423 assertions in 8 test cases):

- Concave chord false contact on a signal via (`chord dist <= 305 um`, `exact arc dist = 305.2 um > 305 um`): rejected as no contact; positive control (`304.8 um`) passes.
- Concave chord false contact on a reference-net arc to a filled pour and to a return via: rejected as disconnected; positive controls (`0.4 um` closer) pass.
- `100 pF` stitching capacitor at `10 MHz`: `|X_C| = 159.154943 ohm > 10 ohm` -> rejected (`fail`, `nearest_return_mm = null`).
- `100 nF` stitching capacitor at `10 MHz`: `|X_C| = 0.159155 ohm <= 10 ohm` -> accepted (`pass`).
- Missing or unparseable values (`""`, `"DNP"`, `"C"`, `"CAP"`, `"100"`, `"0uF"`): reported as `unknown`.
