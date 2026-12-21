# Item 94 on 29 boards

PC in use (functional/completion qualification, zero wall-clock speed claims).

The test used commit `8335430026c616e2006182dc8b9e58643a09c872` with `main` at `a3279d30`.
The PC ran Ubuntu 24.04 on WSL with ordinary pages and KiCad 10.0.9.
The Release build used Clang 18 and Ninja on ext4.
The [results](results.json) include project rules, board hashes, session hashes and worker counts.

## Decision

Keep all three options off by default. All 29 control sessions matched
the [19 December results](../2026-12-19_item94-escape-lanes/results.json) byte for byte.

- `--post-smooth-recovery` gained 17 connections on ten boards. No board lost a connection.
  The extra searches used 864,792 expansions. The routes used eight more vias.
  This option needs an exclusive Step M2 test before a change to the default.

- `--gnd-conegotiate` used 1,778,673 extra expansions. All 29 sessions matched the control.
  Keep this option for experiments.

- `--escape-lanes` gained 15 connections on four boards and lost 19 on six boards.
  The routes used 244 more vias. The router used 310,728,050 more expansions.
  The default escape planner connected 534 of 534 on `coldfire`. The lane option connected 533.

Glasgow and OrangeCrab each kept the control session after `mixed_escape_rollback`.
No benchmark board retained a negotiable region. The synthetic 500 µm BGA test checks
the contested inner exits, the next search after a conflict and the permitted via spans.
The board results do not establish a gain from these guides.

## Method

The test used the eight KiCad demos and the 21 boards in the KRT suite.
The harness removed tracks and pours. It exported each board and applied the project rules.
Each option ran alone. The control used the default options.

The 16-thread run supplied the session for import, the KiCad connection count and the DRC comparison against the stripped board.
Each option also ran with one and four threads on the same DSN.
All three thread counts gave identical sessions, router connection counts, via counts, searches and expansions for each option.
No board had a new DRC violation.

The tables give KiCad connections and the change from the control.
The JSON field `expansions` gives the main router count.
The tables use `total_expansions`, which adds the separate search counts for the two recovery passes.
The via counts come from KiCad after import. They match the router copper audit.

The four `fb_t2q` files represent one design. The totals count all four files.
Extra guides do not count as accepted lanes. Only the synthetic tests use blind vias and microvias.

## Control

| Board | Connected | Change | Vias | Expansions | New DRC |
|---|---:|---:|---:|---:|---:|
| `ecc83-pp` | 20/20 | +0 | 0 | 51,955 | 0 |
| `interf_u` | 198/200 | +0 | 86 | 32,889,047 | 0 |
| `pic_programmer` | 125/125 | +0 | 4 | 3,247,439 | 0 |
| `StickHub` | 222/226 | +0 | 50 | 8,840,897 | 0 |
| `multichannel_mixer-unrouted` | 160/160 | +0 | 38 | 4,342,918 | 0 |
| `complex_hierarchy` | 112/112 | +0 | 1 | 1,029,658 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | +0 | 359 | 251,654,514 | 0 |
| `video` | 1434/1458 | +0 | 927 | 1,003,230,893 | 0 |
| `cap_chain` | 4/4 | +0 | 0 | 3,252 | 0 |
| `esp_prog` | 45/46 | +0 | 14 | 880,948 | 0 |
| `fb_t2q_fresh` | 115/139 | +0 | 124 | 155,665,937 | 0 |
| `fb_t2q_human` | 118/139 | +0 | 115 | 127,439,869 | 0 |
| `fb_t2q_pairs` | 115/139 | +0 | 124 | 155,665,937 | 0 |
| `fb_t2q_pairs2` | 118/139 | +0 | 103 | 117,590,150 | 0 |
| `flat_hierarchy` | 127/127 | +0 | 2 | 5,283,358 | 0 |
| `glasgow_revC` | 745/811 | +0 | 279 | 221,876,514 | 0 |
| `haasoscope_pro_max_test` | 336/544 | +0 | 173 | 2,043,978,323 | 0 |
| `lvds_converter_dualclk` | 54/54 | +0 | 17 | 1,547,820 | 0 |
| `orangecrab_ext_pll` | 548/735 | +0 | 146 | 249,558,079 | 0 |
| `qfn_csi_underpad_diff` | 4/4 | +0 | 3 | 1,511,886 | 0 |
| `qfn_diffpair_escape` | 1/1 | +0 | 0 | 4 | 0 |
| `qfn_interior_pads` | 3/3 | +0 | 0 | 38 | 0 |
| `qfn_underpad_coupling` | 0/0 | +0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 181/227 | +0 | 78 | 109,520,446 | 0 |
| `sonde_u` | 66/66 | +0 | 3 | 1,221,785 | 0 |
| `splitflap_driver` | 201/201 | +0 | 96 | 9,764,432 | 0 |
| `tigard` | 290/290 | +0 | 110 | 16,381,098 | 0 |
| `ulx3s` | 691/827 | +0 | 264 | 578,770,111 | 0 |
| `watchy` | 178/192 | +0 | 73 | 7,169,693 | 0 |
| **Total** | 6,745/7,523 | +0 | 3,189 | 5,109,117,001 | 0 |

