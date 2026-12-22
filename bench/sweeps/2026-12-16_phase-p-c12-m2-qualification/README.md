# Exclusive-Slot Step M2 PC Qualification: Phase P (MC7, MC8), `main` `--parallel-astar`, and Step C12 Across All 29 Boards (2026-12-16)

Exclusive-slot PC qualification under the Step M2 [PC timing protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol) on Lee's Ryzen 9 9950X3D2 (`2026-12-16`), using fresh KiCad `10.0.9` `pcbnew` SWIG DSN exports and KiCad `10.0.9` DRC across four qualification blocks:
1. **Block 1 — Step MC7 (Item 79, `#211` `c88f3d31`):** `c88f3d31~1` (`10426192`) vs `c88f3d31` under `--wide-batch --parallel-astar` on `kit-dev-coldfire-xilinx_5213` and `video` (3 alternating rounds `AB / BA / AB` + `--profile-searches 25` diagnostic).
2. **Block 2 — Step MC8 (Item 80, `#213` `4b9bb85c`):** `4b9bb85c~1` (`c88f3d31`) vs `4b9bb85c` across **all 8 KiCad demos** under `--wide-batch` (3 alternating rounds, exact SHA-256 and expansion identity).
3. **Block 3 — Current `main` (`90aaee99`) Default vs `--parallel-astar`:** across **all 8 KiCad demos** (3 alternating rounds + full KiCad `10.0.9` SWIG DRC scoring against `pc/0026`).
4. **Block 4 — Step C12 (Item 87, `#226` `405da094`) on `main` (`90aaee99`):** full **29-board** KiCad `10.0.9` SWIG functional/DRC qualification across all 4 C12 configurations (`--via-renegotiate`, `--prune-unroutable`, `--pass-rollback`, and combined = **116 KiCad round-trips** vs `pc/0026` & `krt-boards/0019`), **`1t == 32t` determinism** on 6 boards (4 demos + 2 KRT movers), and 3-round interleaved Step M2 A/B on `kit-dev-coldfire-xilinx_5213` and `video`.

Sanitized summary JSONs (zero local paths):
- [mc7_summary.json](mc7_summary.json)
- [mc8_summary.json](mc8_summary.json)
- [main_parallel_astar_summary.json](main_parallel_astar_summary.json)
- [c12_29boards_summary.json](c12_29boards_summary.json)
- [c12_ab_summary.json](c12_ab_summary.json)

## Executive Verdicts

- **Step MC7 (Item 79, `#211` `c88f3d31` — Parallel `Q=8` FineBackwardHeuristic, Monotonic Cache, SIMD Tile Relaxation): `MISSES KILL BAR` (`0/2` resolved faster; `2/2` `.ses` SHA-256 bit-identical; harmless opt-in infrastructure behind `--parallel-astar`)**
  - **Bit-identity (`2/2`):** `100%` identical `.ses` SHA-256 on both `kit-dev-coldfire-xilinx_5213` (`98211b85dc6b`, `531/534`, `228` vias) and `video` (`610be2698a91`, `1,416/1,458`, `896` vias); tiny `+0.008%` (`+14,623` exp) on `coldfire` and `+0.002%` (`+16,648` exp) on `video` from monotonic B=4 cache hits altering heuristic activation counts without changing any routed path.
  - **Speed vs Item 79 kill bar (`>= 2.0x` backward-heuristic build speedup or `>= 20%` solo `>= 100K` wall-time reduction on top of MC5):** **FAIL** — `kit-dev-coldfire-xilinx_5213` `26.606 s [26.013..32.124]` -> `28.887 s [28.744..33.251]` (`+8.57%`, paired `+8.57%`, `0.921x`, `0/3` wins, **`not resolved`**); `video` `70.639 s [69.623..75.116]` -> `67.032 s [66.965..70.018]` (`-5.11%`, paired `-3.82%`, `1.054x`, `3/3` wins, **`not resolved`**). Even restricting to `video`'s solo-heavy late phases (`endgame` `9.518 -> 9.112 s` [`1.04x`, `-4.27%`] + `second chance` `20.426 -> 18.293 s` [`1.12x`, `-10.45%`], combined `29.944 -> 27.404 s` [`-8.48%`, `1.09x`]), the reduction sits well below the `>= 20%` solo kill bar. On `coldfire`, `endgame` moves `0.507 -> 0.485 s` (`1.04x`), while `repair` shifts `11.545 -> 13.245 s` (`0.87x`). Because MC7 is already merged behind opt-in `--parallel-astar` with `100%` SHA-256 parity and zero default-mode impact, retaining it as infrastructure for future `4x-16x` larger boards is safe, but Item 79 does **not** meet its kill criterion on today's boards.

