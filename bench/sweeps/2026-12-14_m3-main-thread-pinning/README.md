# Step M3: Main-thread pinning across both CCDs on synchronous boards (2026-12-14)

Evidence report for **Step M3: Decide main-thread pinning** ([docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md), [tickets/video-async-affinity.md](../../../tickets/video-async-affinity.md) steps 7–9), measured on Lee's PC in an exclusive quiet slot under the Step M2 [PC timing protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol).

Raw sanitized data (78 runs across 3 boards, zero local paths): [results.json](results.json).

## Executive verdict

- **CCD1 main-thread pinning transfers across physical cores and wins 14 of 15 timed rounds across all three synchronous boards** (`interf_u`, `kit-dev-coldfire-xilinx_5213`, and `video`) while workers keep all 32 logical CPUs (`0xffffffff`):
  - **`cpu20` (CCD1 core 10):** **14 / 15 wins** (`6/6` `interf_u`, `5/6` `coldfire`, `3/3` `video`), median paired wall-time saving **`+15.32%`** on `interf_u` (**resolved faster**), **`+9.97%`** on `coldfire`, and **`+5.26%`** on `video` (**resolved faster**). Cuts timing spread from **`17.99%` → `4.66%`** (`3.86×` tighter) on `coldfire` and from **`7.95%` → `3.25%`** (`2.45×` tighter) on `video`.
  - **`cpu26` (CCD1 core 13):** **14 / 15 wins** (`6/6` `interf_u`, `5/6` `coldfire`, `3/3` `video`), median paired wall-time saving **`+13.55%`** on `interf_u` (**resolved faster**), **`+10.82%`** on `coldfire`, and **`+6.53%`** on `video`. Cuts `coldfire` spread from **`17.99%` → `3.32%`** (`5.42×` tighter).
- **Both CCD0 cores fail and reproduce the `~1.3×` bimodal shifts seen in Steps S4 and S5:**
  - **`cpu4` (CCD0 core 2):** **1 / 15 wins**, median paired change **`−7.72%`** (`interf_u`), **`−4.38%`** (`coldfire`), **`−3.40%`** (`video`), with **`24.44%`** spread on `coldfire` and **`13.29%`** on `video`.
  - **`cpu10` (CCD0 core 5):** **6 / 15 wins**, median paired change **`+1.73%`** (`interf_u`), **`−1.81%`** (`coldfire`), **`−0.46%`** (`video`), with **`14.44%`** spread on `coldfire` and **`13.23%`** on `video`.
- **Root cause caught live:** Two CCD0 regime transitions occurred during the sweep — on `coldfire` Round 6, pinned CCD0 `cpu4` dropped **`1.315×`** from `45.73–47.57 s` (Rounds 1–5) to `36.18 s` (Round 6) while `free` dropped from `43.37–45.48 s` to `37.63 s`; on `video` Round 1 → Round 2, `cpu4`/`cpu10` dropped from `351.19–352.45 s` to `309.50–310.16 s` while `free` dropped from `333.59 s` to `308.74 s`. Across the entire ~110-minute session, **neither CCD1 core entered the slow regime**. Because Windows preferentially schedules `free` onto CCD0, normal scheduling inherits CCD0's intermittent slow state even though both CCDs carry identical 96 MiB 3D V-Cache L3.
- **Policy deployed (ticket step 9):** Normal OS scheduling remains the default everywhere. An **opt-in Windows launcher flag** `--pin-main-cpu <N>` is added to [tools/ab_bench.py](../../../tools/ab_bench.py) (with live Windows `GetLogicalProcessorInformationEx` topology validation, main-thread-only `SetThreadAffinityMask` before `ResumeThread`, live worker-thread full-mask audit, and clean rejection on non-Windows hosts).
- **Remaining for Step M3 exit (ticket step 10):** Run one held-out **separate-day verification** of the deployed `tools/ab_bench.py --pin-main-cpu 20` launcher with determinism and KiCad checks before marking Step M3 `done` in [docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md).

## Live Ryzen 9 9950X3D2 topology (`GetLogicalProcessorInformationEx`)

Queried directly from Windows `RelationProcessorCore` and `RelationCache` before the runs. Unlike the asymmetric 9950X3D (one 96 MiB + one 32 MiB CCD), Lee's **Ryzen 9 9950X3D2** has **symmetric 96.0 MiB (100,663,296 B, 16-way, 64 B line) Unified L3 cache on both CCD0 and CCD1** (192 MiB total L3):

