# Item 300 holdout verification

**Measured on Linux `ub-2` — functional, completion, repeatability, and KiCad 10.0.9 DRC verification only (no PC speed claim).**

## Result

**No decision under the frozen rule.** All 12 diagnostic routes completed with
zero new DRC violations. The first six rows pass the frozen placement and
route validators. The check fails at StickHub. The remaining six measurements
are independent diagnostics, retained without changing the admission criteria.

| Board | Inferred | Equal | Half ground | New DRC in arm order |
|---|---:|---:|---:|---:|
| ecc83-pp | 20/20 | 20/20 | 20/20 | 0 / 0 / 0 |
| multichannel_mixer-unrouted | 200/200 | 200/200 | 200/200 | 0 / 0 / 0 |
| StickHub | 185/226 | 182/226 | 178/226 | 0 / 0 / 0 |
| video | 1200/1457 | 1096/1458 | 1090/1458 | 0 / 0 / 0 |
| Diagnostic mean | 91.055% | 88.926% | 88.380% | |

The arithmetic means of the four board fractions are 1199309/1317128,
293017/329508 and 72805/82377 respectively. The selected arm trails equal
by 0.545 percentage points. In an admissible check that loss would recommend
equal. Here the comparison fails three independent checks.

* StickHub has seven fixed courtyard overlaps between J1 and J2, J1 and J6,
  J2 and J3, J3 and J4, J4 and J5, J6 and J7, and J7 and J8. The project
  sets `courtyards_overlap` to `ignore`. The pinned internal legality checker
  still returns exit 3. Moving either endpoint would violate the fixed input.
  The opt-in repack moved 24, 25 and 24 parts to the opposite side. These
  are additional placement choices outside the original default run.
* The pinned video run has one fixed BUS1 pad A1 finding. The protocol requires
  exactly the six Item 178 findings or a clean exit. The single finding
  reproduces on the unmodified base. The other five must not be fabricated.
* The video connection totals differ after refill. Even if both fixed finding
  sets were accepted, 1457 versus 1458 alone stops the comparison.

[results.json](results.json) records every input, repeat and session digest,
the actual findings, changed sides, before/after DSN hashes, exact expansion
counts, and router copper-audit lengths in mm at the reported 0.001 mm
precision. Each pair of placements has identical PCB bytes, all movable
parts placed, zero movable findings, unchanged fixed poses and preserved zones.
Every route reports `stopped_early=false`, `connections_not_attempted=0`,
`pins_not_found=[]`, zero off-board connections and KiCad 10.0.9 baseline and
routed DRC with zone refill. Baseline and routed error counts on video were
13/13, 18/18 and 8/8. The other nine rows had no baseline or routed errors.
New errors were compared by signature and multiplicity.

The first six PCB hashes match the [prior check](../2026-12-26_item300-net-weights/check.json).
The three ecc83 sessions match too. The [prior mixer errors](../2026-12-26_item300-net-weights/mixer-drc.json)
fell from 377, 373 and 365 to zero with the floors applied. Every non-mixer
DSN stayed byte-identical. No arm was selected again.

## Scope and provenance

The [protocol](../2026-12-26_item300-net-weights/README.md) fixes the split and seed.
The [64-row calibration](../2026-12-26_item300-net-weights/calibration.json) selected
`half:ground_rail`. This run keeps that selection, the inferred region rules and the
equal-weight control. Production defaults stay unchanged.

The source is `2829a362f608ff4308aba81e9cd347aa33ee9af8` plus the temporary placer
integration below. The recorded calibration used a different binary. The frozen
`stage` function rejects a binary change between phases. This independent verification
therefore records both binary hashes and uses the frozen routing validator on every row.
The first two boards also use the frozen placement helper. For the other two
the test checks the actual fixed findings separately, retains exit 3 and
requires the same movable, outline, zone and repeat checks. The test records
the first rejection from the unmodified sweep validator.
It cannot establish a single-binary calibration and check.

## Project floors

In the SWIG-free branch of `tools/kicad_roundtrip.py::prepare`, save the return
value from `_noswig().prepare` as `files`. Before returning it, apply the following
to the stripped board's DSN when the project exists. Keep the existing project
clearance flags. Use the same transformation for unrouted exports only.

```python
from pathlib import Path
from dsn_board_min_enforcer import enforce, project_floors

project = Path(board_path).with_suffix(".kicad_pro")
if project.is_file():
    dsn = Path(files[1])
    text, diagnostics = enforce(dsn.read_bytes().decode(), project_floors(project))
    dsn.write_bytes(text.encode())
```

