# Step GPU1 (Plan Item 83, Phase 1): Step S14 Candidate-Batch Census (`>= 2,048` Gate), Amdahl Ceiling & RX 9070 XT Readiness Probe (2026-12-15)

**Scope & timing notice:** This Phase 1 study analyzes the pinned Step S14 (`7e99333f`) scaling telemetry ([results.json](../2026-12-15_s14-tiled-video-two-level/results.json), `SYNTHETIC: synthetic-tiled-video`, `1×`–`16×`), evaluates Item 83's mandatory `>= 2,048` simultaneous-candidate gate and Amdahl upper bounds, and probes local AMD Radeon RX 9070 XT (`gfx1201`) compute toolchain readiness. **No GPU-vs-CPU wall-clock speedups are claimed here** (Phase 1 ran alongside sibling parallel workers; per `AGENTS.md`, exclusive-slot Step M2 timing is reserved for Phase 2 only if the census gate warrants it). Every metric below is backed by sanitized telemetry in [results.json](results.json) (zero local filesystem paths).

**Wave-width measurement caveat:** Pass 1 (`batches = 1`) is an **exact** single-wave net count. For Passes 2–20 (`batches = 4` under `--wide-batch`), Step S14's `results.json` records per-pass totals (`batched_nets`, `batches`) rather than individual wave cardinalities, and `route_pass()` (`src/router_negotiate.cpp`) hash-partitions nets into unequal `K = 4` buckets while pinning up to four power nets to wave 0. Consequently, Passes 2–20 figures below are **per-pass mean wave widths (`batched_nets / batches`) and mean-based `C = 2` / `C = 4` estimates**, NOT measured individual-wave maxima (exact individual-wave maxima and per-wave `>= 2,048` counts for Passes 2–20 are unavailable in S14's per-pass telemetry and require per-wave instrumentation if Phase 2 reopens). By contrast, the **Amdahl ceilings** depend solely on exact total `negotiate` phase wall seconds and are unaffected by wave-bucketing skew.

**Update, 2026-12-22.** Lee withdrew the item 19 no-go. The boundary below is a record of 15 December 2026. It does not apply to new work.

**Architectural boundary (Plan Item 19 ban):** Closed plan item 19 ([docs/GPU_SPIKE.md](../../../docs/GPU_SPIKE.md)) permanently killed six fine-grid GPU families on today's corpus (wavefront A*, GAMER sweeps, rasterized clearance, Vulkan ray-query clearance, congestion warm-start, and embedded-geometry oracles). Plan item 83 is strictly limited to **CPU-authoritative, GPU-advisory bulk multi-net conflict-graph Maximum Independent Set (MIS) assignment and fixed-point candidate scoring** (`include/kr/gpu_mis.hpp`, `src/gpu_mis.cpp`).

---

## Executive Verdicts

### 1. Mandatory `>= 2,048` Simultaneous-Candidate Gate (`1×` -> `16×`)