| CCD | L3 Cache | Logical CPU Mask | Physical Cores (SMT pairs) | Selected Test Arms |
|---:|---:|---|---|---|
| **CCD0** | 96.0 MiB Unified (16-way, 64 B) | `0x0000ffff` (CPUs `0..15`) | Core 0 `[0,1]`, Core 1 `[2,3]`, **Core 2 `[4,5]`**, Core 3 `[6,7]`, Core 4 `[8,9]`, **Core 5 `[10,11]`**, Core 6 `[12,13]`, Core 7 `[14,15]` | **`cpu4`** (Core 2, `0x10`), **`cpu10`** (Core 5, `0x400`) |
| **CCD1** | 96.0 MiB Unified (16-way, 64 B) | `0xffff0000` (CPUs `16..31`) | Core 8 `[16,17]`, Core 9 `[18,19]`, **Core 10 `[20,21]`**, Core 11 `[22,23]`, Core 12 `[24,25]`, **Core 13 `[26,27]`**, Core 14 `[28,29]`, Core 15 `[30,31]` | **`cpu20`** (Core 10, `0x100000`), **`cpu26`** (Core 13, `0x4000000`) |

All four pinned arms select the first SMT thread of four distinct physical cores symmetrically positioned within each CCD (3rd and 6th core of CCD0 vs 3rd and 6th core of CCD1). In every pinned run, only the suspended primary thread receives `SetThreadAffinityMask(hThread, 1 << cpu)` before `ResumeThread`; worker threads inherit the full process affinity mask (`0xffffffff`).

## Environment, provenance, and protocol checks

