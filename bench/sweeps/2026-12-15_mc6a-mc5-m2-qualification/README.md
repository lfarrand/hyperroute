# Exclusive-Slot Step M2 PC Qualification: PR #199 (Step MC6(a), All 29 Boards) and PR #200 (Step MC5, `--wide-batch` 4 Heavy Boards) (2026-12-15)

Exclusive-slot PC qualification under the Step M2 [PC timing protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol) on Lee's Ryzen 9 9950X3D2 (`2026-12-15`), comparing two open performance PRs against `origin/main` (`340bbf01`):
1. **Block 1 — PR #199 (Step MC6(a): Zen 5 AVX-512 / AVX2 SoA Exact-Copper Clearance, `f8afab15`)** across **all 29 benchmark boards** (8 KiCad demos + 21 KRT corpus boards, default routing `--threads 32`, 3 alternating rounds `AB / BA / AB`) plus **`--wide-batch`** on `kit-dev-coldfire-xilinx_5213` and `video`.
2. **Block 2 — PR #200 (Step MC5: Single-CCD `Q=8` Sharded-Ownership Parallel A\*, `51b9d1a7`)** under **`--wide-batch --threads 32`** (default `2 GiB`) on `kit-dev-coldfire-xilinx_5213`, `ulx3s`, `glasgow_revC`, and `video`, with full per-phase timing, fresh KiCad `10.0.8` DRC/connectivity scoring, `1t == 8t == 32t` determinism verification, and default-mode bit-identity check.

Raw sanitized telemetry for all **210 timed runs** plus **8 determinism/identity runs** and **KiCad 10.0.8 DRC** (zero local paths): [results.json](results.json).

## Executive Verdicts

- **PR #199 (Step MC6(a) — Zen 5 AVX-512 / AVX2 SoA Exact-Copper Clearance, `f8afab15`):** **REJECT**
  - **Bit-identity (`29/29` default + `2/2` `--wide-batch`):** **PASS** — `100%` exact normalized `.ses` SHA-256 and exact expansion equality across all **186 timed runs** (`28/29` also match `pc/0018` / `krt-boards/0011` expansions identically; `watchy` sits at `5,139,178` on both `main` and `mc6a` after Step S7 `#191`).
  - **End-to-end speed vs `>= 10%` kill bar (default, all 29 boards):** **FAIL** — **`0 / 29` boards resolve faster**, `29 / 29` `not resolved`, `0 / 29` resolved slower. Sum of per-board medians: 8 demos **`331.97 s -> 326.79 s`** (**`-1.56%`**, `1.016×`), 21 KRT **`444.60 s -> 481.20 s`** (**`+8.23%`**, `0.924×`, inflated by a mid-block R2 thermal/boost shift on `haasoscope` and `glasgow_revC`), all 29 boards **`776.57 s -> 807.99 s`** (**`+4.05%`**, `0.961×`; per-round 29-board sums: R1 `+2.04%`, R2 `+3.88%`, R3 `-2.49%`). Every heavy board (`>= 10 s`) sits within roughly **`-2.5%` to `+2.4%`** paired median delta (`video` default `-2.48%` / paired `-2.27%`, `ulx3s` `-3.14%` / paired `-1.16%`, `haasoscope` R3 paired `-1.29%`, `glasgow_revC` R3 paired `-1.78%`).
  - **`--wide-batch` check (`coldfire`, `video`):** `kit-dev-coldfire-xilinx_5213` resolves **`faster` at `-3.44%`** (`12.958 s -> 12.513 s`, `1.036×`, `3/3` wins, well below `10%`); `video` is **`+6.36%` `not resolved`** (`56.206 s -> 59.782 s`).
  - **Why:** Post-S1/S3/MC3b, exact-copper bucket scans are a small slice of whole-board time on these boards (96.1% of buckets hold `<= 8` entries where the scalar loop is already L1-resident), so SoA slab indirection and runtime dispatch claw back most of the `2.5×–6.3×` micro-kernel win. Revisit only if much larger/denser boards with high bucket occupancy (`n >= 16`) make exact-copper clearance a dominant profiler phase.

