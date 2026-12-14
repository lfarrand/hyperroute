# Step S5: `--wide-batch` 29-board PC record, determinism, and interleaved A/B (2026-12-14)

Measurement and evidence report for **Step S5: Record `--wide-batch` on all 29 boards on current `main`** (Plan item 64, [docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md)) on Lee's PC in an exclusive quiet PC slot under the Step M2 timing protocol ([docs/BENCHMARKS.md](../../../docs/BENCHMARKS.md#pc-timing-protocol)).

Raw sanitized data (zero local paths): [results.json](results.json).

## Executive summary

- **29-board KiCad 10.0.8 DRC:** **`6` new DRC violations** across all 29 boards (`0` on the 8 demos in `pc/0019`; `6` on the 21 KRT boards in `krt-boards/0012` — all 6 are `copper_edge_clearance` on `watchy` `Track [GND] on F.Cu`, actual `0.2321..0.3024 mm` vs `0.5000 mm` board edge constraint; `0` new DRC on all other 28/29 boards). This is a Step S7/S8 blocker.
- **Thread-count determinism (`1t == 8t == 32t`):** **`29/29 PASS`** — exact normalized `.ses` SHA-256 equality and exact A* expansion equality across `1`, `8`, and `32` threads (and matching the `bench.py` 32t sessions) on all 29 boards.
- **Routed connections (KiCad-verified) vs default `main` (`pc/0018` + `krt-boards/0011`):**
  - 8 demos: **`2780/2835`** vs `2798/2835` (**`-18`**); vias `1285` vs `1309` (`-24`).
  - 21 KRT boards: **`3786/4688`** vs `3849/4688` (**`-63`**); vias `1525` vs `1575` (`-50`).
  - All 29 boards: **`6566/7523`** vs `6647/7523` (**`-81`**); `10` boards below default floor (for Step S7), `2` boards above default, `17` equal.
- **Interleaved M2 A/B speed (`default 32t` vs `--wide-batch 32t`, 3 alternating rounds, ordinary pages):**
  - `video`: `379.85 s` -> **`139.05 s`** (**`2.73×`**, `faster`; Step S8 bar `>= 3.00×`: **SHORT**).
  - `kit-dev-coldfire-xilinx_5213`: `44.63 s` -> **`34.18 s`** (**`1.31×`**, `faster`).
  - `interf_u`: `6.12 s` -> **`5.13 s`** (**`1.19×`**, `faster`).
- **Single-run 29-board record router seconds (not an interleaved A/B claim):** `336.57 s` (`188.97 s` demos + `147.60 s` KRT) vs `830.63 s` in `pc/0018` + `krt-boards/0011` (`2.47×` ratio).

## Environment and provenance

