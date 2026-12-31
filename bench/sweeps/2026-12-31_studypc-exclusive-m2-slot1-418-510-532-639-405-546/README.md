# StudyPC overnight slot 1, Block A, 31 December 2026

**Exclusive overnight slot with documented persistent Windows background load (`WmiPrvSE.exe` PID 26592 at 2.678%–3.236% of 32-thread host CPU across all eight blocks).** Zero competing builds, routers, compilers, benchmarks, or desktop apps (`Bambu Studio`, `FPilot`, `Corsair`, `LGHUB`, `hyperroute-gui.exe`) ran at any boundary or two-second monitor sample. All Step M1/M2 controls passed: AC power, High performance scheme (`STANDBYIDLE=0`, `HIBERNATEIDLE=0`), sleep guard held, max `|wall − monotonic|` 5.69 ms, ordinary pages (`large_pages.status == off`), and `video` calibration spread **2.225%** (within the 5% M2 bar; `coldfire` spread **0.877%**). Windows Defender (`MsMpEng.exe`, 0.40%–1.12% host CPU) and brief OS/orchestrator bursts raised spread on short single-core cases; every pair with overlapping `[min..max]` ranges is marked **not resolved**.

The frozen source is `42e19c1289a8b89e789c64ddaf40f9186fc13993`. This sweep changes no router, GUI, solver, default, baseline or golden session. All boards stayed local.

## Results at a glance

| Item | Observation |
| --- | --- |
| Calibration | Video spread 2.2246%, 5/5 identical sessions |
| 532 | Four matching sessions and expansion counts. Coldfire spread 0.8771%. Both demo DRC deltas zero |
| 418 | 29 boards, 5,170 edits. Key max 1.9749 ms, cold max 191.7838 ms |
| 510 | 300 parts, fast vs default 3.646× faster. Four analytical starts in parallel vs serial 3.735× faster |
| 639 | 100,000 elements × 100 points, prepared vs fresh at 1 / 4 / 16 workers 9.075× faster, 10.202× faster, 10.520× faster |
| 405 | 100,000 nodes × 100 steps, Vulkan vs 1 / 16 workers 0.367× slower, 0.267× slower |
| 546 | Large grid vs scalar, AVX2 1.485× faster, Vulkan 0.083× slower |

Times are milliseconds unless marked otherwise. Each arm discarded one warm-up and ran five times. The tables give closed observed ranges and the ratio of reference median to candidate median. A ratio above one favours the candidate. Touching or overlapping ranges are **not resolved**. An invalid block supplies functional evidence only. No comparison between dates enters a ratio.

## Host and controls

StudyPC ran Windows 11 Pro 10.0.26300 on an AMD Ryzen 9 9950X3D2 with 16 cores, 32 logical processors and 134,877,642,752 bytes of physical memory. KiCad CLI and bundled pcbnew reported 10.0.9. Vulkan reported AMD Radeon RX 9070 XT, driver 2.0.422, 26.30.02 (LLPC), API 1.4.366. The loader warned about Galaxy overlay layer names and a duplicate AMD switchable graphics layer. Both compute paths required a successful solve on the discrete device.

MSVC 19.52.37032.0, Ninja Release, C++20, /O2 and the Vulkan 1.4.370 SDK built the router, GUI and core once. Both Vulkan switches were on and tests were off. The external probe links the GUI search object and core. It compiles the same fdtd_accel.cpp separately with /arch:AVX2 /fp:strict, as in the previous study. This affects only the probe. The stock MSVC target does not select AVX2 for this file. No AVX-512 field implementation exists in this revision. The AVX-512 exact-copper kernel serves a different workload.

| Frozen file | SHA-256 |
| --- | --- |
| `hyperroute.exe` | `1e5ccb750224ec6998d6fedf2110705790736a139c6717e61302252081aa9026` |
| `hyperroute-gui.exe` | `1024c2e2e8586eac8923adda905067c6f838a8f2df2b3aba550d660aba31ab51` |
| `kr_core.lib` | `6a7c29e04a28d0f086203f04c244d2416484f18fb36d67021099e7f1f981029c` |
| `probe.exe` | `532eaff2405e1c7cab178b4503f15197785d7fc52cf097ffd64e52edbdee34bd` |

Before and after every block the controller checked AC with GetSystemPowerStatus, High performance power settings, zero AC standby and hibernate timeouts, host memory and uptime, KiCad, Vulkan, executable hashes and CPU use. [Before](env_before.json) and [after](env_after.json) include raw powercfg output. The guard used SetThreadExecutionState with ES_CONTINUOUS and ES_SYSTEM_REQUIRED and restored the prior state on exit. Each block settled for five seconds. Only one workload process ran at a time. The controller called ab_bench._check_slot before and after each invocation, including warm-ups, and checked additional executable names including cmake. It sampled processes and AC every two seconds during each block. Sampling cannot exclude an event shorter than the sampling interval. The tables show signed wall minus monotonic elapsed time. Each run also checks wall time against Windows unbiased interrupt time, which excludes sleep.

No competing build, compiler, router, benchmark, or desktop workload was observed in any boundary audit or two-second monitor sample (`ac_samples_ok = true` on all 8 blocks; at most one workload process `hyperroute.exe` or `probe.exe` active at a time). Persistent host background load came from `WmiPrvSE.exe` (PID `26592`, 2.678%–3.236% of total 32-thread host CPU, ~91%–103% of one logical core throughout all 8 blocks) and `MsMpEng.exe` (PID `9024`, 0.40%–1.12% host CPU average per block, with brief real-time scan bursts up to 148.3% of one core during process launches). Brief transient `>= 25%` one-core spikes also appeared from `SearchIndexer.exe` (up to 146.5% of one core in `video`, 100.5% in `546`), `T3 Code (Nightly).exe` (0.13%–0.40% host CPU average; brief spikes up to 159.4% in `418` and 147.4% in `639`), short `git.exe` status polls, `AUEPMaster.exe`, and a 12-second `BackgroundDownload.exe` burst (7 of 239 monitor samples at `00:54:18`–`00:54:30 UTC`, peaking at 177.3% of one core = 5.54% host CPU during `639` `1200_tran` / `10000_dc`; `100000_tran` ran cleanly three minutes later). An initial `coldfire` attempt (`discarded`) was dropped because `git.exe`, `DSAService.exe`, and `MsMpEng.exe` spiked during the run; `coldfire` was re-run cleanly at 0.877% spread. Item `510` was interrupted mid-block (`600_starts`) when the prior runner session exited; after waiting passively for that PID to exit with zero overlap, `510`, `639`, `405`, and `546` ran cleanly from scratch sequentially.

| Block | UTC start / end | Uptime h | Commit / physical | WMI PID 26592, % host | Wall − monotonic ms | Max absolute run drift ms |
| --- | --- | --- | --- | --- | --- | --- |
| video | 00:18:47 / 00:29:46 | 40.915 / 41.098 | 37.243% / 37.184% | 2.698542 / 3.114346 | -5.693003 | 1.4790 |
| coldfire | 00:35:25 / 00:39:39 | 41.192 / 41.263 | 37.062% / 37.056% | 2.697762 / 2.774908 | -2.077553 | 0.8600 |
| 532 | 00:39:49 / 00:40:17 | 41.266 / 41.273 | 37.077% / 37.296% | 2.941062 / 3.236234 | -0.129196 | 0.8340 |
| 418 | 00:40:22 / 00:44:46 | 41.275 / 41.348 | 37.124% / 37.300% | 2.775365 / 2.920939 | -2.177772 | 1.3610 |
| 510 | 00:48:01 / 00:51:01 | 41.402 / 41.452 | 37.233% / 36.971% | 2.821210 / 2.891261 | -1.455118 | 1.3170 |
| 639 | 00:51:07 / 00:59:21 | 41.454 / 41.591 | 36.989% / 37.231% | 3.089900 / 2.917688 | -4.196028 | 1.3720 |
| 405 | 00:59:27 / 01:03:22 | 41.593 / 41.658 | 37.311% / 37.125% | 2.799463 / 2.916697 | -1.980038 | 1.3390 |
| 546 | 01:03:27 / 01:07:02 | 41.659 / 41.719 | 37.106% / 37.554% | 2.678183 / 2.774145 | -1.796769 | 1.2680 |

Peak RSS is the process working set in MiB, including validation. Demo RSS also includes the largest router phase peak. GPU MiB counts successful explicit vkAllocateMemory bytes during a solve, excluding driver overhead. It is not a residency measurement. The raw records contain the complete hashes. Each arm repeated its payload hash 5/5. Zero reported GPU allocation means no explicit allocation by that workload.

## Calibration and item 532

[Video samples](calibration_video.json) and [other routing samples](item532_spatial_index.json) use ordinary pages. Both demo reports had large_pages.status off and requested false. KiCad stripped each board once, exported the DSN with pcbnew and supplied the project floors. The router used default workers. Process wall time includes startup and writing output. The command-line parser requires two variants, so calibration called the same ab_bench.run_benchmark implementation with one release variant, idle=True, warmup=1 and rounds=5 under its Windows timing guard. Identical raw session hashes and expansions were checked across all five runs. The normalized hash excludes the two filename headers.

| Case | Arm | Range ms | Median ms | Spread | Peak RSS MiB | GPU MiB | Reference | Ratio | Verdict | SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| video | release | [104078.0000..106434.4000] | 105924.1000 | 2.225% | 4416.098 | 0.0000 | – | – | single arm | `355cc5450a1d` |
| widths | release | [83.6552..100.5947] | 96.4521 | 17.563% | 679.223 | 0.0000 | – | – | single arm | `d7d445da19fb` |
| remote | release | [5.0794..5.9704] | 5.7358 | 15.534% | 25.707 | 0.0000 | – | – | single arm | `3b0d51435e98` |
| coldfire | release | [38226.6000..38563.4000] | 38397.6000 | 0.877% | 2576.441 | 0.0000 | – | – | single arm | `17f4e0bcff0e` |

For each demo KiCad imported one of the five identical sessions into the stripped board. Project companions matched by bytes. DRC compared violation identity and multiplicity without refill. Video left 24 connections open. Neither demo dropped a net in verification. The synthetic fixtures come from tests/test_class_tests.cpp with 16 requested threads. The widths fixture uses the 100 µm grid and twelve overrides. Remote retains the distant fixed wire and checks its index after a query. Both verify copper connectivity and clearance. Synthetic timing covers route_board alone. Ordinary pages do not provide the instrumented per-array allocation counts.

