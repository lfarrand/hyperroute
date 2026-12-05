# StudyPC release checks for the backward via mask

All eight demos and 21 KRT boards matched scalar copper, the full non-time report and phase work on StudyPC with one worker, large pages and the Radeon RX 9070 XT. A fresh same-export KiCad 10.0.8 import for each board matched its scalar connectivity and copper, with zero new violations on all 29. The ordered video trace was checked separately in the earlier diagnostic. [Native check sessions, images and source pins, settings, reports, device logs and import results](studypc-via-lanes-checks.zip) · [Ordered backward trace](m5-backward-via-lanes.zip)

These are single verification routes. The median, minimum and maximum for each clock equal the value shown. The last column uses the router’s internal elapsed time. The four-arm comparison measures the whole process separately.

| Board | Connected | Tracks | Vias | New DRC | Negotiation (s) | Second chance (s) | Sum (s) | In router (s) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 20/20 | 36 | 0 | 0 | 0.00628 | 0.00000 | 0.00628 | 0.46825 |
| interf_u | 198/200 | 1028 | 77 | 0 | 2.93081 | 1.43125 | 4.36206 | 8.62452 |
| pic_programmer | 125/125 | 319 | 7 | 0 | 0.81816 | 0.00001 | 0.81817 | 1.38207 |
| StickHub | 224/226 | 518 | 65 | 0 | 1.71088 | 0.00444 | 1.71532 | 2.27055 |
| multichannel_mixer-unrouted | 160/160 | 396 | 34 | 0 | 0.62019 | 0.00001 | 0.62019 | 1.46359 |
| complex_hierarchy | 112/112 | 259 | 3 | 0 | 0.16576 | 0.00000 | 0.16577 | 0.70694 |
| kit-dev-coldfire-xilinx_5213 | 518/534 | 1985 | 284 | 0 | 18.02240 | 5.83223 | 23.85463 | 37.71140 |
| video | 1347/1458 | 5371 | 707 | 0 | 85.71884 | 24.78470 | 110.50354 | 132.15900 |
| cap_chain | 4/4 | 8 | 0 | 0 | 0.00068 | 0.00000 | 0.00068 | 0.39716 |
| esp_prog | 45/46 | 136 | 18 | 0 | 0.18034 | 0.00341 | 0.18375 | 0.66441 |
| fb_t2q_fresh | 111/139 | 584 | 87 | 0 | 6.63387 | 1.71229 | 8.34616 | 20.89140 |
| fb_t2q_human | 115/139 | 645 | 105 | 0 | 6.70852 | 2.63664 | 9.34516 | 19.05460 |
| fb_t2q_pairs | 111/139 | 584 | 87 | 0 | 6.37583 | 1.69515 | 8.07098 | 20.71390 |
| fb_t2q_pairs2 | 111/139 | 507 | 86 | 0 | 6.84531 | 2.33436 | 9.17967 | 23.73670 |
| flat_hierarchy | 127/127 | 312 | 10 | 0 | 1.06111 | 0.00001 | 1.06111 | 2.14123 |
| glasgow_revC | 657/811 | 1890 | 262 | 0 | 25.30937 | 5.07624 | 30.38561 | 41.29860 |
| haasoscope_pro_max_test | 256/544 | 583 | 78 | 0 | 18.72921 | 1.69443 | 20.42364 | 28.94970 |
| lvds_converter_dualclk | 54/54 | 161 | 21 | 0 | 0.17467 | 0.00000 | 0.17468 | 0.61676 |
| orangecrab_ext_pll | 493/735 | 1140 | 114 | 0 | 18.61827 | 2.45886 | 21.07713 | 29.80950 |
| qfn_csi_underpad_diff | 4/4 | 16 | 3 | 0 | 0.06187 | 0.00000 | 0.06187 | 0.49398 |
| qfn_diffpair_escape | 1/1 | 1 | 0 | 0 | 0.00018 | 0.00000 | 0.00018 | 0.34181 |
| qfn_interior_pads | 3/3 | 3 | 0 | 0 | 0.00022 | 0.00000 | 0.00023 | 0.34777 |
| qfn_underpad_coupling | 0/0 | 0 | 0 | 0 | 0.00000 | 0.00000 | 0.00000 | 0.33745 |
| rp2350_fpga_eensy_prePlane | 140/227 | 362 | 41 | 0 | 2.72883 | 0.66369 | 3.39252 | 14.10470 |
| sonde_u | 66/66 | 148 | 4 | 0 | 0.11175 | 0.00000 | 0.11175 | 0.53102 |
| splitflap_driver | 201/201 | 592 | 116 | 0 | 2.36274 | 0.00001 | 2.36275 | 2.99527 |
| tigard | 261/290 | 709 | 98 | 0 | 3.49427 | 0.40324 | 3.89751 | 6.81464 |
| ulx3s | 608/827 | 1398 | 198 | 0 | 56.16393 | 1.28416 | 57.44809 | 68.83700 |
| watchy | 157/192 | 352 | 59 | 0 | 0.84848 | 0.12696 | 0.97544 | 1.63485 |