- **PR #200 (Step MC5 — Single-CCD `Q=8` Sharded-Ownership Parallel A\*, `51b9d1a7`):** **REJECT**
  - **DRC, determinism, and default-mode isolation:** **PASS** — **`0` new KiCad 10.0.8 DRC violations** and `0` class-width issues across all 4 tested boards (`coldfire`, `ulx3s`, `glasgow_revC`, `video`); **`1t == 8t == 32t` bit-identical** on both `coldfire` (`311d3025a80f`, `122,384,530` exp) and `video` (`9c94a6e52589`, `871,885,330` exp); default routing (`--wide-batch` OFF) on `coldfire` is `100%` bit-identical to `main`.
  - **End-to-end speed (`--wide-batch --threads 32`, 4 heavy boards):** **FAIL (`0 / 4` boards resolve faster)** — `coldfire` `14.208 -> 14.509 s` (`+2.12%`, paired `-1.14%`, `not resolved`), `ulx3s` `26.644 -> 23.165 s` (paired `-0.24%`, `not resolved`), `glasgow_revC` `46.719 -> 46.522 s` (`-0.42%`, paired `+0.67%`, `not resolved`), `video` **`55.167 -> 54.246 s`** (**`-0.920 s` / `-1.67%`**, paired **`-0.66%`**, `1.017×`, **`not resolved`**).
  - **Per-phase smoking gun & quality trade-off on `video`:** While MC5 speeds up `endgame` by **`1.26×`** (`12.186 -> 9.646 s`, **`-2.539 s`**) — as well as `ulx3s` `endgame` `1.46×` (`-0.551 s`) and `glasgow_revC` `endgame` `1.44×` (`-0.151 s`) — its `bend_cost = 0.25` arrival-direction tie-break divergence alters `endgame` paths (`+1.00M` exp), pushing **`+12.58M` extra expansions (`+14.13%`, `+37` searches) and `+2.400 s` (`7.883 -> 10.283 s`, `0.77×`) into `second chance`** and **losing `-3` KiCad-verified connections on `video`** (`1,420/1,458` -> **`1,417/1,458`**, `847 -> 821` vias). The `+2.400 s` `second chance` slowdown completely cancels the `-2.539 s` `endgame` speedup, leaving virtually zero net wall-clock gain (`-0.92 s`, `not resolved`) at a `-3`-connection cost.
  - **Scaling outlook (`AGENTS.md`):** Design C's lock-free `Q=8` single-CCD sharded engine (`3.15×–3.23×` pure A\* on `1M–2.5M`-expansion searches, strict `1t == 8t == 32t` determinism) remains a promising foundation for future 6–16-layer / 5,000+-net boards where multi-million-expansion solo searches dominate total wall time, **provided** (a) backward-heuristic rekey (~30% serial share) is also parallelized and (b) arrival-direction tie-break divergence is fixed so `second chance` does not regress completion or expansions. On today's boards, merging PR #200 trades `-3` connections on `video` for zero resolved wall-time gain.

## Environment, Provenance, and Step M2 / M3 Protocol Checks

