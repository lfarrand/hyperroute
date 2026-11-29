# Via-site classification on both benchmark suites

StudyPC ran one router at a time. These are the eight demos and 21 KRT inputs from the item 13 capture. The driver checked every DSN against its manifest and passed each project's rules. The CPU and GPU produced the same complete classification bytes on every class of every board. One board had no via class. The experiment used one route worker, large pages requested, CPU source `cf53e5e`, Clang 23.1.6 (Release), Windows 11, Ryzen 9 9950X3D2 and Radeon RX 9070 XT. The PC was available for normal use. Run order rotated. [Driver](stage_ab.py) · [Stage integration](stage.py) · [Raw measurements](pc-stages.jsonl)

The first two timing columns measure only classification, summed over each board's classes. Each is the median and range of five warm CPU/GPU pairs after discarding the first pair per class. Each pair started from identical site bytes and compared every byte immediately afterward. The GPU time includes buffer allocation, upload, dispatch, wait, readback and mask-owner correction. The other columns measure the beginning of router preparation through the last via class in fresh processes, in three rotated rounds. Cold starts the device at the first class. Overlap starts it during net planning. Zero applicable classes entails zero class-scan time. In the overlap arm on the zero-class board, device shutdown can finish after the preparation timer; the raw file records whole-process times too.

