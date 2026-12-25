# Item 307. Calibrate the partial inductance estimate against a field solver

**Result.** The item 196 partial inductance estimate has an error above 30% on the six loop fixtures.
The kill criterion applies. The commutation-loop audit now reports loop copper geometry and area only, and removes the inductance and overshoot figures from the audit report.

- Base commit: `8df7a18c029d0bd886575861a9a650a1a0d997fe` (25 December 2026).
- Primary solver: **PyPEEC 5.8.0** (`otvam/pypeec`), licensed under the **Mozilla Public License Version 2.0 (MPL-2.0)**.
- Cross-check solver: **FastHenry 3.0.1 (28May12)** (`ediloren/FastHenry2`, commit `363e43ed57ad3b9affa11cba5a86624fad0edaa9`, MIT 1994 non-commercial research licence).
- Frequency: `100 MHz`, copper thickness `0.035 mm` (1 oz), copper resistivity `1.724 × 10⁻⁸ Ω·m`.
- Stored fixtures and results: `fixtures/*.kicad_pcb`, `fixtures/loops.json`, `results.json`, and `run_solver.py`.

## Method

Six switching commutation-loop boards use three planar loop areas (`18.0`, `84.0` and `220.0 mm²`) on two dielectric layer distances:

1. **4-layer (`h = 0.210 mm`):** `F.Cu` forward `VIN` track (`2.0 mm` wide) over a continuous `40 × 30 mm` `GND` plane on `In1.Cu`, with two `0.3 mm` drill return vias at `C1` and `U1` (`3.0 mm` pad pitch).
2. **2-layer (`h = 1.540 mm`):** the same `F.Cu` copper and return vias over a continuous `40 × 30 mm` `GND` plane on `B.Cu`.

PyPEEC 5.8.0 solves each board on a voxel grid (`dx = dy = 0.50 mm`, `dz = 0.035 mm`) shifted by half a voxel so each millimetre pad and via center sits at a voxel center.
Each fixture has two field-solver references to bound the `3.0 mm` closure across `U1`:

- **Full loop:** port across the `C1` pads on `F.Cu`, two return vias to the plane, and a `2.0 mm` copper bridge across `U1`.
- **Pure PCB:** vertical port directly from `F.Cu` to the plane at `C1`, and one via directly at `U1` with no `U1` bridge.

FastHenry 3.0.1 solves the same six full-loop and pure-PCB geometries as an independent check.

## Results

Error is `(HyperRoute − PyPEEC) / PyPEEC × 100%`.

| Fixture | `h` (mm) | Planar area (mm²) | Vertical flux (mm²) | Item 196 `L_ms` (nH) | Item 196 `L_via` (nH) | Item 196 `L_pcb` (nH) | PyPEEC full (nH) | FastHenry full (nH) | Error vs full | PyPEEC pure PCB (nH) | FastHenry pure PCB (nH) | Error vs pure PCB |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `loop_small_4l` | 0.210 | 18.0 | 1.26 | 0.5932 | 0.3099 | 0.9031 | 1.5577 | 1.5091 | **−42.03%** | 0.7454 | 0.7197 | +21.15% |
| `loop_medium_4l` | 0.210 | 84.0 | 4.20 | 1.9774 | 0.3681 | 2.3454 | 3.3027 | 3.0221 | −28.99% | 2.4333 | 2.1837 | −3.61% |
| `loop_large_4l` | 0.210 | 220.0 | 7.56 | 3.5592 | 0.4110 | 3.9702 | 5.3161 | 4.7672 | −25.32% | 4.4450 | 3.9294 | −10.68% |
| `loop_small_2l` | 1.540 | 18.0 | 9.24 | 2.2086 | 2.2723 | 4.4809 | 4.3374 | 4.5255 | +3.31% | 2.8301 | 2.8708 | **+58.33%** |
| `loop_medium_2l` | 1.540 | 84.0 | 30.80 | 7.3620 | 2.6993 | 10.0613 | 9.6286 | 9.3256 | +4.49% | 7.7277 | 7.3021 | **+30.20%** |
| `loop_large_2l` | 1.540 | 220.0 | 55.44 | 13.2516 | 3.0140 | 16.2656 | 16.1436 | 15.2366 | +0.76% | 14.1936 | 13.1579 | +14.60% |

Both field solvers agree within 1.4% to 11.5% across all twelve runs.
HyperRoute's item 196 estimate exceeds the 30% kill threshold under both references:

- **Full loop:** `loop_small_4l` is **−42.03%** against PyPEEC 5.8.0 (−40.16% against FastHenry 3.0.1).
- **Pure PCB (no `U1` bridge):** `loop_small_2l` is **+58.33%** and `loop_medium_2l` is **+30.20%** against PyPEEC 5.8.0 (+56.09% and +37.79% against FastHenry 3.0.1).

## Causes of the error

1. **Infinite-line via-pair equation on short vias.** `estimate_via_pair_inductance_nh` uses `(μ₀ h / π) ln(d / r)`, which assumes parallel wires much longer than their spacing (`d << h`). On the `h = 1.540 mm` boards with `d = 6` to `20 mm`, it predicts `2.27` to `3.01 nH` for two short return vias, more than twice their physical inductance. This causes the +58.33% and +30.20% errors on the pure-PCB 2-layer fixtures.
2. **Omitted lateral return path on the plane.** When a return plane is present, the model computes microstrip inductance for the forward `VIN` track only. It omits the lateral return path between the forward track and the offset `GND` via pads (`3.0 mm` pitch), which causes the −42.03% error on `loop_small_4l`. On the 2-layer full loops, the via overestimate and the omitted lateral return path partially cancel by chance.

## Decision

The kill criterion of item 307 removes the partial inductance and overshoot figures from `CommutationLoopResult`, `CommutationLoopAuditReport`, `--audit-json` and `--report-html`.
The audit continues to report exact copper loop geometry, planar loop area (`mm²`), vertical loop flux area (`mm²`), copper lengths, return-plane height, via transitions, item 191 slot crossings, and the item 380 converter input-capacitor check.

`tests/test_commutation_loop.cpp` loads all six fixtures and `results.json` in CI without PyPEEC, verifies the loop-area output and the absence of inductance fields, and confirms the item 196 closed-form error against the stored PyPEEC 5.8.0 figures.