- **Step MC8 (Item 80, `#213` `4b9bb85c` — Two-CCD Spatial Job Ownership / ForkGraph Pattern): `MISSES >= 8% KILL BAR` (`0/8` resolved faster; `8/8` `100%` bit-identical)**
  - **Bit-identity (`8/8`):** **PASS** — `100%` exact normalized `.ses` SHA-256 and exact expansion equality on all 8 KiCad demos across all 48 timed runs (`0` differences).
  - **End-to-end speed vs Item 80 kill bar (`>= 8%` resolved Step M2 interleaved speedup on `video` `--wide-batch`):** **FAIL (`0/8` resolved faster, `8/8` `not resolved`, `0/8` resolved slower)** — `video` `67.112 s [57.244..69.031]` -> `65.284 s [63.777..67.632]` (`-2.72%`, paired `-2.03%`, `1.028x`, `2/3` wins, **`not resolved`**); `kit-dev-coldfire-xilinx_5213` `29.789 s [25.958..31.630]` -> `27.826 s [26.031..31.219]` (`-6.59%`, paired `+4.80%`, `1.071x`, `1/3` wins, **`not resolved`**). Sum of 8-demo medians: `103.303 s -> 99.455 s` (`-3.848 s` / **`-3.72%`**, `1.039x`; router sum `100.996 -> 97.061 s`, `-3.90%`).
  - **Harness interaction found:** MC8's `ScopeMainPin` temporarily sets the primary thread's affinity mask from `0x100000` (CPU 20) to `0x0000ffff` (CCD0) during spatial waves and pins worker threads to `0x0000ffff` / `0xffff0000`, which triggers `tools/ab_bench.py --pin-main-cpu 20`'s strict `worker_masks == {0xffffffff}` and `main_mask == 0x100000` audit (`affinity audit failed`). That should be reconciled in a small follow-up (`ab_bench.py` CCD-aware audit or preserving CPU 20 on main). On future `4x-16x` boards with hundreds of concurrent jobs per wave, ForkGraph CCD locality remains worth re-measuring; on today's 8 demos it does not clear the `>= 8%` resolved bar.

- **Current `main` (`90aaee99`) `--parallel-astar` (8 Demos + KiCad `10.0.9` DRC): `KEEP AS OPT-IN` (First Resolved `video` Speedup with `+0` Routed Delta & `0/8` New DRC)**
  - **Quality & DRC (`8/8`):** **`0 / 8` new KiCad `10.0.9` DRC violations**, `0` class-width issues, **`2,803 / 2,835` (`98.9%`) routed — exact `+0` match to `pc/0026` on ALL 8/8 demos** (`video` `1,432/1,458`, `coldfire` `534/534`, `multichannel_mixer` `160/160`), total vias `1,461 -> 1,461` (`coldfire` `359 -> 363`, `video` `923 -> 919`).
  - **Speed (`8/8`):** **`video` resolves `faster` at `80.417 s [79.583..81.132]` -> `74.369 s [72.163..75.686]` (`-6.048 s` / `-7.52%`, paired `-7.52%`, `1.081x`, `3/3` wins, non-overlapping ranges!)**, driven by `endgame` `13.810 -> 9.699 s` (**`-4.111 s`, `1.42x`**) and `second chance` `14.764 -> 13.425 s` (**`-1.338 s`, `1.10x`**) with `-7.25M` (`-0.73%`) fewer total expansions. `kit-dev-coldfire-xilinx_5213` is `29.382 -> 29.529 s` (`+0.50%`, `0.995x`, `not resolved`; `endgame` `1.42x` offset by `negotiate_total` `+0.647 s`). Sum of 8-demo medians: `116.483 s -> 110.664 s` (`-5.819 s` / **`-5.00%`**, `1.053x`). Keep opt-in (do not promote to default until KRT 21-board parity is qualified and `coldfire` overhead is eliminated).

- **Step C12 (Item 87, `#226` `405da094` — All 29 Boards, `0/116` New KiCad `10.0.9` DRC, `6/6` `1t == 32t` Determinism PASS):**
  - **`--via-renegotiate` -> `DROP`:** Triggered `41` attempts (`17` fallbacks to `1.6x`) across 24 boards, achieving **`0` commits and `0` vias removed (`3,172 -> 3,172`, `+0`)**, `+0` routed (`6,735/7,523`), and **`+3.08%` wasted expansions (`+157.2M` exp; up to `+34.3%` on `esp_prog`)** with `0` resolved speedup (`coldfire` `-1.19%` `not resolved`, `video` `+1.67%` `not resolved`). HyperRoute's existing Item 16 passes (`cleanup` + `via pair removal` + `layer-change reroute`) already harvest all strict reductions this pass targets.
  - **`--pass-rollback` -> `PROMOTE CANDIDATE` (KEEP as opt-in now; candidate for default promotion in a dedicated PR):** **`+7` KiCad-verified routed connections** (`6,735 -> 6,742 / 7,523`: `haasoscope_pro_max_test` `334 -> 341/544`, **`0` routed regressions across ALL 29/29 boards**, `27/29` boards `+0.00%` expansions), **`0 / 29` new DRC**, tiny **`+0.14%` total expansions** (`+6.98M` total), `1t == 32t` deterministic, and `not resolved` on demos (`coldfire` `-2.12%`, `video` `+4.42%`, bit-identical `.ses` on both). Crucial insight: mid-negotiation `pass_rollbacks == 0` across all 29 boards — all `+7` connections come from end-of-negotiation **best-snapshot dual-settlement**!
  - **`--prune-unroutable` -> `KEEP as opt-in` (do NOT promote to default):** Net **`+12` routed connections** (`6,735 -> 6,747 / 7,523`, `153` nets pruned across 7 KRT boards, `0/29` new DRC), lifting `haasoscope_pro_max_test` **`+14`** (`334 -> 348/544`), `glasgow_revC` **`+3`** (`742 -> 745/811`), `rp2350_fpga_eensy_prePlane` **`+3`** (`181 -> 184/227`), and cutting `watchy` expansions by **`-20.37%`**, **but regresses `orangecrab_ext_pll` by `-8` connections (`547 -> 539/735`, `34` pruned nets)** and inflates `haasoscope` expansions by `+20.29%` (`+8.01%` total 29-board expansions). Fails the zero-regression bar for default promotion; keep as a valuable opt-in flag (and portfolio candidate) while investigating the `orangecrab_ext_pll` `-8` interaction.
  - **Combined (`--via-renegotiate --prune-unroutable --pass-rollback`) -> `DO NOT USE AS BUNDLE`:** `+10` routed (`6,745/7,523`: `haasoscope +12`, `glasgow +3`, `rp2350 +3`, `orangecrab -8`), `+11.14%` expansions, `0/29` DRC, `coldfire` `+0.92%` / `video` `+3.57%` (`not resolved`). Strictly dominated by using `--pass-rollback` (zero-regression `+7`) or `--prune-unroutable` (opt-in `+12` with `-8` caveat) without `--via-renegotiate`'s dead `+3.08%` overhead.

