# StudyPC block A, 30 December 2026

**In use. All timing verdicts are invalid for M1/M2 qualification.** The five
video wall times had 1.512% spread, within the 5% limit. WMI, Bambu Studio
and other desktop processes consumed CPU throughout the session. No competing
compiler or router was detected at run boundaries. Repeat the timings in a
quiet slot before changing a default or certifying a latency target.

The tested revision was `ea3fdcd7a5bbe9025348bd0de59318fc67143e77` on
`origin/merge-train-29`. Only measurements and this report changed. All board
processing and timed work ran locally and offline. The results below are
diagnostics. The repeatability, numerical comparisons and DRC checks stand
independently of the timing restriction.

## Machine and run controls

| Setting | Observed value |
| --- | --- |
| Host | StudyPC, Windows 11 Pro 10.0.26300.10253 |
| CPU | AMD Ryzen 9 9950X3D2, 16 cores, 32 logical processors |
| Physical memory | 134,877,642,752 bytes, 125.61 GiB |
| Vulkan | AMD Radeon RX 9070 XT, 26.30.02 (LLPC), driver 2.0.422, SDK 1.4.370.0 |
| Toolchain | MSVC 19.52.37032.0, C++20, Ninja Release, /O2, default /fp:precise, /arch:AVX2 and /fp:strict on fdtd_accel.cpp |
| Build | KR_SPICE_VULKAN and KR_FDTD_VULKAN enabled, KR_BUILD_TESTS off. External probe linked to kr_core and gui_board_search.cpp |
| KiCad | CLI and pcbnew 10.0.9. Both exported DSNs used the bundled pcbnew |
| Power | AC, High performance 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c, AC standby and hibernate both 0 seconds at every boundary |
| Sleep guard | SetThreadExecutionState with ES_CONTINUOUS and ES_SYSTEM_REQUIRED for each session, restored at exit |
| Page mode | Ordinary throughout. Both real-board reports confirmed large pages off |
| Concurrency | One benchmark process at a time. No build or test suite during timing |

[Before](env_before.json) and [after](env_after.json) contain the powercfg
outputs, uptime, physical and committed bytes, CPU, Vulkan, OS, KiCad and
process samples. Times are UTC. CPU percentages use one logical processor
as 100%. The table shows the busiest other process at each boundary. The
largest recorded per-run difference between elapsed wall and monotonic
time was 0.88 ms.

| Block | Start | End | Uptime h before / after | Commit / physical before / after | Top CPU before / after |
| --- | --- | --- | --- | --- | --- |
| blockcal | 19:06:45 | 19:15:28 | 35.71 / 35.86 | 53.53% / 52.97% | WmiPrvSE 86.3% / WmiPrvSE 95.9% |
| block418 | 19:15:33 | 19:15:55 | 35.86 / 35.87 | 52.94% / 52.99% | WmiPrvSE 110.5% / WmiPrvSE 99.6% |
| block510 | 19:16:00 | 19:16:13 | 35.87 / 35.87 | 52.91% / 52.90% | WmiPrvSE 92.3% / WmiPrvSE 113.0% |
| block532 | 19:16:18 | 19:19:21 | 35.87 / 35.92 | 52.94% / 52.58% | WmiPrvSE 104.8% / WmiPrvSE 111.0% |
| block639 | 19:19:26 | 19:19:56 | 35.93 / 35.93 | 52.56% / 52.53% | WmiPrvSE 93.0% / WmiPrvSE 88.2% |
| block405 | 19:20:01 | 19:20:20 | 35.94 / 35.94 | 52.57% / 52.47% | WmiPrvSE 94.9% / WmiPrvSE 117.2% |
| block546 | 19:20:25 | 19:25:12 | 35.94 / 36.02 | 52.56% / 52.58% | WmiPrvSE 94.4% / WmiPrvSE 86.1% |
| extra418 | 19:26:47 | 19:27:09 | 36.05 / 36.06 | 52.74% / 52.76% | WmiPrvSE 108.7% / WmiPrvSE 105.8% |
| extra639 | 19:27:14 | 19:28:07 | 36.06 / 36.07 | 52.75% / 52.63% | WmiPrvSE 91.8% / WmiPrvSE 96.5% |
| extra405 | 19:28:12 | 19:28:47 | 36.07 / 36.08 | 52.68% / 52.50% | WmiPrvSE 112.1% / WmiPrvSE 93.4% |

