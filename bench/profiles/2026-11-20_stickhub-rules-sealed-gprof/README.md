# Profile by function: StickHub-rules-sealed (synthetic), 2026-11-20

Where the time of the high-clearance case goes, by function. Made for plan item 10 while asking
whether compiler auto-vectorisation could help. **StickHub-rules-sealed is synthetic**: KiCad's
StickHub demo with a POWER and an HV class added by `tools/rule_corpus.py --sealed`. It is not
evidence about any real board.

- Commit `13a9977`, GCC 13.3.0, the 2-core cloud VM (Intel Xeon at 2.10 GHz), KiCad 10.0.8,
  2 threads, pours stripped, one run, nothing else routing or building.
- Build: `cmake -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF
  -DCMAKE_CXX_FLAGS="-pg -fno-omit-frame-pointer -fno-inline-functions" -DCMAKE_EXE_LINKER_FLAGS=-pg`.
- Run: `tools/rule_corpus.py OUT --sealed StickHub.kicad_pcb`, then
  `tools/kicad_roundtrip.py run OUT/StickHub-rules-sealed.kicad_pcb WORK hyperroute`.
- Result: 16,362,627 expansions and 62,366,871 exact checks, the counts `docs/PERFORMANCE.md`
  gives for this board on the ordinary build; 213 of 233 connections by the router's count
  (206 of 226 by KiCad's); 0 new DRC violations; 702 s of wall time against the 248 s recorded
  for the ordinary build on another VM, so the seconds here are the instrumented build's.
- `flat.txt`: the first rows of `gprof -b -p` (self time).

## What it says

| group | functions | share of sampled self time |
|---|---|---|
| exact geometry | `orient`, `dist_point_segment`, `point_in_polygon`, `dist_segment_segment`, `segments_intersect`, `dist_segment_shape`, `exact_ok` | 80.9% |
| grid disk loops | `occupancy`, `static_ok`, `wire_ok`, `occupancy_exact` | 13.4% |
| the A* loop itself | `search_window` | 3.8% |

62.3 M calls of `exact_ok` make 293.9 M calls of `dist_segment_shape` (4.7 shapes a check) and
3,972 M of `dist_segment_segment` (13.5 a shape, so mostly polygons), with 531 M of
`point_in_polygon`.

## How far to trust it

- gprof counts every call, and the build keeps small functions out of line so that they can be
  told apart. A function called 16,000 M times (`orient`) pays a call it would not pay when
  inlined, so the geometry's share is overstated by an unknown amount. The call counts are exact.
- The sampled self time totals 158 s of a 702 s run: the rest is the instrumentation.
- One run, one board, one machine. A sampling profiler (`perf`) on the ordinary Release build
  should confirm the split before a design rests on it.
