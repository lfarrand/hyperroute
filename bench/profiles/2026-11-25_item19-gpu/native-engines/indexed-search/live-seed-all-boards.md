# Lane-grouped search seeds on 29 complete boards

The M4 Pro router grouped each fine window’s starting nodes into the 32 lanes used by the GPU search. It inserted the seeds into the original CPU queue and used Metal for native pricing. Each candidate route matched the scalar session and every non-time report field. The ordered full-key digest matched the original CPU queue in every window. KiCad 10.0.8 imported each candidate on its saved stripped board and reproduced the paired scalar connectivity, copper and DRC metrics.

Lane fill measures the distribution of seeds across lanes. For each window, 32 lanes issuing one seed per step have 32 times the busiest lane’s seed count in available slots. The table divides distinct seeds by the sum of those slots across the board. It assumes equal cost per seed and excludes heap maintenance, memory stalls, packing and transfer. The dash denotes a board with no fine searches.

| Board | Fine windows | Seed offers | Distinct seeds across windows | Largest window list | Largest lane list | Lane fill | Accepted keys | KiCad routed / total | Import violations above stripped board |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 35 | 8,068 | 8,068 | 563 | 24 | 81.1% | 51,968 | 20 / 20 | 0 |
| interf_u | 3,805 | 1,005,059 | 1,005,059 | 5,356 | 181 | 79.6% | 49,815,434 | 198 / 200 | 0 |
| pic_programmer | 1,257 | 376,501 | 376,501 | 1,376 | 48 | 78.8% | 5,386,725 | 125 / 125 | 0 |
| StickHub | 4,682 | 614,834 | 614,834 | 2,497 | 80 | 81.9% | 6,613,875 | 224 / 226 | 0 |
| multichannel_mixer-unrouted | 832 | 283,680 | 283,680 | 3,437 | 113 | 88.4% | 4,227,472 | 160 / 160 | 0 |
| complex_hierarchy | 413 | 107,966 | 107,966 | 1,759 | 60 | 79.7% | 965,784 | 112 / 112 | 0 |
| kit-dev-coldfire-xilinx_5213 | 9,272 | 4,023,220 | 4,023,220 | 6,480 | 210 | 90.5% | 164,222,023 | 518 / 534 | 0 |
| video | 22,410 | 8,230,737 | 8,230,737 | 42,491 | 1,351 | 90.7% | 642,483,206 | 1,347 / 1,458 | 0 |
| cap_chain | 4 | 2,072 | 2,072 | 578 | 20 | 87.5% | 3,252 | 4 / 4 | 0 |
| esp_prog | 406 | 65,805 | 65,805 | 578 | 20 | 80.3% | 1,475,806 | 45 / 46 | 0 |
| fb_t2q_fresh | 5,819 | 320,091 | 320,091 | 2,517 | 91 | 74.9% | 102,907,316 | 111 / 139 | 0 |
| fb_t2q_human | 4,441 | 258,175 | 258,175 | 3,339 | 115 | 76.1% | 104,087,947 | 115 / 139 | 0 |
| fb_t2q_pairs | 5,819 | 320,091 | 320,091 | 2,517 | 91 | 74.9% | 102,907,316 | 111 / 139 | 0 |
| fb_t2q_pairs2 | 5,396 | 318,627 | 318,627 | 2,854 | 103 | 74.8% | 130,647,580 | 111 / 139 | 0 |
| flat_hierarchy | 666 | 464,820 | 464,820 | 3,091 | 102 | 87.6% | 5,768,095 | 127 / 127 | 0 |
| glasgow_revC | 19,063 | 1,934,058 | 1,934,058 | 1,532 | 54 | 75.8% | 236,450,676 | 657 / 811 | 0 |
| haasoscope_pro_max_test | 13,423 | 216,420 | 216,420 | 462 | 15 | 46.5% | 218,698,575 | 256 / 544 | 0 |
| lvds_converter_dualclk | 383 | 50,713 | 50,713 | 612 | 21 | 72.4% | 1,825,101 | 54 / 54 | 0 |
| orangecrab_ext_pll | 19,192 | 1,261,529 | 1,261,529 | 2,855 | 99 | 70.4% | 199,111,985 | 493 / 735 | 0 |
| qfn_csi_underpad_diff | 19 | 18,863 | 18,863 | 1,224 | 39 | 96.6% | 1,524,928 | 4 / 4 | 0 |
| qfn_diffpair_escape | 1 | 26 | 26 | 26 | 2 | 40.6% | 4 | 1 / 1 | 0 |
| qfn_interior_pads | 3 | 97 | 97 | 37 | 2 | 50.5% | 38 | 3 / 3 | 0 |
| qfn_underpad_coupling | 0 | 0 | 0 | 0 | 0 | — | 0 | 0 / 0 | 0 |
| rp2350_fpga_eensy_prePlane | 8,145 | 1,072,808 | 1,072,808 | 1,156 | 41 | 80.7% | 98,161,124 | 140 / 227 | 0 |
| sonde_u | 188 | 125,545 | 125,545 | 4,650 | 156 | 91.3% | 1,033,915 | 66 / 66 | 0 |
| splitflap_driver | 2,905 | 945,315 | 945,315 | 2,529 | 87 | 86.8% | 18,669,713 | 201 / 201 | 0 |
| tigard | 4,397 | 627,310 | 627,310 | 3,363 | 113 | 82.8% | 41,533,533 | 261 / 290 | 0 |
| ulx3s | 23,716 | 6,178,330 | 6,178,330 | 9,496 | 300 | 87.6% | 524,554,831 | 608 / 827 | 0 |
| watchy | 1,939 | 166,116 | 166,116 | 2,929 | 94 | 72.1% | 9,850,539 | 157 / 192 | 0 |

Across all boards, 28,996,876 distinct entries occupied 34,208,896 possible lane slots (84.76%). The router made 28,996,876 seed offers, and 936 windows returned before seed initialization. All 2,672,978,761 accepted keys matched across 158,631 windows. The DRC column compares against each stripped board. Every entry also matched its routed scalar reference.

[First three routes](m4-live-seed-lists.zip) · [Remaining 26 routes, seed counts and per-board slot totals](m4-live-seed-remaining.zip) · [First three KiCad imports](m4-live-seed-kicad.json) · [Remaining 26 KiCad imports](m4-live-seed-remaining-kicad.json)