- **Base (`main`) commit:** `340bbf013a91e88d5ff492afb14b247930821c87` (`origin/main`)
- **Candidate 1 (`mc6a`, PR `#199`) commit:** `f8afab15612adb0e59b6c18075fd5fdf152f233c` (`origin/step-mc6a-avx512-soa-exact-clearance`)
- **Candidate 2 (`mc5`, PR `#200`) commit:** `51b9d1a7d1a7f470265fb36a91e452fc58bb1816` (`origin/step-mc5-single-ccd-parallel-astar`)
- **Compiler & flags:** `AMD clang version 24.0.0git (ROCm/llvm-project 522f87a2aede45bb5060a6a1972ac45945c07138)`, `Ninja Release (-O3 -DNDEBUG -std=c++20 -Wall -Wextra -Wpedantic -ffp-contract=off, KR_BUILD_TESTS=OFF)`; `mc6a` SIMD TUs verified with `-mavx2` (`exact_copper_simd_avx2.cpp`) and `-mavx2 -mavx512f -mavx512dq -mavx512vl` (`exact_copper_simd_avx512.cpp`); built outside the clone.
- **Binaries:** `main` `3,702,272` B (`sha256: d4c4ac1aafe3a315...`); `mc6a` `3,701,760` B (`sha256: 23fa0c10cbe587d0...`); `mc5` `3,760,640` B (`sha256: 08c714caced059e1...`).
- **Host:** Lee's PC — `AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors, dual 96 MiB 3D V-Cache CCDs), 128 GB RAM, Windows 11 Pro`, KiCad `10.0.8`.
- **Page mode:** ordinary pages (no `--large-pages`); verified `large_pages.status == "off"` and `large_pages.requested == false` on **`210 / 210`** timed runs.
- **Slot state:** `exclusive` — zero competing router, compiler, build, or KiCad processes pre and post every timed block (`competing_pre == []`, `competing_post == []`).
- **Main-thread pinning (Step M3):** `--pin-main-cpu 20` (Core `10`, CCD`1`, mask `0x100000`, L3 `100,663,296` B). Live affinity audit across all `210` timed runs: **`17,602 / 17,602`** `main_mask_ok == true`, and **`236,859`** worker checks (`worker_all_full == true` on `0xffffffff` for all `main` and `mc6a` runs; on `mc5_wb`, regular wide-batch workers stayed `0xffffffff` while MC5's `SingleCcdPool` intentionally pinned its 7 single-CCD helpers to the other 7 physical cores on CCD`1`: CPUs `16, 18, 22, 24, 26, 28, 30`).
- **Power plan & sleep guard:** `Power Scheme GUID: 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c  (High performance)`, AC power (`ACLineStatus = 1`), `STANDBYIDLE = 0`, `HIBERNATEIDLE = 0` verified unchanged pre & post all 7 timed blocks; `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held throughout. Max per-run `|wall - monotonic|` drift: **`0.0037 s`**.

| Block | Scope | Runs | Elapsed (s) | Wall vs Monotonic Drift (s) | Competing pre / post | Power pre == post | Uptime pre -> post (s) | Commit / Phys pre -> post |
|---|---|---:|---:|---:|---|---|---:|---:|
| `block1_demos_7` | Block 1A: MC6a vs main, 7 non-video demos (default) | 42 | 262.9 | -0.0034 | `[]` / `[]` | YES | 119508 -> 119772 | 0.5855 -> 0.5854 |
| `block1_demos_video` | Block 1B: MC6a vs main, `video` (default) | 6 | 1737.0 | -0.0223 | `[]` / `[]` | YES | 121004 -> 122742 | 0.6012 -> 0.6036 |
| `block1_krt_fast` | Block 1C: MC6a vs main, 13 fast KRT boards (default) | 78 | 95.8 | -0.0012 | `[]` / `[]` | YES | 119400 -> 119497 | 0.5837 -> 0.5849 |
| `block1_krt_med` | Block 1D: MC6a vs main, 5 medium KRT boards (default) | 30 | 758.8 | -0.0099 | `[]` / `[]` | YES | 120232 -> 120992 | 0.5963 -> 0.5952 |
| `block1_krt_heavy` | Block 1E: MC6a vs main, 3 heavy KRT boards (default) | 18 | 1936.5 | -0.0248 | `[]` / `[]` | YES | 122756 -> 124693 | 0.6048 -> 0.5935 |
| `block1_wb` | Block 1F: MC6a vs main, `coldfire` & `video` (`--wide-batch`) | 12 | 437.6 | -0.0057 | `[]` / `[]` | YES | 119784 -> 120222 | 0.5848 -> 0.5957 |
| `block2_mc5` | Block 2: MC5 vs main, 4 heavy boards (`--wide-batch`) | 24 | 877.9 | -0.0114 | `[]` / `[]` | YES | 124778 -> 125656 | 0.5916 -> 0.5906 |

## 1. Block 1 — PR #199 (Step MC6(a): Zen 5 AVX-512 / AVX2 SoA) vs `origin/main` — Verdict: **REJECT**

### 1A. All 29 Benchmark Boards (Default Routing, `--threads 32`, `--pin-main-cpu 20`, Ordinary Pages, 3 Alternating Rounds `AB / BA / AB`)

| Suite | Board | `main` med `[min..max]` (s) | Spread | `mc6a` med `[min..max]` (s) | Spread | Δ (s) | Δ (%) | Paired med (%) | Speedup | Wins | Range Verdict | Expansions | `.ses` SHA-256 | Exact Match |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---:|---:|---|---|
| demos | `ecc83-pp` | **0.251** `[0.244..0.260]` | 6.29% | **0.249** `[0.237..0.263]` | 10.39% | -0.002 | -0.72% | -2.67% | 1.007× | 2/3 | not resolved | 51,955 | `db4ccc615c96` | **YES** |
| demos | `interf_u` | **4.601** `[4.598..4.880]` | 6.14% | **4.557** `[4.506..4.934]` | 9.38% | -0.044 | -0.95% | -0.88% | 1.010× | 2/3 | not resolved | 28,873,633 | `3ec72ccca8ec` | **YES** |
| demos | `pic_programmer` | **1.307** `[1.289..1.353]` | 4.90% | **1.291** `[1.181..1.314]` | 10.28% | -0.017 | -1.27% | -2.89% | 1.013× | 3/3 | not resolved | 6,681,417 | `b3836ac4c496` | **YES** |
| demos | `StickHub` | **1.069** `[1.039..1.109]` | 6.53% | **1.086** `[1.057..1.182]` | 11.49% | +0.017 | +1.58% | +1.76% | 0.984× | 0/3 | not resolved | 3,355,339 | `7d1794313c53` | **YES** |
| demos | `multichannel_mixer-unrouted` | **0.818** `[0.794..0.945]` | 18.50% | **0.829** `[0.798..0.946]` | 17.85% | +0.011 | +1.34% | +0.50% | 0.987× | 0/3 | not resolved | 3,242,262 | `cf61466f8190` | **YES** |
| demos | `complex_hierarchy` | **0.466** `[0.436..0.467]` | 6.56% | **0.452** `[0.442..0.454]` | 2.61% | -0.014 | -3.05% | -2.66% | 1.031× | 2/3 | not resolved | 1,026,405 | `f649c76c2055` | **YES** |
| demos | `kit-dev-coldfire-xilinx_5213` | **32.716** `[32.678..37.368]` | 14.33% | **34.803** `[32.336..35.838]` | 10.06% | +2.087 | +6.38% | -1.16% | 0.940× | 2/3 | not resolved | 119,400,347 | `e12344b274b1` | **YES** |
| demos | `video` | **290.737** `[269.262..294.274]` | 8.60% | **283.517** `[282.487..284.149]` | 0.59% | -7.220 | -2.48% | -2.27% | 1.025× | 2/3 | not resolved | 1,170,228,205 | `b3e7b0a092ac` | **YES** |
| krt | `cap_chain` | **0.273** `[0.254..0.297]` | 15.92% | **0.276** `[0.263..0.310]` | 17.09% | +0.004 | +1.32% | +3.59% | 0.987× | 0/3 | not resolved | 3,252 | `e47d30e3761c` | **YES** |
| krt | `esp_prog` | **0.364** `[0.352..0.374]` | 6.15% | **0.371** `[0.339..0.375]` | 9.58% | +0.006 | +1.70% | +0.13% | 0.983× | 1/3 | not resolved | 879,998 | `e92db19fe7cb` | **YES** |
| krt | `fb_t2q_fresh` | **28.942** `[25.103..30.853]` | 19.87% | **28.794** `[24.759..28.829]` | 14.14% | -0.148 | -0.51% | -1.37% | 1.005× | 3/3 | not resolved | 170,116,771 | `3140c091ad8e` | **YES** |
| krt | `fb_t2q_human` | **18.901** `[18.607..21.529]` | 15.46% | **20.035** `[18.125..20.708]` | 12.89% | +1.133 | +6.00% | -2.59% | 0.943× | 2/3 | not resolved | 137,800,373 | `2b58f52f3fc0` | **YES** |
| krt | `fb_t2q_pairs` | **28.297** `[25.200..29.197]` | 14.13% | **27.845** `[24.963..28.879]` | 14.06% | -0.452 | -1.60% | -1.09% | 1.016× | 3/3 | not resolved | 170,116,771 | `3140c091ad8e` | **YES** |
| krt | `fb_t2q_pairs2` | **22.085** `[19.756..22.456]` | 12.22% | **22.070** `[19.465..22.667]` | 14.51% | -0.016 | -0.07% | -0.07% | 1.001× | 2/3 | not resolved | 133,770,757 | `208e80657831` | **YES** |
| krt | `flat_hierarchy` | **1.955** `[1.890..1.980]` | 4.58% | **1.837** `[1.806..1.969]` | 8.87% | -0.118 | -6.04% | -4.44% | 1.064× | 2/3 | not resolved | 5,596,203 | `f4364db63b7d` | **YES** |
| krt | `glasgow_revC` | **55.167** `[54.791..63.284]` | 15.40% | **64.810** `[53.816..64.905]` | 17.11% | +9.643 | +17.48% | +2.41% | 0.851× | 1/3 | not resolved | 313,134,509 | `56ba043b3721` | **YES** |
| krt | `haasoscope_pro_max_test` | **166.028** `[165.656..193.170]` | 16.57% | **194.798** `[163.516..197.557]` | 17.48% | +28.770 | +17.33% | +2.27% | 0.852× | 1/3 | not resolved | 793,277,408 | `135b0d848e8b` | **YES** |
| krt | `lvds_converter_dualclk` | **0.459** `[0.418..0.491]` | 16.05% | **0.418** `[0.386..0.423]` | 8.75% | -0.041 | -8.93% | -14.00% | 1.098× | 2/3 | not resolved | 1,533,836 | `56663faa1a17` | **YES** |
| krt | `orangecrab_ext_pll` | **28.986** `[28.698..32.255]` | 12.27% | **29.273** `[28.752..30.299]` | 5.29% | +0.287 | +0.99% | -0.81% | 0.990× | 2/3 | not resolved | 188,678,835 | `41d90b8fbfc3` | **YES** |
| krt | `qfn_csi_underpad_diff` | **0.325** `[0.309..0.327]` | 5.60% | **0.328** `[0.323..0.361]` | 11.46% | +0.003 | +0.95% | +6.08% | 0.991× | 1/3 | not resolved | 1,511,055 | `c10228942541` | **YES** |
| krt | `qfn_diffpair_escape` | **0.237** `[0.234..0.242]` | 3.28% | **0.240** `[0.236..0.247]` | 4.50% | +0.003 | +1.09% | +1.09% | 0.989× | 0/3 | not resolved | 4 | `161ee78f642c` | **YES** |
| krt | `qfn_interior_pads` | **0.236** `[0.235..0.240]` | 1.82% | **0.239** `[0.238..0.240]` | 0.67% | +0.003 | +1.06% | +0.76% | 0.990× | 1/3 | not resolved | 38 | `949f6fa61885` | **YES** |
| krt | `qfn_underpad_coupling` | **0.239** `[0.235..0.240]` | 2.05% | **0.238** `[0.200..0.244]` | 18.53% | -0.001 | -0.29% | -0.71% | 1.003× | 2/3 | not resolved | 0 | `79f21e7192b4` | **YES** |
| krt | `rp2350_fpga_eensy_prePlane` | **5.943** `[5.676..6.183]` | 8.52% | **5.810** `[5.761..5.891]` | 2.24% | -0.133 | -2.24% | -2.24% | 1.023× | 2/3 | not resolved | 37,683,553 | `58b7f80e344c` | **YES** |
| krt | `sonde_u` | **0.402** `[0.389..0.429]` | 9.95% | **0.403** `[0.400..0.415]` | 3.82% | +0.001 | +0.20% | -0.67% | 0.998× | 2/3 | not resolved | 1,178,302 | `ae3d0852637e` | **YES** |
| krt | `splitflap_driver` | **1.837** `[1.782..1.972]` | 10.34% | **2.044** `[1.967..2.220]` | 12.38% | +0.207 | +11.27% | +12.56% | 0.899× | 0/3 | not resolved | 8,994,962 | `e2119ce64959` | **YES** |
| krt | `tigard` | **2.573** `[2.548..2.818]` | 10.52% | **2.537** `[2.427..2.671]` | 9.65% | -0.035 | -1.37% | -0.40% | 1.014× | 2/3 | not resolved | 14,475,797 | `3f0be2bb97fd` | **YES** |
| krt | `ulx3s` | **80.346** `[76.190..92.211]` | 19.94% | **77.821** `[75.332..91.144]` | 20.32% | -2.524 | -3.14% | -1.16% | 1.032× | 3/3 | not resolved | 444,669,175 | `1d1885670433` | **YES** |
| krt | `watchy` | **1.008** `[0.979..1.020]` | 4.08% | **1.014** `[0.960..1.045]` | 8.35% | +0.006 | +0.60% | +2.45% | 0.994× | 1/3 | not resolved | 5,139,178 | `db3bc733c917` | **YES** |

### 1B. Suite Totals (Sum of Per-Board Medians & Per-Round 29-Board Sums)

| Suite | Boards | `main` Wall Sum (s) | `mc6a` Wall Sum (s) | Δ Wall (s) | Δ Wall (%) | Speedup | `main` Router Sum (s) | `mc6a` Router Sum (s) | Δ Router (%) | Verdicts (faster / not res / slower) | Bit-Identical |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|---|
| 8 KiCad Demos | 8 | 331.97 | 326.79 | -5.18 | -1.56% | 1.016× | 329.95 | 324.74 | -1.58% | 0 / 8 / 0 | **8/8 PASS** |
| 21 KRT Corpus | 21 | 444.61 | 481.20 | +36.60 | +8.23% | 0.924× | 440.18 | 476.56 | +8.26% | 0 / 21 / 0 | **21/21 PASS** |
| **All 29 Boards** | 29 | 776.57 | 807.99 | +31.41 | +4.05% | 0.961× | 770.12 | 801.30 | +4.05% | 0 / 29 / 0 | **29/29 PASS** |

Per-round 29-board total wall time (`AB / BA / AB`):
- **Round 1 (`main` -> `mc6a`):** `797.92 s` -> `814.20 s` (`+16.28 s` / `+2.04%`)
- **Round 2 (`mc6a` -> `main`):** `780.37 s` -> `810.64 s` (`+30.27 s` / `+3.88%`)
- **Round 3 (`main` -> `mc6a`):** `780.15 s` -> `760.70 s` (`-19.45 s` / `-2.49%`)

*Variance note on `block1_krt_heavy`:* Both `main` and `mc6a` shifted downward by ~14–16% between Round 1 (`haasoscope` `193.17` / `197.56 s`, `ulx3s` `92.21` / `91.14 s`) and Round 3 (`haasoscope` `165.66` / `163.52 s`, `ulx3s` `76.19` / `75.33 s`), with the transition occurring mid-Round 2 between `mc6a` and `main` on `haasoscope` (`194.80 s` vs `166.03 s`) and `glasgow_revC` (`64.91 s` vs `55.17 s`). That mid-block shift explains why the unpaired median sum for 21 KRT reads `+8.23%`, while Round 3 (both arms in the settled fast level) shows paired deltas of only **`-1.29%`** (`haasoscope`), **`-1.78%`** (`glasgow_revC`), and **`-1.13%`** (`ulx3s`). Even in the cleanest settled round, MC6(a) is a ~1%–2.5% effect, nowhere near the `>= 10%` kill bar.

### 1C. PR #199 (MC6(a)) under `--wide-batch --threads 32` (Default `2 GiB`, `coldfire` & `video`, 3 Alternating Rounds)

| Board | `main_wb` med `[min..max]` (s) | Spread | `mc6a_wb` med `[min..max]` (s) | Spread | Δ (s) | Δ (%) | Paired med (%) | Speedup | Wins | Range Verdict | Expansions | `.ses` SHA-256 | Exact Match |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|---:|---|---|
| `kit-dev-coldfire-xilinx_5213` | **12.958** `[12.659..13.158]` | 3.85% | **12.513** `[12.489..12.623]` | 1.07% | -0.445 | -3.44% | -3.62% | 1.036× | 3/3 | **faster** | 122,358,192 | `311d3025a80f` | **YES** |
| `video` | **56.206** `[56.159..56.617]` | 0.82% | **59.782** `[55.981..63.370]` | 12.36% | +3.575 | +6.36% | +6.36% | 0.940× | 1/3 | **not resolved** | 859,756,527 | `52be1eaef843` | **YES** |

**PR #199 (MC6(a)) Verdict: REJECT.** Bit-identity is spotless (`29/29` default + `2/2` `--wide-batch`), and there are `0` resolved slowdowns, but end-to-end gain is only `~1%–3.4%` (`0/29` default boards resolved faster, `-1.56%` on 8 demos, `coldfire --wide-batch` `-3.44%`, `video --wide-batch` `+6.36%` `not resolved`), falling well short of the `>= 10%` kill bar.

## 2. Block 2 — PR #200 (Step MC5: Single-CCD `Q=8` Sharded Parallel A\*) vs `origin/main` under `--wide-batch` — Verdict: **REJECT**

### 2A. Whole-Board Wall-Clock Comparison (`--wide-batch --threads 32`, Default `2 GiB`, `--pin-main-cpu 20`, 3 Alternating Rounds `AB / BA / AB`)

| Board | `main_wb` med `[min..max]` (s) | Spread | `mc5_wb` med `[min..max]` (s) | Spread | Δ (s) | Δ (%) | Paired med (%) | Speedup | Wins | Range Verdict | Eff. Cores (`main -> mc5`) | CPU % (`main -> mc5`) | Peak WS / PF `mc5` (MiB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|---:|---:|---:|
| `kit-dev-coldfire-xilinx_5213` | **14.208** `[12.937..14.880]` | 13.68% | **14.509** `[12.790..14.520]` | 11.93% | +0.302 | +2.12% | -1.14% | 0.979× | 2/3 | **not resolved** | 3.70 -> 3.74 | 11.6% -> 11.7% | 2703 / 2773 |
| `ulx3s` | **26.644** `[22.969..27.197]` | 15.87% | **23.165** `[22.914..27.256]` | 18.74% | -3.479 | -13.06% | -0.24% | 1.150× | 2/3 | **not resolved** | 9.46 -> 10.64 | 29.6% -> 33.3% | 3050 / 3144 |
| `glasgow_revC` | **46.719** `[45.483..57.125]` | 24.92% | **46.522** `[46.379..57.506]` | 23.92% | -0.197 | -0.42% | +0.67% | 1.004× | 1/3 | **not resolved** | 8.06 -> 8.06 | 25.2% -> 25.2% | 2178 / 2232 |
| `video` | **55.167** `[54.606..58.853]` | 7.70% | **54.246** `[53.115..55.384]` | 4.18% | -0.920 | -1.67% | -0.66% | 1.017× | 2/3 | **not resolved** | 4.86 -> 5.16 | 15.2% -> 16.1% | 4285 / 4530 |

*Variance note on Block 2 (`ulx3s` & `glasgow_revC`):* Both `main_wb` and `mc5_wb` shifted upward together in Round 3 on `ulx3s` (`26.64 / 27.26 s`, paired `+2.30%`) and `glasgow_revC` (`57.13 / 57.51 s`, paired `+0.67%`) vs Round 1 (`22.97 / 22.91 s` and `45.48 / 46.52 s`); interleaved pairing cleanly resolves this (`-0.24%` and `+0.67%` paired medians, both `not resolved`).

### 2B. Per-Phase Median Seconds (`main_wb` vs `mc5_wb`)

| Board | Phase | `main_wb` (s) | `mc5_wb` (s) | Δ (s) | Ratio (`main / mc5`) |
|---|---|---:|---:|---:|---:|
| `kit-dev-coldfire-xilinx_5213` | `negotiate_total` | 9.321 | 9.228 | -0.093 | 1.01× |
| `kit-dev-coldfire-xilinx_5213` | **`endgame`** | 0.183 | 0.154 | -0.029 | 1.19× |
| `kit-dev-coldfire-xilinx_5213` | **`second chance`** | 0.209 | 0.218 | +0.009 | 0.96× |
| `kit-dev-coldfire-xilinx_5213` | `repair` | 0.197 | 0.201 | +0.003 | 0.98× |
| `kit-dev-coldfire-xilinx_5213` | `cleanup` | 0.406 | 0.458 | +0.051 | 0.89× |
| `kit-dev-coldfire-xilinx_5213` | `cleanup second chance` | 0.113 | 0.137 | +0.024 | 0.83× |
| `kit-dev-coldfire-xilinx_5213` | `layer-change reroute` | 2.777 | 2.947 | +0.170 | 0.94× |
| `ulx3s` | `negotiate_total` | 11.654 | 10.731 | -0.924 | 1.09× |
| `ulx3s` | **`endgame`** | 1.744 | 1.194 | -0.551 | 1.46× |
| `ulx3s` | **`second chance`** | 4.643 | 3.747 | -0.896 | 1.24× |
| `ulx3s` | `repair` | 5.000 | 4.455 | -0.545 | 1.12× |
| `ulx3s` | `cleanup` | 0.382 | 0.328 | -0.053 | 1.16× |
| `ulx3s` | `cleanup second chance` | 0.725 | 0.719 | -0.006 | 1.01× |
| `ulx3s` | `layer-change reroute` | 1.437 | 1.399 | -0.038 | 1.03× |
| `glasgow_revC` | `negotiate_total` | 8.051 | 7.952 | -0.100 | 1.01× |
| `glasgow_revC` | **`endgame`** | 0.491 | 0.341 | -0.151 | 1.44× |
| `glasgow_revC` | **`second chance`** | 10.705 | 10.905 | +0.200 | 0.98× |
| `glasgow_revC` | `repair` | 15.624 | 16.249 | +0.625 | 0.96× |
| `glasgow_revC` | `cleanup` | 10.071 | 9.932 | -0.139 | 1.01× |
| `glasgow_revC` | `cleanup second chance` | 0.111 | 0.107 | -0.004 | 1.03× |
| `glasgow_revC` | `layer-change reroute` | 1.221 | 1.166 | -0.055 | 1.05× |
| `video` | `negotiate_total` | 21.286 | 21.179 | -0.107 | 1.00× |
| `video` | **`endgame`** | 12.186 | 9.646 | -2.539 | 1.26× |
| `video` | **`second chance`** | 7.883 | 10.283 | +2.400 | 0.77× |
| `video` | `cleanup` | 1.216 | 1.232 | +0.015 | 0.99× |
| `video` | `cleanup second chance` | 1.487 | 1.148 | -0.338 | 1.29× |
| `video` | `layer-change reroute` | 8.889 | 8.607 | -0.282 | 1.03× |

**Why `video` gains `-2.54 s` in `endgame` yet only `-0.92 s` (`not resolved`) end-to-end:**
- `negotiate 1..20` expansions are `100%` identical between `main_wb` and `mc5_wb`.
- `endgame` drops from `12.186 s` to **`9.646 s`** (`-2.539 s`, **`1.26×`**; `61,492,103 -> 62,492,932` exp, `606 -> 610` searches).
- Because MC5's sharded parallel A\* changes equal-cost `bend_cost = 0.25` arrival-direction ties, subsequent `second chance` jumps from `89,021,547` expansions (`813` searches, `7.883 s`) to **`101,601,787` expansions (`+12,580,240` / `+14.13%`, `850` searches, `10.283 s`, `+2.400 s` / `0.77×`)**, erasing virtually the entire `endgame` saving and finishing with **`-3` fewer routed connections** (`1,417/1,458` vs `1,420/1,458`).

### 2C. Fresh KiCad `10.0.8` DRC, Routed Counts, Vias, and Expansions (`main_wb` vs `mc5_wb`)

| Board | `main_wb` KiCad Routed | `mc5_wb` KiCad Routed | Δ Routed | Vias (`main -> mc5`) | Track mm (`main -> mc5`) | Expansions (`main -> mc5`, Δ%) | New DRC (`main -> mc5`) | Class-Width Issues | `.ses` Match |
|---|---|---|---|---:|---:|---:|---:|---:|---|
| `kit-dev-coldfire-xilinx_5213` | 533/534 (99.81%) | **533/534** (99.81%) | **+0** | 249 -> 249 | 8045.2 -> 8045.2 | 122,358,192 -> 122,384,530 (+0.02%) | 0 -> **0** | 0 | same (`311d3025a80f`) |
| `ulx3s` | 686/827 (82.95%) | **686/827** (82.95%) | **+0** | 250 -> 250 | 4553.1 -> 4552.7 | 636,497,627 -> 636,275,837 (-0.03%) | 0 -> **0** | 0 | DIFF (`6fbe36c7a845` -> `f9a944250ecb`) |
| `glasgow_revC` | 738/811 (91.00%) | **738/811** (91.00%) | **+0** | 270 -> 270 | 3546.3 -> 3546.3 | 350,606,501 -> 350,647,299 (+0.01%) | 0 -> **0** | 0 | same (`c40bfb92221a`) |
| `video` | 1420/1458 (97.39%) | **1417/1458** (97.19%) | **-3** | 847 -> 821 | 31399.6 -> 31026.9 | 859,756,527 -> 871,885,330 (+1.41%) | 0 -> **0** | 0 | DIFF (`52be1eaef843` -> `9c94a6e52589`) |

### 2D. Determinism (`1t == 8t == 32t`) and Default-Mode (`--wide-batch` OFF) Bit-Identity

| Check | Board | `1t` | `8t` | `32t` | Expansions | `.ses` SHA-256 | Verdict |
|---|---|---:|---:|---:|---:|---|---|
| `mc5 --wide-batch` `1t==8t==32t` | `kit-dev-coldfire-xilinx_5213` | 30.59 s | 12.38 s | 12.96 s | 122,384,530 | `311d3025a80f` | **PASS** |
| `mc5 --wide-batch` `1t==8t==32t` | `video` | 197.24 s | 59.26 s | 54.95 s | 871,885,330 | `9c94a6e52589` | **PASS** |
| Default mode (`--wide-batch` OFF) `mc5 == main` | `kit-dev-coldfire-xilinx_5213` | — | — | `main` vs `mc5` | 119,400,347 | `e12344b274b1` | **PASS** |

**PR #200 (MC5) Verdict: REJECT.** Despite clean `0` new KiCad 10.0.8 DRC, exact `1t == 8t == 32t` determinism, default-mode bit-identity, and real `endgame` phase speedups (`1.26×` `video`, `1.46×` `ulx3s`, `1.44×` `glasgow_revC`), PR #200 achieves **`0 / 4` resolved end-to-end speedups** and **regresses `video` by `-3` connections** (`1,420 -> 1,417/1,458`) while adding `+12.58M` expansions (`+2.40 s`) to `second chance`.

## 3. Block 2 Per-Round Chronological Runs (`main_wb` vs `mc5_wb`, All 24 Timed Runs)

| R | Board | Arm | Wall (s) | Router (s) | Neg (s) | Endgame (s) | 2nd Chance (s) | LCR (s) | CPU (s) | Peak PF (MiB) | Drift (s) | `.ses` SHA-256 |
|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 1 | `kit-dev-coldfire-xilinx_5213` | `main_wb` | 12.937 | 12.487 | 8.365 | 0.166 | 0.188 | 2.536 | 47.53 | 2767 | -0.0002 | `311d3025a80f` |
| 1 | `kit-dev-coldfire-xilinx_5213` | `mc5_wb` | 12.790 | 12.403 | 8.302 | 0.139 | 0.195 | 2.519 | 47.36 | 2789 | -0.0002 | `311d3025a80f` |
| 1 | `ulx3s` | `main_wb` | 22.969 | 22.515 | 10.629 | 1.610 | 3.627 | 1.216 | 240.27 | 3126 | -0.0003 | `6fbe36c7a845` |
| 1 | `ulx3s` | `mc5_wb` | 22.914 | 22.485 | 10.694 | 1.166 | 3.661 | 1.240 | 243.92 | 3144 | -0.0003 | `f9a944250ecb` |
| 1 | `glasgow_revC` | `main_wb` | 45.483 | 45.144 | 8.051 | 0.471 | 10.044 | 1.221 | 370.89 | 2242 | -0.0006 | `c40bfb92221a` |
| 1 | `glasgow_revC` | `mc5_wb` | 46.522 | 46.193 | 7.892 | 0.341 | 10.427 | 1.166 | 390.58 | 2232 | -0.0006 | `c40bfb92221a` |
| 1 | `video` | `main_wb` | 54.606 | 54.100 | 21.259 | 12.259 | 7.883 | 8.889 | 265.27 | 4515 | -0.0007 | `52be1eaef843` |
| 1 | `video` | `mc5_wb` | 54.246 | 53.729 | 21.179 | 9.646 | 10.530 | 8.607 | 279.70 | 4508 | -0.0007 | `9c94a6e52589` |
| 2 | `video` | `mc5_wb` | 55.384 | 54.867 | 21.648 | 10.154 | 10.283 | 9.154 | 285.72 | 4530 | -0.0007 | `9c94a6e52589` |
| 2 | `video` | `main_wb` | 55.167 | 54.671 | 21.286 | 12.186 | 8.153 | 9.078 | 267.83 | 4502 | -0.0007 | `52be1eaef843` |
| 2 | `glasgow_revC` | `mc5_wb` | 46.379 | 46.009 | 7.952 | 0.334 | 10.905 | 1.154 | 374.06 | 2234 | -0.0006 | `c40bfb92221a` |
| 2 | `glasgow_revC` | `main_wb` | 46.719 | 46.367 | 7.802 | 0.491 | 10.705 | 1.173 | 376.73 | 2255 | -0.0006 | `c40bfb92221a` |
| 2 | `ulx3s` | `mc5_wb` | 23.165 | 22.701 | 10.731 | 1.194 | 3.747 | 1.399 | 249.59 | 3146 | -0.0003 | `f9a944250ecb` |
| 2 | `ulx3s` | `main_wb` | 27.197 | 26.709 | 12.166 | 1.744 | 4.921 | 1.437 | 256.52 | 3137 | -0.0003 | `6fbe36c7a845` |
| 2 | `kit-dev-coldfire-xilinx_5213` | `mc5_wb` | 14.509 | 14.104 | 9.326 | 0.154 | 0.221 | 2.947 | 55.08 | 2773 | -0.0002 | `311d3025a80f` |
| 2 | `kit-dev-coldfire-xilinx_5213` | `main_wb` | 14.208 | 13.827 | 9.321 | 0.183 | 0.209 | 2.777 | 53.23 | 2739 | -0.0002 | `311d3025a80f` |
| 3 | `kit-dev-coldfire-xilinx_5213` | `main_wb` | 14.880 | 14.440 | 9.512 | 0.184 | 0.217 | 3.156 | 55.02 | 2777 | -0.0002 | `311d3025a80f` |
| 3 | `kit-dev-coldfire-xilinx_5213` | `mc5_wb` | 14.520 | 14.123 | 9.228 | 0.163 | 0.218 | 2.978 | 54.25 | 2772 | -0.0002 | `311d3025a80f` |
| 3 | `ulx3s` | `main_wb` | 26.644 | 26.133 | 11.654 | 1.908 | 4.643 | 1.511 | 252.05 | 3138 | -0.0003 | `6fbe36c7a845` |
| 3 | `ulx3s` | `mc5_wb` | 27.256 | 26.782 | 12.276 | 1.287 | 4.856 | 1.424 | 263.98 | 3144 | -0.0004 | `f9a944250ecb` |
| 3 | `glasgow_revC` | `main_wb` | 57.125 | 56.741 | 9.680 | 0.497 | 14.459 | 1.374 | 407.64 | 2253 | -0.0007 | `c40bfb92221a` |
| 3 | `glasgow_revC` | `mc5_wb` | 57.506 | 57.113 | 9.938 | 0.348 | 13.796 | 1.647 | 413.23 | 2220 | -0.0007 | `c40bfb92221a` |
| 3 | `video` | `main_wb` | 58.853 | 58.277 | 25.778 | 12.067 | 7.853 | 8.600 | 296.70 | 4494 | -0.0008 | `52be1eaef843` |
| 3 | `video` | `mc5_wb` | 53.115 | 52.609 | 21.053 | 9.426 | 10.268 | 8.319 | 272.84 | 4540 | -0.0007 | `9c94a6e52589` |
