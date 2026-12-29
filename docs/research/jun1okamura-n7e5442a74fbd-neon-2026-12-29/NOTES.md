# Primary-source verification and gap analysis: jun1okamura SPICE acceleration note

**Date:** 29 December 2026.
**HyperRoute base commit:** `f97da370b99809a00c98aebed443b511c3269d28` (634 plan items, Phases A to BX).
**Target article:** `https://note.com/jun1okamura/n/n7e5442a74fbd` (*Apple Accelerate.framework による SPICE 高速化*, author `jun1okamura`, published `2026-12-29T15:49:59+09:00`).
**Parallel CLI run:** processor `ultra`, run ID `trun_a9856c0370424028afb79a6a535997ba` ([prompt](PROMPT.txt), verbatim [report](REPORT.md)).

**Decision.** Add **five** clean-room open items in **Phase BY (Wave 23, items 635 to 639)**:
1. **Item 635:** deterministic matrix-dimension and symbolic fill-ratio dispatch gates for optional supernodal sparse LU, plus per-phase SPICE execution profiling.
2. **Item 636:** optional process-isolated external Sandia Xyce SPICE reference engine alongside `ngspice`.
3. **Item 637:** path-bounded cumulative DC resistance tracking and bounded-degree first-order TICER RC mesh reduction for opt-in PEX reduction.
4. **Item 638:** arena-allocated SPICE netlist loading, zero-atomic deterministic gather-by-destination sparse stamping, and zero-reparse in-memory sweeps.
5. **Item 639:** multi-regime SPICE and power delivery network (PDN) verification suite spanning small schematics, high-fill RC-PEX, large irregular PDN meshes, and ultra-sparse active topologies.

Items 1 to 634 keep their numbers, scope, and status. No upstream code, benchmark file, or model card enters this repository.

## 1. Evidence separation and verification scope

This review separates four evidence tiers so claims do not mix with verified facts.

### 1.1 Directly verified primary-source facts

We directly read the article JSON body via the public `note.com` v3 endpoint, inspected all four embedded benchmark PNG charts at full resolution, checked GitHub repository metadata and `LICENSE` files, and inspected read-only clones of four linked repositories outside the worktree. We also read HyperRoute's existing C++ sources (`src/sparse_lu.cpp`, `src/sparse_lu_accelerate.cpp`, `src/spice_sim.cpp`, `src/pex_extract.cpp`, `src/schematic_sweeps.cpp`, `src/sparse_sweep_diag.cpp`) and all 634 plan items in `docs/PLAN.md`.

