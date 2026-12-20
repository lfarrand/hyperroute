# Item 98. Track costs on inner layers with pours

I tested [0b3383af](https://github.com/lfarrand/hyperroute/commit/0b3383af0c3641bf3685ab4ba97aedc10279dcd3)
against main at `a0cdbaf7`. The option stays off by default. Check each signal in KiCad
after you refill the zones. The video test gained 123 connections overall but lost
the connection to pad 11 of U24 on `/X_IRQ`.

## Standard benchmark

| Suite | KiCad connections | Complete boards | Vias | Expansions | New DRC errors |
| --- | ---: | ---: | ---: | ---: | ---: |
| [Demos](../../history/pc/0031_2026-12-18_pr-280-default-track-costs-on-windows_0b3383a.json) | 2,805/2,835 | 5/8 | 1,465 | 1,305,287,321 | 0 |
| [KRT](../../history/krt-boards/0024_2026-12-18_pr-280-default-track-costs-on-krt-boards_0b3383a.json) | 3,940/4,688 | 10/21 | 1,724 | 3,803,829,680 | 0 |

All 29 [default sessions](results.json) matched the [item 99 sessions](../2026-12-18_item99-clearance/results.json)
byte for byte. The DSN bodies, counts of open connections by net, searches, expansions,
tracks, vias and clearance measurements matched. The boards had 977 DRC errors before
and after routing. No board gained a violation or a class width error.

The harness strips pours. In the [repeat with the option on](enabled.json), each layer
had zero pour cover and a cost of 1. All 29 sessions matched their default sessions.
These two suites check the case where the option has no effect.

## Tests with pours

These four separate runs kept the pours and used the same inputs as the
[17 December tests after C10](../2026-12-17_item98-pour-layer-cost/README.md#checks-after-the-c10-update).
All four session hashes matched those tests. KiCad refilled each board before it checked
connectivity. No run added a DRC violation. The reported track shares agreed with the
session lengths within 0.01 percentage point on each layer.

| Board | Inner share off → on | KiCad connections off → on | Vias off → on |
| --- | ---: | ---: | ---: |
| ColdFire | 42.36% → 6.29% | 453 → 469 of 478 | 446 → 488 |
| Video | 48.76% → 10.90% | 1,204 → 1,327 of 1,345 | 1,070 → 1,447 |

On video, the option closed 11 signal connections and 113 power connections.
The router reported no room at U24-11. KiCad confirmed the new open on `/X_IRQ`.
The [four reports](retained.json) include all 193 open connections and the router's
findings. A pair can refer to the same zone at both ends. Of the 193 pairs, 178 had
the same endpoint descriptions and positions as on 17 December. This comparison
includes pad identifiers and ignores identifiers that KiCad assigns to new tracks
and vias. The number of opens on each net stayed the same. With the option on,
all 18 endpoint pairs on video matched.

The router counts a path to a via site inside a pour outline. KiCad checks the copper
after refill. The counts differed only on power nets. With the option on, KiCad found
nine more opens on ColdFire (five on GND, four on +3.3V) and 13 more on video
(ten on GND, three on +5V). With it off, the differences were 25 and 125.
Use the KiCad counts. The cause of the power differences and a way to keep the
signal connection remain open.

## Reproduce the checks

See the [run details](run.json) for the compiler, binary hash, group times and seven
other router versions. KiCad Routing Tools changed from `efe846450` to `9aac81066`.
The comparison workflow runs separately on main. These PC records contain only HyperRoute.

The PC was in use. The times do not establish a speed difference. The CLI and Python
module both reported KiCad 10.0.9 before each group. I used ordinary pages and the
default 32 threads. The [demo](demos.json.gz) and [KRT](krt.json.gz) results replace
local directory prefixes with portable names.

From the repository root, run these commands in sequence with the Release binary on the path.

```sh
python tools/bench.py --router hyperroute --demos --route-timeout 3600 --out demo-output --json demos.json
python tools/ci_regression.py --baselines full demos.json
python tools/bench.py --router hyperroute --boards bench/corpus/krt --route-timeout 3600 --out krt-output --json krt.json
```

For the enabled repeat, use new output paths and append `-- --pour-layer-cost` to each
benchmark command. For the separate tests, set `BOARD` to the path of the ColdFire or
video demo board. Use separate output paths for each board.

```sh
python tools/bench.py --router hyperroute --keep-pours --route-timeout 3600 --out cost-off --json off.json "$BOARD"
python tools/bench.py --router hyperroute --keep-pours --route-timeout 3600 --out cost-on --json on.json "$BOARD" -- --pour-layer-cost
```

The [local checks](gates.json) include the five small demos, three synthetic rule boards
and ColdFire with the escape planner. ColdFire connected 534 of 534. All nine sessions
matched across two runs at 32 threads and a third at one thread.
Incremental routing restored three connections after the Q1 move on `pic_programmer`
and two after the C105 move on ColdFire. It preserved untouched nets and added no DRC errors.
The separate StickHub refill check kept all previously connected GND pad pairs.
KiCad counted 100 of 128 connections. The router counted 102 of 113.