## Environment, Provenance, and Step M2 / M3 Protocol Audit

- **Commits & Binaries (AMD Clang `24.0.0git` `clang-cl.EXE`, Ninja Release, `-DKR_BUILD_TESTS=OFF -DKR_WERROR=ON`, `/DWIN32 /D_WINDOWS /EHsc /clang:-O3 /clang:-ffp-contract=off`, VS 18 `vcvars64.bat`, built outside the worktree):**
  - `m2q-pre-mc7` (`c88f3d31~1` = `104261925a5d20c07c8731655a1f6d0550ce6629`): `3,875,840` B (`sha256: 1ddab996657041eb`)
  - `m2q-mc7` (`c88f3d31c0417bf2d58632c5884d35097f1a5c22`, which is also `4b9bb85c~1` / `pre_mc8`): `3,937,792` B (`sha256: 07cb09bda7c2a392`)
  - `m2q-mc8` (`4b9bb85cae132a59241530c27b9a6d9b97204c50`): `4,015,616` B (`sha256: 23f515299035b3aa`)
  - `m2q-main` (`90aaee990d6325b055a51adf5aee276025e52c10`): `11,600,896` B (`sha256: 1cbb0c44f00fad99`)
- **Compiler:** `AMD clang version 24.0.0git (https://github.com/ROCm/llvm-project.git 522f87a2aede45bb5060a6a1972ac45945c07138)`, `x86_64-pc-windows-msvc`
- **Host:** Lee's PC — `AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors, dual 96 MiB 3D V-Cache CCDs), 128 GB RAM, Windows 11 Pro`
- **KiCad & Harness:** KiCad `10.0.9` with KiCad's bundled `pcbnew` SWIG Python (`10.0.9`) for all DSN exports, SES imports, and `kicad-cli pcb drc` scoring — verified `100.000%` exact single-expansion match to `pc/0026` on all 8 demos under `main_default`.
- **Page mode:** Ordinary pages ONLY (`--large-pages` omitted); verified `large_pages.status == "off"` and `large_pages.requested == false` on **100%** of runs across all 4 blocks.
- **Slot state:** `exclusive` — zero competing router, compiler, Ninja, CMake, or KiCad processes pre and post every block (`competing_pre == []`, `competing_post == []`).
- **Power plan & sleep guard:** `Power Scheme GUID: 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c  (High performance)`, AC power (`ACLineStatus = 1`), `STANDBYIDLE = 0`, `HIBERNATEIDLE = 0` verified unchanged pre & post every block; `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held throughout.
- **Main-thread pinning (Step M3):** Suspended-create primary-thread pinning to logical CPU `20` (Core `10`, CCD`1`, mask `0x100000`, L3 `100,663,296` B, full process mask `0xffffffff`) before resume, using `tools/ab_bench.py`'s exact rotation, counterbalanced board ordering, session hashing, and range-comparison logic while auditing live main and worker affinity masks:
  - `pre_mc7` / `mc7` (`--parallel-astar`): main stayed `0x100000` (`1,621/1,621` checks `main_mask_ok == true`); workers observed `0xffffffff` + MC5/MC7 `SingleCcdPool` CCD1 physical cores (`0x10000`, `0x40000`, `0x400000`, `0x1000000`, `0x4000000`, `0x10000000`, `0x40000000`).
  - `pre_mc8` (`--wide-batch`): main stayed `0x100000` (`834/834` `main_mask_ok == true`); workers stayed `0xffffffff` (`14,936/14,936` `worker_all_full == true`).
  - `mc8` and `main` (`90aaee99`): MC8's `ScopeMainPin` temporarily pinned main to `0xffff` (CCD0) during spatial waves and restored `0x100000` (`main_masks_observed = ['0x100000', '0xffff']`), while `WorkerPool` pinned workers to `0xffff` / `0xffff0000` (plus CCD1 single-core masks when `--parallel-astar` was enabled). Because `tools/ab_bench.py --pin-main-cpu 20` enforces strict `main_mask == 0x100000` and `worker_masks == {0xffffffff}`, calling `ab_bench.py --pin-main-cpu 20` directly aborts on MC8/main (`exit 1: affinity audit failed`); our M2 wrapper preserved exact CPU-20 launch pinning and audited all observed masks transparently.

| Block | Scope | Runs | Elapsed (s) | Wall-Mono Drift (s) | Max Run Drift (s) | Competing pre / post | Power pre == post | Uptime pre -> post (s) | Commit / Phys pre -> post |
|---|---|---:|---:|---:|---:|---|---|---:|---:|
| `block1_mc7` | Step MC7 (Item 79, #211): c88f3d31~1 vs c88f3d31 under --wide-batch --parallel-astar (coldfire, video; KiCad 10.0.9 SWIG DSNs) | 12 | 596.0 | -0.0070 | 0.0010 | `[]` / `[]` | YES | 240084 -> 240682 | 0.6380 -> 0.6172 |
| `block1_mc7_prof` | Step MC7 top_searches diagnostic (--profile-searches 25) on coldfire & video under --wide-batch --parallel-astar | 4 | 186.3 | -0.0020 | 0.0008 | `[]` / `[]` | YES | 240683 -> 240871 | 0.6173 -> 0.6149 |
| `block2_mc8` | Step MC8 (Item 80, #213): 4b9bb85c~1 vs 4b9bb85c across all 8 KiCad demos under --wide-batch (KiCad 10.0.9 SWIG DSNs) | 48 | 603.3 | -0.0080 | 0.0009 | `[]` / `[]` | YES | 240872 -> 241476 | 0.6147 -> 0.6160 |
| `block3_main_par_astar` | Current main (90aaee99) Default vs --parallel-astar across all 8 KiCad demos (KiCad 10.0.9 SWIG DSNs) | 48 | 683.1 | -0.0090 | 0.0010 | `[]` / `[]` | YES | 241478 -> 242162 | 0.6157 -> 0.6126 |
| `block4_c12_29boards` | Step C12 4 configs x 29 boards KiCad 10.0.9 SWIG DRC | 116 (+18 det) | 2055.5 | -0.0260 | n/a | `[]` / `[]` | YES | 242341 -> 244398 | 0.6021 -> 0.6179 |
| `block4_c12_ab` | Step C12 (Item 87, #226) interleaved M2 A/B on coldfire & video (KiCad 10.0.9 SWIG DSNs) | 24 | 1383.6 | -0.0180 | 0.0011 | `[]` / `[]` | YES | 245242 -> 246627 | 0.6595 -> 0.6330 |

## 1. Block 1 — Step MC7 (Item 79, `#211`): `c88f3d31~1` vs `c88f3d31` (`--wide-batch --parallel-astar`)

