# Plan item 32 (step 04): remaining PC experiments — preparation package (2026-11-23)

Preparation on `main` at `9557422` (`95574227d20cfbbda0810b9f8bbf12538c22bdce`) for the three
remaining PC experiments of plan item 32 (`docs/PLAN.md`, section 4, item 32; `docs/NEXT_50.md`,
step 04). **No router benchmark or competing compiler build was run on Lee's PC during
preparation**, because the 21-board KRT baseline (`D:/hr-krt-9557422-2026-11-23`, PR #87) holds the
exclusive PC timing slot.

## 1. Audit of preexisting `D:/hr-item32-2026-11-22` (avoiding repeats)

Every raw result file in `D:/hr-item32-2026-11-22` was hashed and verified byte-for-byte against
PR #69 (`92fd923`, `bench/sweeps/2026-11-22_item32-build-experiments/`):

| PC file (`D:/hr-item32-2026-11-22`) | Committed file (PR #69) | SHA-256 | Status |
|---|---|---|---|
| `ab1.json` | `pc-ab-clang-mimalloc-lto-pgo.json` | `a49f820b...19bbba` | Credited, not repeated |
| `ab2.json` | `pc-ab-clang-vs-msvc.json` | `953ab8c6...f80caf` | Credited, not repeated |
| `ab3.json` | `pc-ab-clang-pgo-5-rounds.json` | `d13e9bf5...481f0f` | Credited, not repeated |
| `cl-gen`, `cl-use`, `cl-prof` | `clangcl_pgo.cmd` + README section | Verified on `StickHub` | Credited, not repeated |

Nothing in `D:/hr-item32-2026-11-22` covers the three remaining experiments:

1. **Compiler ISA variants** (MSVC `/arch:AVX2`, `/arch:AVX512`, `/arch:AVX512 /vlen=256`;
   `clang-cl` default, `/arch:AVX2`, `/arch:AVX512`, `/arch:AVX512 /vlen=256`, `-march=znver5`,
   interleaved against the `msvc-sse2` anchor).
2. **The hoisting patch** (`bench/sweeps/2026-11-20_micro-ab/hoist.patch` ported onto `main`
   `9557422` as `hoist-9557422.patch`).
3. **Historical `#42` `norm()` A/B** (`d662942` before `#42` against `ccb96d9` `#42`), on all 29
   boards plus the labelled **SYNTHETIC** `StickHub-rules-sealed` board (`tools/rule_corpus.py --sealed`).

## 2. Tooling & correctness finding during preparation

Probing `clang-cl.exe` 23.1.6 with `-### /O2 /arch:AVX2` showed that **`clang-cl` defaults to
`-ffp-contract=on`** (enabling FMA contraction once AVX2/AVX512/znver5 unlocks FMA3). Because
CMake sets `MSVC=TRUE` for `clang-cl`, `CMakeLists.txt` skipped the `else()` branch that sets
`-ffp-contract=off`.

- `CMakeLists.txt` now adds `target_compile_options(kr_core PUBLIC /clang:-ffp-contract=off)` when
  `MSVC` is true and `CMAKE_CXX_COMPILER_ID MATCHES "Clang"`.
- Every `clang-cl` build entry in `manifest.json` also passes `/clang:-ffp-contract=off` explicitly
  so extracted `9557422` trees keep FMA contraction off before this branch merges.
- Confirmed installed on Lee's PC (read-only probes, zero routing):
  - MSVC `cl.exe` `19.52.37029` x64 — supports `/fp:precise`, `/arch:AVX2`, `/arch:AVX512`, `/vlen=256`.
  - LLVM `clang-cl.exe` & `clang++.exe` `23.1.6` — supports `/arch:AVX2`, `/arch:AVX512`, `/vlen=256`,
    `/clang:-march=znver5`, `/clang:-ffp-contract=off`.
  - KiCad `10.0.8` (`C:/Program Files/KiCad/10.0/bin/python.exe` and bundled demos).

## 3. Experiment matrix (`manifest.json`)

All timed comparisons run through the existing `tools/ab_bench.py --require-identical` (3
interleaved rounds, rotated variant order per round, alternating board order, per-board median and
`[min..max]` range, SHA-256 session equality check, one router process at a time). No new
benchmark framework is added.

| Job ID | Boards | Variants | Router options | Timeout |
|---|---|---|---|---|
| `exp1a-msvc-isa` | All 29 (8 demos + 21 KRT) | `msvc-sse2`, `msvc-avx2`, `msvc-avx512`, `msvc-avx512-vlen256` | `--threads 32 --large-pages` | 1800 s |
| `exp1b-clangcl-isa` | All 29 (8 demos + 21 KRT) | `msvc-sse2` (anchor), `clangcl-sse2`, `clangcl-avx2`, `clangcl-avx512`, `clangcl-avx512-vlen256`, `clangcl-znver5` | `--threads 32 --large-pages` | 1800 s |
| `exp2-hoist` | All 29 (8 demos + 21 KRT) | `clang-base` (`9557422`), `clang-hoist` (`9557422` + `hoist-9557422.patch`) | `--threads 32 --large-pages` | 1800 s |
| `exp3a-norm-sealed` | **SYNTHETIC** `StickHub-rules-sealed` (1 board) | `pre42-hypot` (`d662942`), `pr42-sqrt` (`ccb96d9`) | `--threads 32` | 1800 s |
| `exp3b-norm-demos` | 8 KiCad demos | `pre42-hypot` (`d662942`), `pr42-sqrt` (`ccb96d9`) | `--threads 32` | 1800 s |
| `exp3c-norm-krt` | 21 KRT corpus boards | `pre42-hypot` (`d662942`), `pr42-sqrt` (`ccb96d9`) | `--threads 32` | 1800 s |

Notes:
- **Historical `#42` options:** `d662942` and `ccb96d9` predate `--large-pages` (item 34, PR #64),
  so `exp3a`/`exp3b`/`exp3c` run with `--threads 32` only. Splitting `exp3` into synthetic sealed,
  8 demos, and 21 KRT keeps the synthetic case cleanly separated from real boards and ensures a
  historical timeout on a large KRT board (`ulx3s` pre-#56/#58/#9) cannot block the 8-demo or
  sealed summaries.
- **Session rejection:** Every job passes `--require-identical`. Any compiler, ISA flag, hoist, or
  `norm()` variant whose `.ses` hash or expansion count differs on any board is rejected and
  recorded as a finding.
- **Hoist patch:** `hoist-9557422.patch` ports `bench/sweeps/2026-11-20_micro-ab/hoist.patch` onto
  `main` `9557422` (`src/router_search.cpp`), lifting loop-invariant pointers/scalars once before
  `while (!open.empty())` across the outer loop, default-class loop, general-class loop, and via
  loop while preserving `cx.met_edge`, `spec_cancel_` (`(e_start + expansions) & 1023`), RAII
  `cx.expansions` flush on every exit path, item 9 heuristics, item 10 caches, and item 33
  cost-first pruning.

## 4. Handover launch commands (after the baseline releases the PC timing slot)

Verify the timing slot is clear (zero `hyperroute.exe` running), then launch from a Windows shell:

```cmd
REM 1. Inspect plan and verify timing slot is CLEAR (runs nothing):
bench\sweeps\2026-11-23_item32-remaining-prep\launch_item32.cmd plan

REM 2. Run the full pipeline (prepare-inputs -> build 13 binaries -> run 6 ab_bench jobs):
bench\sweeps\2026-11-23_item32-remaining-prep\launch_item32.cmd
```

Individual stages or single jobs can also be run directly:

```cmd
bench\sweeps\2026-11-23_item32-remaining-prep\launch_item32.cmd prepare-inputs
bench\sweeps\2026-11-23_item32-remaining-prep\launch_item32.cmd build
bench\sweeps\2026-11-23_item32-remaining-prep\launch_item32.cmd run --job exp1a-msvc-isa
bench\sweeps\2026-11-23_item32-remaining-prep\launch_item32.cmd run --job exp1b-clangcl-isa
bench\sweeps\2026-11-23_item32-remaining-prep\launch_item32.cmd run --job exp2-hoist
bench\sweeps\2026-11-23_item32-remaining-prep\launch_item32.cmd run --job exp3a-norm-sealed --job exp3b-norm-demos --job exp3c-norm-krt
```

All build outputs, exported DSNs, `provenance.json`, `inputs-manifest.json`, raw `runs.jsonl`,
and per-job `results/<job>.json` summaries land outside the clone in `D:\hr-item32-2026-11-23`.

## 5. Files

- `manifest.json` — exact commits, credited PR #69 SHA-256s, 29 real boards + 1 synthetic sealed
  board, 13 build specs, and 6 `tools/ab_bench.py` jobs.
- `hoist-9557422.patch` — audited port of `hoist.patch` onto `main` `9557422`.
- `run_item32.py` — thin orchestration CLI (unit-tested with mocked inputs in
  `tests/python/test_item32_prep.py`).
- `launch_item32.cmd` — Windows handover entrypoint (`vcvars64.bat` + KiCad 10.0.8 Python).
