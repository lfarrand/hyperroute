# Step MC3 (Plan item 75): 2-level `32×32` tile-paged per-worker A* scratch (2026-12-14)

Functional, bit-identity, determinism, KiCad 10.0.8 DRC, worker-count, and process memory telemetry for **Step MC3 (Plan item 75)** on branch `step-mc3-tile-paged-scratch` rebased onto `origin/main` (`9476c0f0`, post-MC2 `#190`, post-S7 `#191`, post-C8 `#192`), compared against unmodified `f296b042` (`origin/main` baseline; Step C8 is 100% bit-identical with `--escape-planner` OFF).

> **Slot state: `in use` (non-exclusive).** Under the Step M2 [PC timing protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol), no exclusive wall-clock speed claims are made here; this report establishes exact routing bit-identity, `1t == 8t == 16t` determinism, zero new KiCad DRC violations, default `--max-scratch-mb 2048` worker unlocking, and peak memory footprint (`PeakWorkingSetSize` and `PeakPagefileUsage`). Exclusive-slot M2 wall-clock timing runs cleanly in its own dedicated slot.

Raw sanitized telemetry (zero local paths): [results.json](results.json).

## Provenance & Build Matrix

- **Branch base commit:** `9476c0f0d567e55bec084636a214ae2cee674758` (`origin/main`, includes MC2 `#190`, S7 `#191`, C8 `#192`); unmodified comparison binary built from `f296b042`
- **Host:** Lee's PC — `AMD Ryzen 9 9950X3D2` (16 physical cores, 32 logical processors), 128 GB RAM, Windows 11 Pro, KiCad `10.0.8`
- **Compilers & sanitizers verified (`-DKR_WERROR=ON`, 0 warnings):**
  - **AMD Clang `24.0.0git`** (`-O3 -DNDEBUG -std=c++20 -Wall -Wextra -Wpedantic -ffp-contract=off -Werror`): **502/502** CTest PASS
  - **MSVC `19.52`** (`/W4 /WX`): **459/459** C++ CTest PASS
  - **MSVC `19.52` AddressSanitizer** (`/EHsc /fsanitize=address /W4 /WX`): **645,331 assertions in 51 test cases** (`[paged_grid],[golden],[pages],[heuristic],[reverse_bar],[parallel_repair],[parallel_via_reduce],[endgame_budget]`) PASS with zero memory errors
- **Page mode:** Ordinary pages (no `--large-pages`); `large_pages.status == "off"` verified on every run.

## 1. Worker Count Unlocked Under Default `--max-scratch-mb 2048` (`--wide-batch --threads 32`)

| Board | Grid (`nx×ny`) | Base workers (`2 GiB`) | MC3 workers (`2 GiB`) | Base Peak WS / PF (MiB) | MC3 Peak WS / PF (MiB) | `.ses` SHA-256 | Exact match |
|---|---|---:|---:|---:|---:|---|---|
| `video` | `3445×1181` | 4 | **16** | 3726 / 3867 | **3985 / 4241** | `3b2e016920f1` | YES |
| `kit-dev-coldfire-xilinx_5213` | `1865×1085` | 9 | **20** | 2954 / 2988 | **2430 / 2491** | `1479767a064d` | YES |
| `ulx3s` | `945×513` | 32 | **32** | 3032 / 3126 | **2832 / 2959** | `c2ae5d149aac` | YES |
| `glasgow_revC` | `805×495` | 32 | **32** | 2204 / 2260 | **1949 / 2031** | `c44247a8af29` | YES |
| `haasoscope_pro_max_test` | `1012×628` | 19 | **25** | 5666 / 5987 | **4389 / 4747** | `938577eda92f` | YES |

## 2. Memory Scaling (`1t / 8t / 16t / 32t`, `--wide-batch --max-scratch-mb 24576`)

Peak Working Set (`PeakWS`) and Peak Private Commit (`PeakPF`, `PROCESS_MEMORY_COUNTERS::PeakPagefileUsage`), before (`f296b042` flat scratch) vs after MC3 (2-level `32×32` tile-paged `nodes`, `sites`, `occ_memo`, `forbid`, and `FineBackwardHeuristic` with between-net warm-slab recycling):

