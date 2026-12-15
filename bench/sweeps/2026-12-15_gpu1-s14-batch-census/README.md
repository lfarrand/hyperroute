# Step GPU1 (Plan Item 83, Phase 1): Step S14 Candidate-Batch Census (`>= 2,048` Gate), Amdahl Ceiling & RX 9070 XT Readiness Probe (2026-12-15)

**Scope & timing notice:** This Phase 1 study analyzes the pinned Step S14 (`7e99333f`) scaling telemetry ([results.json](../2026-12-15_s14-tiled-video-two-level/results.json), `SYNTHETIC: synthetic-tiled-video`, `1×`–`16×`), evaluates Item 83's mandatory `>= 2,048` simultaneous-candidate gate and Amdahl upper bounds, and probes local AMD Radeon RX 9070 XT (`gfx1201`) compute toolchain readiness. **No GPU-vs-CPU wall-clock speedups are claimed here** (Phase 1 ran alongside sibling parallel workers; per `AGENTS.md`, exclusive-slot Step M2 timing is reserved for Phase 2 only if the census gate warrants it). Every metric below is backed by sanitized telemetry in [results.json](results.json) (zero local filesystem paths).

**Architectural boundary (Plan Item 19 ban):** Closed plan item 19 ([docs/GPU_SPIKE.md](../../../docs/GPU_SPIKE.md)) permanently killed six fine-grid GPU families on today's corpus (wavefront A*, GAMER sweeps, rasterized clearance, Vulkan ray-query clearance, congestion warm-start, and embedded-geometry oracles). Plan item 83 is strictly limited to **CPU-authoritative, GPU-advisory bulk multi-net conflict-graph Maximum Independent Set (MIS) assignment and fixed-point candidate scoring** (`include/kr/gpu_mis.hpp`, `src/gpu_mis.cpp`).

---

## Executive Verdicts

### 1. Mandatory `>= 2,048` Simultaneous-Candidate Gate (`1×` -> `16×`)

| Question | Answer from Step S14 (`7e99333f`) |
|---|---|
| **Do `>= 2,048` simultaneous nets arise per wave at `1` candidate/net (`C = 1`)?** | **Only on Pass 1 of `video-8x` (`2,968` nets) and `video-16x` (`5,936` nets).** On `video-1x` (`371`), `video-2x` (`742`), and `video-4x` (`1,484`), no wave reaches `2,048`. In Passes 2–20, `--wide-batch` splits conflicting nets into `K = 4` hash-partitioned waves (`batches = 4`), capping per-wave nets at **`690.8–695.5`** (`8×`) and **`1,385.0–1,394.8`** (`16×`). Thus Pass 1 (`1 / 77` waves) is the **only** wave crossing `2,048` at `C = 1`, representing just **`0.38%–0.43%`** (`8×`) and **`1.99%–2.51%`** (`16×`) of total router time. |
| **When do Passes 2–20 cross `>= 2,048` simultaneous candidates?** | Only if bulk MIS either **(a)** merges `K = 4` waves into a single full-pass wave (`K = 1`: `6/20` passes on `8× wb_base`, `20/20` on `8× wb_global`, `20/20` on `16×` = `3,289–5,579` nets/pass), **OR (b)** evaluates `C >= 2–4` candidate corridors/tracks per net per wave (`C = 2`: `21/77` waves on `16× wb_base`, `77/77` on `16× wb_global`; `C = 4`: `21/77` on `8× wb_base`, `77/77` on `8× wb_global`, `77/77` on both `16×` arms). |
| **Does non-wide-batch (`default` / `global_route`) ever cross `2,048`?** | **NO.** Disjoint-window batches average `1.29` (`1×`) to `5.96` (`16×`, max `7.4` nets/batch across `30,065` batches) — two to three orders of magnitude below `2,048`. |

### 2. Amdahl Upper Bound vs. Item 83 Kill Criteria (`< 49.5 s` on `1×`, `>= 1.25×` on `8×`/`16×`)

Assuming an **impossible `0.00 s` oracle** that eliminates **100.0% of the entire `negotiate` phase** (including A* path generation, occupancy stamping, PCIe transfers, and CPU exact verification):

