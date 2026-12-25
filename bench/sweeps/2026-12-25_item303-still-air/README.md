# Item 303. Junction temperature rise in still air

25 December 2026. The 10% limit remains open. The test uses the temperature rise above
ambient at each junction. It does not use the absolute temperature or an average across a board.
Subtract the measured temperature from the prediction. Divide this difference by the measured
rise to get the relative error. A negative value means that the prediction is too low.

## Check of the inputs

The primary source is [Eveloy, Dublin City University, 2003](https://doras.dcu.ie/17432/1/valerie_c._eveloy_20120702111458.pdf).
Use the page numbers on the printed pages. [JEDEC](https://www.jedec.org/standards-documents/docs/jesd-51-3)
gives the scope of JESD51-3. The full standard was not available for this check.
The numerical tolerances below come from the JESD51-3 summary in
[Renesas, Thermal Characterization of Packaged Semiconductor Devices](https://www.renesas.com/en/document/whp/thermal-characterization-packaged-semiconductor-devices).

### SO-8

- Figure 3.50 (p. 85) gives a 114.3 × 76.2 mm board with a 1.6 mm substrate and
  70 µm signal copper. The 1s0p fixture has these dimensions. The 1 µm bottom layer
  has no copper features. The 2s2p control adds two continuous 35 µm planes.
- Renesas gives a 3 × 4.5 inch board for this package size, a nominal board thickness
  of 1.57 mm, 70 µm copper ±20%, a minimum fan-out of 25 mm and a trace width of
  0.254 mm ±10%. The eight top tracks in each fixture are 0.25 mm wide. Each extends
  25 mm in X from a pad centre. The width is in the specified range.
- The track area estimate is 50.72 mm² on each board. The eight pads add 7.20 mm²
  before overlap. All track areas here are sums of width times centreline length.
  They exclude round ends and do not subtract overlap. They are not copper union areas.
  Figure 3.50 shows a connector and fan-out. It does not give enough dimensions to
  check the total area or each route. The two fixtures use the same simplified fan-out.
- Section 3.5.1 and Table 3.19 (pp. 83 to 86) give a 0.02832 m³ still-air box,
  a coating emissivity of 0.92, 0.5 W and 20 °C ambient. The fixtures use the
  horizontal position with the package on top, as described by Renesas.
  The solver uses one convection and radiation coefficient per face. It does not
  solve for the air in the box.
- Table 4.7 (p. 113) gives a network with several heat paths. Both fixtures use
  the same two resistances from [item 155](../../../tests/fixtures/thermal_validation/PROVENANCE.json).
  Table 5.5 (p. 169) gives errors of −6.7 K and +5.5 K for the detailed model in still air.
  These are predictions from a different model. They do not replace the measurements.

### PQFP-160

The failing case is the populated Stage 3 board in Table 3.4 (p. 47).
Use the single powered package at H in Table 3.2 (p. 46) as a control.
These are vertical boards with 3 W per active package. JESD51-3 does not specify their layout.

- Section 3.3.2 (p. 35) gives 233 × 160 mm. Figure 3.8 (p. 36) gives 233 × 178 mm.
  Both fixtures use the figure. Both use a 1.6 mm substrate, 35 µm copper on both
  faces and no internal planes.
- Figure 3.8 shows four groups of 42 tracks, six plated connections per device and
  signal lines to connectors on the back. The fixtures use six vias and four solid
  pad strips per package. Each face has 16 tracks per package, each 1.2 mm wide.
  The Stage 1 strips are 14 mm long (268.8 mm² per face). Stage 3 uses 6 mm
  (1728 mm² per face for 15 packages). These are equivalent strips. Neither
  their width nor their area is a measured value. The back does not reproduce
  the signal lines to the connectors. Figures 4.12 and 4.13 (pp. 120 to 121)
  use local copper fractions for the SO-8 and PQFP boards. The fractions do not
  specify the shape of each trace.
- The array has three package designs (p. 37). The fixture uses the same two
  resistances at all 15 positions. The solver uses the Churchill and Chu correlation
  for a vertical plate. All packages on one face see the same film coefficient.
  Eveloy discusses local air movement and interaction between packages on pp. 182 to 183.

## Measured rise and error

| Board and probe | Measured rise (K) | Predicted rise (K) | Error (K) | Error as % of rise |
|---|---:|---:|---:|---:|
| SO-8 1s0p U1 | 104.30 | 86.58 | −17.72 | −16.99% |
| SO-8 2s2p U1 | 64.90 | 54.24 | −10.66 | −16.42% |
| Stage 1 H | 66.00 | 72.35 | +6.35 | +9.61% |
| Stage 3 L | 65.10 | 80.39 | +15.29 | +23.49% |
| Stage 3 M | 63.50 | 80.13 | +16.63 | +26.19% |
| Stage 3 N | 63.90 | 80.39 | +16.49 | +25.81% |
| Stage 3 O | 63.50 | 76.41 | +12.91 | +20.33% |

The other 11 Stage 3 junctions are within 10%. See [all probe results](results.csv).
Only the four measurement boards contribute to this count. The six JEDEC data-sheet comparisons
are separate controls. Their values come from simulations. The run excludes the calibration board.

## Changes to one input at a time

Each run starts with the original fixture. Only the reference run uses the published
test conditions for the score. The other runs show sensitivity. They cannot qualify a board.

- `length_90` shortens all tracks by 10% from their free ends. This reduces the track
  area estimate by 10% at constant width. The shorter SO-8 tracks are below the minimum fan-out.
- The three width runs multiply all track widths by 0.2286/0.25, 0.254/0.25 and 0.2794/0.25.
  These give the low, nominal and high SO-8 widths in mm. The same ratios on the PQFP
  strips are diagnostic only. A width change also changes copper area.
- `foil_80` and `foil_120` change only the top copper thickness to 80% and 120% of its
  original value. `dielectric` multiplies the thickness of each dielectric ply by 1.57/1.60.
  This checks sensitivity to thickness. Board thickness and dielectric thickness can differ.
- `shorter_board` changes the Y dimension by a factor of 160/178 about the centre.
  This gives the other PQFP dimension in the text. It also changes the length that
  the convection calculation uses. The shorter SO-8 board is a sensitivity test only.
- `orientation` changes the convection model from horizontal with the top face up
  to vertical, or from vertical to horizontal with the top face up. The emissivity
  stays at 0.92. This does not test a local air flow model.
- `no_case_path` removes the junction-to-case branch. All package power must then
  go to the board. This is a diagnostic extreme. It is not a proposed package model.
- `half_cell` halves the requested cell size. The copper and package geometry stays
  fixed. The solver samples copper on a 4 × 4 pattern in each cell. The grid can change
  the copper fraction and the cells that attach to each pad.

The table gives signed errors in K. The last column lists all Stage 3 probes outside
the limit. M is the probe with the largest absolute error in the original array.

| Input | SO-8 1s0p U1 | SO-8 2s2p U1 | Stage 1 H | Stage 3 M | Outside 10% in Stage 3 |
|---|---:|---:|---:|---:|---|
| `reference` | -17.722 | -10.658 | +6.346 | +16.631 | L M N O |
| `length_90` | -17.673 | -10.657 | +6.982 | +16.671 | L M N O |
| `width_low` | -16.389 | -10.341 | +8.956 | +16.814 | L M N O |
| `width_nominal` | -17.748 | -10.659 | +6.346 | +16.631 | L M N O |
| `width_high` | -19.276 | -11.053 | +5.975 | +16.586 | L M N O |
| `foil_80` | -14.556 | -9.827 | +7.732 | +16.977 | L M N O |
| `foil_120` | -20.340 | -11.347 | +5.208 | +16.355 | L M N O |
| `dielectric` | -17.459 | -10.759 | +6.500 | +16.739 | L M N O |
| `shorter_board` | -18.511 | -10.555 | +5.718 | +15.275 | L M N O |
| `orientation` | -16.834 | -10.389 | +4.326 | +14.210 | L M N O |
| `no_case_path` | -14.855 | -9.532 | +19.077 | +38.601 | A B C D E F G H I J K L M N O |
| `half_cell` | -16.869 | -9.622 | +7.338 | +18.068 | L M N O |

## Findings and limits

All 54 solves converged. The largest relative heat imbalance was below 7 × 10⁻¹².
The 24 reference errors agree with the [item 155 record](../2026-12-20_item155-thermal-validation/results.json)
to 0.00005 K. This includes the six data-sheet controls. No parameter was fitted.

- SO-8 1s0p needs a rise of at least 93.87 K. Reducing the top foil thickness to
  56 µm gives 89.74 K. Removing the case branch gives 89.44 K. The nominal track
  width changes the prediction by less than 0.03 K. None of the individual changes
  brings either SO-8 board within 10%. One grid refinement does not establish convergence
  with grid size.
- The PQFP-160 error at M must be at most 6.35 K in magnitude. The alternative board
  height reduces the error by 1.36 K. Changing the orientation reduces it by 2.42 K
  but contradicts the test position. A finer grid increases it by 1.44 K and also
  takes the single package at H outside its 6.60 K limit.
- At Stage 3, C and M both use package design III. The measurements at C and M are
  87.9 °C and 76.7 °C. Both predictions are 93.33 °C. Reflection about Y = 89 mm
  maps the fixture tracks, vias and heat sources onto each other. The uniform film
  gives no difference between the top and bottom rows at corresponding positions
  to the precision of the CSV file. This holds in every trial. The actual board
  has signal lines to the base and rising air. These data cannot separate their effects.
- At Stage 1 the measured drop from the junction to the case at H is 5.3 K
  with a thermistor and 5.7 K with infrared measurement (Table 3.2).
  Even if all 3 W went to the case, the 0.5 K/W branch could give only 1.5 K.
  The lumped case node cannot reproduce both readings if it represents the measured
  surface point. A small junction error alone does not validate this heat path.

Keep the solver and fixtures unchanged. No reference supports a correction to one
input that resolves both cases. The data also give no physical threshold for a
board refusal. Obtain the actual copper geometry and check the package heat paths
and the cooling at each row before changing the model. Do not use the predictions
to certify compliance with a part temperature limit.

## Repeat the comparison

The run used commit `8df7a18c`, GCC 13.3.0 and CMake 3.28.3 on Ubuntu.
Build `kr_core` in Release mode outside the source tree. Use a fresh output directory.
Run the following commands from the source root. The Python step copies only the four
measurement fixtures and six data-sheet controls. It omits the calibration board.

```sh
out=$(mktemp -d)
cmake -S . -B "$out/build" -DKR_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build "$out/build" --target kr_core -j3
python3 - "$out" <<'PY'
import json
from pathlib import Path
import shutil
import sys

src = Path("tests/fixtures/thermal_validation")
dst = Path(sys.argv[1]) / "fixtures"
manifest = json.loads((src / "PROVENANCE.json").read_text(encoding="utf-8"))
manifest["cases"] = [c for c in manifest["cases"] if not c["calibration_only"]]
for case in manifest["cases"]:
    name = case["board_file"]
    (dst / name).parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src / name, dst / name)
(dst / "PROVENANCE.json").write_text(json.dumps(manifest), encoding="utf-8")
PY
g++ -std=c++20 -O2 -ffp-contract=off -Iinclude -I"$out/build/generated" \
    bench/sweeps/2026-12-25_item303-still-air/sweep.cpp \
    "$out/build/libkr_core.a" -pthread -o "$out/sweep"
"$out/sweep" "$out/fixtures" > "$out/results.csv"
```

The [sweep](sweep.cpp) returns 2 if any measured reference probe exceeds the limit,
1 for a run error and 0 if all measured reference probes are within the limit.
The [regression test](../../../tests/test_thermal_validation.cpp) checks the set of errors
above 10%. A successful regression test does not establish 10% accuracy.
The item 155 limit of 0.25 K on changes to recorded errors stays in effect.