### 1A. Whole-Board Interleaved Step M2 Timing (3 Alternating Rounds `AB / BA / AB`, `--pin-main-cpu 20`, Ordinary Pages)

| Board | `pre_mc7` med `[min..max]` (s) | Spread | `mc7` med `[min..max]` (s) | Spread | Δ (s) | Δ (%) | Paired med (%) | Speedup | Wins | Range Verdict | Expansions (`pre -> mc7`) | `.ses` SHA-256 | `.ses` Match |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|---:|---|---|
| `kit-dev-coldfire-xilinx_5213` | **26.606** `[26.013..32.124]` | 22.97% | **28.887** `[28.744..33.251]` | 15.60% | +2.281 | +8.57% | +8.57% | 0.921x | 0/3 | **not resolved** | 178,513,081 -> 178,527,704 (+0.008%) | `98211b85dc6b` | **YES** |
| `video` | **70.639** `[69.623..75.116]` | 7.78% | **67.032** `[66.965..70.018]` | 4.55% | -3.607 | -5.11% | -3.82% | 1.054x | 3/3 | **not resolved** | 883,246,821 -> 883,263,469 (+0.002%) | `610be2698a91` | **YES** |

### 1B. Per-Phase Median Seconds & Solo `>= 100K` Assessment (`pre_mc7` vs `mc7`)

| Board | Phase | `pre_mc7` (s) | `mc7` (s) | Δ (s) | Ratio (`pre / mc7`) | Expansions (`pre -> mc7`) |
|---|---|---:|---:|---:|---:|---:|
| `kit-dev-coldfire-xilinx_5213` | `negotiate_total` | 8.031 | 7.992 | -0.039 | 1.00x | 114,893,624 -> 114,893,624 |
| `kit-dev-coldfire-xilinx_5213` | `endgame` | 0.507 | 0.485 | -0.022 | 1.04x | 2,400,052 -> 2,426,172 |
| `kit-dev-coldfire-xilinx_5213` | `second chance` | 0.867 | 0.869 | +0.002 | 1.00x | 7,815,318 -> 7,815,318 |
| `kit-dev-coldfire-xilinx_5213` | `repair` | 11.545 | 13.245 | +1.699 | 0.87x | 32,918,562 -> 32,907,065 |
| `kit-dev-coldfire-xilinx_5213` | `cleanup` | 0.371 | 0.455 | +0.084 | 0.81x | 9,709,821 -> 9,709,821 |
| `kit-dev-coldfire-xilinx_5213` | `cleanup second chance` | 1.756 | 2.089 | +0.333 | 0.84x | 4,358,004 -> 4,358,004 |
| `kit-dev-coldfire-xilinx_5213` | `via pair removal` | 0.214 | 0.225 | +0.011 | 0.95x | 164,543 -> 164,543 |
| `kit-dev-coldfire-xilinx_5213` | `layer-change reroute` | 2.513 | 2.797 | +0.284 | 0.90x | 6,253,157 -> 6,253,157 |
| `video` | `negotiate_total` | 25.910 | 24.940 | -0.970 | 1.04x | 628,089,499 -> 628,089,499 |
| `video` | `endgame` | 9.518 | 9.112 | -0.406 | 1.04x | 56,353,263 -> 56,380,755 |
| `video` | `second chance` | 20.426 | 18.293 | -2.134 | 1.12x | 121,808,096 -> 121,783,399 |
| `video` | `cleanup` | 2.016 | 1.966 | -0.050 | 1.03x | 53,836,483 -> 53,836,483 |
| `video` | `cleanup second chance` | 2.623 | 2.726 | +0.103 | 0.96x | 11,157,807 -> 11,171,660 |
| `video` | `via pair removal` | 0.478 | 0.514 | +0.036 | 0.93x | 248,189 -> 248,189 |
| `video` | `layer-change reroute` | 8.954 | 8.471 | -0.483 | 1.06x | 11,753,484 -> 11,753,484 |

