The thread columns compare session SHA-256 and work with the benchmark (`bench`).

### demos: routed connections (KiCad's count) and new DRC violations

| Board | Connections | default | `rnd` | `pe` | `both` | New DRC `rnd` / `pe` / `both` | Vias default / `rnd` / `pe` / `both` |
|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 20 | 20 | 20 (=) | 20 (=) | 20 (=) | 0 / 0 / 0 | 0 / 0 / 0 / 0 |
| `interf_u` | 200 | 198 | 197 (-1) | 197 (-1) | 197 (-1) | 0 / 0 / 0 | 86 / 93 / 93 / 93 |
| `pic_programmer` | 125 | 125 | 125 (=) | 125 (=) | 125 (=) | 0 / 0 / 0 | 4 / 4 / 4 / 4 |
| `StickHub` | 226 | 222 | 222 (=) | 222 (=) | 222 (=) | 0 / 0 / 0 | 50 / 50 / 50 / 50 |
| `multichannel_mixer-unrouted` | 160 | 160 | 160 (=) | 160 (=) | 160 (=) | 0 / 0 / 0 | 38 / 38 / 38 / 38 |
| `complex_hierarchy` | 112 | 112 | 112 (=) | 112 (=) | 112 (=) | 0 / 0 / 0 | 1 / 1 / 1 / 1 |
| `kit-dev-coldfire-xilinx_5213` | 534 | 534 | 533 (-1) | 533 (-1) | 533 (-1) | 0 / 0 / 0 | 359 / 352 / 352 / 352 |
| `video` | 1,458 | 1,432 | 1,432 (=) | 1,432 (=) | 1,432 (=) | 0 / 0 / 0 | 923 / 945 / 945 / 945 |
| **total** | 2,835 | 2,803 | 2,801 (-2) | 2,801 (-2) | 2,801 (-2) | | |

### demos: expansions, waves and determinism

| Board | Expansions default | `rnd` | `pe` | `both` | Regions / portals (`rnd`) | Waves / nets / deferred (`pe`) | Thread counts with one session `rnd` / `pe` / `both` | Session = default's `rnd` / `pe` / `both` |
|---|---:|---:|---:|---:|---:|---:|---|---|
| `ecc83-pp` | 51,955 | 51,955 | 51,955 | 51,955 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `interf_u` | 32,889,047 | 33,845,022 | 33,845,022 | 33,845,022 | 0 / 0 | 31 / 48 / 2 | 1=8=bench / 1=8=bench / 1=8=bench | no / no / no |
| `pic_programmer` | 3,247,439 | 3,247,439 | 3,247,439 | 3,247,439 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `StickHub` | 8,840,897 | 8,840,897 | 8,840,897 | 8,840,897 | 0 / 0 | 21 / 21 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `multichannel_mixer-unrouted` | 4,342,918 | 4,342,918 | 4,342,918 | 4,342,918 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `complex_hierarchy` | 1,029,658 | 1,029,658 | 1,029,658 | 1,029,658 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `kit-dev-coldfire-xilinx_5213` | 251,654,514 | 229,293,308 | 229,293,308 | 229,293,308 | 0 / 0 | 40 / 46 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | no / no / no |
| `video` | 999,749,470 | 960,554,381 | 960,554,381 | 960,554,381 | 0 / 0 | 120 / 213 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | no / no / no |

### krt: routed connections (KiCad's count) and new DRC violations