- **Commit:** `73110c89c94180b9a99335e3e0dc4df6e859a326` (`origin/main`, no C++ or routing changes)
- **Compiler:** AMD clang version `24.0.0git` (`ROCm/llvm-project 522f87a2aede45bb5060a6a1972ac45945c07138`), Ninja, Release (`-O3 -DNDEBUG -ffp-contract=off`), built outside the clone
- **Binary:** `3,722,752` bytes, SHA-256 `387930a78d47e6575004aa1719bd513dc484228f7dbc7f5e4abe7bc9be25f1e3`
- **Host:** Lee's PC — AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors), Windows 11 Pro, KiCad `10.0.8`
- **Page mode:** Ordinary pages (no `--large-pages`), verified `large_pages.status == "off"` on **78 / 78** runs
- **Routing mode:** Default synchronous routing (`--threads 32`, ordinary pages), freshly exported DSNs via `tools/kicad_roundtrip.py prepare` matching `pc/0018` project rules
- **Power plan & sleep guard:** `Power Scheme GUID: 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c (High performance)`, AC power (`ACLineStatus = 1`), `STANDBYIDLE = 0`, `HIBERNATEIDLE = 0` verified unchanged before and after every board block; `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held throughout; max `|wall - monotonic|` drift across all 78 runs was `0.0047 s` (no sleep)
- **Slot state:** `exclusive` — zero competing router, compiler, or KiCad processes before, during (per-poll process snapshot), and after every block
- **Correctness & affinity audit (all 78 runs = 3 discarded warm-ups + 75 timed runs):**
  - **100% byte-identical normalized `.ses` SHA-256** per board across every arm and round
  - **100% exact expansion match to `pc/0018`** on all 3 boards (`interf_u`: `28,873,633`; `coldfire`: `119,400,347`; `video`: `1,170,228,205`)
  - **7,439 / 7,439** live main-thread mask checks matched expected mask (`0xffffffff` for `free`, `1 << cpu` for pinned)
  - **43,077 / 43,077** live worker-thread mask checks observed `0xffffffff` (every worker retained all 32 logical CPUs)

| Board | DSN bytes | Normalized DSN SHA-256 (prefix) | Expansions (`pc/0018`) | Normalized `.ses` SHA-256 (prefix) | Warm-up (`free`, discarded) | Timed block |
|---|---:|---|---:|---|---:|---:|
| `interf_u` | 122,567 | `719349b2e021` | 28,873,633 | `3ec72ccca8ec` | 7.553 s | 6 rounds (30 runs, 199.2 s) |
| `kit-dev-coldfire-xilinx_5213` | 266,982 | `338c712ec4a7` | 119,400,347 | `e12344b274b1` | 46.367 s | 6 rounds (30 runs, 1,311.1 s) |
| `video` | 231,281 | `49e973e763eb` | 1,170,228,205 | `b3e7b0a092ac` | 343.486 s | 3 rounds (15 runs, 5,059.0 s) |

## Per-board results (5 balanced arms, cyclic / counterbalanced order)

### 1. `interf_u` (6 balanced rounds, 30 timed runs, `28,873,633` expansions, `197/200` routed)

| Arm | CCD | Wall min..max (s) | Wall median (s) | Spread | Router med (s) | Main CPU med (s) | Proc CPU med (s) | Paired vs `free` (wins) | Median paired saving | Range verdict vs `free` |
|---|---|---|---|---:|---:|---:|---:|---|---:|---|
| `free` | any | `6.211 .. 6.811` | 6.630 | 9.06% | 6.441 | 6.125 | 6.539 | baseline | — | — |
| `cpu4` | CCD0 | `6.761 .. 7.330` | 6.929 | 8.21% | 6.764 | 6.469 | 6.852 | 0 / 6 | −7.72% (−0.511 s) | not resolved |
| `cpu10` | CCD0 | `6.291 .. 6.659` | 6.525 | 5.64% | 6.341 | 6.055 | 6.422 | 5 / 6 | +1.73% (+0.116 s) | not resolved |
| **`cpu20`** | **CCD1** | **`5.414 .. 5.860`** | **5.573** | 8.00% | **5.423** | **5.102** | **5.516** | **6 / 6** | **+15.32% (+1.019 s)** | **faster (resolved)** |
| **`cpu26`** | **CCD1** | **`5.201 .. 5.981`** | **5.729** | 13.61% | **5.567** | **5.281** | **5.609** | **6 / 6** | **+13.55% (+0.908 s)** | **faster (resolved)** |

Paired per-round savings vs `free`:
- `cpu20`: `+17.96%`, `+14.23%`, `+17.75%`, `+15.94%`, `+5.65%`, `+14.70%`
- `cpu26`: `+16.56%`, `+14.20%`, `+12.90%`, `+10.72%`, `+7.82%`, `+19.56%`

### 2. `kit-dev-coldfire-xilinx_5213` (6 balanced rounds, 30 timed runs, `119,400,347` expansions, `531/534` routed)

| Arm | CCD | Wall min..max (s) | Wall median (s) | Spread | Router med (s) | Main CPU med (s) | Proc CPU med (s) | Paired vs `free` (wins) | Median paired saving | Range verdict vs `free` |
|---|---|---|---|---:|---:|---:|---:|---|---:|---|
| `free` | any | `37.626 .. 45.480` | 43.662 | 17.99% | 43.405 | 42.766 | 44.359 | baseline | — | — |
| `cpu4` | CCD0 | `36.179 .. 47.573` | 46.624 | 24.44% | 46.357 | 45.633 | 47.531 | 1 / 6 | −4.38% (−1.979 s) | not resolved |
| `cpu10` | CCD0 | `40.118 .. 46.529` | 44.408 | 14.44% | 44.156 | 43.453 | 45.250 | 0 / 6 | −1.81% (−0.791 s) | not resolved |
| **`cpu20`** | **CCD1** | **`38.289 .. 40.120`** | **39.270** | **4.66%** | **39.033** | **38.367** | **40.070** | **5 / 6** | **+9.97% (+4.355 s)** | not resolved (R6 flip) |
| **`cpu26`** | **CCD1** | **`38.261 .. 39.550`** | **38.791** | **3.32%** | **38.528** | **37.883** | **39.680** | **5 / 6** | **+10.82% (+4.724 s)** | not resolved (R6 flip) |

Per-round wall times (s) showing the live **Round 6 CCD0 regime flip**:

| Round | Order | `free` | `cpu4` (CCD0) | `cpu10` (CCD0) | `cpu20` (CCD1) | `cpu26` (CCD1) |
|---:|---|---:|---:|---:|---:|---:|
| 1 | `free, cpu4, cpu10, cpu20, cpu26` | 44.903 | 46.769 | 46.529 | **39.674** | **38.845** |
| 2 | `cpu4, cpu10, cpu20, cpu26, free` | 43.365 | 46.479 | 43.545 | **39.691** | **39.550** |
| 3 | `cpu10, cpu20, cpu26, free, cpu4` | 43.903 | 45.730 | 44.074 | **38.866** | **39.139** |
| 4 | `cpu20, cpu26, free, cpu4, cpu10` | 43.421 | 47.199 | 44.742 | **40.120** | **38.736** |
| 5 | `cpu26, free, cpu4, cpu10, cpu20` | 45.480 | 47.573 | 45.742 | **38.524** | **38.375** |
| **6** | `cpu26, cpu20, cpu10, cpu4, free` | **37.626** | **36.179** | 40.118 | 38.289 | 38.261 |

In Rounds 1–5, `cpu20` and `cpu26` beat `free` by `+7.60%` to `+15.62%` on every round with completely non-overlapping ranges (`38.38–40.12 s` vs `43.37–45.48 s`). During Round 6, CCD0 snapped out of its slow state (`cpu4` dropped `11.39 s` / `1.315×`, `free` dropped `7.85 s`), causing the single `−1.76%` / `−1.69%` loss for CCD1 against fast-state `free` — while CCD1's own wall times barely moved (`38.29 s` and `38.26 s`, `<= 4.66%` spread across the entire 22-minute block vs `17.99%` on `free` and `24.44%` on `cpu4`).

### 3. `video` (3 balanced rounds, 15 timed runs, `1,170,228,205` expansions, `1429/1458` routed)

| Arm | CCD | Wall min..max (s) | Wall median (s) | Spread | Router med (s) | Main CPU med (s) | Proc CPU med (s) | Paired vs `free` (wins) | Median paired saving | Range verdict vs `free` |
|---|---|---|---|---:|---:|---:|---:|---|---:|---|
| `free` | any | `308.736 .. 333.587` | 312.555 | 7.95% | 312.263 | 293.234 | 325.078 | baseline | — | — |
| `cpu4` | CCD0 | `309.496 .. 352.453` | 323.196 | 13.29% | 322.837 | 303.594 | 334.266 | 0 / 3 | −3.40% (−10.641 s) | not resolved |
| `cpu10` | CCD0 | `310.155 .. 351.187` | 310.168 | 13.23% | 309.867 | 290.062 | 321.828 | 1 / 3 | −0.46% (−1.419 s) | not resolved |
| **`cpu20`** | **CCD1** | **`296.128 .. 306.021`** | **304.477** | **3.25%** | **304.157** | **280.781** | **315.375** | **3 / 3** | **+5.26% (+16.427 s)** | **faster (resolved)** |
| **`cpu26`** | **CCD1** | **`292.141 .. 309.928`** | **293.717** | 6.06% | **293.450** | **271.797** | **303.953** | **3 / 3** | **+6.53% (+20.414 s)** | not resolved (1.19 s cross-round overlap) |

Per-round wall times (s) showing the **Round 1 → Round 2 CCD0 shift**:

| Round | Order | `free` | `cpu4` (CCD0) | `cpu10` (CCD0) | `cpu20` (CCD1) | `cpu26` (CCD1) |
|---:|---|---:|---:|---:|---:|---:|
| 1 | `free, cpu4, cpu10, cpu20, cpu26` | 333.587 | 352.453 | 351.187 | **306.021** (+8.26%) | **309.928** (+7.09%) |
| 2 | `cpu20, cpu26, free, cpu4, cpu10` | 308.736 | 309.496 | 310.155 | **304.477** (+1.38%) | **293.717** (+4.86%) |
| 3 | `cpu10, cpu4, cpu26, cpu20, free` | 312.555 | 323.196 | 310.168 | **296.128** (+5.26%) | **292.141** (+6.53%) |

Even in Round 2 when CCD0 left its slow state (`free` `308.74 s`, `cpu4` `309.50 s`, `cpu10` `310.16 s`), both CCD1 cores still won (`cpu20` `304.48 s`, `cpu26` `293.72 s`), matching `#134`'s ETW/PMC finding that CCD1 runs at lower CPI on `video` even under quiet conditions.

