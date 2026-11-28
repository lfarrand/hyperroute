# Waffle and HyperRoute on all 29 benchmark boards

All 87 engine/board combinations ran on the same Windows host with KiCad 10.0.8. Each board started from the same stripped placement in all three arms. The primary scores below come from the resulting KiCad boards. The eight demos and the 21 KRT entries are the two benchmark suites.

- **HyperRoute** produced 29 native scores, connected 6,229 of 7,523, and completed 12 of 28 active boards with zero new errors. KiCad counted 0 new errors across the scored outputs.
- **Waffle v1** produced 28 native scores, connected 5,298 of 7,523, and completed 10 of 28 active boards with zero new errors. KiCad counted 69 new errors across the scored outputs.
- **Waffle v2** produced 28 native scores, connected 5,452 of 7,523, and completed 10 of 28 active boards with zero new errors. KiCad counted 126 new errors across the scored outputs.

## Where the engines differ

HyperRoute led across all 29 boards. The demos alone tell a different story. Waffle v2 made 28 more connections than HyperRoute across the eight demos, including 92 more connections on video (1,439 versus 1,347 of 1,458, both clean). Across the KRT boards HyperRoute connected 805 more than v2. On glasgow_revC both Waffle engines returned proposals with no copper, while HyperRoute connected 657 of 811. On the ten-layer Haasoscope neither Waffle engine returned a proposal by the cap and HyperRoute connected 256 of 544.

Tigard is a second clean recovery target. Waffle v1 connected 289 of 290 with zero new errors, 28 ahead of HyperRoute. V2 closed the last connection but introduced 14 errors. On fb_t2q_pairs2, v2 recovered two more connections than HyperRoute with both results clean, at the cost of 213 vias against 86. Video and Tigard establish attainable connection counts on these placements. Identifying which pass recovered the extra connections requires a controlled rerun.

## Four Waffle v2 controls

Each comparison disables one pass and scores the resulting copper again in KiCad. The arrows run from **disabled to enabled**.

| Board | Pass | Connected | New DRC errors | Vias | Track mm |
|---|---|---:|---:|---:|---:|
| flat_hierarchy | Via minimisation | 127 → 127 | 0 → 0 | 13 → 8 | 1,979.9 → 1,993.8 |
| qfn_csi_underpad_diff | Via minimisation | 4 → 4 | 0 → 0 | 3 → 1 | 79.7 → 84.3 |
| interf_u | Local shove | 186 → 187 | 0 → 0 | 100 → 100 | 5,023.9 → 5,041.9 |
| orangecrab_ext_pll | Local shove | 488 → 507 | 20 → 43 | 198 → 198 | 1,609.0 → 1,630.3 |

The via pass traded track length for fewer layer changes on both fixtures. Item 16 will record both costs and test the higher-via-cost fallback separately. On OrangeCrab the 23 additional DRC findings were all track-width errors. Item 53 will check the effective width of the moved and newly inserted copper before accepting a shove. [Control scores and violation types](controls.json)