`diagnostics["router_args"]` gives the four clearance switches understood by
`_pro_rules` and the current router, in µm. `exporter_args` documents the four
geometry floors for future CLI integration. Do not append unsupported switches
to the router command. The DSN already encodes these dimensions. The drill is
raised first, then the diameter is raised to at least the drill plus twice the
minimum annular width. The mixer consequently uses a 300 µm track and a
1,500 µm via with a 300 µm drill and 600 µm annular width. The tool preserves
typed clearance exceptions, unrelated pads and quoted text. It refuses changes
to existing routed vias.

## Reproduction

Use a Release build with tests disabled for the pinned router. Set `BUILD` to
its out-of-tree Ninja build directory, `VERIFY` to a separate temporary
directory, and `ITEM300_DEMOS` to KiCad's installed demo directory.
Run from the source root. The original placer must stay unchanged.

```sh
cmake -S . -B "$BUILD" -G Ninja -DCMAKE_CXX_COMPILER=g++-13 \
  -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF
cmake --build "$BUILD" --target hyperroute
python3 tools/net_weight_sweep.py inputs --demos "$ITEM300_DEMOS"
mkdir -p "$VERIFY"
cp src/placer.cpp "$VERIFY/placer.cpp"
```

Apply the documented placement changes to the copy. Link its object before the
archive so the archive's original placer object is never extracted.

```sh
g++-13 -std=c++20 -O3 -DNDEBUG -Wall -Wextra -Wpedantic -Werror -ffp-contract=off \
  -DKR_EXACT_SIMD_X86_64=1 -Iinclude -Isrc -I"$BUILD/generated" \
  "$BUILD/CMakeFiles/hyperroute.dir/src/main.cpp.o" "$VERIFY/placer.cpp" \
  src/item300_stickhub_placer_fix.cpp "$BUILD/libkr_core.a" "$BUILD/libkr_worker_io.a" \
  -o "$VERIFY/hyperroute"
export ITEM300_DEMOS ITEM300_ROUTER="$VERIFY/hyperroute" ITEM300_RESULTS="$VERIFY/results.json"
strace -f -qq -e trace=network -o "$VERIFY/network.log" \
  python3 -u tests/python/test_dsn_board_min_enforcer.py -v
```

## Placement diagnosis and Steward integration

The command was `--place missing --place-only --place-weights inferred --place-seed 1`
on the frozen withheld input. `src/place_route_loop.cpp:3747–3763` locks the nine
on-board parts, then invokes `place_board` with internal mode `All`. Restricting
a fix to `PlacerMode::Missing` misses this path.

In `src/placer.cpp:7227–7313`, the limit of 16 counts successful relocations.
A failed part can still trigger four push searches per previously placed movable,
each potentially followed by a second slot search. Across failed parts this is
quadratic in part count before the candidate and polygon loops. The first
nearest-pass failure was C19 with 11 possible blockers. Instrumenting a temporary
copy and disabling relocation only for diagnosis revealed 46 failed searches
across nearest and exact passes. Those failures offered 11, 12, 27 or 31 blockers
each. The subsequent repack left 21 front-side parts staged. This diagnostic
placed 64 of 85 and also exposed seven pre-existing locked courtyard overlaps.

A 25-second `perf record -e cpu-clock:u -F 149` sample of the unmodified GCC 13
router collected 3,717 samples. Point-to-segment distance took 2,553 samples,
segment-to-segment distance 388 and segment intersection 383. I stopped that
profile after sampling. A separate unmodified run under the frozen
600-second helper timed out at 600.011 seconds. With only the bounded
search and geometry changes, and two-sided placement disabled, the same
prepared input finished in 8.494 seconds with exit 3 and 64/85 placed.
`find_best_legal_slot` calls `is_part_pose_legal` for each proposal, which checks
pads and the courtyard against the outline before it checks nearby parts.
The helper rejects distant outline segments by bounding box, retaining the
exact predicates at contact. It charges failed pushes to the trial budget.
The temporary build also uses the existing swap index during refinement.

The two-sided experiment requires explicit permission to change footprint sides.
The verification harness sets `ITEM300_TWO_SIDED=1` only for the missing trial.
When locked same-side courtyards already overlap, it starts with the existing
deterministic packing pass and lets the ordinary refiner score the result.
It keeps the same grid, gap, weights, region rules, fixed poses and legality
checks. Side changes are listed per row. This is an experimental placement
policy change. The normal CLI has side changes disabled. Keep the option off
in production pending review. A production caller should pass the user choice
explicitly instead of using the verification-only environment variable.

The following zero-context patch gives the exact pinned locations. Apply it
with `patch "$VERIFY/placer.cpp" < "$VERIFY/wiring.diff"` after copying the block
to `wiring.diff`. For a future integrated build, register
`src/item300_stickhub_placer_fix.cpp` next to `src/placer.cpp` in `kr_core`.

