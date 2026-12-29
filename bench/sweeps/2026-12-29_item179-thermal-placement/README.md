# Item 179 — thermal placement on routed copper

29 December 2026. Base `2aabd609fec1310cdcc5c96ef9829025c93110ea`, with the fixes
in `07d01f339c4989d2d54e1050691a9dfa6b43d998`. All temperatures are simulations.
The [record](results.json) contains the input and output hashes, both scores and ranks
for each placement, every correction and shortfall, and the audits after KiCad refill.

Both rankings cleared the proposed 0.9. All four synthetic power runs passed the
placement, current, connectivity and KiCad checks. **No mixer result was accepted.**
Both missing-part runs connected all 200 connections but retained 34 overlaps between
fixed courtyards. In all seven outputs KiCad 10.0.9 found zero new DRC errors.

## Ranking

| Board | Legal candidates | Sum of squared rank differences | Exact Spearman ρ | Decimal | Largest absolute part error, °C |
| --- | ---: | ---: | ---: | ---: | ---: |
| multichannel_mixer | 20 | 2 | 664/665 | 0.9984962406015038 | 1.9013 |
| Synthetic power | 20 | 6 | 662/665 | 0.9954887218045113 | 1.4040 |

The sampler uses seed 179, one baseline and 19 deterministic perturbations.
It restores the last legal pose even when the last attempt fails the courtyard screen.
The C++ kernel and the full steady-state solver score the same placement before routing.
Both use the board stackup, 50% assumed copper fill on each layer, 2 mm nominal cells
with automatic coarsening, 25 °C ambient and 5 W/(m²·K) on each face.
The score is peak rise across all parts on the mixer and across the two parts with
limits on the power fixture. The kernel receives no residual from the full solve.
Python independently sorts the unrounded scores and checks the exact fraction
`1 − 6 Σd² / (20 × 399)`. Neither series has ties.

The missing mixer has no specified dissipation. Ranking at zero power would give
a constant score. For **ranking only**, make a legal full placement first, fix
everything except the original 19 missing parts and assign each of those 0.1 W
of synthetic heat. The separate missing-part comparison below keeps the original
fixed poses and supplies no heat or current data.

## Closed loop

Each board uses the same input and rules for every row. Designer keeps the input
poses. The non-thermal control starts with weight zero. The thermal default is one.
Each loop has at most four rounds. Temperatures use the routed tracks, vias and pads
before refill. The separate capacity audit uses copper saved by KiCad after refill.
Every final route passed `verify_routes()`. No fixed part moved.

### multichannel_mixer

The input is the KiCad 10.0.9 unrouted demo, with the rules from
`multichannel_mixer.kicad_pro` applied to the router and copied beside each DRC input.
Designer keeps 19 parts off board. Both other rows use missing mode with default
inference and no part cache. No branch has a declared current, so capacity is unknown.
The solver returned ambient (25 °C) with zero heat throughout.

| Placement | Routed | Off board | Vias | Wire, mm | KiCad opens | Connected nets | Hard findings |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Designer | 160/160 | 40 | 30 | 1728.3254 | 40 | 59/79 | 19 |
| Non-thermal | 200/200 | 0 | 43 | 2173.8840 | 0 | 79/79 | 34 |
| Thermal default | 200/200 | 0 | 43 | 2173.8840 | 0 | 79/79 | 34 |

The 40 off-board connections are excluded from the designer denominator.
Both placers moved the same 19 parts. The loop retried placement after rounds
1, 2 and 3 because the placement was illegal. At zero dissipation the two
runs wrote byte-identical boards. None of the 34 reported pairs involved a
moved part. Missing mode cannot correct these fixed overlaps.
The refill audit also counted only one ground spoke at C2 pad 2 and IC4 pad 4
on the placed boards. KiCad did not flag those spokes. See `refill.starved_thermals`.

Before the fix, two tracks ended in the rectangular envelope outside the fully
rounded +12V pad J5.1. KiCad reported two opens despite the router count.
Routing that pad as an oval in the placement loop cleared both. The ordinary
router adapter still uses the same envelopes as the base.

