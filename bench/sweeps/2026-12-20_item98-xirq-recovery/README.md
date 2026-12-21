# Item 98: Narrow-gap recovery on poured inner layers

This record checks `detail::recover_narrow_gaps` (`src/pour_cost.cpp`, called from `src/router.cpp` only when `poured_inner_layers != 0`) on all 29 benchmark boards and on the two boards with poured inner layers.
All runs used WSL Ubuntu `ext4` on the AMD Ryzen 9 9950X3D2 host with Clang 18.1.3 (`Release`), `--threads 4`, ordinary pages, and KiCad `10.0.9`.
The PC was `in use`. This record makes no speed claims.

## Summary

- **8 KiCad `10.0.9` demos (stripped):** `2,805/2,835` routed (`5/8` complete), `1,465` vias, `1,305,287,321` expansions, `0` new DRC violations. All 8 sessions with `--pour-layer-cost` off and on are byte-identical and match `2026-12-18` (`pc/0031`). `tools/ci_regression.py --baselines full` passed on both runs.
- **21 KRT boards (stripped):** `3,940/4,688` routed (`10/21` complete), `1,724` vias, `3,803,829,680` expansions, `0` new DRC violations. All 21 sessions with `--pour-layer-cost` off and on are byte-identical and match `2026-12-18` (`krt-boards/0024`).
- **`kit-dev-coldfire-xilinx_5213` (with pours, KiCad `10.0.9` refill):** `453/478` off -> `469/478` on (`+16`), vias `446 -> 488`, inner track share `42.36% -> 6.29%`, `0` signal opens, `0` new DRC violations. `1` thread and `4` threads wrote byte-identical `.ses` (`9ffbefb01e3ecaa292259f820e58c2dd3798772fc32b39919c1a6ba349bccf6b`).
- **`video` (with pours, KiCad `10.0.9` refill):** `1204/1345` off -> `1328/1345` on (`+124`), vias `1070 -> 1447`, inner track share `48.76% -> 10.89%`, `0` signal opens, `0` new DRC violations. `recover_narrow_gaps` connected `/X_IRQ` at `U24-11` with a 5-segment `top_copper` track through `X = 136.1983 mm`. `1` thread and `4` threads wrote byte-identical `.ses` (`e53120e14a65785e3b8f704b9550769e78b329d0b7fb7938c9f2ce927a031584`).

## Boards with pours (KiCad 10.0.9 refill and DRC)

| Board | `--pour-layer-cost` | KiCad routed | Signal opens | Power opens | Vias | Inner share | New DRC | `1t == 4t` |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `kit-dev-coldfire-xilinx_5213` | Off | 453/478 | 0 | 25 (`GND`: 9, `+3.3V`: 16) | 446 | 42.36% | 0 | — |
| `kit-dev-coldfire-xilinx_5213` | On | 469/478 | 0 | 9 (`GND`: 5, `+3.3V`: 4) | 488 | 6.29% | 0 | Pass |
| `video` | Off | 1204/1345 | 11 | 130 (`GND`: 67, `+5V`: 63) | 1070 | 48.76% | 0 | — |
| `video` | On | 1328/1345 | 0 | 17 (`GND`: 10, `+5V`: 7) | 1447 | 10.89% | 0 | Pass |

### Pour-group verification after zone refill

Every power open matches the separate filled copper island count from [2026-12-19_item98-refill](../2026-12-19_item98-refill/README.md). `/X_IRQ` on `video` has 1 connected pad group and `0` opens.

| Board | Mode | Net | Pad groups | With zone contact | Without zone contact | KiCad opens |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| `kit-dev-coldfire-xilinx_5213` | off | `GND` | 10 | 9 | 1 | 9 |
| `kit-dev-coldfire-xilinx_5213` | off | `+3.3V` | 17 | 17 | 0 | 16 |
| `kit-dev-coldfire-xilinx_5213` | on | `GND` | 6 | 6 | 0 | 5 |
| `kit-dev-coldfire-xilinx_5213` | on | `+3.3V` | 5 | 5 | 0 | 4 |
| `video` | off | `GND` | 68 | 67 | 1 | 67 |
| `video` | off | `+5V` | 64 | 53 | 11 | 63 |
| `video` | off | `/X_IRQ` | 1 | 0 | 1 | 0 |
| `video` | on | `GND` | 11 | 10 | 1 | 10 |
| `video` | on | `+5V` | 8 | 4 | 4 | 7 |
| `video` | on | `/X_IRQ` | 1 | 0 | 1 | 0 |