| Source | Verified revision / date | Verified license | Direct observations |
|---|---|---|---|
| `https://note.com/jun1okamura/n/n7e5442a74fbd` | Published `2026-12-29T15:49:59+09:00` | Public web article | Japanese technical report linking `TR-1um`, `ngspice-cuda`, `ngspice-accel`, `Xyce-accel`, `Xyce`, `OpenYield`, and Apple Accelerate. Embeds four chart images (`1798503562`, `1798517055`, `1798518189`, `1798518219`). |
| `https://github.com/jun1okamura/Xyce-accel` | `a86c763a9d042ff926b13dbcdad7eb3666dea47f` (`17` commits, tags `v0.1.0` to `v0.2.1`, pushed `2026-12-29T07:24:29Z`) | `GPL-3.0-or-later` (`LICENSE`) | Adds `Amesos2::Accelerate` to Trilinos `16.1.0` and Xyce `7.10.0`. Adds direct compressed sparse column (CSC) gather map (`csc_to_csr_`), stale-LU right-preconditioned GMRES (`L2-K`), `XYCE_ACCEL_MIN_FILL=6.0` (`fefe4d2`), `XYCE_ACCEL_MIN_N=1000` (`5fbd78b`), Amesos KLU `Refactorize=true` fallback and OpenMP `BSIM4` `Master::updateState` (`10c2caa`). Commits `5fbd78b` and `a86c763` were pushed after the article publication timestamp. |
| `https://github.com/jun1okamura/ngspice-accel` | `e0d76f73d5feee31775d9bd6ba7744e0f502a9d5` (`12` commits; `6` new commits after `v0.1.0` `fc6ab5bc` audited on 2026-12-28) | `BSD-3-Clause` (`LICENSE`, for repository patches/scripts only; upstream ngspice and KLU keep separate terms) | Adds `NGSPICE_ACCEL_MIN_FILL=6.0` (`8685516`), BeGAN PDN and OpenYield 6T SRAM reports (`5810b34`, `b16f0b4`), thread sweep and `bypass=1` / `L2-K` rejection (`7c37df1`), zero-atomic destination-sorted gather cache for `BSIM4LoadRhsMat` (`5ad2cc9`, `NGSPICE_B4_PAR_STAMP=1`), and optimization summary (`e0d76f7`). Contains standalone `bench/rcr_reduce.py` plus inherited in-memory `KLUcooArena` and setup-time RCR pass in `patches/ngspice-47-cuda-cudss.patch`. |
| `https://github.com/ShenShan123/OpenYield` | `05f34cdb6840a72201be6339323ebac77c876b2d` (`50` commits inspected) | `Apache-2.0` (`LICENSE`) | Transistor-level 6T and 10T SRAM netlist generator, distributed RC wiring, per-device local `vth0`/`u0`/`voff` variation, Xyce runner, and sizing optimizers. Cites ICCD 2025 paper (DOI `10.1109/ICCD65941.2025.00030`). |
| `https://github.com/OpenSUSI/TR-1um` | `79d27a16af76cb7105583babac93e848db430d0b` (`261` commits) | `Apache-2.0` (`LICENSE`) | Open-source 1 µm CMOS process design kit (PDK) with KLayout DRC/LVS, Xschem symbols, and ngspice models for OpenSUSI-MPW IC shuttles. Context only; not a PCB tool. |
| `https://github.com/Xyce/Xyce` | Metadata verified (`pushed 2026-12-07T20:36:15Z`) | `GPL-3.0` (`spdx_id: GPL-3.0`) | Sandia National Laboratories parallel SPICE-compatible circuit simulator supporting DC, AC, transient, noise, harmonic balance, and sensitivity analyses. |
| `https://github.com/UMN-EDA/BeGAN-benchmarks` | Metadata verified (`pushed 2023-06-23T05:31:09Z`) | `BSD-3-Clause` (`spdx_id: BSD-3-Clause`) | OpenROAD / OpeNPDN real-circuit DC IR-drop PDN benchmarks (`9.7k` to `280k` nodes) used in Step 5 of both `ngspice-accel` and `Xyce-accel`. |

### 1.2 Direct code audit findings in the linked repositories

1. **Non-deterministic wall-clock gating in `Xyce-accel`:** In `Xyce-accel/src/accelerate_amesos2_ctx.hpp`, `est_ratio()` computes `t_refac_ms_ / t_solve_ms_` from `CLOCK_MONOTONIC` wall-clock timestamps and uses that ratio in `gmres_mmax()` (`>= 5.5` and `>= 7.0`) to decide whether to skip `SparseRefactor` and run stale-LU right-preconditioned GMRES (`L2-K`). Elapsed-time dispatch can select different numerical algorithms on repeated runs and violates HyperRoute's strict determinism rule.
2. **Complex transpose vs conjugate-transpose collapse in `Xyce-accel`:** In `Xyce-accel/src/amesos2/Amesos2_Accelerate_def.hpp`, `setParameters_impl()` registers `"Trans"` with three distinct integer modes (`NOTRANS=0`, `TRANS=1`, `CONJ=2`), but `solve_impl()` collapses both nonzero values into `const bool use_t = (transFlag_ != 0)`. This loses the distinction between ordinary transpose `A^T` and conjugate transpose `A^H` on complex nonsymmetric matrices. HyperRoute's item 572 and item 573 tests explicitly distinguish `A^T` from `A^H`.
3. **Deterministic symbolic fill-ratio and dimension gates:** Both `ngspice-accel` (`8685516`) and `Xyce-accel` (`fefe4d2`, `5fbd78b`) compute `fill_est = sym.factorSize_Double / sizeof(double) / nnz` directly from symbolic analysis (no wall clock) and route matrices with `N < min_n` (`1,000` in Xyce-accel, `3,000` in ngspice-accel) or `fill_est < 6.0` back to scalar sparse KLU. This gate is structural and deterministic.
4. **Verified defect in HyperRoute's existing opt-in PEX RC reduction (`src/pex_extract.cpp`):** Inspection of `src/pex_extract.cpp` lines 2417 to 2514 confirmed two concrete gaps compared to `bench/rcr_reduce.py` and Sheehan's TICER method:
   - Pass A (`reduce_r_ohm`) shorts any uncoupled branch with `br.r_ohm < options.reduce_r_ohm` without tracking cumulative shorted resistance per merged super-node (`r_path_max`). A series chain of small segments can collapse to `0 Ω`, distorting DC IR drop.
   - Pass B (`reduce_tau_ps`) skips all internal nodes with degree greater than `2` (`inc.size() > 2`). Internal PCB pour and mesh nodes commonly have degree `3` or `4`, so Pass B leaves 2D/3D RC meshes unreduced.