Note: `--report` JSON does not expose a dedicated `backward_heuristic` sub-timer; `block1_mc7_prof` (`--profile-searches 25`) confirmed the top 25 solo searches on `video` (`1.46M-8.26M` expansions each, mostly in `second chance` and `endgame`) and `coldfire` (`197K-813K` expansions each) match in path length and completion (`1,416/1,458` and `531/534`), with combined `video` `endgame + second chance` wall time moving `29.944 -> 27.404 s` (`-8.48%`, `1.09x`) and `coldfire` `endgame + second chance` `1.374 -> 1.354 s` (`-1.45%`, `1.01x`), well below Item 79's `>= 20%` total solo `>= 100K` wall-time reduction kill criterion.

## 2. Block 2 — Step MC8 (Item 80, `#213`): `4b9bb85c~1` vs `4b9bb85c` Across All 8 KiCad Demos (`--wide-batch`)

| Board | `pre_mc8` med `[min..max]` (s) | Spread | `mc8` med `[min..max]` (s) | Spread | Δ (s) | Δ (%) | Paired med (%) | Speedup | Wins | Range Verdict | Expansions | `.ses` SHA-256 | Bit-Identical |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|---:|---|---|
| `ecc83-pp` | **0.240** `[0.237..0.272]` | 14.62% | **0.246** `[0.237..0.299]` | 25.45% | +0.005 | +2.29% | +2.29% | 0.978x | 0/3 | **not resolved** | 51,955 | `db4ccc615c96` | **YES** |
| `complex_hierarchy` | **0.419** `[0.415..0.493]` | 18.59% | **0.458** `[0.455..0.473]` | 3.93% | +0.039 | +9.21% | +8.64% | 0.916x | 1/3 | **not resolved** | 1,029,658 | `76cb6a891b3e` | **YES** |
| `pic_programmer` | **0.801** `[0.776..0.926]` | 18.70% | **0.805** `[0.784..0.910]` | 15.59% | +0.004 | +0.52% | +0.52% | 0.995x | 1/3 | **not resolved** | 3,247,439 | `7410d1a32a14` | **YES** |
| `multichannel_mixer-unrouted` | **0.832** `[0.780..0.838]` | 6.88% | **0.807** `[0.803..0.893]` | 11.13% | -0.025 | -2.99% | +2.96% | 1.031x | 1/3 | **not resolved** | 4,342,918 | `ebe314f5269b` | **YES** |
| `StickHub` | **1.429** `[1.420..1.597]` | 12.38% | **1.404** `[1.383..1.685]` | 21.54% | -0.025 | -1.77% | -1.16% | 1.018x | 2/3 | **not resolved** | 8,752,353 | `4efeca3b3f51` | **YES** |
| `interf_u` | **2.682** `[2.639..3.105]` | 17.38% | **2.627** `[2.626..3.014]` | 14.76% | -0.055 | -2.05% | -2.05% | 1.021x | 3/3 | **not resolved** | 31,995,304 | `1fd2e2cc3201` | **YES** |
| `kit-dev-coldfire-xilinx_5213` | **29.789** `[25.958..31.630]` | 19.04% | **27.826** `[26.031..31.219]` | 18.65% | -1.963 | -6.59% | +4.80% | 1.071x | 1/3 | **not resolved** | 177,353,247 | `9674361ff9d0` | **YES** |
| `video` | **67.112** `[57.244..69.031]` | 17.56% | **65.284** `[63.777..67.632]` | 5.90% | -1.828 | -2.72% | -2.03% | 1.028x | 2/3 | **not resolved** | 870,094,617 | `65e50ba3d299` | **YES** |
| **Sum of 8-demo medians** | **103.303** | — | **99.455** | — | **-3.848** | **-3.72%** | — | **1.039x** | — | **0 faster / 8 not res / 0 slower** | — | — | **8/8 PASS** |

Router-time sum of medians: `100.996 s -> 97.061 s` (`-3.935 s` / `-3.90%`, `1.041x`). All 8/8 demos are `100%` bit-identical in both `.ses` SHA-256 and expansion count, but `0/8` boards resolve faster (`video` `-2.72%`, `not resolved`), missing Item 80's `>= 8%` resolved kill bar.

## 3. Block 3 — Current `main` (`90aaee99`) Default vs `--parallel-astar` Across All 8 KiCad Demos

### 3A. Interleaved Step M2 Timing & Fresh KiCad `10.0.9` SWIG DRC (`main_default` vs `main_par_astar`)

