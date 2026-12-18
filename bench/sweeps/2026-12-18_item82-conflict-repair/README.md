# Item 82. Joint conflict repair after item 81

I tested [52d98c6d](https://github.com/lfarrand/hyperroute/commit/52d98c6de0220ab11dff9b42411a0425ba6acc08) against
main at `4ff74d3e`. The [default sessions](results.json) matched
[item 81](../2026-12-18_item81-endgame/results.json) byte for byte on all 29 boards.
KiCad 10.0.9 found no new DRC violations in either run.

| Suite | Connections by default | Connections with repair | Vias by default | Vias with repair | Expansions by default | Expansions with repair |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [Demos](../../history/pc/0033_2026-12-18_pr-271-default-routing-on-windows_52d98c6.json) | 2,805/2,835 | 2,806/2,835 | 1,465 | 1,466 | 1,305,287,321 | 1,309,634,518 |
| [KRT](../../history/krt-boards/0026_2026-12-18_pr-271-default-routing-on-krt-boards_52d98c6.json) | 3,940/4,688 | 3,941/4,688 | 1,724 | 1,730 | 3,803,829,680 | 3,817,042,115 |

[Joint repair](repair.json) closed `/U7D-` on `StickHub` (222 to 223 of 226)
and `/DDR3 16x1/SDQ2` on `fb_t2q_human` (118 to 119 of 139).
No net lost a connection. The other 27 sessions were unchanged.
With eight threads requested, all 29 repair sessions matched the
[earlier one-thread and eight-thread results](../2026-12-17_mc10-conflict-repair/after-105.json).
The current run did not repeat the one-thread repair sweep.

## Reproduce the comparison

Put the Release build on the search path. From the repository root, run one command at a time.

```sh
python tools/bench.py --router hyperroute --demos --route-timeout 3600 --out demos-out --json demos.json
python tools/ci_regression.py --baselines full demos.json
python tools/bench.py --router hyperroute --boards bench/corpus/krt --route-timeout 3600 --out krt-out --json krt.json
```

For the repair run, give each benchmark a new output directory and JSON path and
append `-- --threads 8 --conflict-repair`. The [demo](demos.json.gz) and [KRT](krt.json.gz)
files contain the default runs with portable paths. The [run details](run.json) include
the build, input settings, group times and the versions of the seven other routers.
Their versions matched the previous record. The comparison workflow runs separately on main.

The [local checks](gates.json) include regression, determinism, the planner,
incremental routing, live via conversion and the StickHub refill. The three rule boards
are synthetic. The refill check preserved all connected ground pad pairs. The refill
route was incomplete.

## Limits

Joint repair stays off by default. The PC was in use with ordinary pages. These runs
support no speed claim. Track A still needs an exclusive PC session to measure memory
stalls with AMD uProf IBS before deciding whether to test an AMAC prototype.
