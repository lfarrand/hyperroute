# Relaxed Bit-Identical Wide-Batch GPU & CPU Investigation (2026-11-28)

After the bit-identical v0.1 GPU spike closed as a no-go ([docs/GPU_SPIKE.md](../../../../docs/GPU_SPIKE.md)), Lee directed the follow-up pivot:

> *"Let's try relaxing bit-identical matching for a GPU-native wide-batch router next"*

All speed measurements below were run on **StudyPC** (AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, 128 GB RAM, AMD Radeon RX 9070 XT `gfx1201`, Windows 11 Pro, KiCad 10.0.8, LLVM Clang 23.1.6 host + TheRock AMD Clang 24.0.0git `gfx1201` HIP DLL, `--large-pages`), with live host process checks before every run. Quality screens and 29-board KiCad 10.0.8 DRC checks also ran on macOS Apple Silicon and are labelled as such.

## Executive Verdict

1. **Algorithmic breakthrough — true Jacobi wide-batch (`self` own-stamp subtraction + `K=4` hash waves + wave-0 power-net co-scheduling + batched `second_chance` with parallel `forbid_retries` + batched `cleanup`):**
   - Relaxing bit-identical ordering unlocks **60–130+ independent nets per wave** (vs `1.46` nets/batch in sequential v0.1) while keeping **100% thread-count-independent and cross-OS determinism** (verified byte-identical SES across `16T / 24T / 32T` on Windows and `12T` on macOS).
   - On StudyPC in a **3-trial Latin-square interleaved benchmark on `video`** (`wb_cpu_t24` vs `scalar_1t`, same binary, same DSN, `--large-pages`), wide-batch CPU achieves:
     - **Whole `video`:** **`34.35 s [33.65–36.75]`** vs scalar **`129.40 s [129.03–135.21]`** (**`3.77×` faster**, every trial well under the **`≤ 41.997 s`** 3× target!)
     - **Negotiation:** **`15.43 s [15.09–16.25]`** vs **`84.19 s [83.86–88.22]`** (**`5.46×` faster**, well under `≤ 36.8 s`)
     - **Second chance:** **`5.40 s [5.30–6.07]`** vs **`23.74 s [23.73–24.47]`** (**`4.40×` faster**, well under `≤ 10.0 s`)
     - **Within-trial `neg + sc`:** **`20.83 s [20.39–22.32]`** vs **`107.93 s [107.59–112.69]`** (**`5.18×` faster**)
     - **Cleanup:** **`1.02 s [0.92–1.14]`** vs **`10.63 s [10.39–11.19]`** (**`10.4×` faster**)
     - **Quality & DRC:** **`1,352 / 1,458`** routed (**+5** over scalar `1,347 / 1,458`), **`0` new KiCad 10.0.8 DRC violations**, byte-identical SES across all 3 trials (`3749da4e5fd61f02...`).
   - Across **all 29 boards (8 KiCad demos + 21 KRT boards, 3 trials each = 87 StudyPC runs)**: **100% byte-deterministic** across all 87 runs, **`6,310` vs `6,229` routed connections (`+81` net connections!)**, total internal router time **`165.14 s`** vs `554.85 s` baseline (`3.36×` corpus-wide), and **`0` new StudyPC Windows KiCad 10.0.8 DRC violations on ALL 29/29 boards** ([results/studypc_win_kicad_8demos.json](results/studypc_win_kicad_8demos.json), [results/studypc_win_kicad_21krt.json](results/studypc_win_kicad_21krt.json); note macOS KiCad 10.0.8 flagged 1 `solder_mask_bridge` item on `ulx3s` `RP2` `B.Mask` graphic, while StudyPC Windows KiCad 10.0.8 reported `0` new violations on `ulx3s` and every other board).