| Board | `main_default` med `[min..max]` (s) | Spread | `main_par_astar` med `[min..max]` (s) | Spread | Δ (s) | Δ (%) | Paired (%) | Speedup | Wins | Verdict | KiCad Routed (Δ vs `pc/0026`) | Vias (`def -> par`) | Expansions (`def -> par`, Δ%) | New DRC | `.ses` Match |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---|---|---:|---:|---:|---|
| `ecc83-pp` | **0.273** `[0.250..0.283]` | 12.02% | **0.252** `[0.238..0.319]` | 31.83% | -0.021 | -7.66% | +0.68% | 1.083x | 1/3 | **not resolved** | 20/20 (+0) | 0 -> 0 | 51,955 -> 51,955 (+0.00%) | **0** | same |
| `complex_hierarchy` | **0.444** `[0.414..0.493]` | 17.84% | **0.437** `[0.432..0.495]` | 14.43% | -0.007 | -1.62% | +0.34% | 1.016x | 1/3 | **not resolved** | 112/112 (+0) | 1 -> 1 | 1,029,658 -> 1,029,658 (+0.00%) | **0** | same |
| `pic_programmer` | **0.830** `[0.793..1.026]` | 28.03% | **0.917** `[0.785..1.017]` | 25.24% | +0.087 | +10.47% | -0.92% | 0.905x | 2/3 | **not resolved** | 125/125 (+0) | 4 -> 4 | 3,247,439 -> 3,247,439 (+0.00%) | **0** | same |
| `multichannel_mixer-unrouted` | **0.778** `[0.770..0.976]` | 26.45% | **0.790** `[0.751..0.900]` | 18.84% | +0.011 | +1.46% | -2.42% | 0.986x | 2/3 | **not resolved** | 160/160 (+0) | 38 -> 38 | 4,342,918 -> 4,342,918 (+0.00%) | **0** | same |
| `StickHub` | **1.479** `[1.449..1.696]` | 16.74% | **1.486** `[1.438..1.769]` | 22.29% | +0.007 | +0.49% | +0.49% | 0.995x | 1/3 | **not resolved** | 222/226 (+0) | 50 -> 50 | 8,840,897 -> 8,840,897 (+0.00%) | **0** | same |
| `interf_u` | **2.880** `[2.822..3.322]` | 17.34% | **2.884** `[2.734..3.402]` | 23.16% | +0.005 | +0.16% | +0.16% | 0.998x | 1/3 | **not resolved** | 198/200 (+0) | 86 -> 86 | 32,889,047 -> 32,888,604 (-0.00%) | **0** | same |
| `kit-dev-coldfire-xilinx_5213` | **29.382** `[27.480..30.424]` | 10.02% | **29.529** `[29.474..30.290]` | 2.77% | +0.146 | +0.50% | +0.50% | 0.995x | 1/3 | **not resolved** | 534/534 (+0) | 359 -> 363 | 251,654,514 -> 252,611,312 (+0.38%) | **0** | DIFF |
| `video` | **80.417** `[79.583..81.132]` | 1.93% | **74.369** `[72.163..75.686]` | 4.74% | -6.048 | -7.52% | -7.52% | 1.081x | 3/3 | **faster** | 1432/1458 (+0) | 923 -> 919 | 999,749,470 -> 992,496,369 (-0.73%) | **0** | DIFF |
| **8-Demo Total / Sum** | **116.483** | — | **110.664** | — | **-5.820** | **-5.00%** | — | **1.053x** | — | **1 faster / 7 not res / 0 slower** | **2803/2835 (+0)** | **1461 -> 1461** | — | **0/8** | 6 same, 2 DIFF |

### 3B. Per-Phase Median Seconds on Heavy Demos (`coldfire` & `video`, `main_default` vs `main_par_astar`)

| Board | Phase | `main_default` (s) | `main_par_astar` (s) | Δ (s) | Ratio (`def / par`) |
|---|---|---:|---:|---:|---:|
| `kit-dev-coldfire-xilinx_5213` | `negotiate_total` | 10.815 | 11.462 | +0.647 | 0.94x |
| `kit-dev-coldfire-xilinx_5213` | `endgame` | 2.210 | 1.560 | -0.650 | 1.42x |
| `kit-dev-coldfire-xilinx_5213` | `second chance` | 2.885 | 2.871 | -0.014 | 1.00x |
| `kit-dev-coldfire-xilinx_5213` | `repair` | 9.090 | 9.078 | -0.012 | 1.00x |
| `kit-dev-coldfire-xilinx_5213` | `cleanup` | 0.918 | 0.958 | +0.040 | 0.96x |
| `kit-dev-coldfire-xilinx_5213` | `layer-change reroute` | 2.377 | 2.609 | +0.232 | 0.91x |
| `video` | `negotiate_total` | 39.143 | 38.447 | -0.695 | 1.02x |
| `video` | `endgame` | 13.810 | 9.699 | -4.111 | 1.42x |
| `video` | `second chance` | 14.764 | 13.425 | -1.338 | 1.10x |
| `video` | `cleanup` | 1.988 | 2.093 | +0.105 | 0.95x |
| `video` | `cleanup second chance` | 2.011 | 2.031 | +0.020 | 0.99x |
| `video` | `layer-change reroute` | 6.646 | 6.897 | +0.250 | 0.96x |

## 4. Block 4 — Step C12 (Item 87, `#226`) Full 29-Board Qualification on `main` (`90aaee99`)

### 4A. Configuration Summary Across All 29 Boards (vs `pc/0026` + `krt-boards/0019`: `6,735/7,523` routed, `3,172` vias, `5,101,172,977` exp, `0/29` DRC)

| Configuration | Flags | Routed (KiCad) | Δ Routed | Regressed Boards | Vias (Δ) | Expansions (Δ%) | New DRC | Router Sum (s) | `via_reneg` (att/com/fb/rm) | `pruned_nets` | `pass_rollbacks` | Verdict |
|---|---|---|---:|---|---:|---:|---:|---:|---|---:|---:|---|
| `via_reneg` | `--via-renegotiate` | **6735/7523** | **+0** | none (`0/29`) | 3172 (+0) | 5,258,338,546 (+3.08%) | **0/29** | 374.7 | `41/0/17/0` | 0 | 0 | **DROP** |
| `prune_unroutable` | `--prune-unroutable` | **6747/7523** | **+12** | `orangecrab_ext_pll` (-8) | 3212 (+40) | 5,509,638,096 (+8.01%) | **0/29** | 370.6 | `0/0/0/0` | 153 | 0 | **KEEP as opt-in** |
| `pass_rollback` | `--pass-rollback` | **6742/7523** | **+7** | none (`0/29`) | 3197 (+25) | 5,108,150,234 (+0.14%) | **0/29** | 364.7 | `0/0/0/0` | 0 | 0 | **PROMOTE CANDIDATE** |
| `combined` | `--via-renegotiate --prune-unroutable --pass-rollback` | **6745/7523** | **+10** | `orangecrab_ext_pll` (-8) | 3208 (+36) | 5,669,563,227 (+11.14%) | **0/29** | 381.8 | `41/0/17/0` | 153 | 0 | **DO NOT BUNDLE** |

