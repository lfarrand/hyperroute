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
- **Why not recorded via `tools/bench_history.py record`:** when this was measured, recording PC
  runs waited on plan item 35, which has since filed `pc/0001` at the commit that merged this work.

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

## The review fixes, measured after them (added 2026-11-22)

The table above is of `9290c53`, before the review of pull request #58 added the self-check, the
long-step guard in `stamp_net` and their tests. This is a second A/B on the same PC of what
merged: the build of `9290c53`'s source (base, `D:\hr-opt2-2026-11-21\build\hyperroute.exe`)
against `8dab11c` (opt, built in `D:\hr-review-2026-11-21\build` with the same compiler and
flags). `main` took #58 as `0acc613`, whose router source is `8dab11c`'s.

- **When and how:** 2026-11-21, 21:53 to 22:24 UTC, the PC in use. Three rounds, all 8 demos, one
  process at a time, the board order changed and the first variant alternated each round, the same
  pre-exported DSNs and rule options as above, all threads. A copy of the harness above with the
  two paths changed. Seconds are the router's own (`seconds` in its report).
- **Output:** every board gave the same session (SHA-256), expansions and routed count in all six
  runs, the same ones as the table above.
- **Speed: no difference is resolved on any board.** The ranges of base and opt overlap on all
  eight. With the self-check off, the review fixes add one branch per stamped path node.

| board | base (`9290c53`) | opt (`8dab11c`) | base/opt (medians) | base/opt (paired) | verdict | session and expansions |
|---|---:|---:|---:|---:|---|---|
| `ecc83-pp` | 0.01 `[0.01..0.02]` | 0.01 `[0.01..0.02]` | 1.00x | 1.00x | not resolved | identical |
| `complex_hierarchy` | 0.31 `[0.30..0.37]` | 0.32 `[0.30..0.38]` | 0.97x | 0.98x | not resolved | identical |
| `multichannel_mixer-unrouted` | 1.00 `[0.99..1.27]` | 1.04 `[1.02..1.26]` | 0.97x | 0.98x | not resolved | identical |
| `pic_programmer` | 1.17 `[1.13..1.51]` | 1.17 `[1.15..1.51]` | 1.00x | 1.00x | not resolved | identical |
| `StickHub` | 1.85 `[1.78..2.26]` | 1.89 `[1.81..2.26]` | 0.98x | 0.98x | not resolved | identical |
| `interf_u` | 8.12 `[7.94..10.44]` | 8.61 `[8.15..10.27]` | 0.94x | 0.98x | not resolved | identical |
| `kit-dev-coldfire-xilinx_5213` | 65.76 `[57.56..71.69]` | 58.31 `[57.58..68.72]` | 1.13x | 1.04x | not resolved | identical |
| `video` | 241.20 `[234.71..243.70]` | 229.45 `[206.11..241.71]` | 1.05x | 1.02x | not resolved | identical |
| **sum of medians** | **319.44** | **300.81** | **1.06x** | | **0 of 8 resolved** | **8/8 identical** |

**Read the seconds with care.** The third round ran about 20% to 30% slower than the first two on the
six smaller boards, for both builds alike (something else was using the PC), which is why the
ranges are wide. And the same routing took 196.7 s on video in record `pc/0001` later the same evening
against 206 s to 242 s here: on this PC in use, one sitting differs from another by more than the
runs inside a sitting differ from each other. Only runs interleaved in one sitting compare.

Raw rows are in `review-fixes_runs.jsonl` (the 48 runs, without the per-phase detail) and the
harness's own summary in `review-fixes_summary.json`.