## `--post-smooth-recovery`

| Board | Connected | Change | Vias | Expansions | New DRC |
|---|---:|---:|---:|---:|---:|
| `ecc83-pp` | 20/20 | +0 | 0 | 51,955 | 0 |
| `interf_u` | 198/200 | +0 | 86 | 32,898,859 | 0 |
| `pic_programmer` | 125/125 | +0 | 4 | 3,247,439 | 0 |
| `StickHub` | 223/226 | +1 | 50 | 8,843,914 | 0 |
| `multichannel_mixer-unrouted` | 160/160 | +0 | 38 | 4,342,918 | 0 |
| `complex_hierarchy` | 112/112 | +0 | 1 | 1,029,658 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | +0 | 359 | 251,654,514 | 0 |
| `video` | 1435/1458 | +1 | 929 | 1,003,259,372 | 0 |
| `cap_chain` | 4/4 | +0 | 0 | 3,252 | 0 |
| `esp_prog` | 45/46 | +0 | 14 | 880,948 | 0 |
| `fb_t2q_fresh` | 116/139 | +1 | 124 | 155,689,791 | 0 |
| `fb_t2q_human` | 120/139 | +2 | 115 | 127,446,629 | 0 |
| `fb_t2q_pairs` | 116/139 | +1 | 124 | 155,689,791 | 0 |
| `fb_t2q_pairs2` | 118/139 | +0 | 103 | 117,656,591 | 0 |
| `flat_hierarchy` | 127/127 | +0 | 2 | 5,283,358 | 0 |
| `glasgow_revC` | 748/811 | +3 | 279 | 221,966,832 | 0 |
| `haasoscope_pro_max_test` | 338/544 | +2 | 177 | 2,044,068,251 | 0 |
| `lvds_converter_dualclk` | 54/54 | +0 | 17 | 1,547,820 | 0 |
| `orangecrab_ext_pll` | 552/735 | +4 | 146 | 249,808,079 | 0 |
| `qfn_csi_underpad_diff` | 4/4 | +0 | 3 | 1,511,886 | 0 |
| `qfn_diffpair_escape` | 1/1 | +0 | 0 | 4 | 0 |
| `qfn_interior_pads` | 3/3 | +0 | 0 | 38 | 0 |
| `qfn_underpad_coupling` | 0/0 | +0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 182/227 | +1 | 78 | 109,542,775 | 0 |
| `sonde_u` | 66/66 | +0 | 3 | 1,221,785 | 0 |
| `splitflap_driver` | 201/201 | +0 | 96 | 9,764,432 | 0 |
| `tigard` | 290/290 | +0 | 110 | 16,381,098 | 0 |
| `ulx3s` | 692/827 | +1 | 266 | 579,020,111 | 0 |
| `watchy` | 178/192 | +0 | 73 | 7,169,693 | 0 |
| **Total** | 6,762/7,523 | +17 | 3,197 | 5,109,981,793 | 0 |

## `--gnd-conegotiate`

