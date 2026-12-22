# Exclusive-Slot Step M2 PC Qualification Block: Step M3 Step 10, Hybrid MC3b (`PR #193`), and Step C8/C9 `video` A/B (2026-12-15)

Exclusive-slot PC qualification under the Step M2 [PC timing protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol) settling three open gates in one quiet-PC pass on `2026-12-15`:
1. **Step M3 Ticket Step 10** ([tickets/video-async-affinity.md](../../../tickets/video-async-affinity.md)): separate-day (`2026-12-15`) verification of the deployed `tools/ab_bench.py --pin-main-cpu 20` launcher, determinism, and KiCad regression gate.
2. **Hybrid Step MC3b (`PR #193`, head `cbc3c714`) Re-Qualification** against `origin/main` (`842c6d68`) on `kit-dev-coldfire-xilinx_5213`, `ulx3s`, `glasgow_revC`, and `video`.
3. **Step C8 / Step C9 Exclusive `video` Interleaved M2 A/B** (`default` vs `--escape-planner` on `origin/main` `842c6d68`, which includes Step C8 `#192`), completing the 4/4 Step C9 promotion scorecard for Lee.

Raw sanitized telemetry for all **84 runs** (zero local paths): [results.json](results.json).

## Executive Verdicts

- **Block 1 — Step M3 Ticket Step 10 (Separate-Day `2026-12-15` Verification):** **PASS (closes Step M3 done)**
  - Deployed CLI `tools/ab_bench.py --pin-main-cpu 20 --require-identical` passed on `interf_u` and `kit-dev-coldfire-xilinx_5213` (CCD`1`, L3 `100,663,296` B, `main_mask_ok == true`, `worker_all_full == true`, `0` failures, `0` differences).
  - Separate-day balanced `free` vs `cpu20` (3 alternating rounds, default `--threads 32`): `interf_u` **`6.332 s -> 5.338 s`** (median paired saving **`+16.82%` / `+1.089 s`**, wins **`3/3`**, spread `2.76% -> 4.70%`, `faster`); `coldfire` **`43.119 s -> 36.303 s`** (median paired saving **`+16.05%` / `+6.904 s`**, wins **`3/3`**, spread `2.32% -> 0.87%`, `faster`).
  - KiCad 10.0.8 regression gate (`tools/ci_regression.py` `BASELINES`, all 8 boards, 0 new DRC) and `tools/determinism.py` (`1t == 32t` across all 8 gate DSNs): **PASS**.
- **Block 2 — Hybrid Step MC3b (`PR #193`, head `cbc3c714`) Re-Qualification vs `origin/main` (`842c6d68`):** **KEEP**
  - **Kill Criterion A (`1t` / `8t` flat overhead `<= 3.0%`):** **PASS** — `kit-dev-coldfire-xilinx_5213` (mc3b-wb-1t) `+0.14%` (`not resolved`, `flat`); `kit-dev-coldfire-xilinx_5213` (mc3b-wb-8t) `-3.83%` (`faster`, `flat`); `ulx3s` (mc3b-wb-1t) `-1.14%` (`not resolved`, `flat`); `glasgow_revC` (mc3b-wb-1t) `+0.46%` (`not resolved`, `flat`); `video` (mc3b-wb-1t) `-5.12%` (`faster`, `flat`).
  - **Kill Criterion B1 (Shipped `--max-scratch-mb 2048`):** **PASS** — `video` (`4w -> 16w` paged) **`93.01 s -> 66.03 s`** (**`1.41×`**, **`-29.01%`**, `faster`, bar `>= 15%`); `coldfire` (`9w -> 20w` paged) `14.22 s -> 14.57 s` (`+2.42%`, `not resolved`); `ulx3s` (`32w` flat) `-2.51%` (`not resolved`); `glasgow_revC` (`32w` flat) `-1.18%` (`not resolved`).
  - **Kill Criterion B2 (Matched `16w` `video`: `mc3b-wb-def2g` `16w` paged `2 GiB` vs `main-wb-16t` `16w` flat `24 GiB`):** **PASS** — **`64.59 s -> 66.03 s`** (`0.98×`, **`+2.23%`**, `slower`), Peak Private Commit **`11752 -> 4492 MiB`** (**`2.62×`** less RAM), page faults `3,606,849 -> 2,288,926`, `3,398,311` warm tile reuses, `2,480` slab frees.
  - **Kill Criterion C (`100%` bit-identical `.ses` SHA-256 & expansions):** **PASS** — exact SHA-256 and expansion equality across all 4 boards, both binaries, and all thread counts.