| Case | Workers | Routed | Expansions | New DRC | SHA-256 |
| --- | --- | --- | --- | --- | --- |
| video | 17 | 1434/1458 | 1,003,230,893 | 0 | `355cc5450a1dc9926e320e912fff4fad2b31cf2dfa72fc722e4034d4146679cd` |
| widths | 16 | 16/16 | 1,008 | n/a | `d7d445da19fbcbcc5790c31716e41bb79b652673ad66a211866ce385c6cccd71` |
| remote | 1 | 1/1 | 113 | n/a | `3b0d51435e98e4a7c252ab02783212123e9f7cc51beb557124e2dbdd62a68518` |
| coldfire | 20 | 534/534 | 251,654,514 | 0 | `17f4e0bcff0ebc8f937d745b8807561e220ea5644ef366f02c1aaf47ff121390` |

All four hashes and expansion counts match the [previous screen](../2026-12-30_studypc-exclusive-m2-418-510-532-639-405-546/README.md). This is a two-demo route screen. It has no pre-change arm and cannot establish a routing speedup or a verdict for all 29 boards.

## Item 418. Live board search

[Search samples](item418_search_latency.json) cover eight installed demos and 21 KRT boards. Cold time starts at GuiBoardSearch.load on an open snapshot and ends at the first blank page. Key time covers search submission through page publication, with a yielding reader. File opening, UI frame scheduling and rendering are excluded. Each field uses its first longest eligible ASCII prefix up to ten characters, including slash. Fields 0 through 4 are net, reference, value, pin number and footprint suffix. Raw key triples give field, prefix length and milliseconds. Net and reference use field filters, pin uses the pin category. Each page must match search_linear in order and contents, advance the generation, reject the old selection and select the first hit correctly. Reload after pending edits checks revision rejection. Hashes cover field number, hit count and ordered IDs. Per-board key percentiles pool five passes. P95 uses nearest rank.

Across 5,170 edits the longest key response was 1.9749 ms. All ordered results matched. Cold load exceeded 50 ms at least once on coldfire, video, glasgow_revC.

| Board | Cold ms | Median | Spread | Edits | Key ms | Median | Spread | P95 | Peak RSS MiB | SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| ecc83-pp | [4.8314..6.6229] | 6.1083 | 29.329% | 165 | [0.0067..0.0725] | 0.0103 | 638.835% | 0.0458 | 10.75 | `f2ca8fb354d5` |
| interf_u | [16.0365..23.0799] | 17.8033 | 39.562% | 185 | [0.0069..0.2415] | 0.0218 | 1076.147% | 0.2058 | 24.25 | `d48ddac38055` |
| pic_programmer | [14.1009..20.9346] | 18.3580 | 37.225% | 180 | [0.0066..0.3314] | 0.0167 | 1944.910% | 0.1717 | 23.22 | `4fb6d6ffd93a` |
| StickHub | [20.3406..29.0474] | 20.7280 | 42.005% | 185 | [0.0066..0.2083] | 0.0106 | 1902.830% | 0.0953 | 31.84 | `aaf6ae06ae46` |
| multichannel_mixer-unrouted | [29.7087..44.0785] | 32.4288 | 44.312% | 180 | [0.0065..0.3494] | 0.0106 | 3219.718% | 0.1780 | 45.87 | `136b957620a6` |
| complex_hierarchy | [18.1636..24.7657] | 21.6470 | 30.499% | 170 | [0.0066..0.2584] | 0.0112 | 2238.222% | 0.0817 | 26.61 | `219ae1acdf49` |
| coldfire | [59.1569..87.1980] | 79.2520 | 35.382% | 215 | [0.0070..0.9649] | 0.0161 | 5949.689% | 0.5287 | 68.58 | `52c9061dc9a2` |
| video | [136.2477..191.7838] | 168.7820 | 32.904% | 185 | [0.0073..1.7959] | 0.0704 | 2540.625% | 1.2633 | 138.13 | `a2bde53333af` |
| cap_chain | [0.8987..1.3067] | 1.0845 | 37.621% | 140 | [0.0066..0.0656] | 0.0089 | 659.218% | 0.0230 | 7.11 | `807cb5fdcee6` |
| esp_prog | [3.2373..4.2947] | 3.4880 | 30.315% | 170 | [0.0066..0.1241] | 0.0089 | 1320.225% | 0.0592 | 9.99 | `e13ba0237555` |
| fb_t2q_fresh | [10.9406..12.2909] | 11.5804 | 11.660% | 185 | [0.0068..0.3582] | 0.0174 | 2019.540% | 0.2303 | 17.56 | `1027178a9613` |
| fb_t2q_human | [12.0966..15.2844] | 13.8895 | 22.951% | 185 | [0.0069..0.5447] | 0.0237 | 2269.198% | 0.2359 | 20.40 | `b58dfd7b7430` |
| fb_t2q_pairs | [8.9298..12.1948] | 11.8043 | 27.659% | 185 | [0.0068..0.3331] | 0.0192 | 1699.479% | 0.1987 | 17.52 | `1027178a9613` |
| fb_t2q_pairs2 | [9.0315..12.4813] | 11.9614 | 28.841% | 185 | [0.0065..0.3882] | 0.0190 | 2008.947% | 0.1886 | 17.51 | `1027178a9613` |
| flat_hierarchy | [17.8049..21.0193] | 19.4676 | 16.512% | 185 | [0.0066..0.3055] | 0.0173 | 1727.746% | 0.1606 | 25.06 | `30ec56c2ce7c` |
| glasgow_revC | [39.1735..51.4706] | 42.9249 | 28.648% | 210 | [0.0067..0.9416] | 0.0205 | 4571.638% | 0.6229 | 56.11 | `dea539e3fa7c` |
| haasoscope_pro_max_test | [17.6760..23.9668] | 23.9234 | 26.296% | 185 | [0.0068..1.9749] | 0.0208 | 9462.019% | 0.8739 | 26.07 | `d4890d3e68d0` |
| lvds_converter_dualclk | [2.9228..3.8601] | 3.6366 | 25.774% | 175 | [0.0068..0.1404] | 0.0156 | 856.410% | 0.0677 | 9.16 | `334dede15a0e` |
| orangecrab_ext_pll | [24.5893..34.2555] | 28.8321 | 33.526% | 185 | [0.0072..1.4045] | 0.0189 | 7393.122% | 0.2264 | 35.95 | `a0811e7375b9` |
| qfn_csi_underpad_diff | [1.4570..1.8058] | 1.6801 | 20.761% | 165 | [0.0065..0.0652] | 0.0098 | 598.980% | 0.0453 | 7.63 | `e8e50ab869c0` |
| qfn_diffpair_escape | [1.3406..1.5191] | 1.4467 | 12.338% | 155 | [0.0065..0.0594] | 0.0089 | 594.382% | 0.0340 | 7.33 | `a3a56bb2ed25` |
| qfn_interior_pads | [1.0511..1.4163] | 1.1234 | 32.508% | 155 | [0.0048..0.0527] | 0.0091 | 526.374% | 0.0355 | 7.31 | `7b10e54d4960` |
| qfn_underpad_coupling | [1.1822..1.4769] | 1.4031 | 21.003% | 155 | [0.0019..0.0435] | 0.0085 | 489.412% | 0.0305 | 7.32 | `9945335cfd17` |
| rp2350_fpga_eensy_prePlane | [14.1599..19.3923] | 18.3292 | 28.547% | 180 | [0.0071..0.6250] | 0.0335 | 1847.235% | 0.2618 | 23.40 | `0acd005df683` |
| sonde_u | [7.3702..9.9281] | 8.5808 | 29.810% | 165 | [0.0067..0.1187] | 0.0159 | 704.403% | 0.0748 | 14.25 | `b204bc4ee1c8` |
| splitflap_driver | [8.4221..10.6866] | 10.5825 | 21.399% | 175 | [0.0073..0.3345] | 0.0152 | 2152.632% | 0.2470 | 16.61 | `83ce0b573a2f` |
| tigard | [13.3930..18.0921] | 16.0777 | 29.227% | 190 | [0.0067..0.5370] | 0.0123 | 4311.382% | 0.3237 | 22.60 | `b2140b835abf` |
| ulx3s | [35.8596..40.1523] | 39.4248 | 10.888% | 200 | [0.0068..0.4752] | 0.0100 | 4684.000% | 0.1993 | 42.48 | `d37d90b785a8` |
| watchy | [12.1408..13.0920] | 12.5648 | 7.570% | 175 | [0.0069..0.4110] | 0.0196 | 2061.735% | 0.1662 | 17.95 | `d1def49625b9` |

## Item 510. Placement and pose scoring

[Placement samples](item510_placement.json) follow tests/test_legalize_runs.cpp, with seed 51000 plus part count and a 1,000 µm grid. The first pair compares default and fast legalization for a single start including the input copy and weighted HPWL calculation. The second pair compares four identical fast starts serially and concurrently. The third includes analytical global placement before fast legalization and scoring on each start. Each individual start is serial. The four-start comparison measures batch throughput including task launch and collection. Legality is checked after timing. Each batch must agree internally before hashing the ordered binary64 x, y, angle, integer side and final weighted HPWL of one start.

| Case | Arm | Range ms | Median ms | Spread | Peak RSS MiB | GPU MiB | Reference | Ratio | Verdict | SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 150_legal | baseline | [42.2652..48.2526] | 46.9034 | 12.765% | 6.906 | 0.0000 | – | – | reference | `7bf2b3fe06b8` |
| 150_legal | fast | [16.9661..21.2330] | 17.8226 | 23.941% | 7.141 | 0.0000 | baseline | 2.6317× | faster | `7bf2b3fe06b8` |
| 150_starts | serial4 | [62.7052..83.0993] | 78.0294 | 26.136% | 7.652 | 0.0000 | – | – | reference | `7bf2b3fe06b8` |
| 150_starts | parallel4 | [20.3325..21.9116] | 20.9569 | 7.535% | 11.254 | 0.0000 | serial4 | 3.7233× | faster | `7bf2b3fe06b8` |
| 150_global | global_serial4 | [106.0781..144.8339] | 134.0300 | 28.916% | 7.859 | 0.0000 | – | – | reference | `6de1908ed7ca` |
| 150_global | global_parallel4 | [33.9548..37.5122] | 35.5263 | 10.013% | 12.637 | 0.0000 | global_serial4 | 3.7727× | faster | `6de1908ed7ca` |
| 300_legal | baseline | [162.1942..205.2010] | 201.7644 | 21.315% | 7.789 | 0.0000 | – | – | reference | `5f1519c0ce1c` |
| 300_legal | fast | [44.9371..58.5080] | 55.3310 | 24.527% | 8.188 | 0.0000 | baseline | 3.6465× | faster | `5f1519c0ce1c` |
| 300_starts | serial4 | [173.2838..216.6563] | 213.7882 | 20.288% | 9.055 | 0.0000 | – | – | reference | `5f1519c0ce1c` |
| 300_starts | parallel4 | [55.7998..59.7436] | 58.1780 | 6.779% | 14.738 | 0.0000 | serial4 | 3.6747× | faster | `5f1519c0ce1c` |
| 300_global | global_serial4 | [276.7254..344.1317] | 336.4302 | 20.036% | 9.504 | 0.0000 | – | – | reference | `d033f293980d` |
| 300_global | global_parallel4 | [84.5885..90.7808] | 90.0761 | 6.875% | 16.508 | 0.0000 | global_serial4 | 3.7350× | faster | `d033f293980d` |
| 600_legal | baseline | [837.8884..893.8117] | 890.5701 | 6.279% | 9.367 | 0.0000 | – | – | reference | `823f691a924a` |
| 600_legal | fast | [170.0258..187.7749] | 179.0934 | 9.911% | 10.324 | 0.0000 | baseline | 4.9727× | faster | `823f691a924a` |
| 600_starts | serial4 | [672.3089..737.9360] | 717.1862 | 9.151% | 11.914 | 0.0000 | – | – | reference | `823f691a924a` |
| 600_starts | parallel4 | [180.1508..192.8675] | 184.2516 | 6.902% | 21.910 | 0.0000 | serial4 | 3.8924× | faster | `823f691a924a` |
| 600_global | global_serial4 | [782.6997..958.0996] | 870.4688 | 20.150% | 12.602 | 0.0000 | – | – | reference | `71360db9ae99` |
| 600_global | global_parallel4 | [220.4534..238.9561] | 227.2668 | 8.141% | 24.453 | 0.0000 | global_serial4 | 3.8302× | faster | `71360db9ae99` |

