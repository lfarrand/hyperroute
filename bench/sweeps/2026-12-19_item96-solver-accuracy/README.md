# Item 96. Check heat input and solver accuracy on 19 December 2026

These tests use synthetic boards. All temperatures come from calculations.
There was no hardware test. The PC was in use. These results give no speed comparison.

Each section gives the results for its date. Item 301 changed the production classifier on 25 December.

The base was `345e854065459c87177bf5655d20284677697cb6`.
The code was `0a0ad4b3e97e3cb0e1c825e0c86cd605b8c318c9`.
The Windows Release build used MSVC 19.52.37032, Ninja and Catch2 3.7.1.
The KiCad CLI and the KiCad Python module both reported 10.0.9.
The tests call the C++ solver directly. They do not require KiCad.

## Repeat the checks at `0a0ad4b3`

Run these commands from the build directory.

```text
tests\kr_tests.exe "[accuracy][item96]" -s -r compact --rng-seed 96
tests\kr_tests.exe "[thermal_dc],[placer],[region_infer],[thermal_placement],[place_route_loop]" -r compact --rng-seed 96
```

At `0a0ad4b3`, the four accuracy tests passed 72 assertions. The wider set passed 2670 assertions in 62 tests.
The three field hashes also passed with Clang 23.1.7 on Windows.

Clang compiled `src/thermal_dc.cpp` at `-O1` with contraction off and LLVM coverage on.
The other objects came from the MSVC build.
The thermal, placement and region tests in the coverage run passed 2495 assertions in 52 tests.
All 57 executable lines that changed in the solver had at least one hit.
This count uses the intersection of LLVM LCOV line records and the added lines in
`git diff -U0 345e8540 0a0ad4b3 -- src include`.

## Heat input at a cell edge

A 60 mW source covered parts of four cells. The areas were in the ratio 3 to 1 to 6 to 2.
The test calculates each input from the local convection and the heat flow to the adjacent cells.

| Grid | Previous input per cell (mW) | Corrected input per cell (mW) |
| --- | --- | --- |
| All four cells | 15, 15, 15, 15 | 15, 5, 30, 10 |
| Last cell in a cutout | 20, 20, 20 | 18, 6, 36 |

The solver distributes all the specified power over the area on the active grid.
It rejects a positive load with no overlap or an invalid footprint.
The previous solver moved an external source to the nearest cell of a rectangular board.
The board mask still uses cell centers to classify cutouts.

## Local refinement at the heater

A 20 mW heater covers the first 2 mm of a 40 mm by 2 mm strip. Both ends are insulated.
The laminate has a thickness of 1.635 mm and a conductivity of 0.8 W/(m K).
Each face has a film coefficient of 10 W/(m² K).

The analytical solution matches the temperature and heat flux at the end of the heater.
The probe is at 1.5 mm. The values in the table are rises above ambient.

| Grid | Cells | Peak (°C) | Probe (°C) | PCG iterations | Relative residual | Relative heat imbalance |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Analytical | | 54.78161 | 51.41386 | | | |
| 1 mm | 80 | 54.75094 | 51.76548 | 19 | 5.27e-11 | 1.61e-14 |
| 0.25 mm, full strip | 1280 | 54.77969 | 51.41217 | 38 | 7.79e-11 | 2.71e-13 |
| 0.25 mm, first 12 mm | 384 | 54.78128 | 51.41380 | 18 | 8.67e-11 | 1.21e-10 |

The local solve uses the coarse temperature at 11.875 mm to set the last column.
Both fine grids gave errors below 0.002 °C at the peak and probe.
The local test requires the 80 coarse cells and the 384 local cells.

The local solution does not change the coarse field. This test checks a single patch.
It does not establish a general method to select the patch or control the error on a complex board.

## Compare the preconditioners

The test uses 49 by 33 cells at 250 µm. A cutout interrupts the copper near a 20 mW source.
Two copper areas have a 500 µm gap. The ratio of copper to laminate conductivity is 1000 to 1.