| Board & `--wide-batch` Arm | Router (s) | Negotiate Share | `endgame + 2nd chance` Share | `cleanup` Share | Amdahl Ceiling (`neg -> 0.00 s`) | Item 83 Kill Bar (`>= 1.25×`) | Passes `>= 2,048` Gate? |
|---|---:|---:|---:|---:|---:|---|---|
| `video` (`1×`) `wb_base` | `65.69` | `40.22%` (`26.42 s`) | `37.36%` (`24.54 s`) | `4.84%` (`3.18 s`) | `1.673×` (`39.27 s`) | `< 49.5 s` (in theory) | **NO** (`371` pass-1, `54.8` avg) |
| `video` (`1×`) `wb_global` | `58.44` | `26.20%` (`15.31 s`) | `47.38%` (`27.69 s`) | `8.53%` (`4.98 s`) | `1.355×` (`43.13 s`) | `< 49.5 s` (in theory) | **NO** (`371` pass-1, `65.3` avg) |
| `video-8x` `wb_base` | `810.96` | `18.70%` (`151.64 s`) | **`65.90%`** (`534.46 s`) | `13.86%` (`112.39 s`) | **`1.230×`** (`659.32 s`) | **IMPOSSIBLE (`< 1.25×`)** | Pass 1 only (`C=1`) / `21/77` (`C=4`) |
| `video-8x` `wb_global` | `432.41` | `15.28%` (`66.06 s`) | **`70.20%`** (`303.53 s`) | `10.25%` (`44.31 s`) | **`1.180×`** (`366.35 s`) | **IMPOSSIBLE (`< 1.25×`)** | Pass 1 only (`C=1`) / `77/77` (`C=4`) |
| `video-16x` `wb_base` | `968.98` | `20.04%` (`194.15 s`) | **`60.84%`** (`589.50 s`) | `16.19%` (`156.92 s`) | **`1.251×`** (`774.83 s`) | **Effectively impossible†** | Pass 1 only (`C=1`) / `77/77` (`C=4`) |
| `video-16x` `wb_global` | `685.48` | `12.77%` (`87.54 s`) | **`70.59%`** (`483.85 s`) | `11.61%` (`79.62 s`) | **`1.146×`** (`597.94 s`) | **IMPOSSIBLE (`< 1.25×`)** | Pass 1 only (`C=1`) / `77/77` (`C=4`) |

† *On `video-16x wb_base`, the `1.2506×` ceiling requires `0.00 s` total negotiation — even `0.5 s` of residual A* path generation, stamping, PCIe transfer, or CPU verification drops end-to-end speedup to `1.2498× < 1.25×`.*

### 3. Phase 2 Go / No-Go Recommendation

- **Recommendation: DEFER / CONDITIONAL NO-GO ON PHASE 2 GPU KERNEL BENCHMARKING UNTIL `MC9` (ITEM 81) + `MC10` (ITEM 82) LAND.**
- **Why:**
  1. On current `main` (`S14` baseline), serial `endgame + second_chance` (`60.84%–70.59%` of router time on `8×–16×`) plus `cleanup` (`10.25%–16.19%`) leaves negotiation at only **`12.77%–20.04%`**. Amdahl's law proves **mathematically impossible** to clear Item 83's `>= 1.25×` bar on `video-8x` (`1.180×–1.230×`) and `video-16x wb_global` (`1.146×`), and practically impossible on `video-16x wb_base` (`1.251×` requires zero negotiation cost including A* path generation).
  2. Furthermore, on `8×` and `16×`, `--max-scratch-mb 2048` currently throttles CPU negotiation down to `8` and `7` workers despite MC3b tile-paged slabs using only `701–713 MiB`. Lifting that CPU cap alone (`7 -> 16` CPU workers) shrinks the negotiation share further before any GPU dispatch runs.
  3. **Post-MC9 sensitivity check:** If `MC9` (item 81) compresses `endgame + second_chance` by `6×` on `video-16x`, negotiation's share rises to `40.64%` (`1.685×` ceiling, `wb_base`) or `31.01%` (`1.450×` ceiling, `wb_global`) — *if* CPU negotiation stays at 7 workers — or drops back to `27.55%` (`1.380×`, `wb_base`) / `19.99%` (`1.250×`, `wb_global`) once CPU workers uncap to `16`.
  4. **Exact reopening trigger for Phase 2:** Re-measure `video-8x` and `video-16x` after `MC9` + `MC10` land. Open an exclusive-slot Step M2 RX 9070 XT benchmark **only if** bulk candidate scoring + conflict-graph MIS waves (including multi-candidate `K=1` or post-negotiation bulk conflict resolution) simultaneously satisfy:
     - `>= 2,048` simultaneous candidates per wave, AND
     - `>= 30%` of post-MC9 end-to-end wall time spent inside the offloadable bulk scoring/MIS stage (headroom above the `1.25×` kill bar after PCIe transfer and CPU exact-clearance verification).
     - Otherwise close Plan Item 83 cleanly as **NO-GO**.

---

## 1. Full Step S14 Phase-Share & Batch-Width Census (`1×`–`16×`)

All 17 Round-1 scale points from `bench/sweeps/2026-12-15_s14-tiled-video-two-level/results.json` (`--threads 32`, `--pin-main-cpu 20`, ordinary pages):