All measured starts were legal. Ordered poses and scores matched bit for bit within each pair.

## Item 639. Prepared native SPICE

[Sweep samples](item639_spice_arena.json) compare fresh simulate_spice text at every point (0) with one PreparedSpice construction plus 100 runs at 1, 4 and 16 requested stamping workers. Times include preparation and collecting samples in memory. Each prepared arm required one preparation, one plan, 100 solves and no fallback. Hashes cover every axis and both complex probe traces in trial order.

The shunt-grid fixtures follow tests/test_spice_sim.cpp. N − 2 resistors of 1 kΩ return nodes modulo 2,000 to ground. A 1 A source drives n0 and Rfeed between n0 and n1 steps from 1 to 100 Ω. DC sweeps 0 to 1 A in 0.5 A steps. AC uses a unit source and three linear frequencies from 1 Hz to 1 kHz. Transients use a 1 s step ending at 2.5 s. The RC fixture alternates 1 kΩ shunts and 1 mF capacitors. The PEX-style variant connects alternating capacitors to the preceding node where available. These are synthetic linear decks. The 100,000-element case uses the original PDN transient source.

| Case | Arm | Range ms | Median ms | Spread | Peak RSS MiB | GPU MiB | Reference | Ratio | Verdict | SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 32_dc | 0 | [6.6829..10.6564] | 10.4219 | 38.126% | 6.301 | 0.0000 | – | – | reference | `7144466e5155` |
| 32_dc | 1 | [5.9436..7.4494] | 6.8603 | 21.949% | 6.312 | 0.0000 | 0 | 1.5192× | not resolved | `7144466e5155` |
| 32_dc | 4 | [7.2868..9.7165] | 7.8785 | 30.840% | 6.488 | 0.0000 | 0 | 1.3228× | not resolved | `7144466e5155` |
| 32_dc | 16 | [8.8309..12.3314] | 10.5231 | 33.265% | 6.762 | 0.0000 | 0 | 0.9904× | not resolved | `7144466e5155` |
| 32_ac | 0 | [10.4647..13.7030] | 10.9275 | 29.634% | 6.371 | 0.0000 | – | – | reference | `561b4b7fdc8e` |
| 32_ac | 1 | [6.8105..10.3556] | 6.8765 | 51.554% | 6.297 | 0.0000 | 0 | 1.5891× | faster | `561b4b7fdc8e` |
| 32_ac | 4 | [12.3557..16.8062] | 12.9194 | 34.448% | 6.488 | 0.0000 | 0 | 0.8458× | not resolved | `561b4b7fdc8e` |
| 32_ac | 16 | [19.4538..22.8835] | 20.9954 | 16.335% | 6.738 | 0.0000 | 0 | 0.5205× | slower | `561b4b7fdc8e` |
| 32_tran | 0 | [11.3282..17.5935] | 17.5161 | 35.769% | 6.367 | 0.0000 | – | – | reference | `63beba1ab609` |
| 32_tran | 1 | [7.4895..11.9042] | 11.3406 | 38.928% | 6.309 | 0.0000 | 0 | 1.5445× | not resolved | `63beba1ab609` |
| 32_tran | 4 | [13.6403..14.9997] | 13.8517 | 9.814% | 6.520 | 0.0000 | 0 | 1.2645× | not resolved | `63beba1ab609` |
| 32_tran | 16 | [19.5083..21.4090] | 20.3212 | 9.353% | 6.750 | 0.0000 | 0 | 0.8620× | slower | `63beba1ab609` |
| 1200_dc | 0 | [136.0515..170.7452] | 160.4425 | 21.624% | 7.812 | 0.0000 | – | – | reference | `7144466e5155` |
| 1200_dc | 1 | [34.0468..36.4903] | 35.0790 | 6.966% | 7.605 | 0.0000 | 0 | 4.5737× | faster | `7144466e5155` |
| 1200_dc | 4 | [35.5513..43.5349] | 40.3293 | 19.796% | 7.812 | 0.0000 | 0 | 3.9783× | faster | `7144466e5155` |
| 1200_dc | 16 | [40.4050..46.4189] | 43.2278 | 13.912% | 8.062 | 0.0000 | 0 | 3.7116× | faster | `7144466e5155` |
| 1200_ac | 0 | [180.8152..237.4597] | 222.2818 | 25.483% | 8.172 | 0.0000 | – | – | reference | `561b4b7fdc8e` |
| 1200_ac | 1 | [46.8815..59.6772] | 54.5817 | 23.443% | 7.645 | 0.0000 | 0 | 4.0725× | faster | `561b4b7fdc8e` |
| 1200_ac | 4 | [52.0156..57.9628] | 55.9751 | 10.625% | 7.820 | 0.0000 | 0 | 3.9711× | faster | `561b4b7fdc8e` |
| 1200_ac | 16 | [56.2214..68.0179] | 61.0478 | 19.323% | 8.109 | 0.0000 | 0 | 3.6411× | faster | `561b4b7fdc8e` |
| 1200_tran | 0 | [174.1044..220.7468] | 208.6870 | 22.350% | 8.148 | 0.0000 | – | – | reference | `63beba1ab609` |
| 1200_tran | 1 | [38.2261..45.8408] | 43.4985 | 17.506% | 7.602 | 0.0000 | 0 | 4.7976× | faster | `63beba1ab609` |
| 1200_tran | 4 | [47.6687..52.9911] | 49.7693 | 10.694% | 7.781 | 0.0000 | 0 | 4.1931× | faster | `63beba1ab609` |
| 1200_tran | 16 | [49.9043..56.8149] | 55.2948 | 12.498% | 8.098 | 0.0000 | 0 | 3.7741× | faster | `63beba1ab609` |
| 10000_dc | 0 | [784.1261..831.4595] | 821.2689 | 5.763% | 15.480 | 0.0000 | – | – | reference | `0272647f4510` |
| 10000_dc | 1 | [105.5068..134.0187] | 121.5150 | 23.464% | 12.980 | 0.0000 | 0 | 6.7586× | faster | `0272647f4510` |
| 10000_dc | 4 | [119.5204..132.6852] | 122.1825 | 10.775% | 13.633 | 0.0000 | 0 | 6.7217× | faster | `0272647f4510` |
| 10000_dc | 16 | [116.8412..134.6523] | 129.4978 | 13.754% | 13.293 | 0.0000 | 0 | 6.3420× | faster | `0272647f4510` |
| 10000_ac | 0 | [864.2534..1013.9866] | 967.3371 | 15.479% | 15.336 | 0.0000 | – | – | reference | `5577b7eb2266` |
| 10000_ac | 1 | [147.5216..167.1532] | 157.4026 | 12.472% | 12.969 | 0.0000 | 0 | 6.1456× | faster | `5577b7eb2266` |
| 10000_ac | 4 | [138.8527..163.2707] | 151.3005 | 16.139% | 13.535 | 0.0000 | 0 | 6.3935× | faster | `5577b7eb2266` |
| 10000_ac | 16 | [151.3993..160.3790] | 152.7054 | 5.880% | 13.328 | 0.0000 | 0 | 6.3347× | faster | `5577b7eb2266` |
| 10000_tran | 0 | [917.2514..1028.7124] | 972.5495 | 11.461% | 15.066 | 0.0000 | – | – | reference | `ca4df9e4f920` |
| 10000_tran | 1 | [139.0032..157.6716] | 148.8495 | 12.542% | 12.969 | 0.0000 | 0 | 6.5338× | faster | `ca4df9e4f920` |
| 10000_tran | 4 | [134.0716..148.6543] | 138.5306 | 10.527% | 12.992 | 0.0000 | 0 | 7.0205× | faster | `ca4df9e4f920` |
| 10000_tran | 16 | [129.6293..153.5279] | 135.4885 | 17.639% | 13.441 | 0.0000 | 0 | 7.1781× | faster | `ca4df9e4f920` |
| 10000_rc | 0 | [1000.2787..1060.4095] | 1014.5557 | 5.927% | 15.660 | 0.0000 | – | – | reference | `3f8abdc5712c` |
| 10000_rc | 1 | [173.2866..218.5787] | 214.0056 | 21.164% | 12.977 | 0.0000 | 0 | 4.7408× | faster | `3f8abdc5712c` |
| 10000_rc | 4 | [186.6095..219.4685] | 214.8177 | 15.296% | 13.184 | 0.0000 | 0 | 4.7229× | faster | `3f8abdc5712c` |
| 10000_rc | 16 | [205.5899..219.4740] | 208.2694 | 6.666% | 13.340 | 0.0000 | 0 | 4.8714× | faster | `3f8abdc5712c` |
| 10000_pex | 0 | [1072.8687..1133.5491] | 1108.3581 | 5.475% | 15.285 | 0.0000 | – | – | reference | `43a34033683a` |
| 10000_pex | 1 | [230.0850..296.2496] | 284.5193 | 23.255% | 13.172 | 0.0000 | 0 | 3.8955× | faster | `43a34033683a` |
| 10000_pex | 4 | [260.0562..271.2224] | 265.6124 | 4.204% | 13.355 | 0.0000 | 0 | 4.1728× | faster | `43a34033683a` |
| 10000_pex | 16 | [259.6851..278.3257] | 268.5813 | 6.940% | 13.574 | 0.0000 | 0 | 4.1267× | faster | `43a34033683a` |
| 100000_tran | 0 | [7853.2917..8260.2901] | 8045.8785 | 5.058% | 68.516 | 0.0000 | – | – | reference | `c73aec7a526e` |
| 100000_tran | 1 | [813.8710..912.5226] | 886.6308 | 11.127% | 65.719 | 0.0000 | 0 | 9.0747× | faster | `c73aec7a526e` |
| 100000_tran | 4 | [767.4754..805.9286] | 788.6197 | 4.876% | 65.703 | 0.0000 | 0 | 10.2025× | faster | `c73aec7a526e` |
| 100000_tran | 16 | [743.2862..775.4897] | 764.7840 | 4.211% | 65.738 | 0.0000 | 0 | 10.5205× | faster | `c73aec7a526e` |

