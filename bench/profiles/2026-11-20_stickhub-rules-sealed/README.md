# Profile by function: StickHub-rules-sealed (synthetic), 2026-11-20

Where the time of the high-clearance case goes, by function. Made for plan item 10 while asking
whether compiler auto-vectorisation could help. **StickHub-rules-sealed is synthetic**: KiCad's
StickHub demo with a POWER and an HV class added by `tools/rule_corpus.py --sealed`. It is not
evidence about any real board.

Two runs of the same board at commit `13a9977`, GCC 13.3.0, on the 2-core cloud VM (Intel Xeon
at 2.10 GHz), KiCad 10.0.8, 2 threads, pours stripped, nothing else routing or building. Both
gave 16,362,627 expansions and 62,366,871 exact checks, the counts `docs/PERFORMANCE.md` gives
for this board; 213 of 233 connections by the router's count (206 of 226 by KiCad's); 0 new DRC
violations. The board: `tools/rule_corpus.py OUT --sealed StickHub.kicad_pcb`, then
`tools/kicad_roundtrip.py run OUT/StickHub-rules-sealed.kicad_pcb WORK ROUTER`.

## 1. The ordinary build, sampled (the one to rely on)

- Build: Release with `-DCMAKE_CXX_FLAGS=-g -DKR_BUILD_TESTS=OFF`: `-O3` as shipped, plus
  symbols.
- Sampler: gperftools' `libprofiler` (2.15), preloaded, 100 samples a second of processor time:
  `LD_PRELOAD=libprofiler.so CPUPROFILE=cpu.prof hyperroute ...`, read with `google-pprof --text`.
- 276.6 s of routing, 27,447 samples.
- `sampling_flat.txt`: the first rows by self time. `sampling_cumulative.txt`: chosen rows with
  the time of everything they call.

| what | share of the samples |
|---|---|
| `exact_ok` and everything under it | 86.3% |
| of which the C library's `hypot` (shown by pprof as `kernel` and `__hypot`: glibc's `e_hypot.c`) | 46.3% |
| of which `segments_intersect` | 11.7% |
| of which `point_in_polygon` (two rows) | 8.9% |
| the grid's disk loops: `occupancy` 4.6%, `static_ok` 1.5%, `wire_ok` 1.0% | 7.2% |

- Why `kernel` counts as `hypot` (added 2026-11-29, after review of #40). pprof gave the row
  only the name `kernel` and no caller. Two things tie it to `hypot`, and neither is a call
  graph:
  - The name. Since glibc 2.35, `sysdeps/ieee754/dbl-64/e_hypot.c` holds a static function
    `kernel(ax, ay)`, which `__hypot` calls. glibc 2.34 has no such function. The VM ran
    glibc 2.39 (Ubuntu 24.04): this run did not record it, but the same 2-core VM, on the same
    day and at the same commit `13a9977`, recorded it for `bench/sweeps/2026-11-20_micro-ab/`.
  - The A/B run. #42 changed only `norm()`, from `std::hypot` to `sqrt`, and the sessions
    stayed byte for byte the same. StickHub-rules-sealed went from 278.9 s to 201.4 s by the
    medians (`bench/profiles/2026-11-20_hypot-ab/`), so 28% of the time went. `__hypot` alone
    is 10.7% of these samples. If `kernel` were not part of `hypot`, the change could save at
    most that share, for 1.12x. It gave 1.38x, so most of `kernel` went with `hypot`. The A/B
    ran on `593144f`, not `13a9977`, on another day, so this is a check of size, not a split
    of the 46.3%.
- `hypot` is reached through `norm()` in `include/kr/geometry.hpp`, mostly from
  `dist_point_segment` (one call each). `dist_segment_segment` (`src/geometry.cpp`) returns 0
  at once for a pair of segments that cross, and calls `dist_point_segment` four times only for
  a pair that does not; a polygon's distance does that once per edge. `norm()` has other
  callers too: a point against a circle, capsule or polygon edge in `src/geometry.cpp`, and
  direct calls in `src/existing.cpp`, `src/router_search.cpp`, `src/router_escape.cpp`,
  `src/verify.cpp`, `src/router_incremental.cpp` and `src/smooth.cpp`. The profile counts
  `hypot` as a whole; it was not split by caller, so the 46.3% is not all segment pairs.
- `src/router_internal.hpp` already avoids `std::hypot` in the grid router (`len2`), because it
  is not required to be correctly rounded and can differ between C libraries. The exact checks
  still use it.

## 2. An instrumented build (gprof), for the call counts

- Build: Release with `-pg -fno-omit-frame-pointer -fno-inline-functions`. 702 s of routing.
- `gprof_flat.txt`: the first rows of `gprof -b -p`.
- 62.3 M calls of `exact_ok` make 293.9 M calls of `dist_segment_shape` (4.7 shapes a check)
  and 3,972 M of `dist_segment_segment` (13.5 a shape, so mostly polygons), with 531 M of
  `point_in_polygon` and 16,105 M of `dist_point_segment`.
- Its shares (81% exact geometry, 13% disk loops) were read before the sampled run was made.
  They overstate small functions, which this build keeps out of line, and it cannot see inside
  the C library, so it missed `hypot`. Use its counts, not its shares.

## How far to trust it

One board, one machine, one run of each kind. The sampled shares are of processor time on a
board whose time is nearly all in one thread. Nothing here was measured on a real board or on
Lee's PC.