The extra series followed a rebuild of the external probe only, outside
timing. It admitted slash-prefixed net names, extended the 100,000-element
PDN to 100 points and added the 100,000-node PEX run. The first search
series remains in the JSON under `superseded_without_slash`. Its name filter
had skipped the net token on lvds_converter_dualclk.

Each case discarded one warm-up per arm. The five measured rounds used
AB / BA / AB / BA / AB or ABC / BCA / CAB / ACB / BAC. Each min and max
pair defines the closed range [min..max]. Spread is (max − min) / median.
A / arm is the ratio of medians. Touching or overlapping ranges are **not
resolved**. Disjoint ranges also carry no speed claim in this session.
RSS is the peak process working set, including validation and driver memory.
For the router it is the larger of sampled Windows peak working set and
recorded phase peaks. GPU MiB measures the single explicit Vulkan memory
allocation per solve at vkAllocateMemory. Driver-private allocations and
physical VRAM residency are unknown. Each SHA-256 prefix identifies the
full digest in the linked JSON. Each measured arm repeated its digest 5/5.

## Calibration and item 532

[Calibration samples](calibration_video.json) also supply the video case for
[item 532](item532_spatial_index.json). Each real board used one stripped
DSN, project floors from project_rules, default workers and ab_bench.run_once.
The table uses process wall time, including startup and output. Synthetic
rows time route_board only. No pre-change binary ran. This two-demo screen
cannot settle the 29-board regression or the no-slowdown requirement.

| Case | Arm | Min ms | Median ms | Max ms | Spread | RSS MiB | GPU MiB | A / arm | Range vs A | SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| widths | release | 84.1896 | 86.9048 | 93.4702 | 10.68% | 679.00 | – | – | – | `d7d445da19fb` |
| remote | release | 5.3671 | 5.4382 | 5.9899 | 11.45% | 25.69 | – | – | – | `3b0d51435e98` |
| coldfire | release | 29139.0000 | 29606.4000 | 29868.8000 | 2.47% | 2570.43 | – | – | – | `17f4e0bcff0e` |
| video | release | 85788.8000 | 86690.9000 | 87099.8000 | 1.51% | 4406.85 | – | – | – | `355cc5450a1d` |

| Board | Workers | Routed | Expansions | New DRC | Full session SHA-256 |
| --- | --- | --- | --- | --- | --- |
| widths | 16 | 16/16 | 1,008 | n/a | `d7d445da19fbcbcc5790c31716e41bb79b652673ad66a211866ce385c6cccd71` |
| remote | 1 | 1/1 | 113 | n/a | `3b0d51435e98e4a7c252ab02783212123e9f7cc51beb557124e2dbdd62a68518` |
| coldfire | 20 | 534/534 | 251,654,514 | 0 | `17f4e0bcff0ebc8f937d745b8807561e220ea5644ef366f02c1aaf47ff121390` |
| video | 17 | 1434/1458 | 1,003,230,893 | 0 | `355cc5450a1dc9926e320e912fff4fad2b31cf2dfa72fc722e4034d4146679cd` |

Each session and expansion count matched the [item 532 reference](../2026-12-29_item532-memory-parity/README.md).
For each demo one copy of the identical sessions was imported into its
stripped board. Project rules matched. KiCad compared violations by identity
and multiplicity without refill. Both demos had zero errors before and after.
Video returned 2 for 24 open connections. Coldfire returned 0. Both verifier
lists were empty. The synthetic boards passed verify_routes and copper_connected.
There is no KiCad DRC result for synthetic or non-routing tests.

The fixtures in tests/test_class_tests.cpp used a 100 µm grid for twelve
widths and the retained remote wire for three pads. The latter index used
708 bytes after query, under 2 KiB. Both used 16 requested threads. Ordinary
pages bypass per-array tracking, so the width-array figure is unavailable
here. The earlier 791,304-byte result against 1 MiB belongs to the linked
study. RSS includes worker scratch and cannot validate that array bound.

## Item 418. Live search