| Board | Connected | Change | Vias | Expansions | New DRC |
|---|---:|---:|---:|---:|---:|
| `ecc83-pp` | 20/20 | +0 | 0 | 51,955 | 0 |
| `interf_u` | 198/200 | +0 | 86 | 32,915,347 | 0 |
| `pic_programmer` | 125/125 | +0 | 4 | 3,247,439 | 0 |
| `StickHub` | 222/226 | +0 | 50 | 8,869,578 | 0 |
| `multichannel_mixer-unrouted` | 160/160 | +0 | 38 | 4,342,918 | 0 |
| `complex_hierarchy` | 112/112 | +0 | 1 | 1,029,658 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | +0 | 359 | 251,654,514 | 0 |
| `video` | 1434/1458 | +0 | 927 | 1,003,441,890 | 0 |
| `cap_chain` | 4/4 | +0 | 0 | 3,252 | 0 |
| `esp_prog` | 45/46 | +0 | 14 | 880,948 | 0 |
| `fb_t2q_fresh` | 115/139 | +0 | 124 | 155,802,845 | 0 |
| `fb_t2q_human` | 118/139 | +0 | 115 | 127,477,097 | 0 |
| `fb_t2q_pairs` | 115/139 | +0 | 124 | 155,802,845 | 0 |
| `fb_t2q_pairs2` | 118/139 | +0 | 103 | 117,890,150 | 0 |
| `flat_hierarchy` | 127/127 | +0 | 2 | 5,283,358 | 0 |
| `glasgow_revC` | 745/811 | +0 | 279 | 222,176,514 | 0 |
| `haasoscope_pro_max_test` | 336/544 | +0 | 173 | 2,043,978,323 | 0 |
| `lvds_converter_dualclk` | 54/54 | +0 | 17 | 1,547,820 | 0 |
| `orangecrab_ext_pll` | 548/735 | +0 | 146 | 249,858,079 | 0 |
| `qfn_csi_underpad_diff` | 4/4 | +0 | 3 | 1,511,886 | 0 |
| `qfn_diffpair_escape` | 1/1 | +0 | 0 | 4 | 0 |
| `qfn_interior_pads` | 3/3 | +0 | 0 | 38 | 0 |
| `qfn_underpad_coupling` | 0/0 | +0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 181/227 | +0 | 78 | 109,522,097 | 0 |
| `sonde_u` | 66/66 | +0 | 3 | 1,221,785 | 0 |
| `splitflap_driver` | 201/201 | +0 | 96 | 9,764,432 | 0 |
| `tigard` | 290/290 | +0 | 110 | 16,381,098 | 0 |
| `ulx3s` | 691/827 | +0 | 264 | 579,070,111 | 0 |
| `watchy` | 178/192 | +0 | 73 | 7,169,693 | 0 |
| **Total** | 6,745/7,523 | +0 | 3,189 | 5,110,895,674 | 0 |

## `--escape-lanes`

| Board | Connected | Change | Vias | Expansions | New DRC |
|---|---:|---:|---:|---:|---:|
| `ecc83-pp` | 20/20 | +0 | 0 | 51,955 | 0 |
| `interf_u` | 193/200 | -5 | 91 | 78,380,614 | 0 |
| `pic_programmer` | 125/125 | +0 | 5 | 4,752,452 | 0 |
| `StickHub` | 222/226 | +0 | 50 | 8,840,897 | 0 |
| `multichannel_mixer-unrouted` | 160/160 | +0 | 40 | 3,466,798 | 0 |
| `complex_hierarchy` | 112/112 | +0 | 0 | 982,990 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 533/534 | -1 | 369 | 268,134,817 | 0 |
| `video` | 1428/1458 | -6 | 966 | 1,031,106,876 | 0 |
| `cap_chain` | 4/4 | +0 | 0 | 3,252 | 0 |
| `esp_prog` | 45/46 | +0 | 20 | 1,174,304 | 0 |
| `fb_t2q_fresh` | 118/139 | +3 | 101 | 142,339,216 | 0 |
| `fb_t2q_human` | 117/139 | -1 | 145 | 137,958,744 | 0 |
| `fb_t2q_pairs` | 118/139 | +3 | 101 | 142,339,216 | 0 |
| `fb_t2q_pairs2` | 122/139 | +4 | 131 | 153,034,771 | 0 |
| `flat_hierarchy` | 127/127 | +0 | 5 | 5,148,061 | 0 |
| `glasgow_revC` | 745/811 | +0 | 279 | 221,876,514 | 0 |
| `haasoscope_pro_max_test` | 341/544 | +5 | 251 | 2,163,743,706 | 0 |
| `lvds_converter_dualclk` | 54/54 | +0 | 21 | 1,246,190 | 0 |
| `orangecrab_ext_pll` | 548/735 | +0 | 146 | 249,558,079 | 0 |
| `qfn_csi_underpad_diff` | 4/4 | +0 | 3 | 1,511,886 | 0 |
| `qfn_diffpair_escape` | 1/1 | +0 | 0 | 4 | 0 |
| `qfn_interior_pads` | 3/3 | +0 | 0 | 38 | 0 |
| `qfn_underpad_coupling` | 0/0 | +0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 181/227 | +0 | 78 | 109,520,446 | 0 |
| `sonde_u` | 66/66 | +0 | 9 | 1,016,470 | 0 |
| `splitflap_driver` | 201/201 | +0 | 132 | 31,499,625 | 0 |
| `tigard` | 287/290 | -3 | 131 | 34,760,247 | 0 |
| `ulx3s` | 688/827 | -3 | 286 | 620,227,190 | 0 |
| `watchy` | 178/192 | +0 | 73 | 7,169,693 | 0 |
| **Total** | 6,741/7,523 | -4 | 3,433 | 5,419,845,051 | 0 |
