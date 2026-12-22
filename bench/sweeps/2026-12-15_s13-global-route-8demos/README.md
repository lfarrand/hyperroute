# Step S13 (Plan Item 11): Re-measuring `--global-route` vs Default on All 8 KiCad Demos on `main` (`76149457`) (2026-12-15)

Exclusive-slot PC qualification under the Step M2 [PC timing protocol](../../../docs/BENCHMARKS.md#pc-timing-protocol) and Step M3 CCD1 main-thread pinning (`--pin-main-cpu 20`, workers unrestricted) on Lee's Ryzen 9 9950X3D2 (`2026-12-15`), re-measuring opt-in `--global-route` (plan item 11, originally landed in PR `#70` / `pc/0004` at `e469a9f`) against default routing on current `origin/main` (`76149457`, post-C3 `#164`, post-C6 `#157`, post-S5/S7/MC2/MC3/MC6/K2 `#187`–`#201`).

Raw sanitized telemetry for all **48 timed runs** (`2` arms × `3` alternating rounds × `8` demos), **16 fresh KiCad `10.0.8` DRC/connectivity scores**, and **`1t == 32t` determinism checks** (zero local filesystem paths): [results.json](results.json).

## Executive Summary & Lee Disposition Recommendation

- **Default promotion of `--global-route`: NO-GO.** Item 11's **Done when** is not met against either current `main` (`76149457`) or the fixed `pc/0002` denominator:
  - **Completion & DRC (fresh KiCad `10.0.8`):** `default` matches `pc/0021` identically at **`2,798/2,835` (`98.69%`)**, `1,309` vias, `1,332,859,563` expansions, **`0` new DRC** (`40` off-board excluded on `multichannel_mixer-unrouted`). `--global-route` routes **`2,786/2,835` (`98.27%`, `-12` connections: `interf_u +1`, `coldfire -7`, `video -6`)**, `1,340` vias (`+31`), `878,015,918` expansions (`-34.13%`), **`0` new DRC**, `0` class-width issues, and `0` unreported opens across all 8 demos.
  - **Interleaved speed (`3` alternating rounds `AB / BA / AB`, `--threads 32`, `--pin-main-cpu 20`, ordinary pages):**
    - **`2` boards resolved `faster`:** `video` **`1.621×` faster** (`305.614 s -> 188.488 s`, `-38.32%`, `-45.62%` exp, `3/3` wins; `-6` routed) and `pic_programmer` **`1.190×` faster** (`1.325 s -> 1.114 s`, `-15.94%`, `-48.41%` exp, `3/3` wins; same `125/125`, same `1` via).
    - **`2` boards resolved `slower`:** `kit-dev-coldfire-xilinx_5213` **`0.505×` slower** (`34.058 s -> 67.428 s`, `+97.98%`, `+45.69%` exp, `0/3` wins; `-7` routed) and `interf_u` **`0.439×` slower** (`4.618 s -> 10.528 s`, `+127.97%`, `+94.45%` exp, `0/3` wins; `+1` routed to `198/200`).
    - **`4` boards `not resolved`:** `ecc83-pp` and `StickHub` (skipped identically below the `250k` cells/layer threshold), `multichannel_mixer-unrouted` (`+4.22%` exp, `-10` vias), and `complex_hierarchy` (`+26.47%` exp; router-only seconds resolved `slower`).
    - **8-demo sum of per-board medians:** **`348.33 s -> 270.58 s`** (**`-77.75 s` / `-22.32%`**, `1.287×`), carried entirely by `video` (`-117.13 s`) offset by `coldfire` (`+33.37 s`) and `interf_u` (`+5.91 s`). Per-round 8-demo wall sums: R1 `-22.65%`, R2 `-25.82%`, R3 `-17.20%`.
  - **Why the gap widened since `pc/0004` (`e469a9f`):** Modern `main` negotiation already converges cleanly on medium boards (`coldfire` `531/534` in `34.1 s`, `interf_u` `197/200` in `4.6 s`). Constraining those boards with `1 mm` coarse corridors saves negotiation (`-15.5M` on `coldfire`, `-7.1M` on `interf_u`) but leaves more nets conflicted at the end of negotiation, triggering a massive **`repair` blow-up** (`coldfire` `repair` `1.46 s -> 27.20 s` / `+54.68M` exp; `interf_u` `repair` `0.79 s -> 5.08 s` / `+24.22M` exp). On large 4-layer `video`, by contrast, `--global-route` cuts negotiation by **`-66.0%`** (`913.9M -> 310.7M` exp, `189.4 s -> 70.9 s`, `2.67×` faster) for only `0.48 s` (`0.25%`) of coarse overhead — an even larger relative win than `pc/0004` (`-45.62%` vs `-40.9%`), though still at a `-6`-connection cost.
  - **Determinism:** `3/3` bit-identical normalized `.ses` SHA-256 across rounds on all `8/8` boards in both arms, and **`1t == 32t` bit-identical PASS** for `--global-route` on both `interf_u` (`56,144,183` exp, `9a8465f69d71`) and `kit-dev-coldfire-xilinx_5213` (`173,948,581` exp, `f49e621d9264`).

### Lee Disposition Options

| Option | Meaning | Recommendation |
|---|---|---|
| **1. Keep `--global-route` opt-in as it is & close item 11** | Keep `--global-route` shipped as a deterministic, `0`-DRC opt-in speed flag for large 4+ layer boards (`video` `1.621×` faster, `-45.6%` exp at `-6` routed), close item 11 as "opt-in delivered; default promotion no-go" (`AGENTS.md` "Done when cannot be met after a real attempt"), and defer higher-threshold / multilevel global routing to **plan item 31**. | **Recommended** |
| **2. Run another bounded recovery trial on the 8 demos** | Try another narrow corridor-release or higher-cell-threshold heuristic to recover `video`'s `-6` connections and stop `coldfire`'s `+54.7M` `repair` blow-up. | **Not recommended** — three prior recovery trials (`2026-11-23`/`24`, including selective release in `ef12dcf`) already hit the same negotiation-vs-completion wall, and `--wide-batch` already reaches `~55 s` on `video` without slowing down `coldfire`. |
| **3. Remove `--global-route` and close item 11** | Delete the opt-in flag and `src/global_router.{hpp,cpp}`. | **Not recommended** — `src/global_router` is cleanly isolated, `0`-DRC, `1t == 32t` deterministic, delivers `1.621×` on `video` at `0.48 s` coarse cost, and already carries `GlobalGraph::coarsen()` / `lower_cells()` needed for **plan item 31** on genuinely larger (`2×`–`16×` `video`, `>= 4M` cells/layer, 500–2,000+ net) boards. |

## 1. Environment, Provenance, and Step M2 / M3 Protocol Checks

- **Commit tested:** `761494573a98568aac18bc7733e2ec51acff885d` (`origin/main`, `76149457`)
- **Compiler & flags:** `AMD clang version 24.0.0git (ROCm/llvm-project 522f87a2aede45bb5060a6a1972ac45945c07138)`, `Ninja Release (-O3 -DNDEBUG -std=c++20 -D_DLL -D_MT -Xclang --dependent-lib=msvcrt -Wall -Wextra -Wpedantic -ffp-contract=off, KR_BUILD_TESTS=OFF)` (`-ffp-contract=off` verified across all 31 translation units; built outside the clone).
- **Binary:** `4,463,104` B (`sha256: 2bc4d691dd88b1ec...`).
- **Host:** Lee's PC — `Windows 11 Pro, AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors, dual 96 MiB 3D V-Cache CCDs), 128 GB RAM`, KiCad `10.0.8`.
- **Page mode:** ordinary (no --large-pages; large_pages.status == 'off' verified on 48/48 timed runs).
- **Slot state:** `exclusive` — zero competing router, compiler, build, or KiCad processes pre and post both timed blocks (`competing_pre == []`, `competing_post == []`).
- **Main-thread pinning (Step M3):** `--pin-main-cpu 20` (Core `10`, CCD`1`, mask `0x100000`, L3 `100,663,296` B, process mask `0xffffffff`). Live affinity audit across all `48` timed runs: **`48/48`** `main_mask_ok == true` (`4,831` checks) and **`48/48`** `worker_all_full == true` on `0xffffffff` (`76,625` checks).
- **Power plan & sleep guard:** `Power Scheme GUID: 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c  (High performance)`, AC power (`ACLineStatus = 1`), `STANDBYIDLE = 0`, `HIBERNATEIDLE = 0` verified unchanged pre & post both blocks; `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held throughout. Max per-run `|wall - monotonic|` drift: **`0.0038 s`**.
- **Warm-up:** 1 untimed pass per arm on `kit-dev-coldfire-xilinx_5213` immediately before `block1_demos_7` (`default` `37.04 s`, `global` `59.25 s`, discarded); `block2_demos_video` began immediately (`1.7 s` later) in the same continuous thermally settled session.

| Block | Scope | Timed Runs | Elapsed (s) | Wall vs Monotonic Drift (s) | Competing pre / post | Power pre == post | Uptime pre -> post (s) | Commit / Phys pre -> post |
|---|---|---:|---:|---:|---|---|---:|---:|
| `block1_demos_7` | 7 non-video KiCad demos (`default` vs `global`) | 42 | 378.3 | -0.0046 | `[]` / `[]` | YES | 140221 -> 140600 | 0.6583 -> 0.6809 |
| `block2_demos_video` | `video` (`default` vs `global`) | 6 | 1473.3 | -0.0178 | `[]` / `[]` | YES | 140601 -> 142074 | 0.6811 -> 0.6673 |

## 2. All 8 KiCad Demos: Quality, Work, and Interleaved Timing (`default` vs `--global-route`)

### 2A. Fresh KiCad `10.0.8` Connectivity, Vias, Track Length, Expansions, and DRC

| Board | `default` Routed | `global` Routed | Δ Routed | Vias (`def -> glb`) | Track mm (`def -> glb`) | `default` Expansions | `global` Expansions | Δ Exp (%) | New DRC (`def -> glb`) | `.ses` SHA-256 (`def -> glb`) |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | 20/20 | 20/20 | +0 | 0 -> 0 (+0) | 206.0 -> 206.0 | 51,955 | 51,955 | +0.00% | 0 -> **0** | same (`db4ccc615c`) |
| `interf_u` | 197/200 | 198/200 | +1 | 66 -> 77 (+11) | 4590.2 -> 5228.9 | 28,873,633 | 56,144,183 | +94.45% | 0 -> **0** | `3ec72ccca8` -> `9a8465f69d` |
| `pic_programmer` | 125/125 | 125/125 | +0 | 1 -> 1 (+0) | 1795.8 -> 1944.1 | 6,681,417 | 3,446,830 | -48.41% | 0 -> **0** | `b3836ac4c4` -> `10e4632481` |
| `StickHub` | 224/226 | 224/226 | +0 | 49 -> 49 (+0) | 486.1 -> 486.1 | 3,355,339 | 3,355,339 | +0.00% | 0 -> **0** | same (`7d1794313c`) |
| `multichannel_mixer-unrouted` | 160/160 (40 off-board) | 160/160 (40 off-board) | +0 | 40 -> 30 (-10) | 1646.8 -> 1679.1 | 3,242,262 | 3,379,241 | +4.22% | 0 -> **0** | `cf61466f81` -> `395ea702cb` |
| `complex_hierarchy` | 112/112 | 112/112 | +0 | 0 -> 2 (+2) | 1191.3 -> 1229.4 | 1,026,405 | 1,298,092 | +26.47% | 0 -> **0** | `f649c76c20` -> `9e604efe8f` |
| `kit-dev-coldfire-xilinx_5213` | 531/534 | 524/534 | -7 | 251 -> 263 (+12) | 8073.2 -> 8045.7 | 119,400,347 | 173,948,581 | +45.69% | 0 -> **0** | `e12344b274` -> `f49e621d92` |
| `video` | 1429/1458 | 1423/1458 | -6 | 902 -> 918 (+16) | 32240.8 -> 33345.9 | 1,170,228,205 | 636,391,697 | -45.62% | 0 -> **0** | `b3e7b0a092` -> `71315dd4e9` |
| **All 8 demos** | **2798/2835** (98.69%, 40 off-board) | **2786/2835** (98.27%, 40 off-board) | **-12** | **1309 -> 1340** (+31) | 50230.2 -> 52165.2 | **1,332,859,563** | **878,015,918** | **-34.13%** | **0 -> 0** | `2/8` identical (skipped) |

*Note:* `default` reproduces `pc/0021` (`2,798/2,835`, `1,309` vias, `1,332,859,563` expansions, `0` new DRC) identically on every board. Both arms report `0` class-width issues, `0` unreported opens, `8/8` router/KiCad off-board agreement, and `3/3` identical `.ses` SHA-256 across rounds.

### 2B. Interleaved Wall-Clock Timing (`3` Alternating Rounds `AB / BA / AB`, `--threads 32`, `--pin-main-cpu 20`, Ordinary Pages)

| Board | `default` med `[min..max]` (s) | Spread | `global` med `[min..max]` (s) | Spread | Δ (s) | Δ (%) | Paired med (%) | Speedup | `global` Wins | Wall Verdict | Router-Only Verdict |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---|---:|---:|
| `ecc83-pp` | **0.261** `[0.261..0.328]` | 25.59% | **0.273** `[0.263..0.278]` | 5.43% | +0.011 | +4.28% | +0.80% | 0.959× | 1/3 | not resolved | not resolved |
| `interf_u` | **4.618** `[4.494..7.348]` | 61.80% | **10.528** `[9.194..14.662]` | 51.94% | +5.910 | +127.97% | +104.57% | 0.439× | 0/3 | **slower** | **slower** |
| `pic_programmer` | **1.325** `[1.270..1.401]` | 9.85% | **1.114** `[1.076..1.115]` | 3.47% | -0.211 | -15.94% | -18.81% | 1.190× | 3/3 | **faster** | **faster** |
| `StickHub` | **1.117** `[1.099..1.222]` | 11.08% | **1.162** `[1.083..1.243]` | 13.72% | +0.045 | +4.07% | +1.68% | 0.961× | 1/3 | not resolved | not resolved |
| `multichannel_mixer-unrouted` | **0.859** `[0.855..1.087]` | 27.08% | **0.982** `[0.942..1.253]` | 31.67% | +0.122 | +14.23% | +14.23% | 0.875× | 0/3 | not resolved | not resolved |
| `complex_hierarchy` | **0.477** `[0.444..0.626]` | 38.33% | **0.605** `[0.595..0.896]` | 49.70% | +0.128 | +26.91% | +36.32% | 0.788× | 0/3 | not resolved | **slower** |
| `kit-dev-coldfire-xilinx_5213` | **34.058** `[32.716..38.701]` | 17.57% | **67.428** `[59.175..68.371]` | 13.64% | +33.370 | +97.98% | +100.75% | 0.505× | 0/3 | **slower** | **slower** |
| `video` | **305.614** `[283.693..314.700]` | 10.15% | **188.488** `[187.784..191.436]` | 1.94% | -117.126 | -38.32% | -38.56% | 1.621× | 3/3 | **faster** | **faster** |
| **Sum of medians (8 demos)** | **348.329** | — | **270.579** | — | **-77.750** | **-22.32%** | — | **1.287×** | — | `2` faster / `4` not res / `2` slower | `2` faster / `3` not res / `3` slower |

Per-round 8-demo total wall time (`AB / BA / AB`):
- **Round 1 (`default` -> `global`):** `358.82 s` -> `277.55 s` (**`-81.27 s` / `-22.65%`**)
- **Round 2 (`global` -> `default`):** `353.53 s` -> `262.27 s` (**`-91.27 s` / `-25.82%`**)
- **Round 3 (`default` -> `global`):** `326.22 s` -> `270.13 s` (**`-56.10 s` / `-17.20%`**)

## 3. Global-Routing Coarse Stage Cost & Per-Phase Breakdown

### 3A. Coarse Global-Routing Stage Overhead (`--global-route`)

| Board | Coarse Nodes | Global Route (s) | Global Replan (s) | Total Global (s) | Share of Router Time | Global Exp (`route + replan`) | Share of Total Exp | Status |
|---|---:|---:|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | 0 | 0.000 | 0.000 | 0.000 | 0.00% | 0 | 0.00% | skipped (`< 250k` cells/layer) |
| `interf_u` | 28,290 | 0.021 | 0.007 | 0.028 | 0.28% | 277,312 (210,684 + 66,628) | 0.49% | active |
| `pic_programmer` | 35,490 | 0.018 | 0.006 | 0.027 | 3.40% | 231,659 (175,414 + 56,245) | 6.72% | active |
| `StickHub` | 0 | 0.000 | 0.000 | 0.000 | 0.00% | 0 | 0.00% | skipped (`< 250k` cells/layer) |
| `multichannel_mixer-unrouted` | 24,864 | 0.005 | 0.002 | 0.009 | 1.20% | 30,687 (22,234 + 8,453) | 0.91% | active |
| `complex_hierarchy` | 18,190 | 0.007 | 0.002 | 0.010 | 3.05% | 61,822 (48,489 + 13,333) | 4.76% | active |
| `kit-dev-coldfire-xilinx_5213` | 56,784 | 0.054 | 0.022 | 0.080 | 0.12% | 524,482 (383,735 + 140,747) | 0.30% | active |
| `video` | 135,648 | 0.351 | 0.113 | 0.476 | 0.25% | 4,030,687 (3,026,083 + 1,004,604) | 0.63% | active |

### 3B. Why `video` Wins (`1.621×`) While `coldfire` (`0.505×`) and `interf_u` (`0.439×`) Regress

| Board | Phase | `default` med (s) | `global` med (s) | Δ (s) | `default` Exp | `global` Exp | Δ Exp |
|---|---|---:|---:|---:|---:|---:|---:|
| `video` | global route | 0.000 | 0.351 | +0.351 | 0 | 3,026,083 | +3,026,083 |
| `video` | global replan | 0.000 | 0.113 | +0.113 | 0 | 1,004,604 | +1,004,604 |
| `video` | negotiate (all passes) (`38 -> 27` passes) | 189.415 | 70.949 | -118.466 | 913,937,936 | 310,651,749 | -603,286,187 |
| `video` | endgame | 14.658 | 32.968 | +18.310 | 59,679,573 | 136,699,428 | +77,019,855 |
| `video` | second chance | 36.910 | 30.493 | -6.417 | 110,362,431 | 96,563,565 | -13,798,866 |
| `video` | cleanup | 17.814 | 17.133 | -0.681 | 71,219,047 | 60,751,372 | -10,467,675 |
| `video` | cleanup second chance | 0.935 | 4.200 | +3.266 | 3,027,329 | 15,692,309 | +12,664,980 |
| `video` | via pair removal | 0.598 | 0.472 | -0.126 | 328,833 | 240,666 | -88,167 |
| `video` | layer-change reroute | 34.352 | 31.120 | -3.231 | 11,673,056 | 11,761,921 | +88,865 |
| `kit-dev-coldfire-xilinx_5213` | global route | 0.000 | 0.054 | +0.054 | 0 | 383,735 | +383,735 |
| `kit-dev-coldfire-xilinx_5213` | global replan | 0.000 | 0.022 | +0.022 | 0 | 140,747 | +140,747 |
| `kit-dev-coldfire-xilinx_5213` | negotiate (all passes) (`23 -> 23` passes) | 19.904 | 18.408 | -1.496 | 91,432,287 | 75,931,559 | -15,500,728 |
| `kit-dev-coldfire-xilinx_5213` | endgame | 0.373 | 1.650 | +1.277 | 1,779,859 | 6,019,520 | +4,239,661 |
| `kit-dev-coldfire-xilinx_5213` | second chance | 0.692 | 4.034 | +3.341 | 1,674,380 | 9,026,940 | +7,352,560 |
| `kit-dev-coldfire-xilinx_5213` | repair | 1.463 | 27.204 | +25.741 | 3,908,062 | 58,586,602 | +54,678,540 |
| `kit-dev-coldfire-xilinx_5213` | cleanup | 2.789 | 4.663 | +1.874 | 13,500,362 | 17,658,269 | +4,157,907 |
| `kit-dev-coldfire-xilinx_5213` | cleanup second chance | 0.487 | 0.139 | -0.349 | 1,432,924 | 327,929 | -1,104,995 |
| `kit-dev-coldfire-xilinx_5213` | via pair removal | 0.078 | 0.203 | +0.124 | 63,040 | 110,507 | +47,467 |
| `kit-dev-coldfire-xilinx_5213` | layer-change reroute | 7.512 | 9.132 | +1.620 | 5,609,433 | 5,762,773 | +153,340 |
| `interf_u` | global route | 0.000 | 0.021 | +0.021 | 0 | 210,684 | +210,684 |
| `interf_u` | global replan | 0.000 | 0.007 | +0.007 | 0 | 66,628 | +66,628 |
| `interf_u` | negotiate (all passes) (`14 -> 15` passes) | 1.902 | 1.049 | -0.853 | 13,028,955 | 5,947,462 | -7,081,493 |
| `interf_u` | endgame | 0.119 | 0.564 | +0.445 | 893,821 | 4,234,715 | +3,340,894 |
| `interf_u` | second chance | 0.559 | 1.359 | +0.800 | 4,065,114 | 9,724,703 | +5,659,589 |
| `interf_u` | repair | 0.789 | 5.082 | +4.294 | 5,961,358 | 30,177,264 | +24,215,906 |
| `interf_u` | cleanup | 0.357 | 0.349 | -0.008 | 2,422,278 | 1,839,872 | -582,406 |
| `interf_u` | cleanup second chance | 0.168 | 0.203 | +0.036 | 1,016,521 | 1,039,812 | +23,291 |
| `interf_u` | via pair removal | 0.015 | 0.030 | +0.015 | 59,922 | 60,635 | +713 |
| `interf_u` | layer-change reroute | 0.387 | 1.058 | +0.671 | 1,425,664 | 2,842,408 | +1,416,744 |
| `pic_programmer` | global route | 0.000 | 0.018 | +0.018 | 0 | 175,414 | +175,414 |
| `pic_programmer` | global replan | 0.000 | 0.006 | +0.006 | 0 | 56,245 | +56,245 |
| `pic_programmer` | negotiate (all passes) (`19 -> 13` passes) | 0.799 | 0.430 | -0.369 | 6,081,474 | 2,315,970 | -3,765,504 |
| `pic_programmer` | endgame | 0.006 | 0.051 | +0.045 | 48,266 | 346,146 | +297,880 |
| `pic_programmer` | cleanup | 0.031 | 0.079 | +0.049 | 215,690 | 463,780 | +248,090 |
| `pic_programmer` | cleanup second chance | 0.000 | 0.000 | +0.000 | 0 | 0 | +0 |
| `pic_programmer` | via pair removal | 0.008 | 0.000 | -0.007 | 9,957 | 0 | -9,957 |
| `pic_programmer` | layer-change reroute | 0.096 | 0.037 | -0.059 | 326,030 | 89,275 | -236,755 |

Key phase takeaways:
- **`video`:** Global corridors slash negotiation by **`-603.29M` expansions (`-66.0%`)** and **`-118.47 s`** (`189.42 -> 70.95 s`, `38 -> 27` passes), for just `0.48 s` of coarse work. `endgame` absorbs `+77.02M` (`+18.31 s`), partially offset by faster `second chance` (`-6.42 s`) and `layer-change reroute` (`-3.23 s`), leaving a net **`-117.13 s` (`1.621×`)** speedup at **`-6` connections**.
- **`kit-dev-coldfire-xilinx_5213`:** Negotiation saves `-15.50M` (`-1.50 s`), but constrained corridors leave harder residuals that trigger a **`+54.68M` / `+25.74 s` `repair` explosion** (`1.46 s -> 27.20 s`), plus `+11.59M` (`+4.62 s`) in `endgame + second chance` and `+4.16M` (`+1.87 s`) in `cleanup`, turning a slight negotiation win into a **`+33.37 s` (`0.505×`) slowdown** and **`-7` lost connections**.
- **`interf_u`:** Negotiation drops `-54.4%` (`13.03M -> 5.95M`, `-0.85 s`), but `repair` explodes `+24.22M` (`+4.29 s`, `0.79 -> 5.08 s`) and `endgame + second chance` add `+9.00M` (`+1.25 s`). Although `repair` recovers one extra connection (`197 -> 198/200`), total time more than doubles (`4.62 -> 10.53 s`, `0.439×`).
- **`pic_programmer`:** Negotiation converges in `13` passes instead of `19` (`-3.77M` exp, `-0.37 s`) with negligible downstream cost, delivering a clean **`1.190×` speedup** at `125/125` routed and `1` via.

## 4. Comparison vs Historical `pc/0004` (`e469a9f`) and Plan Item 11 **Done when**

Plan item 11's **Done when** (`docs/PLAN.md`, fixed reference `pc/0002` at `624332c`) requires simultaneously:
1. `video`: `>= 1,347/1,458` routed (`>=` default) within `<= 429,019,122` expansions (`-40%` vs `pc/0002`'s `715,031,871`).
2. `interf_u`: `>= 198/200` within `<= 57,178,706` expansions.
3. `StickHub`: `>= 224/226` within `<= 6,632,984` expansions.
4. `pic_programmer`: `>= 125/125` within `<= 5,311,093` expansions.
5. `0` new KiCad DRC violations on all boards, and no completion regression vs default (`coldfire` `>= 531/534`, `video` `>= 1,429/1,458`).

| Board | `pc/0002` (Item 9 ref) | `pc/0004` (`--global-route`, `e469a9f`) | `pc/0021` / `main` `76149457` (`default`) | Current `--global-route` (`76149457`) | vs Fixed `pc/0002` Bar | vs Current `main` `default` |
|---|---|---|---|---|---|---|
| `ecc83-pp` | 20/20 (0.05M) | 20/20 (0.05M) | 20/20 (0.05M) | 20/20 (0.05M) | — | same routed, `+0.00%` exp |
| `interf_u` | 198/200 (57.18M) | 189/200 (62.26M) | 197/200 (28.87M) | 198/200 (56.14M) | PASS (`198>=198`, `56,144,183` <= `57,178,706`) | `+1` routed, **`+94.45%` exp (`0.439×`)** (FAIL) |
| `pic_programmer` | 125/125 (5.31M) | 125/125 (3.21M) | 125/125 (6.68M) | 125/125 (3.45M) | PASS (`125>=125`, `3,446,830` <= `5,311,093`) | same `125/125`, **`-48.41%` exp (`1.190×`)** (PASS) |
| `StickHub` | 224/226 (6.63M) | 224/226 (6.63M) | 224/226 (3.36M) | 224/226 (3.36M) | PASS (`224>=224`, `3,355,339` <= `6,632,984`) | identical (skipped) |
| `multichannel_mixer-unrouted` | 160/200 (5.03M) | 160/200 (3.84M) | 160/160 (3.24M) | 160/160 (3.38M) | — | same routed, `+4.22%` exp |
| `complex_hierarchy` | 112/112 (1.02M) | 112/112 (1.36M) | 112/112 (1.03M) | 112/112 (1.30M) | — | same routed, `+26.47%` exp |
| `kit-dev-coldfire-xilinx_5213` | 516/534 (192.47M) | 515/534 (171.60M) | 531/534 (119.40M) | 524/534 (173.95M) | — (`524` vs `pc/0002` `516`) | **`-7` routed**, **`+45.69%` exp (`0.505×`)** (FAIL) |
| `video` | 1347/1458 (715.03M) | 1342/1458 (422.82M) | 1429/1458 (1170.23M) | 1423/1458 (636.39M) | **FAIL**: routed `+76` (`1423>=1347`), but `636,391,697` > `429,019,122` | `-45.62%` exp (`1.621×`), **`-6` routed** (FAIL) |

Evolution from `pc/0004` (`2026-11-22`) to `76149457` (`2026-12-15`):
- **On `video`, `--global-route`'s relative work cut grew stronger (`-40.9% -> -45.62%`) and wall speedup grew from `1.36×` to `1.621×`**, because current `main`'s higher-completion pipeline spends much more work in negotiation (`913.9M` exp / `189.4 s`), which global corridors cut by `-66.0%`. However, the completion penalty stayed virtually unchanged (`-5` in `pc/0004` vs `-6` today: `1,423` vs `1,429`), and total `video` expansions (`636.4M`) sit above `pc/0002`'s fixed `429.0M` ceiling.
- **On `coldfire`, `--global-route` flipped from a mild `-10.8%` exp / `-1` routed trade-off in `pc/0004` to a severe `+45.69%` exp / `0.505×` slowdown / `-7` routed regression today**, because modern `main` improved default `coldfire` dramatically (`516 -> 531`, `192.5M -> 119.4M`) while `--global-route` still sits at `173.9M` (`524/534`) due to a `27.2 s` `repair` phase.
- **On `interf_u`, `--global-route` flipped from `-9` routed (`189/200`) in `pc/0004` to `+1` routed (`198/200`) today**, but at nearly `2×` the expansions (`56.1M` vs `28.9M`) and `2.3×` the wall time (`10.53 s` vs `4.62 s`).

## 5. `--global-route` Determinism Spot Check (`--threads 1` vs `--threads 32`)

| Board | `1t` Wall (s) | `1t` Router (s) | `32t` Med Wall (s) | Expansions (`1t == 32t`) | Routed (`1t == 32t`) | Normalized `.ses` SHA-256 (`1t == 32t`) | Verdict |
|---|---:|---:|---:|---:|---|---|---|
| `interf_u` | 13.29 | 13.13 | 10.53 | `56,144,183` == `56,144,183` | `198` == `198` | `9a8465f69d71` == `9a8465f69d71` | **PASS** |
| `kit-dev-coldfire-xilinx_5213` | 75.41 | 75.19 | 67.43 | `173,948,581` == `173,948,581` | `524` == `524` | `f49e621d9264` == `f49e621d9264` | **PASS** |

## 6. Chronological Per-Round Runs (`interf_u`, `pic_programmer`, `coldfire`, `video`)

| R | Board | Arm | Wall (s) | Router (s) | Global (s) | Neg (s) | Endgame (s) | 2nd Ch (s) | Repair (s) | LCR (s) | CPU (s) | Drift (s) | `.ses` SHA-256 |
|---:|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 1 | `interf_u` | `default` | 7.348 | 7.085 | 0.000 | 4.522 | 0.123 | 0.565 | 0.789 | 0.377 | 5.41 | -0.0001 | `3ec72ccca8ec` |
| 1 | `interf_u` | `global` | 14.662 | 14.354 | 0.028 | 1.049 | 0.559 | 1.359 | 8.816 | 1.729 | 12.02 | -0.0002 | `9a8465f69d71` |
| 1 | `pic_programmer` | `default` | 1.325 | 1.091 | 0.000 | 0.799 | 0.006 | 0.000 | 0.000 | 0.096 | 1.12 | -0.0000 | `b3836ac4c496` |
| 1 | `pic_programmer` | `global` | 1.076 | 0.781 | 0.024 | 0.438 | 0.051 | 0.000 | 0.000 | 0.038 | 0.84 | -0.0000 | `10e4632481fa` |
| 1 | `kit-dev-coldfire-xilinx_5213` | `default` | 32.716 | 32.419 | 0.000 | 18.892 | 0.315 | 0.618 | 1.338 | 7.512 | 32.77 | -0.0004 | `e12344b274b1` |
| 1 | `kit-dev-coldfire-xilinx_5213` | `global` | 67.428 | 67.059 | 0.081 | 18.968 | 2.140 | 4.033 | 27.204 | 9.132 | 67.11 | -0.0008 | `f49e621d9264` |
| 2 | `kit-dev-coldfire-xilinx_5213` | `global` | 59.175 | 58.770 | 0.076 | 16.698 | 1.205 | 2.866 | 23.055 | 9.457 | 59.69 | -0.0007 | `f49e621d9264` |
| 2 | `kit-dev-coldfire-xilinx_5213` | `default` | 38.701 | 38.300 | 0.000 | 22.489 | 0.373 | 0.735 | 1.463 | 8.852 | 38.91 | -0.0005 | `e12344b274b1` |
| 2 | `pic_programmer` | `global` | 1.115 | 0.835 | 0.027 | 0.424 | 0.071 | 0.000 | 0.000 | 0.050 | 0.91 | -0.0000 | `10e4632481fa` |
| 2 | `pic_programmer` | `default` | 1.401 | 1.146 | 0.000 | 0.820 | 0.008 | 0.000 | 0.000 | 0.105 | 1.20 | -0.0000 | `b3836ac4c496` |
| 2 | `interf_u` | `global` | 10.528 | 10.281 | 0.032 | 1.209 | 0.679 | 1.567 | 5.082 | 1.058 | 10.38 | -0.0001 | `9a8465f69d71` |
| 2 | `interf_u` | `default` | 4.618 | 4.389 | 0.000 | 1.902 | 0.119 | 0.559 | 0.795 | 0.387 | 4.52 | -0.0001 | `3ec72ccca8ec` |
| 3 | `interf_u` | `default` | 4.494 | 4.271 | 0.000 | 1.825 | 0.117 | 0.556 | 0.759 | 0.389 | 4.36 | -0.0001 | `3ec72ccca8ec` |
| 3 | `interf_u` | `global` | 9.194 | 8.976 | 0.027 | 1.029 | 0.564 | 1.291 | 4.357 | 1.050 | 9.06 | -0.0001 | `9a8465f69d71` |
| 3 | `pic_programmer` | `default` | 1.270 | 0.982 | 0.000 | 0.711 | 0.005 | 0.000 | 0.000 | 0.090 | 1.00 | -0.0000 | `b3836ac4c496` |
| 3 | `pic_programmer` | `global` | 1.114 | 0.768 | 0.023 | 0.430 | 0.050 | 0.000 | 0.000 | 0.037 | 0.80 | -0.0000 | `10e4632481fa` |
| 3 | `kit-dev-coldfire-xilinx_5213` | `default` | 34.058 | 33.743 | 0.000 | 19.903 | 0.420 | 0.692 | 1.504 | 7.504 | 34.31 | -0.0004 | `e12344b274b1` |
| 3 | `kit-dev-coldfire-xilinx_5213` | `global` | 68.371 | 68.120 | 0.073 | 18.408 | 1.650 | 5.095 | 28.622 | 9.015 | 64.94 | -0.0008 | `f49e621d9264` |
| 1 | `video` | `default` | 314.700 | 314.279 | 0.000 | 189.415 | 20.596 | 44.177 | 0.000 | 38.762 | 313.39 | -0.0038 | `b3e7b0a092ac` |
| 1 | `video` | `global` | 191.436 | 191.042 | 0.464 | 72.634 | 32.968 | 30.493 | 0.000 | 31.687 | 195.47 | -0.0023 | `71315dd4e9fa` |
| 2 | `video` | `global` | 187.784 | 187.327 | 0.439 | 69.959 | 33.842 | 31.611 | 0.000 | 28.223 | 190.94 | -0.0023 | `71315dd4e9fa` |
| 2 | `video` | `default` | 305.614 | 305.232 | 0.000 | 200.449 | 14.658 | 36.910 | 0.000 | 33.102 | 301.23 | -0.0037 | `b3e7b0a092ac` |
| 3 | `video` | `default` | 283.693 | 283.335 | 0.000 | 182.826 | 13.940 | 33.806 | 0.000 | 34.352 | 291.14 | -0.0034 | `b3e7b0a092ac` |
| 3 | `video` | `global` | 188.488 | 188.140 | 0.468 | 70.949 | 32.686 | 30.441 | 0.000 | 31.120 | 190.33 | -0.0023 | `71315dd4e9fa` |

## 7. Scaling Outlook (`AGENTS.md`)

This result does not rule out congestion-aware global routing on larger boards (`AGENTS.md`: do not rule a technique out by the size of today's boards alone). On `video` (`1,458` connections, `4` layers), `--global-route` already cuts negotiation by `-66.0%` (`-118.5 s`) and whole-board wall time by `1.621×` (`305.6 s -> 188.5 s`) with only `0.48 s` (`0.25%`) of coarse overhead. The regressions occur on smaller/medium boards (`coldfire`, `interf_u`, `complex_hierarchy`) where modern default negotiation already converges quickly without corridors. **Plan item 31** (multilevel routing on `2×`–`16×` `video`-scale boards, `>= 4M` cells/layer, 4+ layers, 500–2,000+ nets) is the right place to raise the activation threshold and measure how coarse corridor speedups, completion deltas, and `global_nodes` / `global_seconds` scale above today's 8 demos.