| Question | Answer from Step S14 (`7e99333f`) |
|---|---|
| **Do `>= 2,048` simultaneous nets arise in Pass 1 (`batches = 1`, exact single wave)?** | **YES on `video-8x` (`2,968` nets, `0.38%–0.43%` of router time) and `video-16x` (`5,936` nets, `1.99%–2.51%` of router time).** On `video-1x` (`371`), `video-2x` (`742`), and `video-4x` (`1,484`), Pass 1 stays strictly below `2,048`. |
| **What do Passes 2–20 (`K = 4` hash waves) show from per-pass totals?** | Because S14 aggregates by pass rather than individual wave, exact individual-wave maxima are unavailable (and unequal hash bucketing + up to 4 pinned power nets in wave 0 means at least one bucket exceeds the per-pass mean). At `C = 1` candidate/net, **per-pass mean wave widths (`batched_nets / 4`)** peak at **`690.8–695.5`** (`8×`) and **`1,385.0–1,394.8`** (`16×`), well below `2,048`. |
| **When do all passes (Passes 1–20, 20 passes / 77 waves) and Passes 2–20 only (19 passes / 76 waves) cross `>= 2,048` simultaneous candidates?** | **(a) Exact full-pass totals (`K = 1` single-wave MIS):** **All passes (1–20):** `6/20` (`8× wb_base`), `20/20` (`8× wb_global`), `20/20` (`16×`); **Passes 2–20 only (excluding Pass 1):** `5/19` (`8× wb_base`), `19/19` (`8× wb_global`), `19/19` (`16×`, `3,289–5,579` nets/pass). **(b) Pass-mean estimates at `C = 2` / `C = 4` candidates/net (`K = 4`):** **All passes (77 waves):** `C = 2` puts `21/77` (`16× wb_base`) and `77/77` (`16× wb_global`), `C = 4` puts `21/77` (`8× wb_base`), `77/77` (`8× wb_global`), `77/77` (`16×`); **Passes 2–20 only (76 waves, excluding Pass 1):** `C = 2` puts `0/76` (`8×`), `20/76` (`16× wb_base`), `76/76` (`16× wb_global`); `C = 4` puts `20/76` (`8× wb_base`), `76/76` (`8× wb_global`), `76/76` (`16×`). Exact per-wave counts for Passes 2–20 require per-wave instrumentation. |
| **Does non-wide-batch (`default` / `global_route`) ever approach `2,048`?** | **NO.** Disjoint-window batches average `1.29` (`1×`) to `5.96` (`16×`, max pass mean `7.1` across `30,065` batches) — two to three orders of magnitude below `2,048`. |

### 2. Fixed-Downstream-Work Amdahl Upper Bound vs. Item 83 Kill Criteria (`< 49.5 s` on `1×`, `>= 1.25×` on `8×`/`16×`)

Assuming an **idealized `0.00 s` negotiation oracle** while **holding downstream `endgame`, `second_chance`, and `cleanup` work fixed at their Step S14 values** (i.e., a **fixed-downstream-work bound** — different bulk MIS assignments could change the conflicts and incomplete nets handed to downstream phases, so these bounds isolate negotiation-only acceleration rather than bounding downstream-work changes). These fixed-downstream-work bounds use exact total `negotiate` seconds and are independent of individual-wave skew:

| Board & `--wide-batch` Arm | Router (s) | Negotiate Share | `endgame + 2nd chance` Share | `cleanup` Share | Fixed-Downstream Amdahl Bound (`neg -> 0.00 s`) | Against `>= 1.25×` Bar (Fixed Downstream) | Pass-1 Exact `>= 2,048`? |
|---|---:|---:|---:|---:|---:|---|---|
| `video` (`1×`) `wb_base` | `65.69` | `40.22%` (`26.42 s`) | `37.36%` (`24.54 s`) | `4.84%` (`3.18 s`) | `1.673×` (`39.27 s`) | `< 49.5 s` (in theory) | **NO** (`371` pass-1) |
| `video` (`1×`) `wb_global` | `58.44` | `26.20%` (`15.31 s`) | `47.38%` (`27.69 s`) | `8.53%` (`4.98 s`) | `1.355×` (`43.13 s`) | `< 49.5 s` (in theory) | **NO** (`371` pass-1) |
| `video-8x` `wb_base` | `810.96` | `18.70%` (`151.64 s`) | **`65.90%`** (`534.46 s`) | `13.86%` (`112.39 s`) | **`1.230×`** (`659.32 s`) | **Below `1.25×` (fixed downstream)** | **YES** (`2,968` pass-1; P2+ exact wave counts N/A) |
| `video-8x` `wb_global` | `432.41` | `15.28%` (`66.06 s`) | **`70.20%`** (`303.53 s`) | `10.25%` (`44.31 s`) | **`1.180×`** (`366.35 s`) | **Below `1.25×` (fixed downstream)** | **YES** (`2,968` pass-1; P2+ exact wave counts N/A) |
| `video-16x` `wb_base` | `968.98` | `20.04%` (`194.15 s`) | **`60.84%`** (`589.50 s`) | `16.19%` (`156.92 s`) | **`1.251×`** (`774.83 s`) | **Borderline (`0.00 s` neg only)†** | **YES** (`5,936` pass-1; P2+ exact wave counts N/A) |
| `video-16x` `wb_global` | `685.48` | `12.77%` (`87.54 s`) | **`70.59%`** (`483.85 s`) | `11.61%` (`79.62 s`) | **`1.146×`** (`597.94 s`) | **Below `1.25×` (fixed downstream)** | **YES** (`5,936` pass-1; P2+ exact wave counts N/A) |

