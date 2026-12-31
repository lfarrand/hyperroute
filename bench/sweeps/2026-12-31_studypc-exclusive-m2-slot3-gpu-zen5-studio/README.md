# Overnight Exclusive StudyPC Slot 3 (Block C, 2026-12-31) — RX 9070 XT GPU & Zen 5 9950X3D2 Silicon Squeeze M1/M2 Timing

Strict Step M1/M2 exclusive PC timing sweep at base commit `42e19c1289a8b89e789c64ddaf40f9186fc13993` (`merge-train-30`) covering plan items `83`, `84`, `212`, `213`, `216`, `217`, `832`, `833`, `870`, and `871`.

## 1. Host & Step M1/M2 Timing Protocol Compliance

- **CPU:** AMD Ryzen 9 9950X3D2 (16 physical cores / 32 logical threads, Zen 5 with full AVX-512F/VL/DQ/BW, symmetric dual-CCD 96 MiB + 96 MiB 3D V-Cache).
- **GPU:** AMD Radeon RX 9070 XT (`gfx1201`, discrete, 16,304 MiB ReBAR host-visible device-local VRAM, Vulkan API `1.4.366`, AMD proprietary driver `2.0.422` / `26.30.02 (LLPC)`, TheRock HIP `amdclang++ --offload-arch=gfx1201`).
- **OS & Tools:** Windows 11 Pro, 128 GB RAM (`134,877,642,752` B reported), KiCad `10.0.9` (`kicad-cli` `10.0.9`, `pcbnew` `10.0.9`).
- **Page mode:** Ordinary pages only (no `--large-pages`).
- **Power & sleep guard:** `High performance` power plan, AC power, `STANDBYIDLE == 0x0`, `HIBERNATEIDLE == 0x0`, Win32 `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held for the full timed window.
- **Exclusive slot & isolation:** All shaders (`placer_density.inc`, `amd_query.inc`, `studio_rt_vulkan.spv`, all `spirv-val` validated), `gfx1201` HIP objects, and probe binaries (`probe_slot3.exe`, `item217_slot3.exe`) were built once before any timed run. Zero compilers (`cl.exe`, `ninja.exe`, `link.exe`, `cmake.exe`, `amdclang++.exe`), routers, or KiCad processes ran during timing (`forbidden_processes == []` before and after). KiCad `10.0.9` DRC checks ran strictly after `env_after.json` was captured.
- **Pre/Post host telemetry (`env_before.json` -> `env_after.json`):**
  - Window: `2026-12-31T02:58:07Z` -> `2026-12-31T03:10:18Z` (`730.4 s`, uptime `156,854.3 s` -> `157,584.7 s`, commit fraction `0.3787` -> `0.3789`).
  - `WmiPrvSE.exe` host CPU: `2.6974%` before -> `3.2057%` after.
  - `MsMpEng.exe` host CPU: `0.0729%` before -> `1.6514%` after.
- **Interleaving & Verdict rule:** Every comparison discarded `>= 1` warm-up per arm and ran `5` interleaved rotating/alternating rounds (`3` rounds for `ecc83-pp` and `coldfire`). Verdicts enforce strict non-overlapping `[min..max]` intervals (`not resolved` whenever ranges touch or overlap).

### Backend & Transparency Notes

1. **Discrete RX 9070 XT HIP selection:** On StudyPC, HIP ordinal 0 is the Ryzen 9 9950X3D2 integrated iGPU (`gfx1036`) and ordinal 1 is the discrete RX 9070 XT (`gfx1201`). Setting `HIP_VISIBLE_DEVICES=1` selected the discrete RX 9070 XT for all HIP workloads. To avoid conflating one-time process `hipInit` (~188 ms) with steady-state per-wave dispatch, HIP arms ran one tiny 16-candidate HIP context warm-up inside each fresh process (`--warm-hip`) before timing the target workload.
2. **Item 216 HIP LBVH (`src/amd_bvh_hip.hip`):** Includes POSIX `<dlfcn.h>` (Linux-only HIPRT loader) and does not compile on Windows. Item 216 GPU clearance therefore ran on live RX 9070 XT **Vulkan `VK_KHR_ray_query`** (`src/amd_bvh_rayquery_vulkan.cpp` and `src/gpu_bvh_solver_amd.cpp`), and Item 216 binary64 Krylov PCG ran on live RX 9070 XT **HIP** (`src/gpu_wave_tables_hip_kernels.hip`).
3. **Item 832 RDNA4 Vulkan (`src/amd_rdna_squeeze_vulkan.cpp`):** Uses Clang/GCC `_Float16` for FP16 WMMA packing, so it was compiled with `amdclang++ -O2 -mf16c -DNDEBUG -fms-runtime-lib=dll` (hardware `vcvtps2ph`) and linked with MSVC `kr_core.lib` without modifying any source file. All four RDNA4 kernels (`wave32`, `bvh8_sweep`, `wmma_gemm`, `rebar_stream`) executed live on RX 9070 XT.
4. **Shared CLI flags (`--gpu-mis`, `--gpu-escape-macros`):** The shared release `hyperroute.exe` was built with `KR_ENABLE_GPU_MIS_HIP=OFF` and `KR_GPU_ESCAPE_MACROS=OFF`. On `ecc83-pp`, CLI flags executed the CPU-authoritative fallback path cleanly (`20/20` routed, `51,955` expansions, `37.38 ms`, `waves_below_threshold = 1`), while live `gfx1201` HIP kernels were timed in `probe_slot3.exe`.

---

## 2. Complete Measured Summary Table

| Block / Item | Workload | Baseline Arm (med ms `[min..max]`, spread) | Candidate Arm (med ms `[min..max]`, spread) | Ratio | Verdict | Backend / Hardware | RSS (MiB) | Repeatability & Parity / DRC |
| --- | --- | --- | --- | ---: | --- | --- | ---: | --- |
| B1 / `83` | MIS `2,560` cands (`14,845` edges) | `cpu_1t`: `1.5163` `[1.3973..1.9814]` (38.5%) | `cpu_16t`: `2.8976` `[2.5031..3.4589]` (33.0%) | `0.52x` | resolved slower | Zen 5 16t | 9.1 | `5/5` SHA, 0 conflicts, 0 score diff |
| B1 / `83` | MIS `2,560` cands (`14,845` edges) | `cpu_1t`: `1.5163` `[1.3973..1.9814]` (38.5%) | `gpu_hip`: `7.5571` `[6.7019..8.1319]` (18.9%) | `0.20x` | resolved slower | RX 9070 XT HIP (14 chunks) | 44.3 | `5/5` exact cross-arm SHA, 0 conflicts |
| B1 / `83` | MIS `4,096` cands (`23,869` edges) | `cpu_1t`: `2.2652` `[2.2026..4.3102]` (93.0%) | `cpu_16t`: `4.0722` `[3.5696..4.8557]` (31.6%) | `0.56x` | not resolved | Zen 5 16t | 9.6 | `5/5` SHA, 0 conflicts, 0 score diff |
| B1 / `83` | MIS `4,096` cands (`23,869` edges) | `cpu_1t`: `2.2652` `[2.2026..4.3102]` (93.0%) | `gpu_hip`: `9.5892` `[8.9679..11.9727]` (31.3%) | `0.24x` | resolved slower | RX 9070 XT HIP (12 chunks) | 44.9 | `5/5` exact cross-arm SHA, 0 conflicts |
| B1 / `84` | BGA escape batch (`576` balls, `92,736` cands) | `cpu_1t`: `2.2625` `[2.1961..2.4559]` (11.5%) | `cpu_16t`: `2.1664` `[2.0307..2.4082]` (17.4%) | `1.04x` | not resolved | Zen 5 16t | 99.4 | `5/5` SHA, 576/576 escaped, 0 verify viol |
| B1 / `84` | BGA escape batch (`576` balls, `92,736` cands) | `cpu_1t`: `2.2625` `[2.1961..2.4559]` (11.5%) | `gpu_hip`: `6.1852` `[5.7885..6.8797]` (17.6%) | `0.37x` | resolved slower | RX 9070 XT HIP (2 chunks) | 135.4 | `5/5` exact cross-arm SHA, 0 score diff |
| B1 / `84` | Layer assign `320k` cands (`11.29` MiB SoA) | `cpu_1t`: `4.8683` `[4.4016..4.9355]` (11.0%) | `cpu_16t`: `4.3551` `[3.8564..4.6593]` (18.4%) | `1.12x` | not resolved | Zen 5 16t | 35.7 | `5/5` SHA, 0/320,000 score diff |
| B1 / `84` | Layer assign `320k` cands (`11.29` MiB SoA) | `cpu_1t`: `4.8683` `[4.4016..4.9355]` (11.0%) | `gpu_hip`: `4.6369` `[4.1747..5.3116]` (24.5%) | `1.05x` | not resolved | RX 9070 XT HIP (5 chunks) | 70.8 | `5/5` exact cross-arm SHA, 0/320,000 diff |
| B2 / `212` | Exact-int raster `256x256x2` (`131k` cells) | `cpu`: `23.0594` `[21.2991..23.1593]` (8.1%) | `gpu_hip`: `4.8880` `[4.7209..5.1442]` (8.7%) | **`4.72x`** | **resolved faster** | RX 9070 XT HIP | 49.4 | `5/5` exact SHA, 0 Class A diff (all 4 fields) |
| B2 / `212` | Exact-int raster `512x512x4` (`1.05M` cells) | `cpu`: `161.9437` `[157.7539..176.4598]` (11.6%) | `gpu_hip`: `17.4205` `[17.2221..17.9666]` (4.3%) | **`9.30x`** | **resolved faster** | RX 9070 XT HIP | 91.5 | `5/5` exact SHA, 0 Class A diff (all 4 fields) |
| B2 / `213` | Zero-copy wave ring `128x128x4` (`65k` cells) | `cpu`: `105.5216` `[102.4930..109.0611]` (6.2%) | `gpu_hip`: `42.1618` `[38.7194..66.0825]` (64.9%) | **`2.50x`** | **resolved faster** | RX 9070 XT HIP (VRAM res.) | 111.2 | `5/5` exact SHA, 0 Class A/dist diff, 0 full copies |
| B2 / `213` | Zero-copy wave ring `256x256x4` (`262k` cells) | `cpu`: `740.0669` `[734.8468..747.3014]` (1.7%) | `gpu_hip`: `43.6759` `[40.6761..45.3929]` (10.8%) | **`16.94x`** | **resolved faster** | RX 9070 XT HIP (VRAM res.) | 113.5 | `5/5` exact SHA, 0 Class A/dist diff, 0 full copies |
| B2 / `213` | Wave Dijkstra table `192x128x4` (`98k` cells) | `cpu`: `10.9513` `[9.4792..12.9019]` (31.3%) | `gpu_hip`: `31.8521` `[29.3785..53.4851]` (75.7%) | `0.34x` | resolved slower | RX 9070 XT HIP | 54.3 | `5/5` exact SHA, 0 Class A / 0 Class C diff |
| B2 / `216` | BVH RayQuery `4k x 4k` (`3,317` hits) | `cpu`: `92.8662` `[79.8517..96.8446]` (18.3%) | `gpu_vulkan`: `199.8108` `[194.6634..202.1121]` (3.7%) | `0.46x` | resolved slower | RX 9070 XT Vulkan RQ | 70.5 | `5/5` exact SHA, 0 Class B misses |
| B2 / `216` | BVH RayQuery `16k x 8k` (`26,530` hits) | `cpu`: `781.4337` `[686.7611..805.4147]` (15.2%) | `gpu_vulkan`: `589.5055` `[582.5730..626.0133]` (7.4%) | **`1.33x`** | **resolved faster** | RX 9070 XT Vulkan RQ | 88.0 | `5/5` exact SHA, 0 Class B misses |
| B2 / `216` | Exact capsule clearance `16k x 4k` (`2,956` viol) | `cpu`: `6807.1057` `[6641.7333..6954.2228]` (4.6%) | `gpu_vulkan`: `378.0850` `[365.7652..386.3262]` (5.4%) | **`18.00x`** | **resolved faster** | RX 9070 XT Vulkan RQ | 76.8 | `5/5` exact SHA, 0 Class B misses |
| B2 / `216` | Binary64 SPD PCG `16k` rows (`81k` nnz) | `cpu`: `17.7584` `[17.2558..21.9281]` (26.3%) | `gpu_hip`: `136.1338` `[130.1397..161.5603]` (23.1%) | `0.13x` | resolved slower | RX 9070 XT HIP PCG | 46.9 | `5/5` GPU SHA, 216 iters, max diff `3.84e-13` |
| B2 / `216` | Binary64 SPD PCG `65k` rows (`327k` nnz) | `cpu`: `125.1897` `[118.7813..132.9311]` (11.3%) | `gpu_hip`: `191.2961` `[179.8207..197.2634]` (9.1%) | `0.65x` | resolved slower | RX 9070 XT HIP PCG | 51.6 | `5/5` GPU SHA, 304 iters, max diff `3.27e-13` |
| B3 / `217` | Multi-start placer `reuse-target` (8 starts vs 1) | `cpu`: `53.2608` `[51.2606..54.2096]` (5.5%) | `gpu_vulkan`: `568.4158` `[509.4557..579.2224]` (12.3%) | `0.09x` | resolved slower | RX 9070 XT Vulkan | — | `5/5` PCB SHA, 8/8 legal, 3/3 routed, **0 KiCad DRC** |
| B3 / `217` | Multi-start placer `dense` (8 starts vs 1) | `cpu`: `70.0596` `[61.5297..71.8897]` (14.8%) | `gpu_vulkan`: `602.0445` `[530.8110..628.3072]` (16.2%) | `0.12x` | resolved slower | RX 9070 XT Vulkan | — | `5/5` PCB SHA, 8/8 legal, 10/10 routed, **0 KiCad DRC** |
| B3 / `217` | Multi-start placer `ecc83-pp` (8 starts vs 1) | `cpu`: `310.5697` `[309.9608..312.1437]` (0.7%) | `gpu_vulkan`: `1899.5724` `[1822.3633..1903.5413]` (4.3%) | `0.16x` | resolved slower | RX 9070 XT Vulkan | — | `3/3` PCB SHA, 8/8 legal, 20/20 (0 vs 1 via), **0 KiCad DRC** |
| B4 / `833` | Exact copper SIMD (`500k` queries) | `scalar`: `33.0327` `[30.7749..66.1269]` (107.0%) | `avx2`: `12.9334` `[8.7770..15.5460]` (52.3%) | **`2.55x`** | **resolved faster** | Zen 5 AVX2 | 62.3 | `5/5` exact cross-arm SHA (300 conflicts) |
| B4 / `833` | Exact copper SIMD (`500k` queries) | `scalar`: `33.0327` `[30.7749..66.1269]` (107.0%) | `avx512`: `12.0051` `[11.2940..13.6466]` (19.6%) | **`2.75x`** | **resolved faster** | Zen 5 AVX-512 | 62.3 | `5/5` exact cross-arm SHA (`avx2` vs `avx512` `1.08x` not resolved) |
| B4 / `833` | Zen 5 A* 8-neighbor eval (`2M` calls) | `scalar`: `14.5661` `[12.5067..15.6003]` (21.2%) | `avx512`: `12.6528` `[7.9272..14.6599]` (53.2%) | `1.15x` | not resolved | Zen 5 AVX-512 | 8.2 | `5/5` exact cross-arm SHA |
| B4 / `833` | Zen 5 SpatialIndex 16-box compact (`2M` calls) | `scalar`: `165.7163` `[160.8048..166.5160]` (3.5%) | `avx512`: `16.8375` `[15.8282..18.2028]` (14.1%) | **`9.84x`** | **resolved faster** | Zen 5 AVX-512 | 9.2 | `5/5` exact cross-arm SHA (`1,763,662` hits) |
| B4 / `833` | Zen 5 FDTD Yee 8-double curl (`4M` calls) | `scalar`: `19.8803` `[18.2053..21.2509]` (15.3%) | `avx512`: `14.3291` `[10.1650..15.1139]` (34.5%) | **`1.39x`** | **resolved faster** | Zen 5 AVX-512 | 9.3 | `5/5` exact cross-arm SHA |
| B4 / `833` | `coldfire` Dual-CCD affinity (3 rounds) | `unpinned`: `38697.8` `[38012.7..39022.0]` (2.6%) | `ccd0_pinned`: `39178.9` `[38517.4..39251.5]` (1.9%) | `0.99x` | not resolved | 9950X3D2 CCD0 96 MiB | — | `6/6` byte-identical `.ses` body, `534/534` routed, `251,654,514` exp |
| B4 / `832` | RDNA4 Wave32 DPP/ballot (`1M` cells) | `cpu`: `7.9464` `[6.8416..9.9685]` (39.4%) | `gpu`: `6.5934` `[5.9932..12.0272]` (91.5%) | `1.21x` | not resolved | RX 9070 XT HIP Wave32 | 75.2 | `5/5` exact cross-arm SHA (`259,937` edges) |
| B4 / `832` | RDNA4 BVH8 sweep (`8,192` discs x 4 rounds) | `cpu`: `241.2659` `[231.0202..248.9290]` (7.4%) | `gpu_refit`: `228.7572` `[212.7243..232.3808]` (8.6%) | `1.05x` | not resolved | RX 9070 XT Vulkan BVH8 | 123.6 | `5/5` exact cross-arm SHA (3 refit rounds, `1,258` pairs) |
| B4 / `832` | RDNA4 WMMA GEMM (`1024x1024x1024`) | `cpu_fp64`: `677.6512` `[535.3114..688.5938]` (22.6%) | `gpu_wmma`: `425.8727` `[422.2640..443.5720]` (5.0%) | **`1.59x`** | **resolved faster** | RX 9070 XT Vulkan WMMA (22 modes) | 122.5 | `5/5` exact cross-arm SHA, `0.0` max abs err |
| B4 / `832` | RDNA4 ReBAR stream (`128` MiB, 17 chunks) | `cpu`: `12.4124` `[11.8820..13.9124]` (16.4%) | `gpu_rebar`: `549.4470` `[518.9061..550.4010]` (5.7%) | `0.02x` | resolved slower | RX 9070 XT Vulkan (16 GiB ReBAR, SDMA overlap) | 364.3 | `5/5` exact cross-arm SHA, `0` diff, max submit `0.349 ms` |
| B5 / `871` | Studio PBR surface baker (`ecc83-pp`, `20 um/px`) | `cpu_baker`: `427.7686` `[401.8727..441.9088]` (9.4%) | — | — | **meets `<= 25 um` gate** | Zen 5 CPU (`2604x2318`, 46.1 MiB) | 102.8 | `5/5` exact SHA, `10,376` triangles |
| B5 / `870` | Studio Path Tracer `512x350` @ `64 spp` | `cpu_32t`: `2432.1588` `[2427.0019..2528.6567]` (4.2%) | `gpu_vulkan`: `329.4612` `[323.7409..335.6856]` (3.6%) | **`7.38x`** | **resolved faster** | RX 9070 XT Vulkan RQ | 178.6 | `5/5` GPU SHA, 0 non-finite, mean luma `0.2228` vs `0.2226` |
| B5 / `870` | Studio Path Tracer `1024x700` @ `64 spp` | `cpu_32t`: `9674.5069` `[9554.3209..9979.2881]` (4.4%) | `gpu_vulkan`: `813.1705` `[806.5496..843.4195]` (4.5%) | **`11.90x`** | **resolved faster** | RX 9070 XT Vulkan RQ | 222.1 | `5/5` GPU SHA, 0 non-finite, mean luma `0.2228` vs `0.2226` |
| B5 / `870` | **Studio Path Tracer `2048x1400` @ `256 spp` Gate** | `cpu_32t` (`16 spp`): `9662.3167` `[9495.6853..10003.0613]` (5.3%) | `gpu_vulkan` (`256 spp`): **`2884.0820`** `[2819.3041..2906.4220]` (3.0%) | **`3.35x`** (`~53.6x`/spp) | **resolved faster; PASSES `<= 3.0 s` GATE (5/5 runs)** | RX 9070 XT Vulkan RQ | 400.0 | `5/5` GPU SHA, 0 non-finite, parity `256x175@32spp` RMSE `0.001331` |

---

## 3. Key Architectural Findings

- **Studio Path Tracer `<= 3.0 s` Desktop GPU Gate (`870` / `871`) — PASSED:** On `ecc83-pp` (`20 um/texel` bake meeting the `<= 25 um/texel` gate in `427.8 ms`, `10,376` triangles), the live RX 9070 XT `VK_KHR_ray_query` path tracer rendered `2048x1400` at full `256 spp` (4 bounces) in **`2.884 s` median (`[2.819..2.906] s`, 3.02% spread)** with `5/5` identical pixel SHA-256 and `0.001331` RMSE against the 32-thread Zen 5 CPU reference (`~53.6x` per-sample throughput speedup).
- **Large-Scale GPU Compute Crossover (`212`, `213`, `216`, `832`):**
  - Exact-int raster (`212`) scales from `4.72x` faster at `256x256x2` (`131k` cells) to **`9.30x` faster** at `512x512x4` (`1.05M` cells) with `0` Class A diffs across copper, zones, island labels, and squared EDT.
  - Zero-copy VRAM-resident wave ring (`213`) scales from `2.50x` at `128x128x4` to **`16.94x` faster** at `256x256x4` (`43.7 ms` vs `740.1 ms`), confirming `vram_resident = true`, `full_table_copies = 0`, and `0` Class A / distance mismatches.
  - Hardware ray-query exact capsule clearance (`216`) hits **`18.00x` faster** at `16k x 4k` (`378.1 ms` vs `6,807.1 ms`) with `0` Class B missed violations; segment-box `amd_bvh::vulkan` crosses over from `0.46x` at `4k x 4k` to **`1.33x` faster** at `16k x 8k` once Vulkan setup amortizes.
  - RDNA4 WMMA (`832`) exposes 22 cooperative-matrix modes on RX 9070 XT and achieves **`1.59x` faster** on `1024x1024x1024` with `0.0` max error on exact dyadic inputs; ReBAR stream confirms all `16,304 MiB` host-visible device-local VRAM, dedicated SDMA transfer queue, and GPU timestamp overlap (`max_submit_ms = 0.349 ms`), while single-call Vulkan instance/pipeline teardown (`~520 ms`) dominates a one-shot `128 MiB` add kernel (`0.02x` vs CPU RAM add).
- **Sub-10 ms Batch Kernels (`83`, `84`, `213` Dijkstra, `216` PCG, `217` small boards):**
  - At `2,560–4,096` MIS candidates (`83`) and `92k–320k` BGA/layer scores (`84`), the Zen 5 9950X3D2 finishes in `1.5–4.9 ms`, so per-chunk HIP H2D/D2H (`4.6–9.6 ms`) is slower or unresolved (`320k` layer assign is `4.64 ms` GPU vs `4.87 ms` CPU 1t, `not resolved`). Larger carrier batches (`>= 1M+` candidates or persistent device-resident queues across waves) are needed for HIP offload to beat Zen 5.
  - For Item `217`, the RX 9070 XT Vulkan placer evaluates **8 grid starts** (each legalized and routed on CPU) versus 1 start for default CPU, so total wall time is `6.1x–10.7x` longer on these small boards (`reuse-target`, `dense`, `ecc83-pp`), while saving 1 via on `ecc83-pp` (`0` vs `1` via, `100,801` vs `224,752` expansions), passing `8/8` legality checks on every run, and passing post-timing KiCad `10.0.9` DRC with **0 errors and 0 unconnected items** on all 6 outputs.
- **Zen 5 9950X3D2 AVX-512 & Symmetric Dual-CCD 3D V-Cache (`833`):**
  - `kr::zen5::compact` (16-box SpatialIndex AABB filter) achieves **`9.84x` resolved faster** (`16.84 ms` vs `165.72 ms`), `exact_copper_simd` achieves **`2.75x` resolved faster** over scalar (`12.01 ms` vs `33.03 ms`; `avx2` vs `avx512` `1.08x` is `not resolved`), and `kr::zen5::yee` achieves **`1.39x` resolved faster** (`14.33 ms` vs `19.88 ms`), all with `5/5` bit-identical cross-ISA SHA-256.
  - `kr::zen5::probe_l3()` confirms the Ryzen 9 9950X3D2 has **symmetric dual-CCD 3D V-Cache (`96 MiB` on CCD0 + `96 MiB` on CCD1)**. Pinning `coldfire` to CCD0 (`39.18 s` `[38.52..39.25] s`) vs unpinned (`38.70 s` `[38.01..39.02] s`) is **`not resolved` (`0.99x`)** with `6/6` byte-identical `.ses` routed bodies (`534/534` connections, `251,654,514` expansions).

## 4. Files in This Sweep

- `env_before.json` / `env_after.json` — Pre- and post-timing StudyPC M1/M2 environment snapshots.
- `items_83_84.json` — Block 1 (MIS conflict-graph + dense BGA escape / 320k layer assignment + CLI flag audit).
- `items_212_213_216.json` — Block 2 (exact-int raster, zero-copy wave ring, wave Dijkstra, Vulkan RayQuery BVH & clearance, binary64 HIP PCG).
- `item217_rx9070xt_placer.json` — Block 3 (RX 9070 XT Vulkan 8-start placer vs CPU + post-timing KiCad `10.0.9` DRC).
- `items_832_833_zen5_rdna4.json` — Block 4 (Zen 5 AVX-512 kernels, `coldfire` dual-CCD affinity, RDNA4 Wave32 / BVH8 / WMMA / ReBAR stream).
- `items_870_871_studio_rt.json` — Block 5 (Studio PBR surface baker + RX 9070 XT `VK_KHR_ray_query` path tracer `<= 3.0 s` gate).
