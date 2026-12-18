# Item 99. Clearance metrics on the default routes

I tested [bb5cc07d](https://github.com/lfarrand/hyperroute/commit/bb5cc07d5b76d74450a5e18ec96d1a8d92fc47b9)
on top of main at `d3527a1a`. KiCad 10.0.9 checked each board before and after routing.
The [earlier checks](../2026-12-17_item99-clearance/README.md) cover the optional route stage scale.
These runs used the original clearance rules.

| Suite | KiCad connections | Complete boards | Vias | Expansions | New DRC errors |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Demos](../../history/pc/0030_2026-12-18_pr-281-clearance-metrics-on-windows_bb5cc07.json) | 2,805/2,835 | 5/8 | 1,465 | 1,305,287,321 | 0 |
| [KRT](../../history/krt-boards/0023_2026-12-18_pr-281-clearance-metrics-on-krt-boards_bb5cc07.json) | 3,940/4,688 | 10/21 | 1,724 | 3,803,829,680 | 0 |

All 29 [sessions](results.json) matched the [item 97 records](../2026-12-18_item97-geometry/results.json)
byte for byte. Each board kept the same DSN body, open connections by net, search count,
expansions, tracks and vias. The 977 existing DRC errors stayed unchanged in total.
No board gained a violation or a class width error. The regression limits still apply.

## Reading the clearance results

The report measures the copper before the session writer rounds its coordinates.
The minimum ratio compares the measured gap with the required clearance.
The tight segment share counts the fraction of measured segments within 10% of the rule.
Both fields match the raw route report and the history record on every board.
On `qfn_underpad_coupling` the router wrote no tracks, so both values are `null`.
On `cap_chain` and `qfn_diffpair_escape` the share is zero.

## Reproduce the comparison

See the [run details](run.json) for build flags, binary hash, power settings and the seven
other router versions. Only KiCad Routing Tools changed, from `92fc26591` to `efe846450`.
The comparison workflow runs separately on main. These PC records contain only HyperRoute.

The PC was in use. The times do not establish a speed difference. The CLI and Python
module both reported KiCad 10.0.9 before each group. I used ordinary pages, the default
32 threads, stripped pours and a 3,600 s process cap. The saved [demo](demos.json.gz)
and [KRT](krt.json.gz) runs replace local directory prefixes with portable names.

From the repository root, run each command in turn with the Release binary on the path.

```sh
python tools/bench.py --router hyperroute --demos --route-timeout 3600 --out demo-output --json demos.json
python tools/ci_regression.py --baselines full demos.json
python tools/bench.py --router hyperroute --boards bench/corpus/krt --route-timeout 3600 --out krt-output --json krt.json
```

## Additional checks

The [gate results](gates.json) include the five small demos, three synthetic rule boards
and ColdFire with the escape planner. ColdFire connected 534 of 534. All nine sessions
matched across two runs at 32 threads and a third at one thread.
Moving Q1 on `pic_programmer` opened three connections. Moving C105 on ColdFire opened two.
Incremental routing restored all five, preserved untouched nets and introduced no DRC errors.

The separate StickHub refill test kept pours. KiCad counted 100 of 128 connections and
the router counted 102 of 113. No previously connected GND pad pair was lost.
This partial result is outside the two default suites.