```diff
--- placer.cpp
+++ placer.cpp
@@ -3,0 +4 @@
+#include "kr/item300_stickhub_placer_fix.hpp"
@@ -142,2 +143 @@
-    const double d = dist_point_polyline_closed(center, poly);
-    return d >= radius - kCoordEps;
+    return !placer_boundary_nearer(center, poly, radius - kCoordEps);
@@ -148,2 +148 @@
-    const double d = dist_point_polyline_closed(center, poly);
-    return d < radius - kCoordEps;
+    return placer_boundary_nearer(center, poly, radius - kCoordEps);
@@ -163 +162 @@
-            if (dist_point_polyline_closed(c, poly) < margin - kCoordEps) return false;
+            if (placer_boundary_nearer(c, poly, margin - kCoordEps)) return false;
@@ -182,0 +182 @@
+        if (!placer_edge_may_touch(b, p0, p1, margin)) continue;
@@ -7227,0 +7228,2 @@
+    PlacerRelocationBudget trials(options.max_blocker_relocations);
+    const bool bounded = options.mode == PlacerMode::Missing || !cp.fixed_connectors.empty();
@@ -7266 +7268 @@
-                if (reloc_used >= options.max_blocker_relocations) break;
+                if (reloc_used >= options.max_blocker_relocations || (bounded && trials.exhausted())) break;
@@ -7285,0 +7288 @@
+                    if (bounded && !trials.take()) break;
@@ -7412 +7415,3 @@
-    bool ok = legalize_pass(board, floorplan, options, reference, LegalizeStage::Nearest,
+    const bool pack_first = options.allow_side_flip && std::getenv("ITEM300_TWO_SIDED");
+    bool ok = legalize_pass(board, floorplan, options, reference,
+                            pack_first ? LegalizeStage::Repack : LegalizeStage::Nearest,
@@ -7415 +7420 @@
-        if (unplaced.empty()) break;
+        if (unplaced.empty() || pack_first) break;
@@ -7637 +7642 @@
-    if (options.fast_legalize && options.max_swap_passes > 0 && options.mode != PlacerMode::Off)
+    if (options.max_swap_passes > 0 && options.mode != PlacerMode::Off)
@@ -8243 +8248,11 @@
-                         const PlacerOptions& options) {
+                         const PlacerOptions& requested) {
+    auto options = requested;
+    std::vector<Box> front, back;
+    const char* requested_sides = std::getenv("ITEM300_TWO_SIDED");
+    if (requested_sides && std::string_view(requested_sides) == "1") {
+        for (const auto& part : board.parts) {
+            if (part.locked)
+                (part.side == PlacerSide::Front ? front : back).push_back(placer_part_courtyard_world(part));
+        }
+        if (placer_use_two_sided_pack(true, front, back)) options.allow_side_flip = true;
+    }
```

## Verification gates

GCC 13.4.0 and GCC 14.3.0 built the Release router and the new Catch2
tests with warnings treated as errors and FP contraction disabled. The
standalone suite also passed Clang 21.1.8 ASan and UBSan. LLVM covered 51/51
lines and all 34 branches of the new source. Python covered 115/116
statements of the DSN tool. The 15 original sweep tests passed.
The live sweep trace contained 102 local AF_UNIX socket calls and no
IPv4 or IPv6 socket calls. The compiler tests and Python unit tests used no
external network calls.

Separate seed-1 inferred runs with `--threads 1` and `--threads 4` produced
identical board and report SHA-256 digests for each board. On ecc83, the
mixer and video these also matched the unmodified base at one thread.
The `inferred_thread_checks` entry contains those digests. The measured
StickHub placements in the 12-row run took 7.017–10.902 seconds. Times
document completion within the helper timeout only.

For the standalone checks, set `CXX` to each compiler in turn. Use the
local Catch2 v3 installation. The distribution Catch2 archive here required
linking against the system GCC 15 C++ runtime. Clang used GCC 14 headers.

```sh
"$CXX" -std=c++20 -O3 -Wall -Wextra -Werror -ffp-contract=off -Iinclude \
  src/geometry.cpp src/item300_stickhub_placer_fix.cpp \
  tests/test_item300_stickhub_and_board_mins.cpp \
  -L"$(dirname "$(g++-15 -print-file-name=libstdc++.so)")" \
  -lCatch2Main -lCatch2 -pthread -o "$VERIFY/tests"
"$VERIFY/tests"
unset ITEM300_ROUTER
coverage run --include='*/dsn_board_min_enforcer.py' tests/python/test_dsn_board_min_enforcer.py
coverage report -m --fail-under=95
python3 tests/python/test_net_weight_sweep.py
```
