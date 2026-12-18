# Item 81. Parallel endgame and region checks

I tested [53afac2f](https://github.com/lfarrand/hyperroute/commit/53afac2ff4e49feaf438c041cef720531ab82266) against
main at `c0e2d031`. The two changes restore the serial priority in the endgame
and commit the second chance results in the original batch order.
Both switches stay off by default.

| Suite | KiCad connections | Default vias | Default expansions | New DRC errors |
| --- | ---: | ---: | ---: | ---: |
| [Demos](../../history/pc/0032_2026-12-18_pr-267-default-endgame-on-windows_53afac2.json) | 2,805/2,835 | 1,465 | 1,305,287,321 | 0 |
| [KRT](../../history/krt-boards/0025_2026-12-18_pr-267-default-endgame-on-krt-boards_53afac2.json) | 3,940/4,688 | 1,724 | 3,803,829,680 | 0 |

The [default runs](results.json) matched the [item 98 sessions](../2026-12-18_item98-pour-layer-cost/results.json)
byte for byte on all 29 boards. Searches, expansions, vias, open counts by net and
clearance measurements matched. All 977 existing DRC errors kept their signatures.

With [region decomposition](rnd.json) at 16 requested threads, each board kept its
default connection count. KiCad found no new violations. Only `interf_u` changed its
session from the default. It kept 198 of 200 connections and used 83 vias instead
of 86. All 29 sessions matched the earlier RND results at `62696d29`.

## Limits

The [earlier tests](../2026-12-17_mc9-wave-losses/README.md) cover the parallel
endgame alone and the synthetic boards. This repeat covers the standard boards at
default settings and with `--rnd-decompose`. It does not repeat the synthetic runs.

The synthetic quality check still fails. With global routing, RND lost seven
connections on synthetic `video-4x`. On synthetic `video-8x`, the parallel endgame
lost three even without the tree or portals. The first change to copper remains
unknown. The 1.5× target still needs an exclusive PC test after the quality checks.

## Reproduce the comparison

The [run details](run.json) include the build, binary hash, power settings, group times
and versions of the seven other routers. Those versions stayed the same as for item 98.
The comparison workflow runs separately on main. The PC was in use, with ordinary pages.
These times do not establish a speed difference. Both KiCad interfaces reported 10.0.9.

Run these commands in sequence from the repository root with the Release binary on the path.

```sh
python tools/bench.py --router hyperroute --demos --route-timeout 3600 --out demos-out --json demos.json
python tools/ci_regression.py --baselines full demos.json
python tools/bench.py --router hyperroute --boards bench/corpus/krt --route-timeout 3600 --out krt-out --json krt.json
```

For the RND repeat, change both output paths in each benchmark command and append
`-- --threads 16 --rnd-decompose`. The [demo](demos.json.gz) and [KRT](krt.json.gz)
files contain the default results with portable paths.

The [local checks](gates.json) cover regression, determinism, the escape planner,
incremental routing, via conversion and the StickHub refill. The three rule boards
are synthetic. The refill check verifies that all previously connected GND pad
pairs stay connected. It does not require a complete route.