## CCD0 vs CCD1 pooled analysis

Pooling both physical cores on CCD0 (`cpu4`, `cpu10`) against both physical cores on CCD1 (`cpu20`, `cpu26`):

| Board | CCD0 median [min..max] | CCD0 spread | CCD1 median [min..max] | CCD1 spread | CCD1 vs CCD0 saving |
|---|---:|---:|---:|---:|---:|
| `interf_u` | 6.710 s `[6.291..7.330]` | 15.48% | **5.678 s** `[5.201..5.981]` | 13.73% | **−15.38%** (zero overlap) |
| `kit-dev-coldfire-xilinx_5213` | 45.736 s `[36.179..47.573]` | 24.91% | **38.856 s** `[38.261..40.120]` | **4.79%** | **−15.04%** (5.2× tighter spread) |
| `video` | 316.682 s `[309.496..352.453]` | 13.56% | **300.303 s** `[292.141..309.928]` | **5.92%** | **−5.17%** (2.3× tighter spread) |

Key takeaways:
1. **The effect is CCD-wide, not specific to CPU 20.** `cpu26` matched or exceeded `cpu20` on `coldfire` (`38.79 s` vs `39.27 s`) and `video` (`293.72 s` vs `304.48 s`) and matched within `0.16 s` on `interf_u` (`5.73 s` vs `5.57 s`).
2. **Main-thread CPU time accounts for virtually the entire wall-time difference.** On `video`, median `main_cpu_s` dropped from `293.23 s` (`free`) / `303.59 s` (`cpu4`) to `280.78 s` (`cpu20`) and `271.80 s` (`cpu26`), tracking wall-time deltas almost 1:1.
3. **Why CCD0 fluctuates by up to 1.31×:** Even in an exclusive benchmark slot with zero competing routers or compilers, Windows 11 places OS background work, desktop/UI services, and preferred-core boosts on CCD0. On synchronous single-threaded/mixed phases, CCD0 can deliver fast runs (`36.18 s` `coldfire` R6) when idle, or degrade by 13%–31% when CCD0's L3/clock state is perturbed, dragging `free` along with it. Pinning the main thread to CCD1 isolates the router's hot loop from CCD0 perturbations while keeping all 32 logical CPUs available for parallel batches.