All four arms matched bit for bit for each deck. At 100,000 elements the largest arena was 52354748 bytes and the largest stamp plan used 5180560 bytes.

## Item 405. Linear PEX transients

[Voltage samples](item405_spice_vulkan.json) use the ladder in tests/test_spice_gpu.cpp. Labels give node count and steps. Each node has a 1 kΩ and 1 pF return. Adjacent nodes share 800 Ω and 0.25 pF. The 1 ps drive repeats 0.5, 1, 1, 0, 0 mA. Each SHA-256 covers both binary64 probe traces after time zero. Errors compare every sample at nodes 1 and 2 against fresh native sparse LU.

Legacy calls simulate_spice. The 1 and 16 arms construct PreparedSpice and run once. Worker counts apply to stamping, not the sparse LU factorization. Vulkan calls simulate_pex_transient on the equivalent PexResult, forcing direct substitution with PCG disabled, one factorization and a direct solve per step. The timer includes device setup, replay and validation. Deck and PEX fixture generation are outside timing. The public APIs do different preparation work. These are end-to-end comparisons. No ngspice KLU comparison was made.

| Case | Arm | Range ms | Median ms | Spread | Peak RSS MiB | GPU MiB | Reference | Ratio | Verdict | SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 5000_4 | legacy | [22.6164..29.7690] | 26.4492 | 27.043% | 23.516 | 0.0000 | – | – | reference | `c5ba8201b657` |
| 5000_4 | 1 | [27.2638..30.4765] | 28.3094 | 11.349% | 24.352 | 0.0000 | legacy | 0.9343× | not resolved | `c5ba8201b657` |
| 5000_4 | 16 | [25.3303..30.8268] | 29.6586 | 18.533% | 24.766 | 0.0000 | legacy | 0.8918× | not resolved | `c5ba8201b657` |
| 5000_4 | Vulkan | [150.9161..157.6553] | 152.6097 | 4.416% | 69.777 | 1.9429 | legacy | 0.1733× | slower | `84effd7b8c03` |
| 5000_4 | Vulkan | [150.9161..157.6553] | 152.6097 | 4.416% | 69.777 | 1.9429 | 1 | 0.1855× | slower | `84effd7b8c03` |
| 5000_4 | Vulkan | [150.9161..157.6553] | 152.6097 | 4.416% | 69.777 | 1.9429 | 16 | 0.1943× | slower | `84effd7b8c03` |
| 14000_4 | legacy | [63.3014..78.4144] | 72.9780 | 20.709% | 51.367 | 0.0000 | – | – | reference | `c5ba8201b657` |
| 14000_4 | 1 | [77.4358..87.6112] | 81.2682 | 12.521% | 54.551 | 0.0000 | legacy | 0.8980× | not resolved | `c5ba8201b657` |
| 14000_4 | 16 | [69.8523..85.6443] | 79.4215 | 19.884% | 54.840 | 0.0000 | legacy | 0.9189× | not resolved | `c5ba8201b657` |
| 14000_4 | Vulkan | [179.7431..209.8320] | 196.3701 | 15.323% | 77.145 | 5.4444 | legacy | 0.3716× | slower | `84effd7b8c03` |
| 14000_4 | Vulkan | [179.7431..209.8320] | 196.3701 | 15.323% | 77.145 | 5.4444 | 1 | 0.4139× | slower | `84effd7b8c03` |
| 14000_4 | Vulkan | [179.7431..209.8320] | 196.3701 | 15.323% | 77.145 | 5.4444 | 16 | 0.4044× | slower | `84effd7b8c03` |
| 35000_4 | legacy | [170.4671..215.3254] | 212.5320 | 21.107% | 127.469 | 0.0000 | – | – | reference | `c5ba8201b657` |
| 35000_4 | 1 | [208.4446..233.8229] | 222.8768 | 11.387% | 135.406 | 0.0000 | legacy | 0.9536× | not resolved | `c5ba8201b657` |
| 35000_4 | 16 | [210.9384..233.3268] | 219.6383 | 10.193% | 135.742 | 0.0000 | legacy | 0.9676× | not resolved | `c5ba8201b657` |
| 35000_4 | Vulkan | [290.6079..340.7212] | 306.4197 | 16.354% | 93.039 | 13.6152 | legacy | 0.6936× | slower | `84effd7b8c03` |
| 35000_4 | Vulkan | [290.6079..340.7212] | 306.4197 | 16.354% | 93.039 | 13.6152 | 1 | 0.7274× | slower | `84effd7b8c03` |
| 35000_4 | Vulkan | [290.6079..340.7212] | 306.4197 | 16.354% | 93.039 | 13.6152 | 16 | 0.7168× | slower | `84effd7b8c03` |
| 35000_40 | legacy | [242.8244..268.9573] | 253.8064 | 10.296% | 127.746 | 0.0000 | – | – | reference | `edd038a0fe84` |
| 35000_40 | 1 | [253.8704..282.3273] | 280.5188 | 10.144% | 135.773 | 0.0000 | legacy | 0.9048× | not resolved | `edd038a0fe84` |
| 35000_40 | 16 | [227.6666..272.2920] | 258.3600 | 17.273% | 135.742 | 0.0000 | legacy | 0.9824× | not resolved | `edd038a0fe84` |
| 35000_40 | Vulkan | [667.3647..679.6881] | 676.5520 | 1.822% | 93.117 | 13.6152 | legacy | 0.3751× | slower | `e567a9cf6d76` |
| 35000_40 | Vulkan | [667.3647..679.6881] | 676.5520 | 1.822% | 93.117 | 13.6152 | 1 | 0.4146× | slower | `e567a9cf6d76` |
| 35000_40 | Vulkan | [667.3647..679.6881] | 676.5520 | 1.822% | 93.117 | 13.6152 | 16 | 0.3819× | slower | `e567a9cf6d76` |
| 100000_100 | legacy | [1155.0205..1216.7840] | 1172.4901 | 5.268% | 328.777 | 0.0000 | – | – | reference | `fd196c6d60dd` |
| 100000_100 | 1 | [1244.5299..1364.5067] | 1303.5231 | 9.204% | 353.148 | 0.0000 | legacy | 0.8995× | slower | `fd196c6d60dd` |
| 100000_100 | 16 | [931.6480..1020.8773] | 948.3692 | 9.409% | 353.520 | 0.0000 | legacy | 1.2363× | faster | `fd196c6d60dd` |
| 100000_100 | Vulkan | [3429.4749..3762.6137] | 3549.1656 | 9.386% | 143.250 | 38.9063 | legacy | 0.3304× | slower | `66b258e45b67` |
| 100000_100 | Vulkan | [3429.4749..3762.6137] | 3549.1656 | 9.386% | 143.250 | 38.9063 | 1 | 0.3673× | slower | `66b258e45b67` |
| 100000_100 | Vulkan | [3429.4749..3762.6137] | 3549.1656 | 9.386% | 143.250 | 38.9063 | 16 | 0.2672× | slower | `66b258e45b67` |

| Nodes_steps | Max Vulkan error V | CPU hashes match |
| --- | --- | --- |
| 5000_4 | 4.3368086899420177e-19 | yes |
| 14000_4 | 4.3368086899420177e-19 | yes |
| 35000_4 | 4.3368086899420177e-19 | yes |
| 35000_40 | 1.0408340855860843e-17 | yes |
| 100000_100 | 6.591949208711867e-17 | yes |

All measured errors were below 1e-12 V. No Vulkan arm reached a 2× ratio against the CPU.

## Item 546. Binary64 FDTD

[Field samples](item546_fdtd_rx9070xt.json) use the graded 9 × 5 × 9 coupon, 25 × 13 × 9 dense copper fixture and 128 × 128 × 64 extension of tests/test_fdtd_accel.cpp. Each runs 16 seeded steps with CPML depths 2, 1, 2. CPU runs use one worker. The three backends use compact coefficients and combined CPML. Positive vector quad counts verify the AVX2 arm. The timer wraps run_fdtd, including setup and device transfers. The six final field components at every node and all probe traces form the hash. Each field result is compared with solve_fdtd_cpu outside timing.

Only the separate 25 × 2 × 2 line has an S11 observable. Its 800 steps use a 100 Ω load and 64, 80 and 96 GHz. The timer wraps run_fdtd_port. Three valid complex bins must pass compare_fdtd. The hash covers their real and imaginary parts. Different hashes across backends can indicate roundoff even when the 0.001 complex tolerance passes.

| Case | Arm | Range ms | Median ms | Spread | Peak RSS MiB | GPU MiB | Reference | Ratio | Verdict | SHA-256 prefix |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| coupon | scalar | [0.2679..0.4248] | 0.4073 | 38.522% | 5.945 | 0.0000 | – | – | reference | `df0ab875ed0b` |
| coupon | AVX2 | [0.2446..0.3931] | 0.3514 | 42.260% | 5.945 | 0.0000 | scalar | 1.1591× | not resolved | `df0ab875ed0b` |
| coupon | Vulkan | [129.4856..141.3973] | 136.0559 | 8.755% | 66.145 | 0.0791 | scalar | 0.0030× | slower | `df0ab875ed0b` |
| dense | scalar | [2.0698..2.9846] | 2.7369 | 33.425% | 6.258 | 0.0000 | – | – | reference | `c1e92f38ace3` |
| dense | AVX2 | [1.3420..2.1736] | 1.9395 | 42.877% | 6.359 | 0.0000 | scalar | 1.4111× | not resolved | `c1e92f38ace3` |
| dense | Vulkan | [163.3786..171.3767] | 163.8379 | 4.882% | 66.160 | 0.3781 | scalar | 0.0167× | slower | `c1e92f38ace3` |
| large | scalar | [1015.5939..1049.8735] | 1030.1898 | 3.328% | 128.562 | 0.0000 | – | – | reference | `ee8a98e88e67` |
| large | AVX2 | [585.1519..709.3177] | 693.5876 | 17.902% | 137.664 | 0.0000 | scalar | 1.4853× | faster | `ee8a98e88e67` |
| large | Vulkan | [12362.9308..12515.3886] | 12426.2127 | 1.227% | 211.922 | 67.9992 | scalar | 0.0829× | slower | `ee8a98e88e67` |
| port | scalar | [1.9326..2.9249] | 2.7509 | 36.072% | 6.008 | 0.0000 | – | – | reference | `065100f588f9` |
| port | AVX2 | [1.6879..2.4115] | 2.2512 | 32.143% | 5.988 | 0.0000 | scalar | 1.2220× | not resolved | `a31509856cb0` |
| port | Vulkan | [274.7966..279.7655] | 276.6702 | 1.796% | 65.906 | 0.0110 | scalar | 0.0099× | slower | `a31509856cb0` |

