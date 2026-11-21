# Three quick experiments on the VM, 2026-11-20: `norm()` without `hypot`, AVX2, and the A* weight

The figures behind "Third round" in [docs/LITERATURE.md](../../../docs/LITERATURE.md). They were
made to test three suggestions of the notes kept in
`docs/research/notes-2026-11-20-search-and-partitioning/`. This is not a series of the benchmark
history, and `tools/bench_history.py` does not read it. **No source file on `main` was changed.**

- **Machine:** the 2-core cloud VM (Intel Xeon at 2.10 GHz), Ubuntu 24.04, GCC 13.3.0, KiCad
  10.0.8. One router at a time, nothing else running; all threads (2).
- **Source:** `main` at `13a9977`.
- **Builds**, all Release (`-O3`):
  - `base`: as the repository builds.
  - `v3`: the same with `-DCMAKE_CXX_FLAGS=-march=x86-64-v3` (AVX2 and FMA allowed;
    `-ffp-contract=off` stays, so no fused multiply-add is formed).
  - `sqrt`: an export of the same commit with one line changed, in `include/kr/geometry.hpp`:
    `norm()` returns `std::sqrt(a.x * a.x + a.y * a.y)` in place of `std::hypot(a.x, a.y)`.
    `ctest` on this build: 167 of 167, the golden hashes included.
- **Run with** `tools/kicad_roundtrip.py run BOARD OUTDIR ROUTER` (export, route, import, KiCad's
  DRC), the three builds one after another within a round, so that drift falls on all three.
- **Boards of the build comparison (`builds.jsonl`):** interf_u and coldfire, which are KiCad's
  demos unmodified, and **StickHub-rules-sealed (`sealed` in the file), which is synthetic**
  (`tools/rule_corpus.py --sealed` on KiCad's StickHub demo): it is not evidence about a real
  board.
- **Boards of the weight sweep (`weights.jsonl`):** interf_u, StickHub and pic_programmer, all
  three KiCad's demos unmodified. No synthetic board is in the weight sweep: its StickHub is
  the plain demo, not StickHub-rules-sealed.

## `builds.jsonl`: the three builds

One line per run. `route_s` is the round trip's `route_seconds`; `exp` the router's expansions;
`routed` and `conns` KiCad's count; `new_viol` the number of new KiCad DRC violations;
`ses_sha` the first 16 hex digits of the session file's SHA-256.

| board | rounds | base (s) | v3 (s) | sqrt (s) |
|---|---|---|---|---|
| interf_u | 3 | 25.4, 25.4, 25.5 | 25.9, 25.3, 26.0 | 25.5, 25.7, 25.1 |
| StickHub-rules-sealed (synthetic) | 2 | 269.3, 275.6 | 267.6, 270.0 | 199.1, 187.0 |
| coldfire | 2 | 220.9, 220.3 | 232.0, 220.7 | 220.3, 215.7 |

- On every row of a board the expansions, the routed count, the vias, the track length and the
  session hash are the same for the three builds, and there is no new DRC violation: interf_u
  64,367,582 expansions and 194/200; StickHub-rules-sealed 16,362,627 and 206/226; coldfire
  293,643,806 and 516/534. Those are the figures of `docs/PERFORMANCE.md`.
- **`sqrt` on StickHub-rules-sealed:** 193.0 s against 272.4 s (means of two), 1.41x, with a
  byte-identical session **on GCC and Linux**. Nothing was built with MSVC or Clang, so whether
  the session is the same on Windows and macOS is not known; the golden test on the three
  `build-test` jobs is what would say.
- **`sqrt` on interf_u and coldfire:** no difference that these runs resolve (under 2%).
- **`v3`:** no gain on any of the three boards; coldfire's first round was 5% slower than
  `base` and its second round was within 0.2% of it.

## `weights.jsonl`: `--astar-weight` above 1

One run per row, the `base` build. Expansions do not depend on the machine.

| board | weight 1 | 1.1 | 1.25 | 1.5 | 2 |
|---|---|---|---|---|---|
| interf_u, expansions (M) | 64.4 | 68.2 | 75.5 | 121.6 | 233.8 |
| interf_u, routed of 200 | 194 | 197 | 194 | 194 | 188 |
| interf_u, vias | 67 | 101 | 75 | 86 | 82 |
| StickHub, expansions (M) | 6.9 | 14.2 | 78.1 | 86.5 | 41.1 |
| StickHub, routed of 226 | 224 | 218 | 220 | 216 | 217 |
| pic_programmer, expansions (M) | 5.98 | 6.98 | 7.22 | 6.50 | 5.92 |
| pic_programmer, routed of 125 | 125 | 125 | 125 | 125 | 125 |

No new DRC violation on any row. A weight above 1 makes one search cheaper and the whole run
dearer on interf_u and StickHub: the paths are worse, so negotiation and the later phases do more.
interf_u at 1.1 routes three more connections with 34 more vias and 6% more expansions; that is
one run of one board, and at the same weight StickHub loses six connections.

Not kept: multichannel was run too, but `kicad_roundtrip.py run` without the benchmark's own
handling of that board gave 200/200 with 311 new violations at weight 1, which is not the
benchmark's configuration (160/200, 0 new). Those rows were removed and nothing is concluded
from them.

## Not done

- No run on Lee's PC, on Windows or with MSVC.
- No second synthetic board and no real board with a high-clearance class for `sqrt`.
- `norm()` was not replaced by comparisons of squared distances, which would remove the root
  as well; only the one-line change was measured. Pull request #41 does that, and #42 is the
  same one-line change as `sqrt` here, measured by another session the same evening (1.44x on
  StickHub-rules-sealed, three rounds; `bench/profiles/2026-11-20_hypot-ab/` on its branch).
  These runs were made without knowledge of either and are a second measurement, not a first.
- coldfire and StickHub-rules-sealed have two rounds, not three.