2. **Hardware verdict — RX 9070 XT GPU wide-batch is a no-go vs 16-core Zen 5 9950X3D2 CPU on today's 29-board corpus:**
   - We built a full VRAM-resident RX 9070 XT HIP wavefront solver (`gpu_wb_solver.hip`, v1 → v4: static board uploaded once, dynamic maps synced once per wide wave for only `0.5–0.7 s` total, 1-label `uint64_t` `atomicMin`, 2-tier `near_q`/`far_q` queues, cached per-2D-site `via_check`, `hipMemsetAsync`, weighted A* `hw=1.35`, straggler `round_cap`+`exp_cap`, and concurrent heterogeneous `std::thread` GPU+CPU wave overlap).
   - **GPU-primary wide-batch (`v4_gpu_pure_hw135`, 0 TDR, 0 DRC, `11,462/14,980` accepted):** **`102.71 s`** whole `video`, **`73.97 s` negotiation** (`43.06 s` kernel + `23.53 s` CPU fallback) — **`4.2×` slower than 16T–24T Zen 5 CPU** on the same wide-batch algorithm.
   - **Concurrent heterogeneous RX 9070 XT + 24T CPU (`wb_hetero_rx9070xt`, interleaved 3 trials, `hw=1.35`, 0 TDR, `83%` GPU acceptance on small/medium nets):** **`43.03 s [40.22–46.38]`** whole `video`, **`19.45 s [19.20–20.07]` negotiation** — **disjointly slower than pure 24T CPU (`34.35 s [33.65–36.75]`, `neg 15.43 s [15.09–16.25]`) by `+8.68 s` whole / `+4.02 s` negotiation**, and non-deterministic when `exp_cap` truncates mid-search (because `near_min_f` races with concurrent `atomicMin(&dist[nlc])` updates).

## Why RX 9070 XT Loses to Zen 5 9950X3D2 Even With Wide Batches

`[gpu_trace]` profiling of 204 GPU batches (`868.18M` GPU expansions in `37.97 s` kernel time on `video`) quantified the exact hardware causes:

1. **Raw GPU throughput vs wasted band work:** On big uncapped wide batches (`64–194` jobs), RX 9070 XT achieved **`65–92.5 Mexp/s`** (~`2.5×` faster raw expansion rate than 16 Zen 5 cores at `37–43 Mexp/s`). However, GPU wavefront band relaxation (`band_w = 8–32`) performs **`2.3×–2.7×` more expansions per connection** than strict best-first CPU `RadixHeap` A*, completely cancelling the raw expansion-rate advantage.
2. **Severe straggler imbalance across 64 CUs:** Within a wide batch, round-count skew was **`9.13×` median (`22.99×` p90)** and expansion skew was **`6.25×` median (`36.07×` max)**; **91.2% of total GPU kernel time** (`34.6 s` of `38.0 s`) was spent in batches with stragglers hitting the round cap while 55–63 CUs sat idle. Single-CU straggler rate on RX 9070 XT was **`2.65 Mexp/s`** — essentially identical to **one** Zen 5 X3D core (`2.3–2.7 Mexp/s`), while requiring `2.3×` more expansions.
3. **Truncating stragglers shifts work back to CPU:** Capping `max_win <= 500k`, `round_cap = 350`, `exp_cap = 120k`, and offloading only small/medium nets (`hpwl <= 1200` cells, `<= 10` pads) to RX 9070 XT concurrently with 24T CPU eliminated all WDDM TDRs, yet the GPU's `5.1 s` kernel + `3.8 s` miss fallback + `0.7 s` sync was still slower than letting the 16 Zen 5 X3D cores route those small nets directly in `< 1.5 s`.
4. **What board size could flip GPU wide-batch positive:** Boards with **`≥ 1,000+` simultaneous independent small/medium nets per wave** (e.g., 5,000+ net server motherboards or multi-layer backplanes) bucketed by uniform window size so all 64+ CUs remain saturated with zero straggler stalls after 16+ CPU cores are already saturated.

## 1. StudyPC 3-Trial Latin-Square Interleaved Benchmark on `video`

Source JSON: [results/studypc_interleaved_video_3trial.json](results/studypc_interleaved_video_3trial.json).
All runs: StudyPC (`9950X3D2` + `RX 9070 XT gfx1201`), `--large-pages`, `--max-scratch-mb 16384`, identical `video.dsn` and project rules, Latin-square order (`r1: cpu/het/scalar`, `r2: het/scalar/cpu`, `r3: scalar/cpu/het`), live host process guard before every trial.

