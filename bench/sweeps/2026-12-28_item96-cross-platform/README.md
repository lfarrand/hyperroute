# Item 96. Thermal, DC and placement checks across platforms

Run date 29 December 2026. All builds used the CPU code at
`0f631677adbfebdc20fe8ff72b2fc108ed96bef1` and Catch2 3.7.1.
Windows ran on StudyPC, Linux on ub-5 and macOS on the M5 Max.
The hosts were **in use**. These checks measure calculations and work counts.
They give no speed result or hardware validation.

## Scope and reproduction

All four builds passed the original suite. The solver fields, peak and probe
temperatures, DC voltage drops, iteration counts and placement coordinates
agreed exactly. No thermal or DC production fix was necessary.

Only the independent strip formula differed. On Linux, Clang gave an
analytical peak 2.84217e-14 °C higher and an analytical probe 2.13163e-14 °C
higher than the other builds. This changes the calculated errors at the
last decimal places. The numerical solutions and the pass decisions agree.

| Host | Compiler | Release options | Original cases | Original assertions | Updated focused assertions per run |
| --- | --- | --- | ---: | ---: | ---: |
| Windows x64 | MSVC 19.52.37032 | `/O2 /W4 /WX` | 220 | 12693 | 1235 |
| Linux x86-64 | GCC 15.2.0 | `-O3 -Werror -ffp-contract=off` | 220 | 12693 | 1235 |
| Linux x86-64 | Clang 21.1.8 | `-O3 -Werror -ffp-contract=off` | 220 | 12693 | 1235 |
| macOS 27.3 arm64 | Apple Clang 21.0.0 | `-O3 -Werror -ffp-contract=off` | 220 | 12693 | 1235 |

The [results](results.json) give the full measurements and the test file digest.
Build with `KR_BUILD_TESTS=ON`, `KR_WERROR=ON` and the default CPU options.
Set `/W4` for the MSVC test target as well as the library. Run the following
commands with the test executable from the build directory.

```text
kr_tests "[thermal_dc],[thermal_validation],[placer],[golden],[item96],[region_infer],[thermal_placement],[place_route_loop]" --rng-seed 96 -r compact
kr_tests "[item96],[golden]" --rng-seed 96 -r compact -s
```

The builds selected the 19 test translation units that contain these tags.
The full tree can use the same filters. Run the second command twice, then
repeat it twice with the [additional checks](../../../tests/test_thermal_dc.cpp).
The original focused run had 1,221 assertions in 27 cases. The updated run
adds 14 assertions and uses strict inequalities for the strip errors.
Windows and macOS also repeated the 220 cases with the updated tests.
Both passed 12,707 assertions. Linux repeated the focused cases.
The solver and placer sources did not change.

In each pair of verbose runs only the pointer addresses from Catch2 differed.
All assertion results and session hashes matched between repeats.
The three golden session hashes, in order for crossing, smd-4-layer and
reverse-conflict, were `654bfb51ba711c29`, `26d319b74fa4269b` and `d1f50581d2f7b657`.
The golden tests also check clearance and copper connectivity.

For the numerical comparison, separate copies of the original test fixtures
printed the values at the existing assertions with 17 significant digits.
Each observation in the JSON uses the Windows value. Each build lists any
differences by group, zero-based row and field. Compare the binary64 values
before rounding the tables. The field hash starts at `cbf29ce484222325`.
For each double in grid order, XOR its 64 bits into the hash and multiply
by `100000001b3` (hex) modulo 2^64. Pose hashes use x then y in reference
order. The new assertions check both diagonal voltage fields, both large
fields and all three strip fields.

## 1. Diagonal projection and multigrid

Both 1 mm tracks used 50 µm cells and 1 A. The raw cut width was 1,376.923 µm.
Projection reduced it to 973.632 µm on both slopes. Only the cut capacity
changes. Each voltage drop was 7.437512 mV. Negative and positive slopes
took 66 and 64 geometric multigrid iterations respectively.
These are the results at the stated revision. The
[earlier run](../2026-12-17_item96-thermal-placement/README.md) used different code.

| Grid | Cells | Pitch (µm) | Levels | Iterations / limit | Relative residual |
| --- | ---: | ---: | ---: | ---: | ---: |
| Thermal, 501 × 503 | 252003 | 250 | 8 | 40 / 250 | 7.65645e-11 |
| DC, 501 × 501 | 251001 | 250 | 8 | 125 / 500 | 8.14376e-11 |

