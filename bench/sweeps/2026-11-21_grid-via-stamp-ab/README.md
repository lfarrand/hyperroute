# Grid layout, 2D via occupancy, stamp tables and scoped conflicts A/B (2026-11-21)

Interleaved 3-round A/B benchmark on all 8 KiCad 10.0.8 demo boards on Lee's PC
comparing `main` at `4710c3d` (post-PR #56) against branch
`perf-grid-via-stamp-conflicts` (`9290c53`).

- **Machine:** AMD Ryzen 9 9950X3D2 (16 cores, 32 threads), 125.6 GB RAM, Windows 11 Pro.
  The PC was in use during the run.
- **Toolchain:** Clang 23.1.6 (`clang++.exe`, `-O3 -ffp-contract=off`), CMake 4.5.1, Ninja.
- **Method:** 3 rounds, varied board order per round, alternating which binary ran first per board,
  one router process at a time, identical pre-exported KiCad 10.0.8 DSNs and `project_rules` flags.
- **Output equivalence:** Every board produced identical expansions, identical routed connection
  counts and byte-identical `.ses` output (matching SHA-256) in all 3 rounds.
- **Why not recorded via `tools/bench_history.py record`:** Recording PC runs in `bench/history/`
  waits on plan item 35 (`AGENTS.md`, "Speed is measured on Lee's PC").

## Results (seconds, median and `[min..max]` over 3 interleaved rounds)

| board | `main` (`4710c3d`) | this branch (`9290c53`) | speedup (median) | speedup (paired) | stamp (s) | conflicts (s) | exp & `.ses` |
|---|---:|---:|---:|---:|---:|---:|---|
| `ecc83-pp` | 0.02 `[0.02..0.02]` | 0.02 `[0.02..0.02]` | 1.41x | 1.32x | 0.005 → 0.001 | 0.000 → 0.000 | identical |
| `complex_hierarchy` | 0.53 `[0.52..0.55]` | 0.38 `[0.38..0.40]` | 1.40x | 1.39x | 0.123 → 0.023 | 0.002 → 0.002 | identical |
| `multichannel_mixer-unrouted` | 1.77 `[1.76..1.77]` | 1.29 `[1.29..1.31]` | 1.37x | 1.36x | 0.401 → 0.086 | 0.020 → 0.004 | identical |
| `pic_programmer` | 1.95 `[1.93..2.01]` | 1.51 `[1.51..1.52]` | 1.29x | 1.28x | 0.397 → 0.085 | 0.009 → 0.006 | identical |
| `StickHub` | 2.68 `[2.58..2.69]` | 2.27 `[2.15..2.27]` | 1.18x | 1.18x | 0.301 → 0.074 | 0.007 → 0.005 | identical |
| `interf_u` | 13.13 `[12.81..13.27]` | 10.18 `[10.10..10.34]` | 1.29x | 1.28x | 1.124 → 0.255 | 0.087 → 0.038 | identical |
| `kit-dev-coldfire-xilinx_5213` | 86.46 `[82.91..87.01]` | 70.77 `[69.13..73.82]` | 1.22x | 1.20x | 4.946 → 1.310 | 0.665 → 0.199 | identical |
| `video` | 286.51 `[283.00..306.90]` | 246.62 `[195.24..249.69]` | 1.16x | 1.23x | 18.011 → 4.891 | 5.471 → 1.028 | identical |
| **sum of medians** | **393.05** | **333.04** | **1.18x** | | **25.31 → 6.73** | **6.26 → 1.28** | **8/8 identical** |

All 8 boards have non-overlapping ranges between baseline and optimised runs. Raw per-run records
are in `runs.jsonl` and aggregated statistics in `summary.json`.
