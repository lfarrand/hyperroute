# Item 123. Check the estimate on 29 boards

On 21 December 2026, the printed range included 28 of 29 recorded route times.
Only `fb_t2q_fresh` exceeded its upper limit, by 0.03 s.
The largest observed command time was 54.727 ms on `pic_programmer`.
**PC state — in use.** WSL builds and tests ran before and after the block.
Host CPU use averaged 81.81%. The elapsed times do not verify the one-second limit.
The highest peak working set was 17.39 MiB on `video`.

## Method

The build used commit `424324c7` on Windows 11 Pro with MSVC 19.52.37032.0, x64 Release, `/O2 /WX`.
The AMD Ryzen 9 9950X3D2 has 16 cores and 32 logical processors.
Both `kicad-cli` and `pcbnew` reported version 10.0.9.
The export used `kicad_roundtrip.prepare` to remove tracks and pours.
All 29 DSN hashes matched the reference data with the first line (file name) excluded.

The command was `hyperroute.exe --input <board>.dsn --estimate` with ordinary pages.
The process held `route.lock` for 11.82 s. This interval includes the process checks.
The first pass warmed the cache. Only the next three passes count, in forward, reverse and forward order.
The command wrote no session. Its output was identical across all four passes.
Grid cells, copper layers and on-board tree connections matched all 29 route reports.
Each command printed `pc/0034` and `krt-boards/0027`.

The test used the power and sleep guard in `tools/ab_bench.py`. The normal A/B command requires session and report paths.
The estimate rejects those paths. The Windows performance counter measured one process at a time from launch through exit.
The test checked Windows processes before and after each command and WSL processes before and after the block.
The High performance plan stayed on AC power. Both AC sleep and hibernation timeouts were zero.
[Raw results](results.json) include the process counts, clock drift, executable hash and all 87 observations.

## Results