The reference is Jacobi PCG on the same grid. Each method uses a relative tolerance of 1e-10.
The relative residual uses the norm of `b - Ax` divided by the norm of `b`.

| Method | Levels | PCG iterations | Relative residual | Relative heat imbalance | Maximum difference from Jacobi (°C) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Geometric | 5 | 41 | 6.55e-11 | 8.68e-13 | 9.76e-12 |
| Aggregation | 8 | 36 | 3.68e-11 | 7.75e-13 | 8.86e-12 |

Both peaks were 18.04161 °C above ambient. The probe across the gap gave 3.11668 °C.
The DC case uses a 45 by 9 copper sheet with 1 A input at 20 °C.
Aggregation gave 2.40832 mΩ and 2.40832 mW in 23 iterations with a relative residual of 2.17e-11.
The test compares both values with the sheet formula and checks cancellation and the iteration limit.

The tests hash the bits of each double in grid order.
The geometric temperature hash is `e7a6ea062e30d8b9`.
The aggregation temperature and voltage hashes are `3524adcc6ed042c2` and `1f450c988c267699`.
The same assertions run in the Windows, Linux and macOS build jobs.

The two Windows compilers alone cannot qualify the other platforms.

Keep Jacobi as the default. Check larger boards and separate phase profiles in an exclusive PC slot.

## Motor channel calibration

