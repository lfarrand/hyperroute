# Item 94. Escape recovery on the M1 Max, 30 December 2026

`2829a362f608ff4308aba81e9cd347aa33ee9af8` already connects all 534 coldfire pairs.
The historical loss came from the QFP selection threshold. The two other demos have
no GND opens. All three measurements below use the unmodified router. The two new
modules run separately in Catch2. No defaults or production call sites changed.

## Live demo runs

Apple M1 Max, arm64, in use, ordinary pages, Apple Clang 17.0.0 Release, `-ffp-contract=off`.
KiCad's bundled Python `pcbnew.GetBuildVersion()` and `kicad-cli version` both returned
`10.0.9`. All DSNs contain `(host_version "10.0.9")`. The inputs came from the local
copy of the KiCad demo distribution. These are functional checks only.

`tools/bench.py` stripped tracks and pours, exported with pcbnew, applied project
rules, imported each session and compared KiCad DRC with the stripped board.
`--explain-unrouted` was enabled. Router options were `--escape-planner --threads N`.
Both thread counts gave the same expansions and byte-identical sessions.

| Demo | KiCad connected | Expansions | Vias | New DRC | Session SHA-256 at 1 and 4 threads |
|---|---:|---:|---:|---:|---|
| kit-dev-coldfire-xilinx_5213 | 534/534 | 251,654,514 | 359 | 0 | `17f4e0bcff0ebc8f937d745b8807561e220ea5644ef366f02c1aaf47ff121390` |
| StickHub | 222/226 | 9,056,090 | 50 | 0 | `49109c462cdea6b306a6fde37a4fd788804256530d4a1bc13c5497bfe17396b8` |
| interf_u | 198/200 | 34,048,840 | 86 | 0 | `4eac340394912ca1fc47462b57f376296cb0957b4af1f48e257ad20cc7c6f6ff` |

## Reproducing the two coldfire opens