| Arm | Trial | Threads | Routed | Whole (s) | `neg` (s) | `sc` (s) | `neg + sc` (s) | `end` (s) | `cl` (s) | Exp (M) | SES SHA-256 (16) | KiCad 10.0.8 DRC |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|---:|
| `scalar_1t` | r1 | 1 | 1,347/1,458 | 129.03 | 83.86 | 23.73 | 107.59 | 10.28 | 10.63 | 715.03 | `761edb859a2be6eb` | 0 new |
| `scalar_1t` | r2 | 1 | 1,347/1,458 | 129.40 | 84.19 | 23.74 | 107.93 | 10.43 | 10.39 | 715.03 | `761edb859a2be6eb` | — |
| `scalar_1t` | r3 | 1 | 1,347/1,458 | 135.21 | 88.22 | 24.47 | 112.69 | 10.77 | 11.19 | 715.03 | `761edb859a2be6eb` | — |
| **`scalar_1t` median [range]** | — | **1** | **1,347/1,458** | **129.40 [129.03–135.21]** | **84.19 [83.86–88.22]** | **23.74 [23.73–24.47]** | **107.93 [107.59–112.69]** | **10.43 [10.28–10.77]** | **10.63 [10.39–11.19]** | **715.03** | **Deterministic** | **0 new** |
| `wb_cpu_t24` | r1 | 24 | 1,352/1,458 | 34.35 | 15.43 | 5.40 | 20.83 | 11.97 | 1.02 | 736.57 | `3749da4e5fd61f02` | 0 new |
| `wb_cpu_t24` | r2 | 24 | 1,352/1,458 | 33.65 | 15.09 | 5.30 | 20.39 | 11.78 | 0.92 | 736.57 | `3749da4e5fd61f02` | — |
| `wb_cpu_t24` | r3 | 24 | 1,352/1,458 | 36.75 | 16.25 | 6.07 | 22.32 | 12.75 | 1.14 | 736.57 | `3749da4e5fd61f02` | — |
| **`wb_cpu_t24` median [range]** | — | **24** | **1,352/1,458 (+5)** | **34.35 [33.65–36.75]** | **15.43 [15.09–16.25]** | **5.40 [5.30–6.07]** | **20.83 [20.39–22.32]** | **11.97 [11.78–12.75]** | **1.02 [0.92–1.14]** | **736.57** | **Deterministic** | **0 new** |
| `wb_hetero_rx9070xt` | r1 | 24+GPU | 1,344/1,458 | 43.03 | 19.20 | 9.88 | 29.08 | 11.55 | 1.86 | 811.72 | `e653ac04e85e4e53` | 0 new |
| `wb_hetero_rx9070xt` | r2 | 24+GPU | 1,337/1,458 | 46.38 | 20.07 | 9.24 | 29.31 | 14.70 | 1.81 | 806.34 | `9fa5464842a288bb` | — |
| `wb_hetero_rx9070xt` | r3 | 24+GPU | 1,349/1,458 | 40.22 | 19.45 | 6.80 | 26.25 | 12.05 | 1.30 | 735.35 | `5fea1906dd0c7c56` | — |
| **`wb_hetero_rx9070xt` median [range]** | — | **24+GPU** | **1,344 [1,337–1,349]** | **43.03 [40.22–46.38]** | **19.45 [19.20–20.07]** | **9.24 [6.80–9.88]** | **29.08 [26.25–29.31]** | **12.05 [11.55–14.70]** | **1.81 [1.30–1.86]** | **806.34** | **Non-deterministic** | **0 new** |

**Thread-count determinism verification on StudyPC ([results/studypc_k4_m14_co4_threads.json](results/studypc_k4_m14_co4_threads.json)):**
- `t=16`: `36.97 s` (`neg=15.73`, `end=12.03`, `sc=7.43`, `cl=1.26`), `ses=3749da4e5fd61f02`
- `t=24`: `36.59 s` (`neg=15.66`, `end=12.00`, `sc=7.15`, `cl=1.22`), `ses=3749da4e5fd61f02`
- `t=32`: `37.07 s` (`neg=15.85`, `end=11.93`, `sc=7.66`, `cl=1.03`), `ses=3749da4e5fd61f02`
- All three thread counts produced the **exact same 64-char SHA-256 session** (`3749da4e5fd61f02e4b44396c67e1472e8229b5a7f6a682a65dcb4ebfb98ee1b`) and matched the macOS 12T run.

