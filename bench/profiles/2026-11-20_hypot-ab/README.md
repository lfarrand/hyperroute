# `hypot` in the exact checks: two changes tried, 2026-11-20

**The change as it stands is B with two additions, measured again on 2026-11-21: the first section.
The rest of this page is the first trial of 2026-11-20, kept as it was run: its B is the bare
one-line `sqrt`, before the additions, against the `main` of that day.**

## The change as it stands, measured 2026-11-21

`norm()` (`include/kr/geometry.hpp`) returns `sqrt(x*x + y*y)` when that sum is between 1e-280
and 1e280 and `std::hypot(x, y)` otherwise (a coordinate beyond about 1e140 or below 1e-140, the
zero vector, infinity, NaN). `pull_tight` (`src/smooth.cpp`) counts its old run as touching
same-net copper within 1e-6 um and its new run only outright, so that a tangent contact is kept
whichever way its gap rounds. Both additions came from review: a circle at 1e155 was missed and a
removed wire got an infinite length; and a pad exactly tangent to a track computed a gap of 0
with `hypot` and 1.4e-14 um with `sqrt`.

Base is `main` at `593144f` (item 23 merged), the change is the branch with that `main` merged.
Same machine, method and boards as below; `runs-final.jsonl` has every run.

- **Output:** the session of `main`, byte for byte after the line that holds the file's name,
  and the same expansions, on all ten boards.
- **StickHub-rules-sealed (synthetic), three interleaved pairs:** `main` 275.7, 274.1, 270.5 s;
  the change 204.3, 208.6, 197.2 s: **1.34x by the medians**.
- interf_u-rules (synthetic): 85.5 against 78.7 s, one pair. coldfire: 240.1 against 235.8 s,
  one pair. interf_u: 27.5 against 27.0 s. All three inside what this VM can show.
- `ctest`: 182 of 182, golden hashes included (Linux).
- The 1.34x is less than the first trial's 1.44x. The VM was slower that morning (the bare
  `sqrt` build, run once more beside the guarded one, took 199.0 s against 208.3 s, where it
  had taken 180 to 188 s the evening before), and the range check costs a few percent at most:
  one pair is not enough to say how much.
- The 8-demo benchmark is record 0015 in `docs/BENCHMARK_HISTORY.md`.

# The first trial, 2026-11-20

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
  The B timings of this first trial do not measure that guarded implementation; the section
  above does.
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