| Board | Connections | default | `rnd` | `pe` | `both` | New DRC `rnd` / `pe` / `both` | Vias default / `rnd` / `pe` / `both` |
|---|---:|---:|---:|---:|---:|---:|---:|
| `cap_chain` | 4 | 4 | 4 (=) | 4 (=) | 4 (=) | 0 / 0 / 0 | 0 / 0 / 0 / 0 |
| `esp_prog` | 46 | 45 | 45 (=) | 45 (=) | 45 (=) | 0 / 0 / 0 | 14 / 14 / 14 / 14 |
| `fb_t2q_fresh` | 139 | 115 | 117 (+2) | 117 (+2) | 117 (+2) | 0 / 0 / 0 | 124 / 101 / 101 / 101 |
| `fb_t2q_human` | 139 | 118 | 121 (+3) | 121 (+3) | 121 (+3) | 0 / 0 / 0 | 115 / 102 / 102 / 102 |
| `fb_t2q_pairs` | 139 | 115 | 117 (+2) | 117 (+2) | 117 (+2) | 0 / 0 / 0 | 124 / 101 / 101 / 101 |
| `fb_t2q_pairs2` | 139 | 118 | 120 (+2) | 120 (+2) | 120 (+2) | 0 / 0 / 0 | 103 / 117 / 117 / 117 |
| `flat_hierarchy` | 127 | 127 | 127 (=) | 127 (=) | 127 (=) | 0 / 0 / 0 | 2 / 2 / 2 / 2 |
| `glasgow_revC` | 811 | 742 | 743 (+1) | 743 (+1) | 743 (+1) | 0 / 0 / 0 | 278 / 288 / 288 / 288 |
| `haasoscope_pro_max_test` | 544 | 334 | 334 (=) | 334 (=) | 334 (=) | 0 / 0 / 0 | 169 / 181 / 181 / 181 |
| `lvds_converter_dualclk` | 54 | 54 | 54 (=) | 54 (=) | 54 (=) | 0 / 0 / 0 | 17 / 17 / 17 / 17 |
| `orangecrab_ext_pll` | 735 | 547 | 544 (-3) | 544 (-3) | 544 (-3) | 0 / 0 / 0 | 143 / 146 / 146 / 146 |
| `qfn_csi_underpad_diff` | 4 | 4 | 4 (=) | 4 (=) | 4 (=) | 0 / 0 / 0 | 3 / 3 / 3 / 3 |
| `qfn_diffpair_escape` | 1 | 1 | 1 (=) | 1 (=) | 1 (=) | 0 / 0 / 0 | 0 / 0 / 0 / 0 |
| `qfn_interior_pads` | 3 | 3 | 3 (=) | 3 (=) | 3 (=) | 0 / 0 / 0 | 0 / 0 / 0 / 0 |
| `qfn_underpad_coupling` | 0 | 0 | 0 (=) | 0 (=) | 0 (=) | 0 / 0 / 0 | 0 / 0 / 0 / 0 |
| `rp2350_fpga_eensy_prePlane` | 227 | 181 | 182 (+1) | 182 (+1) | 182 (+1) | 0 / 0 / 0 | 78 / 79 / 79 / 79 |
| `sonde_u` | 66 | 66 | 66 (=) | 66 (=) | 66 (=) | 0 / 0 / 0 | 3 / 3 / 3 / 3 |
| `splitflap_driver` | 201 | 201 | 201 (=) | 201 (=) | 201 (=) | 0 / 0 / 0 | 96 / 96 / 96 / 96 |
| `tigard` | 290 | 290 | 290 (=) | 290 (=) | 290 (=) | 0 / 0 / 0 | 110 / 110 / 110 / 110 |
| `ulx3s` | 827 | 689 | 691 (+2) | 691 (+2) | 691 (+2) | 0 / 0 / 0 | 259 / 259 / 259 / 259 |
| `watchy` | 192 | 178 | 178 (=) | 178 (=) | 178 (=) | 0 / 0 / 0 | 73 / 73 / 73 / 73 |
| **total** | 4,688 | 3,932 | 3,942 (+10) | 3,942 (+10) | 3,942 (+10) | | |

### krt: expansions, waves and determinism