## 2. Diagnostic GPU Screens & Ruled-Out Wide-Batch Variants on StudyPC

Source JSONs: [results/studypc_smoke_interfu.json](results/studypc_smoke_interfu.json), [results/studypc_v4_video.json](results/studypc_v4_video.json), [results/studypc_v4b_video.json](results/studypc_v4b_video.json).

- **RX 9070 XT GPU-primary v2 (`interf_u`):** `194/200`, `0` DRC, **100% byte-deterministic** (`ses=7aebb721d84508c9`), `1,578/1,578` (`100%`) GPU accepted, `13.10–13.12 s` vs `5.19 s` 16T CPU wide-batch (`2.5×` slower).
- **RX 9070 XT GPU-primary v3.1 (`video`, `round_cap=2000`, `band_w=32`):** `1,335/1,458`, `0` DRC, `111.98 s` (`neg=82.34 s`, `kern=40.26 s`, `fb=16.74 s`, WDDM TDR at batch 287 in Pass 14).
- **RX 9070 XT GPU-primary v4 (`video`, `hw=1.35`, `band_w=12`, `round_cap=600`, `exp_cap=250k`):** `1,341/1,458`, `0` DRC, **0 TDR across 333 batches / 14,980 jobs**, `102.71 s` (`neg=73.97 s`, `kern=43.06 s`, `fb=23.53 s`).
- **RX 9070 XT GAMER alternating coalesced X / Y+45° / Z sweeps (`search_gamer_kernel`, `HR_GPU_SOLVER=gamer`, zero atomics during sweeps, 100% byte-deterministic, [results/studypc_gamer_rx9070xt.json](results/studypc_gamer_rx9070xt.json)):**
  - `interf_u` (`s=10`): `192/200`, `0` new KiCad 10.0.8 DRC, **100% byte-deterministic** (`b31768ba6dc1a173`), `1,066/1,066` (`100%`) GPU accepted, `13.73–14.03 s` (`neg=5.27–5.28 s`, `kern=4.05–4.20 s`) vs `6.09 s` (`neg=0.96 s`) 24T CPU (`5.5×` slower in negotiation).
  - `video` GPU-primary `s=8`: `1,349/1,458` (+2), `0` new KiCad 10.0.8 DRC, `11,802/11,803` (`99.99%`) GPU accepted, **`98.64 s`** (`neg=76.40 s`, `kern=52.26 s`, `fb=17.28 s`, `sc=7.41 s`, `neg+sc=83.81 s`) — `4.95×` slower in negotiation than 24T CPU (`15.43 s`).
  - `video` GPU-primary `s=12`: `1,354/1,458` (+7), `0` new KiCad 10.0.8 DRC, `11,908/11,908` (`100%`) GPU accepted, **`109.72 s`** (`neg=85.91 s`, `kern=61.55 s`, `fb=17.54 s`, `sc=6.57 s`, `neg+sc=92.48 s`) — `5.57×` slower in negotiation than 24T CPU.
  - `video` concurrent heterogeneous `s=8` (2 runs): `1,343/1,458`, `0` new KiCad 10.0.8 DRC, **100% byte-deterministic** (`39f4b043e1e87ce5`), `1,359/1,359` (`100%`) GPU accepted, **`43.14–44.21 s`** (`neg=21.55–22.15 s`, `kern=8.88–9.16 s`, `sc=5.73–5.75 s`, `neg+sc=27.28–27.90 s`) — still `+6.1–6.7 s` slower in negotiation (`+8.8–9.9 s` whole) than pure 24T CPU (`34.35 s`, `neg=15.43 s`). Because GAMER visits every cell in the 3D fine window on each sweep (`8–12 × n_cells`), it performs `~10×` more cell updates than octile-guided `RadixHeap` A*, confirming `docs/LITERATURE.md` ("published gains are large where the grid is coarse and modest where it is fine").