I built the sources of `8d88aa04` (#252) from a Git archive, then linked another
binary changing only the selection tolerance in `GridRouter::plan_escapes`.
I also tested the reverse change at the pinned base, with gap and stub logging
in an external copy of `router_escape.cpp`. The logged control matched the
unmodified session byte for byte. After omitting the first DSN line (the local
output name), every coldfire export had SHA-256
`cd20508e9ee80fe72b6f9fe7a368d6dd12e881550b0e3ace9b2360f2849647d5`.

| Revision, four threads | Width tolerance (µm) | KiCad connected | Expansions | Vias | New DRC |
|---|---:|---:|---:|---:|---:|
| #252 | 0.000001 | 532/534 | 122,658,755 | 232 | 0 |
| #252 with one-line fix | 1 | 534/534 | 171,219,596 | 368 | 0 |
| Pinned with old test | 0.000001 | 531/534 | 180,379,063 | 237 | 0 |
| Pinned with logging | 1 | 534/534 | 251,654,514 | 359 | 0 |

KiCad positions below are in mm, positive Y down. Both #252 opens terminate at
U102. The last column gives the end of the 0.200 mm top stub in the recovered
session, with a 0.600 mm through via and 0.400 mm drill.

| Net | U102 pad and centre | Other end | Via centre |
|---|---|---|---|
| `/PST2` | 69 (138.382, 109.148) | BDM_PORT101-13 (76.327, 121.539) | (138.3453, 110.4053) |
| `Net-(U102-TCLK/PSTCLK/CLKOUT)` | 64 (135.882, 109.148) | R114-1 (134.874, 112.4985) | (135.8900, 107.8653) |

#252 reported `/PST3`, GND and `+3.3V` at the first blockage and `/PWM7` at the
second. The reverse experiment on the newer router also opened `/DDAT3`,
U102-84 (143.057, 103.473) to BDM_PORT101-16 (78.867, 124.079).

The padstack is `RoundRect[T]Pad_1600.000000x300.000000_75.000000_um_0.000000_0`.
Its radius is **75 µm**. The 250 µm radius mentioned in the original hypothesis
occurs on other pads. U102 pitch is 500 µm. Bounding boxes leave 200 µm.
The exported polygon's long edge goes from (-732.384, 149.999) to (732.385, 150)
in local µm. The opposite edge has the corresponding 1 nm slope. The nearest
polygon gap measured **200.001000001 µm** on 100 U102 and 83 U301 pins.
The 200 µm default width plus the old tolerance missed all of them. With 150 µm
clearance and 10 µm margin on each side, a track between the pads needs 520 µm.
The planner then placed 94 U102 and 81 U301 stubs before trimming.

**Steward integration.** Preserve `src/router_escape.cpp:605` from #255
(`664f6df4`). For an older tree the entire fix is

```diff
-if (gap >= pass || gap > w_def_ + 1e-6) continue;
+if (gap >= pass || gap > w_def_ + 1.0) continue;
```

This tolerance selects pins only. Keep `dist_shape_shape`, the capsule and via
checks at lines 685–718, and `escape_clear` unchanged. Do not subtract 1 µm from
any clearance. A bounding box can reject a legal corner approach elsewhere.
The analytic fixture below isolates that separate effect.

## Which bottom-layer cuts are eligible

The requested move needs an open GND pair and a foreign via on its bottom-layer
path. Neither demo qualifies. The table lists every KiCad open and the router's
local witnesses. The witnesses cover a bounded search window.

| Demo | Open | Endpoints | Nets in the way |
|---|---|---|---|
| StickHub | `+1V8` | C13-1 to U1-28 and U1-25 to U1-28 | `+3.3V`, 10 cells at (149.150, 101.321) on B.Cu |
| StickHub | `/U3D-` | U1-13 to J4-2 | GND, 7 cells, and `/U3D+`, 6 |
| StickHub | `/U7D-` | J8-2 to U1-37 | `+3.3V`, 9 cells |
| interf_u | `/PC-A5` | U2-2 to BUS1-57 | `/PC-A4`, 10 cells, and `/PC-A3`, 6 |
| interf_u | `/DONE` | U8-20 to U9-L11 | `/LED1` and GND, one cell each |

Two reported via conflicts match session coordinates exactly. StickHub's
(154.6496, 98.5357) mm via belongs to GND (0.500/0.300 mm) and blocks `/U3D-`.
On interf_u the `bottom_copper` via at (100.330, 128.270) mm belongs to
`/PC-A3` (1.400/0.600 mm) and blocks `/PC-A5`. The `/DONE` and `/LED1`
conflict includes a top track at (149.860, 90.805) mm. Moving these vias as
though they blocked an open GND net would misidentify the target.

## Standalone checks

- `escape_recovery_engine.cpp` takes the post-pull-tight open pad pairs, layer
  and pitch in nm. It checks the existing option flags and refuses complete
  nets. The bounded search orders paths by distinct foreign via count (zero
  or one), length, node and blocker. It moves only routed vias on complete
  nets with leads on two layers. The expansion, shift and trial caps apply
  across the call. Only a full target closure with the affected nets connected
  and `verify_routes` clean can replace the original. It does not attempt
  partial gains on a net that would remain open.
- `negotiable_escape_corridors.cpp` takes ordered exit alternatives and global
  grid cells from the lane generator. Provide the routable pads including
  those without alternatives and initialise the route counts. It checks
  ring width, effective layer endpoints, drill pairs, stack and stagger
  limits and exact clearance. Workers check candidates independently.
  Higher priority wins, then lower pad index. A losing exit pays history
  and can switch next round. Replan after changes to the occupied grid.
  Guides never stamp the board. A shared connector net with every BGA below
  half coverage discards the whole stage.
- The 1 mm square RoundRect has a 0.25 mm radius. The test track follows
  `x + y = 8.8` mm past a pad centred at (5, 5). Its centreline misses the
  true corner by 244.975 µm and the bounding box by 141.421 µm. It needs
  210 µm including the track radius. A second test distinguishes tangency
  from 1 nm of intrusion using integer segment predicates.
- The smoothing control after `pull_tight` has one open. Recovery closes it.
  The ground fixture moves DATA from (5, 5.3) to (5, 5.8) mm and reconnects
  both leads. Three failed trials leave the session unchanged. On the
  0.4 mm BGA, the inner ball yields (4.8, 4.8) to the outer ball and takes
  (5.2, 5.2). Four 0.200/0.100 mm microvias join F.Cu and In1.Cu.
  Blind, stacked and staggered variants also have separate C++ checks.

All four routed boards had **0 violations and 0 unconnected items** with
KiCad 10.0.9 at both thread counts. The extra `before` control had 0 and 1.
The threaded planner and serial recovery produced these identical board hashes.

| Fixture | SHA-256 at 1 and 4 threads |
|---|---|
| round | `49c28fd199991a6b80f5e1a8ebfa435472ade872d571ef140eeecba2db5d7951` |
| smooth | `b716beac06d3b446f9309b0a513e22f079a597af25f951163c294be5a1d628c1` |
| ground | `3566d024fd4f65f0ab02ce4d570eea30f472273c0d0944e5e1ccb3e8b27a16bf` |
| bga | `f6cf6c3c187cb19cefe824e8bafaba8e0f6b04520f33eeefd359fcaea88a90b5` |

## Offline replay

Use a local Catch2 3.7.1 source tree (`CATCH`), an empty scratch directory
(`WORK`), KiCad's CLI on PATH and its bundled Python (`PY`).
From the repository root, in Bash, run

```bash
set -eu
B="$WORK/core"
C="$WORK/catch"
cmake -S . -B "$B" -DKR_BUILD_TESTS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build "$B" --target hyperroute -j8
cmake -S "$CATCH" -B "$C" -DCMAKE_BUILD_TYPE=Release
cmake --build "$C" -j4
files="src/escape_recovery_engine.cpp src/negotiable_escape_corridors.cpp"
clang++ -std=c++20 -O3 -DNDEBUG -Wall -Wextra -Werror -ffp-contract=off \
  -Iinclude -Isrc -Itests -I"$B/generated" -isystem "$CATCH/src" -isystem "$C/generated-includes" \
  $files tests/test_item94_escape_recovery.cpp "$C/src/libCatch2Main.a" "$C/src/libCatch2.a" \
  "$B/libkr_core.a" "$B/libkr_worker_io.a" -framework Metal -framework Foundation -o "$WORK/check"
export HR94_OUTPUT="$WORK/boards"
mkdir -p "$HR94_OUTPUT"
policy='(version 1)(allow default)(deny network*)'
sandbox-exec -p "$policy" "$WORK/check"
for name in round before smooth ground bga; do
  cmp "$HR94_OUTPUT/${name}1.kicad_pcb" "$HR94_OUTPUT/${name}4.kicad_pcb"
  for n in 1 4; do
    pcb="$HR94_OUTPUT/$name$n.kicad_pcb"
    sandbox-exec -p "$policy" kicad-cli pcb drc --format json --severity-all -o "$pcb.json" "$pcb"
    "$PY" - "$pcb.json" "$name" <<'PYTHON'
import json, sys
with open(sys.argv[1]) as f:
    report = json.load(f)
assert report["violations"] == []
assert len(report["unconnected_items"]) == int(sys.argv[2] == "before")
PYTHON
  done
done
```

All 9 cases (157 assertions with export) passed in Release and with Homebrew
LLVM 23.1.8 `-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all
-fno-omit-frame-pointer`. Use `-isysroot "$(xcrun --show-sdk-path)"` for
Homebrew Clang. A separate `-O0 -fprofile-instr-generate -fcoverage-mapping`
build gave `llvm-cov` line coverage of 207/207 and 152/152 respectively.
Instrumentation covered the two new sources and tests, linked to the Release
core and Catch2. The existing escape lane suite passed 29 cases (3,560 assertions).

The six-file delivery leaves CMake registration, the architecture inventory
and router integration to the steward. The new modules have no measured
completion result on the demos. Run the full 29-board qualification before
considering a change to a default.