[Search samples](item418_search_latency.json) cover all 8 installed demos
and 21 KRT inputs. Cold time runs from GuiBoardSearch.load on an open
GuiDocument snapshot through publication of the blank page. Each incremental
query runs from search submission to the first available page, with a
yielding poll. This excludes frame scheduling, rendering and file open.
The driver typed up to ten characters of a net, reference, value, pin number
and footprint suffix in that order. It used net and ref filters and the pin
category. For each field it kept the first longest eligible token, capped
at ten, using ASCII letters, digits, underscore, dot, slash and hyphen.

Each page matched search_linear, including ordering. Checks covered query
generation, selection of the first hit, rejection of the previous page,
cancellation and revision changes on reload. Hashes cover field index,
hit count and ordered item IDs. Key percentiles use nearest ranks pooled
over five runs per board. Cold build and key response are separate metrics.

| Board | Cold min ms | Median ms | Max ms | Spread | Keys | Key min ms | p50 ms | p95 ms | Max ms | Key spread | Stale | RSS MiB | SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| ecc83-pp | 3.9783 | 4.7564 | 5.2019 | 25.73% | 150 | 0.0062 | 0.0080 | 0.0466 | 0.0969 | 1126.71% | 0 | 10.53 | `352447530a0b` |
| interf_u | 15.4682 | 16.4143 | 16.9191 | 8.84% | 175 | 0.0056 | 0.0095 | 0.1411 | 0.3428 | 3549.47% | 0 | 23.40 | `3db916315fcf` |
| pic_programmer | 14.3738 | 15.3482 | 16.8828 | 16.35% | 180 | 0.0035 | 0.0109 | 0.1280 | 0.3652 | 3303.20% | 0 | 22.35 | `a3c20c66c0b9` |
| StickHub | 21.0768 | 21.8255 | 27.7119 | 30.40% | 170 | 0.0059 | 0.0073 | 0.1982 | 0.2300 | 3069.86% | 0 | 30.46 | `cd0251c6c0c3` |
| multichannel_mixer-unrouted | 33.0170 | 35.7708 | 36.4464 | 9.59% | 155 | 0.0066 | 0.0217 | 0.1468 | 0.3253 | 1468.66% | 0 | 44.34 | `6e958d093d6c` |
| complex_hierarchy | 17.5185 | 18.1133 | 18.4611 | 5.20% | 170 | 0.0041 | 0.0118 | 0.0715 | 0.2120 | 1557.30% | 0 | 25.35 | `219ae1acdf49` |
| coldfire | 58.3445 | 60.0732 | 64.4017 | 10.08% | 215 | 0.0064 | 0.0211 | 0.4280 | 0.8142 | 3828.44% | 0 | 64.98 | `8a8685cdaa26` |
| video | 142.6955 | 150.0671 | 178.4878 | 23.85% | 185 | 0.0068 | 0.0220 | 1.3797 | 2.3640 | 10714.55% | 0 | 130.86 | `c2ad3eec56c5` |
| cap_chain | 0.8527 | 0.9019 | 1.0477 | 21.62% | 140 | 0.0030 | 0.0079 | 0.0278 | 0.0824 | 1005.06% | 0 | 7.14 | `28be8c6b92a4` |
| esp_prog | 3.3235 | 3.5765 | 4.0019 | 18.97% | 170 | 0.0055 | 0.0129 | 0.0323 | 0.0954 | 696.90% | 0 | 9.82 | `3b2735cc453b` |
| fb_t2q_fresh | 9.7631 | 10.3021 | 14.3602 | 44.62% | 185 | 0.0061 | 0.0220 | 0.2458 | 0.3604 | 1610.45% | 0 | 17.30 | `be6f0df0cc93` |
| fb_t2q_human | 11.4375 | 12.8851 | 13.6322 | 17.03% | 185 | 0.0064 | 0.0208 | 0.2472 | 0.3330 | 1570.19% | 0 | 19.96 | `edbe63963890` |
| fb_t2q_pairs | 9.6450 | 10.5011 | 11.1952 | 14.76% | 185 | 0.0064 | 0.0199 | 0.2484 | 0.4367 | 2162.31% | 0 | 17.30 | `be6f0df0cc93` |
| fb_t2q_pairs2 | 9.2434 | 9.5502 | 9.8110 | 5.94% | 185 | 0.0042 | 0.0163 | 0.2300 | 0.3502 | 2122.70% | 0 | 17.30 | `be6f0df0cc93` |
| flat_hierarchy | 16.1238 | 16.5837 | 18.6586 | 15.28% | 185 | 0.0051 | 0.0172 | 0.0904 | 0.2779 | 1586.05% | 0 | 24.82 | `7c4b2b96791f` |
| glasgow_revC | 38.8209 | 42.8079 | 47.5848 | 20.47% | 210 | 0.0063 | 0.0192 | 0.7120 | 1.0765 | 5545.08% | 0 | 53.27 | `b1352cb22ce2` |
| haasoscope_pro_max_test | 17.6019 | 19.3904 | 20.5242 | 15.07% | 185 | 0.0069 | 0.0276 | 0.6104 | 1.1601 | 4178.26% | 0 | 25.95 | `c531bcd3c8d8` |
| lvds_converter_dualclk | 2.8349 | 2.8630 | 2.9057 | 2.47% | 165 | 0.0060 | 0.0078 | 0.0437 | 0.0948 | 1138.46% | 0 | 9.11 | `da2bd8763984` |
| orangecrab_ext_pll | 24.4538 | 26.4070 | 33.5132 | 34.31% | 185 | 0.0063 | 0.0251 | 0.2757 | 1.0763 | 4262.95% | 0 | 34.80 | `b3cba8115fd6` |
| qfn_csi_underpad_diff | 1.4159 | 1.5150 | 1.8856 | 31.00% | 165 | 0.0045 | 0.0106 | 0.0471 | 0.0894 | 800.94% | 0 | 7.68 | `2fa9a13c2fe3` |
| qfn_diffpair_escape | 1.1236 | 1.1250 | 1.5154 | 34.83% | 155 | 0.0031 | 0.0073 | 0.0302 | 0.0432 | 549.32% | 0 | 7.38 | `a3a56bb2ed25` |
| qfn_interior_pads | 1.1450 | 1.3346 | 1.5632 | 31.34% | 155 | 0.0032 | 0.0116 | 0.0444 | 0.0989 | 825.00% | 0 | 7.36 | `7b10e54d4960` |
| qfn_underpad_coupling | 1.1218 | 1.1804 | 1.3557 | 19.82% | 155 | 0.0014 | 0.0075 | 0.0369 | 0.0934 | 1226.67% | 0 | 7.37 | `9945335cfd17` |
| rp2350_fpga_eensy_prePlane | 14.3816 | 15.2952 | 15.9032 | 9.95% | 180 | 0.0062 | 0.0220 | 0.1542 | 0.2998 | 1325.51% | 0 | 22.72 | `e13b37868089` |
| sonde_u | 6.6932 | 6.8817 | 7.3586 | 9.67% | 165 | 0.0060 | 0.0087 | 0.0606 | 0.0823 | 877.01% | 0 | 13.93 | `315c5c29a9b8` |
| splitflap_driver | 8.1701 | 8.5177 | 8.9376 | 9.01% | 175 | 0.0067 | 0.0185 | 0.2208 | 0.4212 | 2240.54% | 0 | 16.12 | `2498a53b6825` |
| tigard | 12.7257 | 12.8945 | 13.5157 | 6.13% | 190 | 0.0062 | 0.0099 | 0.1579 | 0.3487 | 3459.60% | 0 | 22.09 | `aebbc346d7ce` |
| ulx3s | 30.1071 | 31.3370 | 32.9142 | 8.96% | 200 | 0.0063 | 0.0147 | 0.2684 | 1.1741 | 7837.58% | 0 | 40.66 | `2df41190a935` |
| watchy | 9.5224 | 10.1388 | 12.7207 | 31.55% | 170 | 0.0037 | 0.0096 | 0.2195 | 0.4221 | 4358.33% | 0 | 17.63 | `4d1f1febf49c` |

