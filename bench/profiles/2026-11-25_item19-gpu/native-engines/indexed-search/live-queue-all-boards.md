# Exact indexed queue order across 29 complete boards

Each board ran twice on the M4 Pro with one routing worker and native Metal pricing. The host candidate kept one outstanding key per node in 32 indexed heaps. Each fine window matched the original radix queue in net, bounds, accepted key count and ordered SHA-256 digest. Both arms matched independent scalar copper and every non-time report field on the same inputs and project rules.

| Board | Fine windows | Empty windows | Accepted priority and node pairs | Routed / total |
|---|---:|---:|---:|---:|
| ecc83-pp | 35 | 0 | 51,968 | 20 / 20 |
| interf_u | 3,805 | 0 | 49,815,434 | 198 / 200 |
| pic_programmer | 1,257 | 0 | 5,386,725 | 125 / 125 |
| StickHub | 4,682 | 0 | 6,613,875 | 224 / 226 |
| multichannel_mixer-unrouted | 832 | 0 | 4,227,472 | 160 / 160 |
| complex_hierarchy | 413 | 0 | 965,784 | 112 / 112 |
| kit-dev-coldfire-xilinx_5213 | 9,272 | 0 | 164,222,023 | 518 / 534 |
| video | 22,410 | 13 | 642,483,206 | 1,347 / 1,458 |
| cap_chain | 4 | 0 | 3,252 | 4 / 4 |
| esp_prog | 406 | 0 | 1,475,806 | 45 / 46 |
| fb_t2q_fresh | 5,819 | 23 | 102,907,316 | 111 / 139 |
| fb_t2q_human | 4,441 | 5 | 104,087,947 | 115 / 139 |
| fb_t2q_pairs | 5,819 | 23 | 102,907,316 | 111 / 139 |
| fb_t2q_pairs2 | 5,396 | 1 | 130,647,580 | 111 / 139 |
| flat_hierarchy | 666 | 0 | 5,768,095 | 127 / 127 |
| glasgow_revC | 19,063 | 50 | 236,450,676 | 724 / 879 |
| haasoscope_pro_max_test | 13,423 | 0 | 218,698,575 | 256 / 544 |
| lvds_converter_dualclk | 383 | 0 | 1,825,101 | 54 / 54 |
| orangecrab_ext_pll | 19,192 | 224 | 199,111,985 | 498 / 740 |
| qfn_csi_underpad_diff | 19 | 0 | 1,524,928 | 4 / 4 |
| qfn_diffpair_escape | 1 | 0 | 4 | 1 / 1 |
| qfn_interior_pads | 3 | 0 | 38 | 3 / 3 |
| qfn_underpad_coupling | 0 | 0 | 0 | 0 / 0 |
| rp2350_fpga_eensy_prePlane | 8,145 | 597 | 98,161,124 | 154 / 241 |
| sonde_u | 188 | 0 | 1,033,915 | 66 / 66 |
| splitflap_driver | 2,905 | 0 | 18,669,713 | 201 / 201 |
| tigard | 4,397 | 0 | 41,533,533 | 282 / 311 |
| ulx3s | 23,716 | 0 | 524,554,831 | 612 / 831 |
| watchy | 1,939 | 0 | 9,850,539 | 157 / 192 |

All 2,672,978,761 accepted keys matched across 158,631 windows, including 936 empty windows. The captured GPU comparison remains a separate test. [First three boards](m4-live-indexed-three-boards.zip) · [Remaining 26 boards](m4-live-indexed-remaining.zip)

KiCad 10.0.8 independently imported all 29 candidate sessions on the original stripped boards with their project rules. Copper, connectivity and DRC matched the paired scalar imports on every board, including pre-existing violations. [First three comparisons](m4-live-indexed-checks-kicad.json) · [Remaining 26 comparisons](m4-live-indexed-remaining-kicad.json)
