# Item 151: Dielectric sub-layers in the thermal solver

20 December 2026. Native WSL Ubuntu `ext4`, `clang++-18` 18.1.3, Release, `-DKR_WERROR=ON`,
`-ffp-contract=off`. All temperatures are **simulated**. No physical board measurement
validates these numbers. Do not use these results to approve a part rating.

## Kill gate check

Item 150 measured the one-step thermal solver on both FYTA verification cases
([item 150 record](../2026-12-19_item150-thermal/README.md)):

- Two-layer plate (`0.25 mm` grid): top peak error `-1.677%`, bottom peak error `-1.194%`.
- Thick-laminate disc (`0.10 mm` grid, `1.6 mm` thick): source mean rise `364.80403 K` against
  the 4,096-mode Fourier-Bessel value `427.17760 K`, an error of **`-14.601%`**.

The kill gate requires both errors to stay below `5%`. The disc error is `-14.601%`.
Therefore, the kill gate does not stop item 151.

## Sub-layer model

For each dielectric ply of thickness `t_d` between copper layers `l` and `l + 1`:

- If `max_dielectric_sublayers == 0` or `t_d <= dielectric_sublayer_threshold_um`,
  insert `0` internal sheets. The solver uses the exact legacy one-step coupling.
- Otherwise, split the ply into `N = clamp(ceil(t_d / threshold), 1, max_dielectric_sublayers + 1)`
  equal vertical intervals of thickness `dz = t_d / N` and insert `m = N - 1` internal FR-4 sheets.
- Assign lateral laminate thickness `dz / 2` to each adjacent copper layer and `dz` to each
  internal FR-4 sheet (`k_xy = fr4_k_inplane_w_mk`). Total laminate thickness `t_d` is conserved.
- Assign vertical resistance `dz / k_z` to each interval, plus half of each adjacent copper foil
  on the top and bottom intervals. Total 1D vertical resistance is conserved exactly.
- Plated via and through-hole barrels connect copper layer `l` directly to copper layer `l + 1`
  with exact barrel conductance.
- Thin prepreg plies (`<= 400 um`) receive `0` extra sheets and `0` extra unknowns.

## Thick-laminate disc (`1.6 mm`, exact `427.17760 K`)

Radius `20 mm`, thickness `1.6 mm`, isotropic `k = 1 W/(m*K)`, `1 W` uniform over radius `1 mm`
on top, adiabatic top and rim, `h = 10 W/(m^2*K)` below, threshold `400 um`.

| Sub-layers | Thermal sheets | Cell `0.25 mm` rise (K) | Error (`0.25 mm`) | Cell `0.125 mm` rise (K) | Error (`0.125 mm`) | Cell `0.10 mm` rise (K) | Error (`0.10 mm`) | Energy rel. err (`0.10 mm`) |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 0 | 2 | 364.91111 | -14.576% | 364.78747 | -14.605% | 364.80403 | -14.601% | 5.27e-13 |
| 1 | 3 | 399.69224 | -6.434% | 399.67507 | -6.438% | 399.71095 | -6.430% | 1.61e-12 |
| 2 | 4 | 411.61001 | -3.644% | 411.68225 | -3.627% | 411.73190 | -3.616% | 4.14e-13 |
| 3 | 5 | 416.99070 | -2.385% | 417.13173 | -2.352% | 417.19116 | -2.338% | 5.61e-12 |

Each added sub-layer moves the solution monotonically toward the exact analytical value
`427.17760 K` on all three grids. At `3` sub-layers (`dz = 400 um`), the error drops from
`-14.601%` to `-2.338%` (a `6.2x` reduction).

## Two-layer plate (`1.5 mm` FR-4, published peaks `34.14 K` and `18.20 K`)

`60 mm` square, two `35 um` copper sheets (`k = 400 W/(m*K)`), `1.5 mm` FR-4 (`k_xy = 0.81`,
`k_z = 0.29`), `h = 10 W/(m^2*K)` on both faces, `1 W` in central `5 mm` square, threshold `400 um`.
On all grids and all sub-layer counts (`0, 1, 2, 3`), top mean is `14.239035 K` and bottom mean
is `13.538743 K` (exact to `< 1e-6 K`).

| Sub-layers | Thermal sheets | Grid `0.25 mm` top peak (K) | Top error | Bottom peak (K) | Bottom error | Multigrid PCG iters | Energy rel. err |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 0 | 2 | 33.56756 | -1.677% | 17.98272 | -1.194% | 69 | 2.50e-12 |
| 1 | 3 | 33.69959 | -1.290% | 17.88986 | -1.704% | 69 | 1.06e-12 |
| 2 | 4 | 33.72566 | -1.214% | 17.87194 | -1.803% | 69 | 1.72e-12 |
| 3 | 5 | 33.73491 | -1.187% | 17.86561 | -1.837% | 67 | 6.17e-12 |

The top peak moves monotonically closer to `34.14 K`. Both face peaks stay within `2%`.

## Saved KiCad 10.0.9 demo `ecc83-pp` (`1.51 mm` FR-4, synthetic `0.1 A`)

Same board and synthetic `0.1 A` load (`P4-1` to `U1-9`, `250 um` cell, multigrid) as item 150:

| Sub-layers | Thermal sheets | PCG iters | Peak rise (K) | Joule heat (uW) | Energy rel. err |
|---:|---:|---:|---:|---:|---:|
| 0 | 2 | 11 | 0.010004 | 73.1562 | 3.43e-11 |
| 1 | 3 | 12 | 0.010945 | 73.1565 | 3.96e-11 |
| 2 | 4 | 12 | 0.011325 | 73.1566 | 6.98e-11 |
| 3 | 5 | 12 | 0.011529 | 73.1566 | 1.38e-11 |

The one-step model read `13.2%` low on peak copper rise on this narrow-trace 2-layer board.

## Item 49 gate-board comparison (`0` vs `3` sub-layers)

Each board ran through `run_place_route_verify_loop` with `4` threads, multigrid enabled, and
`400 um` threshold, comparing `max_dielectric_sublayers = 0` against `3`.

| Board and mode | Sub-layers | Routed | Vias | Length (mm) | Violations | Max copper T (C) | Max part shift vs `0` (mm) |
|---|---:|---:|---:|---:|---:|---:|---:|
| `synthetic_power_2layer_1.6mm` (`Missing`, `L1 = 2 W`) | 0 | 2/2 | 0 | 72.45 | 0 | 449.705 | — |
| `synthetic_power_2layer_1.6mm` (`Missing`, `L1 = 2 W`) | 3 | 2/2 | 0 | 72.45 | 0 | 499.144 | 0.000 |
| `multichannel_mixer` (`Missing`, `IC1 = 1.5 W`) | 0 | 200/200 | 36 | 1950.15 | 0 | 202.866 | — |
| `multichannel_mixer` (`Missing`, `IC1 = 1.5 W`) | 3 | 200/200 | 36 | 1950.15 | 0 | 222.256 | 0.000 |
| `pic_programmer` (`Missing`, `U1 = 1.2 W`) | 0 | 125/125 | 4 | 1636.36 | 0 | 123.535 | — |
| `pic_programmer` (`Missing`, `U1 = 1.2 W`) | 3 | 125/125 | 4 | 1636.36 | 0 | 132.560 | 0.000 |
| `pic_programmer` (`All`, `U1 = 1.2 W`, `tw = 2.0`) | 0 | 125/125 | 22 | 1970.94 | 0 | 108.355 | — |
| `pic_programmer` (`All`, `U1 = 1.2 W`, `tw = 2.0`) | 3 | 125/125 | 22 | 1970.94 | 0 | 117.550 | 0.000 |
| `ecc83-pp` (`Missing`, `U1 = 1.5 W`) | 0 | 20/20 | 0 | 203.45 | 0 | 109.754 | — |
| `ecc83-pp` (`Missing`, `U1 = 1.5 W`) | 3 | 20/20 | 0 | 203.45 | 0 | 112.287 | 0.000 |
| `ecc83-pp` (`All`, `U1 = 1.5 W`, `tw = 2.0`) | 0 | 20/20 | 0 | 221.36 | 0 | 111.920 | — |
| `ecc83-pp` (`All`, `U1 = 1.5 W`, `tw = 2.0`) | 3 | 20/20 | 0 | 221.36 | 0 | 114.864 | 0.000 |

## Default decision

**Set `max_dielectric_sublayers = 3` and `dielectric_sublayer_threshold_um = 400.0` as the default.**

The one-step model gave a disc error of `-14.601%`. Three internal sheets reduced this error to `-2.338%`.
The top peak error on the plate changed from `-1.677%` to `-1.187%`.
Thin plies need no extra cells. The six item 49 runs kept the same placements and routing results.
The higher temperatures do not guarantee a conservative result.
The [item 155 comparison](../2026-12-20_item155-thermal-validation/README.md) gives the differences from published measurements.

## Integration check on 21 December 2026

On the synthetic 1.53 mm core, the 0.5 A fixture needed a third round to correct the GND width.
After two rounds the minimum cut permitted only 0.397 A. The temperature rise was within the 10 K limit.
The inferred 2.5 W load on R2 gave a simulated peak of 612.34 °C. This fixture checks repeatability only.

The locked R1 load on `+5V_PWR` reached 115.03 °C, 121.35 °C, 123.94 °C and 125.32 °C with zero to three sheets.
The test checks the rejection at 125 °C before it compares edits at 130 °C.
These changes apply only to the tests.

## Scope for thick backplanes and larger boards

The default cap of `3` sub-layers keeps step thickness `<= 400 um` up to `1.6 mm` cores. For
thicker boards (`2.4 mm` to `4.0 mm` power backplanes or thick metal-core insulators), callers
can raise `max_dielectric_sublayers` up to `16` to keep step thickness at or below `400 um`.
Wall-clock scaling on large multi-layer boards with multigrid should be measured on Lee's PC in
an exclusive slot under the M1/M2 timing protocol.

## Replay

From a Release build with `clang++-18` and `-DKR_WERROR=ON`:

```bash
./tests/kr_tests "[item151]" -s
./tests/kr_tests "[item150],[thermal_dc],[thermal_placement],[place_route_loop]" -r compact
```