All 5,090 measured edits returned hits with zero stale results. The
highest observed board p95 was 1.3797 ms on video. All 29 observed p95
values were below 100 ms. Cold builds can exceed 100 ms. The desktop load
prevents exclusive latency certification.

## Item 510. Legalization

[Placement samples](item510_fast_legalize.json) use the production
run_legalizer fixture from tests/test_legalize_runs.cpp with seed 51000
plus part count, 1,000 µm grid and a single serial start. A is the default.
B sets fast_legalize, the implementation of `--placer-fast-legalize`. Timing
includes copying the input, legalization and weighted HPWL scoring. The
legality check ran afterwards. These results cover legalization alone.

| Case | Arm | Min ms | Median ms | Max ms | Spread | RSS MiB | GPU MiB | A / arm | Range vs A | SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 150 | baseline | 37.6987 | 37.9728 | 38.1905 | 1.30% | 6.87 | – | – | – | `7bf2b3fe06b8` |
| 150 | fast | 15.2118 | 15.4593 | 16.8190 | 10.40% | 7.14 | – | 2.456 | disjoint | `7bf2b3fe06b8` |
| 300 | baseline | 157.8884 | 161.6972 | 166.9772 | 5.62% | 7.75 | – | – | – | `5f1519c0ce1c` |
| 300 | fast | 42.2005 | 43.0918 | 45.1648 | 6.88% | 8.23 | – | 3.752 | disjoint | `5f1519c0ce1c` |
| 600 | baseline | 691.9413 | 717.3941 | 723.5553 | 4.41% | 9.31 | – | – | – | `823f691a924a` |
| 600 | fast | 141.3992 | 143.2615 | 151.3736 | 6.96% | 10.21 | – | 5.008 | disjoint | `823f691a924a` |