## Per-phase attribution (median seconds per arm)

Every major CPU phase speeds up on CCD1 across all three boards (not just `negotiate`):

| Board | Phase | `free` (s) | `cpu4` (CCD0) | `cpu10` (CCD0) | `cpu20` (CCD1) | `cpu26` (CCD1) |
|---|---|---:|---:|---:|---:|---:|
| `interf_u` | `negotiate` (all passes) | 2.803 | 2.918 | 2.742 | **2.414** | **2.348** |
| | `repair` | 1.143 | 1.212 | 1.103 | **0.942** | **0.985** |
| | `second chance` | 0.826 | 0.889 | 0.821 | **0.703** | **0.709** |
| | `layer-change reroute` | 0.560 | 0.604 | 0.560 | **0.455** | **0.501** |
| | `cleanup` | 0.532 | 0.608 | 0.574 | **0.460** | **0.457** |
| `coldfire` | `negotiate` (all passes) | 24.800 | 26.240 | 24.734 | **22.037** | **22.009** |
| | `layer-change reroute` | 10.387 | 11.222 | 11.172 | **9.136** | **9.144** |
| | `cleanup` | 3.870 | 3.970 | 3.776 | **3.311** | **3.282** |
| | `repair` | 1.747 | 1.904 | 1.896 | **1.606** | **1.624** |
| | `second chance` | 0.888 | 0.920 | 0.919 | **0.812** | **0.829** |
| | `endgame` | 0.450 | 0.482 | 0.481 | **0.395** | **0.429** |
| `video` | `negotiate` (all passes) | 194.262 | 195.937 | 190.304 | **188.283** | **181.630** |
| | `second chance` | 43.091 | 44.868 | 41.489 | **41.605** | **40.787** |
| | `layer-change reroute` | 36.743 | 42.148 | 41.164 | 37.038 | **35.626** |
| | `cleanup` | 20.474 | 21.548 | 20.586 | **19.466** | **19.227** |
| | `endgame` | 16.908 | 16.795 | 15.635 | **15.254** | **15.072** |

## Opt-in launcher implementation and Step 10 handoff

Implemented in [tools/ab_bench.py](../../../tools/ab_bench.py) (default remains normal OS scheduling when omitted):

```bash
python3 tools/ab_bench.py --variant base=build-a/hyperroute.exe --variant opt=build-b/hyperroute.exe \
    --pin-main-cpu 20 --rounds 3 --require-identical --idle --dsn-dir path/to/dsns --json ab.json
```

- **Topology validation:** `validate_pin_main_cpu(cpu)` queries `GetLogicalProcessorInformationEx` (`RelationProcessorCore`, `RelationCache`) and `GetProcessAffinityMask`, rejects invalid/out-of-mask CPUs and non-Windows hosts cleanly, and records the resolved `core`, `smt_siblings`, `ccd`, `l3_size_bytes`, and `process_mask` in `summary["pin_main_cpu"]`.
- **Main-thread-only pinning & live worker audit:** Hooks `kicad_roundtrip._resume_windows_child` while the child is suspended inside `windows_job_process`, applies `SetThreadAffinityMask` only to the primary thread, verifies it before `ResumeThread`, and periodically audits both the primary thread and all spawned worker threads during execution. Any main-mask drift or non-full worker mask fails the run immediately.
- **Live smoke verification (`interf_u`, 1 round × 2 variants, `--pin-main-cpu 20 --require-identical`):** `5.80 s` / `5.75 s`, `28,873,633` expansions (`same`), byte-identical `.ses` (`same`), `ccd = 1`, `l3_size_bytes = 100,663,296`, `main_mask_ok = true`, `worker_all_full = true` (`135` worker checks, all `0xffffffff`).
- **Next step (ticket step 10):** Re-run the deployed `tools/ab_bench.py --pin-main-cpu 20` on a **separate day** with determinism and KiCad regression checks to close Step M3 in [docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md).