| Board | Threads | Workers | Base Peak WS (MiB) | MC3 Peak WS (MiB) | Base Peak PF (MiB) | MC3 Peak PF (MiB) | Peak PF reduction | Retained slabs (MiB) |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `video` | 1 | 1 | 1546 | **1161** | 1597 | **1205** | **1.32×** (-392 MiB (-24.5%)) | 43.9 |
| `video` | 8 | 8 | 6382 | **2892** | 6583 | **2994** | **2.20×** (-3589 MiB (-54.5%)) | 336.0 |
| `video` | 16 | 16 | 11493 | **3968** | 11761 | **4224** | **2.78×** (-7537 MiB (-64.1%)) | 661.8 |
| `video` | 32 | 32 | 19428 | **6200** | 19766 | **6506** | **3.04×** (-13260 MiB (-67.1%)) | 1306.6 |
| `kit-dev-coldfire-xilinx_5213` | 1 | 1 | 733 | **539** | 738 | **544** | **1.36×** (-194 MiB (-26.3%)) | 51.9 |
| `kit-dev-coldfire-xilinx_5213` | 8 | 8 | 2698 | **1322** | 2731 | **1354** | **2.02×** (-1377 MiB (-50.4%)) | 388.0 |
| `kit-dev-coldfire-xilinx_5213` | 16 | 16 | 4713 | **2076** | 4769 | **2127** | **2.24×** (-2642 MiB (-55.4%)) | 732.5 |
| `kit-dev-coldfire-xilinx_5213` | 32 | 32 | 8608 | **3416** | 8693 | **3498** | **2.49×** (-5195 MiB (-59.8%)) | 1396.0 |
| `ulx3s` | 1 | 1 | 239 | **227** | 246 | **235** | **1.05×** (-11 MiB (-4.6%)) | 34.9 |
| `ulx3s` | 8 | 8 | 958 | **902** | 989 | **942** | **1.05×** (-48 MiB (-4.8%)) | 279.2 |
| `ulx3s` | 16 | 16 | 1686 | **1581** | 1740 | **1651** | **1.05×** (-89 MiB (-5.1%)) | 558.5 |
| `ulx3s` | 32 | 32 | 3034 | **2837** | 3125 | **2960** | **1.06×** (-165 MiB (-5.3%)) | 1114.0 |
| `glasgow_revC` | 1 | 1 | 184 | **173** | 183 | **173** | **1.06×** (-10 MiB (-5.5%)) | 28.2 |
| `glasgow_revC` | 8 | 8 | 723 | **670** | 743 | **695** | **1.07×** (-47 MiB (-6.4%)) | 225.5 |
| `glasgow_revC` | 16 | 16 | 1289 | **1161** | 1323 | **1213** | **1.09×** (-110 MiB (-8.3%)) | 451.0 |
| `glasgow_revC` | 32 | 32 | 2191 | **1952** | 2245 | **2035** | **1.10×** (-211 MiB (-9.4%)) | 876.5 |

### Direct comparison against MC1 (`#187`) on `video`

| Arm | MC1 (`#187`) Peak PF | Base (`f296b042`) Peak PF | MC3 Peak PF | MC3 vs Base | MC3 vs MC1 |
|---|---:|---:|---:|---:|---:|
| `1t` | 1,616 MiB (1.58 GiB) | 1,597 MiB (1.56 GiB) | **1,205 MiB (1.18 GiB)** | **1.32×** | **1.34×** |
| `8t` | 6,346 MiB (6.20 GiB) | 6,583 MiB (6.43 GiB) | **2,994 MiB (2.92 GiB)** | **2.20×** | **2.12×** |
| `16t` | 10,635 MiB (10.39 GiB) | 11,761 MiB (11.49 GiB) | **4,224 MiB (4.12 GiB)** | **2.78×** | **2.52×** |
| `32t` | 18,410 MiB (17.98 GiB) | 19,766 MiB (19.30 GiB) | **6,506 MiB (6.35 GiB)** | **3.04×** | **2.83×** |

## 3. Active Tile Utilization (`32×32` Tiles, `16t` and `32t` `--wide-batch`)

| Board | Arm | Contexts ready | Total 3D / 2D tiles (per ctx) | Node peak util % (`sum / (ctx×3D)`) | Max 1-ctx node peak % | Site peak util % | OccMemo peak util % | Dir bytes total (MiB) | Retained slabs (MiB) | Recycles |
|---|---|---:|---|---:|---:|---:|---:|---:|---:|---:|
| `video` | `mc3_def2g_32t` | 16 | `15,984` / `3,996` | 41.9% | 83.7% | 71.0% | 1.00% | 4.15 | 661.1 | 2,000 |
| `video` | `mc3_16t` | 16 | `15,984` / `3,996` | 41.9% | 83.5% | 70.5% | 0.96% | 4.39 | 661.8 | 2,004 |
| `video` | `mc3_32t` | 32 | `15,984` / `3,996` | 31.8% | 83.6% | 57.2% | 0.63% | 8.54 | 1306.6 | 2,043 |
| `kit-dev-coldfire-xilinx_5213` | `mc3_def2g_32t` | 20 | `8,024` / `2,006` | 30.4% | 41.0% | 55.3% | 8.53% | 2.75 | 900.0 | 286 |
| `kit-dev-coldfire-xilinx_5213` | `mc3_16t` | 16 | `8,024` / `2,006` | 32.2% | 41.0% | 54.6% | 9.93% | 2.20 | 732.5 | 285 |
| `kit-dev-coldfire-xilinx_5213` | `mc3_32t` | 32 | `8,024` / `2,006` | 30.1% | 41.0% | 54.1% | 6.02% | 4.41 | 1396.0 | 280 |
| `ulx3s` | `mc3_def2g_32t` | 32 | `2,040` / `510` | 94.0% | 94.1% | 93.9% | 0.00% | 0.62 | 1115.0 | 0 |
| `ulx3s` | `mc3_16t` | 16 | `2,040` / `510` | 94.1% | 94.1% | 94.1% | 0.00% | 0.31 | 558.5 | 0 |
| `ulx3s` | `mc3_32t` | 32 | `2,040` / `510` | 94.0% | 94.1% | 93.9% | 0.00% | 0.62 | 1114.0 | 0 |
| `glasgow_revC` | `mc3_def2g_32t` | 32 | `1,664` / `416` | 91.0% | 93.1% | 93.3% | 0.00% | 0.51 | 879.5 | 0 |
| `glasgow_revC` | `mc3_16t` | 16 | `1,664` / `416` | 93.2% | 93.1% | 95.4% | 0.00% | 0.25 | 451.0 | 0 |
| `glasgow_revC` | `mc3_32t` | 32 | `1,664` / `416` | 90.5% | 93.1% | 93.3% | 0.00% | 0.51 | 876.5 | 0 |