† *Under fixed downstream work on `video-16x wb_base`, `1.2506×` requires `0.00 s` total negotiation — even `0.5 s` of residual A* path generation, stamping, PCIe transfer, or CPU verification drops speedup to `1.2498× < 1.25×`. Reaching `>= 1.25×` before `MC9` would therefore require bulk MIS to materially reduce downstream `endgame`/`second_chance`/`cleanup` work rather than merely speeding up negotiation.*

### 3. Phase 2 Go / No-Go Recommendation

- **Recommendation: DEFER PHASE 2 GPU KERNEL BENCHMARKING UNTIL `MC9` (ITEM 81) + `MC10` (ITEM 82) LAND (CONDITIONAL NO-GO FOR NEGOTIATION-ONLY ACCELERATION).**
- **Why:**
  1. On current `main` (`S14` baseline), serial `endgame + second_chance` (`60.84%–70.59%` of router time on `8×–16×`) plus `cleanup` (`10.25%–16.19%`) leaves negotiation at only **`12.77%–20.04%`**. Holding downstream work fixed, negotiation-only speedup cannot clear Item 83's `>= 1.25×` bar on `video-8x` (`1.180×–1.230×`) or `video-16x wb_global` (`1.146×`), and reaches `1.251×` on `video-16x wb_base` only at `0.00 s` negotiation. While a different MIS assignment *could* reduce downstream conflicts handed to `endgame` and `second_chance`, attacking the `60.84%–70.59%` downstream serial tail directly on CPU (`MC9` + `MC10`) is the higher-leverage, lower-risk step first.
  2. Furthermore, on `8×` and `16×`, `--max-scratch-mb 2048` currently throttles CPU negotiation down to `8` and `7` workers despite MC3b tile-paged slabs using only `701–713 MiB`. Lifting that CPU cap alone (`7 -> 16` CPU workers) shrinks the negotiation share further before any GPU dispatch runs.
  3. **Post-MC9 sensitivity check (fixed-downstream model):** If `MC9` (item 81) compresses `endgame + second_chance` by `6×` on `video-16x`, negotiation's share rises to `40.64%` (`1.6846×` ceiling, `wb_base`) or `31.01%` (`1.4495×` ceiling, `wb_global`) — *if* CPU negotiation stays at 7 workers. Uncapping CPU negotiation from `7` to `16` workers under a conservative sub-linear `1.8×` scaling assumption (`neg_16w = neg_7w / 1.8 = 55.56%` of 7-worker negotiation, i.e., ~`79%` parallel efficiency vs. ideal `16/7 = 2.286×` linear scaling to allow for wave-barrier overhead; modeled assumption, not a measured 16-worker S14 run) drops the post-MC9 ceiling to `27.56%` (`1.3804×`, `wb_base`) and `19.98%` (`1.2497×`, `wb_global` — strictly below the `1.25×` bar). Under ideal linear `7/16` (`43.75%`) worker scaling, those ceilings drop further to `23.05%` (`1.2995×`, `wb_base`) and `16.43%` (`1.1967×`, `wb_global`).
  4. **Exact reopening trigger for Phase 2:** Re-measure `video-8x` and `video-16x` after `MC9` + `MC10` land (with per-wave cardinality instrumentation). Open an exclusive-slot Step M2 RX 9070 XT benchmark **only if** bulk candidate scoring + conflict-graph MIS waves either:
     - show measured individual waves of `>= 2,048` simultaneous candidates AND `>= 30%` of post-MC9 end-to-end wall time inside the offloadable bulk scoring/MIS stage (headroom above `1.25×` after PCIe transfer and CPU exact-clearance verification), OR
     - demonstrate on a CPU MIS prototype that bulk MIS materially reduces downstream `endgame`/`second_chance` conflict load enough to clear `>= 1.25×` end-to-end.
     - Otherwise close Plan Item 83 cleanly as **NO-GO**.

