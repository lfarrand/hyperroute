# Item 133. Three external suites on 23 December 2026

Each suite has one complete run at a pinned commit. KiCad 10.0.9 made each check.
The PC was in use. The counts are the result. This record makes no speed claim.

The router and the adapter are from commit `fcb12b54cc50c7817df1080b6541ea6ae5286781`, on `main` at `8e971e1e`.
This record replaces the Koppar results of [21 December](../2026-12-21_item133-external-bench/README.md).

## Results

| Suite | Boards | Router limit | Pass, suite rule | Pass, our rule | Not complete | Timeouts | Without a score |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Koppar `autorouter-bench` | 8 | 1,200 s | 3 | 3 | 4 | 0 | 0 |
| `pcb-corpus` | 235 | 600 s | 14 | 23 | 202 | 1 | 0 |
| PCBWorld D3 test | 119 | 1,200 s, local | 105 | 109 | 10 | 0 | 4 |

- A pass under the suite rule needs all connections. Koppar permits no increase in an error type against the human board.
  The two other suites permit no error at all, also if the input board had it.
- A pass under our rule needs all connections between pads on the board and no new error by identity.
- "Not complete" has open connections on the board, no connection on the board, or no score.
- PCBWorld D3 by difficulty, suite rule: easy 90 of 99, medium 8 of 10, hard 7 of 10. Our rule: 94, 8 and 7.
- Without the development boards, Koppar is 3 of 7 and `pcb-corpus` is 13 (suite rule) and 22 (our rule) of 230.
- KiCad counts 37,694 connections on the corpus boards and 2,722 on the scored D3 boards. 7,660 and 11 of them are open.
  Pads outside the board outline are not in these counts.

The CSV files have one row for each board. The JSON files also have the hashes, the error identities and the replay command.

## Inputs without a score

They stay in the total of 119 boards as failures.

| Board | Reason |
| --- | --- |
| `0043_breakout-boards_swd-and-uart` | Held-out board of item 134. The adapter refuses it. |
| `0057_tepmachcha_tepmachcha` | Held-out board of item 134. The adapter refuses it. |
| `0344_mavbridge_mavbridge` | Held-out board of item 134. The adapter refuses it. |
| `0473_data-manager_data-manager` | The PCBWorld script rejects it: two `npth_inside_courtyard` errors. |

This run did not prepare or route the three held-out boards. The adapter finds them by name in the manifests.
The run of 21 December converted all 119 designs before the adapter had this rule. It routed none of them.

## A changed rule after the runs

On six corpus boards, HyperRoute found no pad inside the outline. The score was thus 0 of 0 connections.
The adapter of the runs counted five of them as a pass under our rule. That was wrong.
The adapter now fails a board without a connection. No board was routed again.
`totals_as_run` keeps the old totals (28 passes), and `totals_note` names the five boards.

## Causes of the open connections

`causes.py` uses `tools/gap_report.py` and the [probe of item 127](../2026-12-19_item127-pad-access/probe.cpp).
Each open connection of each scored board has a row in `<suite>-causes.csv`. Equal rows have a count.

| Group | Koppar | pcb-corpus | D3 | Meaning |
| --- | ---: | ---: | ---: | --- |
| pour net | 0 | 6,437 | 0 | The harness gave the net to its pour. The refilled pour has separate parts. Item 237 |
| off-board | 0 | 1,091 | 22 | The pad is outside the outline that HyperRoute reads |
| no-terminal | 0 | 372 | 0 | The pad has no legal grid point |
| limit | 0 | 280 | 0 | The router stopped at the time limit |
| fine-pitch | 11 | 194 | 4 | Other nets block the pad, and the pad space is small |
| congestion | 3 | 188 | 0 | Other nets block the pad, and the pad space is not small |
| boxed-in | 0 | 92 | 3 | Fixed copper or a keepout surrounds the pad |
| no-blocker | 1 | 75 | 2 | The router found no blocker, but made no path |
| no reference | 0 | 14 | 0 | The DSN omits the pads of a footprint without a reference |
| verifier | 0 | 4 | 0 | The exact check of the router removed the net |
| router connected | 0 | 4 | 2 | The router counts the connection as made, but KiCad does not |
| indeterminate | 0 | 2 | 0 | Two explanations fit the pad. Both are on `beekeeb__piantor__keyboard_pcb_eaa4ba` |