## 4. Strict Bit-Identity Proof: Default Routing (`--wide-batch` OFF, `--threads 8`)

Every KiCad demo matches both `f296b042` (`origin/main`) and `pc/0018` (`FULL_BASELINES`) to the single expansion and single `.ses` byte:

| Board | Routed | Expansions | `.ses` SHA-256 (12 hex) | Base == MC3 | Base Peak PF (MiB) | MC3 Peak PF (MiB) |
|---|---:|---:|---|---|---:|---:|
| `ecc83-pp` | `20/20` | `51,955` | `5ac6e1e20abe` | IDENTICAL | 23.9 | **23.9** |
| `complex_hierarchy` | `112/112` | `1,026,405` | `85bbb37fa91c` | IDENTICAL | 166.8 | **78.7** |
| `pic_programmer` | `125/125` | `6,681,417` | `61f3e55a9280` | IDENTICAL | 262.2 | **119.3** |
| `StickHub` | `224/226` | `3,355,339` | `e8bab4a7024c` | IDENTICAL | 51.7 | **41.9** |
| `interf_u` | `197/200` | `28,873,633` | `41ac44db61ab` | IDENTICAL | 264.2 | **151.7** |
| `kit-dev-coldfire-xilinx_5213` | `531/534` | `119,400,347` | `9e18ed0141a7` | IDENTICAL | 1987.1 | **787.5** |
| `video` | `1429/1458` | `1,170,228,205` | `91bd853d4de2` | IDENTICAL | 3006.9 | **1569.1** |

## 5. Strict Bit-Identity, `1t == 8t == 16t` Determinism, and KiCad 10.0.8 DRC (`--wide-batch`)

| Board | Routed | Expansions | `.ses` SHA-256 (12 hex) | `MC3 == Base (f296b042)` | `1t == 8t == 16t` | KiCad 10.0.8 new DRC |
|---|---:|---:|---|---|---|---:|
| `StickHub` | `224/226` | `6,616,329` | `bcae1d133aa2` | IDENTICAL | EXACT | **0** (base 0 -> 0) |
| `interf_u` | `198/200` | `31,995,304` | `acfec6d2b744` | IDENTICAL | EXACT | **0** (base 0 -> 0) |
| `kit-dev-coldfire-xilinx_5213` | `533/534` | `122,358,192` | `1479767a064d` | IDENTICAL | EXACT | **0** (base 0 -> 0) |
| `video` | `1420/1458` | `859,756,527` | `3b2e016920f1` | IDENTICAL | EXACT | **0** (base 0 -> 0) |
| `ulx3s` | `688/831` | `636,497,627` | `c2ae5d149aac` | IDENTICAL | EXACT | **0** (base 283 -> 283) |
| `glasgow_revC` | `802/879` | `350,606,501` | `c44247a8af29` | IDENTICAL | EXACT | **0** (base 74 -> 74) |
| `watchy` | `158/192` | `5,720,440` | `82a9f404f6d2` | IDENTICAL | EXACT | **0** (base 219 -> 219) |

## 6. CI Regression & Determinism Gate (9 Boards)

`tools/bench.py` + `tools/ci_regression.py` + `tools/determinism.py` all **PASS** on the final MC3 binary with `0` new KiCad 10.0.8 DRC violations and exact `BASELINES` expansions:

| Board | Router routed | KiCad routed | Expansions | New DRC |
|---|---:|---:|---:|---:|
| `ecc83-pp` | `20/20` | `20/20` | `51,955` | **0** |
| `complex_hierarchy` | `112/112` | `112/112` | `1,026,405` | **0** |
| `pic_programmer` | `125/125` | `125/125` | `6,681,417` | **0** |
| `StickHub` | `224/226` | `224/226` | `3,355,339` | **0** |
| `interf_u` | `197/200` | `197/200` | `28,873,633` | **0** |
| `StickHub-rules` | `216/226` | `216/226` | `11,465,625` | **0** |
| `complex_hierarchy-rules` | `112/112` | `112/112` | `1,085,769` | **0** |
| `interf_u-rules` | `180/200` | `180/200` | `65,064,377` | **0** |
| `pic_programmer-rules` | `125/125` | `125/125` | `6,283,959` | **0** |