| Parts | Weighted HPWL µm | Pair checks A / B | B sites pruned | Pose and score parity |
| --- | --- | --- | --- | --- |
| 150 | 4067437.5 | 95244 / 17894 | 18357 | exact |
| 300 | 10055512.5 | 518312 / 50542 | 89947 | exact |
| 600 | 26783100 | 2129041 / 111637 | 432000 | exact |

Hashes serialize each part's x, y, angle and side in order followed by
binary64 weighted HPWL. All layouts were legal. The 300-part 1.5× gate
remains open because the slot was in use.

## Item 639. Prepared native SPICE sweeps

[SPICE samples](item639_spice_arena.json) follow shunt_grid in
tests/test_spice_sim.cpp. The deck has N − 2 shunt resistors of 1 kΩ
on nodes modulo 2,000, a 1 A drive into n0 and a variable Rfeed between
n0 and n1. Rfeed advances from 1 to 100 Ω in 1 Ω increments. The original
two-point check ends at 2 Ω. DC uses 0, 0.5 and 1 A, AC uses three linear
points from 1 Hz to 1 kHz, and transient uses a 1 s step ending at 2.5 s.
The two-point variant includes an AC amplitude of 1. The extended PDN
uses the original transient source card without that amplitude.

A calls simulate_spice on fresh text for every trial. B includes one
PreparedSpice construction at one worker and one run per trial. Each
prepared run checked exactly one preparation, one plan, the expected
solve count and no fallback. Separate untimed four- and sixteen-worker
checks follow the five pairs. Each case had one SHA-256 across all twelve
payloads, covering all axis samples and real and imaginary binary64 values
at n0 and n1. Different deck sizes can agree at these two probes.