- **Commit:** `73110c89b341dad4a62598a4c3d826892a682e10` (`origin/main`, includes Step S6 `#146`, Step S1 `#181`, Step S3 `#180`, Step K2 Cause #1 `#168`, Step C3 `#164`, and Step C6 `#157`)
- **Compiler:** `AMD clang 24.0.0git (ROCm/llvm-project 522f87a2, Release, -O3 -ffp-contract=off)`
- **Compile flags:** `-O3 -DNDEBUG -std=c++20 -Wall -Wextra -Wpedantic -ffp-contract=off` (Ninja Release, built outside the clone)
- **Binary SHA-256:** `15753097e0edb2b163f519ba0ff0706db2bccff020f8cfc793049641f6dc6e30`
- **Host:** `Windows 11 Pro, AMD Ryzen 9 9950X3D2 (16 cores, 32 threads)`, 128 GB RAM installed, KiCad `10.0.8`
- **Page mode:** ordinary pages (no `--large-pages`); `large_pages.status == "off"` verified on every run (29 bench runs + 87 determinism runs + 18 A/B runs = 134 runs)
- **Slot state:** `exclusive` — `0` competing router, compiler, KiCad, or benchmark processes before and after all three blocks
- **Power plan:** `Power Scheme GUID: 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c  (High performance)`, `STANDBYIDLE = 0`, `HIBERNATEIDLE = 0` (identical before and after all three blocks)
- **Sleep guard & clock drift:** `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held throughout; `|wall - monotonic|` drift: bench block `-0.0064 s` (demos `-0.0031 s`, KRT `-0.0032 s`), determinism block `-0.0231 s`, A/B block `-0.0224 s`
- **Warm-ups (discarded):** `pic_programmer` (`7.17 s` end-to-end) before the 29-board bench block; `interf_u` default 32t (`6.98 s`) before the A/B block
- **Filed PC records:** [pc/0019](../../history/pc/0019_2026-12-14_step-s5-item-64-wide-batch-on-windows_73110c8.json) and [krt-boards/0012](../../history/krt-boards/0012_2026-12-14_step-s5-item-64-wide-batch-on-krt-boards_73110c8.json); `FULL_BASELINES` stays tied to default-settings `pc/0018` (`default_settings() == False` for `--wide-batch`).

## Interleaved M2 A/B speed verification (`default 32t` vs `--wide-batch 32t`)

Three interleaved alternating rounds (`AB / BA / AB`) after warm-up on identical pre-exported KiCad 10.0.8 DSNs and project rule flags (ordinary pages, exclusive PC slot). Each variant was self-consistent across all 3 rounds (identical `.ses` SHA-256 and expansion count within each arm).

| Board | `default 32t` median `[min..max]` (s) | Spread | `wide-batch 32t` median `[min..max]` (s) | Spread | Workers (`def` / `wb`) | Speedup (`def / wb`) | Verdict |
|---|---:|---:|---:|---:|---:|---:|---|
| `interf_u` | **6.12** `[5.46..6.59]` | 18.35% | **5.13** `[4.23..5.16]` | 18.02% | 32 / 32 | **1.19×** | faster |
| `kit-dev-coldfire-xilinx_5213` | **44.63** `[40.97..45.24]` | 9.57% | **34.18** `[30.92..35.72]` | 14.06% | 9 / 9 | **1.31×** | faster |
| `video` | **379.85** `[358.11..381.78]` | 6.23% | **139.05** `[126.75..140.81]` | 10.11% | 4 / 4 | **2.73×** | faster |

### Per-round A/B runs (chronological execution order)

| Round | Board | Variant | Wall (s) | Router (s) | CPU (s) | Workers | Expansions | `.ses` SHA-256 (prefix) | `large_pages` |
|---:|---|---|---:|---:|---:|---:|---:|---|---|
| 1 | `interf_u` | `default_32t` | 5.46 | 5.29 | 5.31 | 32 | 28,873,633 | `3ec72ccca8ec` | `off` |
| 1 | `interf_u` | `wide_batch_32t` | 4.23 | 4.06 | 9.66 | 32 | 34,190,940 | `f232cfd2fefb` | `off` |
| 1 | `kit-dev-coldfire-xilinx_5213` | `default_32t` | 40.97 | 40.73 | 41.06 | 9 | 119,400,347 | `e12344b274b1` | `off` |
| 1 | `kit-dev-coldfire-xilinx_5213` | `wide_batch_32t` | 35.72 | 35.39 | 64.56 | 9 | 129,837,210 | `d58f7e527085` | `off` |
| 1 | `video` | `default_32t` | 381.78 | 381.40 | 386.95 | 4 | 1,170,228,205 | `b3e7b0a092ac` | `off` |
| 1 | `video` | `wide_batch_32t` | 140.81 | 140.44 | 301.47 | 4 | 742,281,059 | `1621f77e11af` | `off` |
| 2 | `video` | `wide_batch_32t` | 139.05 | 138.62 | 297.88 | 4 | 742,281,059 | `1621f77e11af` | `off` |
| 2 | `video` | `default_32t` | 379.85 | 379.53 | 386.34 | 4 | 1,170,228,205 | `b3e7b0a092ac` | `off` |
| 2 | `kit-dev-coldfire-xilinx_5213` | `wide_batch_32t` | 30.92 | 30.58 | 58.25 | 9 | 129,837,210 | `d58f7e527085` | `off` |
| 2 | `kit-dev-coldfire-xilinx_5213` | `default_32t` | 45.24 | 44.95 | 46.14 | 9 | 119,400,347 | `e12344b274b1` | `off` |
| 2 | `interf_u` | `wide_batch_32t` | 5.13 | 4.89 | 11.92 | 32 | 34,190,940 | `f232cfd2fefb` | `off` |
| 2 | `interf_u` | `default_32t` | 6.59 | 6.41 | 6.56 | 32 | 28,873,633 | `3ec72ccca8ec` | `off` |
| 3 | `interf_u` | `default_32t` | 6.12 | 5.96 | 6.09 | 32 | 28,873,633 | `3ec72ccca8ec` | `off` |
| 3 | `interf_u` | `wide_batch_32t` | 5.16 | 4.95 | 13.06 | 32 | 34,190,940 | `f232cfd2fefb` | `off` |
| 3 | `kit-dev-coldfire-xilinx_5213` | `default_32t` | 44.63 | 44.37 | 45.42 | 9 | 119,400,347 | `e12344b274b1` | `off` |
| 3 | `kit-dev-coldfire-xilinx_5213` | `wide_batch_32t` | 34.18 | 33.80 | 63.20 | 9 | 129,837,210 | `d58f7e527085` | `off` |
| 3 | `video` | `default_32t` | 358.11 | 357.71 | 371.48 | 4 | 1,170,228,205 | `b3e7b0a092ac` | `off` |
| 3 | `video` | `wide_batch_32t` | 126.75 | 126.33 | 277.17 | 4 | 742,281,059 | `1621f77e11af` | `off` |

**Step M2 variance & dual-CCD note:** `pre` and `post` checks confirmed `0` competing processes, unchanged High performance power plan (`STANDBYIDLE = 0`, `HIBERNATEIDLE = 0`), `large_pages.status == "off"` on all 18 runs, and `-0.0224 s` wall-monotonic drift over 30 min (`sleep_suspected = false`). Even in an exclusive slot with ordinary pages, unpinned Windows scheduling on the dual-CCD Ryzen 9 9950X3D2 produced `6.23%`–`18.35%` arm spreads across rounds (above the 5% calibration target — e.g. `video` shifted faster in Round 3 for both arms: `381.78 / 379.85 -> 358.11 s` default and `140.81 / 139.05 -> 126.75 s` `--wide-batch`, and `default_32t` sat at `358.11..381.78 s` here vs single-run `280.65 s` in `pc/0018`, the same `~1.3×` dual-CCD speed-level effect motivating Step M3). Because every arm pair is cleanly disjoint and every individual round on `video` yields a tight paired ratio (`R1: 2.71×`, `R2: 2.73×`, `R3: 2.83×`), the directional result (`faster`, but below Step S8's `>= 3.00×` bar) is unambiguous; final Step S8 promotion timing should re-verify after Step M3 settles CCD pinning.

## KiCad 10.0.8 DRC findings (`watchy`)

All 8 KiCad demos (`pc/0019`) and 20 of 21 KRT boards (`krt-boards/0012`) finished with **0 new KiCad 10.0.8 DRC violations**. On **`watchy`**, `--wide-batch` produced **6 new `copper_edge_clearance` violations** (default `krt-boards/0011` has `0`):

- All 6 violations are `Track [GND] on F.Cu` against `Edge.Cuts` segments near `(71.6, 72.152407)` and `(71.6, 74.147593)` (`actual 0.2321..0.3024 mm` vs `0.5000 mm` board edge constraint).
- This is a hard blocker for Step S8 (`--wide-batch` default promotion requires `0` new DRC on all 29 boards) and must be diagnosed and fixed in Step S7 or a dedicated DRC fix PR before promotion.

## Routed-floor delta list vs default `main` (feeds Step S7)

Comparing KiCad-verified routed connections in `--wide-batch` (`pc/0019` + `krt-boards/0012`) against default `main` (`pc/0018` + `krt-boards/0011`):

### Boards BELOW default routed floor (10 boards)

| Board | Suite | Connections | Default (`pc/0018` / `krt/0011`) | `--wide-batch` (`pc/0019` / `krt/0012`) | Δ routed |
|---|---|---:|---:|---:|---:|
| `StickHub` | demos | 226 | 224 | 222 | **-2** |
| `video` | demos | 1458 | 1429 | 1410 | **-19** |
| `fb_t2q_fresh` | krt | 139 | 121 | 120 | **-1** |
| `fb_t2q_human` | krt | 139 | 121 | 117 | **-4** |
| `fb_t2q_pairs` | krt | 139 | 121 | 120 | **-1** |
| `fb_t2q_pairs2` | krt | 139 | 120 | 109 | **-11** |
| `glasgow_revC` | krt | 811 | 744 | 728 | **-16** |
| `haasoscope_pro_max_test` | krt | 544 | 318 | 312 | **-6** |
| `orangecrab_ext_pll` | krt | 735 | 533 | 521 | **-12** |
| `ulx3s` | krt | 827 | 690 | 678 | **-12** |

### Boards ABOVE default routed floor (2 boards)

| Board | Suite | Connections | Default (`pc/0018` / `krt/0011`) | `--wide-batch` (`pc/0019` / `krt/0012`) | Δ routed |
|---|---|---:|---:|---:|---:|
| `interf_u` | demos | 200 | 197 | 199 | **+2** |
| `kit-dev-coldfire-xilinx_5213` | demos | 534 | 531 | 532 | **+1** |

All other **17 boards** matched default `main`'s KiCad-verified routed count identically.

## Complete 29-board comparison (`--wide-batch` vs default `main`)

Single-run record seconds below carry full provenance (`exclusive` slot, ordinary pages) but are **not** interleaved A/B speed claims; see the interleaved table above for A/B speed verdicts.

| Board | Suite | Routed (wb / def) | Δ routed | Vias (wb / def) | Δ vias | Expansions (wb) | Δ exp | New DRC | Router s (wb / def) | Proc s (wb) | `1t==8t==32t` SHA-256 |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | demos | 20/20 (20) | 0 | 0 / 0 | 0 | 51,955 | +0.00% | 0 | 0.02 / 0.01 | 0.20 | PASS (`db4ccc61`) |
| `interf_u` | demos | 199/200 (197) | +2 | 84 / 66 | +18 | 34,190,940 | +18.42% | 0 | 6.13 / 5.02 | 6.36 | PASS (`f232cfd2`) |
| `pic_programmer` | demos | 125/125 (125) | 0 | 0 / 1 | -1 | 3,233,370 | -51.61% | 0 | 0.62 / 1.17 | 0.84 | PASS (`107aa8a5`) |
| `StickHub` | demos | 222/226 (224) | -2 | 50 / 49 | +1 | 9,752,184 | +190.65% | 0 | 1.88 / 0.94 | 2.07 | PASS (`5891507b`) |
| `multichannel_mixer-unrouted` | demos | 160/160 (40 off) (160) | 0 | 38 / 40 | -2 | 4,342,025 | +33.92% | 0 | 0.62 / 0.65 | 0.83 | PASS (`51c1531f`) |
| `complex_hierarchy` | demos | 112/112 (112) | 0 | 2 / 0 | +2 | 1,029,570 | +0.31% | 0 | 0.35 / 0.27 | 0.56 | PASS (`e2ba9b8d`) |
| `kit-dev-coldfire-xilinx_5213` | demos | 532/534 (531) | +1 | 263 / 251 | +12 | 129,837,210 | +8.74% | 0 | 36.14 / 35.67 | 36.48 | PASS (`d58f7e52`) |
| `video` | demos | 1410/1458 (1429) | -19 | 848 / 902 | -54 | 742,281,059 | -36.57% | 0 | 143.21 / 280.36 | 143.58 | PASS (`1621f77e`) |
| `cap_chain` | krt | 4/4 (4) | 0 | 0 / 0 | 0 | 3,252 | +0.00% | 0 | 0.01 / 0.01 | 0.14 | PASS (`e47d30e3`) |
| `esp_prog` | krt | 45/46 (45) | 0 | 14 / 14 | 0 | 880,871 | +0.10% | 0 | 0.14 / 0.14 | 0.24 | PASS (`c25af9e7`) |
| `fb_t2q_fresh` | krt | 120/139 (121) | -1 | 130 / 118 | +12 | 132,490,432 | -22.12% | 0 | 11.07 / 30.15 | 11.36 | PASS (`65fd794f`) |
| `fb_t2q_human` | krt | 117/139 (121) | -4 | 105 / 111 | -6 | 153,923,726 | +11.70% | 0 | 7.38 / 20.61 | 7.58 | PASS (`99166288`) |
| `fb_t2q_pairs` | krt | 120/139 (121) | -1 | 130 / 118 | +12 | 132,490,432 | -22.12% | 0 | 11.32 / 28.47 | 11.52 | PASS (`65fd794f`) |
| `fb_t2q_pairs2` | krt | 109/139 (120) | -11 | 86 / 105 | -19 | 138,482,093 | +3.52% | 0 | 5.31 / 22.20 | 5.49 | PASS (`25183402`) |
| `flat_hierarchy` | krt | 127/127 (127) | 0 | 2 / 1 | +1 | 5,283,363 | -5.59% | 0 | 1.50 / 1.64 | 1.68 | PASS (`4b195c91`) |
| `glasgow_revC` | krt | 728/811 (744) | -16 | 261 / 275 | -14 | 326,687,512 | +4.33% | 0 | 43.98 / 63.90 | 44.22 | PASS (`393c439a`) |
| `haasoscope_pro_max_test` | krt | 312/544 (318) | -6 | 139 / 146 | -7 | 606,649,081 | -23.53% | 0 | 28.51 / 203.76 | 29.01 | PASS (`d627b043`) |
| `lvds_converter_dualclk` | krt | 54/54 (54) | 0 | 12 / 12 | 0 | 1,546,078 | +0.80% | 0 | 0.21 / 0.23 | 0.36 | PASS (`56663faa`) |
| `orangecrab_ext_pll` | krt | 521/735 (533) | -12 | 126 / 136 | -10 | 189,007,046 | +0.17% | 0 | 6.93 / 32.82 | 7.12 | PASS (`de71420d`) |
| `qfn_csi_underpad_diff` | krt | 4/4 (4) | 0 | 3 / 3 | 0 | 1,511,055 | +0.00% | 0 | 0.17 / 0.17 | 0.32 | PASS (`c1022894`) |
| `qfn_diffpair_escape` | krt | 1/1 (1) | 0 | 0 / 0 | 0 | 4 | +0.00% | 0 | 0.01 / 0.01 | 0.12 | PASS (`161ee78f`) |
| `qfn_interior_pads` | krt | 3/3 (3) | 0 | 0 / 0 | 0 | 38 | +0.00% | 0 | 0.01 / 0.01 | 0.13 | PASS (`949f6fa6`) |
| `qfn_underpad_coupling` | krt | 0/0 (0) | 0 | 0 / 0 | 0 | 0 | n/a | 0 | 0.00 / 0.00 | 0.14 | PASS (`79f21e71`) |
| `rp2350_fpga_eensy_prePlane` | krt | 151/227 (151) | 0 | 32 / 32 | 0 | 54,551,455 | +44.76% | 0 | 2.60 / 5.85 | 2.78 | PASS (`b236d36e`) |
| `sonde_u` | krt | 66/66 (66) | 0 | 3 / 3 | 0 | 1,213,125 | +2.96% | 0 | 0.21 / 0.20 | 0.33 | PASS (`39f5114a`) |
| `splitflap_driver` | krt | 201/201 (201) | 0 | 100 / 106 | -6 | 9,793,295 | +8.88% | 0 | 1.33 / 1.66 | 1.49 | PASS (`a357d503`) |
| `tigard` | krt | 267/290 (267) | 0 | 94 / 97 | -3 | 17,836,287 | +23.21% | 0 | 1.76 / 2.46 | 1.93 | PASS (`ae049e23`) |
| `ulx3s` | krt | 678/827 (690) | -12 | 239 / 247 | -8 | 465,498,516 | +4.68% | 0 | 24.10 / 91.37 | 24.48 | PASS (`68643fd3`) |
| `watchy` | krt | 158/192 (158) | 0 | 49 / 51 | -2 | 5,739,065 | +11.34% | 6 | 1.05 / 0.88 | 1.21 | PASS (`2f4d3dee`) |
| **8 demos total** | — | **2780/2835** (2798) | **-18** | **1285** / 1309 | **-24** | **924,718,313** | **-30.62%** | **0** | **188.97** / 324.09 | **190.92** | **PASS** |
| **21 KRT total** | — | **3786/4688** (3849) | **-63** | **1525** / 1575 | **-50** | **2,243,586,726** | **-7.62%** | **6** | **147.60** / 506.54 | **151.65** | **PASS** |
| **All 29 total** | — | **6566/7523** (6647) | **-81** | **2810** / 2884 | **-74** | **3,168,305,039** | **-15.77%** | **6** | **336.57** / 830.63 | **342.57** | **PASS** |

## Thread scaling (`1t` / `8t` / `32t`) and per-phase breakdown (previewing Steps S9 and S10)

Measured on identical pre-exported DSNs with `--wide-batch` and default `--max-scratch-mb 2048` (note actual `workers` capped by scratch budget on large grids such as `video`). All 29 boards produced byte-identical `.ses` SHA-256 and exact expansion counts across `1`, `8`, and `32` threads.

### `video` (`workers`: 1t=1, 8t=4, 32t=4; `742,281,059` expansions)

| Phase | 1t (s) | 8t (s) | 32t (s) | `1t / 8t` | `1t / 32t` | Expansions |
|---|---:|---:|---:|---:|---:|---:|
| setup + static build | 0.931 | 0.929 | 0.919 | 1.00× | 1.01× | 0 |
| negotiation | 132.045 | 40.376 | 40.966 | 3.27× | 3.22× | 471,814,720 |
| endgame | 18.903 | 18.884 | 18.619 | 1.00× | 1.02× | 55,755,518 |
| second chance (+ cleanup 2nd chance) | 64.174 | 26.091 | 25.368 | 2.46× | 2.53× | 149,602,050 |
| repair | 0.000 | 0.000 | 0.000 | — | — | 0 |
| cleanup | 20.931 | 6.341 | 6.292 | 3.30× | 3.33× | 53,108,361 |
| via pair removal | 0.568 | 0.637 | 0.544 | 0.89× | 1.04× | 282,629 |
| layer-change reroute | 47.173 | 49.470 | 47.902 | 0.95× | 0.98× | 11,717,781 |
| smoothing | 0.134 | 0.147 | 0.144 | 0.92× | 0.93× | 0 |
| other (export/verify) | 0.049 | 0.058 | 0.052 | 0.84× | 0.94× | 0 |
| **Item 13 late phases (endgame+2nd+repair+cleanup)** | **104.008** | **51.316** | **50.279** | **2.03×** | **2.07×** | **258,465,929** |
| **all post-negotiation (+ via pair + layer-change + smooth)** | **151.883** | **101.570** | **98.869** | **1.50×** | **1.54×** | **270,466,339** |
| **router total** | **284.91** | **142.93** | **140.81** | **1.99×** | **2.02×** | **742,281,059** |

### `kit-dev-coldfire-xilinx_5213` (`workers`: 1t=1, 8t=8, 32t=9; `129,837,210` expansions)

| Phase | 1t (s) | 8t (s) | 32t (s) | `1t / 8t` | `1t / 32t` | Expansions |
|---|---:|---:|---:|---:|---:|---:|
| setup + static build | 0.491 | 0.483 | 0.520 | 1.02× | 0.94× | 0 |
| negotiation | 26.196 | 8.569 | 8.378 | 3.06× | 3.13× | 87,563,866 |
| endgame | 1.127 | 1.274 | 1.147 | 0.88× | 0.98× | 3,776,955 |
| second chance (+ cleanup 2nd chance) | 9.281 | 5.127 | 6.666 | 1.81× | 1.39× | 15,895,807 |
| repair | 2.379 | 1.581 | 1.901 | 1.51× | 1.25× | 3,033,959 |
| cleanup | 4.442 | 0.559 | 0.717 | 7.94× | 6.20× | 12,907,127 |
| via pair removal | 0.350 | 0.255 | 0.385 | 1.37× | 0.91× | 140,942 |
| layer-change reroute | 13.547 | 15.120 | 14.422 | 0.90× | 0.94× | 6,518,554 |
| smoothing | 0.052 | 0.054 | 0.052 | 0.97× | 1.02× | 0 |
| other (export/verify) | 0.015 | 0.015 | 0.016 | 0.99× | 0.96× | 0 |
| **Item 13 late phases (endgame+2nd+repair+cleanup)** | **17.230** | **8.541** | **10.431** | **2.02×** | **1.65×** | **35,613,848** |
| **all post-negotiation (+ via pair + layer-change + smooth)** | **31.180** | **23.970** | **25.289** | **1.30×** | **1.23×** | **42,273,344** |
| **router total** | **57.88** | **33.04** | **34.20** | **1.75×** | **1.69×** | **129,837,210** |

### Bottleneck summary for Steps S8, S9, and S10

- **Default `--max-scratch-mb 2048` caps worker concurrency on large grids:** on `video`, both `--threads 8` and `--threads 32` run only **`4` workers** (and `coldfire` caps at **`9` workers** at `32t`). Even at `4` workers, `video` negotiation scales **`3.27×`** (`132.05 s` -> `40.38 s`), so Step S9 (Item 12: `>= 5×` at 8t on `video`) will also need to check whether raising `--max-scratch-mb` unlocks all 8 workers.
- **Serial `layer-change reroute` (added in Step C6 `#157`) dominates post-negotiation time:** it runs serially on `ctx_[0]` (with `kViaReduceWorkCap = 12M` and `no_heur = true` Tier 2 push-aside swaps), taking **`47.90 s`** on `video` (`34.0%` of 32t router time) and **`14.42 s`** on `coldfire` (`42.2%` of 32t router time). Combined with serial `endgame` (`18.62 s` on `video`, `1.15 s` on `coldfire`), this caps whole-board `--wide-batch` speedup on `video` below the Step S8 `>= 3.00×` bar.

### All 29 boards: `1t` / `8t` / `32t` determinism and wall-time scaling

| Board | Suite | Workers (`1t/8t/32t`) | 1t wall (s) | 8t wall (s) | 32t wall (s) | `1t / 8t` | `1t / 32t` | `.ses` SHA-256 (prefix) | Exact `1t==8t==32t` |
|---|---|---:|---:|---:|---:|---:|---:|---|---|
| `ecc83-pp` | demos | 1/8/9 | 0.13 | 0.14 | 0.14 | 0.95× | 0.93× | `db4ccc615c96` | PASS |
| `interf_u` | demos | 1/8/32 | 10.43 | 5.89 | 6.27 | 1.77× | 1.66× | `f232cfd2fefb` | PASS |
| `pic_programmer` | demos | 1/8/32 | 1.24 | 0.95 | 1.02 | 1.31× | 1.22× | `107aa8a5a801` | PASS |
| `StickHub` | demos | 1/8/32 | 3.39 | 2.58 | 2.59 | 1.31× | 1.31× | `5891507bc092` | PASS |
| `multichannel_mixer-unrouted` | demos | 1/8/32 | 1.33 | 0.95 | 1.03 | 1.40× | 1.30× | `51c1531fc978` | PASS |
| `complex_hierarchy` | demos | 1/8/32 | 0.49 | 0.48 | 0.46 | 1.03× | 1.07× | `e2ba9b8d4fe4` | PASS |
| `kit-dev-coldfire-xilinx_5213` | demos | 1/8/9 | 58.06 | 33.35 | 34.52 | 1.74× | 1.68× | `d58f7e527085` | PASS |
| `video` | demos | 1/4/4 | 285.16 | 143.32 | 141.28 | 1.99× | 2.02× | `1621f77e11af` | PASS |
| `cap_chain` | krt | 1/4/4 | 0.12 | 0.13 | 0.14 | 0.92× | 0.88× | `e47d30e3761c` | PASS |
| `esp_prog` | krt | 1/8/17 | 0.32 | 0.31 | 0.30 | 1.04× | 1.07× | `c25af9e7a8af` | PASS |
| `fb_t2q_fresh` | krt | 1/8/32 | 40.91 | 15.81 | 14.16 | 2.59× | 2.89× | `65fd794f69e9` | PASS |
| `fb_t2q_human` | krt | 1/8/32 | 33.65 | 10.90 | 9.15 | 3.09× | 3.68× | `99166288f755` | PASS |
| `fb_t2q_pairs` | krt | 1/8/32 | 41.69 | 15.97 | 15.06 | 2.61× | 2.77× | `65fd794f69e9` | PASS |
| `fb_t2q_pairs2` | krt | 1/8/32 | 30.75 | 8.63 | 7.14 | 3.56× | 4.31× | `251834026643` | PASS |
| `flat_hierarchy` | krt | 1/8/14 | 2.41 | 2.08 | 2.09 | 1.16× | 1.15× | `4b195c91bff0` | PASS |
| `glasgow_revC` | krt | 1/8/32 | 87.04 | 55.88 | 54.97 | 1.56× | 1.58× | `393c439ab9ae` | PASS |
| `haasoscope_pro_max_test` | krt | 1/8/19 | 227.53 | 53.89 | 41.10 | 4.22× | 5.54× | `d627b04348f1` | PASS |
| `lvds_converter_dualclk` | krt | 1/8/14 | 0.50 | 0.46 | 0.51 | 1.09× | 0.99× | `56663faa1a17` | PASS |
| `orangecrab_ext_pll` | krt | 1/8/32 | 49.55 | 11.33 | 9.75 | 4.37× | 5.08× | `de71420dea8d` | PASS |
| `qfn_csi_underpad_diff` | krt | 1/4/4 | 0.37 | 0.37 | 0.36 | 1.01× | 1.03× | `c10228942541` | PASS |
| `qfn_diffpair_escape` | krt | 1/1/1 | 0.14 | 0.15 | 0.18 | 0.95× | 0.78× | `161ee78f642c` | PASS |
| `qfn_interior_pads` | krt | 1/2/2 | 0.15 | 0.16 | 0.17 | 0.92× | 0.90× | `949f6fa61885` | PASS |
| `qfn_underpad_coupling` | krt | 1/1/1 | 0.15 | 0.15 | 0.15 | 0.98× | 1.00× | `79f21e7192b4` | PASS |
| `rp2350_fpga_eensy_prePlane` | krt | 1/8/32 | 13.47 | 3.97 | 4.03 | 3.40× | 3.35× | `b236d36e3c5e` | PASS |
| `sonde_u` | krt | 1/8/26 | 0.51 | 0.45 | 0.47 | 1.14× | 1.07× | `39f5114ad71c` | PASS |
| `splitflap_driver` | krt | 1/8/32 | 3.39 | 2.19 | 2.29 | 1.55× | 1.48× | `a357d503f01a` | PASS |
| `tigard` | krt | 1/8/32 | 4.75 | 2.82 | 2.86 | 1.68× | 1.66× | `ae049e231b47` | PASS |
| `ulx3s` | krt | 1/8/32 | 133.38 | 31.90 | 24.99 | 4.18× | 5.34× | `68643fd3b4fa` | PASS |
| `watchy` | krt | 1/8/32 | 1.79 | 1.26 | 1.23 | 1.43× | 1.46× | `2f4d3deede1f` | PASS |
| **All 29 total** | — | — | **1032.81** | **406.47** | **378.40** | **2.54×** | **2.73×** | — | **29/29 PASS** |