| Board | Classes | Warm CPU scan ms | Warm GPU scan ms | CPU prepare ms | Cold GPU prepare ms | Overlapped GPU prepare ms |
|---|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 1 | 0.42 [0.37–0.53] | 0.74 [0.61–0.81] | 2.09 [2.00–2.12] | 100.89 [100.16–101.52] | 97.11 [95.45–97.67] |
| interf_u | 2 | 18.91 [17.24–22.81] | 5.68 [5.47–5.98] | 35.63 [31.95–36.12] | 115.62 [114.16–116.12] | 106.69 [101.54–110.71] |
| pic_programmer | 2 | 20.29 [17.03–28.24] | 7.00 [6.80–8.05] | 38.85 [38.23–49.32] | 125.64 [123.51–126.19] | 101.94 [101.30–103.95] |
| StickHub | 1 | 0.90 [0.83–0.98] | 1.17 [1.12–1.21] | 14.12 [14.01–14.18] | 111.58 [108.60–112.77] | 98.20 [96.00–98.60] |
| multichannel_mixer-unrouted | 1 | 17.49 [10.72–17.93] | 5.68 [5.59–5.98] | 48.87 [48.78–53.23] | 141.26 [138.21–145.77] | 105.59 [103.27–107.53] |
| complex_hierarchy | 1 | 4.78 [4.57–4.94] | 1.33 [1.28–1.57] | 19.05 [19.01–19.14] | 114.87 [112.13–119.44] | 97.79 [97.52–99.47] |
| kit-dev-coldfire-xilinx_5213 | 2 | 70.23 [55.70–73.77] | 20.41 [19.19–27.31] | 152.58 [149.44–163.66] | 212.43 [210.07–218.05] | 121.74 [119.37–134.23] |
| video | 2 | 146.73 [130.54–159.69] | 37.58 [37.29–39.75] | 335.12 [282.01–339.93] | 319.22 [318.03–319.79] | 223.52 [218.05–231.54] |
| cap_chain | 1 | 0.70 [0.43–0.75] | 0.77 [0.68–0.88] | 1.57 [1.49–1.58] | 101.61 [100.19–102.23] | 98.35 [94.64–102.17] |
| esp_prog | 1 | 0.29 [0.29–0.31] | 0.79 [0.72–0.85] | 2.28 [2.26–2.30] | 98.51 [97.81–111.29] | 100.58 [99.60–102.80] |
| fb_t2q_fresh | 1 | 8.55 [6.40–9.64] | 2.59 [2.49–3.12] | 15.63 [15.35–16.32] | 108.66 [108.47–112.71] | 102.48 [96.31–105.07] |
| fb_t2q_human | 1 | 6.99 [5.90–9.74] | 2.53 [2.48–2.70] | 15.19 [15.11–15.39] | 109.74 [108.68–120.83] | 99.54 [97.12–104.49] |
| fb_t2q_pairs | 1 | 9.38 [8.63–9.78] | 2.63 [2.51–2.73] | 15.47 [15.30–16.92] | 111.14 [107.73–114.22] | 99.83 [97.91–101.31] |
| fb_t2q_pairs2 | 1 | 8.52 [8.43–9.67] | 2.45 [2.37–2.52] | 15.92 [15.67–17.55] | 110.95 [110.81–118.48] | 102.05 [96.69–104.03] |
| flat_hierarchy | 2 | 146.04 [139.37–154.95] | 21.04 [19.43–21.39] | 177.24 [171.69–202.71] | 172.66 [164.81–174.19] | 123.34 [120.19–131.00] |
| glasgow_revC | 1 | 3.15 [2.54–3.30] | 2.25 [2.16–2.58] | 110.86 [109.87–113.44] | 208.61 [206.59–208.94] | 114.61 [114.30–115.41] |
| haasoscope_pro_max_test | 1 | 9.08 [8.23–9.19] | 2.16 [1.92–4.53] | 37.02 [36.62–40.52] | 135.00 [129.40–137.64] | 102.05 [101.34–102.55] |
| lvds_converter_dualclk | 1 | 2.42 [1.47–2.47] | 1.32 [1.29–1.38] | 4.96 [4.95–5.10] | 105.56 [98.11–122.01] | 95.63 [93.50–100.09] |
| orangecrab_ext_pll | 1 | 0.57 [0.51–0.58] | 1.10 [1.05–1.15] | 16.71 [16.70–16.96] | 114.59 [112.49–119.40] | 98.07 [97.17–98.57] |
| qfn_csi_underpad_diff | 1 | 0.94 [0.89–1.07] | 0.80 [0.72–0.87] | 3.89 [3.84–3.92] | 101.55 [99.65–101.80] | 98.34 [98.09–99.34] |
| qfn_diffpair_escape | 1 | 0.53 [0.32–0.53] | 0.75 [0.73–0.80] | 1.75 [1.74–1.79] | 99.55 [98.89–102.11] | 99.11 [95.59–101.63] |
| qfn_interior_pads | 1 | 0.55 [0.54–0.63] | 0.83 [0.69–0.92] | 1.93 [1.76–1.99] | 102.50 [96.44–102.91] | 96.03 [94.94–100.28] |
| qfn_underpad_coupling | 0 | 0.00 [0.00–0.00] | 0.00 [0.00–0.00] | 1.22 [1.19–1.34] | 1.25 [1.22–1.31] | 1.30 [1.27–1.30] |
| rp2350_fpga_eensy_prePlane | 1 | 0.29 [0.27–0.36] | 0.89 [0.84–0.90] | 13.63 [13.59–13.65] | 109.89 [109.30–112.63] | 102.00 [99.63–102.04] |
| sonde_u | 1 | 2.77 [2.60–2.89] | 2.05 [1.97–2.15] | 11.97 [11.74–12.12] | 109.66 [109.38–109.88] | 99.91 [98.48–100.95] |
| splitflap_driver | 1 | 11.17 [10.93–11.19] | 3.88 [3.49–4.08] | 29.21 [28.38–29.38] | 122.75 [122.50–124.60] | 104.53 [98.28–109.82] |
| tigard | 1 | 2.06 [1.65–2.23] | 1.51 [1.42–1.53] | 18.16 [18.12–18.52] | 116.12 [108.48–116.18] | 99.10 [96.20–99.77] |
| ulx3s | 1 | 3.86 [3.60–4.06] | 2.69 [2.49–2.76] | 37.16 [36.70–37.82] | 135.57 [132.90–137.75] | 104.17 [98.67–104.84] |
| watchy | 1 | 1.27 [1.26–1.34] | 1.20 [1.17–1.38] | 12.46 [12.27–12.58] | 113.08 [105.72–119.14] | 100.13 [97.22–100.72] |

The overlapped preparation range was below the CPU range on video, coldfire and flat_hierarchy. Despite faster warm scans on several smaller boards, device setup generally cost more than it saved there. These measurements end at via classification. A complete route also performs negotiation, repair, cleanup and other work.