| Case | Arm | Min ms | Median ms | Max ms | Spread | RSS MiB | GPU MiB | A / arm | Range vs A | SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 32_dc | fresh | 6.2059 | 6.5346 | 7.3096 | 16.89% | 6.30 | – | – | – | `7144466e5155` |
| 32_dc | prepared | 4.6628 | 4.7147 | 5.3563 | 14.71% | 6.30 | – | 1.386 | disjoint | `7144466e5155` |
| 32_ac | fresh | 10.2727 | 11.4969 | 11.8253 | 13.50% | 6.29 | – | – | – | `561b4b7fdc8e` |
| 32_ac | prepared | 6.9002 | 6.9729 | 7.9078 | 14.45% | 6.30 | – | 1.649 | disjoint | `561b4b7fdc8e` |
| 32_tran | fresh | 11.0097 | 12.1380 | 13.1696 | 17.79% | 6.31 | – | – | – | `63beba1ab609` |
| 32_tran | prepared | 7.6639 | 7.6985 | 7.9161 | 3.28% | 6.30 | – | 1.577 | disjoint | `63beba1ab609` |
| 1200_dc | fresh | 121.8567 | 127.4302 | 131.3465 | 7.45% | 7.84 | – | – | – | `7144466e5155` |
| 1200_dc | prepared | 33.4175 | 35.1387 | 36.7654 | 9.53% | 7.60 | – | 3.626 | disjoint | `7144466e5155` |
| 1200_ac | fresh | 172.7878 | 184.8858 | 192.3729 | 10.59% | 8.18 | – | – | – | `561b4b7fdc8e` |
| 1200_ac | prepared | 40.9995 | 43.3032 | 45.3439 | 10.03% | 7.64 | – | 4.270 | disjoint | `561b4b7fdc8e` |
| 1200_tran | fresh | 161.9643 | 164.6409 | 170.7148 | 5.31% | 8.11 | – | – | – | `63beba1ab609` |
| 1200_tran | prepared | 37.0199 | 38.1730 | 42.8108 | 15.17% | 7.62 | – | 4.313 | disjoint | `63beba1ab609` |
| 10000_dc | fresh | 669.7218 | 694.2300 | 709.4026 | 5.72% | 14.90 | – | – | – | `0272647f4510` |
| 10000_dc | prepared | 105.9947 | 111.8719 | 125.5310 | 17.46% | 13.03 | – | 6.206 | disjoint | `0272647f4510` |
| 10000_ac | fresh | 784.6448 | 809.7408 | 826.9963 | 5.23% | 15.07 | – | – | – | `5577b7eb2266` |
| 10000_ac | prepared | 130.3409 | 133.1464 | 153.1610 | 17.14% | 12.97 | – | 6.082 | disjoint | `5577b7eb2266` |
| 10000_tran | fresh | 774.2779 | 789.0295 | 821.7548 | 6.02% | 15.01 | – | – | – | `ca4df9e4f920` |
| 10000_tran | prepared | 119.1688 | 124.9384 | 132.1579 | 10.40% | 13.13 | – | 6.315 | disjoint | `ca4df9e4f920` |
| 100000_tran_2pts | fresh | 131.4717 | 138.2102 | 169.8840 | 27.79% | 66.62 | – | – | – | `6f76efb245ea` |
| 100000_tran_2pts | prepared | 80.1264 | 83.1975 | 89.5281 | 11.30% | 68.16 | – | 1.661 | disjoint | `6f76efb245ea` |
| 100000_tran | fresh | 6726.0638 | 6907.4930 | 6986.4245 | 3.77% | 68.57 | – | – | – | `c73aec7a526e` |
| 100000_tran | prepared | 769.4444 | 804.3131 | 853.4201 | 10.44% | 68.23 | – | 8.588 | disjoint | `c73aec7a526e` |

| Case | Trials | Prepare min ms | Median ms | Max ms | Spread | Arena bytes | Stamp bytes | 1 / 4 / 16 workers |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 32_dc | 100 | 0.1029 | 0.1245 | 0.1425 | 31.81% | 20234 | 19916 | exact |
| 32_ac | 100 | 0.1016 | 0.1154 | 0.1339 | 27.99% | 20233 | 19916 | exact |
| 32_tran | 100 | 0.0931 | 0.0991 | 0.1134 | 20.48% | 20228 | 19916 | exact |
| 1200_dc | 100 | 0.9656 | 1.0284 | 1.0390 | 7.14% | 808342 | 223884 | exact |
| 1200_ac | 100 | 0.9749 | 1.0077 | 1.1801 | 20.36% | 808341 | 243076 | exact |
| 1200_tran | 100 | 0.9945 | 1.0121 | 1.0530 | 5.78% | 808336 | 223884 | exact |
| 10000_dc | 100 | 6.5935 | 6.8085 | 9.2567 | 39.12% | 5153298 | 859120 | exact |
| 10000_ac | 100 | 6.7970 | 7.8498 | 8.8286 | 25.88% | 5153297 | 891144 | exact |
| 10000_tran | 100 | 6.2123 | 6.8813 | 7.5893 | 20.01% | 5153292 | 859120 | exact |
| 100000_tran_2pts | 2 | 65.0654 | 69.3309 | 72.1996 | 10.29% | 52354752 | 5180560 | exact |
| 100000_tran | 100 | 65.7637 | 67.3539 | 73.9058 | 12.09% | 52354747 | 5180560 | exact |

The 100,000-element runs stayed within 128 MiB for the arena and 32 MiB
for stamps. No exclusive sweep speedup is certified.

## Item 405. PEX transient

[PEX samples](item405_spice_vulkan.json) use the grounded R+C+CC ladder
from tests/test_spice_gpu.cpp. Case names give nodes and steps. Each
node has a 1 kΩ and 1 pF return. Neighbours share 800 Ω and 0.25 pF.
The 1 ps backward Euler drive repeats 0.5, 1, 1, 0, 0 mA. Probes 1 and 2
exclude the initial zero. Hashes cover both binary64 traces in probe order.