### 4B. Complete Per-Board Matrix Across All 29 Boards (All 4 C12 Configurations vs `pc/0026` & `krt-boards/0019`)

| Suite | Board | Base (`pc/0026` / `krt/0019`) | `--via-renegotiate` (ΔR, ΔV, ΔExp%, att/com) | `--prune-unroutable` (ΔR, ΔV, ΔExp%, pruned) | `--pass-rollback` (ΔR, ΔV, ΔExp%, rb) | Combined (ΔR, ΔV, ΔExp%) | New DRC (all 4) |
|---|---|---|---|---|---|---|---:|
| demos | `ecc83-pp` | 20/20, 0v | +0, +0v, +0.00%, 0/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00% | **0** |
| demos | `interf_u` | 198/200, 86v | +0, +0v, +12.12%, 2/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +12.12% | **0** |
| demos | `pic_programmer` | 125/125, 4v | +0, +0v, +15.25%, 1/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +15.25% | **0** |
| demos | `StickHub` | 222/226, 50v | +0, +0v, +12.56%, 2/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +12.56% | **0** |
| demos | `multichannel_mixer-unrouted` | 160/160, 38v | +0, +0v, +15.11%, 2/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +15.11% | **0** |
| demos | `complex_hierarchy` | 112/112, 1v | +0, +0v, +30.06%, 2/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +30.06% | **0** |
| demos | `kit-dev-coldfire-xilinx_5213` | 534/534, 359v | +0, +0v, +6.64%, 2/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +6.64% | **0** |
| demos | `video` | 1432/1458, 923v | +0, +0v, +2.09%, 1/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +2.09% | **0** |
| krt | `cap_chain` | 4/4, 0v | +0, +0v, +0.00%, 0/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00% | **0** |
| krt | `esp_prog` | 45/46, 14v | +0, +0v, +34.32%, 2/0 | +0, +0v, -2.29%, 1 | +0, +0v, +0.00%, 0 | +0, +0v, +40.57% | **0** |
| krt | `fb_t2q_fresh` | 115/139, 124v | +0, +0v, +7.89%, 2/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +7.89% | **0** |
| krt | `fb_t2q_human` | 118/139, 115v | +0, +0v, +10.87%, 2/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +10.87% | **0** |
| krt | `fb_t2q_pairs` | 115/139, 124v | +0, +0v, +7.89%, 2/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +7.89% | **0** |
| krt | `fb_t2q_pairs2` | 118/139, 103v | +0, +0v, +11.63%, 2/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +11.63% | **0** |
| krt | `flat_hierarchy` | 127/127, 2v | +0, +0v, +16.09%, 1/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +16.09% | **0** |
| krt | `glasgow_revC` | 742/811, 278v | +0, +0v, +2.48%, 2/0 | **+3**, +11v, +1.83%, 20 | +0, +0v, +0.00%, 0 | **+3**, +11v, +4.28% | **0** |
| krt | `haasoscope_pro_max_test` | 334/544, 169v | +0, +0v, +0.62%, 1/0 | **+14**, +32v, +20.29%, 64 | **+7**, +25v, +0.30%, 0 | **+12**, +28v, +21.14% | **0** |
| krt | `lvds_converter_dualclk` | 54/54, 17v | +0, +0v, +21.40%, 2/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +21.40% | **0** |
| krt | `orangecrab_ext_pll` | 547/735, 143v | +0, +0v, +5.83%, 2/0 | **-8**, -6v, -2.75%, 34 | +0, +0v, +0.31%, 0 | **-8**, -6v, +2.79% | **0** |
| krt | `qfn_csi_underpad_diff` | 4/4, 3v | +0, +0v, +21.35%, 2/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +21.35% | **0** |
| krt | `qfn_diffpair_escape` | 1/1, 0v | +0, +0v, +0.00%, 0/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00% | **0** |
| krt | `qfn_interior_pads` | 3/3, 0v | +0, +0v, +0.00%, 0/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00% | **0** |
| krt | `qfn_underpad_coupling` | 0/0, 0v | +0, +0v, +0.00%, 0/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00% | **0** |
| krt | `rp2350_fpga_eensy_prePlane` | 181/227, 78v | +0, +0v, +12.30%, 2/0 | **+3**, +2v, -1.79%, 16 | +0, +0v, +0.00%, 0 | **+3**, +2v, +9.46% | **0** |
| krt | `sonde_u` | 66/66, 3v | +0, +0v, +26.52%, 1/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +26.52% | **0** |
| krt | `splitflap_driver` | 201/201, 96v | +0, +0v, +15.82%, 2/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +15.82% | **0** |
| krt | `tigard` | 290/290, 110v | +0, +0v, +12.95%, 1/0 | +0, +0v, +0.00%, 0 | +0, +0v, +0.00%, 0 | +0, +0v, +12.95% | **0** |
| krt | `ulx3s` | 689/827, 259v | +0, +0v, +1.41%, 2/0 | +0, +0v, +0.02%, 4 | +0, +0v, +0.00%, 0 | +0, +0v, +1.43% | **0** |
| krt | `watchy` | 178/192, 73v | +0, +0v, +12.10%, 1/0 | +0, +1v, -20.37%, 14 | +0, +0v, +0.00%, 0 | +0, +1v, -8.38% | **0** |