| Arm | Max field error | Max complex S11 error | Max magnitude error |
| --- | --- | --- | --- |
| scalar | 0 | 0 | 0 |
| AVX2 | 0 | 1.1039590841044538e-15 | 1.0269562977782698e-15 |
| Vulkan | 0 | 1.1039590841044538e-15 | 1.0269562977782698e-15 |

The field bytes and probe traces matched scalar. The AVX2 and Vulkan port hashes matched each other. Their complex values differed slightly from scalar.

## Reproduction

Use a clean checkout at the source commit above, an empty external build directory, the installed KiCad demos and Vulkan SDK. The existing overnight build is frozen for later slots. For a separate reproduction, substitute an unused directory for BLD and keep the same compiler and flags. Run from the checkout root in a hidden Windows command prompt. Save each source block below as named in BLD, with LF endings. Run the build commands first and wait until every compiler, linker, build tool and competing router has exited. The probe build script changes directory, so call it in a separate command process. Do not start the next block if calibration fails or a competing workload appears.

```bat
@echo off
set "BLD=<external-build-dir>"
call "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 || exit /b 1
cmake -S . -B %BLD% -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_TESTS=OFF -DKR_BUILD_GUI=ON -DKR_SPICE_VULKAN=ON -DKR_FDTD_VULKAN=ON -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl || exit /b 1
cmake --build %BLD% --target hyperroute hyperroute-gui kr_core -j 24
cmd /c "%BLD%/compile.cmd"
if errorlevel 1 exit /b 1
set "PATH=C:/Program Files/KiCad/10.0/bin;%PATH%"
"C:/Program Files/KiCad/10.0/bin/python.exe" -B "%BLD%/kicad.py" prepare
python -B -u "%BLD%/timing.py" video coldfire
if errorlevel 1 exit /b 1
python -B -u "%BLD%/suite.py" 532 418 510 639 405 546
```

The controller writes per-block .before, .after, .monitor and .runs files to BLD. Each .runs file omits warm-ups. The report uses the median of five, spread (maximum minus minimum) divided by median and the largest measured working set. Compare every session and expansion count with the reference table above. Confirm clean DRC and check controls before accepting any timing.

<details>
<summary>compile.cmd</summary>

```bat
@echo off
call "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\Tools\VsDevCmd.bat" -arch=x64 -host_arch=x64 || exit /b 1
set "src=%CD%"
cd /d "%~dp0"
set CL=/nologo /std:c++20 /O2 /Ob2 /EHsc /MD /utf-8 /DNDEBUG /I"%src%\include" /I"%src%\src" /I"%src%\tests" /Igenerated /I"%VULKAN_SDK%\Include" /DKR_FDTD_VULKAN=1 /DKR_SPICE_VULKAN /bigobj
cl /c /arch:AVX2 /fp:strict "%src%\src\fdtd_accel.cpp" /Fofield.obj || exit /b 1
cl probe.cpp field.obj CMakeFiles\hyperroute-gui.dir\src\gui_board_search.cpp.obj kr_core.lib kr_worker_io.lib "%VULKAN_SDK%\Lib\vulkan-1.lib" ws2_32.lib shell32.lib advapi32.lib userenv.lib setupapi.lib cfgmgr32.lib wintrust.lib crypt32.lib winhttp.lib ole32.lib psapi.lib bcrypt.lib /Feprobe.exe
```

</details>

<details>
<summary>probe.cpp</summary>

