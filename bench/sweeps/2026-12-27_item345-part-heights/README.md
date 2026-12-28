# Item 345. Height data on the eight demo boards

27 December 2026. The input check gave a height for **541 of 728 parts (74.31%)**.
The rule uses the sum of the parts on all eight boards. The share exceeds 50%.
Keep the model input. For `multichannel_mixer`, supply the missing data in the plan.

| Demo | Known | All | Known share |
| --- | ---: | ---: | ---: |
| coldfire | 153 | 160 | 95.63% |
| complex_hierarchy | 68 | 68 | 100.00% |
| ecc83-pp | 10 | 15 | 66.67% |
| interf_u | 21 | 25 | 84.00% |
| multichannel_mixer | 0 | 114 | 0.00% |
| pic_programmer | 54 | 63 | 85.71% |
| StickHub | 69 | 94 | 73.40% |
| video | 166 | 189 | 87.83% |

## Method

The base was `1d68ffd956631878aec12c5b4746ab51e510a305`. The input check used
KiCad 10.0.9, its Ubuntu demo boards and 3D library, and Open CASCADE 7.6.3 in WSL.
The check used `pcbnew` to count every footprint, including those without a model.
No height came from a field. The check gave no part data. It read the 81 distinct
STEP files with the C++ function in `src/step_height.cpp`. All 81 gave a positive upper Z.
For a library name with the suffix `.wrl`, the check used the installed `.step` file
with the same base name. It omitted hidden models. If a visible model was missing
or had a tilt about X or Y, the part had an unknown height. The greatest upper Z
after scale and offset gave the height above the board.

All 68 parts on `complex_hierarchy` are on the front within the test area from
(−500, −500) to (500, 500) mm. The input check found 26 heights above 5.08 mm.
These are measurements of model data. The separate CLI test must reproduce the counts.
This check does not establish that an assembly fits a case.

## Repeat the CLI test

Build with `-DKR_STEP_HEIGHTS=ON`. Set `KICAD10_3DMODEL_DIR` to
`/usr/share/kicad/3dmodels`. From this directory, run
`python3 check.py /path/to/hyperroute /usr/share/kicad/demos`.
The test checks the count for each board and the result for each part in the front area.
