# Item 262 — joint pin and escape selection, 29 December 2026

**Close the item on the synthetic fixture.** Both methods escaped all 16 pins.
Joint selection saved 4,000 µm of wire but gained no escapes. The plan requires
a strict gain in escapes to propose a real-board trial.

| Method | Escapes | Wire (µm) | Vias | A* expansions | Solver decisions | Clearance violations | Connected nets |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Assignment then escape | 16/16 | 48,000 | 0 | 0 | 14 | 0 | 16 |
| Joint | 16/16 | 44,000 | 0 | 0 | 4,079 | 0 | 16 |

[results.json](results.json) records the assignments, solver work, certification
and session fingerprints. Each destination list gives the U1 pad assigned to
each fixed J1 exit in order A1–A4, B1–B4, C1–C4, D1–D4.

## Fixture and optimum

The [fixture](../../../tools/joint_pin_escape.hpp) declares one group of 16
interchangeable U1 pads in an item 256 swap contract. On a 14 mm square board
the array has x and y coordinates 4, 6, 8 and 10 mm in the native board frame.
J1 has four fixed exits at (4, 2), (6, 2), (7, 2) and (8, 2) mm, then three
clockwise quarter-turns of these points about (7, 7) mm. All pads are 800 µm
circles. Tracks are 250 µm wide on F.Cu with 200 µm clearance, plus the normal
10 µm static and 1 µm routed margins.

An optimal assignment sends A1, A2, B2 and A3 of U1 to the four top exits,
then rotates this pattern around the board. The three outer tracks go straight
for 2 mm each. B2 runs 1 mm to the right and then 4 mm up the gap. This gives
16 escapes and 44 mm of wire. For a full rectilinear escape, each of the 12
outer pins needs at least 2 mm outward and each inner pin at least 4 mm.
The four exits halfway between columns or rows need at least another 1 mm
each across the pitch. Thus 44 mm is a lower bound, also returned by minimum
Manhattan matching. All segment lengths are integral micrometres.

## Equal work limits

Both methods share the same 256 pin–exit pairs. The generator tries both bend
orders and doglegs through the neighbouring half-pitch gaps in either axis,
keeping distinct paths. Integer segment-to-circle checks against all other pads leave
340 of 1,360 paths. Candidate generation is exhaustive within this family.
Neither method calls A*. The item 82 solver caps each run at 100,000 decisions
and 200,000 conflict edges, with a partial solution allowed if full routing
is infeasible. It maximizes escaped nets, then minimizes vias and wire length.

- Two-stage locks the deterministic minimum Manhattan matching before routing.
  Its 38 remaining paths have six conflict edges. Two inner pins need detours
  around outer pads, adding 2 mm each to the matching bound.
- Joint leaves all 340 paths available, with 14,012 conflict edges. Two paths
  using the same pin share its centre and conflict. Each chosen path therefore
  selects both its pin and its copper.

Both solves proved optimal in their respective windows. The study applies the
verified permutation to the native board and certifies the chosen copper on
that board. The [tests](../../../tests/test_joint_pin_escape.cpp) check every
pair of candidates on distinct nets against exact integer intersections.
Disjoint rectilinear paths on this 1 mm lattice clear the 451 µm centreline
requirement. The tests also run `verify_routes()`, check `copper_connected()`
on every net and recount wire length. This is a bounded synthetic experiment.
It makes no timing, external DRC or real-board claim.

## Reproduce

The run used Apple Clang 17.0.0 on macOS arm64 (M1 Max) with base commit
`2aabd609fec1310cdcc5c96ef9829025c93110ea`. Run from the repository root.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON -DCMAKE_COMPILE_WARNING_AS_ERROR=ON
cmake --build build --target kr_joint_pin_escape kr_tests --parallel 8
record=bench/sweeps/2026-12-29_item262-joint-pin-escape/results.json
for threads in 1 4 8 1 4 8; do
    build/kr_joint_pin_escape "$threads" > build/item262.json && cmp "$record" build/item262.json || exit 1
done
build/tests/kr_tests '[item262],[golden]'
```

Each worker generates independent rows. The solver reads them in fixed net
order. Both runs at each thread count gave identical JSON and byte-identical
SES output per method, including pin moves. The test compares the complete
sessions directly and checks the filed hashes across builds after removing
only the host version value. Default routing has no call to this study.