### 4C. `1t == 32t` Determinism Verification (`tools/determinism.py --threads 32 --project-rules`, Combined C12 Flags)

| Board | Suite | `32t-a == 32t-b == 1t` | Routed (Router) | Expansions | Searches | `.ses` SHA-256 |
|---|---|---|---:|---:|---:|---|
| `video` | demos | **PASS** | 1432 | 1,020,637,749 | 47,870 | `f0e1a4bbf9e7` |
| `kit-dev-coldfire-xilinx_5213` | demos | **PASS** | 534 | 268,373,655 | 16,928 | `4752d06027cb` |
| `interf_u` | demos | **PASS** | 198 | 36,874,435 | 7,026 | `acfec6d2b744` |
| `StickHub` | demos | **PASS** | 222 | 9,951,512 | 4,488 | `f8c04f4f5d41` |
| `glasgow_revC` | krt | **PASS** | 813 | 231,322,624 | 28,020 | `ff34d3ad8612` |
| `orangecrab_ext_pll` | krt | **PASS** | 544 | 255,510,551 | 20,691 | `1bc5ca87180f` |

Determinism failures: `0` (`6/6` bit-identical across `1t` and `32t`).

### 4D. Interleaved Step M2 Wall-Time Qualification (`coldfire` & `video`, 3 Alternating Rounds, `--pin-main-cpu 20`, Ordinary Pages)

Arms tested: `main_default` (baseline), `c12_combined` (all 3 C12 flags), plus the two zero-regression individual sub-flags (`c12_via_reneg`, `c12_pass_rollback`; `c12_prune_unroutable` was excluded from the clean-subflag individual arm because it regressed `orangecrab_ext_pll` by `-8` connections in Part 4A, and is a no-op on both `coldfire` and `video` with `0` pruned nets).

| Board | Arm | Median `[min..max]` (s) | Spread | Δ vs `main_default` (s / %) | Paired (%) | Speedup | Wins | Verdict | Expansions | `.ses` vs Default |
|---|---|---:|---:|---:|---:|---:|---|---|---:|---|
| `kit-dev-coldfire-xilinx_5213` | `main_default` | **30.418** `[29.749..31.384]` | 5.37% | baseline | — | 1.000x | — | baseline | 251,654,514 | baseline (`5e1e865a96f5`) |
| `kit-dev-coldfire-xilinx_5213` | `c12_combined` | **30.697** `[30.302..32.926]` | 8.55% | +0.279 (+0.92%) | +3.18% | 0.991x | 1/3 | **not resolved** | 268,373,655 | same |
| `kit-dev-coldfire-xilinx_5213` | `c12_via_reneg` | **30.056** `[29.913..31.148]` | 4.11% | -0.362 (-1.19%) | -0.75% | 1.012x | 2/3 | **not resolved** | 268,373,655 | same |
| `kit-dev-coldfire-xilinx_5213` | `c12_pass_rollback` | **29.772** `[28.835..29.819]` | 3.31% | -0.646 (-2.12%) | -4.99% | 1.022x | 2/3 | **not resolved** | 251,654,514 | same |
| `video` | `main_default` | **83.260** `[80.625..85.357]` | 5.68% | baseline | — | 1.000x | — | baseline | 999,749,470 | baseline (`aa110be41b1d`) |
| `video` | `c12_combined` | **86.229** `[83.285..87.415]` | 4.79% | +2.969 (+3.57%) | +1.02% | 0.966x | 0/3 | **not resolved** | 1,020,637,749 | same |
| `video` | `c12_via_reneg` | **84.647** `[84.141..85.749]` | 1.90% | +1.387 (+1.67%) | +2.99% | 0.984x | 1/3 | **not resolved** | 1,020,637,749 | same |
| `video` | `c12_pass_rollback` | **86.937** `[81.325..88.500]` | 8.25% | +3.677 (+4.42%) | +3.68% | 0.958x | 0/3 | **not resolved** | 999,749,470 | same |

### 4E. Final Step C12 (Item 87) Sub-Flag Decisions & Next Steps

1. **`--via-renegotiate` — `DROP`:** `0 / 41` commits and `0` vias removed across all 29 boards (`+3.08%` wasted expansions). Drop the flag/pass or redesign it from scratch only if a future board shows coupled multi-net via pairs that survive Item 16.
2. **`--pass-rollback` — `PROMOTE CANDIDATE` (keep opt-in now, propose default promotion of best-snapshot settlement):** Zero routed regressions on `29/29` boards, **`+7` routed on `haasoscope_pro_max_test`** (`334 -> 341/544`), `0/29` new DRC, `+0.14%` total expansions, `1t == 32t` deterministic. Next step: run a quick interleaved Step M2 A/B on `haasoscope_pro_max_test` and consider promoting best-snapshot dual-settlement to default (dropping the unused mid-negotiation rollback path if it stays at `0` triggers).
3. **`--prune-unroutable` — `KEEP as opt-in`:** Delivers **`+14` on `haasoscope`**, **`+3` on `glasgow_revC`**, **`+3` on `rp2350`**, and **`-20.37%` expansions on `watchy`** with `0/29` DRC and `1t == 32t` determinism, **but loses `-8` on `orangecrab_ext_pll`**. Keep as an opt-in flag (and evaluate as a `--portfolio` arm) while auditing why `34` pruned nets on `orangecrab_ext_pll` cost `-8` connections.

