# Item 133. External boards on 21 December 2026

**Note of 23 December 2026.** The [new record](../2026-12-23_item133-external-suites/README.md) replaces these results.
It has the same eight boards on a newer commit, with 3 passes of 8 and no hole error. It also has the two other suites.
The files here did not change.

PC in use (functional/DRC score record, zero wall-clock speed claims).
KiCad CLI reported 10.0.9. The Python module reported `10.0.9-10.0.9~ubuntu24.04.1`.
The host ran Ubuntu 24.04 in WSL on the PC. Each attempt used 16 threads and ordinary pages.

## Koppar results

Only `rp2040-minimal` passed both checks. The eight attempts used eight distinct inputs. No attempt reached the time limit.
The PIC programmer matched the development demo by name and SHA-256. Both scores are 1/7 without that board.
The [record](koppar.json) gives the input hashes, error identities, session hashes, pad names and blockers.

| Board | Connected | Open | Added by type | New by identity | Gap report |
| --- | ---: | ---: | ---: | ---: | --- |
| pic-programmer | 125/125 | 0 | 2 | 2 | All connected |
| rp2040-minimal | 150/150 | 0 | 0 | 0 | All connected |
| pico-vga | 180/180 | 0 | 3 | 3 | All connected |
| cm5io | 426/431 | 5 | 19 | 19 | 4 fine-pitch, 1 congestion |
| rk3328-som-evb | 459/462 | 3 | 0* | 0 | 3 fine-pitch |
| scalenode-cm4 | 446/446 | 0 | 8 | 8 | All connected |
| stmp157-som-evb | 903/905 | 2 | 0 | 0 | 1 fine-pitch, 1 congestion |
| imx8mp-som-evb | 992/997 | 5 | 0 | 0 | 5 fine-pitch |
| Total | 3,681/3,696 | 15 | 32 | 32 | 13 fine-pitch, 2 congestion |

\* KiCad stopped at 199 zone intersections on the human RK3328 reference. The adapter disqualified its suite score.
The routed board had zero errors and three open connections.
The new errors on the other boards comprise 30 hole-clearance errors and two clearance errors at JP1.

The router identified other nets as blockers at all 15 open pads.
The gap report inferred 13 fine-pitch cases and two congestion cases from the pad geometry and conflicts.
The item 127 probe found a full-width exit on the routed board at each pad.
Check the path beyond the pad before a change to the grid.

## Scope

The adapter read the manifests at the commits in [the comparison](../../../docs/OTHER_ROUTERS.md#external-suites-item-133).
The full manifests contain eight Koppar boards, 235 pcb-corpus boards and 119 PCBWorld D3 test boards.
The optional Koppar zap25 set is separate.
All external source files stayed in scratch storage outside HyperRoute.
The upstream preparation scripts ran in separate processes. HyperRoute did not load the PCBWorld engine.

The [input checks](inputs.json) include all 235 pcb-corpus projects. Of these boards, 128 have more than 100 connections.

The D3 converter processed all 119 designs. Two `npth_inside_courtyard` errors prevented a guide for `0473_data-manager_data-manager`.
Of 118 guides, 112 passed the upstream check and six retained clearance errors.
Keep the rejected board in the D3 denominator. Do not change the project rules to get a pass.

Other work used the shared router slot between attempts. This run stopped after the eight core boards.
The 235 corpus and 119 D3 entries still need their own runs. Preparation gives no routing score.

## Replay

Use commit `ad4943b67a350b010247bcc6f5a18c2979c7de3d` for the router and adapter.
Set `BUILD` and `SCRATCH` to separate new directories outside the repository.
Use the KiCad Python interpreter for `KICAD_PYTHON`. The compiler was Ubuntu Clang 18.1.3.

```sh
cmake -S . -B "$BUILD" -G Ninja -DCMAKE_CXX_COMPILER=clang++-18 \
  -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF
cmake --build "$BUILD" --target hyperroute -j 3
python3 tools/external_bench.py koppar --scratch "$SCRATCH" \
  --router "$BUILD/hyperroute" --kicad-python "$KICAD_PYTHON"
```

The worker fetched the archives and prepared the inputs before the router slot.
It called `run_set` on the prepared boards and held the slot only for each router process.
The worker resumed after the first board. It verified the PCB and session hashes and kept that result.
It did not repeat the first attempt.

The adapter used `--threads 16 --explain-unrouted` with project rules and a 1,200 s router limit for Koppar.
It used the SWIG-free path for DSN export and SES import.
Koppar checked the original file hashes before the format conversion.
The reference check used the same project rules as the routed board.

## How to read the results

Koppar counts all open connections. It adds the positive differences in error counts by type against the human reference.
HyperRoute counts open connections on the board and new error identities against the stripped input.
Each pass requires zero open connections and zero added errors under that rule.
KiCad assigns new UUIDs to imported copper. Compare the error types and counts across replays.

The `pad_audit` fields separate KiCad connections from router pads.
The gap report matches the router explanations to KiCad endpoints.
The [item 127 probe](../2026-12-19_item127-pad-access/probe.cpp) checks local track exits against the DSN and SES copper.
A local exit does not prove a complete path. A blocker in a search does not prove that all paths fail.

## Repeat the local exit check

Use the same build and scratch directories as the Koppar replay.
Compile the item 127 probe. Run it on the saved DSN and SES for each board with open pads.

```sh
audit=bench/sweeps/2026-12-19_item127-pad-access
clang++-18 -std=c++20 -O2 -ffp-contract=off -Iinclude -Isrc -I"$BUILD/generated" \
  "$audit/probe.cpp" "$BUILD/libkr_core.a" -pthread -o "$BUILD/probe"
PYTHONPATH="$audit:tools" "$KICAD_PYTHON" - "$BUILD/probe" "$SCRATCH" <<'PY'
import json
from pathlib import Path
import sys
import ledger
import replay

exe, work = sys.argv[1], Path(sys.argv[2])
for row in json.loads((work / "results.json").read_text())["rows"]:
    folder = work / row["artifact_dir"]
    route = folder / "route"
    why = ledger.reasons(json.loads((route / "board.route.json").read_text()))
    if why:
        rules = replay.check_rules(folder / "board.kicad_pcb", route / "board.kicad_pcb")
        hits = replay.run_probe(exe, route, "board", rules, why)
        for key, (hit, _) in hits.items():
            print(row["id"], key, hit["access"], hit["evidence"])
PY
```

## Clearance at JP1

The PIC programmer has all 125 connections. Two tracks on `/pic_sockets/VCC_PIC` pass too close to JP1 pad 1.
KiCad measured 0.2260 mm and 0.1819 mm. The footprint requires 0.2500 mm.

The exported DSN carries the 0.1500 mm class clearance. It omits the footprint override.
The SWIG-free reader checks the pad for a local clearance. Check the footprint when the pad has no override.
Both scores count this board as a failure.
