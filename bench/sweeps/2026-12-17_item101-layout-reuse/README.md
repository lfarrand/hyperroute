# Layout reuse on two synthetic board revisions

The two boards in `tests/fixtures/reuse-*.kicad_pcb` are synthetic.
They do not represent a customer board.
The reference has a 40 mm by 30 mm outline. The target has a 30 mm by 40 mm outline.
J1 and J2 on the target are locked.
The transform maps each point (x, y) in KiCad millimeters to (50 + y, 60 − x).

The target uses R5 in place of R1, changes its footprint and replaces BIAS with VCC.
It removes D1 and adds TP1. C1 keeps its footprint.
The expected coordinates of R5 and C1 are (62.375, 49.875) and (70, 40) mm.
The exact poses of these parts take priority over the placement grid.

## Reference-free control

The base is `9ef908fa`. The implementation is `9e8fefe1`.
The PC was in use. The checks used Windows, Clang 23.1.7 and ordinary pages.
These results give no speed comparison.

The same program called `withhold_movable_coordinates`, `place_board` and the KiCad pose writer
on the target with each library. The staged poses, JSON report and output board match byte for byte.
The staged file gives the reference, X and Y in micrometers, angle in degrees and lock flag.
The placer uses positive Y up. The board file uses positive Y down.

## Tests

The Catch2 filter `[reuse]` checks the board pair, the three variants and the six match tiers.
It also checks repeated keys, new constraints, an oversized test point, output protection and determinism.
The two CLI runs use one and four threads. The placement code is serial.
The reference-free evaluation for item 61 receives no layout reuse options.

The [placement tests](finalbuild.log) passed 990 assertions in 28 cases.
The [coverage report](changedfinal.txt) counts 403 of 413 changed executable lines.
It uses one fresh LLVM profile from these 28 cases with the final test executable.
It excludes earlier counters. One rerun of the control program encountered incompatible counters.
The next run used a separate profile for each process.

The first Python batch included a live KiCad check for the visual report.
That check coincided with the video trial for item 173.
We excluded the batch from qualification. The [log](excluded-python.txt) identifies the tests.

## Offline test run

The [offline C++ tests](offline.log) passed 5,345,246 assertions in 944 cases.
The command was `kr_tests "~[via_spans]" --rng-seed 101`.
The via tests require a separate interval because two cases can start KiCad.

I used [one profile and its test executable](offline.sha256) for the [coverage report](offline-coverage.txt).
The command was `llvm-cov report tests/kr_tests.exe -instr-profile=offcov.profdata src include`.
This executable covered 130,538 of 138,047 executable lines (94.56%).
The result excludes the four lines of the separate command entry point in `src/main.cpp`.
I discarded a report that used both executables with the test profile.
LLVM reported 60 mismatched functions for that combination.
