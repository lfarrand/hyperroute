# Item 146. Targeted mutations and hardened tests

Run on 29 December 2026 at `0f631677adbfebdc20fe8ff72b2fc108ed96bef1`.
The assigned folder uses 28 December. The host was `ub-5`, **in use**.
The times are elapsed check times. They do not measure router speed.

| Run | Defined | Tested | Killed | Survived | Kill rate | Seconds |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Original entry point | 9 | 0 | n/a | n/a | Unscored | 0.976 |
| Repaired runner, incremental build | 9 | 9 | 9 | 0 | 100% | 80.725 |

The original run stopped during CMake configuration. No mutant reached a test.
The repaired runner checked all six unchanged Catch2 cases before it changed one expression at a time.
No mutant needed a new C++ test or an equivalence exception.

## Findings and corrections

1. The temporary source tree omitted `cmake/build_commit.cmake`. CMake also needs the fuzz sources,
   `tools/pin_permutation.cpp` and the troubleshooting pages. Copy those directories.
   The isolated configuration now generates both headers. Ninja resolves the `kr_tests` target.
2. With the full source tree, the original reporter stopped after 0.827 s.
   The scalar via test now names its section `reference`. Require that section for the baseline
   and use it for the scalar mutant. Reject a missing reference or a change in sections.
3. GCC stopped the first hardened mutation attempt after four kills in 98.980 s.
   Mutant 5 left `tol` unused. Discard the parameter explicitly to remove its effect on the comparison.
   A regression test compiles all three verifier expressions with warnings as errors when G++ is available.
   The incomplete run has no score.
4. The workflow has the correct command, Ninja setup and triggers. No workflow edit or new suppression was necessary.

## Mutants

| ID | Change | Test that killed it |
| --- | --- | --- |
| 1 | Subtract the projection from the segment start | Point and segment distances |
| 2 | Accept either orientation change at an intersection | Segment intersection in all eight orders |
| 3 | Set polygon containment on each crossing | Polygon containment |
| 4 | Reverse the clearance comparison | Routed copper and pad margins |
| 5 | Remove the clearance tolerance | Routed copper and pad margins |
| 6 | Remove the zero-gap guard | Touching copper at zero clearance |
| 7 | Exclude the exact squared limit in the scalar scan | Via distance limit, reference |
| 8 | Reduce the AVX2 squared limit by one | Via distance limit, AVX2 |
| 9 | Reduce the AVX-512 squared limit by one | Via distance limit, AVX-512 |

[results.json](results.json) contains the exact replacements, test names and source hashes.
The full `tests/mutation.py` function `measure()` used the isolated hardened build with two jobs per rebuild.
The temporary copy and CMake configuration were checked separately. The time excludes the initial build.
All five source SHA-256 values matched after restoration. All six cases passed again after a rebuild.

## Verification

- GCC 15.2.0, Catch2 3.7.1, Ninja, six jobs, Release, `KR_WERROR=ON` and
  `-D_GLIBCXX_ASSERTIONS`. The build used `-O3 -Werror` and took 3,471.810 s.
- CTest with `-E '^python_'` took 633.46 s. Of 3,813 tests, 3,801 Catch2 cases and
  the browser test passed. Eleven opt-in cases skipped. No libstdc++ assertion failed.
- Reran the same 11 cases with KiCad 10.0.9 and a temporary copy of ngspice 45.2.
  Seven initially failed because the package used system paths for its code models.
  After the private configuration pointed to the extracted models, all 11 passed in 2.18 s.
  All 3,812 Catch2 cases passed across the two successful runs.
- Clang-tidy 18.1.8 could not parse the host's default GCC 16 headers.
  With GCC 14 headers it reported no project diagnostics in the three test files.
  Its standard filter excluded 124 warnings from non-user code. No C++ test file changed,
  so the MSVC `/W4 /WX` check did not apply.
- All 13 reporter tests passed. Coverage.py measured 79 of 80 statements and 27 of 28 branches
  in `tests/mutation.py` (98.15% combined). All 47 brief tests passed.
- The live package check rejected the archive build's unknown commit. After setting
  `KR_BUILD_COMMIT` to the base SHA, all 15 reproducible release tests passed.
  The local path, source version, LF and diff checks passed.

## Open CI work

After merge, run **Code quality** on `main` by manual dispatch or use the scheduled run.
Record its link, result and duration. Pushes skip mutation. The CodeQL report reviews and
the earlier clang-tidy job review remain separate work. This local run does not close item 146.
