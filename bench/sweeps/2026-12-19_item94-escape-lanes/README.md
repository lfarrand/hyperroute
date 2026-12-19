# Item 94. Escape lanes after item 82

At [80b3995a](https://github.com/lfarrand/hyperroute/commit/80b3995ad0463e5b6c9e6dc16fa69e9274b425fa), all 29
[default sessions](results.json) matched [item 82](../2026-12-18_item82-conflict-repair/results.json)
byte for byte. The base was `c105a292`. KiCad 10.0.9 found zero new DRC violations
in both runs. Escape lanes cost 25 connections overall and used 264 more vias.
The option stays off by default.

| Suite | Default connections | With lanes | Gains by net | Losses by net | Default expansions | Expansions with lanes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| [Demos](../../history/pc/0034_2026-12-19_pr-278-default-routing-on-windows_80b3995.json) | 2,805/2,835 | 2,793/2,835 | 19 | 31 | 1,305,287,321 | 1,395,717,399 |
| [KRT](../../history/krt-boards/0027_2026-12-19_pr-278-default-routing-on-krt-boards_80b3995.json) | 3,940/4,688 | 3,927/4,688 | 132 | 145 | 3,803,829,680 | 3,975,375,601 |
| Both | 6,745/7,523 | 6,720/7,523 | 151 | 176 | 5,109,117,001 | 5,371,093,000 |

## What changed

The [lane reports](lanes.json) give session hashes and changes in open connections
by net. Each gain means one fewer open connection on a net. Gains and losses on
different nets can cancel out in a board total.

Only OrangeCrab used negotiable guides. Glasgow lost 13 connections overall
against the current default without using any negotiable guides. Item 94 still
needs to separate the effects of fixed and negotiable lanes.

Compared with the [C10 lane run](../2026-12-17_item94-escape-lanes/c10-lanes.json),
27 sessions matched. Glasgow gained one connection on `+3V3` (731 to 732 of 811).
Splitflap stayed at 201 of 201 and used 132 vias instead of 133.

| Board | Default connections | With lanes | Gains | Losses | Default vias | Vias with lanes |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `ecc83-pp` | 20/20 | 20/20 | 0 | 0 | 0 | 0 |
| `interf_u` | 198/200 | 193/200 | 1 | 6 | 86 | 91 |
| `pic_programmer` | 125/125 | 125/125 | 0 | 0 | 4 | 5 |
| `StickHub` | 222/226 | 222/226 | 0 | 0 | 50 | 50 |
| `multichannel_mixer-unrouted` | 160/160 | 160/160 | 0 | 0 | 38 | 40 |
| `complex_hierarchy` | 112/112 | 112/112 | 0 | 0 | 1 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | 533/534 | 0 | 1 | 359 | 369 |
| `video` | 1434/1458 | 1428/1458 | 18 | 24 | 927 | 966 |
| `cap_chain` | 4/4 | 4/4 | 0 | 0 | 0 | 0 |
| `esp_prog` | 45/46 | 45/46 | 0 | 0 | 14 | 20 |
| `fb_t2q_fresh` | 115/139 | 118/139 | 13 | 10 | 124 | 101 |
| `fb_t2q_human` | 118/139 | 117/139 | 11 | 12 | 115 | 145 |
| `fb_t2q_pairs` | 115/139 | 118/139 | 13 | 10 | 124 | 101 |
| `fb_t2q_pairs2` | 118/139 | 122/139 | 12 | 8 | 103 | 131 |
| `flat_hierarchy` | 127/127 | 127/127 | 0 | 0 | 2 | 5 |
| `glasgow_revC` | 745/811 | 732/811 | 10 | 23 | 279 | 318 |
| `haasoscope_pro_max_test` | 336/544 | 341/544 | 25 | 20 | 173 | 251 |
| `lvds_converter_dualclk` | 54/54 | 54/54 | 0 | 0 | 17 | 21 |
| `orangecrab_ext_pll` | 548/735 | 540/735 | 21 | 29 | 146 | 127 |
| `qfn_csi_underpad_diff` | 4/4 | 4/4 | 0 | 0 | 3 | 3 |
| `qfn_diffpair_escape` | 1/1 | 1/1 | 0 | 0 | 0 | 0 |
| `qfn_interior_pads` | 3/3 | 3/3 | 0 | 0 | 0 | 0 |
| `qfn_underpad_coupling` | 0/0 | 0/0 | 0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 181/227 | 181/227 | 0 | 0 | 78 | 78 |
| `sonde_u` | 66/66 | 66/66 | 0 | 0 | 3 | 9 |
| `splitflap_driver` | 201/201 | 201/201 | 0 | 0 | 96 | 132 |
| `tigard` | 290/290 | 287/290 | 0 | 3 | 110 | 131 |
| `ulx3s` | 691/827 | 688/827 | 27 | 30 | 264 | 286 |
| `watchy` | 178/192 | 178/192 | 0 | 0 | 73 | 73 |

## Reproduce the comparison

Put the Release build on the search path. From the repository root, run one command at a time.

```sh
python tools/bench.py --router hyperroute --demos --route-timeout 3600 --out demos-out --json demos.json
python tools/ci_regression.py --baselines full demos.json
python tools/bench.py --router hyperroute --boards bench/corpus/krt --route-timeout 3600 --out krt-out --json krt.json
```

For the lane run, give each benchmark a new output directory and JSON path and
append `-- --threads 8 --escape-lanes`. The [demo](demos.json.gz) and [KRT](krt.json.gz)
files contain the default runs with portable paths. The [run details](run.json)
include the builds, settings and versions of the seven other routers. The tscircuit
version changed from 0.0.1182 to 0.0.1183. The other six were unchanged. The comparison
workflow runs separately on main.

The [local checks](gates.json) include regression, determinism, via conversion,
incremental routing and the StickHub refill. The three rule boards are synthetic.
The refill left some connections open but preserved all connected GND pad pairs.
The separate ColdFire escape planner connected 534 of 534. Escape lanes connected 533.

The PC was in use with ordinary pages. This run supplies no speed comparison.
The full lane sweep requested eight threads. The exclusive PC tests and the
comparison across thread counts remain open.

## Losses by net after PR #278

This offline check uses the [lane reports](lanes.json) above. For each board,
take the BGA regions and the connector regions with at least one proposed lane.
Include a BGA if the planner rejected its pattern with `partial_escape_rollback`.
Match their references to the pads in the [KRT boards](../../corpus/krt/).
For each net in `closed_delta`, check which groups contain a pad on that net.
Sum positive values as gains and the magnitudes of negative values as losses.
A pad in a group need not have a lane.

| Net has a pad on | Glasgow gains | Glasgow losses | OrangeCrab gains | OrangeCrab losses |
| --- | ---: | ---: | ---: | ---: |
| BGA and connector | 0 | 5 | 7 | 6 |
| BGA only | 7 | 7 | 14 | 11 |
| Connector only | 0 | 11 | 0 | 3 |
| Neither | 3 | 0 | 0 | 9 |
| Total | 10 | 23 | 21 | 29 |

On Glasgow, U30 failed the half-array check. The router used 101 of the
151 fixed lanes from 11 connectors. It used no guides. The losses include
three on `+3V3` and two each on `/IO_Banks/VIOB` and `/IO_Banks/IO_Buffer_B/Z1`.
The [earlier control](../2026-12-17_item94-escape-lanes/README.md#glasgow)
changed only the lane option.

On OrangeCrab, U1, U2 and U7 each had two guides for 20 routable pads.
U3 had 84 for 273. Eight connector regions supplied 54 more guides.
There were no fixed lanes. The losses include five on `/sheetHyperRAM/RAM_VDD`
and two on `/sheetHyperRAM/RAM_VDDQ`. Neither net touches these regions.
The [earlier BGA-only run](../2026-12-17_item94-escape-lanes/README.md#orangecrab-checks)
also connected 540 of 735. Removal of the connector guides alone did not
increase that count.

These results isolate the two types of lane plan. They do not identify
which lane caused an open connection. A test of only the nets common to
both groups would miss losses on both boards.

### Planner check for PR #288

The saved DSN files from the earlier lane tests match the two `dsn_body_sha256`
values in [lanes.json](lanes.json). The hash excludes the first line.
I called `plan_directional_escape_lanes_raw` on each file with the 100 µm
grid below. I used the default options with `escape_lanes` on, applied
`with_margin` once and let the planner select the nets. The project rule
floors on Glasgow match the defaults. OrangeCrab has no project file here.

| Board | Grid origin in µm | Cells per layer | At `345e8540` | With the check | Regions with `mixed_escape_rollback` |
| --- | --- | --- | --- | --- | ---: |
| Glasgow | (49800, -120200) | 805 × 495 | 151 fixed lanes, 38 vias | 0 lanes, 0 vias | 11 |
| OrangeCrab | (134250, -114650) | 513 × 234 | 144 guides, 25 vias | 0 lanes, 0 vias | 12 |

Use the pad offsets and border from `src/router_grid.cpp`. The standalone
planner with the outline as its origin gave only 139 guides on OrangeCrab.
With the aligned grid the base counts match the lane reports. U30 kept its
earlier `partial_escape_rollback` reason on Glasgow.

This check stops before route search. It does not show how many connections
the router will make or whether KiCad will find new violations. Repeat the
29-board comparison before accepting this rule.
