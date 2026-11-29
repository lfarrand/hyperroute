# Classifying 32 via sites at a time

A word holds the obstacle-free flags for 32 adjacent cells in one board row. For every offset in the via disk, shift two adjacent source words to align the 32 flags and intersect them with a bitwise AND. A zero word ends the remaining offset checks. Both the C++ and Vulkan variants pack the same input, apply the same disk, unpack the result into the existing byte table, and restore mask-owner exceptions. Zero padding keeps shifts inside the allocated map. The normal search consumes the same representation as before. Packing, unpacking and GPU transfers are included.

All 33 via classes from the 29 boards matched the original byte-oriented CPU scan after every rotated repetition on StudyPC. The qfn_underpad_coupling input has no classes. Same historical DSNs, project rules, one worker, large pages requested, Windows 11, Clang 23.1.6 Release, Ryzen 9 9950X3D2, RX 9070 XT and CPU revision `cf53e5e` as the [byte-oriented experiment](../native-via/stages.md). The PC was available for normal use. The scan columns show warm medians and ranges of five class totals after an initial round. The three preparation columns show medians and ranges for fresh processes with the variant order rotated over three rounds. The GPU preparation includes asynchronous Vulkan startup from the beginning of net planning. [Raw samples](pc-stages.jsonl)

| Board | Scalar scan ms | Packed CPU scan ms | Packed GPU scan ms | Scalar prepare ms | Packed CPU prepare ms | Packed GPU prepare ms |
|---|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 0.30 [0.29–0.30] | 0.08 [0.07–0.11] | 0.79 [0.69–0.92] | 2.06 [1.96–2.06] | 1.81 [1.80–1.88] | 102.23 [100.91–106.88] |
| interf_u | 13.05 [12.93–13.93] | 2.08 [2.05–2.10] | 3.21 [3.11–4.06] | 28.86 [27.94–31.63] | 16.57 [16.37–16.63] | 110.09 [106.42–121.84] |
| pic_programmer | 16.11 [15.98–16.29] | 2.71 [2.70–2.72] | 3.69 [3.29–4.12] | 46.44 [38.43–50.04] | 24.72 [24.61–27.50] | 107.97 [101.09–111.42] |
| StickHub | 0.67 [0.67–0.68] | 0.19 [0.18–0.23] | 0.78 [0.72–0.84] | 14.63 [13.89–16.71] | 13.52 [13.38–13.53] | 103.20 [98.81–107.99] |
| multichannel_mixer-unrouted | 9.96 [9.89–10.20] | 2.05 [1.90–2.19] | 2.90 [2.70–5.24] | 50.77 [49.78–53.42] | 41.20 [39.23–41.37] | 104.21 [103.32–117.76] |
| complex_hierarchy | 4.55 [4.46–4.73] | 0.78 [0.76–0.81] | 1.22 [1.15–1.32] | 19.82 [19.10–26.58] | 15.37 [15.21–16.87] | 108.46 [106.99–109.45] |
| kit-dev-coldfire-xilinx_5213 | 43.84 [43.39–45.10] | 7.65 [7.53–7.69] | 7.96 [7.56–9.01] | 166.47 [163.22–174.00] | 103.69 [103.44–105.87] | 112.62 [108.58–113.80] |
| video | 94.49 [94.22–95.89] | 16.09 [15.81–16.18] | 14.01 [13.62–14.89] | 346.52 [324.66–351.45] | 199.25 [198.62–205.34] | 204.41 [203.28–205.10] |
| cap_chain | 0.43 [0.43–0.84] | 0.08 [0.08–0.11] | 0.65 [0.61–0.66] | 1.47 [1.45–1.51] | 1.13 [1.11–1.18] | 101.80 [97.94–160.28] |
| esp_prog | 0.25 [0.24–0.27] | 0.07 [0.06–0.07] | 0.59 [0.56–0.64] | 2.35 [2.22–2.69] | 2.07 [2.06–2.30] | 106.55 [96.64–108.56] |
| fb_t2q_fresh | 5.82 [5.73–6.08] | 0.85 [0.84–0.89] | 1.53 [1.36–2.26] | 18.70 [15.28–22.71] | 10.42 [10.26–12.17] | 107.78 [101.08–109.77] |
| fb_t2q_human | 5.85 [5.81–6.02] | 0.85 [0.85–0.93] | 1.39 [1.24–1.56] | 17.12 [17.08–17.51] | 10.09 [10.08–10.56] | 104.39 [101.56–115.07] |
| fb_t2q_pairs | 5.91 [5.87–5.99] | 0.90 [0.86–0.93] | 1.38 [1.27–1.45] | 15.51 [15.29–15.60] | 10.19 [9.85–11.60] | 108.35 [99.28–124.27] |
| fb_t2q_pairs2 | 5.84 [5.65–7.11] | 0.84 [0.83–0.84] | 1.38 [1.37–1.52] | 18.10 [15.55–19.65] | 10.01 [9.97–10.53] | 106.56 [98.95–125.49] |
| flat_hierarchy | 96.78 [96.16–98.43] | 10.78 [10.73–10.87] | 7.84 [7.38–8.05] | 216.88 [191.02–236.28] | 63.89 [60.78–64.24] | 112.37 [110.81–120.14] |
| glasgow_revC | 2.06 [2.04–2.13] | 0.55 [0.54–0.57] | 1.23 [1.15–1.26] | 113.31 [113.18–125.22] | 115.34 [110.86–120.27] | 121.20 [112.50–133.97] |
| haasoscope_pro_max_test | 5.39 [5.34–5.62] | 0.97 [0.94–1.01] | 1.63 [1.51–1.74] | 45.41 [38.26–45.81] | 33.82 [32.47–37.61] | 104.79 [99.47–141.25] |
| lvds_converter_dualclk | 1.41 [1.40–1.82] | 0.28 [0.27–0.29] | 0.92 [0.85–1.07] | 4.91 [4.84–5.05] | 3.78 [3.71–4.34] | 103.46 [103.18–123.24] |
| orangecrab_ext_pll | 0.45 [0.44–0.47] | 0.15 [0.14–0.15] | 0.78 [0.73–0.85] | 17.35 [17.21–21.14] | 17.36 [17.18–17.61] | 108.56 [104.30–120.83] |
| qfn_csi_underpad_diff | 0.71 [0.70–0.72] | 0.14 [0.14–0.14] | 0.76 [0.72–0.82] | 4.13 [3.82–4.21] | 3.43 [3.37–4.28] | 105.06 [104.85–119.46] |
| qfn_diffpair_escape | 0.32 [0.32–0.33] | 0.06 [0.06–0.07] | 0.85 [0.75–1.18] | 1.85 [1.67–2.18] | 1.38 [1.33–1.41] | 118.81 [99.50–155.62] |
| qfn_interior_pads | 0.32 [0.31–0.32] | 0.06 [0.06–0.07] | 0.64 [0.54–0.68] | 1.84 [1.79–1.96] | 1.48 [1.38–1.70] | 113.44 [108.43–135.39] |
| qfn_underpad_coupling | 0.00 [0.00–0.00] | 0.00 [0.00–0.00] | 0.00 [0.00–0.00] | 1.48 [1.36–1.73] | 1.31 [1.23–1.34] | 1.43 [1.41–2.53] |
| rp2350_fpga_eensy_prePlane | 0.24 [0.23–0.25] | 0.09 [0.09–0.09] | 0.62 [0.59–0.75] | 15.07 [14.18–15.22] | 14.22 [14.10–14.48] | 132.93 [104.55–145.57] |
| sonde_u | 2.58 [2.53–2.60] | 0.55 [0.55–0.56] | 1.24 [1.18–1.29] | 14.65 [12.07–15.85] | 10.42 [10.13–11.13] | 110.26 [102.45–146.29] |
| splitflap_driver | 12.78 [11.16–32.13] | 2.04 [1.28–5.64] | 2.98 [2.42–4.06] | 30.36 [29.68–30.62] | 24.50 [23.75–25.81] | 115.68 [103.05–142.95] |
| tigard | 1.77 [1.46–2.83] | 0.34 [0.33–0.47] | 1.03 [0.96–1.16] | 18.93 [18.73–19.09] | 18.15 [17.11–18.57] | 116.00 [106.52–213.00] |
| ulx3s | 3.75 [2.78–4.32] | 0.74 [0.72–0.89] | 1.72 [1.66–1.81] | 38.14 [37.90–40.20] | 36.13 [35.56–38.61] | 122.11 [106.91–629.02] |
| watchy | 0.88 [0.87–1.23] | 0.23 [0.23–0.28] | 0.88 [0.83–0.99] | 12.95 [12.44–14.55] | 11.76 [11.60–12.26] | 110.91 [101.38–545.59] |

