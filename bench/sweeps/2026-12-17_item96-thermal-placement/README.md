# Item 96. Thermal, DC and placement checks on 17 December 2026

These results apply to synthetic boards. All temperatures are simulation results.
No hardware measurement validates them. The PC was in use. The results give no speed comparison.

The base was `8f44be78`. The code was `01a100477886142aec502d81c84587de0d101f62`.
The Windows Release build used MSVC 19.52.37032, Ninja and the default CPU configuration.
The KiCad CLI and the KiCad Python module both reported 10.0.9.
The unit tests use the C++ solver directly. They do not route a board or run KiCad DRC.

## Repeat the checks

Use a Release build with the tests enabled. From the build directory, run these commands.

```text
tests\kr_tests.exe "[item96]" -s -r compact --rng-seed 96
tests\kr_tests.exe "[thermal_dc],[placer],[region_infer],[thermal_placement],[place_route_loop]" -r compact --rng-seed 96
```

The first command passed twice with identical output. Each run made 209 assertions in 14 cases.
[observations.txt](observations.txt) gives the distinct sample values from Catch2 and the output from the independent review probe.
The regression cases in the test suite reproduce the probe failures.

## Solver checks

The cell pitch was 250 µm on both large grids. Each test set the cell limit to the exact grid size.
Neither test permitted a coarser grid. Both used eight multigrid levels.
The relative residual is the Euclidean norm of `b - Ax` divided by the norm of `b`.

| Grid | PCG iterations | Limit | Relative residual | Independent check |
| --- | ---: | ---: | ---: | --- |
| Thermal, 501 × 503 | 40 | 250 | 7.65645e-11 | 7.65646e-11 from the heat balance at each cell |
| DC, 501 × 501 | 125 | 500 | 8.14376e-11 | 0.999999999996 A across the center section at 1 A input |

The thermal test put 0.1 W in one cell on 1.6 mm of laminate at 0 °C ambient.
The peak was 63.3804 °C. The probe 5 mm from the source read 9.17854 °C.
The output was 0.1000000000145 W. The relative heat imbalance was 1.44836e-10.
The repeat gave identical temperatures at all cells.

The sheet resistance was 0.491627582274 mΩ. The closed-form result agrees to the digits shown.
The Joule loss was 0.491627582274 mW.

Both slopes of the 1 mm diagonal track gave 7.05608 mΩ on a 50 µm grid.
The cut width changed from 1453.85 µm to 1028.02 µm with projection.
The residual width error was 2.80%. Projection changes the cut capacity only.
The DC solve uses the original conductances.

A separate test stops PCG after one iteration. Other tests cancel PCG and the cut search.
The review probe used one coupled iteration and a tolerance of 1400 °C to exercise the last field.
At 10 A, the final change was 1419.25 °C and the peak was 2040.36 °C.
The solver rejected that field. A second test rejects a change above tolerance below the 1500 °C limit.

## Review regressions

The tests in `test_thermal_dc.cpp` reject NaN and infinity at a fixed temperature boundary in both solvers.
A 4 A sink without a source cannot bypass the balance check with a negative, infinite or NaN tolerance.
The 8 A strip exceeds the 400 °C tolerance on the last step but stays below 1500 °C.
The 10 A strip exceeds both limits. Neither result qualifies.

The test in `test_thermal_placement.cpp` rejects a NaN offset and an infinite full-solve rise separately.
It also rejects overflow when the solver adds the rise to the ambient temperature.
The review probe combined both invalid inputs. The model rejected them inside and outside the board.

## Placement checks

Each synthetic board had 50 columns. Half the parts were fixed.
The global placer ran four iterations. The legalizer then placed the movable parts.
The counts include candidate pairs before the exact geometry checks.
The legalizer can check a pair at more than one pose.

| Parts | Density candidates | All density pairs over four iterations | Legalizer candidates |
| ---: | ---: | ---: | ---: |
| 500 | 2720 | 499000 | 11772 |
| 1000 | 4271 | 1998000 | 38841 |
| 2000 | 9381 | 7996000 | 152445 |

Reversal of the input order preserved every position and both counts.
The independent check of all pairs found no illegal placement.
Large boxes and dense clusters can still require all pairs.

The 13-part mixed-signal fixture in `test_placer.cpp` used seed 42, 100 global iterations and a limit of six swap passes.
The base and new code gave identical reports and poses after coordinate withdrawal.
The comparison used the JSON report and each reference, hexadecimal position, angle and side in input order.
The SHA-256 of each Windows output was `5ed0d743864d20de94cd270ee47780ed6b9cd83d648d7ed3c1a678325698f2da`.

## Thermal placement

Each board had two sources and three passive probes. The grid pitch was 1 mm.
The full solve used the board outline, cutouts and fixed temperatures for both comparisons.
Neither estimate used the periodic full-solve correction.

In the raw data, `a` denotes the mirror model and `c` denotes the empirical model.
The probe order is P1, P2, P3, U1, U2. The table gives temperature differences in °C.

| Board | Full peak rise | Mirror RMS error | Empirical RMS error | Mirror maximum error | Empirical maximum error |
| --- | ---: | ---: | ---: | ---: | ---: |
| L shape with a cutout | 135.16 | 40.58 | 12.85 | 54.90 | 25.58 |
| Heat sink at one end | 66.49 | 30.54 | 12.15 | 58.25 | 24.35 |

At U1 on the L shape, the full solve gave a rise of 131.45 °C.
The mirror and empirical estimates were 76.56 °C and 105.87 °C.
At P1 near the sink, the rises were 4.49 °C, 62.74 °C and 9.09 °C.
The estimates can still understate source temperatures.

Use the full solve to check a temperature limit.

One and four threads gave identical hashes, penalties and peaks.
On an 8 × 8 grid, one thread and four threads gave identical JSON for 16 candidate placements in three comparisons.
The solver itself remains serial.

## Coverage and limits

Clang 23.1.7 instrumented the three changed source files at `-O1` with contraction off.
The executable used the MSVC test objects and the other objects from the Release library.
The four test files for items 45 through 48 passed 2423 assertions in 48 cases.
The intersection of LLVM LCOV line records with the added lines from `git diff -U0 8f44be78 01a10047 -- src include`
gave [524 hits in 553 executable lines](coverage.txt), or 94.76%.

The corpus check for `splitflap_driver` includes an input permutation. It cannot establish the correct domain for each motor channel.
Item 175 must supply independent labels before calibration. No threshold changed.
The work still needs an exclusive PC for separate phase profiles and speed checks.
Local mesh refinement, a comparison with algebraic aggregation, and independent platform checks remain open.