| Board | Expansions default | `rnd` | `pe` | `both` | Regions / portals (`rnd`) | Waves / nets / deferred (`pe`) | Thread counts with one session `rnd` / `pe` / `both` | Session = default's `rnd` / `pe` / `both` |
|---|---:|---:|---:|---:|---:|---:|---|---|
| `cap_chain` | 3,252 | 3,252 | 3,252 | 3,252 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `esp_prog` | 880,948 | 880,948 | 880,948 | 880,948 | 0 / 0 | 6 / 6 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `fb_t2q_fresh` | 155,564,367 | 159,398,869 | 159,398,869 | 159,398,869 | 0 / 0 | 84 / 99 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | no / no / no |
| `fb_t2q_human` | 127,332,988 | 125,182,634 | 125,182,634 | 125,182,634 | 0 / 0 | 94 / 114 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | no / no / no |
| `fb_t2q_pairs` | 155,564,367 | 159,398,869 | 159,398,869 | 159,398,869 | 0 / 0 | 84 / 99 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | no / no / no |
| `fb_t2q_pairs2` | 117,171,525 | 126,727,142 | 126,727,142 | 126,727,142 | 0 / 0 | 86 / 102 / 1 | 1=8=bench / 1=8=bench / 1=8=bench | no / no / no |
| `flat_hierarchy` | 5,283,358 | 5,283,358 | 5,283,358 | 5,283,358 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `glasgow_revC` | 221,818,923 | 219,819,677 | 219,819,677 | 219,819,677 | 0 / 0 | 85 / 155 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | no / no / no |
| `haasoscope_pro_max_test` | 2,043,453,943 | 2,043,705,916 | 2,043,705,916 | 2,043,705,916 | 0 / 0 | 197 / 467 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | no / no / no |
| `lvds_converter_dualclk` | 1,547,820 | 1,547,820 | 1,547,820 | 1,547,820 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `orangecrab_ext_pll` | 248,571,365 | 248,211,186 | 248,211,186 | 248,211,186 | 0 / 0 | 165 / 332 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | no / no / no |
| `qfn_csi_underpad_diff` | 1,511,886 | 1,511,886 | 1,511,886 | 1,511,886 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `qfn_diffpair_escape` | 4 | 4 | 4 | 4 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `qfn_interior_pads` | 38 | 38 | 38 | 38 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `qfn_underpad_coupling` | 0 | 0 | 0 | 0 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `rp2350_fpga_eensy_prePlane` | 109,503,618 | 132,321,159 | 132,321,159 | 132,321,159 | 0 / 0 | 51 / 97 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | no / no / no |
| `sonde_u` | 1,221,785 | 1,221,785 | 1,221,785 | 1,221,785 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `splitflap_driver` | 9,764,432 | 9,764,432 | 9,764,432 | 9,764,432 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `tigard` | 16,381,098 | 16,381,098 | 16,381,098 | 16,381,098 | 0 / 0 | 0 / 0 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |
| `ulx3s` | 576,621,669 | 572,995,539 | 572,995,539 | 572,995,539 | 0 / 0 | 192 / 505 / 1 | 1=8=bench / 1=8=bench / 1=8=bench | no / no / no |
| `watchy` | 7,169,693 | 7,169,693 | 7,169,693 | 7,169,693 | 0 / 0 | 27 / 66 / 0 | 1=8=bench / 1=8=bench / 1=8=bench | yes / yes / yes |

### tiled: routed connections (KiCad's count) and new DRC violations

| Board | Connections | default | `rnd` | `pe` | `both` | New DRC `rnd` / `pe` / `both` | Vias default / `rnd` / `pe` / `both` |
|---|---:|---:|---:|---:|---:|---:|---:|
| `video-4x` | 5,832 | 5,650 | 5,631 (-19) | 5,625 (-25) | 5,631 (-19) | 0 / 0 / 0 | 4,810 / 4,887 / 4,698 / 4,887 |
| **total** | 5,832 | 5,650 | 5,631 (-19) | 5,625 (-25) | 5,631 (-19) | | |