For pair routing, the most informative test came from supplying pair intent explicitly. On the CSI clock and data pairs, Waffle v2 placed 69.9% and 71.1% of the respective copper lengths within the trial parallel-gap tolerance, compared with 0% for both engines in ordinary-net mode. This required setting the pair width to the native board minimum. Items 56–58 carry the rules and endpoints, compare routing strategies, and expose measurements from the resulting copper. [Declared-pair trials](../README.md#what-pair-intent-changed)

All scores here measure routing quality with HyperRoute `e53a43c`, Waffle `802b787` and the same KiCad 10.0.8 native checker. KiCad 10 is newer than Waffle's stated importer support, so the results include rule translation as well as search. The video v2 score comes from a successful retry after an initial process exit without a proposal. [Protocol](REPLAY.md)

## Copper at equal completion

10 active boards have the same connection count and zero new errors for all three engines. On those boards the track lengths and via counts are directly comparable.

| Engine | Track mm | Vias |
|---|---:|---:|
| HyperRoute | 6,896.9 | 188 |
| Waffle v1 | 7,959.3 | 237 |
| Waffle v2 | 8,109.3 | 194 |

Eligible boards: cap_chain, ecc83-pp, flat_hierarchy, lvds_converter_dualclk, multichannel_mixer-unrouted, qfn_csi_underpad_diff, qfn_diffpair_escape, qfn_interior_pads, sonde_u, splitflap_driver.

- Waffle v1 missing native scores: haasoscope_pro_max_test (timeout).
- Waffle v2 missing native scores: haasoscope_pro_max_test (timeout).

## Per-board measurements

Each engine cell gives **connected / new DRC errors / vias / track mm**. A timeout has no usable output at the 1,200-second cap. In full-suite yield it earns zero connected; its DRC and copper metrics are unknown. A clean-completion count excludes zero-demand controls.

## Eight KiCad demos

| Board | Demand | HyperRoute | Waffle v1 | Waffle v2 |
|---|---:|---:|---:|---:|
| complex_hierarchy | 112 | 112 / 0 / 3 / 1,142.8 | 112 / 15 / 4 / 1,327.8 | 112 / 13 / 0 / 1,342.4 |
| ecc83-pp | 20 | 20 / 0 / 0 / 206.0 | 20 / 0 / 0 / 248.4 | 20 / 0 / 0 / 250.9 |
| interf_u | 200 | 198 / 0 / 77 / 4,862.8 | 167 / 0 / 110 / 5,456.0 | 187 / 0 / 100 / 5,041.9 |
| kit-dev-coldfire-xilinx_5213 | 534 | 518 / 0 / 284 / 6,999.5 | 468 / 0 / 397 / 8,367.5 | 467 / 0 / 376 / 8,424.4 |
| multichannel_mixer-unrouted | 160 | 160 / 0 / 34 / 1,612.1 | 160 / 0 / 46 / 1,869.5 | 160 / 0 / 36 / 1,912.0 |
| pic_programmer | 125 | 125 / 0 / 7 / 1,739.9 | 122 / 0 / 16 / 1,901.4 | 122 / 0 / 7 / 1,934.9 |
| StickHub | 226 | 224 / 0 / 65 / 472.2 | 219 / 2 / 90 / 714.0 | 225 / 2 / 93 / 677.5 |
| video | 1458 | 1,347 / 0 / 707 / 27,336.7 | 1,400 / 0 / 1,084 / 33,736.5 | 1,439 / 0 / 1,016 / 34,382.6 |

## Twenty-one KRT boards

| Board | Demand | HyperRoute | Waffle v1 | Waffle v2 |
|---|---:|---:|---:|---:|
| cap_chain | 4 | 4 / 0 / 0 / 26.9 | 4 / 0 / 0 / 31.8 | 4 / 0 / 0 / 32.2 |
| esp_prog | 46 | 45 / 0 / 18 / 236.4 | 44 / 0 / 23 / 267.2 | 44 / 2 / 22 / 293.5 |
| fb_t2q_fresh | 139 | 111 / 0 / 87 / 824.3 | 94 / 0 / 112 / 965.8 | 98 / 0 / 132 / 1,043.5 |
| fb_t2q_human | 139 | 115 / 0 / 105 / 931.1 | 94 / 0 / 113 / 864.4 | 98 / 0 / 119 / 1,044.1 |
| fb_t2q_pairs | 139 | 111 / 0 / 87 / 824.3 | 94 / 0 / 112 / 965.8 | 98 / 0 / 132 / 1,043.5 |
| fb_t2q_pairs2 | 139 | 111 / 0 / 86 / 741.7 | 84 / 0 / 81 / 585.8 | 113 / 0 / 213 / 1,433.5 |
| flat_hierarchy | 127 | 127 / 0 / 10 / 1,697.5 | 127 / 0 / 15 / 1,970.6 | 127 / 0 / 8 / 1,993.8 |
| glasgow_revC | 811 | 657 / 0 / 262 / 2,753.7 | 0 / 0 / 0 / 0.0 | 0 / 0 / 0 / 0.0 |
| haasoscope_pro_max_test | 544 | 256 / 0 / 78 / 1,483.9 | Timeout | Timeout |
| lvds_converter_dualclk | 54 | 54 / 0 / 21 / 399.5 | 54 / 0 / 33 / 466.3 | 54 / 0 / 30 / 482.4 |
| orangecrab_ext_pll | 735 | 493 / 0 / 114 / 1,223.8 | 482 / 5 / 198 / 1,588.9 | 507 / 43 / 198 / 1,630.3 |
| qfn_csi_underpad_diff | 4 | 4 / 0 / 3 / 74.6 | 4 / 0 / 4 / 80.5 | 4 / 0 / 1 / 84.3 |
| qfn_diffpair_escape | 1 | 1 / 0 / 0 / 0.3 | 1 / 0 / 0 / 0.6 | 1 / 0 / 0 / 0.5 |
| qfn_interior_pads | 3 | 3 / 0 / 0 / 1.4 | 3 / 0 / 0 / 4.5 | 3 / 0 / 0 / 4.4 |
| qfn_underpad_coupling | 0 | 0 / 0 / 0 / 0.0 | 0 / 0 / 0 / 0.0 | 0 / 0 / 0 / 0.0 |
| rp2350_fpga_eensy_prePlane | 227 | 140 / 0 / 41 / 389.2 | 124 / 12 / 37 / 337.3 | 138 / 33 / 52 / 369.6 |
| sonde_u | 66 | 66 / 0 / 4 / 515.3 | 66 / 0 / 14 / 654.3 | 66 / 0 / 4 / 668.9 |
| splitflap_driver | 201 | 201 / 0 / 116 / 2,363.3 | 201 / 0 / 125 / 2,632.8 | 201 / 0 / 115 / 2,679.9 |
| tigard | 290 | 261 / 0 / 98 / 1,387.9 | 289 / 0 / 154 / 1,823.5 | 290 / 14 / 158 / 1,908.2 |
| ulx3s | 827 | 608 / 0 / 198 / 3,061.3 | 717 / 35 / 494 / 6,306.3 | 716 / 15 / 447 / 6,480.4 |
| watchy | 192 | 157 / 0 / 59 / 537.7 | 148 / 0 / 75 / 535.5 | 158 / 4 / 66 / 596.6 |

## Suite totals

| Suite | Engine | Native outputs | Connected / demand | Complete with zero new DRC, active boards | New DRC errors | Outputs with new DRC |
|---|---|---:|---:|---:|---:|---:|
| Demos | HyperRoute | 8/8 | 2,704/2,835 | 4/8 | 0 | 0 |
| Demos | Waffle v1 | 8/8 | 2,668/2,835 | 2/8 | 17 | 2 |
| Demos | Waffle v2 | 8/8 | 2,732/2,835 | 2/8 | 15 | 2 |
| KRT | HyperRoute | 21/21 | 3,525/4,688 | 8/20 | 0 | 0 |
| KRT | Waffle v1 | 20/21 | 2,630/4,688 | 8/20 | 52 | 3 |
| KRT | Waffle v2 | 20/21 | 2,720/4,688 | 8/20 | 111 | 6 |
| Both | HyperRoute | 29/29 | 6,229/7,523 | 12/28 | 0 | 0 |
| Both | Waffle v1 | 28/29 | 5,298/7,523 | 10/28 | 69 | 5 |
| Both | Waffle v2 | 28/29 | 5,452/7,523 | 10/28 | 126 | 8 |

[Machine-readable scores and input hashes](results.json) · [Protocol and replay instructions](REPLAY.md) · [Earlier declared-pair experiments](../README.md#what-pair-intent-changed)
