# Cached via rejection on all 29 boards

KiCad 10.0.8 imported the 29 RX 9070 XT sessions on the M5 Max using the original stripped boards and project rules. Every import matched its scalar reference for connectivity, copper, off-board results and DRC. On these saved exports KiCad found zero new violations relative to the stripped boards. Every router report matched the scalar session and all non-time work counters. The archive includes both sets of import measurements, the input manifest, the verification journals, settings, sessions, reports and device logs. [Raw evidence](studypc-kicad-29.zip)

| Board | KiCad routed / total | Tracks | Vias | New DRC vs stripped board, same as scalar |
|---|---:|---:|---:|---:|
| StickHub | 224 / 226 | 518 | 65 | 0 |
| cap_chain | 4 / 4 | 8 | 0 | 0 |
| complex_hierarchy | 112 / 112 | 259 | 3 | 0 |
| ecc83-pp | 20 / 20 | 36 | 0 | 0 |
| esp_prog | 45 / 46 | 136 | 18 | 0 |
| fb_t2q_fresh | 111 / 139 | 584 | 87 | 0 |
| fb_t2q_human | 115 / 139 | 645 | 105 | 0 |
| fb_t2q_pairs | 111 / 139 | 584 | 87 | 0 |
| fb_t2q_pairs2 | 111 / 139 | 507 | 86 | 0 |
| flat_hierarchy | 127 / 127 | 312 | 10 | 0 |
| glasgow_revC | 657 / 811 | 1890 | 262 | 0 |
| haasoscope_pro_max_test | 256 / 544 | 583 | 78 | 0 |
| interf_u | 198 / 200 | 1028 | 77 | 0 |
| kit-dev-coldfire-xilinx_5213 | 518 / 534 | 1985 | 284 | 0 |
| lvds_converter_dualclk | 54 / 54 | 161 | 21 | 0 |
| multichannel_mixer-unrouted | 160 / 160 | 396 | 34 | 0 |
| orangecrab_ext_pll | 493 / 735 | 1140 | 114 | 0 |
| pic_programmer | 125 / 125 | 319 | 7 | 0 |
| qfn_csi_underpad_diff | 4 / 4 | 16 | 3 | 0 |
| qfn_diffpair_escape | 1 / 1 | 1 | 0 | 0 |
| qfn_interior_pads | 3 / 3 | 3 | 0 | 0 |
| qfn_underpad_coupling | 0 / 0 | 0 | 0 | 0 |
| rp2350_fpga_eensy_prePlane | 140 / 227 | 362 | 41 | 0 |
| sonde_u | 66 / 66 | 148 | 4 | 0 |
| splitflap_driver | 201 / 201 | 592 | 116 | 0 |
| tigard | 261 / 290 | 709 | 98 | 0 |
| ulx3s | 608 / 827 | 1398 | 198 | 0 |
| video | 1347 / 1458 | 5371 | 707 | 0 |
| watchy | 157 / 192 | 352 | 59 | 0 |
