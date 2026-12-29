# Item 636. Sparse LU selection on complete jobs, 2026-12-29

Keep the portable solver as the default and the reference. The structural
rule rejected the independent ladder and admitted the independent mesh.
The optional solver passed the residual and transient checks on the mesh.
No portable sample, JSON report or HTML report changed on either circuit.

## Reproduce the experiment

Use the item 636 changes on top of items 573 and 635. Configure a Release
build with `KR_WERROR=ON` and `KR_SPICE_ACCELERATE=ON`. Build `kr_tests`.
Run `VECLIB_MAXIMUM_THREADS=1 build/tests/kr_tests '[item636]'`.
Keep the lines that start with `SPARSE_JOB ` and remove that prefix to
produce [jobs.jsonl](jobs.jsonl). Each line has a deterministic `record`
and separate `local` observations. The test generates all inputs in memory.
It forces sparse LU for the small controls.

For a repeat check, run `ctest --test-dir build -R '^accelerate_repeat$'`.
The test compares the records from two single-thread runs and two runs
with the default thread setting. On this Mac all 20 records also matched
with a thread limit of four. With `KR_SPICE_ACCELERATE=OFF` the same
structural checks ran. A trial that passed them reported `unavailable`.
The portable build omits the internal LU clocks.

## Decisions

Each family runs four fixed policies. The portable reference makes no
trial. The fixed candidate skips all three thresholds. The dimension rule
requires at least 128 rows. The structure rule also requires at least one
planned reuse and at least two estimated factor entries per input entry.
These settings stayed fixed across the two groups. The estimate counts
stored values. Actual fill counts additional entries in the portable
factors. The optional backend does not report actual fill.

| Group | Synthetic circuit | Rows | Nonzeros | Planned reuse | Estimated entries | Actual fill | Structure decision |
| --- | --- | ---: | ---: | ---: | ---: | ---: | --- |
| Development | Comment lines and resistor | 3 | 6 | 0 | Skipped | 0 | Small |
| Development | Parallel resistors, AC sweep | 2 | 3 | 0 | Skipped | 1 | Small |
| Development | Common hub, DC sweep | 162 | 642 | 10 | 804 | 1 | Low fill |
| Test | Ladder, DC sweep | 1,101 | 4,399 | 10 | 5,499 | 0 | Low fill |
| Test | Mesh, transient | 1,157 | 6,801 | 23 | 79,831 | 48,994 | Trial |

The development hub exposed a large overestimate. Visiting the hub first
gave 26,242 entries. Deferring wide columns reduced that estimate to 804.
The ladder and mesh use different connections from the development circuits.
The rule uses only the current pattern and the requested grid. The tests
also cover a single DC point, a short final step, a change of pattern,
missing reuse data, storage limits, an unresolved event window and a
singular system.

## Local observations

MacBook Pro M5 Max, 18 cores, macOS 27.3 (26C62), Apple Clang 21.0.0,
arm64, Release, `-O3 -ffp-contract=off`. The Mac was **in use**.
The times are local diagnostics only. There is no speed claim.

`local.seconds.checked_total` starts before parsing and includes setup,
matrix assembly, all structural probes, factorization, solves, residual
checks, measurements, JSON and HTML output and the full portable job.
A rejected trial still pays for all work before rejection. A completed
trial also pays for comparison with the reference. The sample loop time
outside the measured solver phases includes excitation, packing and probe
collection. The largest reference phase was parsing on the comment input,
assembly on the parallel resistors and LU on the mesh.

The minimum storage sizes reported by the local library varied with the
thread setting. Keep these separate from the symbolic estimate. A local
storage refusal stops a trial before numeric factorization. The minimum
sizes do not measure peak memory.
