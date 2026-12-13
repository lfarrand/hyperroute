# Step M1: Explaining the Windows large-page refusal (`ERROR_NO_SYSTEM_RESOURCES`, 1450)

**Date:** 2026-12-13 (UTC)
**Base commit:** `25380761` (`main`)
**Compiler:** AMD clang 24.0.0git (`ROCm/llvm-project 522f87a2aede45bb5060a6a1972ac45945c07138`, target `x86_64-pc-windows-msvc`), Ninja, Release
**Host:** Lee's PC — AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors), 128 GB RAM installed (`134,877,642,752` B = 125.6 GiB Windows visible), Windows 11 Pro `10.0.26300`, `C:\pagefile.sys` 40,960 MB
**Host uptime during capture:** 740–1,400 s (~12–23 min since boot)
**Load note:** Concurrent agent sessions were running on this PC during diagnostic capture. This study is a Windows virtual-memory allocator diagnostic only; **no wall-clock speed or timing claims are made.**

Raw sanitized data (no local paths): [diagnostic.json](diagnostic.json).

---

## Executive conclusion (Step M1 exit)

1. **Exact root cause:** Windows `VirtualAlloc(..., MEM_RESERVE | MEM_COMMIT | MEM_LARGE_PAGES, PAGE_READWRITE)` fails with **`GetLastError() == 1450` (`ERROR_NO_SYSTEM_RESOURCES`)** when the system passes the commit check but **cannot assemble enough physically contiguous, 2 MiB-aligned, non-pageable physical frames** (`512` consecutive 4 KiB PFNs per large page) within the kernel's synchronous coalescing budget for a single all-or-nothing request.
   - It is **not** a privilege defect (`SeLockMemoryPrivilege` missing returns `1300` at `AdjustTokenPrivileges` / `1314` at `VirtualAlloc`), **not** an alignment defect (unaligned size returns `87`), and **not** system commit-limit exhaustion (exceeding `CommitLimit` returns `1455`, `ERROR_COMMITMENT_LIMIT`).
   - Standard counters (`GlobalMemoryStatusEx::ullAvailPhys` and `K32GetPerformanceInfo::PhysicalAvailable`) count **fragmented 4 KiB free/standby pages** and are completely blind to 2 MiB physical contiguity. On 28 November (`#134`), `PhysicalAvailable` was **47.54 GB** and commit headroom was **21.03 GB**, yet `CommitTotal` (**140.77 GB**) exceeded physical RAM (**125.6 GiB**) after extended uptime, leaving physical RAM heavily fragmented into 4 KiB pages.
   - The refusal is strongly amplified by **block size** (all-or-nothing: one `video` `nodes` block needs 125 contiguous 2 MiB frames = 250 MiB in a single call) and **simultaneous worker startup** (in `#134`, three worker threads entered `VirtualAlloc(250 MiB, MEM_LARGE_PAGES)` within **160 µs**, competing for 750 MiB simultaneously, stalling 905–975 ms each, and all failing with `1450`, immediately before 664 MiB of staggered 32–126 MiB blocks succeeded).
