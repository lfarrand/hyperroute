# `hypot` in the exact checks: two changes tried, 2026-11-20

A sampled profile of StickHub-rules-sealed (**synthetic**) put 46% of its processor time in the
C library's `hypot`, called by `norm()` from the exact clearance checks. Lee asked for both ways
round it to be tried. Base is `main` at `13a9977`.

- **A, compare squares:** `segment_shape_closer` and `segment_shape_clear` in `src/geometry.cpp`
  answer `dist_segment_shape(...) < limit` (and `>=`) from squared lengths, and take the length
  itself only when the square is within one part in 10^9 of the limit. The two exact checks of
  `src/router_search.cpp` (`exact_ok`, `edge_blocker`) call them. Same answer by construction;
  a test compares it with the distance on random shapes at and around the limit.
- **B, `sqrt`:** the runs and test totals below are from the unguarded
  `std::sqrt(x*x + y*y)` prototype. It may differ from `hypot` in the last bit and overflow
  for coordinates beyond about 1e154 µm. The proposed `norm()` uses `sqrt` only for a sum of
  squares in [1e-280, 1e280], and `std::hypot` otherwise, including zero, infinities and NaN.
  The recorded B timings do not measure that guarded implementation.
- **A+B:** both.

## Result

Every run of every variant wrote the session of the base build, byte for byte after the line
that holds the file's name, with the same expansions: ecc83-pp, complex_hierarchy, multichannel
(the gate's unrouted board, and the routed one), pic_programmer, StickHub, interf_u,
interf_u-rules (synthetic), StickHub-rules-sealed (synthetic) and coldfire. The base build's
round trip had no new DRC violation on the gate's boards.

Router seconds, runs interleaved (base, A, B, ...), one router at a time, 2 threads:

| board | base | A | B | A+B |
|---|---|---|---|---|
| StickHub-rules-sealed (synthetic) | 265.2, 293.7, 249.4 | 176.4, 173.9, 174.2 | 187.8, 180.4, 184.6 | 176.1, 169.2 |
| interf_u-rules (synthetic) | 82.7, 74.7 | 72.9, 72.5 | 70.4, 70.6 | |
| interf_u | 24.8, 24.9 | 25.5, 23.2 | 24.1, 22.6 | |
| coldfire | 218.4 | 209.3 | 207.8 | |

- StickHub-rules-sealed, medians: A 1.52x, B 1.44x. The base runs spread from 249 s to 294 s;
  A's and B's ranges do not overlap each other or the base's.
- interf_u-rules: about 1.03x to 1.17x for either, from two runs each.
- interf_u and coldfire: inside what this VM's 10% drift can show. The five small boards take
  under 10 s and show nothing.
- 46% of the samples did not become 1.85x: the squares, the divisions and the intersection
  tests that feed each length are still paid.

## How it was run

GCC 13.3.0, Release (`-O3`), the 2-core cloud VM (Intel Xeon at 2.10 GHz), KiCad 10.0.8.
`tools/kicad_roundtrip.py run BOARD OUT ROUTER` once per board with the base build, through a
script that kept the router's arguments; each variant was then run with those arguments on the
same DSN. `runs.jsonl` has every run.

`ctest`: base 167 of 167, A 170 of 170 (three new cases), B 167 of 167, A+B 170 of 170, golden
hashes included, on Linux only.

## Not shown here

- Windows and macOS: B and A+B depend on `sqrt` and `hypot` agreeing where it matters; only the
  golden hashes in CI on the three platforms say whether they do there.
- video, and any real board. No run on Lee's PC.
- The 8-demo benchmark record: the output did not change, so none was made.