| Board | Arm | Slot | Router (s) | Neg % | `eg+2c` % | Cleanup % | LCR % | Workers | Passes | Waves | Pass-1 Nets | P2–End Max Nets/Wave | Avg Nets/Wave | Waves `>= 2,048` (`C=1 / C=2 / C=4`) | Amdahl (`neg=0`) | Post-MC9 `6×` Ceiling |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---|---:|---:|
| `video` (`1×`) | `default` | `exclusive` | 288.62 | 63.27% | 17.83% | 6.51% | 11.89% | 16 | 38 | 4,904 | 371 | 1.8 | 1.29 | `0 / 0 / 0` | 2.723× | 3.893× |
| `video` (`1×`) | `global_route` | `exclusive` | 164.10 | 37.64% | 32.89% | 11.12% | 17.34% | 16 | 27 | 4,581 | 371 | 1.8 | 1.41 | `0 / 0 / 0` | 1.604× | 2.077× |
| `video` (`1×`) | `wb_base` | `exclusive` | 65.69 | 40.22% | 37.36% | 4.84% | 15.54% | 16 | 20 | 77 | 371 | 86.0 | 54.83 | `0 / 0 / 0` | 1.673× | 2.404× |
| `video` (`1×`) | `wb_global` | `exclusive` | 58.44 | 26.20% | 47.38% | 8.53% | 14.75% | 16 | 20 | 77 | 371 | 87.0 | 65.31 | `0 / 0 / 0` | 1.355× | 1.764× |
| `video-2x` | `default` | `exclusive` | 653.58 | 58.84% | 24.15% | 9.95% | 6.63% | 12 | 33 | 9,706 | 742 | 1.9 | 1.51 | `0 / 0 / 0` | 2.429× | 3.796× |
| `video-2x` | `global_route` | `exclusive` | 427.29 | 37.33% | 38.31% | 13.95% | 9.45% | 12 | 29 | 9,657 | 742 | 2.0 | 1.63 | `0 / 0 / 0` | 1.596× | 2.214× |
| `video-2x` | `wb_base` | `exclusive` | 214.14 | 21.15% | 61.30% | 9.62% | 6.16% | 12 | 20 | 77 | 742 | 171.5 | 128.79 | `0 / 0 / 1` | 1.268× | 1.762× |
| `video-2x` | `wb_global` | `exclusive` | 161.32 | 18.10% | 62.71% | 7.59% | 8.91% | 12 | 20 | 77 | 742 | 174.5 | 147.65 | `0 / 0 / 1` | 1.221× | 1.611× |
| `video-4x` | `global_route` | `exclusive` | 711.86 | 36.83% | 41.18% | 14.82% | 5.79% | 9 | 28 | 12,486 | 1,484 | 3.0 | 2.46 | `0 / 0 / 0` | 1.583× | 2.277× |
| `video-4x` | `wb_base` | `exclusive` | 450.83 | 24.78% | 59.42% | 12.65% | 1.96% | 9 | 20 | 77 | 1,484 | 346.5 | 259.84 | `0 / 1 / 1` | 1.329× | 1.964× |
| `video-4x` | `wb_global` | `exclusive` | 246.35 | 16.16% | 64.90% | 10.43% | 5.09% | 9 | 20 | 77 | 1,484 | 345.8 | 297.12 | `0 / 1 / 1` | 1.193× | 1.543× |
| `video-8x` | `global_route`‡ | `in_use`‡ | 1,021.67‡ | 36.22% | 41.28% | 19.89% | 1.16% | 8 | 40 | 24,167 | 2,968 | 4.4 | 3.76 | `0 / 0 / 0` | 1.568× | 2.233× |
| `video-8x` | `wb_base` | `exclusive` | 810.96 | 18.70% | 65.90% | 13.86% | 0.49% | 8 | 20 | 77 | **2,968** | 695.5 | 520.86 | `1 / 1 / 21` | **1.230×** | 1.709× |
| `video-8x` | `wb_global` | `exclusive` | 432.41 | 15.28% | 70.20% | 10.25% | 1.26% | 8 | 20 | 77 | **2,968** | 690.8 | 616.45 | `1 / 1 / 77` | **1.180×** | 1.583× |
| `video-16x` | `global_route` | `exclusive` | 1,282.25 | 30.64% | 49.83% | 16.58% | 0.64% | 7 | 40 | 30,065 | 5,936 | 7.1 | 5.96 | `0 / 0 / 0` | 1.442× | 2.101× |
| `video-16x` | `wb_base` | `exclusive` | 968.98 | 20.04% | 60.84% | 16.19% | 0.47% | 7 | 20 | 77 | **5,936** | 1,385.0 | 1,037.96 | `1 / 21 / 77` | **1.251×** | 1.685× |
| `video-16x` | `wb_global` | `exclusive` | 685.48 | 12.77% | 70.59% | 11.61% | 0.47% | 7 | 20 | 77 | **5,936** | 1,394.8 | 1,225.16 | `1 / 77 / 77` | **1.146×** | 1.450× |

