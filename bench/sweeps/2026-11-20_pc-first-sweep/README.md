# The first thread sweep on Lee's PC, 2026-11-20

The figures behind "On Lee's PC" in [docs/PERFORMANCE.md](../../../docs/PERFORMANCE.md) and behind
findings H8 and H9, decision 19 and items 12, 13 and 27 of [docs/PLAN.md](../../../docs/PLAN.md).
This is not a series of the benchmark history, and `tools/bench_history.py` does not read it.

- **Machine:** AMD Ryzen 9 9950X3D (16 cores, 32 threads), 126 GB, Windows 11 Pro, KiCad 10.0.8.
  In use by Lee throughout; one run per row.
- **Build:** Release, Visual Studio 18 2026, from the clone at `e6d8969` (no file under `src/` or
  `include/` differs from `ca58967`).
- **Run with** `tools/bench.py --threads 1,2,4,8,16,32` per board, then `--threads 8,1` on
  coldfire (`coldfire-rev`), then `tools/determinism.py --project-rules` on interf_u and coldfire.

`sweep.csv`, one row per routing run:
- `order` is the run's place within its sweep; the sweeps ran in the order of the file.
- `route_s` is `bench.py`'s `route_seconds`. The phase columns are the seconds of the router's
  own report (`phases`), with the negotiation passes added up; `passes` is its `iterations`.
- `expansions` is the sum over the report's phases. `routed_router` is the router's own count of
  connections; KiCad's count, which the benchmarks use, was 194/200, 516/534 and 1347/1458 on
  every row. `new_drc` is the number of new KiCad DRC violations.

`determinism.json` is the file `tools/determinism.py` wrote: for each board, two runs on all
cores and one on a single thread gave the session with the hash shown.

Not kept here: the full `bench.py` reports (each row holds the router's whole output) and the
logs. They were in `D:\hr-sweep` on the PC when this was written. The table was made from them by
a script and copied into this folder by hand: if a figure here and one there disagree, theirs is
right.