- **Batched endgame (`HR_BATCH_ENDGAME`) and independent-set clipped endgame (`HR_IS_ENDGAME=16`):** Both ruled out — `HR_BATCH_ENDGAME` lost 125 connections (`1,222/1,458`), and `HR_IS_ENDGAME=16` regressed endgame (`20.63 s` vs `12–14 s`) and lost 17 connections (`1,331/1,458`) due to window-clip fallbacks. Keep `settle_conflicts` sequential.

## 3. StudyPC 29-Board Qualification of `wb_cpu_t24` (3 Trials × 29 Boards = 87 Runs)

Source JSONs: [results/studypc_all29_wb_cpu_3trial.json](results/studypc_all29_wb_cpu_3trial.json), [results/studypc_win_kicad_8demos.json](results/studypc_win_kicad_8demos.json), [results/studypc_win_kicad_21krt.json](results/studypc_win_kicad_21krt.json), [results/mac_all29_drc.json](results/mac_all29_drc.json).
Baseline column: newest StudyPC default-settings records (`bench/history/pc/0013_...json` and `bench/history/krt-boards/0006_...json`, note those `bench.py` times include process startup on sub-second boards, while `wb_cpu_t24` is `report["seconds"]`). **All 29/29 boards were 100% byte-deterministic across all 3 StudyPC trials and passed fresh StudyPC Windows KiCad 10.0.8 DRC with `0` new violations on all 29/29 boards.**

