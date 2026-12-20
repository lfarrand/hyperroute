# Backward via mask release check on all 29 boards

The aligned release build on the Apple M5 Max reproduced the scalar copper, searches, expansions and full logical report on all eight demos and 21 KRT boards. Each route opened Metal and used one worker. macOS reported large pages unsupported. A fresh KiCad 10.0.8 import of each session into the pinned same-export project reproduced the scalar score, copper and violations. The DRC column counts violations added to the stripped board on import. Each count also occurred in that board’s scalar reference. [Release source, images, commands, trial CSV, sessions, reports, logs and KiCad results](m5-via-lanes-release-all29.zip)

Each row records one release correctness trial. Its median, minimum and maximum coincide. All four times are seconds on the M5. The sum uses the two phases in the same trial. StudyPC qualification uses separate interleaved control and candidate runs.

| Board | KiCad connected | Tracks | Vias | DRC | Negotiation | Second chance | Sum | Whole |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 20/20 | 36 | 0 | 0 | 0.00767 | 0.00000 | 0.00767 | 0.40274 |
| interf_u | 198/200 | 1028 | 77 | 0 | 2.67551 | 1.16745 | 3.84296 | 6.89085 |
| pic_programmer | 125/125 | 319 | 7 | 0 | 0.58863 | 0.00000 | 0.58864 | 0.77774 |
| StickHub | 224/226 | 518 | 65 | 0 | 0.80455 | 0.00161 | 0.80616 | 0.94288 |
| multichannel_mixer-unrouted | 160/160 | 396 | 34 | 0 | 0.43211 | 0.00000 | 0.43211 | 0.58594 |
| complex_hierarchy | 112/112 | 259 | 3 | 0 | 0.11723 | 0.00000 | 0.11723 | 0.20903 |
| kit-dev-coldfire-xilinx_5213 | 518/534 | 1985 | 284 | 0 | 13.74953 | 4.24315 | 17.99268 | 27.61265 |
| video | 1347/1458 | 5371 | 707 | 0 | 67.77566 | 15.67010 | 83.44576 | 97.70530 |
| cap_chain | 4/4 | 8 | 0 | 0 | 0.00045 | 0.00000 | 0.00045 | 0.04040 |
| esp_prog | 45/46 | 136 | 18 | 0 | 0.13228 | 0.00187 | 0.13415 | 0.19382 |
| fb_t2q_fresh | 111/139 | 584 | 87 | 0 | 5.62057 | 1.27752 | 6.89809 | 15.34018 |
| fb_t2q_human | 115/139 | 645 | 105 | 0 | 5.30902 | 1.99176 | 7.30078 | 14.45405 |
| fb_t2q_pairs | 111/139 | 584 | 87 | 0 | 5.63096 | 1.30068 | 6.93164 | 15.33446 |
| fb_t2q_pairs2 | 111/139 | 507 | 86 | 0 | 5.90458 | 1.74494 | 7.64952 | 18.09921 |
| flat_hierarchy | 127/127 | 312 | 10 | 0 | 0.80702 | 0.00000 | 0.80702 | 1.26431 |
| glasgow_revC | 657/811 | 1890 | 262 | 0 | 20.24513 | 3.21894 | 23.46407 | 30.94921 |
| haasoscope_pro_max_test | 256/544 | 583 | 78 | 0 | 19.00283 | 1.21591 | 20.21874 | 26.25211 |
| lvds_converter_dualclk | 54/54 | 161 | 21 | 0 | 0.16104 | 0.00000 | 0.16105 | 0.22983 |
| orangecrab_ext_pll | 493/735 | 1140 | 114 | 0 | 15.11868 | 1.89402 | 17.01270 | 23.48972 |
| qfn_csi_underpad_diff | 4/4 | 16 | 3 | 0 | 0.06694 | 0.00000 | 0.06694 | 0.18131 |
| qfn_diffpair_escape | 1/1 | 1 | 0 | 0 | 0.00008 | 0.00000 | 0.00008 | 0.04075 |
| qfn_interior_pads | 3/3 | 3 | 0 | 0 | 0.00011 | 0.00000 | 0.00011 | 0.04063 |
| qfn_underpad_coupling | 0/0 | 0 | 0 | 0 | 0.00000 | 0.00000 | 0.00000 | 0.03457 |
| rp2350_fpga_eensy_prePlane | 140/227 | 362 | 41 | 0 | 2.24633 | 0.48762 | 2.73395 | 10.76654 |
| sonde_u | 66/66 | 148 | 4 | 0 | 0.09837 | 0.00000 | 0.09837 | 0.18137 |
| splitflap_driver | 201/201 | 592 | 116 | 0 | 2.07661 | 0.00000 | 2.07661 | 2.32411 |
| tigard | 261/290 | 709 | 98 | 0 | 2.96709 | 0.29180 | 3.25889 | 5.22058 |
| ulx3s | 608/827 | 1398 | 198 | 0 | 50.02071 | 1.02924 | 51.04995 | 58.89068 |
| watchy | 157/192 | 352 | 59 | 0 | 0.73957 | 0.09663 | 0.83620 | 1.09468 |