```cpp
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "kr/fdtd_accel.hpp"
#include "kr/legalize_runs.hpp"
#include "kr/pex_extract.hpp"
#include "kr/spice_gpu.hpp"
#include "kr/spice_sim.hpp"
#include "gui_board_search.hpp"
#include "fixtures.hpp"
#include "kr/dsn_reader.hpp"
#include "kr/router.hpp"
#include "kr/ses_writer.hpp"
#include "route_checks.hpp"
#include "router_internal.hpp"
#include <chrono>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <vulkan/vulkan.h>
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#undef far
using namespace kr;
using namespace std;
using krtest::BoardSpec;
using krtest::make_dsn;
#define REQUIRE(x) if(!(x))throw runtime_error(#x)
#define CHECK(x) REQUIRE(x)
uint64_t gpuBytes=0;
extern "C" VKAPI_ATTR VkResult VKAPI_CALL vkAllocateMemory(VkDevice d,const VkMemoryAllocateInfo* a,const VkAllocationCallbacks* c,VkDeviceMemory* m){
    auto f=(PFN_vkAllocateMemory)vkGetDeviceProcAddr(d,"vkAllocateMemory");
    auto result=f(d,a,c,m);
    if(result==VK_SUCCESS) gpuBytes+=a->allocationSize;
    return result;
}
using Timer=chrono::steady_clock;
auto start=Timer::now();
void begin_time(){start=Timer::now();}
double ms(){return chrono::duration<double,milli>(Timer::now()-start).count();}
ofstream payload;
template<class T> void put(const T& v){payload.write((const char*)&v,sizeof(v));}
void metric(string key,auto v){cout<<key<<" "<<v<<"\n";}
// Deterministic SplitMix64 PRNG for seeded synthetic boards (never std::uniform_real_distribution).
struct TestRng {
    std::uint64_t state = 0;

    explicit TestRng(std::uint64_t seed) : state(seed) {}

    std::uint64_t next_u64() {
        std::uint64_t z = (state += 0x9e3779b97f4a7c15ULL);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ULL;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebULL;
        return z ^ (z >> 31);
    }

    double next_unit() {
        return static_cast<double>(next_u64() >> 11) * (1.0 / 9007199254740992.0);
    }

    double range(double lo, double hi) { return lo + (hi - lo) * next_unit(); }

    int range_int(int lo, int hi) {
        return lo + static_cast<int>(next_u64() % static_cast<std::uint64_t>(hi - lo + 1));
    }
};

PlacerPart make_part(const std::string& ref, double w_um, double h_um, Vec2 pos_um,
                     bool locked = false, const std::string& net1 = "",
                     const std::string& net2 = "", bool through_hole = false) {
    PlacerPart p;
    p.ref = ref;
    p.uuid = "uuid-" + ref;
    p.local_courtyard_um = {-0.5 * w_um, -0.5 * h_um, 0.5 * w_um, 0.5 * h_um};
    p.pos_um = pos_um;
    p.angle_deg = 0.0;
    p.side = PlacerSide::Front;
    p.locked = locked;
    p.allow_side_flip = true;

    PlacerPin pin1;
    pin1.name = "1";
    pin1.net_name = net1;
    pin1.local_pos_um = {-0.25 * w_um, 0.0};
    pin1.pad_radius_um = std::min(150.0, 0.15 * std::min(w_um, h_um));
    pin1.through_hole = through_hole;
    p.pins.push_back(pin1);

    PlacerPin pin2;
    pin2.name = "2";
    pin2.net_name = net2;
    pin2.local_pos_um = {0.25 * w_um, 0.0};
    pin2.pad_radius_um = std::min(150.0, 0.15 * std::min(w_um, h_um));
    pin2.through_hole = through_hole;
    p.pins.push_back(pin2);
    return p;
}

PlacerBoard make_rect_board(const std::string& name, double w_um, double h_um) {
    PlacerBoard b;
    b.name = name;
    b.outline_um = {{0.0, 0.0}, {w_um, 0.0}, {w_um, h_um}, {0.0, h_um}};
    return b;
}
// Build a synthetic dense board with `part_count` parts (fixed + movable), obstacles, cutouts,
// keepouts, and nets sized cleanly for 150, 300, or 600 parts.
PlacerBoard make_synthetic_dense_board(int part_count, std::uint64_t seed) {
    TestRng rng(seed);
    const int cols = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(part_count))));
    const int rows = (part_count + cols - 1) / cols;
    const double pitch_um = 4000.0;
    const double board_w = (cols + 4) * pitch_um;
    const double board_h = (rows + 4) * pitch_um;
    PlacerBoard board = make_rect_board("dense_" + std::to_string(part_count), board_w, board_h);

    // Add one interior cutout and one board keepout near the center.
    const double cx = 0.5 * board_w;
    const double cy = 0.5 * board_h;
    board.cutouts_um.push_back({{cx - 1800.0, cy - 1200.0},
                                {cx + 1800.0, cy - 1200.0},
                                {cx + 1800.0, cy + 1200.0},
                                {cx - 1800.0, cy + 1200.0}});
    board.keepouts.push_back(PlacerKeepout::from_box(
        "KO_CENTER", {cx + 3500.0, cy - 1500.0, cx + 6500.0, cy + 1500.0},
        PlacerKeepoutKind::FootprintForbid, PlacerSidePreference::Front));

    const int fixed_count = std::max(4, part_count / 15);
    const int net_count = std::max(8, part_count / 3);
    for (int ni = 0; ni < net_count; ++ni) {
        board.nets.push_back({"N" + std::to_string(ni), 1.0 + 0.25 * (ni % 4), 0.0});
    }

    // Place fixed parts safely away from the center cutout/keepout.
    for (int i = 0; i < fixed_count; ++i) {
        const double fx = 3000.0 + static_cast<double>(i % cols) * pitch_um;
        const double fy = (i / cols == 0) ? 2500.0 : (board_h - 2500.0);
        const std::string n1 = "N" + std::to_string(i % net_count);
        const std::string n2 = "N" + std::to_string((i + 1) % net_count);
        board.parts.push_back(
            make_part("FIX" + std::to_string(i), 2200.0, 1600.0, {fx, fy}, true, n1, n2));
    }

    // Add movable parts with clustered targets (forcing real overlap resolution and covered runs).
    for (int i = fixed_count; i < part_count; ++i) {
        const int idx = i - fixed_count;
        const double w = (idx % 7 == 0) ? 2400.0 : ((idx % 3 == 0) ? 1800.0 : 1400.0);
        const double h = (idx % 5 == 0) ? 1600.0 : 1200.0;
        // Cluster targets near the middle band of the board to stress run pruning.
        const double tx = rng.range(0.18 * board_w, 0.82 * board_w);
        const double ty = rng.range(0.18 * board_h, 0.82 * board_h);
        const std::string n1 = "N" + std::to_string(idx % net_count);
        const std::string n2 = "N" + std::to_string((idx * 3 + 1) % net_count);
        PlacerPart p = make_part("U" + std::to_string(i), w, h, {tx, ty}, false, n1, n2);
        p.allowed_rotations_deg = {0, 90};
        board.parts.push_back(std::move(p));
    }
    return board;
}
struct Legalization {
    PlacerBoard board;
    PlacementPairCounts counts;
    std::vector<std::string> unplaced;
    std::string error;
    int relocated = 0;
    bool ok = false;
    double score = 0.0;
};

Legalization run_legalizer(const PlacerBoard& input, const PlacerOptions& options) {
    Legalization result;
    result.board = input;
    result.ok = legalize_placement(result.board, {}, options, input, &result.unplaced,
                                   &result.relocated, &result.error, &result.counts);
    result.score = compute_weighted_hpwl(result.board);
    return result;
}
void place(int n,string mode){
    auto b=make_synthetic_dense_board(n,51000+n);
    PlacerOptions o; o.placement_grid_um=1000; o.fast_legalize=mode!="baseline";
    const bool global=mode.starts_with("global");
    const bool batch=global||mode=="serial4"||mode=="parallel4";
    auto one=[&]{
        if(!global)return run_legalizer(b,o);
        auto staged=b;string why;
        if(!run_global_placement(staged,{},o,nullptr,&why))throw runtime_error(why);
        return run_legalizer(staged,o);
    };
    vector<Legalization> results;
    begin_time();
    if(mode=="parallel4"||mode=="global_parallel4"){
        vector<future<Legalization>> fs;
        for(int i=0;i<4;i++)fs.push_back(async(launch::async,one));
        for(auto& f:fs)results.push_back(f.get());
    }else for(int i=0;i<(batch?4:1);i++)results.push_back(one());
    metric("ms",ms());
    for(const auto& r:results){
        REQUIRE(r.ok && verify_placement_legality(r.board,{},o,&b).ok);
        for(auto& p:r.board.parts){put(p.pos_um.x);put(p.pos_um.y);put(p.angle_deg);put(int(p.side));}
        put(r.score);
    }
    metric("hpwl",results[0].score);metric("pairs",results[0].counts.legalizer);
    metric("pruned",results[0].counts.sites_pruned);
}
RouterOptions opts() {
    RouterOptions o;
    o.edge_clearance_um = 300;
    return o;
}

std::string session(const Board& b, const RouteResult& r) {
    std::ostringstream os;
    write_ses(os, b, r, "c", "c.dsn");
    return os.str();
}
void route(const Board& b, RouterOptions o){
    o.threads=16;
    begin_time();auto r=route_board(b,o);metric("ms",ms());
    REQUIRE(!r.large_pages.requested && verify_routes(b,r,o).empty() && !r.nets_dropped_by_verifier);
    for(size_t i=0;i<r.nets.size();i++)if(r.nets[i].connections) {REQUIRE(r.nets[i].complete() && krtest::copper_connected(b,r,int(i)));}
    metric("workers",r.workers);metric("large_pages",r.large_pages.requested);
    metric("routed",r.connections_routed);metric("expansions",r.expansions);payload<<session(b,r);
}
void synthetic(string name){
    if(name=="widths"){
    BoardSpec s;
    s.w = 120000;
    s.h = 60000;
    // The narrowest routable net sets the default width. Keep all twelve
    // overrides above it so they need twelve distinct edge tables.
    s.comps = {{"SMD1", "A", 3000, 54000}, {"SMD1", "B", 10000, 54000}};
    s.nets = {{"REF", {"A-1", "B-1"}}};
    std::vector<RuleFloor> widths;
    for (int i = 0; i < 12; ++i) {
        const std::string id = std::to_string(i);
        const double y = 3000 + 4000 * i;
        s.comps.push_back({"SMD1", "L" + id, 3000, y});
        s.comps.push_back({"SMD1", "R" + id, 10000, y});
        s.nets.push_back({"N" + id, {"L" + id + "-1", "R" + id + "-1"}});
        widths.push_back({RuleFloor::Target::Net, "N" + id, 500.0 + 25 * i, 0});
    }
    // Give all 16 workers a net. Three pairs of nets share their width tables.
    for (int i = 0; i < 3; ++i) {
        const std::string id = std::to_string(i);
        const double y = 3000 + 4000 * i;
        s.comps.push_back({"SMD1", "X" + id, 18000, y});
        s.comps.push_back({"SMD1", "Y" + id, 25000, y});
        s.nets.push_back({"M" + id, {"X" + id + "-1", "Y" + id + "-1"}});
        widths.push_back({RuleFloor::Target::Net, "M" + id, 500.0 + 25 * i, 0});
    }
    Board board = read_dsn(make_dsn(s));
    REQUIRE(apply_rule_floors(board, widths).empty());
    RouterOptions o = opts();
    o.grid_um = 100;
        route(board,o);
    }else{
    BoardSpec s;
    s.comps = {{"TP1", "A", 3000, 5000}, {"TP1", "B", 17000, 5000}, {"TP1", "C", 10000, 8000}};
    s.nets = {{"N", {"A-1", "B-1"}}, {"C", {"C-1"}}};
    const Board plain = read_dsn(make_dsn(s));
    Board far = plain;
    const int n = plain.net_index("N"), c = plain.net_index("C");
    REQUIRE(n >= 0);
    REQUIRE(c >= 0);
    far.fixed_wires.push_back({c, 0, 250, {{25002000, 25002000}, {25003000, 25002000}}});
    RouterOptions o = opts();
    o.incremental = 0;
    std::vector<Box> boxes;
    for (const auto& item : detail::build_static_items(far, o)) boxes.push_back(item.shape.bbox());
    detail::SpatialIndex index;
    // A prior build must not keep the larger board's boxes and item lists alive.
    index.build(std::vector<Box>(4096, Box{0, 0, 1, 1}), 2000);
    index.build(boxes, 2000);
    CHECK(index.bucket_count() <= 16 * boxes.size());
    int hits = 0;
    index.query({25002500, 25001900, 25002600, 25002100}, [&](int) { ++hits; });
    CHECK(hits == 1);
    CHECK(index.storage_bytes() < 2048);
        metric("index_bytes",index.storage_bytes());route(far,o);
    }
}
void search_board(string file){
    GuiDocument doc;doc.open(file);GuiBoardSearch controller;
    auto waitpage=[&]{
        while(ms()<60000){
            if(auto p=controller.page(doc.revision())){REQUIRE(p->error.empty());return p;}
            this_thread::yield();
        }
        throw runtime_error("search timeout");
    };
    auto snapshot=doc.snapshot();begin_time();controller.load(snapshot);auto prev=waitpage();metric("ms",ms());
    string tokens[5],prefix[5]={"net:","ref:","","cat:pin ",""};
    auto add=[&](int i,string token){
        token=token.substr(0,10);
        if(token.size()>tokens[i].size() && token.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./-")==string::npos)tokens[i]=token;
    };
    for(auto& it:prev->index->items()){
        add(0,it.net_name);add(1,it.reference);add(2,it.value);add(3,it.pin_number);
        add(4,it.footprint.substr(it.footprint.rfind(':')+1));
    }
    for(int i=0;i<5;i++){
        if(tokens[i].empty())throw runtime_error("empty field "+to_string(i));
        for(size_t j=1;j<=tokens[i].size();j++){
            BoardSearchQuery query{prefix[i]+tokens[i].substr(0,j)};
            begin_time();controller.search(query);auto p=waitpage();auto latency=ms();
            auto& r=p->result;
            REQUIRE(r.query_generation==prev->result.query_generation+1 && !r.cancelled);
            REQUIRE(r.hits==p->index->search_linear(query).hits);
            REQUIRE(!controller.select(*prev,0,doc.revision()));
            if(r.hits.empty())throw runtime_error("empty hits "+query.text);
            REQUIRE(controller.select(*p,0,doc.revision())==r.hits[0]);
            put(i);put(r.hits.size());for(auto& h:r.hits)put(h.item_id);
            cout<<"key "<<i<<" "<<j<<" "<<latency<<"\n";prev=p;
        }
    }
    controller.search({"x"});controller.search({"xy"});doc.open(file);controller.load(doc.snapshot());
    REQUIRE(!controller.page(snapshot.revision)&&!controller.select(*prev,0,snapshot.revision));
    REQUIRE(waitpage()->result.hits.empty());
}
std::string shunt_grid(int count) {
    std::string deck;
    for (int i = 0; i < count; ++i)
        deck += "Rp" + std::to_string(i) + " n" + std::to_string(i%2000) + " 0 1k\n";
    return deck;
}
void sweep(int n,string type,int threads){
    string body=shunt_grid(n-2);
    if(type=="rc"||type=="pex"){
        body.clear();
        for(int i=0;i<n-2;i++){
            int k=i/2%2000;
            body+=string(i%2?"C":"R")+to_string(i)+" n"+to_string(k)+" "+(type=="pex"&&k&&i%4==1?"n"+to_string(k-1):"0")+(i%2?" 1m\n":" 1k\n");
        }
    }
    body+=string("Iload 0 n0 1")+(type=="ac"?" AC 1":"")+"\nRfeed n0 n1 ";
    string tail=(type=="ac"?".ac lin 3 1 1k":type=="dc"?".dc Iload 0 1 .5":".tran 1 2.5")+string("\n.probe n0 n1\n");
    string deck=body+"1\n"+tail;
    vector<double> samples;samples.reserve(3000);
    unique_ptr<PreparedSpice> prep;
    begin_time();
    if(threads)prep=make_unique<PreparedSpice>(deck,SpiceOptions{},threads);
    double prepare=ms();
    for(int i=1;i<=100;i++){
        SpiceParameter param[]={{"Rfeed",double(i)}};
        auto result=threads?prep->run(param):simulate_spice(body+to_string(i)+"\n"+tail);
        REQUIRE(result.passed && result.probes.size()==2 && !result.axis.empty());
        for(auto x:result.axis)samples.push_back(x);
        for(auto& p:result.probes)for(auto x:p.samples){REQUIRE(isfinite(abs(x)));samples.push_back(x.real());samples.push_back(x.imag());}
    }
    metric("ms",ms());
    for(auto x:samples)put(x);
    if(threads){
        auto c=prep->counts();
        REQUIRE(c.preparations==1&&c.plans==1&&c.solves==100&&c.fallback.empty());
        metric("prep_ms",prepare);metric("arena_bytes",c.arena_bytes);metric("stamp_bytes",c.stamp_bytes);
        metric("solves",c.solves);metric("plans",c.plans);metric("preparations",c.preparations);
    }
}
PexResult ladder(int n) {
    PexResult p;
    p.ok = true;
    for (int i = 1; i <= n; ++i) {
        auto a = std::to_string(i), b = std::to_string(i - 1);
        p.resistors.push_back({"", a, "0", "", 1000});
        p.capacitors.push_back({"", a, "0", 1e-12});
        if (i > 1) {
            p.resistors.push_back({"", a, b, "", 800});
            p.capacitors.push_back({"", a, b, 0.25e-12, true});
        }
    }
    return p;
}
void pex(int n,int steps,string arm){
    auto p=ladder(n);SpiceTransient t;t.step_s=1e-12;t.probes={"1","2"};t.drives={{"1",{}}};
    double drive[]={.0005,.001,.001,0,0};
    for(int i=0;i<steps;i++)t.drives[0].amperes.push_back(drive[i%5]);
    if(arm=="Vulkan"){
        t.backend=SpiceBackend::Vulkan;t.vulkan_device="9070 XT";t.pcg_iterations=0;
        begin_time();auto w=simulate_pex_transient(p,t);metric("ms",ms());
        if(w.used!=SpiceBackend::Vulkan)throw runtime_error(w.diagnostic);
        REQUIRE(w.device.find("9070 XT")!=string::npos&&w.direct_solves==steps&&w.vulkan_factorizations==1);
        metric("replay_peak_v",w.peak_v);metric("factors",w.vulkan_factorizations);metric("direct",w.direct_solves);
        for(auto& v:w.volts)for(auto x:v)put(x);
        return;
    }
    std::ostringstream deck;
    deck.precision(17);
    int id = 0;
    auto add = [&](char kind, const auto& part, double value) {
        deck << kind << ++id << ' ' << part.node_a << ' ' << part.node_b << ' ' << value << '\n';
    };
    for (const auto& r : p.resistors) add('R', r, r.r_ohm);
    for (const auto& c : p.capacitors) add('C', c, c.c_f);
    for (const auto& l : p.inductors) add('L', l, l.l_h);
    deck<<"I1 0 1 pulse(0 1m 0 2p 1p 1p 5p)\n.tran 1p "<<steps<<"p\n.probe 1 2";
    auto text=deck.str();
    begin_time();
    SpiceResult r;
    if(arm=="legacy")r=simulate_spice(text);
    else{
        PreparedSpice prep(text,{},stoi(arm));r=prep.run();
        REQUIRE(prep.counts().fallback.empty() && prep.counts().plans==1);
    }
    metric("ms",ms());
    REQUIRE(r.passed && r.json.find("\"solver\":\"sparse-lu\"")!=string::npos);
    for(auto& probe:r.probes){
        REQUIRE(probe.samples.size()==steps+1);
        for(int i=1;i<=steps;i++)put(probe.samples[i].real());
    }
}
FieldMesh fixture(std::size_t n) {
    FieldMesh m;
    m.pass = true;
    for (std::size_t i = 0; i < n; ++i) m.x.push_back(i * 100.);
    for (std::size_t i = 0; i < n / 2 + 1; ++i) m.y.push_back(i * 120.);
    for (std::size_t i = 0; i < 9; ++i) m.z.push_back(i * (80. + i));
    m.layers.push_back({"core", "test", 170, 530, 4.2, 0});
    m.copper.push_back({2, 2, 3, 0, true});
    if (n == 25)
        for (std::size_t x = 3; x + 1 < n; x += 2)
            for (std::size_t y = 1; y + 1 < m.y.size(); ++y)
                m.copper.push_back({x, y, 5, 0, y % 3 == 0});
    return m;
}

FdtdRequest pulse() {
    FdtdRequest r;
    r.steps = r.step_limit = 16;
    r.cpml = {2, 1, 2};
    r.initial = {{{4, 2, 4, FdtdSite::Ez}, 1.0}, {{3, 1, 2, FdtdSite::Hy}, -0.002}};
    r.probes = {r.initial[0].site, r.initial[1].site, {1, 1, 1, FdtdSite::Hx}};
    return r;
}
double error(const FdtdResult& a, const FdtdResult& b) {
    double worst = 0;
    for (std::size_t i = 0; i < a.fields.size(); ++i)
        for (int j = 0; j < 6; ++j) {
            const double delta = std::abs(a.fields[i][j] - b.fields.at(i)[j]);
            if (!std::isfinite(delta)) throw std::runtime_error("Non-finite field error");
            worst = std::max(worst, delta);
        }
    return worst;
}

FieldMesh gap() {
    FieldMesh m;
    m.pass = true;
    m.x = m.y = m.z = {0, 250};
    m.conductors = {"SIG", "GND"};
    m.copper = {{0, 0, 0, 0, false}, {0, 0, 1, 1, false}};
    return m;
}

FdtdPort feed() {
    return {{0, 0}, {1, 1}, FdtdDirection::positive_x, 0, {0, 1}, 50, {100},
            {1.6e9, 2.4e9, FdtdLoss::conductivity}, {1.6e9, 2e9, 2.4e9}};
}
void field(string name,string arm){
    FdtdOptions o;FdtdProfile profile;
    o.backend=arm=="scalar"?FdtdBackend::reference:arm=="AVX2"?FdtdBackend::planes:FdtdBackend::vulkan;
    if(arm=="Vulkan")o.device_name="AMD Radeon RX 9070 XT";
    if(name=="port"){
    auto m = gap();
    m.x.clear();
    m.copper.clear();
    for (std::size_t i = 0; i < 25; ++i) m.x.push_back(250. * i);
    for (std::size_t i = 0; i < 24; ++i) {
        m.copper.push_back({i, 0, 0, 0, false});
        m.copper.push_back({i, 0, 1, 1, false});
    }
    auto port = feed();
    port.plane = 12;
    port.band.low_hz *= 40;
    port.band.high_hz *= 40;
    for (auto& hz : port.frequencies_hz) hz *= 40;
    FdtdRequest r;
    r.magnetic_symmetry = {false, true, false};
    r.cpml[0] = 6;
    r.steps = r.step_limit = 800;
        const auto ref=solve_fdtd_port(m,r,port);
        begin_time();auto out=run_fdtd_port(m,r,port,o,profile);metric("ms",ms());
        REQUIRE(out && compare_fdtd(ref,*out,{},{}).accepted() && out->bins.size()==3);
        double err=0,mag=0;
        for(int i=0;i<3;i++){
            auto z=out->bins[i].s11.value(),expected=ref.bins[i].s11.value();
            put(z);err=max(err,abs(z-expected));mag=max(mag,abs(abs(z)-abs(expected)));
        }
        metric("s11_error",err);metric("magnitude_error",mag);
    }else{
        auto mesh=fixture(name=="coupon"?9:name=="dense"?25:128);
        if(name=="large"){
            for(size_t i=mesh.y.size();i<128;i++)mesh.y.push_back(120.*i);
            for(size_t i=mesh.z.size();i<64;i++)mesh.z.push_back(i*(80.+i));
        }
        auto request=pulse();
        begin_time();auto out=run_fdtd(mesh,request,o,profile);metric("ms",ms());
        REQUIRE(out && out->steps==16);
        auto ref=solve_fdtd_cpu(mesh,request);
        REQUIRE(ref.fields.size()==out->fields.size()&&ref.traces==out->traces&&ref.stop==out->stop);
        metric("field_error",error(ref,*out));
        payload.write((const char*)out->fields.data(),out->fields.size()*sizeof(out->fields[0]));
        for(auto& trace:out->traces)for(double x:trace)put(x);
    }
    REQUIRE(profile.backend==o.backend && profile.precision=="binary64");
    metric("quads",profile.vector_quads);metric("model_device",profile.peak_device);
    if(arm=="Vulkan"){REQUIRE(string(profile.device.name).find("9070 XT")!=string::npos);}
}
int main(int argc,char** argv)try{
    cout<<setprecision(17);payload.open("payload.bin",ios::binary);
    string item=argv[1],name=argv[2],arm=argv[3];
    if(item=="418")search_board(name);
    if(item=="510")place(stoi(name),arm);
    if(item=="532")synthetic(name);
    if(item=="639")sweep(stoi(name),name.substr(name.find('_')+1),stoi(arm));
    if(item=="405")pex(stoi(name),stoi(name.substr(name.find('_')+1)),arm);
    if(item=="546")field(name,arm);
    payload.close();REQUIRE(payload.good());
    PROCESS_MEMORY_COUNTERS pm{};REQUIRE(GetProcessMemoryInfo(GetCurrentProcess(),&pm,sizeof(pm)));
    metric("rss_bytes",pm.PeakWorkingSetSize);metric("gpu_bytes",gpuBytes);
    REQUIRE(arm!="Vulkan"||gpuBytes>0);
    return 0;
}catch(const exception& e){cerr<<e.what()<<"\n";return 1;}
```