The fine-pitch and congestion groups are inferred from the pad geometry. The probe checks the first exit from a pad only.
On 118 of the 196 corpus boards with open connections on the board, all of these connections are on pour nets.

## New errors

`new_errors.py` sorts each new error by its source.

| Source on `pcb-corpus` | Errors |
| --- | ---: |
| New tracks and vias | 1,447 |
| Pours after the refill, mostly `starved_thermal` | 1,176 |
| Copper of the input board, KiCad cut the list at 199 entries | 411 |
| Copper of the input board, complete lists | 6 |

Koppar has two new errors, both at JP1. D3 has none.
The errors from cut lists are possibly old errors that KiCad did not list before. They are in the count.
Each board with these errors also has open connections, so they change no verdict.

## Faults that the runs show

Each fault below is in HyperRoute. The adapter is not the cause. This item corrects none of them.

| Fault | Evidence | Plan item |
| --- | --- | --- |
| The DSN omits the clearance of a footprint | See JP1 below. 18 corpus boards have such a footprint, and `CRImier__MyKiCad__vaio_re` has 14 errors | 235 |
| Pour parts stay separate after the refill | 6,437 connections on 189 corpus boards | 237 |
| The outline reader loses the main outline | Six corpus boards. KiCad exports one full outline for each. Four have Bezier curves. Two have gaps of 0.01 to 0.05 mm | 377 has the curves. The gaps have no item |
| The SWIG-free reader ignores the member list of a KiCad 6 net class | 22 corpus boards. With the KiCad export, two keyboards go from 14 and 21 clearance errors to 0 | none |
| The SWIG-free DSN reverses a trapezoid pad | D3 boards 0078 and 0093. The track ends at the corner that KiCad does not have, 0.16 mm from the copper | none. Item 371 is about the same exporter |
| The SWIG-free DSN omits the line width of a filled shape in a custom pad | Six short circuits on `tzarc__keyboards__ghoul`. The track is 0.140 mm from our shape, and KiCad adds 0.150 mm | none. Item 371 is about the same exporter |
| The DSN omits the pads of a footprint without a reference | Four corpus boards. `fxkuehl__mantis__mantis` has 7 short circuits | none |
| The router counts two tracks as connected when their edges only touch | Both `UzixLS__zx-multisound` boards | none |
| The router uses a net class size below the board minimum and gives no message | Eight corpus boards were compared. The project contradicts itself, so the board has a part in this fault | none |
| Custom rules of `.kicad_dru` do not reach the router in this path | Track to pad, routed edge and via rules on several corpus boards | none. Item 374 is about the reader of these rules |
| The router refuses the KiCad export of `Miceuz__i2c-moisture-sensor__i2c-moist-sensor` | `input.geometry: GND: Invalid plane window` | none |

## The 30 hole errors and JP1

**JP1 on `pic-programmer`.** The footprint has a clearance of 0.25 mm. Our two exporters read the clearance of the pads only.
With 0.25 mm on the two pads, the board has all 125 connections and no new error. The fault is in the HyperRoute exporter.

**The 30 hole errors of 21 December.** They were on `pico-vga` (3), `scalenode-cm4` (8) and `cm5io` (19).
The new run has none. The fault was in the HyperRoute exporter. The adapter and the boards are not the cause.

| DSN, same router | pico-vga | scalenode-cm4 | cm5io |
| --- | ---: | ---: | ---: |
| Exporter of 21 December | 3 | 8 | 19 |
| Exporter of this run | 0 | 0 | 0 |
| This run, without the keepouts of round holes (item 223) | 0 | 0 | 0 |
| This run, without the hole records (item 231) | 0 | 0 | 0 |
| This run, without the two | 3 | 7 | 16 |

The DSN now carries the hole rule in two ways, by items 223 and 231. Each of them alone prevents the errors.
Without the two, the errors return. The counts differ from the old ones, because the rest of the DSN is also new.

For 27 of the 30 errors, the UUID identifies the hole. Each is a round unplated hole without a copper ring:
`U3` (12), `J4` (4) and `J11` (3) on `cm5io`, and `J3` (8) on `scalenode-cm4`.
KiCad gives new UUIDs when it converts `pico-vga`, so its three holes have no match.