Neither grid used automatic coarsening. At 0.1 W and 0 °C ambient the peak
was 63.38042847 °C. The probe 5 mm away read 9.17853798 °C.
The independent residual was 7.65645e-11 and the relative heat imbalance
was 1.44836e-10. At 1 A the sheet drop was 0.491627582274 mV. The center
section carried 0.999999999996 A. The tests reject an iteration limit
before convergence, cancellation, invalid input and excessive final heat.

### Local refinement and solver accuracy

The strip test sets the last column of a 12 mm patch from the coarse solution.
The probe is at 1.5 mm. Each error below is absolute, in °C.

| Strip | Cells | Peak | Probe | Peak error | Probe error | Iterations |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Analytical | | 54.781610 | 51.413857 | | | |
| Coarse | 80 | 54.750936 | 51.765476 | 0.030674 | 0.351620 | 19 |
| Full fine | 1280 | 54.779690 | 51.412172 | 0.001920 | 0.001684 | 38 |
| Local fine | 384 | 54.781285 | 51.413796 | 0.000325 | 0.000061 | 18 |

Both fine grids met the strict 0.002 °C limit. On the three-layer slotted
board the largest peak or source-probe error fell from 0.424025 to
0.00960722 °C. On the motor board it fell from 5.086861 to 0.00518005 °C.
Both local grids met the strict 0.01 °C limit against the full fine grid.
The fixtures select the patches and interpolate the coarse side boundaries.
They do not demonstrate automatic mesh selection.

The 1000 to 1 conductivity case took 41 geometric and 36 aggregation
iterations. Aggregation took 23 iterations for the 1 A DC sheet and gave
2.408320 mV. Both multigrid methods agreed with Jacobi within 0.000001 °C
on the plate, disc and complex grids. The plate, disc and complex grids use the original
one-step dielectric model. A separate case tests a bottom load with the
default dielectric layers. The tests also check area-weighted heat input,
cutouts, fixed boundaries and heat paths. Jacobi remains the default.

## 2. Spatial index and legality

Four global iterations used 50 columns and half the parts fixed.
The independent all-pairs check accepted each result. Reversing the input
preserved all coordinates and both counts.

| Parts | Density candidates | All density pairs | Legalizer candidates |
| ---: | ---: | ---: | ---: |
| 500 | 2720 | 499000 | 11772 |
| 1000 | 4271 | 1998000 | 38841 |
| 2000 | 9381 | 7996000 | 152445 |

The tests include remote pads and footprint keepouts. Dense layouts can
still require all pairs. Candidate counts alone cannot establish a speed gain.

## 3. Motor regions

The tests check 24 paths on `splitflap_driver`, control and output roles,
input permutation and four control inputs on an independent motor board.
The additional Windows [label replay](../2026-12-19_item96-solver-accuracy/README.md)
used the existing motor probe and scorer with the frozen labels. On the
driver board production matched 14/16 parts, 1/5 regions and 53/53 nets.
Grouping shared loads in the trial gave 15/16, 3/5 and 53/53. The production
classifier still splits the two labelled power groups. U3 and U4 share an
analog region. The trial does not change production thresholds.

## 4. Empirical thermal placement

| Board | Full peak rise (°C) | Mirror RMS (°C) | Empirical RMS (°C) | Mirror max error (°C) | Empirical max error (°C) |
| --- | ---: | ---: | ---: | ---: | ---: |
| L-shaped with cutout | 136.408 | 33.798 | 4.570 | 39.888 | 8.244 |
| Asymmetric sink | 67.753 | 33.489 | 3.628 | 56.399 | 7.009 |

The empirical model reduced both errors. Use the full solve for a temperature
limit. One and four workers gave identical estimates. On the 8 × 8 grid
they also gave identical JSON for 16 candidates in three comparisons.
This checks the parallel ranking step. The solver itself is serial.

## Checks and limits

Clang 21 on Linux recorded hits on all 23 added executable lines (100%).
The count intersects the added lines from `git diff -U0` against the stated
revision with LLVM LCOV line records. Only the changed thermal test file
used coverage instrumentation at -O1. The library used the Release build.
Its 16 Item 96 cases passed 656 assertions.

Clang-tidy 21 passed with `--warnings-as-errors=*` and the repository checks on
the solver and the thermal DC and validation tests. The 47 brief tests and
15 release tests passed, including live Windows packaging. The path,
version, LF, test name, file macro and Git whitespace checks passed.

The separate assembly, solve and report profiles and a serial versus parallel
timing comparison still need an exclusive PC slot. No routing or production
classification code changed. No board DRC or hardware measurements were made.