| Board | Routed (`Δ` vs base) | KiCad 10.0.8 DRC (Win / Mac) | `wb_cpu_t24` StudyPC Median [Min–Max] (s) | Base PC (s) | Ratio | `neg` med (s) | `sc` med (s) | `neg+sc` med (s) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `StickHub` | 223/226 (-1) | 0 / 0 | 1.23 [1.21–1.30] | 1.74 | 1.42× | 0.52 | 0.22 | 0.73 |
| `cap_chain` | 4/4 (+0) | 0 / 0 | 0.01 [0.01–0.01] | 0.24 | — | 0.00 | 0.00 | 0.00 |
| `complex_hierarchy` | 112/112 (+0) | 0 / 0 | 0.23 [0.21–0.26] | 0.51 | 2.18× | 0.16 | 0.00 | 0.16 |
| `ecc83-pp` | 20/20 (+0) | 0 / 0 | 0.01 [0.01–0.01] | 0.23 | — | 0.01 | 0.00 | 0.01 |
| `esp_prog` | 45/46 (+0) | 0 / 0 | 0.16 [0.16–0.18] | 0.48 | 3.00× | 0.14 | 0.00 | 0.14 |
| `fb_t2q_fresh` | 110/139 (-1) | 0 / 0 | 8.46 [8.20–8.51] | 24.18 | 2.86× | 1.91 | 0.82 | 2.73 |
| `fb_t2q_human` | 112/139 (-3) | 0 / 0 | 6.54 [6.51–6.64] | 21.67 | 3.31× | 1.97 | 1.14 | 3.11 |
| `fb_t2q_pairs` | 110/139 (-1) | 0 / 0 | 8.71 [8.70–9.04] | 23.65 | 2.72× | 1.88 | 0.91 | 2.82 |
| `fb_t2q_pairs2` | 112/139 (+1) | 0 / 0 | 6.96 [6.93–7.09] | 27.38 | 3.94× | 1.57 | 0.87 | 2.45 |
| `flat_hierarchy` | 127/127 (+0) | 0 / 0 | 1.42 [1.39–1.49] | 2.13 | 1.50× | 0.94 | 0.00 | 0.94 |
| `glasgow_revC` | 716/879 (+59) | 0 / 0 | 10.32 [10.01–10.63] | 47.72 | 4.62× | 6.59 | 1.90 | 8.48 |
| `haasoscope_pro_max_test` | 253/544 (-3) | 0 / 0 | 16.63 [16.40–17.11] | 37.71 | 2.27× | 9.89 | 2.10 | 11.96 |
| `interf_u` | 194/200 (-4) | 0 / 0 | 6.09 [6.03–6.18] | 10.57 | 1.74× | 0.96 | 1.05 | 2.03 |
| `kit-dev-coldfire-xilinx_5213` | 522/534 (+4) | 0 / 0 | 21.02 [20.42–21.36] | 45.49 | 2.16× | 5.76 | 3.55 | 9.30 |
| `lvds_converter_dualclk` | 54/54 (+0) | 0 / 0 | 0.21 [0.18–0.25] | 0.52 | 2.48× | 0.18 | 0.00 | 0.18 |
| `multichannel_mixer-unrouted` | 160/160 (+0) | 0 / 0 | 0.48 [0.47–0.55] | 0.96 | 2.02× | 0.37 | 0.00 | 0.37 |
| `orangecrab_ext_pll` | 486/740 (-7) | 0 / 0 | 5.70 [5.61–5.79] | 36.81 | 6.46× | 3.35 | 1.63 | 4.98 |
| `pic_programmer` | 125/125 (+0) | 0 / 0 | 0.75 [0.75–0.76] | 1.42 | 1.88× | 0.56 | 0.00 | 0.56 |
| `qfn_csi_underpad_diff` | 4/4 (+0) | 0 / 0 | 0.13 [0.13–0.14] | 0.42 | 3.17× | 0.06 | 0.00 | 0.06 |
| `qfn_diffpair_escape` | 1/1 (+0) | 0 / 0 | 0.00 [0.00–0.01] | 0.30 | — | 0.00 | 0.00 | 0.00 |
| `qfn_interior_pads` | 3/3 (+0) | 0 / 0 | 0.01 [0.01–0.01] | 0.24 | — | 0.00 | 0.00 | 0.00 |
| `qfn_underpad_coupling` | 0/0 (+0) | 0 / 0 | 0.00 [0.00–0.00] | 0.28 | — | 0.00 | 0.00 | 0.00 |
| `rp2350_fpga_eensy_prePlane` | 158/241 (+18) | 0 / 0 | 8.24 [8.04–8.57] | 16.67 | 2.02× | 0.96 | 0.36 | 1.32 |
| `sonde_u` | 66/66 (+0) | 0 / 0 | 0.18 [0.17–0.18] | 0.46 | 2.62× | 0.11 | 0.00 | 0.11 |
| `splitflap_driver` | 201/201 (+0) | 0 / 0 | 1.20 [1.18–1.26] | 3.21 | 2.67× | 1.05 | 0.00 | 1.05 |
| `tigard` | 280/311 (+19) | 0 / 0 | 4.94 [4.87–5.04] | 8.09 | 1.64× | 1.39 | 0.58 | 1.98 |
| `ulx3s` | 603/831 (-5) | 0 / 1* | 16.64 [16.26–16.94] | 87.30 | 5.25× | 6.70 | 0.95 | 7.65 |
| `video` | 1,352/1,458 (+5) | 0 / 0 | 38.02 [37.80–38.05] | 152.67 | 4.02× | 16.17 | 7.77 | 23.94 |
| `watchy` | 157/192 (+0) | 0 / 0 | 0.87 [0.85–0.89] | 1.80 | 2.08× | 0.68 | 0.07 | 0.75 |
| **Total (29 boards)** | **6,310 vs 6,229 (+81)** | **29/29 Win (28/29 Mac)** | **165.14 s** | **554.85 s** | **3.36×** | — | — | — |

\* `ulx3s` macOS-only DRC item: `solder_mask_bridge` between `Segment of RP2 on B.Mask` and `Pad 2 [+2V5] of RP2 on B.Cu` (`0` copper violations). StudyPC Windows KiCad 10.0.8 reported **`0` new violations** on `ulx3s` and on all 29/29 boards ([results/studypc_win_kicad_21krt.json](results/studypc_win_kicad_21krt.json)).

## 4. Non-Maze-Search GPU Falsification (Warm-Start Oracle & 29-Board Phase Budget)

To test whether a GPU can help **outside** per-net maze search (e.g., GPU PDHG multi-commodity flow global routing, GPU U-Net / Flow-Matching congestion prediction, GPU obstacle rasterization/distance fields, or GPU post-processing), we ran two upper-bound checks:

