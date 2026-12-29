# KouRoute on 48 public boards

**28 to 29 December 2026. Keep KouRoute out of the benchmark workflow.** Only `ecc83-pp` passed both runs with the normal settings. The other 47 inputs have a specific exclusion below. Eight boards timed out twice, two failed the fixed-object check and 37 were excluded before routing. PC qualification is still open. The CI job runs only the adapter tests.

The [machine record](results.json) contains the input and output hashes, process logs, repeat checks, KiCad counts and retry tests. Paths in the logs use `<block>` and `<board>` for the working directories. File hashes refer to the original bytes.

## Method

- The host `ub-1` was in use. These are functional checks. The elapsed times in the logs cannot establish speed.
- Used HyperRoute base `0f631677adbfebdc20fe8ff72b2fc108ed96bef1` and [KouRoute 0.6.0](https://github.com/kouhei1970/KouRoute/tree/0f4182337668747ef726efe8151b6e1ddb76bc48). Checked upstream HEAD, cloned the clean MIT source and built `pfr` with `cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 -std=c99 -O2 -lm`. Python 3.14.4 and NumPy 2.3.5 ran the driver. The routing process had no network access.
- Used the installed KiCad 10.0.9 demos and the KRT and complex manifests. Checked file sizes and SHA-256 against `bench/corpus/complex/sources.json` for all 19 complex projects. A missing same-name project stops the run. The multichannel demo has a project with a different name. No project was substituted.
- Ran `python3 tools/kouroute_bench.py --suite SUITE --checkout ../external --build "cc (Ubuntu 15.2.0-16ubuntu1) 15.2.0 -std=c99 -O2 -lm" --repeats 2 --timeout 90 --out OUT` for each suite. Use a new output directory each time. A nonzero suite exit also reports exclusions or incomplete routes.
- Removed free tracks and pours once. Kept locked copper and rule areas. Ran only `route --keep-tracks --no-render` twice on isolated copies with the same placement, layers and rule files. No new vias in pads, blind vias or microvias were permitted. Used the upstream search defaults with a 90 s process limit per attempt.
- Checked the result, file age, project, custom rules, protected objects and pad membership. Refilled with KiCad CLI 10.0.9 and checked all track errors at error severity. Used `pcbnew` for connected pad groups and track and via counts. Open means the sum of groups minus one per net. A via in a pad has its centre on a pad on a shared copper layer.
- The referee rejects a report at the KiCad list limit. A list of 499 unconnected items gives only a lower bound. A complete score requires zero open connections and zero errors, including pre-existing errors. Warnings remain in the tool report.
- Compared normalized copper, pad groups, counts and violation identities. KiCad can report different tracks at the same end of a missing connection. For each end, used the lowest pad UUID on that connected copper, or the item identity if it had no connected pad. Rechecked all saved final boards with this rule and the corrected length sum. A timeout, rejected board or missing result gives no repeatability verdict.

## KiCad demos (8)

One board passed twice. Three inputs were excluded before routing. Three boards timed out twice. One failed the fixed-object check.

| Board | Open before | Outcome | Repeat check | Score or reason |
|---|---:|---|---|---|
| `ecc83-pp` | 20 | Complete | Match | 68 tracks, 203.460931 mm, 0 vias (0 in pads), 13 groups, 0 open, 0 errors (0 new) |
| `interf_u` | 200 | Timeout | No score | 90 s in each attempt |
| `pic_programmer` | 125 | Timeout | No score | 90 s in each attempt |
| `StickHub` | 226 | Timeout | No score | 90 s in each attempt |
| `multichannel_mixer-unrouted` | n/a | Unsupported input | No run | Missing input multichannel_mixer-unrouted.kicad_pro |
| `complex_hierarchy` | 112 | Tool failure | No score | Fixed objects or protected copper changed. 158 zone changes |
| `kit-dev-coldfire-xilinx_5213` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `video` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |

The two `ecc83-pp` outputs have identical normalized copper. The original sum differed by less than 0.000001 nm because the track order changed. Rechecking both saved boards with `math.fsum` gave the same length. The JSON retains the original sums.

Both `complex_hierarchy` runs returned exit 0. Each output added 158 teardrop zones. The fixed-object check rejected both boards. An independent refill found 53 pad groups, zero open connections, 680 tracks, 10 vias, no vias in pads and one silk overlap in each output. The input also had one error. These counts are diagnostic only.

## KRT boards (21)

Fifteen boards had no matching project. One report reached the KiCad limit. Four boards timed out twice. One failed the fixed-object check.

| Board | Open before | Outcome | Repeat check | Score or reason |
|---|---:|---|---|---|
| `cap_chain` | n/a | Unsupported input | No run | Missing input cap_chain.kicad_pro |
| `esp_prog` | n/a | Unsupported input | No run | Missing input esp_prog.kicad_pro |
| `fb_t2q_fresh` | 139 | Timeout | No score | 90 s in each attempt |
| `fb_t2q_human` | 139 | Timeout | No score | 90 s in each attempt |
| `fb_t2q_pairs` | 139 | Timeout | No score | 90 s in each attempt |
| `fb_t2q_pairs2` | 139 | Timeout | No score | 90 s in each attempt |
| `flat_hierarchy` | 127 | Tool failure | No score | Fixed objects or protected copper changed. 229 zone changes |
| `glasgow_revC` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `haasoscope_pro_max_test` | n/a | Unsupported input | No run | Missing input haasoscope_pro_max_test.kicad_pro |
| `lvds_converter_dualclk` | n/a | Unsupported input | No run | Missing input lvds_converter_dualclk.kicad_pro |
| `orangecrab_ext_pll` | n/a | Unsupported input | No run | Missing input orangecrab_ext_pll.kicad_pro |
| `qfn_csi_underpad_diff` | n/a | Unsupported input | No run | Missing input qfn_csi_underpad_diff.kicad_pro |
| `qfn_diffpair_escape` | n/a | Unsupported input | No run | Missing input qfn_diffpair_escape.kicad_pro |
| `qfn_interior_pads` | n/a | Unsupported input | No run | Missing input qfn_interior_pads.kicad_pro |
| `qfn_underpad_coupling` | n/a | Unsupported input | No run | Missing input qfn_underpad_coupling.kicad_pro |
| `rp2350_fpga_eensy_prePlane` | n/a | Unsupported input | No run | Missing input rp2350_fpga_eensy_prePlane.kicad_pro |
| `sonde_u` | n/a | Unsupported input | No run | Missing input sonde_u.kicad_pro |
| `splitflap_driver` | n/a | Unsupported input | No run | Missing input splitflap_driver.kicad_pro |
| `tigard` | n/a | Unsupported input | No run | Missing input tigard.kicad_pro |
| `ulx3s` | n/a | Unsupported input | No run | Missing input ulx3s.kicad_pro |
| `watchy` | n/a | Unsupported input | No run | Missing input watchy.kicad_pro |

Both `flat_hierarchy` outputs added 229 teardrop zones. The tool returned exit 1 twice. Independent refills found 111 pad groups, zero open connections, 834 tracks, 11 vias, no vias in pads and two clearance errors each time. The input also had two errors. The fixed-object check rejected the outputs.

## Complex boards (19)

The referee excluded 17 boards at a report limit. Four custom rules in `bmc-reference-osm` have no constraint. The adapter excluded this board before routing. Both attempts on `ddr5-testbed` timed out.

| Board | Open before | Outcome | Repeat check | Score or reason |
|---|---:|---|---|---|
| `obc-adcs-board` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `artix-dc-scm` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `Marble` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `EDA-03613-V3-1` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (199 malformed_courtyard violations) |
| `ddr5-testbed` | 255 | Timeout | No score | 90 s in each attempt |
| `ducktop2-center` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `haasoscope_pro_adc_fpga_board` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `linecard` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `switch-engine` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `lpddr5-testbed` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `oculink-to-10gbe-adapter` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `iMX8MPLUS-SOM-EVB_Rev_B` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `bmc-reference-osm` | n/a | Unsupported input | No run | Four rules lack a constraint in `bmc-reference-osm.kicad_dru` |
| `satnogs-comms` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `sdi-mipi-video-converter` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `sodimm-ddr5-tester` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `thunderbolt-to-10gbe-adapter` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `thunderbolt-gpu-adapter` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |
| `DFTBoard` | n/a | Unsupported input | No run | Stripped board reached the DRC limit (499 unconnected items) |

## Separate first-pass checks

For each double timeout, repeated the test twice with one cycle and one iteration (`--first-pass`). Used the same stripped input, rules, referee and process limit. The normal timeouts stand. Seven boards gave partial routes. Only `pic_programmer` and `StickHub` matched across both attempts. The other five partial routes differed in copper and pad groups. In particular, `fb_t2q_human` had 98 open connections both times, but different pads were connected. All 14 partial routes had zero DRC errors and zero vias in pads. Values separated by a slash give attempts 1 and 2.

| Board | Repeat check | Pad groups | Open | Tracks | Length (mm) | Vias |
|---|---|---:|---:|---:|---:|---:|
| `interf_u` | Differ | 267 / 263 | 94 / 90 | 1119 / 1116 | 1240.652651 / 1301.508896 | 11 / 12 |
| `pic_programmer` | Match | 125 | 14 | 916 | 1448.474007 | 6 |
| `StickHub` | Match | 149 | 102 | 358 | 95.320519 | 15 |
| `fb_t2q_fresh` | Differ | 179 / 181 | 98 / 100 | 115 / 109 | 50.048023 / 46.570206 | 10 |
| `fb_t2q_human` | Differ | 179 | 98 | 122 / 124 | 54.064318 / 53.919343 | 15 |
| `fb_t2q_pairs` | Differ | 180 / 182 | 99 / 101 | 113 / 103 | 51.826450 / 38.020206 | 10 |
| `fb_t2q_pairs2` | Differ | 181 / 180 | 100 / 99 | 120 / 118 | 54.424726 / 49.943607 | 12 / 11 |
| `ddr5-testbed` | Two timeouts | n/a | n/a | n/a | n/a | n/a |

## Separate retry test

Each strategy used the same grid, three passes and a total limit of 500 cell expansions. The entries give the values for passes 1, 2 and 3. This grid test does not run KouRoute.

| Grid | Strategy | Conflicts | Expansions | Open connections |
|---|---|---|---|---|
| crossing | full | 1, 1, 1 | 67, 80, 89 | 0, 0, 0 |
| crossing | restart failed first | 1, 1, 1 | 67, 67, 67 | 0, 0, 0 |
| crossing | selective | 1, 1, 1 | 67, 78, 87 | 0, 0, 0 |
| split | full | 0, 0, 0 | 30, 30, 30 | 2, 2, 2 |
| split | restart failed first | 0, 0, 0 | 30, 30, 30 | 2, 2, 2 |
| split | selective | 0, 0, 0 | 30, 30, 30 | 2, 2, 2 |

On the crossing grid, all nets connected but one cell remained in conflict on every pass. On the split grid, a wall separated the first pad from the other two. All three strategies left two connections open.
