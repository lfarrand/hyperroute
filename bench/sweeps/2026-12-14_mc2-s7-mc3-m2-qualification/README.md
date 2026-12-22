# Exclusive-Slot Step M2 PC Timing Qualification: Step MC2 (`#190`), Step S7 (`#191`), and Step MC3 (`PR #193`) (2026-12-14)

Exclusive-slot PC timing qualification under the Step M2 [PC timing protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol) with Step M3 CCD1 main-thread pinning (`--pin-main-cpu 20`, workers unrestricted on `0xffffffff`), comparing `origin/main` (`9476c0f0` — includes MC2 `#190`, S7 `#191`, C8 `#192`, flat worker scratch) against **PR `#193`** (`1178ee45` — Step MC3 2-level `32×32` tile-paged per-worker A* scratch) across `kit-dev-coldfire-xilinx_5213`, `ulx3s`, `glasgow_revC`, and `video`.

Raw sanitized telemetry for all **97 runs** (`4` discarded warm-ups + `93` timed runs, zero local paths): [results.json](results.json).

## Executive Verdicts

- **Step MC2 (`#190` — parallel `layer-change reroute` under `--wide-batch`):** **PASS**
  - `video` `layer-change reroute` (`1t -> 8t`): **`2.56×`** on `main` (`26.90 s -> 10.53 s`, `faster`), **`2.83×`** on `mc3` (`32.10 s -> 11.34 s`, `faster`) vs `>= 2.5×` kill bar (`16t`: `2.61×` main / `3.14×` mc3).
  - `kit-dev-coldfire-xilinx_5213` `layer-change reroute` (`1t -> 8t`): **`2.56×`** on `main` (`7.71 s -> 3.01 s`, `faster`), **`3.00×`** on `mc3` (`9.34 s -> 3.12 s`, `faster`) vs `>= 2.5×` kill bar (`16t`: `2.69×` main / `3.29×` mc3).
- **Step S10 (Plan item 13 — full late phases `8t` vs `1t`, `>= 3.0×` bar) re-scored post-MC2:**
  - `video` full late (`endgame + 2nd chance + repair + cleanup + cleanup 2nd + via pair + layer-change`): **`2.11×`** (`main`, `84.11 -> 39.87 s`) / **`2.21×`** (`mc3`, `87.81 -> 39.68 s`) — **SHORT** of `>= 3.0×` (pre-C6 late: `1.95×` main / `1.99×` mc3).
  - `kit-dev-coldfire-xilinx_5213` full late (`endgame + 2nd chance + repair + cleanup + cleanup 2nd + via pair + layer-change`): **`2.54×`** (`main`, `11.61 -> 4.57 s`) / **`2.88×`** (`mc3`, `13.25 -> 4.61 s`) — **SHORT** of `>= 3.0×` (pre-C6 late: `2.80×` main / `2.99×` mc3).
- **Step MC3 (`PR #193`, head `1178ee45` — tile-paged worker scratch):** **REJECT**
  - **Kill Criterion A (`1t` / default overhead `<= 3.0%`):** **FAIL** — `kit-dev-coldfire-xilinx_5213` (main-def vs mc3-def): `+1.70%` (slower); `kit-dev-coldfire-xilinx_5213` (main-wb-1t vs mc3-wb-1t): `+7.33%` (slower); `ulx3s` (main-wb-1t vs mc3-wb-1t): `+7.41%` (slower); `glasgow_revC` (main-wb-1t vs mc3-wb-1t): `+6.97%` (slower); `video` (main-wb-1t vs mc3-wb-1t): `+1.69%` (slower).
  - **Kill Criterion B (Net wall speedup at `8t–16t`):**
    - *Shipped default `--max-scratch-mb 2048`* (`mc3-wb-def2g` vs `main-wb-def2g`): `video` (`4w -> 16w`) `91.70 s -> 64.43 s` (**`1.42×`**, **`-29.74%`**, `faster`); `coldfire` (`9w -> 20w`) `14.40 s -> 14.49 s` (`0.99×`, `+0.65%`, `not resolved`); `ulx3s` (`32w -> 32w`) `+6.82%` (`slower`); `glasgow_revC` (`32w -> 32w`) `+4.07%` (`not resolved`).
    - *Matched `16` workers* (`mc3-wb-16t` vs `main-wb-16t` flat `--max-scratch-mb 24576`): `video` `64.23 s -> 63.93 s` (**`-0.47%`**, `faster`, Peak PF `11755 -> 4234 MiB`, `2.78×` less RAM); `coldfire` `+4.26%` (`slower`, `2.24×` less RAM); `ulx3s` `+6.99%` (`slower`); `glasgow_revC` `+8.72%` (`slower`).
  - **Kill Criterion C (`100%` bit-identical `.ses` SHA-256 & expansions):** **PASS** — 100% exact equality across all 4 boards, both binaries, and every thread count.
- **Whole-board `--wide-batch` speedup & CPU utilization (`main-def` 32t vs `mc3-wb-def2g`, `main-wb-def2g`, and `main-wb-16t`, pinned `CPU 20`):**
  - `video`: `main-def` `283.39 s` (`1.04` eff. cores, `3.2%` Task Mgr CPU) -> `mc3-wb-def2g` (16w, `2 GiB`) **`64.43 s`** (**`4.40×`**, **`4.92`** eff. cores, **`15.4%`** CPU, Peak WS / PF `3983 / 4239 MiB`); `main-wb-def2g` (4w, `2 GiB`) `91.70 s` (`3.09×`, `9.0%` CPU); `main-wb-16t` (16w, flat) `64.23 s` (`4.41×`, `15.1%` CPU, Peak PF `11755 MiB`).
  - `kit-dev-coldfire-xilinx_5213`: `main-def` `36.41 s` (`1.02` eff. cores, `3.2%` Task Mgr CPU) -> `mc3-wb-def2g` (20w, `2 GiB`) **`14.49 s`** (**`2.51×`**, **`3.80`** eff. cores, **`11.9%`** CPU, Peak WS / PF `2435 / 2495 MiB`); `main-wb-def2g` (9w, `2 GiB`) `14.40 s` (`2.53×`, `10.2%` CPU); `main-wb-16t` (16w, flat) `13.96 s` (`2.61×`, `11.4%` CPU, Peak PF `4766 MiB`).

## Environment, Provenance, and Step M2 / M3 Protocol Checks

