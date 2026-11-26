# M4 Pro bitmap release on all 29 boards

The release uses the bitmap to deduplicate each frontier before rekeying. Every session and all non-time work and phase fields matched the independently saved scalar result. The settings and logs identify the input, rules, executable, pricing module and device.

| Board | Router connections routed / total | Searches | Expansions | KiCad routed / total | New violations |
|---|---:|---:|---:|---:|---:|
| ecc83-pp | 20 / 20 | 35 | 51,968 | 20 / 20 | 0 |
| StickHub | 224 / 226 | 4,682 | 6,632,984 | 224 / 226 | 0 |
| video | 1,347 / 1,458 | 37,011 | 715,034,267 | 1,347 / 1,458 | 0 |
| interf_u | 198 / 200 | 5,492 | 57,278,240 | 198 / 200 | 0 |
| pic_programmer | 125 / 125 | 1,974 | 5,759,315 | 125 / 125 | 0 |
| multichannel_mixer-unrouted | 160 / 160 | 1,232 | 4,414,300 | 160 / 160 | 0 |
| complex_hierarchy | 112 / 112 | 573 | 1,020,459 | 112 / 112 | 0 |
| kit-dev-coldfire-xilinx_5213 | 518 / 534 | 16,058 | 188,376,314 | 518 / 534 | 0 |
| cap_chain | 4 / 4 | 4 | 3,252 | 4 / 4 | 0 |
| esp_prog | 45 / 46 | 406 | 1,482,244 | 45 / 46 | 0 |
| fb_t2q_fresh | 111 / 139 | 8,509 | 122,138,940 | 111 / 139 | 0 |
| fb_t2q_human | 115 / 139 | 6,507 | 121,745,950 | 115 / 139 | 0 |
| fb_t2q_pairs | 111 / 139 | 8,509 | 122,138,940 | 111 / 139 | 0 |
| fb_t2q_pairs2 | 111 / 139 | 7,921 | 148,724,984 | 111 / 139 | 0 |
| flat_hierarchy | 127 / 127 | 1,139 | 6,060,717 | 127 / 127 | 0 |
| glasgow_revC | 724 / 879 | 28,397 | 251,204,182 | 657 / 811 | 0 |
| haasoscope_pro_max_test | 256 / 544 | 20,692 | 242,664,496 | 256 / 544 | 0 |
| lvds_converter_dualclk | 54 / 54 | 383 | 1,853,340 | 54 / 54 | 0 |
| orangecrab_ext_pll | 498 / 740 | 19,192 | 219,398,143 | 493 / 735 | 0 |
| qfn_csi_underpad_diff | 4 / 4 | 19 | 1,534,125 | 4 / 4 | 0 |
| qfn_diffpair_escape | 1 / 1 | 1 | 4 | 1 / 1 | 0 |
| qfn_interior_pads | 3 / 3 | 3 | 38 | 3 / 3 | 0 |
| qfn_underpad_coupling | 0 / 0 | 0 | 0 | 0 / 0 | 0 |
| rp2350_fpga_eensy_prePlane | 154 / 241 | 8,145 | 102,799,821 | 140 / 227 | 0 |
| sonde_u | 66 / 66 | 218 | 1,041,031 | 66 / 66 | 0 |
| splitflap_driver | 201 / 201 | 4,776 | 18,998,709 | 201 / 201 | 0 |
| tigard | 282 / 311 | 4,397 | 45,606,556 | 261 / 290 | 0 |
| ulx3s | 612 / 831 | 39,211 | 531,110,050 | 608 / 827 | 0 |
| watchy | 157 / 192 | 1,939 | 10,200,839 | 157 / 192 | 0 |

[First three boards and audit](m4-bitmap-checks.zip) · [Other 26 M4 routes and three M5 release checks](bitmap-additional-checks.zip)

All 29 fresh KiCad 10.0.8 imports matched the scalar metrics for the same stripped board and project rules. New violations are counted against each stripped board. [First three imports](m4-bitmap-kicad.json) · [Remaining 26 imports](m4-bitmap-remaining-kicad.json)