2. **Requalification verdict & Windows limit written down:**
   - **Full `--large-pages` backing is NOT unconditionally requalified on a long-uptime or high-commit Windows 11 host.** Historical `#134` traces on this exact PC show single-threaded refusals down to **16 MiB** (`stamp_mark`, 8 large pages) on a cold fragmented host (`0.87%` backed, starting at request #1 `static_cell` 64 MiB), and a hard host ceiling of **~1,671–1,734 MiB (75–78% of `video`'s 2,230 MiB)** across five consecutive warm-up runs (`video_async_normal_calibration_recovery.json`). Because user space cannot relocate other processes' active/pinned 4 KiB physical pages, no allocator change in `src/page_alloc.cpp` can guarantee 100% large-page backing on a fragmented Windows host. No speculative allocator hack is shipped.
   - **On a freshly booted, low-commit Windows 11 host** (measured today at 12–23 min uptime, `CommitTotal = 69.4–78.2 GB << 125.6 GiB TotalPhys`), the same PC granted **100.0% of every `>= 2 MiB` block** across every demo (`interf_u`, `multichannel_mixer`, `coldfire` 1–32 threads, `video` 1–32 threads including `--max-scratch-mb 8192` at 19 workers / **6,234.4 MiB** / 9 concurrent 250 MiB calls) and up to **32,000 MiB (128 × 250 MiB)** simultaneously in the probe, with **0 refusals** and **4–233 µs** per router allocation (vs **9,429–975,523 µs** under fragmentation on 28 November — **600× to 13,800× slower**).
   - **Why past records were silently confounded (input to Step M2):** `large_pages.status` reports `"ok"` whenever `SeLockMemoryPrivilege` is enabled, even when 99% of bytes fall back. In `#134`'s `video_async_pin_large_page_audit.json`, silent partial fallback moved `video` wall time from **118.1–126.2 s** (100% backed) to **141.2–160.1 s** (+17% to +34%) while the command line still said `--large-pages`.
   - **Protocol limit for Step M2:** Every `--large-pages` timing run MUST gate on **`large_pages.first_refusal == null`** (zero refused events) and record host uptime and `CommitTotal / TotalPhys`. For routine A/B timing on a shared, long-uptime Windows PC where rebooting between runs is impractical, **ordinary pages** (which `#134` calibrated to 0.73% noise with zero physical-fragmentation dependence) avoid this failure mode completely.

---

## 1. Diagnostic built and validated (Ticket steps 2 & 3)

Added structured, thread-safe large-page telemetry in `src/page_alloc.hpp` and `src/page_alloc.cpp`, exposed additively under `large_pages` in `.route.json` (`src/cli.cpp`) without adding CLI options, altering existing JSON fields, or changing routing output:

- **`PageAllocEvent`**: monotonic 1-based request `seq`, `completion_seq`, concurrent `in_flight` count at request start, array `name`, requested `bytes`, rounded `mapped_bytes`, `large_granted`, `injected`, immediate `os_error` (`GetLastError()` on Windows / `errno` on Linux, read before any subsequent OS call), `duration_us`, `cumulative_large_bytes_before`, `cumulative_large_bytes`, and post-call `SystemMemorySnapshot` (`GlobalMemoryStatusEx`, `K32GetPerformanceInfo`, `K32GetProcessMemoryInfo` on Windows; `/proc/meminfo` and `/proc/self/status` on Linux).
- **`PageSetupError`**: captures the exact failing setup API (`GetLargePageMinimum`, `OpenProcessToken`, `LookupPrivilegeValueW`, `AdjustTokenPrivileges`, or Linux THP sysfs) and its `os_error`.
- **`first_refusal`**: pinned to the earliest refused event by `completion_seq`, also printed concisely to stderr when present.
- **Backward compatibility**: when `--large-pages` is off, `large_pages` JSON is byte-for-byte unchanged (`{"requested": false, "status": "off", "page_bytes": 0, "bytes": 0, "large_bytes": 0, "arrays": []}`).
- **Validation**:
  - Boundary unit tests (`page - 1`, `page`, `page + 1`) under normal allocation and injected refusals (`1450`, `1455`) verify zero attempts below `page`, exact rounding at/above `page`, full-buffer writability, monotonic `seq`, `first_refusal` stability, and `configure()` reset.
  - Multi-threaded unit test and end-to-end CLI forced-refusal test (`ScopedForceLargePageRefusal`) confirm byte-identical `.ses` output across ordinary, `--large-pages`, and forced-refusal modes.
  - `test_golden` passes unchanged; live demo runs confirm byte-identical `.ses` SHA-256 between ordinary and `--large-pages` on `ecc83-pp` (`5ac6e1e20abe...`) and `interf_u` (`9c43844c79ab...`), and across 1, 4, 8, and 9 workers on `kit-dev-coldfire-xilinx_5213` (`7f053aeae0ec...`).

---

## 2. Live router allocation traces on StudyPC (fresh boot, 12–23 min uptime)

### 2.1 Demo boards and thread sweep

| Board | Flags | Workers | Eligible (`>=2 MiB`) / Total (MiB) | Large-backed (MiB) | Events | Refused | Max `in_flight` | Max `VirtualAlloc` (µs) | `nodes` blocks |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | `--large-pages` | 9 | 0.0 / 5.3 | 0.0 (n/a) | 0 | 0 | 0 | 0 | 0 >=2M |
| `interf_u` | `--large-pages` | 32 | 180.3 / 187.5 | 180.3 (100% of >=2M) | 23 | 0 | 5 | 33 | 7 × 15.4 MiB |
| `multichannel_mixer-unrouted` | `--large-pages` | 32 | 714.9 / 716.1 | 714.9 (100% of >=2M) | 37 | 0 | 4 | 41 | 15 × 33.4 MiB |
| `kit-dev-coldfire-xilinx_5213` | `--large-pages --threads 1` | 1 | 551.3 / 553.2 | 551.3 (100% of >=2M) | 17 | 0 | 1 | 31 | 1 × 123.5 MiB |
| `kit-dev-coldfire-xilinx_5213` | `--large-pages --threads 4` | 4 | 1029.9 / 1031.8 | 1029.9 (100% of >=2M) | 24 | 0 | 3 | 67 | 4 × 123.5 MiB |
| `kit-dev-coldfire-xilinx_5213` | `--large-pages --threads 8` | 8 | 1585.6 / 1587.6 | 1585.6 (100% of >=2M) | 32 | 0 | 4 | 132 | 8 × 123.5 MiB |
| `kit-dev-coldfire-xilinx_5213` | `--large-pages --threads 32` | 9 | 1724.6 / 1726.5 | 1724.6 (100% of >=2M) | 34 | 0 | 5 | 233 | 9 × 123.5 MiB |
| `video` (`--time-limit-s 15`*) | `--large-pages --threads 1` | 1 | 957.5 / 957.5 | 957.5 (100.0%) | 16 | 0 | 1 | 47 | 1 × 248.3 MiB |
| `video` (`--time-limit-s 15`*) | `--large-pages --threads 4` | 4 | 2043.9 / 2043.9 | 2043.9 (100.0%) | 24 | 0 | 3 | 98 | 4 × 248.3 MiB |
| `video` (`--time-limit-s 15`*) | `--large-pages --threads 8` | 4 | 2043.9 / 2043.9 | 2043.9 (100.0%) | 24 | 0 | 3 | 76 | 4 × 248.3 MiB |
| `video` (`--time-limit-s 15`*) | `--large-pages --threads 32` | 4 | 2043.9 / 2043.9 | 2043.9 (100.0%) | 24 | 0 | 3 | 98 | 4 × 248.3 MiB |
| `video` (`--time-limit-s 15`*) | `--large-pages --threads 32 --max-scratch-mb 8192` | 19 | 6234.4 / 6234.4 | 6234.4 (100.0%) | 54 | 0 | 9 | 15,119 | 19 × 248.3 MiB |

\*`video` sweep used `--time-limit-s 15 --repair-rounds 0 --no-cleanup` to capture the full pass-1 shared + worker allocation sequence without running the multi-minute negotiation tail. Notice `--threads 4`, `8`, and `32` all cap at **4 workers** on `video` (and `--threads 32` caps at **9 workers** on `coldfire`) due to the default `--max-scratch-mb 2048` limit.

### 2.2 Allocation order on `video` (`workers = 4`): fresh boot (2026-12-13) vs `#134` fragmented host (2026-11-28)

| `seq` | Array | Requested (B) | Rounded (B / MiB) | `in_flight` (today) | Today: `us` / status (avail ~85 GB, commit ~70/178 GB) | `#134` (28 Nov): `us` / status (avail ~48 GB, commit ~140/162 GB) |
|---:|---|---:|---:|---:|---|---|
| 1 | `static_cell` | 65,096,720 | 67,108,864 (64) | 1 | 55 µs / OK | 100,063 µs / OK (**1,819× slower**) |
| 2 | `edge_slot` | 65,096,720 | 67,108,864 (64) | 1 | 58 µs / OK | 130,424 µs / OK (**2,249× slower**) |
| 3 | `no_via` | 4,068,545 | 4,194,304 (4) | 1 | 24 µs / OK | 9,429 µs / OK |
| 4 | `edge_val` | 70,440,352 | 71,303,168 (68) | 1 | 25 µs / OK | 224,584 µs / OK |
| 5 | `count` | 32,548,360 | 33,554,432 (32) | 1 | 13 µs / OK | 101,758 µs / OK |
| 6 | `count_m` | 32,548,360 | 33,554,432 (32) | 1 | 9 µs / OK | 129,124 µs / OK |
| 7 | `site_occ` | 8,137,090 | 8,388,608 (8) | 1 | 4 µs / OK | 58,279 µs / OK |
| 8 | `site_m_nz` | 8,137,090 | 8,388,608 (8) | 1 | 4 µs / OK | 58,001 µs / OK |
| 9 | `stamp_mark` | 16,274,180 | 16,777,216 (16) | 1 | 5 µs / OK | 101,366 µs / OK |
| 10 | `hist` | 65,096,720 | 67,108,864 (64) | 1 | 12 µs / OK | 211,448 µs / OK |
| 11 | `nodes` (main) | 260,386,880 | 262,144,000 (250) | 1 | 43 µs / OK | 595,051 µs / OK (**13,838× slower**) |
| 12 | `sites` (main) | 32,548,360 | 33,554,432 (32) | 1 | 13 µs / OK | 91,402 µs / OK |
| 13 | `class_slot` | 65,096,720 | 67,108,864 (64) | 1 | 28 µs / OK | 173,764 µs / OK |
| 14 | `class_edge` | 83,245,216 | 83,886,080 (80) | 1 | 43 µs / OK | 273,180 µs / OK |
| 15 | `class_disk` | 65,096,720 | 67,108,864 (64) | 1 | 35 µs / OK | 252,189 µs / OK |
| **16** | **`nodes` (worker 1)** | **260,386,880** | **262,144,000 (250)** | **1** | **98 µs / OK** | **905,470 µs / FAIL `1450`** |
| **17** | **`nodes` (worker 2)** | **260,386,880** | **262,144,000 (250)** | **2** | **89 µs / OK** | **918,074 µs / FAIL `1450`** |
| **18** | **`nodes` (worker 3)** | **260,386,880** | **262,144,000 (250)** | **3** | **90 µs / OK** | **975,523 µs / FAIL `1450`** |
| 19–21 | `sites` (workers) | 32,548,360 | 33,554,432 (32) | 1 | 35–45 µs / OK | 35–108,160 µs / OK (all 3) |
| 22–25 | `class_occ` | 130,193,440 | 132,120,576 (126) | 1 | 38–41 µs / OK | 169,849–309,907 µs / OK (all 4, staggered 1–27 s) |
| 26 | `forbid` (endgame) | 65,096,720 | 67,108,864 (64) | 1 | (skipped by 15s cap) | 108,884 µs / OK |

---

## 3. Controlled Windows 11 probe results (size, order, concurrency, error taxonomy, accounting)

Two standalone probes were run on StudyPC at 740 s and 956 s uptime (`SeLockMemoryPrivilege` enabled, `GetLargePageMinimum() == 2,097,152` B, baseline `avail_phys = 77.6–78.3 GB`, `commit = 78.2–78.7 / 177.8 GB`) and deleted after recording into [diagnostic.json](diagnostic.json).

### 3.1 Windows 11 error-code taxonomy (`Probe 2`)

| Case | Requested (GiB) | Flags | Granted | `GetLastError()` | Meaning | Duration (µs) |
|---|---:|---|---|---:|---|---:|
| `lp_gt_avail_lt_commit` | 76.29 | `MEM_LARGE_PAGES` | **false** | **`1450`** | `ERROR_NO_SYSTEM_RESOURCES` (commit OK, insufficient physical 2 MiB frames) | 47,147 |
| `ord_gt_avail_lt_commit` | 76.29 | ordinary | **true** | `0` | Commit succeeds without physical RAM | 171 |
| `lp_gt_total_phys` | 129.62 | `MEM_LARGE_PAGES` | **false** | **`1455`** | `ERROR_COMMITMENT_LIMIT` (exceeds commit limit) | 1,209,440 |
| `lp_gt_commit_headroom` | 108.32 | `MEM_LARGE_PAGES` | **false** | **`1450`** | Commit auto-expanded pagefile; physical 2 MiB check returned `1450` | 4,631 |
| `ord_gt_commit_headroom` | 108.32 | ordinary | **true** | `0` | Ordinary commit succeeded after dynamic pagefile growth | 241 |
| `lp_1tib` | 1,024.00 | `MEM_LARGE_PAGES` | **false** | **`1455`** | `ERROR_COMMITMENT_LIMIT` | 151,223 |
| `ord_1tib` | 1,024.00 | ordinary | **false** | **`1455`** | `ERROR_COMMITMENT_LIMIT` | 8,820 |
| `lp_unaligned_2m_plus_1` | 2 MiB + 1 B | `MEM_LARGE_PAGES` | **false** | **`87`** | `ERROR_INVALID_PARAMETER` | 1 |

### 3.2 Physical-memory and commit accounting for 2 GiB (`Probe 2`)

| Allocation state | `avail_phys` delta | `commit_total` delta | `proc_private` delta | `proc_ws` delta |
|---|---:|---:|---:|---:|
| `MEM_LARGE_PAGES` (2 GiB, **untouched**) | **−2.00 GiB** | **+2.00 GiB** | **+2.00 GiB** | **0 MiB** (locked non-pageable) |
| Ordinary `VirtualAlloc` (2 GiB, untouched) | 0 GiB | +2.00 GiB | +2.00 GiB | 0 MiB |
| Ordinary `VirtualAlloc` (2 GiB, touched) | −2.00 GiB | +2.00 GiB | +2.00 GiB | +2.00 GiB |

### 3.3 Size, granularity, order, heap interaction, and concurrency on fresh boot (`Probe 1` & `Probe 2`)

- **Single-block size sweep (`2 MiB` to `2,048 MiB`)**: 16/16 sizes granted (`0` refusals); `250 MiB` took `205 µs`, `2,048 MiB` took `10 µs`.
- **Cumulative granularity sweep (`4,096 MiB` held simultaneously)**: `2048×2 MiB`, `256×16 MiB`, `64×64 MiB`, `32×126 MiB`, `16×250 MiB`, and `8×512 MiB` all hit the 4 GiB cap with **0 refusals** (`79–120 ms` total per 4 GiB).
- **Cumulative 250 MiB hold (`Probe 1` Exp 5)**: **128 × 250 MiB = 32,000 MiB (31.25 GiB)** held simultaneously with **0 refusals**, followed by additional `126/64/32/16/4/2 MiB` chunks all succeeding.
- **Order & ordinary-heap interaction (`Probe 1` Exp 4)**: `nodes_first`, `other_first`, and `after_1536MiB_heap` (after allocating and touching 1.5 GiB of ordinary 4 KiB pages) all granted `4/4` `nodes` blocks with **0 refusals** on the freshly booted host.
- **Concurrency scaling (`Probe 1` Exp 3 & `Probe 2` Test 3)**:
  - On first-touch zeroing (`Probe 1`, 7 workers × 250 MiB after 850 MiB pre-arrays): concurrent barrier launch took **33–48 ms** per call (wall ~45 ms); mutex-serialized launch took **6.1–6.8 ms** per call (wall ~45 ms) — confirming heavy kernel serialization on fresh large-page allocation.
  - On recycled zeroed large pages (`Probe 2`, 16 workers × 250 MiB = 4,000 MiB): concurrent wall **9.7 ms** vs serialized **35.2 ms**, **0 refusals** across 1, 2, 4, 8, and 16 threads.

---

## 4. Correlation across `#134`'s 31 historical `video` runs on StudyPC

Combining `#134`'s four archived StudyPC datasets (`bench/gridless_rt/`) with the controlled probe directly isolates every factor named in Step M1:

| Historical `#134` dataset (StudyPC) | Runs | Large-page backing range | Pattern observed |
|---|---:|---|---|
| `video_async_pin_large_page_audit.json` | 18 | **0.87% → 100.00%** | Run 0 got only `no_via` (4 MiB) + `site_occ`/`site_m_nz` (8 MiB each) = 19.4 MiB; **every `>=16 MiB` block failed**, including single-threaded request #1 (`static_cell`, 64 MiB). Run 1 rose to 3.65%; Runs 2–4 reached 100%; Runs 5–7 slipped to 97.2% / 91.7% / 88.9% (`forbid` / `class_occ`); Runs 8–17 stayed 100%. Wall time was **118.1–126.2 s** at 100% vs **141.2–160.1 s** under partial fallback. |
| `video_async_matched_normal_calibration.json` | 3 | **49.89% → 61.03%** | Three consecutive warm-ups on 28 Nov (10:02–10:21 UTC): `nodes` 0/4 → 1/4 → 1/4, `class_occ` 3/4 → 2/4 → 3/4. |
| `video_page_diag_20261128/audit_result.json` | 1 | **66.60%** | `CommitTotal = 140.77 GB > 125.6 GiB RAM`, `PhysicalAvailable = 47.54 GB`. Every call took **9.4–595.1 ms**; requests 16–18 (3 concurrent worker `nodes`, 250 MiB each, 160 µs apart) all failed with **`1450`** after **905–975 ms**, immediately before 664 MiB of staggered 32–126 MiB blocks succeeded. |
| `video_async_normal_calibration_recovery.json` | 9 | **35.97% → 77.73%** | Climbed across Runs 0–4 (`36.0% → 42.9% → 55.5% → 59.6% → 77.7%`) as Windows coalesced standby pages, then **plateaued at ~1,671–1,734 MiB (75–78%)** across Runs 4–8 (even when all 4 `nodes` blocks succeeded in Runs 6–7, `class_occ` and `forbid` failed). |

### Factor-by-factor correlation summary

1. **Size:** Primary gate under fragmentation. Because `VirtualAlloc(..., MEM_LARGE_PAGES)` is all-or-nothing per call, `<= 8 MiB` (<= 4 frames) succeeded in 31/31 historical runs while `250 MiB` (`nodes`, 125 frames) and `126 MiB` (`class_occ`, 63 frames) suffered the overwhelming majority of refusals.
2. **Order & concurrency:** Early single-threaded allocations consume intact 2 MiB runs first; the parallel worker-startup burst (`init_ctx()` slamming 3–9 concurrent `nodes` allocations within microseconds) multiplies instantaneous contiguous-frame demand (`750+ MiB` at once) and triggers simultaneous kernel timeouts (`1450`). Late allocations (`class_occ`, `forbid`) fail once cumulative locked 2 MiB frames reach the host's fragmentation ceiling (~1.73 GiB in `recovery` Runs 4–8).
3. **System commit & available physical memory:** `PhysicalAvailable` alone does not predict refusal (47.54 GB was available during `#134`'s `1450`). High host uptime and `CommitTotal > TotalPhys` (`140.77 GB > 125.6 GiB` on 28 Nov vs `69.4–78.2 GB << 125.6 GiB` at 12–23 min uptime today) are the strong indicators of 4 KiB physical fragmentation, corroborated by a 600–13,800× jump in `VirtualAlloc(..., MEM_LARGE_PAGES)` latency (`100–595 ms` vs `< 0.1 ms`).
