# Clean-Room Functionality-Gap Synthesis: `DingoOz/TraceMaker` vs. HyperRoute (2026-12-30)

- **Date:** 2026-12-30
- **Target audited:** `https://github.com/DingoOz/TraceMaker` — release `v0.13.0` (`a094810f37`, 2026-12-26) and `main` HEAD `26a6daedf511a689b6258e90d7e18c7a37daaf56` (2026-12-30; 4,501 tree entries, 36 CLI subcommands plus `tracemaker-place` and `tracemaker-view`).
- **HyperRoute baselines audited (read-only):** `merge-train-29` (`2829a362f608ff4308aba81e9cd347aa33ee9af8`, 409 public headers in `include/kr/`, 167 scripts in `tools/`, `kicad_plugin/`) and `docs/PLAN.md` through Phase CR (`844` items plus Section 5 and prior TraceMaker notes in `docs/LITERATURE.md`).
- **Methodology:** Two independent clean-room Parallel CLI audits — **Antigravity Neon 4 High** (`3` advanced searches, `3` extractions, `1` `pro-fast` run `trun_a9856c0370424028bee95e21e4ce3371`, `77` raw primary files -> `56` capability families audited -> `13` net-new gaps: `3 P0`, `5 P1`, `5 P2`) and **Codex Faradyne Astra 6.3 High** (`7` advanced searches, `5` extractions, `1` `pro-fast` task, `219` TraceMaker files vs `180` HyperRoute files plus live isolated Python probe of `tools/kicad_roundtrip.py` and `tools/ci_regression.py` -> `109` capability decisions -> `15` net-new gaps: `1 P0`, `7 P1`, `7 P2`).

## 1. Clean-Room & Licence Boundary

- Verified from `NOTICE` and `LICENSE` at `26a6daedf5`: TraceMaker is licensed **`GPL-3.0-or-later`** with a narrow **GPLv3 Section 7** permission solely for linking/combining with NVIDIA CUDA Toolkit runtime libraries.
- HyperRoute is **`AGPL-3.0-or-later`**. **Zero** TraceMaker C++, CUDA, Objective-C++, Python, TypeScript, YAML/JSON rule decks (`src/crules/catalogue.json`), artwork, or test fixtures are copied into HyperRoute. Every item in **Phase CS (Wave 41, items `845` to `861`)** is specified as an independent clean-room engineering contract verified against HyperRoute's determinism, offline-only, and zero-new-KiCad-DRC gates.

## 2. Key Verified Findings & Explicit Exclusions

- **Benchmark DRC verdict probe (highest-priority finding -> Item `845`):** An isolated Python probe of `violation_signature` / `new_violations` in `tools/kicad_roundtrip.py` and `check()` in `tools/ci_regression.py` confirmed that keying solely on `(type, sorted item UUIDs)` returns `0` new violations when a physical fault moves from `x = 1` to `x = 2` on the same UUIDs, and returns `0` new violations when comparing two equally saturated `499`-item lists without an explicit completeness status.
- **Explicit exclusions (not added to the plan):**
  - Rule auto-fitting (`--fit-rules` / `--soft-pad-masks` / `--finish`): intentionally emits KiCad-DRC-violating copper, violating HyperRoute's standing zero-new-DRC gate.
  - On-by-default mutable SQLite routing knowledge base (`kb.sqlite`): violates HyperRoute's cross-run determinism gate.
  - Out-of-process `/bin/sh -c` LLM advisor (`--advisor`) and autonomous LLM rip/route session loop: failed TraceMaker's own held-out stop rules (`+0` connections vs `+11` for extra plain portfolio seeds; `968 vs 968` at 615k tokens).
  - Unbuilt upstream concepts (`docs/06-failure-learning.md` CNN/GNN routing models, GPU placement/DRC, CP-SAT windows) and already-owned capabilities across items `1` to `844` (including Phase CQ `830`–`837` and Phase CR `838`–`844`).

## 3. Deduplication Map (`28` Raw Candidates -> `17` Phase CS Items `845`–`861`)

| Phase CS Item | Priority | Deduplicated From | Summary |
|---:|---|---|---|
| **845** | `P0` | Codex `G01` | Fail-closed physical DRC multiset comparison & incomplete-report `unknown` propagation across benchmark, history, and CI |
| **846** | `P0` | Neon `TM-05` | Opt-in relaxed-clearance rescue (`60% -> 80%`) + off-lattice Gauss-Seidel PBD & trust-region SQP copper legalization (`--relax-rescue`) |
| **847** | `P0` | Neon `TM-06` + Codex `G09`, `G10` | Planar Leiserson-Maley cut-capacity & cell via-room check (`--audit-cuts`) + whole-board obligatory-crossing bottleneck certificate |
| **848** | `P0` | Neon `TM-21` | Deterministic in-memory KiCad-10-parity integer-nm copper zone refiller & pre-route thermal-spoke corridor protection |
| **849** | `P1` | Neon `TM-53` + Codex `G02` | Seeded broken-board physical DRC defect-injection parity suite & weekly upstream KiCad drift CI job |
| **850** | `P1` | Neon `TM-31` (B) + Codex `G03` | Approved manufacturer 2D datasheet land-pattern footprint auditor with handedness-aware rigid alignment (`--audit-land-patterns`) |
| **851** | `P1` | Codex `G04` | Staggered-via differential-pair side-exchange crossover preserving forward travel direction |
| **852** | `P1` | Codex `G05` | Counterfactual copper-removal and first-successful repair-depth diagnostic witness for open connections |
| **853** | `P1` | Neon `TM-04` | Crowded-source search reversal (`--crowded-source`), 100k-expansion two-sided reachability abort, and deterministic `--search-mem-mb` cap |
| **854** | `P1` | Neon `TM-09` + Codex `G11` | Native inner copper layer editor (`--copper-layers`) and disposable-copy approved stackup/layer-count advisor (`--try-layers`) |
| **855** | `P1` | Neon `TM-36` (A) + Codex `G07`, `G13`, `G14` | Exact dual-LP weighted HPWL lower bound, fixed-role A/B placement evaluation, and finite-pose local group certifier |
| **856** | `P1` | Neon `TM-36` (B) | Deterministic UCB1 bandit placement routability closure loop (`--place-closure`), dynamic decoupling hinge, and movable keepouts |
| **857** | `P1` | Neon `TM-31` (A) + Codex `G08` | Versioned declarative component-rule catalogue with strict overrides and end-to-end per-instance evidence-to-measurement ledger |
| **858** | `P2` | Neon `TM-46` + Codex `G06` | Live viewer stall-freeze rejected-path inspector, zstd-framed event/heatmap replay log, and zero-curses CLI options/jobs TUI |
| **859** | `P2` | Neon `TM-51` + Codex `G12` | Bidirectional tscircuit Simple Route JSON (`--srj-in`/`--srj-out`) converter and optional GIL-released `pybind11` Python module |
| **860** | `P2` | Neon `TM-19` + Codex `G15` | Neck-down max-length boundary splitting (`--max-neck-mm`), trace style linter, checked octilinear dogleg cleanup, and JSON-Pointer report back-links |
| **861** | `P2` | Neon `TM-43` + Neon `TM-45` | Stateful transactional session replay log, KiCad selected-region routing action, offline agent skills, and shared-GPU VRAM admission/refusal back-off |