‡ `video-8x global_route` started while the PC was `in_use` in Step S14; its seconds carry no speed claim.

### Per-Pass Width Trajectory on `video-16x` (`wb_base` vs. `wb_global`)

- **Pass 1 (`batches = 1`):** `5,936` nets in one wave (`19.28 s` / `1.99%` on `wb_base`, `17.23 s` / `2.51%` on `wb_global`), leaving `5,540` / `5,579` conflicting nets.
- **Passes 2–20 (`batches = 4`, `K = 4` hash waves):**
  - `wb_base`: decays smoothly from `5,540` nets (`1,385.0`/wave, `10.92 s`) in Pass 2 down to `3,289` nets (`822.2`/wave, `9.38 s`) in Pass 20, ending with `3,316` conflicting nets handed to `endgame`.
  - `wb_global`: decays from `5,579` nets (`1,394.8`/wave, `2.98 s`) in Pass 2 down to `4,365` nets (`1,091.2`/wave, `4.82 s`) in Pass 20, ending with `4,382` conflicting nets handed to `endgame`.
- Full pass-by-pass arrays for `video-1x`, `video-8x`, and `video-16x` (`wb_base` and `wb_global`) are embedded in [results.json](results.json).

---

## 2. Local RX 9070 XT (`gfx1201`) Compute Readiness Probe

All three GPU compute stacks are installed, healthy, and ready on Lee's PC (zero local paths recorded):

| Compute Stack | Status | Version / Compiler / Driver | RX 9070 XT Device Mapping |
|---|---|---|---|
| **HIP / ROCm (TheRock)** | **READY** | HIP `7.16.26363-b2099a6b87`; `AMD clang version 24.0.0git (ROCm/llvm-project 522f87a2aede45bb5060a6a1972ac45945c07138)`; `hipcc` & `hipinfo` present | **`device#1`**: `AMD Radeon RX 9070 XT` (`gfx1201`), `32` WGPs (`64` RDNA4 CUs), `2460 MHz`, `15.92 GiB` VRAM (`17,095,983,104` B), `warpSize = 32`, `maxThreadsPerBlock = 1024` |
| **Vulkan Compute** | **READY** | Vulkan SDK `1.4.363.1` (`glslc` present); Instance `1.4.363`; Device API `1.4.359`; Driver `2.0.416` / `AMD proprietary driver 26.11.2 (LLPC)` | **`GPU0`**: `AMD Radeon RX 9070 XT` (`PHYSICAL_DEVICE_TYPE_DISCRETE_GPU`, `vendorID 0x1002`, `deviceID 0x7550`) |
| **OpenCL** | **READY** | `OpenCL 2.1 AMD-APP (3686.0)`; Driver `3686.0 (PAL,LC)` | `AMD Radeon RX 9070 XT`, `32` max compute units, `17,095,983,104` B global memory |

**Critical HIP device-selection hazard:** `hipinfo` enumerates the integrated `AMD Radeon(TM) Graphics` (`gfx1036`, `1` WGP) as **`device#0`** and the discrete `AMD Radeon RX 9070 XT` (`gfx1201`, `32` WGPs) as **`device#1`**. Any Phase 2 HIP kernel harness MUST explicitly select the discrete `gfx1201` device (never default `device#0`).

---

## 3. CPU-Authoritative / GPU-Advisory Contract Implemented in Phase 1

To establish an ironclad correctness & determinism boundary before any GPU kernel code is ever written, Phase 1 delivers `include/kr/gpu_mis.hpp`, `src/gpu_mis.cpp`, and `tests/test_gpu_mis.cpp`:

1. **Pure `int64_t` fixed-point scoring (`score_candidates_fixed_point`)** with overflow-safe saturated integer arithmetic (zero floating-point drift across compilers/architectures, UBSan-clean).
2. **WDDM TDR dispatch chunking (`plan_tdr_chunks`)** enforcing bounded `max_chunk_candidates`, `max_chunk_edges`, and `tdr_limit_ms <= 2000` in canonical `(net_id, cand_id)` order.
3. **Deterministic Blelloch / Luby parallel-friendly MIS (`select_conflict_mis`)** with untrusted advisory score sanitization (rejecting `NaN`/`Inf`, conflicting/out-of-range GPU MIS proposals), CPU-authoritative canonical `(net_id, cand_id)` tie-breaking, exact conflict & maximality verification (`verify_mis_independent`, `verify_mis_maximal`), and `1t == 16t` bit-identical output.
4. **CPU-authoritative exact-clearance commit gate (`commit_advisory_mis`)** validating every selected candidate against `verify_routes()` and rejecting/rolling back any illegal candidate so a malicious or buggy GPU advisory can never introduce a KiCad DRC violation.
