# Item 233: Bounded shove with its own expansion budget on 35 boards

This sweep tests `--shove` with an independent expansion budget against default routing on 35 boards: 8 KiCad `10.0.9` demos, 21 `bench/corpus/krt` boards, and 6 `bench/corpus/large` boards.

- **Environment:** `PC in use, functional/expansion counts only` (zero wall-clock speed claims). Ordinary pages, AMD Ryzen 9 9950X3D2, WSL 2 Ubuntu 24.04 ext4, KiCad `10.0.9`.
- **Binary:** `g++-13` (`GCC 13.3.0`, `-O3 -DKR_WERROR=ON`) built from `origin/main` (`6bd19235`) plus the item 233 independent shove budget (`2,000,000` fine A* expansions per board, `240,000` fine A* expansions per probe, shared repair budget untouched).
- **Routing settings:** `--threads 16`, default options, no `--time-limit-s` (every board ran to its deterministic stop rule), KiCad `10.0.9` import, zone refill where configured, and `kicad-cli pcb drc`.

## Kill-criterion verdict

- **Verdict:** **FAIL — `--shove` removed.**
- **Kill rule:** Recover at least 10 clean connections on the 35 boards and lose 0 connections on any board; otherwise remove the option.
- **Measured result:** `+0` net KiCad-clean connections (`20,150 / 21,967` default against `20,150 / 21,967` with `--shove`), `0` boards lost a connection, `0 / 35` new KiCad `10.0.9` DRC violations on both arms.
- **Shove work:** `430` candidate combinations tried, `0` verified recoveries, `430` rollbacks, `25,441,811` fine A* expansions across 17 active boards (3 demos, 9 KRT, 5 large).
- **Session equality:** `0 / 35` `.ses` files differed (`35 / 35` byte-identical to default routing).

## Summary by suite

| Suite | Boards | Default routed | Shove routed | Delta | New DRC (def / shove) | Attempts | Recoveries | Rollbacks | Shove expansions | `.ses` differs |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| KiCad demos | 8 | 2,805 / 2,835 | 2,805 / 2,835 | +0 | 0 / 0 | 192 | 0 | 192 | 2,029,533 | 0 / 8 |
| KRT corpus | 21 | 3,924 / 4,688 | 3,924 / 4,688 | +0 | 0 / 0 | 196 | 0 | 196 | 16,436,199 | 0 / 21 |
| Large corpus | 6 | 13,421 / 14,444 | 13,421 / 14,444 | +0 | 0 / 0 | 42 | 0 | 42 | 6,976,079 | 0 / 6 |
| **Total** | **35** | **20,150 / 21,967** | **20,150 / 21,967** | **+0** | **0 / 0** | **430** | **0** | **430** | **25,441,811** | **0 / 35** |

## Per-board results (all 35 boards)