A starts at simulate_spice with deck text and requires native sparse LU.
B starts at simulate_pex_transient with the corresponding PexResult,
selects the RX 9070 XT explicitly and requires Vulkan direct substitution
with PCG disabled. This includes device setup, CPU replay and validation.
The two public entry points include different preparation costs. The
comparison is end to end, with fixture construction excluded. This is
not an isolated factorization benchmark. The separate ngspice KLU gate
was not run.

| Case | Arm | Min ms | Median ms | Max ms | Spread | RSS MiB | GPU MiB | A / arm | Range vs A | SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 5000_4 | sparse LU | 23.3233 | 24.2449 | 24.7965 | 6.08% | 23.53 | – | – | – | `c5ba8201b657` |
| 5000_4 | Vulkan | 128.6510 | 135.5020 | 142.7071 | 10.37% | 71.38 | 1.943 | 0.179 | disjoint | `84effd7b8c03` |
| 14000_4 | sparse LU | 63.0066 | 68.0008 | 68.8936 | 8.66% | 51.39 | – | – | – | `c5ba8201b657` |
| 14000_4 | Vulkan | 168.9179 | 173.6101 | 189.6364 | 11.93% | 80.61 | 5.444 | 0.392 | disjoint | `84effd7b8c03` |
| 35000_4 | sparse LU | 164.5182 | 176.6124 | 193.7704 | 16.56% | 127.59 | – | – | – | `c5ba8201b657` |
| 35000_4 | Vulkan | 250.7021 | 264.5336 | 279.7934 | 11.00% | 101.36 | 13.615 | 0.668 | disjoint | `84effd7b8c03` |
| 35000_40 | sparse LU | 211.4239 | 214.3618 | 219.7958 | 3.91% | 127.56 | – | – | – | `edd038a0fe84` |
| 35000_40 | Vulkan | 557.9741 | 575.4851 | 602.1067 | 7.67% | 101.41 | 13.615 | 0.372 | disjoint | `e567a9cf6d76` |
| 100000_100 | sparse LU | 996.9521 | 1039.8884 | 1053.1182 | 5.40% | 329.19 | – | – | – | `fd196c6d60dd` |
| 100000_100 | Vulkan | 3225.7684 | 3269.6139 | 3363.0326 | 4.20% | 167.51 | 38.906 | 0.318 | disjoint | `66b258e45b67` |

| Nodes × steps | Factors / solves | Max probe error V | Repeatability CPU / GPU | Observed ratio ≥ 2 |
| --- | --- | --- | --- | --- |
| 5000 × 4 | 1 / 4 | 4.3368086899420177e-19 | 5/5 / 5/5 | no |
| 14000 × 4 | 1 / 4 | 4.3368086899420177e-19 | 5/5 / 5/5 | no |
| 35000 × 4 | 1 / 4 | 4.3368086899420177e-19 | 5/5 / 5/5 | no |
| 35000 × 40 | 1 / 40 | 1.0408340855860843e-17 | 5/5 / 5/5 | no |
| 100000 × 100 | 1 / 100 | 6.591949208711867e-17 | 5/5 / 5/5 | no |

The largest absolute difference was below 1e-12 V. CPU and GPU hashes
differ at roundoff level. No tested case reached a raw median ratio of
2. The 2× qualification remains open.

## Item 546. Field kernels

[Field samples](item546_fdtd_rx9070xt.json) use one CPU worker and
the same request on all three backends. The scalar reference, AVX2 planes
and RX 9070 XT Vulkan binary64 runs used compact coefficients and combined
CPML. Positive vector-quad counts confirm AVX2 use. The field timer wraps
run_fdtd including setup, upload, compute and readback. The port timer
wraps run_fdtd_port. The fixtures and additional parity solves are outside
the timers. RSS includes those checks. The JSON also gives peak working
set through the timed solve, modelled buffer sizes and profile phases.

The graded 9 × 5 × 9 coupon and 25 × 13 × 9 dense copper fixture follow
tests/test_fdtd_accel.cpp. The 128 × 128 × 64 grid extends the same axis
formulas. All three run 16 seeded steps with CPML depths 2, 1, 2. A
separate 25 × 2 × 2 line uses the 800-step, 100 Ω load case at 64, 80
and 96 GHz. Only that port case has an S11 observable.