</details>

<details>
<summary>control.py</summary>

```python
from pathlib import Path
import datetime,sys,os,time,ctypes as c,subprocess as sp,struct,hashlib,json,re,statistics,math,threading
R=Path.cwd()
B=Path(__file__).resolve().parent
sys.path.insert(0,str(R/'tools'))
import ab_bench as ab,bench
K=Path('C:/Program Files/KiCad/10.0/bin')
os.environ['PATH']=str(K)+';'+os.environ['PATH']
def now():return datetime.datetime.now(datetime.timezone.utc).isoformat()
def load(p):return json.loads(p.read_bytes())
def save(p,x):p.write_text(json.dumps(x,indent=2,allow_nan=False)+'\n',encoding='utf8',newline='\n')
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def cmd(*args):return sp.check_output(args,text=True,errors='replace').strip()
def snapshot():
    # SYSTEM_PROCESS_INFORMATION, 64-bit Windows
    buf=c.create_string_buffer(16<<20)
    size=c.c_ulong()
    status=c.windll.ntdll.NtQuerySystemInformation(5,buf,len(buf),c.byref(size))
    if status:raise OSError(status)
    off=0;procs={}
    while True:
        nxt=struct.unpack_from('<I',buf,off)[0]
        create,user,kern,length=struct.unpack_from('<qqqH',buf,off+32)
        addr,pid=struct.unpack_from('<Q8xQ',buf,off+64)
        if pid:procs[pid]=(c.wstring_at(addr,length//2) if length else '?',create,(kern+user)/1e7)
        if not nxt:break
        off+=nxt
    return time.perf_counter(),procs
focus=re.compile('wmiprvse|lensservice|fpilot|bambu|corsair|lghub|vmmem|wsl|^cl.exe|^ninja|^link.exe|^cmake|hyperroute|freerouting|^msbuild',re.I)
def diff(a,b):
    dt=b[0]-a[0];rows=[]
    for pid,(name,created,total) in b[1].items():
        if pid not in a[1] or a[1][pid][1]!=created:continue
        pct=100*(total-a[1][pid][2])/dt
        rows.append(dict(name=name,pid=pid,one_core_pct=round(pct,5),host_pct=round(pct/os.cpu_count(),6)))
    rows.sort(key=lambda r:-r['one_core_pct'])
    return dict(interval_s=dt,top=rows[:15],audit=[r for r in rows if focus.search(r['name'])])
def sample():
    a=snapshot();time.sleep(2);return diff(a,snapshot())
def kicad(*a):return cmd(K/'python.exe','-B',B/'kicad.py',*a)
def env():
    cli=cmd(K/'kicad-cli.exe','version')
    pcb=kicad()
    vk=cmd('vulkaninfo','--summary')
    gpu=next(g for g in re.split(r'GPU\d+:',vk) if 'AMD Radeon RX 9070 XT' in g)
    assert '10.0.9' in cli and '10.0.9' in pcb
    power=ab._power_state()
    ab._check_slot(['cmake.exe','probe.exe','hyperroute-gui.exe'])
    mem=ab._memory_state()
    cpu=sample()
    return dict(utc=now(),power=power,memory=mem,cli=cli,pcbnew=pcb,driver=dict(s.strip().split(' = ',1) for s in [re.sub(r'\s+=\s+',' = ',t) for t in gpu.splitlines()] if ' = ' in s and 'UUID' not in s),cpu=cpu)
```