5. **Verified bottlenecks in HyperRoute's existing SPICE loader and sweeps (`src/spice_sim.cpp`, `src/schematic_sweeps.cpp`):**
   - `cards()` in `src/spice_sim.cpp` parses netlists line by line with `std::istringstream` and `std::map<std::string, std::size_t>`, and `SparseCircuit::solve()` re-accumulates triplets into a map on every `restamp`.
   - `src/schematic_sweeps.cpp` re-parses the full circuit text for each sweep value instead of reusing a parsed arena representation and symbolic CSC pattern.
6. **Cache-key pitfall in gather-by-destination stamping (`ngspice-accel` `5ad2cc9`):** Keying a pre-compiled matrix/RHS gather cache on transient `CKTrhs` buffer pointers forces a full sort rebuild on every Newton iteration because the simulator swaps RHS pointers. Keying only on topology/matrix structure and reading the active RHS pointer dynamically avoids rebuilds while preserving deterministic summation order with zero atomics.

### 1.3 Author claims (not independently reproduced here)

All timing and waveform-difference figures below are **author-reported** on an Apple M5 Max (`18`-core, `64 GB`, macOS `27.2.1`, SDK `26.2`). None establishes a HyperRoute speedup.

- **Chart 1 (`img1`, ngspice-accel vs single-threaded Homebrew ngspice-47 KLU):**
  - `medium .tran` (`N=14.1k`): `59.21 s` -> `3.84 s` conservative (`15.4×`) / `3.67 s` moderate (`16.1×`).
  - `large .tran` (`N=35.6k`): `524.2 s` -> `9.35 s` (`56.1×`) / `8.86 s` (`59.2×`).
  - `ASAP7 small` (`N=6.7k`): `30.49 s` -> `1.84 s` (`16.5×`) / `1.37 s` (`22.3×`).
  - `ASAP7 medium` (`N=14.2k`): `107.5 s` -> `3.17 s` (`33.9×`) / `2.37 s` (`45.3×`).
  - `ASAP7 large` (`N=35.9k`): `2,242 s` -> `9.53 s` (`235.2×`) / `7.80 s` (`287.4×`).
  - `ASAP7 xlarge` (`N=60.4k`, KLU fill-in `26.47M`): `5,456 s` -> `18.78 s` (`290.5×`) / `15.26 s` (`357.4×`).
- **Chart 2 (`img2`, Xyce 7.10.0 `Amesos2::Accelerate` v3 CSC + auto `L2-K` vs Xyce stock KLU):**
  - `BSIM4 medium` (`N=14.1k`): `53.72 s` -> `6.44 s` (`8.3×` total, `16.3×` LU).
  - `BSIM4 large` (`N=35.6k`): `403.48 s` -> `10.43 s` (`38.7×` total, `75.4×` LU).
  - `BSIM4 xlarge` (`N=60.1k`): `1,003.37 s` -> `15.96 s` (`62.9×` total, `105.3×` LU).
  - `ASAP7 small` (`N=6.7k`): `28.76 s` -> `5.82 s` (`4.9×` total, `7.9×` LU).
  - `ASAP7 medium` (`N=14.2k`): `77.87 s` -> `7.06 s` (`11.0×` total, `19.9×` LU).
  - `ASAP7 large` (`N=35.9k`): `833.34 s` -> `16.43 s` (`50.7×` total, `90.1×` LU).
  - `ASAP7 xlarge` (`N=60.4k`, native BSIM-CMG `LEVEL=107`, no RCR): `1,851.97 s` -> `30.69 s` (`60.4×` total, `102.5×` LU).