1. **22-run omniscient `hist_ + init_pres` warm-start oracle on `video` (Mac 12T screen, zero GPU time charged; [results/mac_oracle_hist_warmstart.json](results/mac_oracle_hist_warmstart.json)):**
   We dumped the exact converged pass-14 `hist_` array from `wb_cpu` (`ctrl_14p`: `1,352/1,458`, `endC = 209`, `736.57M` exp, `42.63 s` on Mac: `neg 23.19`, `end 9.32`, `sc 7.48`) and re-loaded it at Pass 0 at full `1×1` resolution (exact omniscient upper bound) and block-averaged `8×8` / `16×16` coarse grids (exact upper bound for GPU PDHG dual prices or GPU neural congestion predictors), sweeping scale (`0.5–4.0`), `max_iterations` (`3–8`), and accelerated initial `pres` (`HR_INIT_PRES = 2, 5, 10`):
   - **Exact `1×1` oracle (`fine_s1.0_m5`):** fastest run (`28.76 s`, `neg 8.60`, `end 8.62`, `sc 8.83`), but **lost 8 connections** (`1,344/1,458`, `endC = 235`) and still only reached `1.48×` at zero GPU cost. The only `1×1` run reaching scalar quality (`fine_s1_p10_m5`, `1,347/1,458`, `-5` vs control) took **`38.75 s`** (`1.10×`, `end 13.82`, `sc 11.76`).
   - **Coarse `8×8` oracle (PDHG / U-Net upper bound):** best 5-pass quality (`c8_s2_p5_m5`, `1,350/1,458`) took **`39.83 s`** (`1.07×`, `neg 10.44`, `end 11.13`, `sc 13.25`); the only coarse run matching `1,352/1,458` (`c8_s4.0_m8`) took **`43.27 s`** (**1.5% slower** than cold start, `neg 16.93`, `end 15.03`).
   - **Coarse `16×16` oracle:** `1,342–1,351/1,458`, `35.82–59.61 s` (`c16_s4.0_m8`: `59.61 s`, `+40%` slower, `end 25.83 s`).
   - **Mechanism:** `hist_` encodes fine micro-channel arbitration tied to live `count_` trajectories. Stopping negotiation early (`5–8` passes vs `14`) leaves `220–255` unresolved `endC` conflict nets instead of `209`, pushing work straight into sequential `endgame` (`9.32 s → 11.1–25.8 s`) and `second_chance` (`7.48 s → 8.8–13.3 s`). Even a free omniscient coarse congestion predictor cannot meaningfully speed up whole `video`.
