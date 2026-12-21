# Item 156. Check heat balance and independent edits offline

This check uses the saved copper of the public KiCad 10.0.9 multichannel_mixer
demo and the public item 163 test board. All temperatures are simulated.
There are no measured currents or hardware results. The test does not run the
placement and routing loop. The [gate replay](../2026-12-20_item156-verify/README.md)
includes the loop and the power fixture with known currents.

## Inputs

- The mixer has 114 footprints, 576 track segments and 29 vias. The
  `missing` classifier found no movable parts and no locked parts off the
  board. The field reader found no declared operating loads. Current inference
  gave no positive part power. With no loads or pad currents, the paths and
  the part list for the copper weight edit were empty.
- To exercise both tables, the test assigns **synthetic** loads to the same
  mixer copper. IC1 has 0.125 W, IC5 has 0 W and R1 has 0.0625 W. These
  values are test inputs. They do not describe the operation of the mixer.
- For the item 163 fixture, the test calls its field reader and resolver.
  R1, R3, R6 and R7 supply 0.5, 1.25, 0.375 and 0.125 W. R2 has an explicit
  0 W field. R4 has no operating field. R5 has a 2 W declaration and is
  marked do not populate (DNP). The test keeps all pad copper. It passes
  only the five fitted parts with declared loads to the item 156 solver.
  This tests the interface with explicit sources. It does not test a merged
  version of the two branches.

Each source uses the bounding box of its pads on the footprint side. The
model uses the rectangular bounds of the board outline, with no pad currents.
The requested grid spacing is 2500 µm for the mixer and 500 µm for the
fixture. The grids test the report arithmetic. Do not use these results to
select components or to assess the safety of a board.

## Results

| Input | Grid per layer | Input power | Output power | Largest absolute error in a part's path sum | Part and edit pairs |
|---|---|---:|---:|---:|---:|
| Mixer with synthetic loads | 44 × 44 | 0.1875 W | 0.187500000000076 W | 4.33 × 10⁻¹⁴ W or less | 18 |
| Item 163 fixture | 80 × 20 | 2.25 W | 2.250000000000393 W | 2.56 × 10⁻¹² W or less | 30 |

[Full tables](tables.json) give the paths in watts and the changes in mean
and peak rise in °C. The fresh output powers follow the scenario order.
The test adds one centred via (300 µm drill, 600 µm diameter), fills the
front layer, sets the front copper to 70 µm, switches off the first load,
sets the zero probe to 0.025 W, then repeats the original first load.
Each edit starts from the original board. The first load is IC1 or R1.
The zero probe is IC5 or R2.

- For each part, the path sum agreed with its input within 10⁻¹² W plus
  10⁻¹⁰ times its power. All five paths of each zero probe were zero.
  Each base and fresh solve balanced within 10⁻¹² W plus 10⁻⁶ times the input.
- All 48 mean and peak pairs matched direct subtraction from separate
  solves of manually modified copies. The identity edit gave zero change.
  Reversing the edit order gave the same tables after restoring row order.
- The base report JSON without the analysis and all cell temperatures
  stayed identical. This also held after an invalid edit. An edit for R4
  or R5 after a valid edit gave an unknown reference error and no partial
  table.

## Repeat the check

Use [balance.cpp](balance.cpp) with the headers and existing Release
`libkr_core.a` from `1c374e345dd963c480c78bb7b219d7e48dffda86`.
In a separate directory, add only `include/kr/operating_power.hpp`,
`src/operating_power.cpp` and `tests/fixtures/operating-power.kicad_pcb`
from `3c9e1c159015a454548c106e519c7cea9f802c7a`. Keep the paths shown.
The run used native Windows and MinGW GCC 16.2.0. The installed KiCad CLI
and Python module both reported 10.0.9.

```powershell
g++ -std=c++20 -ffp-contract=off -Wall -Wextra -Wpedantic -Iinclude balance.cpp src/operating_power.cpp libkr_core.a -o verify.exe
if ($LASTEXITCODE -ne 0) { throw "Compile failed" }
$mixer = 'C:/Program Files/KiCad/10.0/share/kicad/demos/multichannel/multichannel_mixer.kicad_pcb'
.\verify.exe $mixer tests/fixtures/operating-power.kicad_pcb
if ($LASTEXITCODE -ne 0) { throw "Check failed" }
```

The program writes JSON to standard output. Compare the parsed values.
The stored copy uses indentation. The SHA-256 values for the input files are

- Mixer `6e89432d585d6870372c721c0babab2926815e4226de88a2b5d582bb75952854`
- Fixture `93f19047e6efa060b0d35c3c520f9f85245347042bdbcb94fc0443b4df845832`