- **Charts 3 and 4 (`img3`, `img4`, OpenYield 6T SRAM and BeGAN PDN):**
  - `OpenYield 16×16` (`N=17.9k`, `fill_est=2.81×–2.84×`): forced pre-gate Accelerate **regressed** on both simulators (`17.41 s` vs `13.75 s` in ngspice; `43.49 s` vs `33.77 s` in Xyce). With `MIN_FILL=6.0` fallback to KLU plus OpenMP, ngspice reached `10.44 s` (`6.87 s` after post-article gather-by-destination stamp `5ad2cc9`) and Xyce reached `33.29 s` (`21.19 s` after `10c2caa`).
  - `OpenYield 32×32` (`N=49.5k`, `fill_est=2.85×`, `99.4%` in one irreducible BTF block): pre-gate Accelerate (`42.68 s` ngspice, `91.27 s` Xyce) lost to stock KLU (`40.15 s` ngspice, `91.21 s` Xyce). Post-gate plus OpenMP/stamping reached `25.33 s` in ngspice (`5ad2cc9`) and `62.67 s` in Xyce (`10c2caa`).
  - `BeGAN sky130_jpeg_irreg` (`N=280.4k`, `lu=5.45M`, `.op`): single factorization improved `91.1 ms` (ng KLU) -> `31.7 ms` (ng ACC) -> `15.0 ms` (Xyce ACC), but end-to-end wall time was `92%–97%` netlist parsing (`9.29 s` Xyce KLU vs `9.48 s` Xyce ACC; `15.96 s` ng KLU vs `18.05 s` ng ACC).
- **Rejected experiments reported by the author:**
  - `option bypass=1` slowed `OpenYield 32×32` by `+6.7%` (`29.46 -> 31.44 s`, Newton iterations `5,194 -> 5,543`) and degraded `CMOS medium` accuracy to `3.25e-4 V` RMS.
  - Forced `L2-K` GMRES on `OpenYield 16×16` reached `87.5%` linear hit rate but inflated Newton iterations `3×` (`5,127 -> 15,346`) and slowed wall time `8.57 -> 33.02 s`.
  - Disabling `Amesos_Klu` `rcond` check (`0.0`) failed with `rc=1`; `KLU2` fallback ran slower (`122.9 s`) and used `2.3×` more RAM than Amesos1 `KLU`.
- **Author's closing thesis:** Open-source EDA plus AI allows designers to customize a simulator for one circuit ("tailor-made EDA"). This is the author's opinion, not proof that AI-generated solver patches preserve numerical safety or determinism.

### 1.4 Third-party reports and unverified or inaccessible details

- **Third-party reports:** Parallel CLI `ultra` report [REPORT.md](REPORT.md) (`trun_a9856c0370424028afb79a6a535997ba`), OpenYield ICCD 2025 paper (`arXiv:2508.04106`, DOI `10.1109/ICCD65941.2025.00030`), and Sandia Xyce 7.9 User's Guide (`https://xyce.sandia.gov/`).
- **Not verified or not executed here:**
  - We did not build or run `ngspice-accel`, `Xyce-accel`, `Xyce`, `OpenYield`, or `BeGAN` on macOS, Windows, or Linux.
  - We did not reproduce any M5 Max timing, memory, or waveform RMS number.
  - External OpenYield and BeGAN dataset commit hashes and full statistical run spreads are not pinned in the article.
  - No formal multiport passivity proof or uniform transient error bound exists for the inherited `ngspice-accel` RCR patch.
  - No isolated large-netlist speedup measurement for `Arena CKTsetup` on macOS was found.
  - The exact fraction of inactive SRAM cells in the article's OpenYield runs was not quantified in the cited logs.