- **Block 3 — Step C8 / Step C9 Exclusive `video` Interleaved M2 A/B (`origin/main` `842c6d68`):** **`283.70 s` (`default`) vs `337.26 s` (`--escape-planner`) -> `1.189×` (`+18.88%`, `slower`)**
  - Routed `1429/1458` -> **`1435/1458`** (`+6`), vias `902` -> **`942`** (`+40` / `+4.43%`), expansions `1,170,228,205` -> **`1,408,449,692`** (`1.20×`).
  - **Step C9 Promotion Scorecard:** **`3 / 4` bars passed** (`coldfire 534/534` PASS, `<= +15%` demo vias `+10.92%` PASS, `0` new DRC / no timeout PASS, `video` speed `<= 1.00×` **FAIL** — ready for Lee's Step C9 decision).

## Environment, Provenance, and Step M2 / M3 Protocol Checks

- **Base (`main`) commit:** `842c6d681cf279fb55a07e858b086131ec3de3fb` (`origin/main` — includes Step M3 `#185`, MC2 `#190`, S7 `#191`, C8 `#192`, `#194`)
- **Candidate (`mc3b`) commit:** `cbc3c7148a3287b096962ffa94f749ac2e13ab3b` (PR `#193` `step-mc3-tile-paged-scratch`, feature commit `a910c1a3` — hybrid flat/paged scratch + `recycle_warm()`)
- **Compiler & flags:** `AMD clang version 24.0.0git (ROCm/llvm-project 522f87a2aede45bb5060a6a1972ac45945c07138)`, `Ninja Release (-O3 -DNDEBUG -std=c++20 -Wall -Wextra -Wpedantic -ffp-contract=off, KR_BUILD_TESTS=OFF)`, built outside the clone
- **Binaries:** `main` `3,557,888` B (SHA-256 `dc81562b8c80cab7c2ff26ce2e9a00059a37f510cb97da9fde4c25d07fdbf7e0`); `mc3b` `3,672,576` B (SHA-256 `456b66f49c8fd17cb763fe040b0641df1616821e36a66328c0f43836324e760b`)
- **Host:** Lee's PC — `AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors, dual 96 MiB 3D V-Cache CCDs), 128 GB RAM, Windows 11 Pro`, KiCad `10.0.8`
- **Page mode:** ordinary pages (no `--large-pages`); verified `large_pages.status == "off"` and `large_pages.requested == false` on **`84 / 84`** runs
- **Slot state:** `exclusive` — zero competing router, compiler, build, or KiCad processes pre and post every timed block (`competing_pre == []`, `competing_post == []`)
- **Main-thread pinning (Step M3):** `--pin-main-cpu 20` (Core `10`, CCD`1`, mask `0x100000`, L3 `100,663,296` B; workers unrestricted on `0xffffffff`). Live audit across all `84` runs: **`19,062 / 19,062`** `main_mask_ok == true` and **`108,237 / 108,237`** `worker_all_full == true`.
- **Power plan & sleep guard:** `Power Scheme GUID: 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c  (High performance)`, AC power (`ACLineStatus = 1`), `STANDBYIDLE = 0`, `HIBERNATEIDLE = 0` verified unchanged pre & post every timed block; `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held throughout. Max per-run `|wall - monotonic|` drift: **`0.0029 s`**.

| Block | Scope | Elapsed (s) | Wall vs Monotonic Drift (s) | Competing pre / post | Power pre == post | Uptime pre -> post (s) | Commit / Phys pre -> post |
|---|---|---:|---:|---|---|---:|---:|
| **Block 1** | Step M3 Step 10 (`interf_u`, `coldfire`) | 358.5 | -0.0047 | `[]` / `[]` | YES | 106695 -> 107054 | 0.5710 -> 0.5729 |
| **Block 2A** | MC3b (`kit-dev-coldfire-xilinx_5213`) | 388.1 | -0.0050 | `[]` / `[]` | YES | 107168 -> 107557 | 0.5707 -> 0.5742 |
| **Block 2B** | MC3b (`ulx3s`, `glasgow_revC`) | 1999.4 | -0.0254 | `[]` / `[]` | YES | 107574 -> 109574 | 0.5718 -> 0.5716 |
| **Block 2C** | MC3b (`video`) | 2083.8 | -0.0272 | `[]` / `[]` | YES | 109587 -> 111672 | 0.5708 -> 0.5770 |
| **Block 3** | Step C8/C9 (`video` default vs `--escape-planner`) | 1863.8 | -0.0241 | `[]` / `[]` | YES | 111711 -> 113575 | 0.5773 -> 0.5786 |

### Pre-exported DSNs & Project Rules (KiCad 10.0.8, pours stripped)

| Board | DSN bytes | Normalized DSN SHA-256 (prefix) | Project rules |
|---|---:|---|---|
| `pic_programmer` | 519,753 | `084cd08682e3` | `--edge-clearance-um 10.0 --min-clearance-um 0.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0` |
| `interf_u` | 122,558 | `8b54ea319a21` | `--edge-clearance-um 0.0 --min-clearance-um 0.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0` |
| `kit-dev-coldfire-xilinx_5213` | 266,953 | `3e7189a952be` | `--edge-clearance-um 10.0 --min-clearance-um 100.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0` |
| `video` | 231,275 | `c63d1f481266` | `--edge-clearance-um 10.0 --min-clearance-um 100.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0` |
| `ulx3s` | 215,097 | `dc94c0d600e5` | *(none — default rules)* |
| `glasgow_revC` | 370,638 | `12e915dc9f6e` | `--edge-clearance-um 500.0 --min-clearance-um 0.0 --hole-clearance-um 250.0 --hole-to-hole-um 250.0` |

## 1. Block 1 — Step M3 Ticket Step 10 (Separate-Day `2026-12-15` Verification)

### 1A. Deployed `tools/ab_bench.py --pin-main-cpu 20 --require-identical` Direct Launcher Check

| Board | Variant `a` wall (s) | Variant `b` wall (s) | Sessions Match | Expansions Match | `main_mask_ok` | `worker_all_full` | Worker Checks |
|---|---:|---:|---|---|---|---|---:|
| `interf_u` | 5.291 | 5.228 | YES | YES | True | True | 252 |
| `kit-dev-coldfire-xilinx_5213` | 35.882 | 36.367 | YES | YES | True | True | 2099 |

### 1B. Separate-Day (`2026-12-15`) Balanced Interleaved `free` vs `--pin-main-cpu 20` (3 Alternating Rounds, `--threads 32`)

| Board | `free` med `[min..max]` (s) | `free` spread | `cpu20` med `[min..max]` (s) | `cpu20` spread | Paired wins | Median paired saving | Range verdict | Expansions (`pc/0018`) | `.ses` SHA-256 |
|---|---:|---:|---:|---:|---|---:|---|---:|---|
| `interf_u` | 6.332 `[6.297..6.472]` | 2.76% | **5.338** `[5.132..5.383]` | **4.70%** | **3 / 3** | **+16.82% (+1.089 s)** | faster | 28,873,633 | `3ec72ccca8ec` |
| `kit-dev-coldfire-xilinx_5213` | 43.119 `[43.005..44.007]` | 2.32% | **36.303** `[36.100..36.415]` | **0.87%** | **3 / 3** | **+16.05% (+6.904 s)** | faster | 119,400,347 | `e12344b274b1` |

Per-round wall times (s):

| Round | Board | Arm | Wall (s) | Router (s) | Main CPU (s) | Proc CPU (s) | `worker_all_full` | Drift (s) | `.ses` SHA-256 |
|---:|---|---|---:|---:|---:|---:|---|---:|---|
| 1 | `interf_u` | `free` | 6.297 | 6.084 | 5.859 | 6.234 | True | -0.0001 | `3ec72ccca8ec` |
| 1 | `interf_u` | `cpu20` | 5.132 | 4.934 | 4.688 | 5.094 | True | -0.0001 | `3ec72ccca8ec` |
| 1 | `kit-dev-coldfire-xilinx_5213` | `free` | 43.119 | 42.843 | 42.312 | 43.891 | True | -0.0006 | `e12344b274b1` |
| 1 | `kit-dev-coldfire-xilinx_5213` | `cpu20` | 36.415 | 36.157 | 35.484 | 36.922 | True | -0.0005 | `e12344b274b1` |
| 2 | `kit-dev-coldfire-xilinx_5213` | `cpu20` | 36.303 | 36.016 | 35.422 | 37.344 | True | -0.0005 | `e12344b274b1` |
| 2 | `kit-dev-coldfire-xilinx_5213` | `free` | 44.007 | 43.673 | 43.188 | 44.672 | True | -0.0006 | `e12344b274b1` |
| 2 | `interf_u` | `cpu20` | 5.383 | 5.081 | 4.828 | 5.125 | True | -0.0001 | `3ec72ccca8ec` |
| 2 | `interf_u` | `free` | 6.472 | 6.262 | 5.953 | 6.344 | True | -0.0001 | `3ec72ccca8ec` |
| 3 | `interf_u` | `free` | 6.332 | 6.144 | 5.906 | 6.297 | True | -0.0001 | `3ec72ccca8ec` |
| 3 | `interf_u` | `cpu20` | 5.338 | 5.104 | 4.875 | 5.188 | True | -0.0001 | `3ec72ccca8ec` |
| 3 | `kit-dev-coldfire-xilinx_5213` | `free` | 43.005 | 42.733 | 42.062 | 43.516 | True | -0.0006 | `e12344b274b1` |
| 3 | `kit-dev-coldfire-xilinx_5213` | `cpu20` | 36.100 | 35.835 | 35.141 | 36.609 | True | -0.0005 | `e12344b274b1` |

### 1C. KiCad 10.0.8 Regression Gate (`BASELINES`) & Determinism (`1t == 32t`)

| Board | Router routed | KiCad routed | Expansions | Vias | New DRC | Determinism (`1t == 32t`) |
|---|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | 20/20 | 20/20 | 51,955 | 0 | 0 | PASS (`5ac6e1e20abe`) |
| `complex_hierarchy` | 112/112 | 112/112 | 1,026,405 | 0 | 0 | PASS (`85bbb37fa91c`) |
| `pic_programmer` | 125/125 | 125/125 | 6,681,417 | 1 | 0 | PASS (`61f3e55a9280`) |
| `StickHub` | 224/226 | 224/226 | 3,355,339 | 49 | 0 | PASS (`e8bab4a7024c`) |
| `interf_u` | 197/200 | 197/200 | 28,873,633 | 66 | 0 | PASS (`41ac44db61ab`) |
| `pic_programmer-rules` | 125/125 | 125/125 | 6,283,959 | 1 | 0 | PASS (`efa0523a2f10`) |
| `complex_hierarchy-rules` | 112/112 | 112/112 | 1,085,769 | 0 | 0 | PASS (`19e2e8b481ff`) |
| `StickHub-rules` | 216/226 | 216/226 | 11,465,625 | 51 | 0 | PASS (`ae56e0643913`) |

**Step M3 Ticket Step 10 Verdict:** **PASS — Step M3 is ready to close as done.**

## 2. Block 2 — Hybrid Step MC3b (`PR #193`, head `cbc3c714`) Re-Qualification — Verdict: **KEEP**

### 2A. Kill Criterion A: `1t` and `8t` Flat-Mode Overhead (`<= 3.0%` bar, `scratch_mode == flat`)

| Board | Pair (`main` vs `mc3b`) | `mc3b` Mode | `main` med `[min..max]` (s) | Spread | `mc3b` med `[min..max]` (s) | Spread | Overhead % | Range Verdict | `<= 3.0%` Bar |
|---|---|---|---:|---:|---:|---:|---:|---|---|
| `kit-dev-coldfire-xilinx_5213` | `main-wb-1t` vs `mc3b-wb-1t` | `flat` | **35.86** `[35.78..36.34]` | 1.55% | **35.91** `[35.80..36.49]` | 1.91% | **+0.14%** | not resolved | **PASS** |
| `kit-dev-coldfire-xilinx_5213` | `main-wb-8t` vs `mc3b-wb-8t` | `flat` | **14.41** `[14.26..14.47]` | 1.47% | **13.85** `[13.79..14.13]` | 2.48% | **-3.83%** | faster | **PASS** |
| `ulx3s` | `main-wb-1t` vs `mc3b-wb-1t` | `flat` | **146.90** `[144.25..149.06]` | 3.27% | **145.24** `[143.27..146.68]` | 2.34% | **-1.14%** | not resolved | **PASS** |
| `glasgow_revC` | `main-wb-1t` vs `mc3b-wb-1t` | `flat` | **98.49** `[96.76..111.09]` | 14.55% | **98.95** `[93.06..108.18]` | 15.27% | **+0.46%** | not resolved | **PASS** |
| `video` | `main-wb-1t` vs `mc3b-wb-1t` | `flat` | **224.53** `[224.37..224.77]` | 0.18% | **213.04** `[210.89..217.49]` | 3.10% | **-5.12%** | faster | **PASS** |

*Note on `glasgow_revC` `1t` spread (`14.55%` / `15.27%`):* Round 3 shifted upward on both interleaved arms together (`main-wb-1t` `111.09 s`, `mc3b-wb-1t` `108.18 s`, paired delta `-2.62%`, vs Rounds 1–2 at `93–99 s`). Interleaved pairing resolves this cleanly (`+0.46%` median, `not resolved`, well inside the `<= 3.0%` flat-mode bar).

### 2B. Kill Criterion B1: Shipped Default `--max-scratch-mb 2048` (`mc3b-wb-def2g` vs `main-wb-def2g`)

| Board | Workers (`main -> mc3b`) | `mc3b` Mode | `main-wb-def2g` `[min..max]` (s) | Spread | `mc3b-wb-def2g` `[min..max]` (s) | Spread | Speedup | Δ Wall % | Range Verdict | Peak PF `main -> mc3b` (MiB) | CPU % `main -> mc3b` | Bar |
|---|---:|---|---:|---:|---:|---:|---:|---:|---|---:|---:|---|
| `video` | `4 -> 16` | `paged` | **93.01** `[92.53..93.15]` | 0.67% | **66.03** `[65.19..67.13]` | 2.94% | **1.41×** | **-29.01%** | faster | 3870 -> **4492** | 8.9% -> 15.1% | **PASS** |
| `kit-dev-coldfire-xilinx_5213` | `9 -> 20` | `paged` | **14.22** `[14.15..14.43]` | 1.99% | **14.57** `[14.06..14.60]` | 3.72% | **0.98×** | **+2.42%** | not resolved | 2985 -> **2777** | 10.2% -> 11.5% | **PASS** |
| `ulx3s` | `32 -> 32` | `flat` | **26.57** `[26.42..26.69]` | 1.04% | **25.90** `[25.73..27.05]` | 5.12% | **1.03×** | **-2.51%** | not resolved | 3134 -> **3132** | 30.2% -> 30.3% | **PASS** |
| `glasgow_revC` | `32 -> 32` | `flat` | **55.43** `[53.53..55.95]` | 4.36% | **54.78** `[54.69..58.01]` | 6.06% | **1.01×** | **-1.18%** | not resolved | 2256 -> **2251** | 22.9% -> 22.7% | **PASS** |

### 2C. Kill Criterion B2: Matched `16` Workers on `video` (`mc3b-wb-def2g` `16w` Paged `2 GiB` vs `main-wb-16t` `16w` Flat `24 GiB`)

| Metric | `main-wb-16t` (`16w` flat, `--max-scratch-mb 24576`) | `mc3b-wb-def2g` (`16w` paged, default `2 GiB`) | Delta / Comparison |
|---|---:|---:|---:|
| Wall median `[min..max]` (s) | **64.59** `[64.43..64.71]` (0.42%) | **66.03** `[65.19..67.13]` (2.94%) | **+2.23%** (`0.98×`, `slower`) |
| Peak Private Commit (MiB) | 11751.8 | **4491.6** | **`2.62×` less RAM** |
| Windows Page Faults | 3,606,849 | **2,288,926** | **-36.54%** |
| `recycle_warm()` Warm Tile Reuses / Recycles / Slab Frees | 0 / 0 / 0 | **3,398,311 / 1,424 / 2,480** | Zero-fill avoided on warm tiles |

### 2D. Full Arm Summary (All 4 Boards, `--wide-batch`, Pinned `CPU 20`)

| Board | Arm | Mode | W | Wall med `[min..max]` (s) | Spread | Router (s) | CPU (s) | Eff. Cores | CPU % | Peak WS (MiB) | Peak PF (MiB) | Page Faults | Recycles / Frees / Warm Reuses |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `kit-dev-coldfire-xilinx_5213` | `main-wb-1t` | `flat` | 1 | **35.86** `[35.78..36.34]` | 1.55% | 35.56 | 35.53 | 0.99 | 3.1% | 734 | 738 | 224,039 | 0 / 0 / 0 |
| `kit-dev-coldfire-xilinx_5213` | `mc3b-wb-1t` | `flat` | 1 | **35.91** `[35.80..36.49]` | 1.91% | 35.61 | 35.52 | 0.99 | 3.1% | 733 | 738 | 223,445 | 0 / 0 / 0 |
| `kit-dev-coldfire-xilinx_5213` | `main-wb-8t` | `flat` | 8 | **14.41** `[14.26..14.47]` | 1.47% | 14.08 | 46.42 | 3.22 | 10.1% | 2697 | 2728 | 747,012 | 0 / 0 / 0 |
| `kit-dev-coldfire-xilinx_5213` | `mc3b-wb-8t` | `flat` | 8 | **13.85** `[13.79..14.13]` | 2.48% | 13.50 | 44.62 | 3.16 | 9.9% | 2696 | 2727 | 747,363 | 0 / 0 / 0 |
| `kit-dev-coldfire-xilinx_5213` | `main-wb-def2g` | `flat` | 9 | **14.22** `[14.15..14.43]` | 1.99% | 13.90 | 46.44 | 3.27 | 10.2% | 2951 | 2985 | 816,021 | 0 / 0 / 0 |
| `kit-dev-coldfire-xilinx_5213` | `mc3b-wb-def2g` | `paged` | 20 | **14.57** `[14.06..14.60]` | 3.72% | 14.16 | 53.64 | 3.68 | 11.5% | 2707 | 2777 | 779,497 | 190 / 45 / 381,449 |
| `ulx3s` | `main-wb-1t` | `flat` | 1 | **146.90** `[144.25..149.06]` | 3.27% | 146.69 | 146.12 | 0.99 | 3.1% | 239 | 246 | 115,650 | 0 / 0 / 0 |
| `ulx3s` | `mc3b-wb-1t` | `flat` | 1 | **145.24** `[143.27..146.68]` | 2.34% | 145.02 | 144.22 | 0.99 | 3.1% | 239 | 246 | 115,313 | 0 / 0 / 0 |
| `ulx3s` | `main-wb-def2g` | `flat` | 32 | **26.57** `[26.42..26.69]` | 1.04% | 26.17 | 256.98 | 9.67 | 30.2% | 3040 | 3134 | 927,921 | 0 / 0 / 0 |
| `ulx3s` | `mc3b-wb-def2g` | `flat` | 32 | **25.90** `[25.73..27.05]` | 5.12% | 25.46 | 251.47 | 9.71 | 30.3% | 3039 | 3132 | 927,687 | 0 / 0 / 0 |
| `glasgow_revC` | `main-wb-1t` | `flat` | 1 | **98.49** `[96.76..111.09]` | 14.55% | 98.22 | 97.89 | 0.99 | 3.1% | 184 | 183 | 83,757 | 0 / 0 / 0 |
| `glasgow_revC` | `mc3b-wb-1t` | `flat` | 1 | **98.95** `[93.06..108.18]` | 15.27% | 98.73 | 97.72 | 0.99 | 3.1% | 183 | 182 | 85,197 | 0 / 0 / 0 |
| `glasgow_revC` | `main-wb-def2g` | `flat` | 32 | **55.43** `[53.53..55.95]` | 4.36% | 55.02 | 406.78 | 7.34 | 22.9% | 2202 | 2256 | 643,004 | 0 / 0 / 0 |
| `glasgow_revC` | `mc3b-wb-def2g` | `flat` | 32 | **54.78** `[54.69..58.01]` | 6.06% | 54.44 | 399.98 | 7.26 | 22.7% | 2198 | 2251 | 644,325 | 0 / 0 / 0 |
| `video` | `main-wb-1t` | `flat` | 1 | **224.53** `[224.37..224.77]` | 0.18% | 224.25 | 223.17 | 0.99 | 3.1% | 1547 | 1598 | 852,580 | 0 / 0 / 0 |
| `video` | `mc3b-wb-1t` | `flat` | 1 | **213.04** `[210.89..217.49]` | 3.10% | 212.78 | 211.92 | 0.99 | 3.1% | 1547 | 1598 | 851,985 | 0 / 0 / 0 |
| `video` | `main-wb-def2g` | `flat` | 4 | **93.01** `[92.53..93.15]` | 0.67% | 92.67 | 266.31 | 2.86 | 8.9% | 3728 | 3870 | 1,519,845 | 0 / 0 / 0 |
| `video` | `mc3b-wb-def2g` | `paged` | 16 | **66.03** `[65.19..67.13]` | 2.94% | 65.57 | 316.77 | 4.83 | 15.1% | 4243 | 4492 | 2,288,926 | 1,424 / 2,480 / 3,398,311 |
| `video` | `main-wb-16t` | `flat` | 16 | **64.59** `[64.43..64.71]` | 0.42% | 63.82 | 313.59 | 4.85 | 15.2% | 11484 | 11752 | 3,606,849 | 0 / 0 / 0 |

### 2E. Per-Phase Median Seconds (`video`, `--wide-batch`)

| Phase | `main-wb-1t` | `mc3b-wb-1t` | `main-wb-def2g` | `mc3b-wb-def2g` | `main-wb-16t` |
|---|---:|---:|---:|---:|---:|
| `static build` | 0.722 | 0.751 | 0.769 | 0.706 | 0.730 |
| `negotiate 1` | 3.021 | 2.870 | 1.076 | 0.524 | 0.660 |
| **`negotiate` (all passes)** | 138.572 | 130.187 | 45.739 | 25.209 | 24.835 |
| `endgame` | 14.077 | 14.015 | 14.232 | 14.358 | 14.133 |
| `second chance` | 28.436 | 27.126 | 12.403 | 10.789 | 10.405 |
| `repair` | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 |
| `cleanup` | 12.314 | 11.674 | 4.162 | 1.457 | 1.548 |
| `cleanup second chance` | 1.633 | 1.630 | 1.681 | 1.677 | 1.696 |
| `via pair removal` | 0.465 | 0.522 | 0.509 | 0.505 | 0.564 |
| **`layer-change reroute`** | 27.931 | 26.983 | 12.800 | 10.379 | 9.753 |
| `smoothing` | 0.107 | 0.109 | 0.106 | 0.112 | 0.103 |
| `verify` | 0.029 | 0.026 | 0.025 | 0.027 | 0.025 |
| **Wall total (s)** | **224.533** | **213.045** | **93.011** | **66.025** | **64.588** |

### 2F. Per-Phase Median Seconds (`kit-dev-coldfire-xilinx_5213`, `--wide-batch`)

| Phase | `main-wb-1t` | `mc3b-wb-1t` | `main-wb-8t` | `mc3b-wb-8t` | `main-wb-def2g` | `mc3b-wb-def2g` |
|---|---:|---:|---:|---:|---:|---:|
| `static build` | 0.366 | 0.378 | 0.410 | 0.386 | 0.395 | 0.342 |
| `negotiate 1` | 1.011 | 1.018 | 0.258 | 0.261 | 0.250 | 0.256 |
| **`negotiate` (all passes)** | 23.511 | 23.501 | 9.107 | 8.771 | 9.092 | 9.549 |
| `endgame` | 0.173 | 0.182 | 0.182 | 0.168 | 0.187 | 0.189 |
| `second chance` | 0.200 | 0.221 | 0.205 | 0.193 | 0.216 | 0.213 |
| `repair` | 0.195 | 0.204 | 0.200 | 0.185 | 0.219 | 0.206 |
| `cleanup` | 3.092 | 2.977 | 0.589 | 0.565 | 0.607 | 0.428 |
| `cleanup second chance` | 0.116 | 0.101 | 0.116 | 0.099 | 0.119 | 0.115 |
| `via pair removal` | 0.219 | 0.205 | 0.236 | 0.194 | 0.219 | 0.198 |
| **`layer-change reroute`** | 7.671 | 7.788 | 2.994 | 2.898 | 2.837 | 2.815 |
| `smoothing` | 0.044 | 0.049 | 0.044 | 0.048 | 0.043 | 0.043 |
| `verify` | 0.010 | 0.010 | 0.010 | 0.011 | 0.009 | 0.009 |
| **Wall total (s)** | **35.856** | **35.905** | **14.406** | **13.854** | **14.223** | **14.566** |

### 2G. Kill Criterion C: 100% Bit-Identity & Determinism (`mc3b == main`, All Thread Counts)

| Board | Timed Runs | Arms Verified | Routed | Expansions | Normalized `.ses` SHA-256 (prefix) | Exact Match |
|---|---:|---|---:|---:|---|---|
| `kit-dev-coldfire-xilinx_5213` | 18 | 6 arms | `533/534` | `122,358,192` | `311d3025a80f` | **PASS** |
| `ulx3s` | 12 | 4 arms | `688/831` | `636,497,627` | `6fbe36c7a845` | **PASS** |
| `glasgow_revC` | 12 | 4 arms | `802/879` | `350,606,501` | `c40bfb92221a` | **PASS** |
| `video` | 15 | 5 arms | `1420/1458` | `859,756,527` | `52be1eaef843` | **PASS** |

### 2H. Block 2 Per-Round Chronological Runs (All 57 Timed Runs)

| Sub | R | Board | Arm | Mode | W | Wall (s) | Router (s) | Neg (s) | LCR (s) | CPU (s) | Peak PF (MiB) | Page Faults | Warm Reuses | Drift (s) | `.ses` SHA-256 |
|---|---:|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 2A | 1 | `kit-dev-coldfire-xilinx_5213` | `main-wb-1t` | `flat` | 1 | 35.781 | 35.561 | 23.400 | 7.671 | 35.48 | 738 | 223,724 | 0 | -0.0005 | `311d3025a80f` |
| 2A | 1 | `kit-dev-coldfire-xilinx_5213` | `mc3b-wb-1t` | `flat` | 1 | 36.488 | 36.133 | 23.816 | 7.879 | 35.97 | 738 | 224,711 | 0 | -0.0005 | `311d3025a80f` |
| 2A | 1 | `kit-dev-coldfire-xilinx_5213` | `main-wb-8t` | `flat` | 8 | 14.261 | 13.988 | 9.013 | 2.998 | 46.42 | 2728 | 747,012 | 0 | -0.0002 | `311d3025a80f` |
| 2A | 1 | `kit-dev-coldfire-xilinx_5213` | `mc3b-wb-8t` | `flat` | 8 | 13.854 | 13.504 | 8.771 | 2.898 | 43.84 | 2727 | 746,747 | 0 | -0.0002 | `311d3025a80f` |
| 2A | 1 | `kit-dev-coldfire-xilinx_5213` | `main-wb-def2g` | `flat` | 9 | 14.147 | 13.853 | 9.051 | 2.837 | 46.77 | 2988 | 816,181 | 0 | -0.0002 | `311d3025a80f` |
| 2A | 1 | `kit-dev-coldfire-xilinx_5213` | `mc3b-wb-def2g` | `paged` | 20 | 14.058 | 13.706 | 9.153 | 2.815 | 51.38 | 2777 | 779,497 | 381,449 | -0.0002 | `311d3025a80f` |
| 2A | 2 | `kit-dev-coldfire-xilinx_5213` | `mc3b-wb-def2g` | `paged` | 20 | 14.600 | 14.165 | 9.724 | 2.713 | 53.88 | 2771 | 777,983 | 379,201 | -0.0002 | `311d3025a80f` |
| 2A | 2 | `kit-dev-coldfire-xilinx_5213` | `main-wb-def2g` | `flat` | 9 | 14.431 | 14.137 | 9.092 | 2.927 | 46.25 | 2985 | 816,021 | 0 | -0.0002 | `311d3025a80f` |
| 2A | 2 | `kit-dev-coldfire-xilinx_5213` | `mc3b-wb-8t` | `flat` | 8 | 13.789 | 13.410 | 8.754 | 2.816 | 45.00 | 2728 | 747,565 | 0 | -0.0002 | `311d3025a80f` |
| 2A | 2 | `kit-dev-coldfire-xilinx_5213` | `main-wb-8t` | `flat` | 8 | 14.406 | 14.083 | 9.292 | 2.780 | 46.44 | 2730 | 748,057 | 0 | -0.0002 | `311d3025a80f` |
| 2A | 2 | `kit-dev-coldfire-xilinx_5213` | `mc3b-wb-1t` | `flat` | 1 | 35.905 | 35.615 | 23.501 | 7.788 | 35.52 | 738 | 223,445 | 0 | -0.0005 | `311d3025a80f` |
| 2A | 2 | `kit-dev-coldfire-xilinx_5213` | `main-wb-1t` | `flat` | 1 | 35.856 | 35.560 | 23.511 | 7.685 | 35.53 | 738 | 224,039 | 0 | -0.0005 | `311d3025a80f` |
| 2A | 3 | `kit-dev-coldfire-xilinx_5213` | `mc3b-wb-8t` | `flat` | 8 | 14.133 | 13.826 | 8.898 | 3.024 | 44.62 | 2727 | 747,363 | 0 | -0.0002 | `311d3025a80f` |
| 2A | 3 | `kit-dev-coldfire-xilinx_5213` | `main-wb-def2g` | `flat` | 9 | 14.223 | 13.901 | 9.139 | 2.737 | 46.44 | 2921 | 799,043 | 0 | -0.0002 | `311d3025a80f` |
| 2A | 3 | `kit-dev-coldfire-xilinx_5213` | `mc3b-wb-def2g` | `paged` | 20 | 14.566 | 14.182 | 9.549 | 2.820 | 53.64 | 2784 | 780,694 | 381,706 | -0.0002 | `311d3025a80f` |
| 2A | 3 | `kit-dev-coldfire-xilinx_5213` | `main-wb-1t` | `flat` | 1 | 36.336 | 36.109 | 24.041 | 7.566 | 35.98 | 738 | 224,188 | 0 | -0.0005 | `311d3025a80f` |
| 2A | 3 | `kit-dev-coldfire-xilinx_5213` | `mc3b-wb-1t` | `flat` | 1 | 35.801 | 35.571 | 23.494 | 7.749 | 35.50 | 738 | 223,231 | 0 | -0.0005 | `311d3025a80f` |
| 2A | 3 | `kit-dev-coldfire-xilinx_5213` | `main-wb-8t` | `flat` | 8 | 14.473 | 14.077 | 9.107 | 2.994 | 45.56 | 2727 | 746,619 | 0 | -0.0002 | `311d3025a80f` |
| 2B | 1 | `ulx3s` | `main-wb-1t` | `flat` | 1 | 144.255 | 143.965 | 99.448 | 4.634 | 143.45 | 246 | 115,516 | 0 | -0.0018 | `6fbe36c7a845` |
| 2B | 1 | `ulx3s` | `mc3b-wb-1t` | `flat` | 1 | 145.235 | 145.022 | 99.471 | 4.551 | 144.22 | 246 | 115,217 | 0 | -0.0018 | `6fbe36c7a845` |
| 2B | 1 | `ulx3s` | `main-wb-def2g` | `flat` | 32 | 26.570 | 26.171 | 11.934 | 1.391 | 256.98 | 3133 | 927,921 | 0 | -0.0003 | `6fbe36c7a845` |
| 2B | 1 | `ulx3s` | `mc3b-wb-def2g` | `flat` | 32 | 27.053 | 26.538 | 12.179 | 1.390 | 254.69 | 3128 | 926,509 | 0 | -0.0003 | `6fbe36c7a845` |
| 2B | 1 | `glasgow_revC` | `main-wb-1t` | `flat` | 1 | 98.493 | 98.225 | 23.342 | 4.734 | 97.89 | 183 | 83,757 | 0 | -0.0012 | `c40bfb92221a` |
| 2B | 1 | `glasgow_revC` | `mc3b-wb-1t` | `flat` | 1 | 93.065 | 92.839 | 22.219 | 4.920 | 92.41 | 182 | 84,878 | 0 | -0.0012 | `c40bfb92221a` |
| 2B | 1 | `glasgow_revC` | `main-wb-def2g` | `flat` | 32 | 55.952 | 55.514 | 9.559 | 1.378 | 407.80 | 2256 | 643,004 | 0 | -0.0007 | `c40bfb92221a` |
| 2B | 1 | `glasgow_revC` | `mc3b-wb-def2g` | `flat` | 32 | 54.778 | 54.443 | 9.503 | 1.405 | 397.61 | 2212 | 631,330 | 0 | -0.0007 | `c40bfb92221a` |
| 2B | 2 | `glasgow_revC` | `mc3b-wb-def2g` | `flat` | 32 | 54.690 | 54.366 | 9.245 | 1.376 | 399.98 | 2267 | 646,189 | 0 | -0.0007 | `c40bfb92221a` |
| 2B | 2 | `glasgow_revC` | `main-wb-def2g` | `flat` | 32 | 55.430 | 55.018 | 9.631 | 1.347 | 406.78 | 2258 | 648,261 | 0 | -0.0007 | `c40bfb92221a` |
| 2B | 2 | `glasgow_revC` | `mc3b-wb-1t` | `flat` | 1 | 98.950 | 98.733 | 22.636 | 4.900 | 97.72 | 182 | 85,197 | 0 | -0.0012 | `c40bfb92221a` |
| 2B | 2 | `glasgow_revC` | `main-wb-1t` | `flat` | 1 | 96.764 | 96.545 | 22.522 | 5.026 | 96.22 | 182 | 85,468 | 0 | -0.0012 | `c40bfb92221a` |
| 2B | 2 | `ulx3s` | `mc3b-wb-def2g` | `flat` | 32 | 25.727 | 25.318 | 11.490 | 1.341 | 250.77 | 3139 | 928,218 | 0 | -0.0003 | `6fbe36c7a845` |
| 2B | 2 | `ulx3s` | `main-wb-def2g` | `flat` | 32 | 26.417 | 25.944 | 11.992 | 1.403 | 258.38 | 3134 | 927,401 | 0 | -0.0003 | `6fbe36c7a845` |
| 2B | 2 | `ulx3s` | `mc3b-wb-1t` | `flat` | 1 | 146.678 | 146.485 | 98.825 | 5.154 | 145.70 | 246 | 115,441 | 0 | -0.0019 | `6fbe36c7a845` |
| 2B | 2 | `ulx3s` | `main-wb-1t` | `flat` | 1 | 149.065 | 148.827 | 103.098 | 4.506 | 148.25 | 246 | 115,674 | 0 | -0.0019 | `6fbe36c7a845` |
| 2B | 3 | `ulx3s` | `main-wb-def2g` | `flat` | 32 | 26.692 | 26.166 | 11.940 | 1.407 | 256.75 | 3139 | 929,053 | 0 | -0.0003 | `6fbe36c7a845` |
| 2B | 3 | `ulx3s` | `mc3b-wb-def2g` | `flat` | 32 | 25.905 | 25.464 | 11.515 | 1.418 | 251.47 | 3132 | 927,687 | 0 | -0.0003 | `6fbe36c7a845` |
| 2B | 3 | `ulx3s` | `main-wb-1t` | `flat` | 1 | 146.904 | 146.695 | 101.808 | 4.507 | 146.12 | 246 | 115,650 | 0 | -0.0019 | `6fbe36c7a845` |
| 2B | 3 | `ulx3s` | `mc3b-wb-1t` | `flat` | 1 | 143.274 | 143.056 | 98.003 | 4.334 | 142.52 | 246 | 115,313 | 0 | -0.0018 | `6fbe36c7a845` |
| 2B | 3 | `glasgow_revC` | `main-wb-def2g` | `flat` | 32 | 53.535 | 53.156 | 9.350 | 1.384 | 399.77 | 2217 | 632,884 | 0 | -0.0007 | `c40bfb92221a` |
| 2B | 3 | `glasgow_revC` | `mc3b-wb-def2g` | `flat` | 32 | 58.010 | 57.638 | 9.566 | 1.513 | 414.75 | 2251 | 644,325 | 0 | -0.0007 | `c40bfb92221a` |
| 2B | 3 | `glasgow_revC` | `main-wb-1t` | `flat` | 1 | 111.094 | 110.864 | 24.108 | 6.146 | 109.44 | 183 | 83,341 | 0 | -0.0014 | `c40bfb92221a` |
| 2B | 3 | `glasgow_revC` | `mc3b-wb-1t` | `flat` | 1 | 108.178 | 107.898 | 26.863 | 5.135 | 106.89 | 182 | 85,752 | 0 | -0.0014 | `c40bfb92221a` |
| 2C | 1 | `video` | `main-wb-1t` | `flat` | 1 | 224.773 | 224.487 | 136.344 | 29.722 | 223.62 | 1598 | 853,017 | 0 | -0.0029 | `52be1eaef843` |
| 2C | 1 | `video` | `mc3b-wb-1t` | `flat` | 1 | 217.487 | 217.160 | 132.930 | 27.534 | 216.19 | 1598 | 851,985 | 0 | -0.0028 | `52be1eaef843` |
| 2C | 1 | `video` | `main-wb-def2g` | `flat` | 4 | 93.011 | 92.674 | 45.831 | 13.298 | 267.47 | 3870 | 1,520,615 | 0 | -0.0012 | `52be1eaef843` |
| 2C | 1 | `video` | `mc3b-wb-def2g` | `paged` | 16 | 67.134 | 66.646 | 26.650 | 10.956 | 324.41 | 4490 | 2,255,427 | 3,398,311 | -0.0009 | `52be1eaef843` |
| 2C | 1 | `video` | `main-wb-16t` | `flat` | 16 | 64.706 | 63.949 | 24.918 | 10.008 | 313.59 | 11753 | 3,606,849 | 0 | -0.0008 | `52be1eaef843` |
| 2C | 2 | `video` | `main-wb-16t` | `flat` | 16 | 64.588 | 63.817 | 24.835 | 9.753 | 315.62 | 11633 | 3,576,171 | 0 | -0.0008 | `52be1eaef843` |
| 2C | 2 | `video` | `mc3b-wb-def2g` | `paged` | 16 | 65.191 | 64.629 | 25.191 | 10.169 | 316.77 | 4493 | 2,296,512 | 3,395,664 | -0.0009 | `52be1eaef843` |
| 2C | 2 | `video` | `main-wb-def2g` | `flat` | 4 | 92.532 | 92.138 | 45.033 | 12.312 | 263.16 | 3871 | 1,519,185 | 0 | -0.0012 | `52be1eaef843` |
| 2C | 2 | `video` | `mc3b-wb-1t` | `flat` | 1 | 210.890 | 210.619 | 129.430 | 26.363 | 209.64 | 1597 | 850,988 | 0 | -0.0027 | `52be1eaef843` |
| 2C | 2 | `video` | `main-wb-1t` | `flat` | 1 | 224.533 | 224.251 | 138.572 | 27.200 | 223.08 | 1598 | 852,580 | 0 | -0.0029 | `52be1eaef843` |
| 2C | 3 | `video` | `main-wb-def2g` | `flat` | 4 | 93.155 | 92.808 | 45.739 | 12.800 | 266.31 | 3870 | 1,519,845 | 0 | -0.0012 | `52be1eaef843` |
| 2C | 3 | `video` | `mc3b-wb-def2g` | `paged` | 16 | 66.025 | 65.574 | 25.209 | 10.379 | 316.59 | 4492 | 2,288,926 | 3,398,121 | -0.0009 | `52be1eaef843` |
| 2C | 3 | `video` | `main-wb-16t` | `flat` | 16 | 64.432 | 63.717 | 24.487 | 9.571 | 311.69 | 11752 | 3,607,108 | 0 | -0.0008 | `52be1eaef843` |
| 2C | 3 | `video` | `main-wb-1t` | `flat` | 1 | 224.367 | 224.068 | 138.715 | 27.931 | 223.17 | 1599 | 852,077 | 0 | -0.0029 | `52be1eaef843` |
| 2C | 3 | `video` | `mc3b-wb-1t` | `flat` | 1 | 213.045 | 212.784 | 130.187 | 26.983 | 211.92 | 1598 | 852,889 | 0 | -0.0028 | `52be1eaef843` |

## 3. Block 3 — Step C8 / Step C9 Exclusive `video` Interleaved M2 A/B (`origin/main` `842c6d68`)

Deployed `tools/ab_bench.py --pin-main-cpu 20 --idle --rounds 3` comparing `default` (`--threads 32`) vs `--escape-planner` (`--threads 32`) on `video` (3 alternating rounds `AB / BA / AB`, ordinary pages, exclusive slot).

| Arm | Wall med `[min..max]` (s) | Spread | Router med (s) | Routed | Vias | Expansions | Ratio vs `default` | Range Verdict | `.ses` SHA-256 |
|---|---:|---:|---:|---:|---:|---:|---:|---|---|
| `default` | **283.70** `[279.13..287.05]` | 2.79% | 283.32 | `1429/1458` | 902 | 1,170,228,205 | 1.000× | baseline | `b3e7b0a092ac` |
| `--escape-planner` | **337.26** `[337.16..337.86]` | 0.21% | 336.83 | **`1435/1458`** (`+6`) | **942** (`+40`) | 1,408,449,692 | **1.189×** (`+18.88%`) | **slower** | `249acd9f35bf` |

Per-round chronological runs (`AB / BA / AB`):

| Round | Variant | Wall (s) | Router (s) | Main CPU (s) | Proc CPU (s) | Routed | Vias | Expansions | `worker_all_full` | `.ses` SHA-256 |
|---:|---|---:|---:|---:|---:|---:|---:|---:|---|---|
| 1 | `default` | 279.126 | 278.806 | 256.734 | 289.438 | `1429/1458` | 902 | 1,170,228,205 | True | `b3e7b0a092ac` |
| 1 | `escape` | 337.860 | 337.532 | 304.656 | 348.828 | `1435/1458` | 942 | 1,408,449,692 | True | `249acd9f35bf` |
| 2 | `escape` | 337.163 | 336.829 | 303.516 | 348.469 | `1435/1458` | 942 | 1,408,449,692 | True | `249acd9f35bf` |
| 2 | `default` | 287.047 | 286.665 | 264.828 | 297.422 | `1429/1458` | 902 | 1,170,228,205 | True | `b3e7b0a092ac` |
| 3 | `default` | 283.703 | 283.318 | 261.203 | 293.859 | `1429/1458` | 902 | 1,170,228,205 | True | `b3e7b0a092ac` |
| 3 | `escape` | 337.260 | 336.827 | 304.219 | 348.234 | `1435/1458` | 942 | 1,408,449,692 | True | `249acd9f35bf` |

Per-phase median seconds (`video`, `default` vs `--escape-planner`):

| Phase | `default` (s) | `--escape-planner` (s) | Delta (s) |
|---|---:|---:|---:|
| `escape planning` | 0.000 | 0.613 | +0.613 |
| `static build` | 0.743 | 0.737 | -0.006 |
| **`negotiate` (all passes)** | 173.039 | 230.085 | +57.046 |
| `endgame` | 14.521 | 9.486 | -5.035 |
| `second chance` | 38.402 | 43.041 | +4.639 |
| `repair` | 0.000 | 0.000 | +0.000 |
| `cleanup` | 17.922 | 18.309 | +0.387 |
| `cleanup second chance` | 0.874 | 2.504 | +1.630 |
| `via pair removal` | 0.539 | 0.545 | +0.006 |
| `layer-change reroute` | 37.586 | 31.022 | -6.564 |
| `smoothing` | 0.133 | 0.131 | -0.002 |
| `finish escapes` | 0.000 | 0.001 | +0.001 |
| `verify` | 0.027 | 0.027 | +0.000 |
| **Wall total (s)** | **283.703** | **337.260** | **+53.557** |

### 3B. Complete 4/4 Step C9 Promotion Scorecard for Lee (`--escape-planner` Default Decision)

| # | Step C9 Promotion Bar | Target | Old C7 (`#186`) | New C8 (`#192` + this M2 A/B) | Verdict |
|---:|---|---|---|---|---|
| 1 | `kit-dev-coldfire-xilinx_5213` completion (KiCad 10.0.8) | `534 / 534` | `534 / 534`, 373 vias | **`534 / 534`**, 354 vias (`PLANNER_BASELINES` PASS) | **PASS** |
| 2 | Extra vias across all 8 KiCad demos vs `pc/0018` (`1,309`) | `<= +15.0%` (`<= 1,505`) | `1,791` (`+482` / `+36.82%`) **FAIL** | **`1,452`** (`+143` / **`+10.92%`**, `-339` vs C7) | **PASS** |
| 3 | Clean DRC & zero timeouts across demos + key KRT | `0` new DRC, no timeout | `watchy` 7 DRC, `haasoscope` 1,200 s timeout **FAIL** | **`0` new DRC** across all 8 demos + all 5 key KRT; `haasoscope` completes (`318/544`) | **PASS** |
| 4 | `video` speed vs default (Step M2 exclusive interleaved A/B) | `<= 1.00×` (no slower) | `2.60×` slower (`245.51 -> 638.20 s`) **FAIL** | **`1.189×`** (`283.70 -> 337.26 s`, **`+18.88%`**, `slower`; `+6` routed `1,435/1,458`, `1,408.4M` vs `1,170.2M` exp) | **FAIL** |

**Step C9 Recommendation for Lee:** **3 / 4** promotion bars pass (`coldfire 534/534`, demo vias `+10.92% <= +15%`, zero new DRC / zero timeouts, plus `+9` demo connections including `+6` on `video` at `1,435/1,458`), while bar #4 (`video` no slower than default) misses at **`1.189×`** (`+18.88%`, down from `2.60×` in C7). Lee decides in Step C9 whether to keep `--escape-planner` opt-in under the strict `<= 1.00×` speed bar or accept `1.189×` on `video` in exchange for `+9` clean demo connections (`coldfire 534/534` and `video 1,435/1,458`).

