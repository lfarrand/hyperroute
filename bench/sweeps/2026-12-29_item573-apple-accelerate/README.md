# Item 573. Apple sparse LU on the M5 Max, 2026-12-29

Keep Accelerate experimental. Use the portable result for all decisions.
All 416 comparisons passed the numerical checks. A comparison of the FP64 bytes
gave a different result. Only 24 of 416 complete output vectors were identical
between the solvers. The default thread setting also changed some Accelerate
results between processes. No speed claim is made. Decision 48 does not cover
a CPU speed claim.

## Test conditions

- The code was `8bbcdc5ed5c1d8bc581140fcf2fe127db84f412f`, based on
  `2aabd609fec1310cdcc5c96ef9829025c93110ea`.
- The MacBook Pro was a Mac17,6 with an Apple M5 Max, 6 Super cores, 12 Performance
  cores, no Efficiency cores and 128 GiB. It ran macOS 27.3 (26C62). The build
  used Apple Clang 21.0.0 (clang-2100.5.3.3), the Command Line Tools macOS 27.3
  SDK, arm64, Release, `-O3 -ffp-contract=off` and warnings as errors.
  Xcode 27.3 (27C47) was installed.
- Each launch ran on AC power in automatic mode under `caffeinate -dims`.
  KiCad Python ran the environment check before and after each launch. All 20
  checks showed an exclusive slot and nominal thermal state. Maximum drift was
  2 microseconds. The KiCad CLI and pcbnew were 10.0.9. No board export or
  router run was necessary.
- For each thread setting, discard one warm-up process. Run four new processes
  with portable first, Accelerate first, portable first and Accelerate first.
  Set `VECLIB_MAXIMUM_THREADS=1` in the first group of child processes. Remove
  the variable in the second group. The library selects the default thread count.
  The simulator does not set the variable.
- Use `SparseFactorizationLUTPP` with partial pivot threshold 0.01 and zero
  tolerance `1e-4 * epsilon(double)`. Compare automatic order, AMD, METIS and
  MT-METIS. On the 1 and 0.1 milliohm circuits, compare standard scaling,
  Hungarian scaling and Hungarian scaling with ordering. The last option
  includes a new symbolic analysis for every change of coefficients.
  The portable solver selects the largest pivot and checks a threshold of 0.1
  on a refactor.

## Numerical results

Each process checked 34 circuit cases and 18 matrix cases. Each circuit used
the same stamps and sample grid for both solvers, including the short last
step. Each solver calculated its own transient history. The test forced sparse
LU for the small circuits. The normal simulator still uses dense LU for them.

- The largest scaled residual was 8.103e-8 for Accelerate and 1.250e-7 for
  portable LU. The limit is 1. Each solver checked the original equations.
  The checks include complex batches, separate solves, the ordinary transpose
  for noise, controlled sources, coupled coils and changes of pattern.
- The largest transient error across the probes was 6.362e-11 V RMS and
  8.688e-11 V peak, rounded up. Both occurred on the 1,205-row extracted
  circuit with 2,001 samples per probe. The limits are 0.001 V RMS and 0.005 V
  peak. Both solvers passed the final voltage and crosstalk checks.
- The largest absolute circuit sample difference was 1.286e-9 V on the
  4,096-section AC ladder. Of 43,224 circuit probe samples, 2,943 matched
  bit for bit. The cutoff, DC sweep, bias, gain, phase margin and noise
  assertions passed. No verdict changed.
- Portable output bytes agreed in all eight processes. Accelerate output bytes
  agreed in all four single-thread processes. With the default thread setting,
  7 of 52 cases varied between processes. They were the 1,024- and 4,096-section
  ladders with automatic order and MT-METIS, the extracted circuit, the
  independent recurrence case and the coupled transient with METIS and
  standard scaling. Of 208 default-thread results, 25 differed from the
  single-thread output and 19 differed from the first default run.
- Failure tests forced missing support, a pre-26 runtime, allocation failure,
  failed factors, short and long results, corrupt columns, nonfinite values,
  excessive residuals and a waveform mismatch. The comparison discarded the
  trial and returned the complete portable result. A singular matrix with two
  populated columns preserved the portable sample and row diagnostic.

## Measurements

The table gives median milliseconds for the complete sample loop with automatic
order and standard scaling. It includes assembly, right sides, factors, solves,
residuals and probe collection. It excludes parsing, extraction, grid creation,
metrics and report generation. These are diagnostic measurements. The ranges
for the single-thread cutoff and noise comparisons overlap. Both differences
are unresolved.

| Circuit | Rows | Portable, 1 | Accelerate, 1 | Portable, default | Accelerate, default |
|---|---:|---:|---:|---:|---:|
| 64 sections | 67 | 0.0546 | 0.0802 | 0.0571 | 0.1363 |
| 1,024 sections | 1,027 | 0.7354 | 1.3906 | 0.7359 | 11.9636 |
| 4,096 sections | 4,099 | 2.9514 | 5.6676 | 2.9448 | 15.9864 |
| Coupled PEX | 1,205 | 52.2431 | 97.8472 | 52.3175 | 150.5990 |

Peak process RSS was 48,431,104 bytes. RSS is the high-water mark of the
test process up to that case. It includes both solvers. The largest reported
minimum factor size was 1,008,256 bytes. The largest workspace was 3,264,544
bytes. For complex factors the SDK requires twice the real storage. Accelerate
does not supply the fill count.

- [All runs](runs.csv) gives the phase times in seconds, storage in bytes,
  residuals, exact counts and SHA-256 hashes. Each hash covers little-endian
  FP64 real and imaginary parts, in probe then sample order for circuits and
  solution order for matrices. A real value has a zero imaginary part. The
  two repeat columns compare Accelerate with its first single-thread result
  and its first result in the same thread group. The `first` column identifies the
  first solver. The matrix harness always runs Accelerate first. The circuit
  harness alternates the order.
- [Ranges](ranges.csv) gives the minimum, median, maximum and
  `(max - min) / median` for each phase and circuit loop. An unused phase has
  zero time and no spread. The combined phase includes both symbolic and
  numeric work. The separate phases are zero for this option.
- [Environment](environment.txt) records the checks and clock drift.
  [The sweep script](sweep.py) compares full bytes before it writes the hashes.

## Repeat the checks

Run from the repository root. Set `B` to an out-of-tree build directory and
`K` to the Python executable in KiCad.

```sh
cmake -S . -B "$B" -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON -DKR_SPICE_ACCELERATE=ON
cmake --build "$B" -j 8
"$B/tests/kr_tests" '[spice_sim],[sparse_lu],[sparse_lu_accelerate],[spice_gpu],[sparse_sweep],[pex_extract],[golden]'
KR_TEST_NGSPICE=1 "$B/tests/kr_tests" '[sparse_lu],[spice_sim]~[item479]'
ctest --test-dir "$B" -R '^(accelerate_repeat|python_briefs|python_tools|python_bench_repeat|python_paired_bench|python_em3d_validation|python_hig_a11y)$' --output-on-failure
caffeinate -dims "$K" bench/sweeps/2026-12-29_item573-apple-accelerate/sweep.py "$B/tests/kr_tests"
```

The 60 Catch2 cases passed 7,612 assertions. All seven CTest checks passed.
A separate build of the solver and tests without the framework passed 34 cases
and 1,166 assertions. Its only linked libraries were libc++ and libSystem.
The live independent check with ngspice 47 passed 23 cases and 1,077 assertions,
including the large PEX comparison. A wider live run found one failure in the
optional item 479 S-parameter test. The same test with the base simulator and
base test source also failed because ngspice 47 did not supply `v(S_1_1)`.