## 2. Licenses and clean-room boundaries

| Upstream project | License | Clean-room boundary for HyperRoute (`AGPL-3.0-or-later`) |
|---|---|---|
| `Xyce/Xyce` and `jun1okamura/Xyce-accel` | `GPL-3.0` / `GPL-3.0-or-later` | Copy zero code, headers, or patches. Invoke an already-installed `Xyce` binary only as an optional, user-selected, file-isolated external subprocess (`--spice-engine xyce`), identical to HyperRoute's existing `ngspice` and `openEMS` boundaries. |
| `jun1okamura/ngspice-accel` | `BSD-3-Clause` (fork files only; ngspice/KLU carry separate modified BSD, LGPL, and MPL terms) | Copy zero code, scripts, or benchmark files. Re-derive all algorithms (fill-ratio gating, path-bounded TICER reduction, arena parsing, gather-by-destination stamping) independently in HyperRoute C++20. |
| `ShenShan123/OpenYield` and `OpenSUSI/TR-1um` | `Apache-2.0` | Copy zero code, netlists, or PDK models. Use only published structural lessons (low-fill irreducible BTF topologies) to design independent synthetic verification fixtures. |
| `UMN-EDA/BeGAN-benchmarks` | `BSD-3-Clause` | Do not vendor datasets into `src/`. Use synthetic irregular PDN mesh generators in unit tests and optional local external fixture adapters with pinned SHA-256 manifests. |
| Apple `Accelerate.framework` | Apple Xcode / macOS SDK terms | Keep strictly optional behind `KR_SPICE_ACCELERATE` on macOS 15.5+ / 26.0+. Never redistribute SDK headers or binaries. Keep portable CPU FP64 results authoritative. |

## 3. Gap analysis matrix against HyperRoute (`f97da370b`, items 1 to 634)

Every technical idea in the article and its linked repositories is classified below against all 634 current items in `docs/PLAN.md`.