### Synthetic power

The repository has no private power board with independently verified branch
loads. The [fixture](../../../tests/fixtures/item179-power.kicad_pcb) is synthetic.
It has two isolated supply and return pairs, locked J1 and J2, movable R1 and R2,
35 µm copper on both faces and an A_RET zone. The imposed continuous currents are
2 A on A and A_RET and 0.75 A on B and B_RET. They are independent of inference,
which is off. R1 dissipates 0.20 W and R2 0.10 W. Both have a 100 °C limit
with a 5 °C placement margin. The copper rise budget is 10 °C at 25 °C ambient.

All variants start with 0.25 mm tracks and initial current sizing disabled to
exercise correction. All routed 4/4 with zero vias and zero opens, and all four
nets passed `copper_connected()`. Every row widened all four nets after round 1.
The control and default also widened B and B_RET after round 2. The designer's
first R1 temperature exceeded its limit by 7.116 °C. Widening alone cleared it.
Final shortfalls were zero.

| Placement | Rounds | Wire, mm | R1, °C | R2, °C | A, A | A_RET, A | B, A | B_RET, A |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Designer | 2 | 124.0000 | 69.753 | 59.704 | 2.1239 | 2.1322 | 1.5716 | 1.2593 |
| Non-thermal | 3 | 15.9838 | 72.373 | 61.326 | 2.0000 | 2.0000 | 0.9766 | 0.9766 |
| Thermal default | 3 | 15.9838 | 72.373 | 61.326 | 2.0000 | 2.0000 | 0.9766 | 0.9766 |
| Thermal weight 50 | 2 | 32.5570 | 66.962 | 59.417 | 2.0000 | 2.0000 | 1.0225 | 0.8986 |

The last four columns give limiting capacity after refill. The default gave the
same board as weight zero. Raising the weight to 50 reduced peak simulated
temperature by 5.411 °C for 16.5732 mm more wire. This single synthetic case
does not establish a preferred weight. The 2 A branches have little headroom.
The loop now reports separate deficits for track, min-cut, via count, voltage
drop and temperature failures. An excessive voltage drop used to appear as
a zero-degree shortfall.

## Verification

The six item 179 Catch2 cases exercise a rejected sample, zero dissipation,
35 and 70 µm copper, a failed voltage correction at the round limit, the
rounded pad and the live refill. LLVM line coverage of the changed production
code was 50/50 against the base (48 in the loop, 2 in thermal placement).
The two changed translation units were built with Clang source coverage at
`-O0` and linked with the rest of the Release test binary. The thermal placement
and loop tests ran with `KR_REQUIRE_LIVE=1`. A repeat of both rankings and the
six original comparison rows reproduced all scores, round records and board
hashes. The extra default-weight power row matched the non-thermal board.

## Replay

Run from the repository root with Apple Clang, Python 3.10 or later, the
KiCad 10.0.9 demos and `kicad-cli` on PATH. Only temporary copies are refilled.
The harness checks errors with all track errors enabled and reports open
connections separately. The output hashes precede KiCad's rewrite.

```sh
B=../build-item179
S=bench/sweeps/2026-12-29_item179-thermal-placement
cmake -S . -B "$B" -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON -DCMAKE_COMPILE_WARNING_AS_ERROR=ON
cmake --build "$B" --target kr_tests hyperroute -j 6
clang++ -std=c++20 -O3 -Wall -Wextra -Werror -ffp-contract=off -Iinclude -Itests -I"$B/generated" \
  "$S/study.cpp" "$B/libkr_core.a" -o "$B/study"
KR_REQUIRE_LIVE=1 "$B/tests/kr_tests" '[item179]'
python3 "$S/run.py" "$B/study" /Applications/KiCad/demos "$B/results.json"
```

Apple Clang 21.0.0 Release on the M4 Pro Mac mini. Each `diagnostic_seconds`
entry covers one invocation of the study executable, excluding KiCad and the
Python audit. The Mac was shared. These are non-exclusive diagnostics only.
StudyPC time and peak memory remain to be measured. Hardware validation and
independently checked private loads remain outside this study.