- **Base (`main`) commit:** `9476c0f0d567e55bec084636a214ae2cee674758` (`origin/main` — includes MC2 `#190`, S7 `#191`, C8 `#192`, flat worker scratch)
- **Candidate (`mc3`) commit:** `1178ee456e50b3f6463938838eb5631606009750` (PR `#193` `step-mc3-tile-paged-scratch`, 2-level `32×32` tile-paged scratch)
- **Compiler & flags:** `AMD clang version 24.0.0git (ROCm/llvm-project 522f87a2aede45bb5060a6a1972ac45945c07138)`, Ninja Release (-O3 -DNDEBUG -std=c++20 -Wall -Wextra -Wpedantic -ffp-contract=off, KR_BUILD_TESTS=OFF), built outside the clone
- **Binaries:** `main` `3,557,888` B (SHA-256 `967a3f3a7944ca9f87977e8abace62db05f3929501fb6921b2645e42c0dfe2ff`); `mc3` `3,593,728` B (SHA-256 `5bb297bdeabf2d05f52e83e6261f41c075f17586e04e2c1ef518c1c6f5efd97c`)
- **Host:** Lee's PC — AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors, dual 96 MiB 3D V-Cache CCDs), 128 GB RAM, Windows 11 Pro, KiCad `10.0.8`
- **Page mode:** ordinary pages (no --large-pages); verified `large_pages.status == "off"` and `large_pages.requested == false` on **`97 / 97`** runs
- **Slot state:** `exclusive` — zero competing router, compiler, build, or KiCad processes before and after all 3 blocks (`competing_pre == []`, `competing_post == []`)
- **Main-thread pinning (Step M3):** `--pin-main-cpu 20` (Core `10`, CCD`1`, mask `0x100000`, L3 `100,663,296` B; workers unrestricted on `0xffffffff`). Live audit across all `97` runs: **`19,797 / 19,797`** `main_mask_ok == true` and **`152,824 / 152,824`** `worker_all_full == true`.
- **Power plan & sleep guard:** `Power Scheme GUID: 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c  (High performance)`, AC power (`ACLineStatus = 1`), `STANDBYIDLE = 0`, `HIBERNATEIDLE = 0` verified unchanged pre & post every block; `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held throughout. Max per-run `|wall - monotonic|` drift: **`0.0037 s`**.

| Block | Boards | Elapsed (s) | Wall vs Monotonic Drift (s) | Competing pre / post | Power pre == post | Uptime pre -> post (s) | Commit / Phys pre -> post |
|---|---|---:|---:|---|---|---:|---:|
| **Block A** | `kit-dev-coldfire-xilinx_5213` | 724.9 | -0.0093 | `[]` / `[]` | YES | 96094 -> 96820 | 0.5904 -> 0.5884 |
| **Block B** | `ulx3s`, `glasgow_revC` | 2555.0 | -0.0326 | `[]` / `[]` | YES | 96836 -> 99392 | 0.5830 -> 0.5717 |
| **Block C** | `video` | 3542.2 | -0.0457 | `[]` / `[]` | YES | 99406 -> 102950 | 0.5711 -> 0.5699 |

### Pre-exported DSNs & Project Rules (KiCad 10.0.8, pours stripped)

| Board | DSN bytes | Normalized DSN SHA-256 (prefix) | Project rules |
|---|---:|---|---|
| `kit-dev-coldfire-xilinx_5213` | 266,955 | `338c712ec4a7` | `--edge-clearance-um 10.0 --min-clearance-um 100.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0` |
| `ulx3s` | 215,099 | `fc73a28dd474` | *(none — default rules)* |
| `glasgow_revC` | 370,640 | `ed1ccea0850c` | `--edge-clearance-um 500.0 --min-clearance-um 0.0 --hole-clearance-um 250.0 --hole-to-hole-um 250.0` |
| `video` | 231,277 | `49e973e763eb` | `--edge-clearance-um 10.0 --min-clearance-um 100.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0` |
| `pic_programmer` | 519,755 | `af9f67d6638f` | `--edge-clearance-um 10.0 --min-clearance-um 0.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0` |

## 1. Step MC2 (`#190`) & Step S10 (Plan Item 13) Qualification

### `layer-change reroute` parallel scaling (`>= 2.5×` kill criterion at `8t` vs `1t`)

| Board | Binary | `1t` med `[min..max]` (s) | Spread | `8t` med `[min..max]` (s) | Spread | `1t / 8t` | Range Verdict | `>= 2.5×` Bar | `16t` med `[min..max]` (s) | `1t / 16t` |
|---|---|---:|---:|---:|---:|---:|---|---|---:|---:|
| `video` | `main` | **26.90** `[26.83..27.84]` | 3.77% | **10.53** `[10.23..10.57]` | 3.26% | **2.56×** | faster | **PASS** | **10.30** `[9.96..10.41]` | **2.61×** |
| `video` | `mc3` | **32.10** `[31.53..32.32]` | 2.46% | **11.34** `[11.13..11.55]` | 3.68% | **2.83×** | faster | **PASS** | **10.22** `[10.03..10.38]` | **3.14×** |
| `kit-dev-coldfire-xilinx_5213` | `main` | **7.71** `[7.54..8.46]` | 12.00% | **3.01** `[2.89..3.14]` | 8.18% | **2.56×** | faster | **PASS** | **2.87** `[2.78..2.97]` | **2.69×** |
| `kit-dev-coldfire-xilinx_5213` | `mc3` | **9.34** `[8.83..10.19]` | 14.55% | **3.12** `[3.11..3.46]` | 10.99% | **3.00×** | faster | **PASS** | **2.84** `[2.73..3.28]` | **3.29×** |

### Re-scored Step S10 (Plan Item 13 — late phases `8t` vs `1t`, `>= 3.0×` bar) & Step S9 (`negotiate` `>= 5.0×`)

| Board | Binary | Pre-C6 late `1t -> 8t` (s) | Pre-C6 `1t/8t` | Full late `1t -> 8t` (s) | Full late `1t/8t` | Full late `1t/16t` | S10 `>= 3.0×` | `negotiate` `1t/8t` | `negotiate` `1t/16t` |
|---|---|---:|---:|---:|---:|---:|---|---:|---:|
| `video` | `main` | 56.80 -> 29.19 | 1.95× | 84.11 -> 39.87 | **2.11×** | 2.21× | **SHORT** | 4.43× | 5.54× |
| `video` | `mc3` | 55.49 -> 27.83 | 1.99× | 87.81 -> 39.68 | **2.21×** | 2.34× | **SHORT** | 4.50× | 5.56× |
| `kit-dev-coldfire-xilinx_5213` | `main` | 3.75 -> 1.34 | 2.80× | 11.61 -> 4.57 | **2.54×** | 2.74× | **SHORT** | 2.57× | 2.69× |
| `kit-dev-coldfire-xilinx_5213` | `mc3` | 3.86 -> 1.29 | 2.99× | 13.25 -> 4.61 | **2.88×** | 3.10× | **SHORT** | 2.62× | 2.65× |

### Per-phase median seconds (`video`, `--wide-batch`)

| Phase | `main-wb-1t` (1w) | `mc3-wb-1t` (1w) | `main-wb-def2g` (4w) | `main-wb-8t` (8w) | `mc3-wb-8t` (8w) | `main-wb-16t` (16w) | `mc3-wb-16t` (16w) | `mc3-wb-def2g` (16w) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `negotiate 1` | 2.902 | 3.099 | 1.047 | 0.696 | 0.604 | 0.643 | 0.564 | 0.557 |
| **`negotiate` (all passes)** | 136.396 | 138.062 | 45.426 | 30.795 | 30.655 | 24.641 | 24.836 | 25.160 |
| `endgame` | 14.308 | 13.606 | 14.006 | 14.523 | 13.584 | 13.836 | 13.796 | 13.501 |
| `second chance` | 28.614 | 27.624 | 12.287 | 10.340 | 10.208 | 10.251 | 9.909 | 9.958 |
| `repair` | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 |
| `cleanup` | 12.172 | 12.598 | 4.150 | 2.432 | 2.338 | 1.615 | 1.423 | 1.411 |
| `cleanup second chance` | 1.704 | 1.752 | 1.630 | 1.685 | 1.631 | 1.767 | 1.686 | 1.598 |
| `via pair removal` | 0.486 | 0.522 | 0.510 | 0.510 | 0.534 | 0.538 | 0.487 | 0.491 |
| **`layer-change reroute` (MC2)** | 26.901 | 32.099 | 12.588 | 10.528 | 11.344 | 10.299 | 10.223 | 11.004 |
| **Pre-C6 late** | 56.798 | 55.491 | 32.216 | 29.187 | 27.831 | 27.654 | 26.891 | 26.371 |
| **Full late (S10)** | 84.110 | 87.806 | 45.054 | 39.868 | 39.678 | 38.145 | 37.468 | 37.904 |
| **Wall total (s)** | **223.263** | **227.043** | **91.699** | **72.066** | **71.182** | **64.234** | **63.933** | **64.431** |

### Per-phase median seconds (`kit-dev-coldfire-xilinx_5213`, `--wide-batch`)