| # | Technical idea from article / primary sources | Classification | HyperRoute coverage / disposition |
|---|---|---|---|
| 1 | Portable CPU FP64 sparse direct LU for large MNA circuits (`> 1,024` unknowns) | **Implemented** | **Item 572** (`done 2026-12-28`, `src/sparse_lu.cpp`): real and complex FP64 CSC LU, threshold partial pivoting, residual verification, deterministic across threads. |
| 2 | Optional macOS 15.5+ / 26.0+ Apple `Accelerate.framework` `SparseFactorizationLU` + `MT-METIS` + Hungarian scaling harness | **Planned** | **Item 573** (`in progress`, `src/sparse_lu_accelerate.cpp`): portable harness and SDK checks landed; native Apple Silicon M5 Max A/B timing remains open. |
| 3 | Read-only matrix-change, FP32 truncation, and small-reference BTF block diagnostics | **Implemented** | **Item 590** (`done 2026-12-28`, `src/sparse_sweep_diag.cpp`): counts changed rows/columns, FP32 loss, and BTF structure without altering solver dispatch. |
| 4 | Deterministic `min_n` and symbolic `fill_est` auto-fallback gate + SPICE phase profiler (parse / stamp / symbolic / numeric / solve) | **New** | **Item 635** (Phase BY, Wave 23). Neither item 573 nor item 590 gates Accelerate/supernodal LU by deterministic `min_n` and symbolic `fill_est`, nor profiles parse vs stamp vs LU phases in `spice_sim`. |
| 5 | Optional process-isolated Sandia Xyce external SPICE reference engine alongside `ngspice` | **New** | **Item 636** (Phase BY, Wave 23). `src/spice_sim.cpp` supports only `native` and `ngspice`; `Xyce` has zero coverage across items 1 to 634. |
| 6 | Basic opt-in PEX `R` shorting and degree-1/2 `tau` collapse conserving total capacitance | **Implemented** | **Item 403** (`done 2026-12-25`, `src/pex_extract.cpp` lines 2417–2514). |
| 7 | Path-bounded cumulative DC resistance (`r_path_max`) short-R and bounded-degree (`<= 4`) first-order TICER RC mesh reduction in PEX | **New** | **Item 637** (Phase BY, Wave 23). Fixes unbounded series-chain DC collapse in `src/pex_extract.cpp` Pass A and extends Pass B from degree `<= 2` to degree `<= 4` internal mesh nodes with exact DC and passivity guards. |
| 8 | Contiguous arena SPICE netlist loader, zero-atomic deterministic gather-by-destination sparse stamping, and zero-reparse sweeps | **New** | **Item 638** (Phase BY, Wave 23). Replaces per-line stream/map parsing in `src/spice_sim.cpp` and full-text re-parsing per sweep point in `src/schematic_sweeps.cpp` (item 478) with deterministic arena + gather-by-destination CSC assembly. |
| 9 | Multi-regime SPICE and PDN solver verification suite (tiny schematic, high-fill PEX, large irregular PDN, ultra-sparse active BTF) | **New** | **Item 639** (Phase BY, Wave 23). Item 572 tests only a 4,096-section 1D RC ladder and one PEX case; no item tests across parse-bound PDN (`BeGAN`-like) and low-fill sparse (`OpenYield`-like) regimes. |
| 10 | Native SPICE `.op`, `.dc`, `.ac`, `.tran`, `.noise`, `.sp`, `.pz`, `.disto`, IBIS buffers, and waveform measurement / E24-E96 tuning | **Implemented** | **Items 404, 478, 479, 480, 513** (`done`). |
| 11 | Cross-GPU Vulkan FP64 / optional CUDA transient solver and Krylov/Chord-Newton exploration | **Planned** | **Item 405** (`in progress`, `src/spice_gpu.cpp`). |
| 12 | Circuit vs 2D PEX vs 3D EM simulation-regime triage and 3D EM external solvers (`Palace`, `openEMS`, `PyPEEC`) | **Implemented / Planned** | **Items 558 to 568** (Phase BQ: 558, 559, 562–568 `done`; 560, 561 `in progress`). |
| 13 | Local offline AI assistant, circuit memory, and verified-copy neural proposals | **Implemented / Planned** | **Items 586 to 589** and **Phase BX items 620 to 634** (strictly outside solver, routing, and DRC loops). |
| 14 | Wall-clock `R_est = t_refac_ms / t_solve_ms` adaptive dispatch for `L2-K` GMRES or `L2-W` Woodbury | **Excluded** | Violates deterministic solver selection. In addition, forced `L2-K` tripled Newton iterations on `OpenYield 16×16`. Low-rank/Krylov reuse stays deferred behind item 590 workload evidence and deterministic counters only. |
| 15 | Naive MOSFET device `bypass=1` evaluation skipping | **Excluded** | Controlled A/B in `ngspice-accel` (`7c37df1`) showed `+6.7%` slowdown on `OpenYield 32×32` and `3.25e-4 V` RMS degradation on `CMOS medium`. |
| 16 | Unverified AI-mutated "tailor-made" solver source code at design time | **Excluded** | Conflicts with HyperRoute's determinism, clean-room, and safety rules. Replaced by deterministic circuit-regime profiling (item 635) and verified cross-engine checks (items 636, 639). |
| 17 | `OpenSUSI/TR-1um` CMOS IC PDK, 7nm FinFET `BSIM-CMG` OSDI, and ARM64 NEON `BSIM4v5` compact models | **Excluded** | IC foundry PDK and sub-10nm transistor compact models are outside HyperRoute's PCB/package EDA scope. Discrete/IC nonlinear decks run in external `ngspice` or `Xyce`. |
| 18 | Resistance floor / conductance clamping (`NGSPICE_CUDSS_RESMIN` 1 mΩ limit) | **Excluded** | Mutates the electrical circuit silently. Already prohibited by items 572 and 573. |
| 19 | Direct Metal GPU FP64 sparse LU emulation on Apple Silicon | **Excluded** | Metal Shading Language 4.1 excludes `double`, and Metal/MPS provide no sparse direct pivoted LU. Already established in [ngspice-accel notes](../ngspice-accel-2026-12-28/NOTES.md). |