The first eight boards use `pc/0034`. The other 21 use `krt-boards/0027`.
The [fit](../../../docs/PERFORMANCE.md#estimate-a-run-before-routing-item-123-2026-12-21) uses the same records.
The route RAM column gives the model for grid and scratch space. The records contain no measured route peaks.
The command RAM column gives the largest Windows `PeakWorkingSetSize` for the estimate process across the three passes.
Spread equals the difference between the maximum and minimum divided by the median.

| Board | Cells | Layers | Connections | Route RAM (MiB) | Route range (s) | Record (s) | Inside | Command RAM (MiB) | Command min / median / max (ms) | Spread |
|---|---:|---:|---:|---:|---:|---:|:---:|---:|---:|---:|
| `ecc83-pp` | 112,448 | 2 | 20 | 37 | 0.08–2.31 | 0.16 | yes | 14.45 | 25.876 / 27.618 / 31.473 | 20.3% |
| `interf_u` | 1,007,142 | 2 | 200 | 1122 | 1.02–29.61 | 4.00 | yes | 15.12 | 31.064 / 34.017 / 35.952 | 14.4% |
| `pic_programmer` | 1,274,354 | 2 | 125 | 1420 | 0.60–17.48 | 1.52 | yes | 16.19 | 36.459 / 41.130 / 54.727 | 44.4% |
| `StickHub` | 266,680 | 2 | 226 | 298 | 0.95–27.59 | 2.49 | yes | 14.88 | 29.420 / 32.462 / 38.496 | 28.0% |
| `multichannel_mixer-unrouted` | 2,464,150 | 2 | 160 | 2086 | 1.01–29.25 | 1.01 | yes | 14.74 | 28.996 / 34.405 / 35.432 | 18.7% |
| `complex_hierarchy` | 652,800 | 2 | 112 | 728 | 0.45–13.08 | 0.68 | yes | 15.17 | 30.272 / 37.698 / 40.095 | 26.1% |
| `kit-dev-coldfire-xilinx_5213` | 8,094,100 | 4 | 534 | 2164 | 8.43–242.65 | 34.26 | yes | 16.11 | 34.033 / 42.053 / 44.666 | 25.3% |
| `video` | 16,274,180 | 4 | 1458 | 2281 | 50.17–1442.81 | 92.57 | yes | 17.39 | 33.233 / 46.696 / 50.495 | 37.0% |
| `cap_chain` | 108,650 | 2 | 4 | 17 | 0.04–1.33 | 0.16 | yes | 14.37 | 29.155 / 30.828 / 31.754 | 8.4% |
| `esp_prog` | 96,900 | 2 | 46 | 59 | 0.14–4.22 | 0.32 | yes | 14.55 | 26.215 / 34.523 / 34.612 | 24.3% |
| `fb_t2q_fresh` | 891,594 | 2 | 139 | 994 | 0.63–18.14 | 18.17 | no | 14.75 | 31.611 / 33.235 / 34.234 | 7.9% |
| `fb_t2q_human` | 891,594 | 2 | 139 | 994 | 0.63–18.14 | 14.56 | yes | 14.75 | 29.876 / 32.367 / 33.267 | 10.5% |
| `fb_t2q_pairs` | 891,594 | 2 | 139 | 994 | 0.63–18.14 | 18.13 | yes | 14.76 | 32.893 / 35.331 / 53.162 | 57.4% |
| `fb_t2q_pairs2` | 891,594 | 2 | 139 | 994 | 0.63–18.14 | 11.09 | yes | 14.76 | 30.767 / 31.107 / 35.306 | 14.6% |
| `flat_hierarchy` | 3,883,380 | 2 | 127 | 2108 | 0.90–26.14 | 2.81 | yes | 16.35 | 38.645 / 41.617 / 48.231 | 23.0% |
| `glasgow_revC` | 1,593,900 | 4 | 879 | 1677 | 9.22–265.34 | 27.78 | yes | 16.16 | 39.518 / 45.213 / 46.691 | 15.9% |
| `haasoscope_pro_max_test` | 6,355,360 | 10 | 544 | 2136 | 7.78–224.00 | 113.20 | yes | 15.48 | 39.803 / 40.661 / 45.573 | 14.2% |
| `lvds_converter_dualclk` | 358,550 | 2 | 54 | 178 | 0.18–5.45 | 0.34 | yes | 14.48 | 26.933 / 28.629 / 35.299 | 29.2% |
| `orangecrab_ext_pll` | 720,252 | 6 | 740 | 743 | 5.84–168.21 | 19.41 | yes | 15.43 | 32.636 / 36.332 / 41.675 | 24.9% |
| `qfn_csi_underpad_diff` | 362,100 | 4 | 4 | 53 | 0.05–1.47 | 0.36 | yes | 14.44 | 26.656 / 27.936 / 29.353 | 9.7% |
| `qfn_diffpair_escape` | 84,050 | 2 | 1 | 5 | 0.03–1.15 | 0.15 | yes | 14.42 | 25.610 / 31.606 / 33.074 | 23.6% |
| `qfn_interior_pads` | 84,050 | 2 | 3 | 8 | 0.04–1.26 | 0.13 | yes | 14.43 | 28.130 / 28.595 / 28.756 | 2.2% |
| `qfn_underpad_coupling` | 80,802 | 2 | 0 | 5 | 0.03–1.10 | 0.12 | yes | 14.42 | 26.621 / 32.105 / 38.818 | 38.0% |
| `rp2350_fpga_eensy_prePlane` | 399,672 | 6 | 241 | 413 | 1.09–31.59 | 14.10 | yes | 15.07 | 28.832 / 30.113 / 32.484 | 12.1% |
| `sonde_u` | 740,232 | 2 | 66 | 673 | 0.26–7.51 | 0.50 | yes | 15.08 | 34.924 / 36.112 / 36.616 | 4.7% |
| `splitflap_driver` | 1,492,898 | 2 | 201 | 1663 | 1.15–33.22 | 1.67 | yes | 14.79 | 27.183 / 29.668 / 31.044 | 13.0% |
| `tigard` | 864,900 | 4 | 311 | 910 | 1.79–51.48 | 1.79 | yes | 15.05 | 30.241 / 31.720 / 36.951 | 21.2% |
| `ulx3s` | 1,939,140 | 4 | 831 | 2040 | 9.05–260.33 | 26.15 | yes | 15.84 | 35.388 / 38.081 / 41.018 | 14.8% |
| `watchy` | 637,980 | 4 | 192 | 672 | 0.88–25.36 | 0.99 | yes | 14.97 | 36.244 / 42.214 / 43.407 | 17.0% |