| Phase | `main-wb-1t` (1w) | `mc3-wb-1t` (1w) | `main-wb-8t` (8w) | `mc3-wb-8t` (8w) | `main-wb-def2g` (9w) | `main-wb-16t` (16w) | `mc3-wb-16t` (16w) | `mc3-wb-def2g` (20w) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `negotiate 1` | 0.976 | 0.980 | 0.260 | 0.226 | 0.246 | 0.282 | 0.244 | 0.244 |
| **`negotiate` (all passes)** | 23.866 | 24.693 | 9.291 | 9.438 | 9.126 | 8.867 | 9.309 | 9.264 |
| `endgame` | 0.193 | 0.191 | 0.181 | 0.168 | 0.176 | 0.179 | 0.182 | 0.169 |
| `second chance` | 0.221 | 0.214 | 0.227 | 0.202 | 0.213 | 0.195 | 0.210 | 0.212 |
| `repair` | 0.233 | 0.203 | 0.205 | 0.209 | 0.212 | 0.205 | 0.227 | 0.200 |
| `cleanup` | 3.004 | 3.104 | 0.587 | 0.586 | 0.631 | 0.417 | 0.421 | 0.434 |
| `cleanup second chance` | 0.107 | 0.117 | 0.115 | 0.114 | 0.102 | 0.111 | 0.126 | 0.113 |
| `via pair removal` | 0.207 | 0.200 | 0.231 | 0.204 | 0.209 | 0.227 | 0.207 | 0.210 |
| **`layer-change reroute` (MC2)** | 7.707 | 9.341 | 3.012 | 3.119 | 2.912 | 2.871 | 2.839 | 2.943 |
| **Pre-C6 late** | 3.753 | 3.863 | 1.341 | 1.291 | 1.355 | 1.103 | 1.172 | 1.130 |
| **Full late (S10)** | 11.609 | 13.249 | 4.574 | 4.608 | 4.508 | 4.244 | 4.276 | 4.342 |
| **Wall total (s)** | **36.041** | **38.681** | **14.726** | **15.116** | **14.396** | **13.964** | **14.560** | **14.490** |

## 2. Step MC3 (`PR #193`) Qualification — Verdict: **REJECT**

### 2A. Kill Criterion A: `1t` / Default Overhead (`<= 3.0%` bar)

| Board | Pair (`main` vs `mc3`) | `main` wall med `[min..max]` (s) | Spread | `mc3` wall med `[min..max]` (s) | Spread | Overhead % | Range Verdict | `<= 3.0%` Bar |
|---|---|---:|---:|---:|---:|---:|---|---|
| `kit-dev-coldfire-xilinx_5213` | `main-def` vs `mc3-def` | **36.41** `[36.01..36.65]` | 1.77% | **37.03** `[36.76..37.81]` | 2.83% | **+1.70%** | slower | **PASS** |
| `kit-dev-coldfire-xilinx_5213` | `main-wb-1t` vs `mc3-wb-1t` | **36.04** `[35.90..37.19]` | 3.57% | **38.68** `[37.98..40.06]` | 5.37% | **+7.33%** | slower | **FAIL** |
| `ulx3s` | `main-wb-1t` vs `mc3-wb-1t` | **147.05** `[146.71..147.29]` | 0.39% | **157.94** `[157.46..159.44]` | 1.25% | **+7.41%** | slower | **FAIL** |
| `glasgow_revC` | `main-wb-1t` vs `mc3-wb-1t` | **94.99** `[94.83..98.09]` | 3.43% | **101.61** `[99.42..106.08]` | 6.56% | **+6.97%** | slower | **FAIL** |
| `video` | `main-wb-1t` vs `mc3-wb-1t` | **223.26** `[219.45..223.63]` | 1.87% | **227.04** `[226.25..228.07]` | 0.80% | **+1.69%** | slower | **PASS** |

### 2B. Kill Criterion B (Shipped Default `--max-scratch-mb 2048`): `mc3-wb-def2g` vs `main-wb-def2g`

| Board | Workers (`main -> mc3`) | `main-wb-def2g` `[min..max]` (s) | Spread | `mc3-wb-def2g` `[min..max]` (s) | Spread | Speedup | Δ Wall % | Range Verdict | Peak PF `main -> mc3` (MiB) | CPU % `main -> mc3` |
|---|---:|---:|---:|---:|---:|---:|---:|---|---:|---:|
| `video` | `4 -> 16` | **91.70** `[91.69..91.74]` | 0.05% | **64.43** `[63.77..65.15]` | 2.15% | **1.42×** | **-29.74%** | faster | 3870 -> **4239** | 9.0% -> 15.4% |
| `kit-dev-coldfire-xilinx_5213` | `9 -> 20` | **14.40** `[14.37..14.80]` | 2.98% | **14.49** `[14.11..14.66]` | 3.80% | **0.99×** | **+0.65%** | not resolved | 2986 -> **2495** | 10.2% -> 11.9% |
| `ulx3s` | `32 -> 32` | **26.70** `[26.70..27.44]` | 2.75% | **28.52** `[28.25..28.56]` | 1.08% | **0.94×** | **+6.82%** | slower | 3128 -> **2959** | 29.6% -> 29.9% |
| `glasgow_revC` | `32 -> 32` | **56.48** `[55.00..57.15]` | 3.80% | **58.78** `[55.99..61.19]` | 8.85% | **0.96×** | **+4.07%** | not resolved | 2259 -> **2009** | 22.3% -> 22.7% |

### 2C. Kill Criterion B (Matched `16` Workers, Pure Paged vs Flat): `mc3` `16w` vs `main-wb-16t` (`--max-scratch-mb 24576`)

| Board | `mc3` arm (16w) | `main-wb-16t` `[min..max]` (s) | `mc3` 16w `[min..max]` (s) | Speedup | Δ Wall % | Range Verdict | `neg 1` `main -> mc3` (s) | `neg total` `main -> mc3` (s) | Peak PF `main -> mc3` (MiB) | PF Ratio | Page Faults `main -> mc3` |
|---|---|---:|---:|---:|---:|---|---:|---:|---:|---:|---:|
| `video` | `mc3-wb-16t` | **64.23** `[64.08..65.53]` | **63.93** `[62.74..64.01]` | **1.00×** | **-0.47%** | faster | 0.643 -> 0.564 | 24.641 -> 24.836 | 11755 -> **4234** | **2.78×** | 3,608,900 -> 3,957,487 |
| `kit-dev-coldfire-xilinx_5213` | `mc3-wb-16t` | **13.96** `[13.96..14.17]` | **14.56** `[14.22..14.76]` | **0.96×** | **+4.26%** | slower | 0.282 -> 0.244 | 8.867 -> 9.309 | 4766 -> **2128** | **2.24×** | 1,284,704 -> 769,823 |
| `ulx3s` | `mc3-wb-16t` | **27.27** `[26.77..27.93]` | **29.17** `[29.13..29.27]` | **0.94×** | **+6.99%** | slower | 0.849 -> 0.815 | 13.060 -> 14.135 | 1742 -> **1655** | **1.05×** | 521,062 -> 495,408 |
| `glasgow_revC` | `mc3-wb-16t` | **53.19** `[53.00..54.29]` | **57.83** `[55.41..58.73]` | **0.92×** | **+8.72%** | slower | 2.825 -> 2.833 | 9.679 -> 10.336 | 1300 -> **1202** | **1.08×** | 395,172 -> 358,383 |

### 2D. Matched `8` Workers (`mc3-wb-8t` vs `main-wb-8t`)

