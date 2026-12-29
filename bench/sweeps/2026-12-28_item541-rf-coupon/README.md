# Item 541. RF coupon uncertainty, 28 December 2026

**Withhold all four numerical claims and both rankings. Hardware is unverified.**
Each field solution passed the time decay check. Each last mesh change exceeded
both frozen error limits. The resonance envelopes also overlap within each pair.
No local VNA repeat set with the required calibration and fixture data was supplied.

## Decisions

The shift is fine minus medium. The percentage uses the medium frequency.
The complex error is the maximum of `abs(S11_fine - S11_medium)` over the sweep.
The spread is the largest absolute difference between any two of the six runs.
The resonance is the unique interior minimum of the sampled magnitude. It can
switch modes. These numbers do not identify a continuous physical mode.

| Coupon | Medium to fine (GHz) | Shift (GHz) | Shift (%) | Complex error | Spread (GHz) | Complex spread |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Straight | 14.55 to 8.00 | -6.55 | -45.017 | 0.448540 | 11.35 | 1.172944 |
| Right-angle bend | 13.75 to 8.85 | -4.90 | -35.636 | 0.419766 | 11.10 | 1.172232 |
| Patch | 13.30 to 14.25 | +0.95 | +7.143 | 0.624120 | 7.15 | 1.125120 |
| Board antenna with edge cutout | 8.40 to 14.30 | +5.90 | +70.238 | 0.572496 | 6.95 | 1.198029 |

Reject a numerical claim above 1% absolute shift **or** 0.02 complex error.
Require adequate frequency resolution at each dip. Include half a bin on
each side of every sampled dip in the envelope. Rank only two eligible
coupons with disjoint envelopes. The fine-grid bend minus straight difference
was +0.85 GHz. The cutout minus patch difference was +0.05 GHz. Neither
difference supports a design choice.

[results.json](results.json) gives all six dip frequencies, intervals, pair
differences, spreads, decisions and full precision errors for each build.
The control labels `corner` and `slot` denote the bend and the cutout board.

## Frozen inputs

The CPU test constructs the artwork directly in FieldMesh. All dimensions
below are in mm. The board is 12 by 8. The 1 mm core has relative permittivity
4 and loss tangent 0.1 with the conductivity model. The top metal and bottom
ground are perfect conductors. Cell centres select the copper. These are
deliberately coarse numerical test coupons.

- The straight track covers x = 1 to 10 and y = 3 to 5. The bend ends the
  horizontal leg at x = 8 and adds a leg at x = 6 to 8, y = 5 to 7.
- The patch adds x = 4 to 10, y = 2 to 6 to the straight feed. The second
  board removes x = 6 to 10, y = 0 to 3 from substrate and both metal layers.
- The 50 ohm gap is at x = 2, y = 4 from z = 0 to 1. The plane is x = 2,
  facing positive x. The Gaussian pulse has sigma 4 GHz. Sample 6 to 26 GHz
  inclusive at 50 MHz intervals. Use a 0.9 ps step and two CPML cells at
  each end of each axis. Keep the board edges and feed fixed on nodes.
- Compare both variants on identical axes at each setting. Use pitches
  2, 1.5 and 1 with 4.5 air on each side and 6 ns duration. From the fine
  run, change one input per check. Increase air to 6, offset x and y by
  half a cell, or increase duration to 9 ns. The three air cells per side
  span the specified margin. No run changes the acceptance limits.

An exploratory 4 ns run failed the port decay check. It is excluded.
The recorded study uses the same frozen schedule for both pairs and all repeats.

## Independent controls and hardware

The two analytical open lines have the same launcher, open ends, phase
perturbation and cable position. Their lengths are 0.1 and 2.1 m at
200,000,000 m/s. Sample 1.9 to 2.1 GHz in 5 MHz steps. Unwrap the phase
difference, fit its slope with a free intercept and divide by -4 pi for
one-way delay. The independent upper bound is 12 ns. The recovered delay
was 10.000000000000002 ns, within 1e-20 s of 10 ns. An open line of
constant magnitude has no unique dip. Mesh shift and S11 refinement error
do not apply to this phase control.

The importer keeps Touchstone bytes, path, coupon, SOL identity and flags,
fixture removal status, plane, cable tag and uncertainty bounds per repeat.
The operator supplies this metadata and removes the fixture before import.
The software cannot establish calibration from Touchstone samples alone.
The following tests use generated inputs. They give no hardware validation.

| Control | Expected and observed result |
| --- | --- |
| Missing file, wrong SOL ID, incomplete SOL, fixture present or plane moved 25 micrometres | Unverified, no comparison error published |
| Cable moved, complex repeat spread 0.012 above 0.01 | Rejected |
| Cable moved, spread 0.004 with valid repeat data | Within limits |
| 15 MHz shift at 2 GHz plus 1 MHz instrument bound and two 2.5 MHz half-bins | 21 MHz exceeds 20 MHz |
| 50 MHz frequency step near 2 GHz | Numerical claim withheld |
| Overlapping intervals with both mesh checks passing | No ranking |
| Complex change 0.0200 then 0.0201 with zero shift | Accept at the limit, withhold above it |

## Reproduction and verification

Base `0f631677adbfebdc20fe8ff72b2fc108ed96bef1`. Build the Release
`kr_tests` target with `KR_WERROR=ON`. Run the following from the directory
that contains the test executable. Use a fresh process for each pass.

```sh
./kr_tests '[rf_record]' > pass1.txt && ./kr_tests '[rf_record]' > pass2.txt
grep '^{"delay_s"' pass1.txt > first.json
grep '^{"delay_s"' pass2.txt > second.json
test -s first.json && cmp first.json second.json && sha256sum first.json
```

Compare the single JSON line, including one LF and excluding the Catch2
seed and summary. Normalize CRLF to LF on Windows. Compare that hash with
`record_sha256` for the same build. Two fresh processes per build gave
identical records, each from 24 port solves and the open-line fit.
Across builds all dip frequencies, shifts and decisions agreed. The largest
difference in last-refinement complex error was 3.89e-16.

- Linux ub-2, GCC 15.2 Release, -O3 -Werror and floating point contraction
  off. The focused RF and CPU tests plus the record passed 653 assertions
  in 17 cases. The second record passed all 15 assertions. The separate
  golden run with RF and CPU tests passed 670 assertions in 18 cases. It
  used GCC test objects with a Clang-built router archive. The link map
  excluded every object with different source. The full Linux build was
  stopped after the required field objects built.
- Windows MSVC 19.52 Release. The full test target built. Both changed
  translation units also compiled with /W4 /WX. All nine FDTD tags and
  golden passed 5,951 assertions in 67 cases. The literal [fdtd] tag has
  no cases. Select the individual tags shown by `kr_tests --list-tags`.
- Clang 21 coverage with the RF unit tests and record reached 194/194
  changed executable lines against the base, including 29 source, one
  header and 164 test lines. Clang-tidy 21 passed both translation units
  with the project checks and warnings as errors.
- Python 3.13 passed 47 brief tests and 15 reproducible release tests,
  including live router packaging. The source version and local path
  checks passed. All changed files use LF. Test names use ASCII.