</details>

<details>
<summary>kicad.py</summary>

```python
from pathlib import Path
import sys,json
sys.path.insert(0,str(Path.cwd()/'tools'))
import pcbnew,bench,kicad_roundtrip as kr
B=Path(__file__).parent
version=pcbnew.GetBuildVersion()
print(version,flush=True)
assert '10.0.9' in version
if len(sys.argv)==1:sys.exit()
for path in bench.demo_boards()[-2:]:
    name='video' if Path(path).stem=='video' else 'coldfire'
    out=B/'input'/name
    if sys.argv[1]=='prepare':
        stripped,dsn=kr.prepare(path,str(out))
        assert '(host_version "10.0.9")' in Path(dsn).read_text(encoding='utf8')
        meta=dict(rules=kr.project_rules(path),dsn=Path(dsn).name,board=Path(stripped).name)
        (out/'input.json').write_text(json.dumps(meta))
        print(name,meta,flush=True)
    elif sys.argv[1]==name:
        stripped=str(out/Path(path).name)
        routed=str(out/'routed.kicad_pcb')
        board=pcbnew.LoadBoard(stripped)
        kr.apply_session(pcbnew,board,str(B/Path(path).stem/'r1_release'/(Path(path).stem+'.ses')),refill=False)
        assert pcbnew.SaveBoard(routed,board)
        kr.copy_project_rules(path,routed)
        assert kr.same_project_rules(path,stripped,routed)
        a=kr.drc(stripped);b=kr.drc(routed)
        r=dict(baseline=a['violations'],routed=b['violations'],new=kr.new_violations(b,a),same_rules=True,refill=False)
        print(name,r,flush=True)
        (out/'drc.json').write_text(json.dumps(r))
```

</details>

<details>
<summary>timing.py</summary>

```python
from control import *
import contextlib
def check():
    ab._check_slot(['probe.exe','cmake.exe','hyperroute-gui.exe','fpilot.exe','bambu-studio.exe','lghub_agent.exe'])
def binaries():
    return {p:sha(B/p) for p in ('hyperroute.exe','hyperroute-gui.exe','kr_core.lib','probe.exe')}
def watch(stop,log):
    last=snapshot()
    while not stop.wait(2):
        current=snapshot()
        rows=diff(last,current)
        status=(c.c_ubyte*12)()
        ac=c.windll.kernel32.GetSystemPowerStatus(c.byref(status)) and status[0]==1
        comp=[(pid,n) for pid,(n,_,_) in current[1].items() if n.lower() in bench._COMPETING_PROCS or n.lower() in ('probe.exe','fpilot.exe','bambu-studio.exe','lghub_agent.exe','hyperroute-gui.exe')]
        log.append(dict(utc=now(),ac=ac,comp=comp,top=rows['top'][:6],audit=rows['audit']))
        last=current
@contextlib.contextmanager
def block(name):
    print('begin',name,now(),flush=True)
    check();before=env();before['sha256']=binaries()
    save(B/(name+'.before'),before)
    protocol={};monitor=[];stop=threading.Event()
    t=threading.Thread(target=watch,args=(stop,monitor))
    try:
        with ab._timing_guard(protocol):
            check();time.sleep(5);check()
            begin=snapshot();wall=time.time();tick=time.monotonic()
            t.start()
            try:yield
            finally:
                stop.set();t.join()
                elapsed=time.monotonic()-tick
                delta=(time.time()-wall)-elapsed
                during=diff(begin,snapshot())
                save(B/(name+'.monitor'),monitor)
            check()
    finally:
        after=env();after.update(sha256=binaries(),protocol=protocol,during=during,elapsed_s=elapsed,wall_minus_monotonic_s=delta,monitor_samples=len(monitor))
        save(B/(name+'.after'),after)
        assert t.ident and not t.is_alive() and abs(delta)<1 and before['sha256']==after['sha256']
        assert before['power']==after['power'] and before['driver']==after['driver']
        print('end',name,now(),flush=True)
def real(name):
    source=B/'input'/name
    meta=load(source/'input.json');dsn=source/meta['dsn'];stem=dsn.stem;out=B/stem
    peak=[]
    def runner(args,timeout):
        check()
        t0=time.perf_counter()
        with ab.windows_job_process(args,stdout=sp.DEVNULL,stderr=sp.PIPE) as (proc,terminate):
            _,err=proc.communicate(timeout=timeout)
            wall=time.perf_counter()-t0
            cpu=ab._win_process_cpu_seconds(proc)
            pm=(c.c_size_t*10)()
            if not c.windll.kernel32.K32GetProcessMemoryInfo(c.c_void_p(int(proc._handle)),c.byref(pm),c.sizeof(pm)):raise c.WinError()
            peak.append(pm[1])
            return proc.returncode,wall,cpu,err.decode(errors='replace')[-400:]
    with block(name):
        runs=ab.run_benchmark([('release',str(B/'hyperroute.exe'),[])],[(stem,str(dsn),meta['rules'])],5,str(out),runner=runner,log=lambda s:print(s,flush=True),warmup=1,idle=True)
    for row,rss in zip(runs,peak[1:],strict=True):
        assert not row.get('error'),row
        base=out/('r%d_release'%row['round'])/stem
        report=load(base.with_suffix('.json'))
        assert report['large_pages']['status']=='off'
        row.update(ms=row['wall_s']*1000,sha256=sha(base.with_suffix('.ses')),rss_bytes=rss,gpu_bytes=0,workers=report.get('workers'),dsn_sha256=sha(dsn),rules=meta['rules'])
        row.pop('work');row.pop('phases')
    assert len({(r['sha256'],r['expansions']) for r in runs})==1
    save(B/(name+'.runs'),runs)
    print(kicad(name),flush=True)
    assert load(source/'drc.json')['new']==[]
if __name__=='__main__':
    for name in sys.argv[1:]:real(name)
```

</details>

<details>
<summary>suite.py</summary>

```python
from timing import *
boards=[Path(p) for p in bench.demo_boards()]+sorted((R/'bench/corpus/krt').rglob('*.kicad_pcb'))
assert len(boards)==29
cases={
'532':[(case,case,['release']) for case in ['widths','remote']],
'418':[(('coldfire' if 'coldfire' in p.stem else p.stem),str(p),['index']) for p in boards],
'510':[(str(n)+suffix,str(n),arms) for n in [150,300,600] for suffix,arms in [
('_legal',['baseline','fast']),('_starts',['serial4','parallel4']),('_global',['global_serial4','global_parallel4'])]],
'639':[(case,case,['0','1','4','16']) for case in [str(n)+'_'+s for n in [32,1200,10000] for s in ['dc','ac','tran']]+['10000_rc','10000_pex','100000_tran']],
'405':[(case,case,['legacy','1','16','Vulkan']) for case in ['5000_4','14000_4','35000_4','35000_40','100000_100']],
'546':[(case,case,['scalar','AVX2','Vulkan']) for case in ['coupon','dense','large','port']]}
def probe(item,name,arm):
    check()
    start=ab._clocks()
    r=sp.run([B/'probe.exe',item,name,arm],capture_output=True,text=True,cwd=B,timeout=900)
    drift=ab._drift(start)
    check()
    if r.returncode:raise RuntimeError((item,name,arm,r.returncode,r.stderr,r.stdout))
    v=dict(arm=arm,drift_s=drift)
    for line in r.stdout.splitlines():
        key,*values=line.split()
        if key=='key':v.setdefault('keys',[]).append([int(values[0]),int(values[1]),float(values[2])])
        else:v[key]=json.loads(values[0])
    data=(B/'payload.bin').read_bytes()
    assert data and v['ms']>0 and v['rss_bytes']>0
    if item=='510' and arm.endswith('4'):
        n=len(data)//4
        assert data==data[:n]*4
        data=data[:n]
    v['sha256']=hashlib.sha256(data).hexdigest()
    if item=='405':
        v['volts']=list(struct.unpack('<%dd'%(len(data)//8),data))
        assert len(v['volts'])==2*int(name.split('_')[1]) and all(map(math.isfinite,v['volts']))
    if item=='546':
        assert arm!='AVX2' or v['quads']>0
        if name=='port':v['s11_re_im']=list(struct.unpack('<6d',data))
    return v
def run(item):
    with block(item):
        rows={}
        for case,name,arms in cases[item]:
            print(item,case,now(),flush=True)
            for arm in arms:probe(item,name,arm)
            results=[]
            for i in range(5):
                for arm in ab.rotate_variants(arms,i):
                    results.append(dict(round=i+1,**probe(item,name,arm)))
            for arm in arms:
                assert len({v['sha256'] for v in results if v['arm']==arm})==1,(item,case,arm)
            if item in ['639','510'] or item=='546' and name!='port':
                assert len({v['sha256'] for v in results})==1,(item,case)
            if item=='405':
                reference=results[0]['volts']
                for v in results:
                    v['error_v']=max(abs(a-b) for a,b in zip(v['volts'],reference,strict=True))
                    assert v['error_v']<=1e-12
                    if v['arm']!='Vulkan': assert v['sha256']==results[0]['sha256']
            rows[case]=results
            save(B/(item+'.runs'),rows)
if __name__=='__main__':
    for item in sys.argv[1:]:run(item)
```

</details>