| Board | `main-wb-8t` `[min..max]` (s) | `mc3-wb-8t` `[min..max]` (s) | Speedup | Δ Wall % | Range Verdict | Peak PF `main -> mc3` (MiB) |
|---|---:|---:|---:|---:|---|---:|
| `video` | **72.07** `[71.84..72.62]` | **71.18** `[71.12..71.68]` | **1.01×** | **-1.23%** | faster | 6583 -> **3064** |
| `kit-dev-coldfire-xilinx_5213` | **14.73** `[14.51..14.89]` | **15.12** `[14.75..15.93]` | **0.97×** | **+2.65%** | not resolved | 2728 -> **1353** |

### 2E. MC3 `scratch_tiles` Telemetry (`mc3-wb-def2g` and `mc3-wb-1t`)

| Board | Arm | Contexts | 3D / 2D tiles (per ctx) | Node tiles peak max (% of grid) | Node tiles peak sum | Site tiles peak sum | Occ tiles peak sum | Slab (MiB) | Dir (MiB) | Recycles |
|---|---|---:|---|---:|---:|---:|---:|---:|---:|---:|
| `video` | `mc3-wb-def2g` | 16 | `15,984` / `3,996` | 13,342 (83.5%) | 107,936 | 45,217 | 2,530 | 661.8 | 4.27 | 1,993 |
| `video` | `mc3-wb-1t` | 1 | `15,984` / `3,996` | 13,350 (83.5%) | 13,350 | 3,364 | 459 | 43.9 | 0.27 | 1,441 |
| `kit-dev-coldfire-xilinx_5213` | `mc3-wb-def2g` | 20 | `8,024` / `2,006` | 3,290 (41.0%) | 48,277 | 22,152 | 13,756 | 900.0 | 2.75 | 289 |
| `kit-dev-coldfire-xilinx_5213` | `mc3-wb-1t` | 1 | `8,024` / `2,006` | 3,690 (46.0%) | 3,690 | 1,192 | 2,234 | 51.9 | 0.14 | 243 |
| `ulx3s` | `mc3-wb-def2g` | 32 | `2,040` / `510` | 1,920 (94.1%) | 61,378 | 15,331 | 0 | 1114.0 | 0.62 | 0 |
| `ulx3s` | `mc3-wb-1t` | 1 | `2,040` / `510` | 1,920 (94.1%) | 1,920 | 480 | 0 | 34.9 | 0.02 | 0 |
| `glasgow_revC` | `mc3-wb-def2g` | 32 | `1,664` / `416` | 1,550 (93.1%) | 48,651 | 12,393 | 0 | 883.2 | 0.51 | 0 |
| `glasgow_revC` | `mc3-wb-1t` | 1 | `1,664` / `416` | 1,550 (93.1%) | 1,550 | 398 | 0 | 28.2 | 0.02 | 0 |

### 2F. Kill Criterion C: 100% Bit-Identity & Determinism (`mc3 == main`, all thread counts)

| Board | Mode Group | Runs | Arms Verified | Routed | Expansions | Normalized `.ses` SHA-256 (prefix) | Exact Match |
|---|---|---:|---|---:|---:|---|---|
| `glasgow_revC` | `wide_batch` | 18 | 6 arms | `802/879` | `350,606,501` | `c40bfb92221a` | **PASS** |
| `kit-dev-coldfire-xilinx_5213` | `default` | 6 | 2 arms | `531/534` | `119,400,347` | `e12344b274b1` | **PASS** |
| `kit-dev-coldfire-xilinx_5213` | `wide_batch` | 25 | 8 arms | `533/534` | `122,358,192` | `311d3025a80f` | **PASS** |
| `ulx3s` | `wide_batch` | 19 | 6 arms | `688/831` | `636,497,627` | `6fbe36c7a845` | **PASS** |
| `video` | `default` | 3 | 1 arm | `1429/1458` | `1,170,228,205` | `b3e7b0a092ac` | **PASS** |
| `video` | `wide_batch` | 25 | 8 arms | `1420/1458` | `859,756,527` | `52be1eaef843` | **PASS** |

## 3. Whole-Board `--wide-batch` Speedup & Task Manager CPU % (`main-def` vs `mc3-wb-def2g`)

| Board | Arm | Workers | Wall med `[min..max]` (s) | Spread | Router med (s) | vs `main-def` | Proc CPU med (s) | Eff. Cores (`cpu/wall`) | Task Mgr CPU % (`÷32`) | Peak WS (MiB) | Peak Private (MiB) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `video` | `main-def` | 4 | **283.39** `[278.23..284.70]` | 2.28% | 282.97 | **1.00×** | 294.70 | 1.04 | **3.2%** | 2955 | 3008 |
| `video` | `main-wb-1t` | 1 | **223.26** `[219.45..223.63]` | 1.87% | 222.98 | **1.27×** | 222.06 | 0.99 | **3.1%** | 1546 | 1598 |
| `video` | `mc3-wb-1t` | 1 | **227.04** `[226.25..228.07]` | 0.80% | 226.79 | **1.25×** | 225.80 | 0.99 | **3.1%** | 1161 | 1205 |
| `video` | `main-wb-def2g` | 4 | **91.70** `[91.69..91.74]` | 0.05% | 91.34 | **3.09×** | 263.53 | 2.87 | **9.0%** | 3728 | 3870 |
| `video` | `main-wb-8t` | 8 | **72.07** `[71.84..72.62]` | 1.09% | 71.65 | **3.93×** | 286.94 | 3.99 | **12.4%** | 6385 | 6583 |
| `video` | `mc3-wb-8t` | 8 | **71.18** `[71.12..71.68]` | 0.78% | 70.86 | **3.98×** | 291.64 | 4.07 | **12.7%** | 2935 | 3064 |
| `video` | `main-wb-16t` | 16 | **64.23** `[64.08..65.53]` | 2.26% | 63.58 | **4.41×** | 313.16 | 4.85 | **15.1%** | 11489 | 11755 |
| `video` | `mc3-wb-16t` | 16 | **63.93** `[62.74..64.01]` | 1.98% | 63.50 | **4.43×** | 314.44 | 4.93 | **15.4%** | 3978 | 4234 |
| `video` | `mc3-wb-def2g` | 16 | **64.43** `[63.77..65.15]` | 2.15% | 63.98 | **4.40×** | 317.09 | 4.92 | **15.4%** | 3983 | 4239 |
| `kit-dev-coldfire-xilinx_5213` | `main-def` | 9 | **36.41** `[36.01..36.65]` | 1.77% | 36.10 | **1.00×** | 37.11 | 1.02 | **3.2%** | 2136 | 2147 |
| `kit-dev-coldfire-xilinx_5213` | `mc3-def` | 20 | **37.03** `[36.76..37.81]` | 2.83% | 36.80 | **0.98×** | 37.45 | 1.01 | **3.2%** | 810 | 826 |
| `kit-dev-coldfire-xilinx_5213` | `main-wb-1t` | 1 | **36.04** `[35.90..37.19]` | 3.57% | 35.82 | **1.01×** | 35.64 | 0.99 | **3.1%** | 734 | 738 |
| `kit-dev-coldfire-xilinx_5213` | `mc3-wb-1t` | 1 | **38.68** `[37.98..40.06]` | 5.37% | 38.39 | **0.94×** | 38.30 | 0.99 | **3.1%** | 540 | 545 |
| `kit-dev-coldfire-xilinx_5213` | `main-wb-8t` | 8 | **14.73** `[14.51..14.89]` | 2.57% | 14.36 | **2.47×** | 46.62 | 3.21 | **10.0%** | 2696 | 2728 |
| `kit-dev-coldfire-xilinx_5213` | `mc3-wb-8t` | 8 | **15.12** `[14.75..15.93]` | 7.85% | 14.84 | **2.41×** | 48.88 | 3.23 | **10.1%** | 1321 | 1353 |
| `kit-dev-coldfire-xilinx_5213` | `main-wb-def2g` | 9 | **14.40** `[14.37..14.80]` | 2.98% | 14.03 | **2.53×** | 47.23 | 3.28 | **10.2%** | 2952 | 2986 |
| `kit-dev-coldfire-xilinx_5213` | `main-wb-16t` | 16 | **13.96** `[13.96..14.17]` | 1.48% | 13.50 | **2.61×** | 50.81 | 3.64 | **11.4%** | 4710 | 4766 |
| `kit-dev-coldfire-xilinx_5213` | `mc3-wb-16t` | 16 | **14.56** `[14.22..14.76]` | 3.76% | 14.19 | **2.50×** | 52.31 | 3.59 | **11.2%** | 2078 | 2128 |
| `kit-dev-coldfire-xilinx_5213` | `mc3-wb-def2g` | 20 | **14.49** `[14.11..14.66]` | 3.80% | 14.11 | **2.51×** | 53.81 | 3.80 | **11.9%** | 2435 | 2495 |