2. **29-board StudyPC phase budget (`bench/history/pc/0013` + `krt-boards/0006`):**
   - `static build` (obstacle rasterization + clearance maps): **`0.59 s`** on `video`, **`2.54 s`** summed across all 29 boards (`1.5%` of `wb_cpu_t24`'s `165.14 s`) — GPU rasterization cannot move the needle.
   - `smoothing` (`0.25 s`) + `export` (`0.06 s`) + `verify` (`0.03 s`): **`0.34 s`** total across all 29 boards (`0.2%`).
   - `repair` (`~51 s` of `165.14 s` on `wb_cpu_t24`): sequential single-net rip-up/undo (`batch_size = 1`, `src/router_repair.cpp`) — not GPU-parallel (though multi-threading on CPU is a candidate for a future CPU item).
3. **Parallel Deep Research ([parallel_deep_research_gpu.md](parallel_deep_research_gpu.md), `ultra` run `trun_1cf2e1023a8342cfb9ca66476ebc2230`, 15 citations 2022–2026) & empirical Rank 1 / Rank 2 falsification ([results/mac_endgame_repair_profile.json](results/mac_endgame_repair_profile.json), [results/mac_repair_oracle_replay.json](results/mac_repair_oracle_replay.json)):**
   An independent literature audit confirmed no published 2019–2026 GPU algorithm beats the `34.35 s` 24T CPU baseline on today's 2–6 layer `~1,500`-connection PCBs, and recommended instrumenting `endgame` and `repair` plus running a free joint-choice oracle to bound its top two remaining candidates — Rank 1 (joint alternative-route selection / LNS, e.g., `DRoute` TCAD 2026 / `FastFourierSAT` AAAI 2025) and Rank 2 (GPU embedded geometric conflict joins, e.g., `PDRC` DAC 2024 / `RayJoin` ICS 2024). Measuring `settle_conflicts` and `repair_round` across `video` and the four heaviest repair boards (`coldfire`, `ulx3s`, `fb_t2q_pairs`, `rp2350`) killed both GPU hypotheses on today's corpus:
   - **Rank 2 (embedded GPU geometry) falsified:** `stamp_net` + `introduced_conflicts` / `conflicts_in_box` / `clean_since` took only **`0.19%–1.2%` of total board time** (`video` `endgame`: `188.2 ms` / `9,442.4 ms` = `2.0%` of endgame, `0.44%` of board; `ulx3s` repair: `0.8%`; `fb_t2q_pairs` repair: `0.3%`; `rp2350` repair: `0.4%`; `coldfire` repair: `2.5%`).
   - **Rank 1 (GPU joint conflict-set selection) falsified on `video` `endgame`:** **`94.9%`** of `video` `endgame` (`8,956.5 ms` of `9,442.4 ms`, `61.93M` of `62.65M` expansions) is accepted single-pass A* searches (`trimmed = 0`, `clashes = 0`, only `7` rejected attempts taking `105.3 ms` = `1.1%` — a `< 0.15 s` oracle ceiling vs the `3.0 s` stop rule).
   - **Executed free repair oracle replay confirms a CPU parallelism win, not a GPU discrete solver:** Across the four heaviest repair boards, `87.9%–98.6%` of `repair` is A* search (`reroute`) across only `11–157` attempts (`2.0–5.1` average blockers), with **`75.3%–100.0%`** spent on failed `try_rip_up` attempts. Replaying those four boards with a zero-cost winning-attempt oracle (`mac_repair_oracle_replay.json`) cut combined `repair` time from `20.52 s` to `2.88 s` (**`7.1×`**) and combined board time from `44.54 s` to `29.04 s` (**`1.53×`**, `rp2350` `3.20×`, `fb_t2q_pairs` `1.68×`, `ulx3s` `1.51×`, `coldfire` `1.23×`) while gaining **+3 routed connections** (`coldfire` `522→523`, `fb_t2q_pairs` `110→112`) by preserving `extra_left()` budget for `cleanup second chance`. Because `11–157` attempts are far below GPU crossover (`~1,000–3,000` simultaneously active conflicting connections / `8k–48k` candidates), this gain belongs to multi-threaded CPU repair in the separate wide-batch CPU follow-up PR.

## Files in This Directory

- [screen_jacobi.py](screen_jacobi.py) — Stage 1 Jacobi wave-splitting & own-stamp quality screen.
- [parallel_wb.py](parallel_wb.py) — Zero-memory `own_stamp` parallel CPU wide-batch (`K` hash waves, `CO_POWER`, `MIN_NETS`, batched `second_chance` with parallel `forbid_retries`, batched `cleanup`).
- [gpu_wb_abi.h](gpu_wb_abi.h), [gpu_wb_host.hpp](gpu_wb_host.hpp), [gpu_wb_solver.hip](gpu_wb_solver.hip), [gpu_wb_build.py](gpu_wb_build.py) — VRAM-resident RX 9070 XT HIP wavefront solver (v1–v4) + GAMER alternating X/Y+45°/Z sweep kernel + concurrent heterogeneous GPU+CPU host integration.
- [studypc_wb_eval.py](studypc_wb_eval.py) — Guarded StudyPC evaluation, Latin-square interleaved benchmark, 29-board qualification, and fresh KiCad 10.0.8 DRC verifier.
- [parallel_deep_research_gpu.md](parallel_deep_research_gpu.md) — Independent Parallel Deep Research (`ultra`) literature review of 2019–2026 non-standard GPU routing paradigms.
- [results/](results/) — Raw StudyPC and Mac JSON results (`studypc_interleaved_video_3trial.json`, `studypc_all29_wb_cpu_3trial.json`, `studypc_win_kicad_8demos.json`, `studypc_win_kicad_21krt.json`, `studypc_gamer_rx9070xt.json`, `studypc_k4_m14_co4_threads.json`, `studypc_v4_video.json`, `studypc_v4b_video.json`, `studypc_smoke_interfu.json`, `mac_all29_drc.json`, `mac_oracle_hist_warmstart.json`, `mac_endgame_repair_profile.json`, `mac_repair_oracle_replay.json`).