| Suite | Board | Default routed | Shove routed | Delta | Default expansions | Shove total expansions | Shove expansions | Attempts | Recoveries | Rollbacks | New DRC (def / shove) | `.ses` differs |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| demos | `ecc83-pp` | 20/20 | 20/20 | +0 | 64,234 | 64,234 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| demos | `interf_u` | 198/200 | 198/200 | +0 | 32,889,192 | 32,907,819 | 18,627 | 48 | 0 | 48 | 0 / 0 | no |
| demos | `pic_programmer` | 125/125 | 125/125 | +0 | 6,625,709 | 6,625,709 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| demos | `StickHub` | 222/226 | 222/226 | +0 | 8,840,897 | 8,878,344 | 37,447 | 22 | 0 | 22 | 0 / 0 | no |
| demos | `multichannel_mixer-unrouted` | 160/160 | 160/160 | +0 | 5,976,687 | 5,976,687 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| demos | `complex_hierarchy` | 112/112 | 112/112 | +0 | 2,584,713 | 2,584,713 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| demos | `kit-dev-coldfire-xilinx_5213` | 534/534 | 534/534 | +0 | 501,105,606 | 501,105,606 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| demos | `video` | 1,434/1,458 | 1,434/1,458 | +0 | 1,288,895,213 | 1,290,898,648 | 1,973,459 | 122 | 0 | 122 | 0 / 0 | no |
| krt | `cap_chain` | 4/4 | 4/4 | +0 | 7,157 | 7,157 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `esp_prog` | 45/46 | 45/46 | +0 | 629,770 | 629,770 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `fb_t2q_fresh` | 115/139 | 115/139 | +0 | 113,182,786 | 115,155,751 | 1,971,644 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `fb_t2q_human` | 118/139 | 118/139 | +0 | 82,456,118 | 84,457,573 | 1,999,651 | 2 | 0 | 2 | 0 / 0 | no |
| krt | `fb_t2q_pairs` | 115/139 | 115/139 | +0 | 113,182,786 | 115,155,751 | 1,971,644 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `fb_t2q_pairs2` | 118/139 | 118/139 | +0 | 75,332,374 | 77,334,116 | 1,999,979 | 82 | 0 | 82 | 0 / 0 | no |
| krt | `flat_hierarchy` | 127/127 | 127/127 | +0 | 13,550,275 | 13,550,275 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `glasgow_revC` | 739/811 | 739/811 | +0 | 260,360,948 | 262,337,158 | 1,973,541 | 10 | 0 | 10 | 0 / 0 | no |
| krt | `haasoscope_pro_max_test` | 336/544 | 336/544 | +0 | 532,684,929 | 534,686,216 | 2,000,000 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `lvds_converter_dualclk` | 54/54 | 54/54 | +0 | 1,753,365 | 1,753,365 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `orangecrab_ext_pll` | 542/735 | 542/735 | +0 | 183,262,285 | 185,260,040 | 1,996,021 | 12 | 0 | 12 | 0 / 0 | no |
| krt | `qfn_csi_underpad_diff` | 4/4 | 4/4 | +0 | 95,432 | 95,432 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `qfn_diffpair_escape` | 1/1 | 1/1 | +0 | 25 | 25 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `qfn_interior_pads` | 3/3 | 3/3 | +0 | 875 | 875 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `qfn_underpad_coupling` | 0/0 | 0/0 | +0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `rp2350_fpga_eensy_prePlane` | 179/227 | 179/227 | +0 | 49,338,159 | 49,862,535 | 523,719 | 14 | 0 | 14 | 0 / 0 | no |
| krt | `sonde_u` | 66/66 | 66/66 | +0 | 1,288,833 | 1,288,833 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `splitflap_driver` | 201/201 | 201/201 | +0 | 12,174,804 | 12,174,804 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `tigard` | 290/290 | 290/290 | +0 | 10,803,581 | 10,803,581 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| krt | `ulx3s` | 689/827 | 689/827 | +0 | 208,359,006 | 210,360,368 | 2,000,000 | 76 | 0 | 76 | 0 / 0 | no |
| krt | `watchy` | 178/192 | 178/192 | +0 | 9,556,416 | 9,556,416 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| large | `jetson-agx-thor-baseboard` | 2,717/3,462 | 2,717/3,462 | +0 | 1,155,769,141 | 1,155,769,141 | 0 | 0 | 0 | 0 | 0 / 0 | no |
| large | `k410t-devboard` | 3,109/3,231 | 3,109/3,231 | +0 | 5,052,567,625 | 5,054,611,798 | 2,000,000 | 22 | 0 | 22 | 0 / 0 | no |
| large | `lpddr4-test-board` | 1,328/1,331 | 1,328/1,331 | +0 | 315,144,902 | 315,490,793 | 345,841 | 0 | 0 | 0 | 0 / 0 | no |
| large | `polarfire-som` | 1,597/1,667 | 1,597/1,667 | +0 | 3,649,184,700 | 3,653,187,278 | 2,000,000 | 8 | 0 | 8 | 0 / 0 | no |
| large | `data-center-rdimm-ddr4-tester` | 2,188/2,209 | 2,188/2,209 | +0 | 2,420,236,609 | 2,420,885,211 | 640,000 | 0 | 0 | 0 | 0 / 0 | no |
| large | `data-center-rdimm-ddr5-tester` | 2,482/2,544 | 2,482/2,544 | +0 | 2,730,702,185 | 2,732,693,766 | 1,990,238 | 12 | 0 | 12 | 0 / 0 | no |

Note: `multichannel_mixer-unrouted` has 40 off-board connections that are not counted, per plan item 36.

## Why bounded shove closed zero connections

1. With an independent `2,000,000`-expansion budget, `shove_pass()` ran on every incomplete board that had eligible single-open nets with legal terminals: `video`, 9 KRT boards, and 5 of the 6 large boards.
2. On `jetson-agx-thor-baseboard`, all 276 single-open nets failed because of missing legal grid terminals (`no legal grid terminal`), so `shove_pass()` spent `0` expansions.
3. On the 17 active boards (`25,441,811` shove expansions), every candidate lateral shift (`430` attempts across 1- and 2-blocker combinations) failed exact clearance or pad-connectivity certification and rolled back cleanly. Simple fixed-offset lateral slides of 1 or 2 straight runs do not clear the multi-blocker pin-field congestion that remains after negotiation, endgame, rip-up repair, and witnessed repair.

## Thread determinism (`1t` vs `4t`) before removal

| Board | Threads | Routed (KiCad) | New DRC | Total expansions | Shove stats (`att/rec/rb/exp`) | `.ses` SHA-256 | Match |
| --- | ---: | ---: | ---: | ---: | --- | --- | --- |
| `interf_u` | 1 | 198/200 | 0 | 32,907,819 | 48/0/48/18627 | `acfec6d2b7447ee7...` | yes |
| `interf_u` | 4 | 198/200 | 0 | 32,907,819 | 48/0/48/18627 | `acfec6d2b7447ee7...` | yes |
| `StickHub` | 1 | 222/226 | 0 | 8,878,344 | 22/0/22/37447 | `f8c04f4f5d41801b...` | yes |
| `StickHub` | 4 | 222/226 | 0 | 8,878,344 | 22/0/22/37447 | `f8c04f4f5d41801b...` | yes |

Machine-readable data and full SHA-256 digests are in [results.json](results.json).
