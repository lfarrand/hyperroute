# Item 123. Pre-run estimates on StudyPC, 28 December 2026

Run `python3 tools/fit_estimate.py` from the repository root to regenerate both files.
The fit and the check use the same 29 boards from pc/0038 and krt-boards/0032.
Both records used ordinary pages and 16 requested threads. The PC was in use.
The ranges describe the saved samples. They do not measure a speed change or guarantee a peak.

The input table records the C++ estimator on KiCad 10.0.9 exports with tracks and pours
stripped and project rules applied. The last column times the library call in microseconds.
It excludes export, DSN reading, formatting and process startup. See docs/PERFORMANCE.md.

The fitted log value is a + b log(1 + connections/16) + c log(1 + cells/100000).
Add the log offsets before exponentiation. The limits exclude the most negative and
most positive residual and round outwards to 0.001 log units.

| Target | a | b | c | Low offset | High offset | Hits |
|---|---:|---:|---:|---:|---:|---:|
| seconds | -3.9165046474 | 1.5480942629 | 0.5011988708 | -1.421 | 2.336 | 27/29 |
| peak_mib | 3.1434438565 | 0.5639926056 | 0.7139338483 | -0.661 | 0.767 | 27/29 |

Each estimate gives low / point / high. An asterisk marks a miss.
Time is process wall time. Memory is the highest recorded phase working set.

| Board | Grid | Connections | Time (s) | Estimate (s) | Peak (MiB) | Estimate (MiB) | Call (us) |
|---|---|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 251 x 224 x 2 | 20 | 0.05 | 0.02461 / 0.1019 / 1.054 | 45.01 | 32.39 / 62.73 / 135.1 | 1850 |
| interf_u | 733 x 687 x 2 | 200 | 4.91 | 0.9019 / 3.735 / 38.62 | 703.72 | 289.1 / 560 / 1206 | 2651 |
| pic_programmer | 1013 x 629 x 2 | 125 | 1.02 | 0.5194 / 2.151 / 22.24 | 596.27 | 265.3 / 513.7 / 1106 | 2507 |
| StickHub | 236 x 565 x 2 | 226 | 1.7 | 0.6181 / 2.56 / 26.47 | 180.69 | 140.1 / 271.3 / 584.1 | 2863 |
| multichannel_mixer-unrouted | 1105 x 1115 x 2 | 160 | 0.77 | 1.001 / 4.144 / 42.85 * | 988.49 | 469.2 / 908.7 / 1957 | 3275 |
| complex_hierarchy | 640 x 510 x 2 | 112 | 0.43 | 0.3307 / 1.369 / 14.16 | 323.77 | 163.4 / 316.5 / 681.6 | 2083 |
| kit-dev-coldfire-xilinx_5213 | 1865 x 1085 x 4 | 534 | 42.23 | 10.45 / 43.29 / 447.6 | 2474.48 | 2045 / 3960 / 8528 | 3032 |
| video | 3445 x 1181 x 4 | 1458 | 125.72 | 68.03 / 281.7 / 2913 | 5849.69 | 5845 / 1.132e+04 / 2.437e+04 | 4513 |
| cap_chain | 265 x 205 x 2 | 4 | 0.02 | 0.009819 / 0.04066 / 0.4204 | 38.19 | 22.95 / 44.45 / 95.72 | 3080 |
| esp_prog | 323 x 150 x 2 | 46 | 0.21 | 0.05497 / 0.2276 / 2.354 | 73.11 | 41.68 / 80.73 / 173.8 | 2562 |
| fb_t2q_fresh | 869 x 513 x 2 | 139 | 22.73 | 0.5106 / 2.114 / 21.86 * | 922.10 | 221.6 / 429.3 / 924.3 | 2727 |
| fb_t2q_human | 869 x 513 x 2 | 139 | 20.68 | 0.5106 / 2.114 / 21.86 | 903.04 | 221.6 / 429.3 / 924.3 | 2709 |
| fb_t2q_pairs | 869 x 513 x 2 | 139 | 21.85 | 0.5106 / 2.114 / 21.86 | 924.09 | 221.6 / 429.3 / 924.3 | 2278 |
| fb_t2q_pairs2 | 869 x 513 x 2 | 139 | 13.79 | 0.5106 / 2.114 / 21.86 | 923.78 | 221.6 / 429.3 / 924.3 | 2761 |
| flat_hierarchy | 1770 x 1097 x 2 | 127 | 2.0 | 0.9048 / 3.747 / 38.74 | 469.35 | 571.6 / 1107 / 2384 * | 2370 |
| glasgow_revC | 805 x 495 x 4 | 879 | 34.68 | 10.08 / 41.75 / 431.6 | 1336.52 | 873.3 / 1691 / 3642 | 2990 |
| haasoscope_pro_max_test | 1012 x 628 x 10 | 544 | 142.76 | 9.538 / 39.5 / 408.4 | 9136.33 | 1742 / 3374 / 7266 * | 3616 |
| lvds_converter_dualclk | 505 x 355 x 2 | 54 | 0.29 | 0.1013 / 0.4196 / 4.339 | 157.72 | 81.62 / 158.1 / 340.4 | 3195 |
| orangecrab_ext_pll | 513 x 234 x 6 | 740 | 22.96 | 5.397 / 22.35 / 231.1 | 756.33 | 473.1 / 916.3 / 1973 | 2685 |
| qfn_csi_underpad_diff | 255 x 355 x 4 | 4 | 0.28 | 0.01463 / 0.06057 / 0.6263 | 73.35 | 40.49 / 78.42 / 168.9 | 1770 |
| qfn_diffpair_escape | 205 x 205 x 2 | 1 | 0.02 | 0.00717 / 0.02969 / 0.307 | 31.12 | 19.15 / 37.08 / 79.85 | 1592 |
| qfn_interior_pads | 205 x 205 x 2 | 3 | 0.03 | 0.008517 / 0.03527 / 0.3647 | 32.48 | 20.39 / 39.48 / 85.02 | 1495 |
| qfn_underpad_coupling | 201 x 201 x 2 | 0 | 0.02 | 0.006469 / 0.02679 / 0.277 | 30.80 | 18.27 / 35.38 / 76.19 | 1608 |
| rp2350_fpga_eensy_prePlane | 183 x 364 x 6 | 241 | 9.02 | 0.7922 / 3.281 / 33.92 | 403.02 | 180.7 / 350 / 753.6 | 1869 |
| sonde_u | 828 x 447 x 2 | 66 | 0.3 | 0.1754 / 0.7262 / 7.509 | 296.97 | 137.5 / 266.3 / 573.5 | 1523 |
| splitflap_driver | 2189 x 341 x 2 | 201 | 1.66 | 1.09 / 4.514 / 46.68 | 722.87 | 375.9 / 727.9 / 1567 | 1821 |
| tigard | 465 x 465 x 4 | 311 | 1.6 | 1.6 / 6.625 / 68.5 | 428.72 | 331.2 / 641.4 / 1381 | 2312 |
| ulx3s | 945 x 513 x 4 | 831 | 30.61 | 10.16 / 42.07 / 434.9 | 1668.78 | 966.4 / 1872 / 4030 | 2344 |
| watchy | 343 x 465 x 4 | 192 | 1.05 | 0.6942 / 2.875 / 29.73 | 315.12 | 211.9 / 410.4 / 883.6 | 8598 |