### tiled: expansions, waves and determinism

| Board | Expansions default | `rnd` | `pe` | `both` | Regions / portals (`rnd`) | Waves / nets / deferred (`pe`) | Thread counts with one session `rnd` / `pe` / `both` | Session = default's `rnd` / `pe` / `both` |
|---|---:|---:|---:|---:|---:|---:|---|---|
| `video-4x` | 5,638,682,057 | 5,466,966,807 | 5,445,958,036 | 5,466,966,807 | 4 / 492 | 189 / 1,160 / 13 | 1=8=16=bench / 1=8=16=bench / 1=8=16=bench | no / no / no |

### video-4x: every setting, one row each

| Setting | Options | Routed (KiCad), against its reference | New DRC | Vias | Expansions | Regions / portals | Waves / nets / deferred | Thread counts with one session | Session SHA-256 (first 12) |
|---|---|---:|---:|---:|---:|---:|---:|---|---|
| `default` | none | 5,650 | 0 | 4,810 | 5,638,682,057 |  /  |  /  /  |  | `a1dfd83081e2` |
| `rnd` | `--rnd-decompose` | 5,631 (-19) | 0 | 4,887 | 5,466,966,807 | 4 / 492 | 179 / 1,127 / 13 | 1=8=16=bench | `05e0ebf83325` |
| `pe` | `--parallel-endgame` | 5,625 (-25) | 0 | 4,698 | 5,445,958,036 | 0 / 0 | 189 / 1,160 / 13 | 1=8=16=bench | `54c6c0d8406d` |
| `both` | `--rnd-decompose` `--parallel-endgame` | 5,631 (-19) | 0 | 4,887 | 5,466,966,807 | 4 / 492 | 179 / 1,127 / 13 | 1=8=16=bench | `05e0ebf83325` |
| `gr` | `--global-route` | 5,520 | 0 | 4,574 | 2,936,128,846 |  /  |  /  /  |  | `6d7422d3b85e` |
| `rnd_gr` | `--rnd-decompose` `--global-route` | 5,462 (-58) | 0 | 4,958 | 3,665,736,873 | 4 / 492 | 198 / 1,564 / 28 | 1=16=bench | `299b58bed317` |

### video-4x: expansions by phase

| Phase | `default` | `rnd` | `pe` | `both` | `gr` | `rnd_gr` |
|---|---:|---:|---:|---:|---:|---:|
| negotiation | 3,271,902,951 | 3,271,902,951 | 3,271,902,951 | 3,271,902,951 | 1,176,534,826 | 1,180,258,316 |
| endgame | 620,384,825 | 660,216,722 | 557,008,265 | 660,216,722 | 571,712,523 | 1,110,286,567 |
| second chance | 647,392,964 | 584,818,957 | 719,816,533 | 584,818,957 | 662,912,556 | 545,175,636 |
| cleanup | 1,006,299,489 | 869,485,736 | 830,763,848 | 869,485,736 | 452,594,425 | 762,164,769 |
| cleanup second chance | 80,701,435 | 68,539,819 | 54,463,428 | 68,539,819 | 29,404,636 | 30,288,709 |
| via pair removal | 1,791,247 | 1,954,750 | 1,936,172 | 1,954,750 | 2,019,985 | 2,324,122 |
| layer-change reroute | 10,209,146 | 10,047,872 | 10,066,839 | 10,047,872 | 9,992,450 | 9,677,226 |
| global route |  |  |  |  | 25,117,257 | 20,101,549 |
| global replan |  |  |  |  | 5,840,188 | 5,459,979 |
| **total** | 5,638,682,057 | 5,466,966,807 | 5,445,958,036 | 5,466,966,807 | 2,936,128,846 | 3,665,736,873 |
| complete nets of 1,484 | 1,318 | 1,307 | 1,302 | 1,307 | 1,217 | 1,191 |