Use the [offline replay](motor-results.txt) to check the separation of the motor loads and logic.
The inputs are item 96 at `251179cdb5a214cda0d2c86ec5dff4d58eb75fd5` and the
[frozen labels](https://github.com/lfarrand/hyperroute/tree/e29e132d3647eb93af1d22b1fcce4eaa8bce951d/bench/region_labels)
and scorer from item 175. The probe reads only the board and its companion rules.
The Python script checks the two file hashes and scores the reports after inference.

The eight calibration files include one motor design, `splitflap_driver`.
The 21 verification files contain no independent motor example.

### Calibration

The baseline uses the token `PHASE` to identify a `switching_node` on both sides of the driver.
The weight factor for a `switching_node` is 4. A control has a factor of 0.35.
Four mixed blocks each contain a shift register and a driver. A change to the final
domain threshold alone cannot separate parts in the same block.

The [test helper](../../../tests/motor_trial.hpp) starts at a five-pad Motor connector.

Pin 5 must connect to +12 V. For each of pins 1 to 4, follow a two-pad net to a TPL7407L
output. Check ground on pin 8 and the common supply on pin 9. Pair outputs 16 to 10
with inputs 1 to 7. Each input must connect directly to a 74HC595 parallel output.

Reject an incomplete channel or an extra endpoint. This is a test of one circuit topology.

All 24 paths matched the connector, pin, driver, input and output labels.
B uses U2 and U6. E uses U8 and U10. The loads form two groups, ABC and DEF.
Keep each driver in one group even when it serves more than one connector.

| Trial on splitflap_driver | Parts | Regions | Nets |
|---|---:|---:|---:|
| Baseline | 0/16 | 0/5 | 28/53 |
| Control inputs only | 14/16 | 3/5 | 52/53 |
| Load groups only | 11/16 | 3/5 | 28/53 |
| Control inputs and load groups | 15/16 | 3/5 | 52/53 |

For the control trial, append `/input_CTL` to each traced input on a copy of the board.
This uses the control suffix. Restore the original names by net index before the score calculation.

Check the net order and all other roles. All 24 outputs keep the role `switching_node`.
The load trial uses connected components of the connector and driver graph as floorplan
blocks with no domain hint. It excludes the common supply and the logic sources.

Select the control trial for the verification check. It recovers both power groups and
the complete shift chain. With both changes, one more part matches but the chain splits.

Across calibration, the control trial changes parts from 34/58 to 48/58, regions from
8/24 to 11/24 and nets from 48/78 to 72/78. U3 and U4 still share a mixed block.
The latch signal remains digital. Do not use these results to change a threshold.

### Verification and limits

We fixed the trial before verification. None of the 21 files activated it. The baseline
and control reports were equal on each file. Both matched 49/66 parts, 20/35 regions
and 46/54 nets.

The part score of 74.2% is below the 90% target. These are selected
anchors. A zero denominator in the replay means that there were no labels to score.

The four fb_t2q files represent one design.

The first standalone check omitted the inferred part powers and net currents.
This gave 52/66 parts and 22/35 regions on verification. The differences were on
coldfire and video. The replay below supplies these default preview inputs to all trials.

The baseline then matched all three item 175 scores on each of the 29 files.
The path test and classifier were unchanged.

Obtain an independent labeled motor design before a production change. Include a
different driver, drivers that serve two channels and controls with other names.
Check for false matches on non-motor loads. No threshold or production rule changed.
This is offline evidence. It does not verify placement, routing or physical operation.

### Repeat the offline check

For the original replay, use the probe and script from `1a811032` with the item 175 files from `e29e132d`.
For the current replay, use the [Linux commands](#motor-controls-on-the-two-designs).
The Catch2 filter `[motor_trial]` checks the paths, shared groups, input order and rejection cases in
[test_region_infer.cpp](../../../tests/test_region_infer.cpp).

### Local checks

On Windows, the CLI and Python module both reported KiCad 10.0.9.
A separate Catch2 3.7.1 executable ran only the region tests. All 9 cases passed
with 1,510 assertions. The motor case passed 333 assertions.

Clang 23.1.7 measured
106 of 106 lines in the helper and 42 of 42 in the probe. Coverage.py measured
70 of 75 statements in the score script. The instrumented replay gave the same
text as the MSVC replay. These checks exclude live routing and speed measurements.

## Integration check on 19 December 2026

The review used item 96 at `1a811032` and main at `45cd6f56`.
On a 1537 µm square with six cells on each axis, the last cell extended past the edge
by one unit in the last place. A heater that only touched the edge supplied its full load.

The new test failed for both the right edge and the top edge before the correction.

Adjacent cells now use the same boundary. The last cell ends at the specified board edge.
The solver and the part report use the same overlap calculation.
The solver rejects a positive load with zero overlap. With 1 µm² inside the corner, the cell
receives the full 1 mW. The input and output both equal 1 mW.

A separate Windows executable linked the thermal DC and region tests without a router.
MSVC passed 1932 assertions in 28 cases. The five accuracy cases passed 79 assertions.

With Clang 23.1.7 on the solver, all 19 thermal DC cases passed. The three field hashes
matched. LLVM recorded a hit on all 69 changed executable solver lines relative to
`45cd6f56`. This count covers the solver only.

The offline motor replay matched [the recorded text](motor-results.txt) on both splits.

The 21 verification files gave no evidence about a second motor design.
The checks used no physical measurements. Platform checks and exclusive profiles remain open.

## Linux parity and item 150 plate and disc checks on 20 December 2026

These tests use synthetic boards only. All temperatures come from calculations.
No hardware test, full-board route, or exclusive-PC speed comparison took place.
The KiCad CLI on the PC reported version `10.0.9`.
All Linux builds, Catch2 suites, and LLVM coverage runs used native WSL Ubuntu ext4 storage.

### Cross-platform field-hash parity and test suites

Linux Clang 18.1.3 (`-DKR_WERROR=ON`, `-ffp-contract=off`) built `kr_tests` with zero warnings.
Linux GCC 14.2.0 built the touched translation units (`src/thermal_dc.cpp`, `tests/test_thermal_dc.cpp`,
and `motor_probe.cpp`) with `-Wall -Wextra -Wpedantic -Werror -ffp-contract=off` and zero warnings.

- Clang 18.1.3 passed `227` assertions in `7` test cases for `[accuracy][item96]`.
- Clang 18.1.3 passed `3015` assertions in `58` test cases for
  `[thermal_dc],[placer],[region_infer],[thermal_placement],[golden]`.
- GCC 14.2.0 passed `2080` assertions in `30` test cases for `[thermal_dc],[region_infer]`.
- Both Linux compilers reproduced the exact three thermal and DC field hashes from Windows MSVC 19.52.37032
  and Windows Clang 23.1.7:
  - Geometric temperature hash: `e7a6ea062e30d8b9`
  - Aggregation temperature hash: `3524adcc6ed042c2`
  - Aggregation voltage hash: `1f450c988c267699`
- On the two-layer plate and isotropic thick disc below, all `18` field hashes
  (three cell sizes by three preconditioners by two cases) matched bit-for-bit between
  Linux Clang 18.1.3 and Linux GCC 14.2.0.

### Changed-line coverage on Linux Clang 18

Clang 18.1.3 compiled the thermal DC and region test build with
`-fprofile-instr-generate -fcoverage-mapping -O1 -g -ffp-contract=off`.
`llvm-cov-18` intersected the LCOV line records against `origin/main` (`6e7fa7df`):

- `src/thermal_dc.cpp`: `69/69` (`100.0%`) changed executable lines (`93.75%` full-file line coverage)
- `include/kr/thermal_dc.hpp`: `0/0` changed executable lines (`100.0%` full-file line coverage)
- `tests/motor_trial.hpp`: `88/88` (`100.0%`) changed executable lines (`100.0%` full-file line coverage)
- `tests/test_thermal_dc.cpp`: `342/342` (`100.0%`) changed executable lines (`100.0%` full-file line coverage)
- `tests/test_region_infer.cpp`: `83/83` (`100.0%`) changed executable lines (`99.63%` full-file line coverage)
- Total changed executable lines across all touched C++ files: `582/582` (`100.0%`).

### Item 150 two-layer plate comparison

The board is a `60 mm` square with two full `35 µm` copper layers (`k = 398 W/(m·K)`).
The `1.5 mm` FR-4 core has `k_xy = 0.81 W/(m·K)` and `k_z = 0.29 W/(m·K)`.
Each face has `h = 10 W/(m²·K)`. A central `5 mm` square patch supplies `1 W` on the top layer.
Each solve uses relative tolerance `1e-10`. Temperatures are rises above ambient.

| Cell size | Method | Levels | PCG iters | Rel. residual | Heat imbalance | Top peak (°C) | Top mean (°C) | Bot. peak (°C) | Bot. mean (°C) | Max diff vs Jacobi (°C) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1.00 mm | Jacobi | 0 | 213 | 8.280e-11 | 2.374e-13 | 33.26753 | 14.23903 | 17.99279 | 13.53874 | 0 |
| 1.00 mm | Geometric | 6 | 34 | 7.270e-11 | 1.943e-13 | 33.26753 | 14.23903 | 17.99279 | 13.53874 | 1.884e-10 |
| 1.00 mm | Aggregation | 10 | 33 | 4.215e-11 | 2.911e-13 | 33.26753 | 14.23903 | 17.99279 | 13.53874 | 2.000e-10 |
| 0.50 mm | Jacobi | 0 | 433 | 9.345e-11 | 9.097e-13 | 33.63463 | 14.23903 | 18.01383 | 13.53874 | 0 |
| 0.50 mm | Geometric | 7 | 48 | 9.162e-11 | 1.237e-12 | 33.63463 | 14.23903 | 18.01383 | 13.53874 | 1.284e-10 |
| 0.50 mm | Aggregation | 12 | 46 | 6.754e-11 | 1.146e-12 | 33.63463 | 14.23903 | 18.01383 | 13.53874 | 1.949e-10 |
| 0.25 mm | Jacobi | 0 | 873 | 9.740e-11 | 1.981e-12 | 33.64900 | 14.23903 | 18.01298 | 13.53874 | 0 |
| 0.25 mm | Geometric | 8 | 69 | 6.788e-11 | 1.088e-12 | 33.64900 | 14.23903 | 18.01298 | 13.53874 | 7.780e-11 |
| 0.25 mm | Aggregation | 14 | 65 | 7.703e-11 | 1.043e-12 | 33.64900 | 14.23903 | 18.01298 | 13.53874 | 1.767e-10 |

Both layer means match the exact energy-balance values (`14.23903 °C` top and `13.53874 °C` bottom)
at every cell size and preconditioner. Both multigrid methods agree with Jacobi within `2.0e-10 °C`
at every cell and cut PCG iterations by `6.3×` to `13.4×`.
At `0.25 mm`, the one-step top and bottom peaks sit `1.44%` and `1.03%` below the item 150 published
figures (`34.14 K` and `18.20 K`). Full refinement and external solver comparisons belong to item 150.

### Item 150 isotropic thick-disc comparison

The board uses a `20 mm` radius `256`-vertex polygon outline with `1.6 mm` total thickness
(`0.001 µm` surface sheets over `1599.999 µm` dielectric) and isotropic conductivity `k = 1 W/(m·K)`.
The top face is adiabatic (`h_top = 0`) and the bottom face has `h_bot = 10 W/(m²·K)`.
The `1 W` source covers a centered square of side `sqrt(pi) × 1 mm = 1.77245 mm` on the top layer.
It has the same area as a `1 mm` radius circular source. Each solve uses relative tolerance `1e-10`.

| Cell size | Method | Levels | PCG iters | Rel. residual | Heat imbalance | Top peak (°C) | Source mean (°C) | Top mean (°C) | Bot. peak (°C) | Bot. mean (°C) | Max diff vs Jacobi (°C) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1.00 mm | Jacobi | 0 | 91 | 9.546e-11 | 7.641e-13 | 373.79847 | 373.79847 | 80.37975 | 269.35101 | 79.11392 | 0 |
| 1.00 mm | Geometric | 6 | 29 | 5.276e-11 | 5.429e-13 | 373.79847 | 373.79847 | 80.37975 | 269.35101 | 79.11392 | 1.161e-08 |
| 1.00 mm | Aggregation | 9 | 24 | 4.716e-11 | 5.186e-13 | 373.79847 | 373.79847 | 80.37975 | 269.35101 | 79.11392 | 6.069e-09 |
| 0.50 mm | Jacobi | 0 | 173 | 7.813e-11 | 5.732e-13 | 391.56257 | 359.93833 | 80.89172 | 271.80772 | 79.61783 | 0 |
| 0.50 mm | Geometric | 7 | 38 | 6.642e-11 | 3.980e-13 | 391.56257 | 359.93833 | 80.89172 | 271.80772 | 79.61783 | 8.947e-09 |
| 0.50 mm | Aggregation | 11 | 37 | 5.540e-11 | 1.336e-12 | 391.56257 | 359.93833 | 80.89172 | 271.80772 | 79.61783 | 6.767e-09 |
| 0.25 mm | Jacobi | 0 | 341 | 9.998e-11 | 2.031e-13 | 398.19247 | 360.21207 | 80.84345 | 273.00505 | 79.57032 | 0 |
| 0.25 mm | Geometric | 8 | 50 | 9.896e-11 | 1.597e-12 | 398.19247 | 360.21207 | 80.84345 | 273.00505 | 79.57032 | 3.945e-09 |
| 0.25 mm | Aggregation | 12 | 56 | 8.901e-11 | 4.935e-13 | 398.19247 | 360.21207 | 80.84345 | 273.00505 | 79.57032 | 4.445e-09 |

At every cell size, both layer means satisfy the exact discrete energy balance for the active disc area
(`1264`, `5024`, and `20108` active cells per layer). Both multigrid methods agree with Jacobi within
`1.2e-8 °C` at every active cell and cut PCG iterations by `3.1×` to `6.8×`.
At `0.25 mm`, the one-step source mean (`360.21207 °C`) sits `15.68%` below the item 150 exact 3D series
answer (`427.2 K`). Items 150 and 151 examine this error in thick laminate.

Catch2 tests in `tests/test_thermal_dc.cpp` run both plate and disc comparisons at `1.00 mm` and `0.50 mm`.
Jacobi remains the default preconditioner.

## Check on 21 December 2026

The base was `a3279d30`. The PC was in use. These checks give no speed result.

### Motor controls on the two designs

The [replay](motor-results-2026-12-21.txt) uses KiCad 10.0.9 demos and the frozen item 175 labels.
The probe reads the PCB and its rules. The scorer reads the labels after inference.
The table shows exact matches per part, region and net. A region must contain the correct set of labeled parts.

| Design or set | Trial | Parts | Regions | Nets |
| --- | --- | ---: | ---: | ---: |
| splitflap_driver | Production | 14/16 | 1/5 | 53/53 |
| splitflap_driver | Control inputs | 14/16 | 1/5 | 53/53 |
| splitflap_driver | Load groups, with or without control inputs | 15/16 | 3/5 | 53/53 |
| All 8 calibration boards | Production or control inputs | 53/58 | 12/24 | 77/78 |
| All 21 verification boards | Production or control inputs | 49/66 | 23/35 | 49/54 |
| motor_hbridge | Production or four-phase detector | 13/13 | 3/3 | 8/14 |
| motor_hbridge | Four explicit fixture inputs | 13/13 | 3/3 | 11/14 |

The production classifier now identifies all 24 driver inputs on `splitflap_driver`.
The control trial keeps the shift registers together. Each of the two motor groups still has two power regions.
Explicit load groups restore the two motor groups but split the shift registers.
U3 and U4 account for the two part errors in the control trial.


The detector found no four-phase path on the other 21 boards or the separate H-bridge fixture.
All 22 control reports matched their production reports exactly.
The 21-board part score of 74.2% stays below 90%. Keep the independent fixture outside the totals.

A separate check used pins 3 and 4 of each driver in the synthetic fixture.
These pin numbers apply only to the fixture. The test left the detector and production rules unchanged.

All five parts in each power group and all three controller parts kept their correct regions.
The trial corrected `/CH0/PWM`, `/CH0/DIR` and `/CH1/PWM_U`. The classifier already recognized `/CH1/EN`.
The two H-bridge outputs and `UART_TX` still have incorrect roles.
This check measures the effect of known inputs. It does not establish automatic detection on other driver types.

Use the Release library from the same revision. Set `build` to the build directory.
Set `demos` to the directory of the KiCad 10.0.9 demos.

```sh
trial=bench/sweeps/2026-12-19_item96-solver-accuracy
clang++-18 -O3 -std=c++20 -Wshadow -Werror -ffp-contract=off -Iinclude -Itests \
  "$trial/motor_probe.cpp" "$build/libkr_core.a" -o "$build/motor_probe"
for split in calibration verification fixture; do
  python3 -B "$trial/motor_score.py" "$build/motor_probe" . "$demos" "$split"
done
```

### Local heat sources on complex boards

The synthetic power board measures 36 mm by 20 mm. Three sources supply 420 mW across three layers with two slots.
The 70 mm by 45 mm motor fixture supplies the outline, circular cutout, pads and two driver positions.
The test assigns 40 mW to each driver. These loads are assumptions.

Each local grid spans the board height. Its sides use the coarse temperature at each boundary cell on each layer.
The power patch extends from 6 to 30 mm. The motor patch extends from 24 to 50 mm.
The error metric takes the largest absolute difference at the peak and the source centers against the full fine grid.

| Board | Coarse error (°C) | Local error (°C) | Coarse plus local cells | Full fine cells |
| --- | ---: | ---: | ---: | ---: |
| Power | 0.424025 | 0.009607 | 7,920 | 8,640 |
| Motor | 5.086861 | 0.005180 | 15,660 | 25,200 |

The next comparison uses Jacobi on the **same grid** for each multigrid method.
The maximum difference at any cell was below 0.000000114 °C.
The test sums convection on both free faces and the heat flux at the fixed boundaries.
The relative heat imbalance was below 0.000000005. The relative residual limit was 1e-11.

| Board | Grid | Jacobi iterations | Geometric iterations | Aggregation iterations |
| --- | --- | ---: | ---: | ---: |
| Power | 1 mm | 222 | 31 | 27 |
| Power | 0.5 mm | 453 | 42 | 39 |
| Power | Local 0.5 mm | 283 | 27 | 24 |
| Motor | 1 mm | 277 | 27 | 25 |
| Motor | 0.5 mm | 565 | 39 | 36 |
| Motor | Local 0.5 mm | 257 | 24 | 21 |

The [Catch2 case](../../../tests/test_thermal_dc.cpp) stores all 18 hashes in grid and method order.
Run `[accuracy][item96]` with `-s --rng-seed 96` to see each hash.
Clang 18.1.3 and GCC 13.3.0 gave identical hashes with `-O3 -ffp-contract=off` on Linux.

A separate GCC executable used only GCC objects for the thermal checks.
The wider GCC tests used the Clang library for other dependencies.

Both runs of the Catch2 suite passed 9,784 assertions in 91 cases.
LLVM 18 covered 816 of 816 changed executable C++ lines, inclusive of the standalone probe.

The patch limits apply to these fixtures. The test does not select a patch automatically.
Jacobi remains the default. Measure assembly, solution and report times separately on the exclusive PC.

## Check on 26 December 2026

The base was `b99eefc9`. The Linux build used GCC 13.3.0 with `-O3 -Werror -ffp-contract=off`.
The PC was in use. These checks give no speed result.

The [motor replay](motor-results-2026-12-26.txt) used the item 301 classifier and KiCad 10.0.9.
The labels of item 175 did not change. Item 349 changed the export command in `region_agreement.py`.
The script checks the new file hash. The score calculation did not change.

| Set | Trial | Parts | Regions | Nets |
| --- | --- | ---: | ---: | ---: |
| 8 calibration boards | Production or control inputs | 54/58 | 12/24 | 77/78 |
| 8 calibration boards | Load groups with or without control inputs | 55/58 | 14/24 | 77/78 |
| 21 verification boards | All four trials | 65/66 | 28/35 | 49/54 |
| Independent motor fixture | Production or four-phase detector | 13/13 | 3/3 | 8/14 |
| Independent motor fixture | Four explicit inputs | 13/13 | 3/3 | 11/14 |

The detector found the same 24 paths on `splitflap_driver`. The production classifier already identified the 24 control inputs.
The four explicit inputs apply only to the synthetic fixture. The trial does not change production rules.

The plate, disc and local grid comparisons use `max_dielectric_sublayers = 0` to reproduce the original one-step model.
A separate test uses three dielectric sublayers and a source on the bottom layer.
It compares a 40 mW source with two independent loads of 30 mW and 10 mW.
The heat path at the fixed cell must agree with the heat flux from the independent solution.

The item 156 loop uses a 1 mm grid. The original 7 mm courtyards cover half of each outer column.
The previous model gave all eight columns the same power. The area weights increase the peak at R1 to 129.64 °C.

An 8 mm control case reproduces the previous distribution and the 125 to 126 °C range.
Both cases reject the 125 °C limit. The 7 mm case passes at 130 °C with one and four threads.

Clang 18 recorded hits on all 871 changed executable C++ lines relative to `b99eefc9`.
The count includes the solver, the tests and the motor probe.
We intersected the added lines in the Git diff with separate LLVM coverage reports for each executable.
The three golden sessions kept their original hashes with one, two and four threads.