| Case | Arm | Min ms | Median ms | Max ms | Spread | RSS MiB | GPU MiB | A / arm | Range vs A | SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| coupon | scalar | 0.2684 | 0.2746 | 0.3085 | 14.60% | 5.97 | – | – | – | `df0ab875ed0b` |
| coupon | AVX2 | 0.2568 | 0.2643 | 0.2776 | 7.87% | 5.99 | – | 1.039 | not resolved | `df0ab875ed0b` |
| coupon | Vulkan | 123.0320 | 131.1579 | 144.7538 | 16.56% | 77.85 | 0.079 | 0.002 | disjoint | `df0ab875ed0b` |
| dense | scalar | 1.8057 | 1.8452 | 1.9505 | 7.85% | 6.19 | – | – | – | `c1e92f38ace3` |
| dense | AVX2 | 1.3020 | 1.3166 | 1.3461 | 3.35% | 6.54 | – | 1.401 | disjoint | `c1e92f38ace3` |
| dense | Vulkan | 155.1980 | 157.4562 | 168.8659 | 8.68% | 80.53 | 0.378 | 0.012 | disjoint | `c1e92f38ace3` |
| large | scalar | 692.7726 | 712.8562 | 753.6611 | 8.54% | 128.47 | – | – | – | `ee8a98e88e67` |
| large | AVX2 | 540.0904 | 583.4231 | 591.1227 | 8.75% | 185.69 | – | 1.222 | disjoint | `ee8a98e88e67` |
| large | Vulkan | 12886.1542 | 12921.8381 | 12975.1213 | 0.69% | 340.82 | 67.999 | 0.055 | disjoint | `ee8a98e88e67` |
| port | scalar | 1.9606 | 2.0911 | 2.5183 | 26.67% | 6.03 | – | – | – | `065100f588f9` |
| port | AVX2 | 1.5144 | 1.5185 | 1.6026 | 5.81% | 6.03 | – | 1.377 | disjoint | `a31509856cb0` |
| port | Vulkan | 259.1203 | 278.3053 | 285.4178 | 9.45% | 79.79 | 0.011 | 0.008 | disjoint | `a31509856cb0` |

| Case | Backend | Field max abs | Complex S11 max abs | S11 magnitude max abs | Clean / dirty | Solve RSS MiB |
| --- | --- | --- | --- | --- | --- | --- |
| coupon | scalar | 0 | – | – | exact | 5.83 |
| coupon | AVX2 | 0 | – | – | exact | 5.92 |
| coupon | Vulkan | 0 | – | – | exact | 66.25 |
| dense | scalar | 0 | – | – | exact | 6.01 |
| dense | AVX2 | 0 | – | – | exact | 6.38 |
| dense | Vulkan | 0 | – | – | exact | 66.51 |
| large | scalar | 0 | – | – | exact | 80.33 |
| large | AVX2 | 0 | – | – | exact | 137.64 |
| large | Vulkan | 0 | – | – | exact | 212.45 |
| port | scalar | – | 0 | 0 | exact | 5.91 |
| port | AVX2 | – | 1.1039590841044538e-15 | 1.0269562977782698e-15 | exact | 5.93 |
| port | Vulkan | – | 1.1039590841044538e-15 | 1.0269562977782698e-15 | exact | 66.34 |

The six field components at every node and the probe traces repeated
after an intervening unseeded solve with all final fields zero. Each
port run repeated the complex S11 bytes after a 75 Ω solve. These are
successive public API calls in one process. They do not force the driver
to reuse a particular GPU allocation. All three bins were valid and
compare_fdtd accepted the physical verdicts. Field hashes cover all
final components and traces. Port hashes cover the three complex S11
values. AVX2 and Vulkan agreed on port bytes and differed slightly from
scalar, within the 0.001 complex limit.

**Enablement remains off.** A candidate needs an exclusive end-to-end range
strictly below scalar for that workload, correct physics and sufficient
memory. These measurements cannot establish that condition. Only the RX
9070 XT ran Vulkan. Other GPUs, HIP, Metal and other CPU architectures
were outside this study. No routing changes, other-router comparisons,
release gates or full CTest run were part of this evidence-only branch.