On video, packing reduced the median scan from 94.49 ms to 16.09 ms on the CPU. The packed GPU scan took 14.01 ms. With device startup and the rest of preparation included, the packed CPU took 199.25 ms and the packed GPU took 204.41 ms. On flat_hierarchy, the GPU's 7.84 ms warm scan also beat the packed CPU's 10.78 ms, while the packed CPU completed preparation in 63.89 ms against 112.37 ms on the GPU. Most of the original scan improvement on these boards is available through the data representation alone.

Run `python integrate.py <separate-cf53e5e-source>` with native-via adjacent, compile `glslc -O packed.comp -o packed.spv`, and build the instrumented source tree in Release in `build`. From the directory containing `packed.spv` and `build/hyperroute.exe`, run `python stages.py <PC-input-capture> <new-results-directory>`. For whole routes, `routes.py <repo> <PC-input-capture> <new-results-directory> ecc83-pp StickHub video` rotates the same three variants and verifies work counts and session hashes for every run.

## Complete routes on three boards

Three rotated rounds of all three variants. Each session hash matched the KiCad-checked session for that board. Expansions, searches and routed counts agreed. Process wall seconds, median and range, include setup. [Raw runs](pc-routes.jsonl)

| Board | Scalar CPU s | Packed CPU s | Packed GPU s |
|---|---:|---:|---:|
| ecc83-pp | 0.166 [0.159–0.173] | 0.165 [0.165–0.170] | 0.287 [0.285–0.292] |
| StickHub | 1.347 [1.297–1.363] | 1.354 [1.290–1.360] | 1.459 [1.419–1.468] |
| video | 118.114 [117.203–121.366] | 117.079 [116.698–117.456] | 117.805 [117.085–117.885] |

The ranges overlap for all three video pairs, including scalar CPU versus packed GPU. The packed GPU remained slower on both smaller boards.