---

## 1. Full Step S14 Phase-Share & Pass-Mean Batch-Width Census (`1×`–`16×`)

All 17 Round-1 scale points from `bench/sweeps/2026-12-15_s14-tiled-video-two-level/results.json` (`--threads 32`, `--pin-main-cpu 20`, ordinary pages). Pass-1 (`batches = 1` on `wb_*`) is exact; Passes 2–20 columns report **per-pass mean wave widths** (`batched_nets / batches`) and mean-based `C = 1 / C = 2 / C = 4` wave counts (exact individual-wave maxima for Passes 2–20 are unavailable in S14 per-pass telemetry):

| Board | Arm | Slot | Router (s) | Neg % | `eg+2c` % | Cleanup % | LCR % | Workers | Passes | Waves | Pass-1 Nets | P2–End Max Pass-Mean Nets/Wave | Overall Mean Nets/Wave | Est. Waves in Passes w/ Mean `>= 2,048` (`C=1 / C=2 / C=4`) | Amdahl (`neg=0`) | Post-MC9 `6×` Ceiling |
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

- **Pass 1 (`batches = 1`, exact single wave):** `5,936` nets in one wave (`19.28 s` / `1.99%` on `wb_base`, `17.23 s` / `2.51%` on `wb_global`), leaving `5,540` / `5,579` conflicting nets.
- **Passes 2–20 (`batches = 4`, `K = 4` unequal hash waves; per-pass means shown):**
  - `wb_base`: decays smoothly from `5,540` nets (mean `1,385.0`/wave, `10.92 s`) in Pass 2 down to `3,289` nets (mean `822.2`/wave, `9.38 s`) in Pass 20, ending with `3,316` conflicting nets handed to `endgame`.
  - `wb_global`: decays from `5,579` nets (mean `1,394.8`/wave, `2.98 s`) in Pass 2 down to `4,365` nets (mean `1,091.2`/wave, `4.82 s`) in Pass 20, ending with `4,382` conflicting nets handed to `endgame`.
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
2. **WDDM TDR dispatch chunking (`plan_tdr_chunks`)** enforcing bounded `max_chunk_candidates`, `max_chunk_edges` (flagging `edge_cap_exceeded` and `tdr_guard_satisfied = false` on singleton edge-cap overruns), and `tdr_limit_ms <= 2000` in canonical `(net_id, cand_id)` order.
3. **Deterministic Blelloch / Luby parallel-friendly MIS (`select_conflict_mis`)** with untrusted advisory score sanitization (rejecting `NaN`/`Inf`, preserving sign on negative overflow to `INT64_MIN`, rejecting conflicting/out-of-range GPU MIS proposals), CPU-authoritative canonical `(net_id, cand_id)` tie-breaking, exact conflict & maximality verification (`verify_mis_independent`, `verify_mis_maximal`), and `1t == 16t` bit-identical output.
4. **CPU-authoritative exact-clearance commit gate (`commit_advisory_mis`)** enforcing mandatory `min_width` rule floors, verifying claimed `connections_routed` against physical copper connectivity, checking exact continuous clearance + via-drill-to-copper rules via `verify_routes()` with per-violation-identity tracking (never treating baseline violation count as a reusable allowance), and rolling back any illegal candidate cleanly.