## All 29 stripped benchmark boards (off vs. on)

Standard `tools/bench.py` runs strip copper pours, so `pour_cover` is `0%` on every layer and `poured_inner_layers` is `0`. Every board produced byte-identical `.ses` bodies with `--pour-layer-cost` off and on, `0` lost connections, and `0` new KiCad `10.0.9` DRC violations.

| Suite | Board | Connections | Routed off | Routed on | Vias | Expansions | New DRC | Off == On |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| demos | `StickHub` | 226 | 222 | 222 | 50 | 8840897 | 0 | Pass |
| demos | `complex_hierarchy` | 112 | 112 | 112 | 1 | 1029658 | 0 | Pass |
| demos | `ecc83-pp` | 20 | 20 | 20 | 0 | 51955 | 0 | Pass |
| demos | `interf_u` | 200 | 198 | 198 | 86 | 32889047 | 0 | Pass |
| demos | `kit-dev-coldfire-xilinx_5213` | 534 | 534 | 534 | 359 | 251654514 | 0 | Pass |
| demos | `multichannel_mixer-unrouted` | 160 | 160 | 160 | 38 | 4342918 | 0 | Pass |
| demos | `pic_programmer` | 125 | 125 | 125 | 4 | 3247439 | 0 | Pass |
| demos | `video` | 1458 | 1434 | 1434 | 927 | 1003230893 | 0 | Pass |
| krt | `cap_chain` | 4 | 4 | 4 | 0 | 3252 | 0 | Pass |
| krt | `esp_prog` | 46 | 45 | 45 | 14 | 880948 | 0 | Pass |
| krt | `fb_t2q_fresh` | 139 | 115 | 115 | 124 | 155665937 | 0 | Pass |
| krt | `fb_t2q_human` | 139 | 118 | 118 | 115 | 127439869 | 0 | Pass |
| krt | `fb_t2q_pairs` | 139 | 115 | 115 | 124 | 155665937 | 0 | Pass |
| krt | `fb_t2q_pairs2` | 139 | 118 | 118 | 103 | 117590150 | 0 | Pass |
| krt | `flat_hierarchy` | 127 | 127 | 127 | 2 | 5283358 | 0 | Pass |
| krt | `glasgow_revC` | 811 | 745 | 745 | 279 | 221876514 | 0 | Pass |
| krt | `haasoscope_pro_max_test` | 544 | 336 | 336 | 173 | 2043978323 | 0 | Pass |
| krt | `lvds_converter_dualclk` | 54 | 54 | 54 | 17 | 1547820 | 0 | Pass |
| krt | `orangecrab_ext_pll` | 735 | 548 | 548 | 146 | 249558079 | 0 | Pass |
| krt | `qfn_csi_underpad_diff` | 4 | 4 | 4 | 3 | 1511886 | 0 | Pass |
| krt | `qfn_diffpair_escape` | 1 | 1 | 1 | 0 | 4 | 0 | Pass |
| krt | `qfn_interior_pads` | 3 | 3 | 3 | 0 | 38 | 0 | Pass |
| krt | `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | 0 | 0 | Pass |
| krt | `rp2350_fpga_eensy_prePlane` | 227 | 181 | 181 | 78 | 109520446 | 0 | Pass |
| krt | `sonde_u` | 66 | 66 | 66 | 3 | 1221785 | 0 | Pass |
| krt | `splitflap_driver` | 201 | 201 | 201 | 96 | 9764432 | 0 | Pass |
| krt | `tigard` | 290 | 290 | 290 | 110 | 16381098 | 0 | Pass |
| krt | `ulx3s` | 827 | 691 | 691 | 264 | 578770111 | 0 | Pass |
| krt | `watchy` | 192 | 178 | 178 | 73 | 7169693 | 0 | Pass |

Full machine-readable data are in [results.json](results.json).