### Full Arm Summary for `ulx3s` and `glasgow_revC`

| Board | Arm | Workers | Wall med `[min..max]` (s) | Spread | Router med (s) | vs `main-wb-1t` | Proc CPU med (s) | Eff. Cores | Task Mgr CPU % | Peak WS (MiB) | Peak Private (MiB) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ulx3s` | `main-wb-1t` | 1 | **147.05** `[146.71..147.29]` | 0.39% | 146.82 | **1.00×** | 146.12 | 0.99 | 3.1% | 239 | 245 |
| `ulx3s` | `mc3-wb-1t` | 1 | **157.94** `[157.46..159.44]` | 1.25% | 157.73 | **0.93×** | 157.27 | 0.99 | 3.1% | 226 | 234 |
| `ulx3s` | `main-wb-16t` | 16 | **27.27** `[26.77..27.93]` | 4.27% | 26.97 | **5.39×** | 207.36 | 7.60 | 23.8% | 1687 | 1742 |
| `ulx3s` | `mc3-wb-16t` | 16 | **29.17** `[29.13..29.27]` | 0.47% | 28.81 | **5.04×** | 221.89 | 7.59 | 23.7% | 1585 | 1655 |
| `ulx3s` | `main-wb-def2g` | 32 | **26.70** `[26.70..27.44]` | 2.75% | 26.27 | **5.51×** | 253.92 | 9.47 | 29.6% | 3034 | 3128 |
| `ulx3s` | `mc3-wb-def2g` | 32 | **28.52** `[28.25..28.56]` | 1.08% | 28.04 | **5.16×** | 272.02 | 9.57 | 29.9% | 2832 | 2959 |
| `glasgow_revC` | `main-wb-1t` | 1 | **94.99** `[94.83..98.09]` | 3.43% | 94.72 | **1.00×** | 94.30 | 0.99 | 3.1% | 184 | 183 |
| `glasgow_revC` | `mc3-wb-1t` | 1 | **101.61** `[99.42..106.08]` | 6.56% | 101.36 | **0.93×** | 101.02 | 0.99 | 3.1% | 173 | 173 |
| `glasgow_revC` | `main-wb-16t` | 16 | **53.19** `[53.00..54.29]` | 2.43% | 52.90 | **1.79×** | 298.53 | 5.61 | 17.5% | 1266 | 1300 |
| `glasgow_revC` | `mc3-wb-16t` | 16 | **57.83** `[55.41..58.73]` | 5.74% | 57.50 | **1.64×** | 329.12 | 5.69 | 17.8% | 1153 | 1202 |
| `glasgow_revC` | `main-wb-def2g` | 32 | **56.48** `[55.00..57.15]` | 3.80% | 56.16 | **1.68×** | 401.86 | 7.13 | 22.3% | 2204 | 2259 |
| `glasgow_revC` | `mc3-wb-def2g` | 32 | **58.78** `[55.99..61.19]` | 8.85% | 58.43 | **1.62×** | 426.58 | 7.26 | 22.7% | 1929 | 2009 |

## 4. Per-Round Chronological Runs (All Timed Runs)

| Block | Round | Board | Arm | W | Wall (s) | Router (s) | Neg (s) | LCR (s) | CPU (s) | CPU % | Peak WS (MiB) | Peak PF (MiB) | Drift (s) | `.ses` SHA-256 |
|---|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| A | 1 | `kit-dev-coldfire-xilinx_5213` | `main-def` | 9 | 36.655 | 36.329 | 20.766 | 8.666 | 37.44 | 3.2% | 2136 | 2148 | -0.0005 | `e12344b274b1` |
| A | 1 | `kit-dev-coldfire-xilinx_5213` | `mc3-def` | 20 | 37.031 | 36.795 | 21.250 | 8.648 | 37.45 | 3.2% | 809 | 825 | -0.0005 | `e12344b274b1` |
| A | 1 | `kit-dev-coldfire-xilinx_5213` | `main-wb-1t` | 1 | 37.186 | 36.944 | 24.075 | 8.464 | 36.86 | 3.1% | 734 | 739 | -0.0005 | `311d3025a80f` |
| A | 1 | `kit-dev-coldfire-xilinx_5213` | `mc3-wb-1t` | 1 | 40.059 | 39.828 | 24.954 | 10.193 | 39.69 | 3.1% | 539 | 545 | -0.0005 | `311d3025a80f` |
| A | 1 | `kit-dev-coldfire-xilinx_5213` | `main-wb-8t` | 8 | 14.726 | 14.356 | 9.291 | 3.012 | 46.62 | 9.9% | 2696 | 2728 | -0.0002 | `311d3025a80f` |
| A | 1 | `kit-dev-coldfire-xilinx_5213` | `mc3-wb-8t` | 8 | 14.746 | 14.452 | 9.438 | 3.119 | 47.95 | 10.2% | 1324 | 1356 | -0.0002 | `311d3025a80f` |
| A | 1 | `kit-dev-coldfire-xilinx_5213` | `main-wb-def2g` | 9 | 14.372 | 14.001 | 9.126 | 2.840 | 47.11 | 10.2% | 2890 | 2923 | -0.0002 | `311d3025a80f` |
| A | 1 | `kit-dev-coldfire-xilinx_5213` | `main-wb-16t` | 16 | 13.962 | 13.475 | 8.785 | 2.966 | 50.12 | 11.2% | 4713 | 4768 | -0.0002 | `311d3025a80f` |
| A | 1 | `kit-dev-coldfire-xilinx_5213` | `mc3-wb-16t` | 16 | 14.216 | 13.878 | 9.309 | 2.734 | 51.67 | 11.4% | 2079 | 2129 | -0.0002 | `311d3025a80f` |
| A | 1 | `kit-dev-coldfire-xilinx_5213` | `mc3-wb-def2g` | 20 | 14.490 | 14.114 | 9.326 | 2.943 | 53.81 | 11.6% | 2435 | 2495 | -0.0002 | `311d3025a80f` |
| A | 2 | `kit-dev-coldfire-xilinx_5213` | `mc3-wb-def2g` | 20 | 14.110 | 13.723 | 9.095 | 2.923 | 53.58 | 11.9% | 2435 | 2494 | -0.0002 | `311d3025a80f` |
| A | 2 | `kit-dev-coldfire-xilinx_5213` | `mc3-wb-16t` | 16 | 14.764 | 14.389 | 9.631 | 2.839 | 53.00 | 11.2% | 2078 | 2128 | -0.0002 | `311d3025a80f` |
| A | 2 | `kit-dev-coldfire-xilinx_5213` | `main-wb-16t` | 16 | 13.964 | 13.496 | 8.867 | 2.871 | 50.81 | 11.4% | 4710 | 4766 | -0.0002 | `311d3025a80f` |
| A | 2 | `kit-dev-coldfire-xilinx_5213` | `main-wb-def2g` | 9 | 14.396 | 14.033 | 8.920 | 3.146 | 47.27 | 10.3% | 2952 | 2987 | -0.0002 | `311d3025a80f` |
| A | 2 | `kit-dev-coldfire-xilinx_5213` | `mc3-wb-8t` | 8 | 15.932 | 15.648 | 10.573 | 3.113 | 50.33 | 9.9% | 1319 | 1352 | -0.0002 | `311d3025a80f` |
| A | 2 | `kit-dev-coldfire-xilinx_5213` | `main-wb-8t` | 8 | 14.514 | 14.165 | 9.150 | 3.137 | 46.56 | 10.0% | 2696 | 2728 | -0.0002 | `311d3025a80f` |
| A | 2 | `kit-dev-coldfire-xilinx_5213` | `mc3-wb-1t` | 1 | 37.981 | 37.739 | 24.382 | 8.834 | 37.66 | 3.1% | 540 | 544 | -0.0005 | `311d3025a80f` |
| A | 2 | `kit-dev-coldfire-xilinx_5213` | `main-wb-1t` | 1 | 36.041 | 35.824 | 23.866 | 7.539 | 35.64 | 3.1% | 734 | 738 | -0.0005 | `311d3025a80f` |
| A | 2 | `kit-dev-coldfire-xilinx_5213` | `mc3-def` | 20 | 36.765 | 36.509 | 21.317 | 8.537 | 36.98 | 3.1% | 810 | 826 | -0.0005 | `e12344b274b1` |
| A | 2 | `kit-dev-coldfire-xilinx_5213` | `main-def` | 9 | 36.009 | 35.667 | 20.211 | 8.464 | 36.45 | 3.2% | 2136 | 2147 | -0.0005 | `e12344b274b1` |
| A | 3 | `kit-dev-coldfire-xilinx_5213` | `mc3-wb-8t` | 8 | 15.116 | 14.835 | 9.396 | 3.456 | 48.88 | 10.1% | 1321 | 1353 | -0.0002 | `311d3025a80f` |
| A | 3 | `kit-dev-coldfire-xilinx_5213` | `main-wb-def2g` | 9 | 14.801 | 14.370 | 9.404 | 2.912 | 47.23 | 10.0% | 2953 | 2986 | -0.0002 | `311d3025a80f` |
| A | 3 | `kit-dev-coldfire-xilinx_5213` | `main-wb-16t` | 16 | 14.169 | 13.679 | 9.006 | 2.780 | 51.72 | 11.4% | 4710 | 4766 | -0.0002 | `311d3025a80f` |
| A | 3 | `kit-dev-coldfire-xilinx_5213` | `mc3-wb-16t` | 16 | 14.560 | 14.193 | 9.103 | 3.277 | 52.31 | 11.2% | 2076 | 2127 | -0.0002 | `311d3025a80f` |
| A | 3 | `kit-dev-coldfire-xilinx_5213` | `mc3-wb-def2g` | 20 | 14.661 | 14.277 | 9.264 | 3.168 | 55.78 | 11.9% | 2439 | 2499 | -0.0002 | `311d3025a80f` |
| A | 3 | `kit-dev-coldfire-xilinx_5213` | `main-def` | 9 | 36.414 | 36.103 | 20.901 | 8.394 | 37.11 | 3.2% | 2137 | 2147 | -0.0005 | `e12344b274b1` |
| A | 3 | `kit-dev-coldfire-xilinx_5213` | `mc3-def` | 20 | 37.812 | 37.565 | 22.394 | 8.491 | 38.20 | 3.2% | 811 | 827 | -0.0005 | `e12344b274b1` |
| A | 3 | `kit-dev-coldfire-xilinx_5213` | `main-wb-1t` | 1 | 35.900 | 35.656 | 23.598 | 7.707 | 35.52 | 3.1% | 734 | 738 | -0.0005 | `311d3025a80f` |
| A | 3 | `kit-dev-coldfire-xilinx_5213` | `mc3-wb-1t` | 1 | 38.681 | 38.386 | 24.693 | 9.341 | 38.30 | 3.1% | 540 | 545 | -0.0005 | `311d3025a80f` |
| A | 3 | `kit-dev-coldfire-xilinx_5213` | `main-wb-8t` | 8 | 14.893 | 14.416 | 9.476 | 2.891 | 47.89 | 10.1% | 2697 | 2729 | -0.0002 | `311d3025a80f` |
| B | 1 | `ulx3s` | `main-wb-1t` | 1 | 147.289 | 146.986 | 100.703 | 6.005 | 146.12 | 3.1% | 239 | 245 | -0.0019 | `6fbe36c7a845` |
| B | 1 | `ulx3s` | `mc3-wb-1t` | 1 | 157.457 | 157.164 | 106.623 | 5.114 | 156.62 | 3.1% | 226 | 234 | -0.0020 | `6fbe36c7a845` |
| B | 1 | `ulx3s` | `main-wb-def2g` | 32 | 26.702 | 26.238 | 12.114 | 1.412 | 252.42 | 29.5% | 3034 | 3128 | -0.0003 | `6fbe36c7a845` |
| B | 1 | `ulx3s` | `main-wb-16t` | 16 | 26.771 | 26.410 | 13.021 | 1.395 | 206.12 | 24.1% | 1687 | 1742 | -0.0003 | `6fbe36c7a845` |
| B | 1 | `ulx3s` | `mc3-wb-16t` | 16 | 29.129 | 28.730 | 13.938 | 1.544 | 219.91 | 23.6% | 1587 | 1656 | -0.0004 | `6fbe36c7a845` |
| B | 1 | `ulx3s` | `mc3-wb-def2g` | 32 | 28.251 | 27.705 | 12.704 | 1.387 | 270.41 | 29.9% | 2837 | 2962 | -0.0004 | `6fbe36c7a845` |
| B | 1 | `glasgow_revC` | `main-wb-1t` | 1 | 94.986 | 94.723 | 22.366 | 5.088 | 94.30 | 3.1% | 184 | 183 | -0.0011 | `c40bfb92221a` |
| B | 1 | `glasgow_revC` | `mc3-wb-1t` | 1 | 101.611 | 101.360 | 24.503 | 5.605 | 101.02 | 3.1% | 173 | 173 | -0.0012 | `c40bfb92221a` |
| B | 1 | `glasgow_revC` | `main-wb-def2g` | 32 | 57.145 | 56.810 | 9.608 | 1.392 | 407.59 | 22.3% | 2189 | 2242 | -0.0007 | `c40bfb92221a` |
| B | 1 | `glasgow_revC` | `main-wb-16t` | 16 | 53.190 | 52.902 | 9.809 | 1.482 | 298.53 | 17.5% | 1266 | 1300 | -0.0006 | `c40bfb92221a` |
| B | 1 | `glasgow_revC` | `mc3-wb-16t` | 16 | 57.828 | 57.500 | 10.336 | 1.493 | 329.12 | 17.8% | 1153 | 1202 | -0.0007 | `c40bfb92221a` |
| B | 1 | `glasgow_revC` | `mc3-wb-def2g` | 32 | 55.991 | 55.642 | 10.426 | 1.502 | 423.53 | 23.6% | 1948 | 2031 | -0.0007 | `c40bfb92221a` |
| B | 2 | `glasgow_revC` | `mc3-wb-def2g` | 32 | 58.776 | 58.430 | 10.460 | 1.495 | 426.58 | 22.7% | 1929 | 2009 | -0.0007 | `c40bfb92221a` |
| B | 2 | `glasgow_revC` | `mc3-wb-16t` | 16 | 55.405 | 55.130 | 10.263 | 1.488 | 304.47 | 17.2% | 1138 | 1186 | -0.0007 | `c40bfb92221a` |
| B | 2 | `glasgow_revC` | `main-wb-16t` | 16 | 52.996 | 52.735 | 9.679 | 1.493 | 293.69 | 17.3% | 1265 | 1297 | -0.0006 | `c40bfb92221a` |
| B | 2 | `glasgow_revC` | `main-wb-def2g` | 32 | 56.478 | 56.161 | 9.333 | 1.337 | 401.86 | 22.2% | 2204 | 2259 | -0.0007 | `c40bfb92221a` |
| B | 2 | `glasgow_revC` | `mc3-wb-1t` | 1 | 106.085 | 105.879 | 25.489 | 5.893 | 105.53 | 3.1% | 173 | 173 | -0.0013 | `c40bfb92221a` |
| B | 2 | `glasgow_revC` | `main-wb-1t` | 1 | 98.087 | 97.838 | 23.326 | 5.244 | 97.62 | 3.1% | 182 | 182 | -0.0012 | `c40bfb92221a` |
| B | 2 | `ulx3s` | `mc3-wb-def2g` | 32 | 28.560 | 28.123 | 12.790 | 1.385 | 272.02 | 29.8% | 2832 | 2959 | -0.0003 | `6fbe36c7a845` |
| B | 2 | `ulx3s` | `mc3-wb-16t` | 16 | 29.267 | 28.946 | 14.153 | 1.595 | 222.08 | 23.7% | 1585 | 1655 | -0.0003 | `6fbe36c7a845` |
| B | 2 | `ulx3s` | `main-wb-16t` | 16 | 27.934 | 27.607 | 13.060 | 1.545 | 208.73 | 23.4% | 1685 | 1738 | -0.0003 | `6fbe36c7a845` |
| B | 2 | `ulx3s` | `main-wb-def2g` | 32 | 26.702 | 26.269 | 11.780 | 1.343 | 253.92 | 29.7% | 3029 | 3122 | -0.0003 | `6fbe36c7a845` |
| B | 2 | `ulx3s` | `mc3-wb-1t` | 1 | 157.940 | 157.726 | 107.055 | 5.277 | 157.27 | 3.1% | 225 | 233 | -0.0020 | `6fbe36c7a845` |
| B | 2 | `ulx3s` | `main-wb-1t` | 1 | 146.710 | 146.493 | 100.072 | 4.540 | 145.92 | 3.1% | 239 | 245 | -0.0020 | `6fbe36c7a845` |
| B | 3 | `ulx3s` | `main-wb-16t` | 16 | 27.267 | 26.969 | 13.418 | 1.427 | 207.36 | 23.8% | 1690 | 1745 | -0.0004 | `6fbe36c7a845` |
| B | 3 | `ulx3s` | `mc3-wb-16t` | 16 | 29.172 | 28.811 | 14.135 | 1.545 | 221.89 | 23.8% | 1583 | 1653 | -0.0004 | `6fbe36c7a845` |
| B | 3 | `ulx3s` | `mc3-wb-def2g` | 32 | 28.523 | 28.038 | 12.799 | 1.520 | 274.39 | 30.1% | 2832 | 2958 | -0.0004 | `6fbe36c7a845` |
| B | 3 | `ulx3s` | `main-wb-1t` | 1 | 147.051 | 146.819 | 100.676 | 4.640 | 146.28 | 3.1% | 239 | 246 | -0.0020 | `6fbe36c7a845` |
| B | 3 | `ulx3s` | `mc3-wb-1t` | 1 | 159.439 | 159.243 | 109.097 | 4.920 | 158.53 | 3.1% | 227 | 234 | -0.0022 | `6fbe36c7a845` |
| B | 3 | `ulx3s` | `main-wb-def2g` | 32 | 27.436 | 27.010 | 12.296 | 1.530 | 259.70 | 29.6% | 3044 | 3137 | -0.0004 | `6fbe36c7a845` |
| B | 3 | `glasgow_revC` | `main-wb-16t` | 16 | 54.287 | 53.983 | 9.543 | 1.414 | 304.58 | 17.5% | 1273 | 1305 | -0.0007 | `c40bfb92221a` |
| B | 3 | `glasgow_revC` | `mc3-wb-16t` | 16 | 58.725 | 58.405 | 10.706 | 1.662 | 349.48 | 18.6% | 1163 | 1214 | -0.0008 | `c40bfb92221a` |
| B | 3 | `glasgow_revC` | `mc3-wb-def2g` | 32 | 61.191 | 60.817 | 11.214 | 1.552 | 443.48 | 22.6% | 1921 | 2003 | -0.0008 | `c40bfb92221a` |
| B | 3 | `glasgow_revC` | `main-wb-1t` | 1 | 94.828 | 94.557 | 24.161 | 4.843 | 94.20 | 3.1% | 184 | 183 | -0.0013 | `c40bfb92221a` |
| B | 3 | `glasgow_revC` | `mc3-wb-1t` | 1 | 99.415 | 99.197 | 24.034 | 5.428 | 98.89 | 3.1% | 173 | 173 | -0.0014 | `c40bfb92221a` |
| B | 3 | `glasgow_revC` | `main-wb-def2g` | 32 | 55.000 | 54.683 | 9.527 | 1.398 | 401.38 | 22.8% | 2213 | 2268 | -0.0007 | `c40bfb92221a` |
| C | 1 | `video` | `main-def` | 4 | 278.229 | 277.868 | 170.712 | 35.137 | 287.83 | 3.2% | 2955 | 3008 | -0.0036 | `b3e7b0a092ac` |
| C | 1 | `video` | `main-wb-1t` | 1 | 219.447 | 219.181 | 135.110 | 26.901 | 218.28 | 3.1% | 1546 | 1598 | -0.0028 | `52be1eaef843` |
| C | 1 | `video` | `mc3-wb-1t` | 1 | 227.043 | 226.786 | 138.062 | 32.324 | 225.80 | 3.1% | 1160 | 1204 | -0.0029 | `52be1eaef843` |
| C | 1 | `video` | `main-wb-def2g` | 4 | 91.736 | 91.439 | 45.154 | 12.735 | 263.53 | 9.0% | 3728 | 3870 | -0.0012 | `52be1eaef843` |
| C | 1 | `video` | `main-wb-8t` | 8 | 72.066 | 71.646 | 30.819 | 10.227 | 287.20 | 12.4% | 6384 | 6583 | -0.0009 | `52be1eaef843` |
| C | 1 | `video` | `mc3-wb-8t` | 8 | 71.182 | 70.858 | 30.297 | 11.131 | 289.00 | 12.7% | 2935 | 3064 | -0.0009 | `52be1eaef843` |
| C | 1 | `video` | `main-wb-16t` | 16 | 64.234 | 63.580 | 24.588 | 9.958 | 313.16 | 15.2% | 11489 | 11755 | -0.0008 | `52be1eaef843` |
| C | 1 | `video` | `mc3-wb-16t` | 16 | 63.933 | 63.499 | 24.836 | 10.376 | 315.28 | 15.4% | 3990 | 4244 | -0.0008 | `52be1eaef843` |
| C | 1 | `video` | `mc3-wb-def2g` | 16 | 65.149 | 64.726 | 24.915 | 11.484 | 319.00 | 15.3% | 3977 | 4230 | -0.0008 | `52be1eaef843` |
| C | 2 | `video` | `mc3-wb-def2g` | 16 | 63.766 | 63.300 | 25.652 | 10.112 | 316.17 | 15.5% | 3983 | 4239 | -0.0008 | `52be1eaef843` |
| C | 2 | `video` | `mc3-wb-16t` | 16 | 62.742 | 62.276 | 24.769 | 10.223 | 312.72 | 15.6% | 3969 | 4221 | -0.0008 | `52be1eaef843` |
| C | 2 | `video` | `main-wb-16t` | 16 | 64.078 | 63.391 | 24.641 | 10.411 | 310.55 | 15.1% | 11364 | 11632 | -0.0008 | `52be1eaef843` |
| C | 2 | `video` | `mc3-wb-8t` | 8 | 71.118 | 70.781 | 30.655 | 11.548 | 292.47 | 12.8% | 2942 | 3071 | -0.0009 | `52be1eaef843` |
| C | 2 | `video` | `main-wb-8t` | 8 | 71.839 | 71.340 | 30.795 | 10.528 | 286.80 | 12.5% | 6386 | 6585 | -0.0009 | `52be1eaef843` |
| C | 2 | `video` | `main-wb-def2g` | 4 | 91.685 | 91.334 | 45.426 | 12.588 | 263.59 | 9.0% | 3729 | 3871 | -0.0012 | `52be1eaef843` |
| C | 2 | `video` | `mc3-wb-1t` | 1 | 226.249 | 226.007 | 136.554 | 32.099 | 224.91 | 3.1% | 1161 | 1205 | -0.0029 | `52be1eaef843` |
| C | 2 | `video` | `main-wb-1t` | 1 | 223.263 | 222.978 | 136.396 | 27.840 | 222.06 | 3.1% | 1547 | 1597 | -0.0029 | `52be1eaef843` |
| C | 2 | `video` | `main-def` | 4 | 284.698 | 284.338 | 175.887 | 34.797 | 294.95 | 3.2% | 2953 | 3007 | -0.0037 | `b3e7b0a092ac` |
| C | 3 | `video` | `main-wb-8t` | 8 | 72.624 | 72.193 | 30.283 | 10.570 | 286.94 | 12.3% | 6385 | 6583 | -0.0010 | `52be1eaef843` |
| C | 3 | `video` | `mc3-wb-8t` | 8 | 71.677 | 71.346 | 30.742 | 11.344 | 291.64 | 12.7% | 2929 | 3056 | -0.0009 | `52be1eaef843` |
| C | 3 | `video` | `main-wb-16t` | 16 | 65.531 | 64.702 | 24.774 | 10.299 | 317.12 | 15.1% | 11490 | 11759 | -0.0009 | `52be1eaef843` |
| C | 3 | `video` | `mc3-wb-16t` | 16 | 64.006 | 63.580 | 25.160 | 10.033 | 314.44 | 15.3% | 3978 | 4234 | -0.0008 | `52be1eaef843` |
| C | 3 | `video` | `mc3-wb-def2g` | 16 | 64.431 | 63.982 | 25.160 | 11.004 | 317.09 | 15.4% | 3985 | 4243 | -0.0008 | `52be1eaef843` |
| C | 3 | `video` | `main-def` | 4 | 283.386 | 282.972 | 174.973 | 34.350 | 294.70 | 3.2% | 2955 | 3008 | -0.0037 | `b3e7b0a092ac` |
| C | 3 | `video` | `main-wb-1t` | 1 | 223.625 | 223.358 | 138.347 | 26.826 | 222.23 | 3.1% | 1546 | 1598 | -0.0028 | `52be1eaef843` |
| C | 3 | `video` | `mc3-wb-1t` | 1 | 228.075 | 227.810 | 139.358 | 31.534 | 226.84 | 3.1% | 1161 | 1207 | -0.0028 | `52be1eaef843` |
| C | 3 | `video` | `main-wb-def2g` | 4 | 91.699 | 91.341 | 45.437 | 12.258 | 263.19 | 9.0% | 3728 | 3869 | -0.0011 | `52be1eaef843` |

## 5. Root-Cause Diagnosis of Step MC3 (`PR #193`) & Recommendations

