# Legality tests a cost test placed first would skip: counts (2026-11-21)

`counts.csv` holds one row per board: the counters of `--count-cost-first`
(`work.legality` in the router's report) beside the board's score.

- **Build:** `main` at `6603df8` plus the counter (branch `perf/count-cost-first-legality`),
  Release, GCC 13, the 2-core cloud VM.
- **Boards:** KiCad 10.0.8's eight demos at default settings (`tools/bench.py --demos`), and
  two **synthetic** boards made by `tools/rule_corpus.py` from StickHub (`StickHub-rules` and,
  with `--sealed`, `StickHub-rules-sealed`), routed with `tools/bench.py --boards`.
- **Command:** `tools/bench.py --router BUILD/hyperroute --demos --route-timeout 1200 -- --count-cost-first`
  (and `--boards DIR --route-timeout 1500` for the two synthetic boards).
- **What the columns are:** `cell`, `disk`, `exact`, `edge` are the legality tests the A* loop
  ran on a track neighbour, by kind; `*_skippable` those whose neighbour a cost test placed
  first would have rejected; `skippable_relaxed` the neighbours it would have rejected that
  the loop then accepted (0 on every board). `new_violations` is KiCad's DRC against the
  unrouted board.
- **How far to trust it:** these are counts and do not depend on the machine or on what else
  it was doing (the two bench runs overlapped, and a test run overlapped the first). The times
  of the runs are not kept for that reason. One run per board; the counters are equal at 1 and
  4 threads in the unit tests, not checked so on these boards.
- **Not done:** nothing was skipped, so no time was measured; via moves are not counted.