`<suite>-holes.csv` lists the new hole errors of this run. The corpus has 54.
Two are at new vias on `tzarc__keyboards__ghoul`. The other 52 are from cut lists.

## Conditions

- KiCad CLI 10.0.9 and KiCad Python `10.0.9-10.0.9~ubuntu24.04.1`, on Ubuntu 24.04 in WSL2. Ordinary pages.
- Clang 18.1.3, Release, `-DKR_WERROR=ON`. The JSON files have the hash of the router.
- Koppar: 8 threads for each board, 2 boards at a time. The other suites: 4 threads, 3 boards at a time.
- The load average was 192 to 262 for Koppar, 18 to 264 for `pcb-corpus` and 43 to 81 for D3. Each row has its own values.
- One attempt for each board. Each limit is for the router process only.
- **Repeat on a free PC:** `rhaamo__kicad-amiga2000__amiga2000`. It is the only board that stopped at the limit (1,970 of 2,382 connections).

Compared with 21 December, six Koppar boards have a different file hash, because KiCad converts an older format and makes new UUIDs.
The hashes of the rules are equal. The router used 16 threads then and 8 now.

## Sources and licences

No board is in this repository. The CSV files give the licence of each board.

| Source | Commit | Licence |
| --- | --- | --- |
| `Koppar-AI/autorouter-bench` | `ac4b16dadfe6750e19af892acbb10242c1d2c8e9` | MIT for the code. Each board has its own licence |
| `punkfab/pcb-corpus` | `1e999b4eefd5fdfcc90dc376d2882390245a8e0d` | CC0-1.0 for the manifest. Each board has its own licence |
| `LGAI-Research/PCBWorld` | `b3d62f5c37e7528670d112e03d9a90029f23f4f3` | BSD-3-Clause. The GPL-3.0 engine was not loaded |
| `PCBench/PCBench` | `dec3be75cbdef74787625f9043c7391cd473bb64` | MIT for the wrapper. Examine the terms of each design before other use |

The upstream guide check passes 110 of the 115 D3 inputs. The other five have clearance errors in the guide. All 115 were routed.

## Replay

Set `BUILD` and `SCRATCH` to new folders outside the repository, and `KICAD_PYTHON` to the Python of KiCad.
The changed rule above is in later commits. The commit of the runs gives the old totals.

```sh
git checkout fcb12b54cc50c7817df1080b6541ea6ae5286781
cmake -S . -B "$BUILD" -G Ninja -DCMAKE_CXX_COMPILER=clang++-18 \
  -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF
cmake --build "$BUILD" --target hyperroute -j 6
"$KICAD_PYTHON" -I tools/external_bench.py koppar --scratch "$SCRATCH/koppar" \
  --router "$BUILD/hyperroute" --kicad-python "$KICAD_PYTHON" --jobs 2 --threads 8
"$KICAD_PYTHON" -I tools/external_bench.py pcb-corpus --scratch "$SCRATCH/pcb-corpus" \
  --router "$BUILD/hyperroute" --jobs 3 --threads 4
"$KICAD_PYTHON" -I tools/external_bench.py pcbworld --scratch "$SCRATCH/pcbworld" \
  --router "$BUILD/hyperroute" --kicad-python "$KICAD_PYTHON" --cap 1200 --jobs 3 --threads 4
```

The D3 command returns 1, because four boards have no score. To run a suite in parts, add `--part-minutes 18`.
Continue with the same command and `--resume`.

For the causes and the errors, build the probe and use the tools in this folder:

```sh
audit=bench/sweeps/2026-12-19_item127-pad-access
clang++-18 -std=c++20 -O2 -ffp-contract=off -Iinclude -Isrc -I"$BUILD/generated" \
  "$audit/probe.cpp" "$BUILD/libkr_core.a" -pthread -o "$BUILD/probe"
record=bench/sweeps/2026-12-23_item133-external-suites
"$KICAD_PYTHON" -I "$record/causes.py" "$SCRATCH/koppar" "$BUILD/probe" causes.csv
python3 -I "$record/new_errors.py" "$SCRATCH/koppar" new-errors.csv
python3 -I "$record/holes.py" "$SCRATCH/koppar" holes.csv
```