1. **Structural hot-loop indirection & dual-indexing tax (`~7%` even with zero recycles):** On both `ulx3s` (`2,040` 3D tiles, `recycles = 0`) and `glasgow_revC` (`1,664` 3D tiles, `recycles = 0`), `93–94%` of tiles are materialized and tile recycling never triggers, yet MC3 regresses wall time by `+6.97%` to `+8.72%` across `1t` and `16t`. Every A* pop (PR `#193`'s `src/router_search.cpp`) decodes tile coordinates and dereferences `node_dir[...]`, and every planar neighbor maintains both row-major `nb = n + step_n[d]` (for flat `static_cell_`, `count_`, `count_m_`, `hist_`) and tile-major `nr_ptr = cur_nr + kTileStep[d]` with `!tile_interior` and three `nr_ptr != nullptr` checks, plus per-cell `cx.nodes.get` / `cx.forbid.get` / `cx.sites.get` lookups in `fheur.build`.
2. **Recycle zero-fill, cache-invalidation, and Windows slab-freeing page-fault storms (`> 2,048` 3D tiles):** On boards whose 3D grid exceeds `kNodeRecycleTiles = 2,048` (`32 MiB`, PR `#193`'s `src/router_internal.hpp`), `maybe_recycle_scratch()` (called in `worker_ctx()` and after every net in `route_pass()`) unmaps active tiles and clears `marks_net`, `goal_hash`, `hcache_valid`, and `occ_epoch`. Two costs compound:
   - `PagedTilePool::acquire_tile()` (PR `#193`'s `src/paged_grid.hpp`) unconditionally runs `std::fill_n(p, 1024, T{})` (`16 KiB` zero-fill) on every re-touched tile, driving `layer-change reroute` `1t` overhead to **`+19.3%`** on `video` (`26.90 -> 32.10 s`, exceeding the entire `+3.78 s` net `1t` wall delta) and **`+21.2%`** on `coldfire` (`7.71 -> 9.34 s`), whereas flat scratch uses generation counters (`search_gen`) with zero re-initialization after first touch.
   - `PagedTilePool::recycle()` calls `::operator delete` on every overflow slab above `kNodeRetainBytes = 32 MiB`. On `video` `16w`, this causes **`3,957,487` Windows page faults** across `1,993` recycles — *more* than flat `main-wb-16t` (`3,608,900` faults) despite `2.78×` lower Peak Private Commit (`4,234` vs `11,755 MiB`).
3. **Why the tile-paged concept IS validated on huge boards (refine into MC3b, do not abandon):** On `video` (`15,984` 3D tiles), MC3's `2.15×–2.78×` working-set reduction (`6,583 -> 3,064 MiB` at `8w`, `11,755 -> 4,234 MiB` at `16w`) already outweighs both overheads above, delivering **resolved faster** wall times at matched worker counts (`-1.23%` at `8w`, `-0.47%` at `16w`, `neg 1` `-12.3%`) AND a **`1.42×` (`-29.74%`) resolved speedup** at shipped `--max-scratch-mb 2048` (`4w -> 16w`, `91.70 -> 64.43 s`).
4. **Actionable engineering path before re-qualifying MC3 (MC3b):**
   - **Hybrid flat-vs-paged dispatch:** Use the zero-overhead flat `NodeRec[]` / `SiteRec[]` path whenever flat worker scratch fits the requested thread count within `--max-scratch-mb` (immediately achieving `0%` overhead on `1t`, `coldfire` default, `ulx3s`, `glasgow_revC`, and all small/medium boards, while engaging tile-paged scratch whenever flat would clamp workers — e.g. `video` at `2 GiB`, or larger future boards).
   - **Eliminate slab thrashing and warm-tile zero-fills:** Retain warm slabs up to the per-worker budget instead of calling `::operator delete` between nets (eliminating Windows `VirtualFree`/`VirtualAlloc` fault storms), and avoid `std::fill_n` on warm tiles when `search_gen` / `occ_gen` already distinguishes stale entries; avoid invalidating `hcache_valid` / `marks_net` between consecutive tasks on the same worker.
   - **Re-qualification bar:** Re-run Step M2 once `1t` / default overhead is `<= 3.0%` on all 4 boards and both shipped `2 GiB` and matched-`16w` wall times are neutral or faster across `video`, `coldfire`, `ulx3s`, and `glasgow_revC`.

