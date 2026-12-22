# PC 1-thread vs 32-thread spread and `video` determinism check (plan item 35, 2026-11-21)

Three interleaved rounds on all 8 KiCad 10.0.8 demos on Lee's PC comparing `--threads 1` (`t1`)
against `--threads 32` (`t32`, all logical threads) at `main` = `0acc613` (post-PR #58), run
with `tools/ab_bench.py`.

- **Machine:** AMD Ryzen 9 9950X3D2 (16 cores, 32 threads), 125.6 GB RAM, Windows 11 Pro.
  The PC was in use during the run.
- **Toolchain:** Clang 23.1.6 (`clang++.exe`, `-O3 -ffp-contract=off`), CMake 4.5.1, Ninja;
  KiCad 10.0.8 DSNs and `project_rules` exported by `tools/bench.py` for PC record `pc/0001`.
- **Method:** `tools/ab_bench.py --router ... --threads 1,32 --dsn-dir ... --rounds 3`, one process
  at a time, rotating variant order (`[t1, t32]`, `[t32, t1]`, `[t1, t32]`) and reversing board
  order on even rounds.
- **Determinism:** Every board — including `video` (6 runs: 3 at `t1` and 3 at `t32`) — produced
  the exact same session hash (ignoring `(session ...)` and `(base_design ...)` filename headers),
  exact same expansion count, and exact same routed connection count.

## Results (wall seconds, median and `[min..max]` over 3 interleaved rounds)

| board | `t1` wall (s) | `t1` CPU (s) | `t32` wall (s) | `t32` CPU (s) | `t32` vs `t1` | session | exp |
|---|---:|---:|---:|---:|---|---|---|
| `ecc83-pp` | 0.04 `[0.04..0.04]` | 0.03 | 0.04 `[0.04..0.04]` | 0.03 | 0.94x (slower) | same | same |
| `complex_hierarchy` | 0.29 `[0.29..0.30]` | 0.28 | 0.35 `[0.35..0.38]` | 0.36 | 0.82x (slower) | same | same |
| `multichannel_mixer-unrouted` | 0.90 `[0.88..0.91]` | 0.89 | 1.12 `[1.10..1.14]` | 1.14 | 0.81x (slower) | same | same |
| `pic_programmer` | 1.14 `[1.11..1.15]` | 1.11 | 1.24 `[1.24..1.25]` | 1.23 | 0.92x (slower) | same | same |
| `StickHub` | 1.87 `[1.87..1.94]` | 1.84 | 1.91 `[1.90..1.92]` | 1.91 | 0.98x (not resolved) | same | same |
| `interf_u` | 8.14 `[8.06..8.30]` | 8.06 | 8.21 `[8.17..8.32]` | 8.17 | 0.99x (not resolved) | same | same |
| `kit-dev-coldfire-xilinx_5213` | 57.92 `[57.64..58.73]` | 57.50 | 58.10 `[57.75..59.01]` | 58.30 | 1.00x (not resolved) | same | same |
| `video` | 202.72 `[201.61..204.34]` | 200.34 | 196.73 `[193.74..205.44]` | 201.59 | 1.03x (not resolved) | same | same |
| **sum of medians** | **273.00** | | **267.70** | | **1.02x** | **8/8 same** | **8/8 same** |

Observed spread on the PC while in use, as (max − min) / median of the three runs, was 1.3% to
2.9% on `t1` and 1.8% to 5.9% on `t32` across the three larger boards (`interf_u`, `coldfire`,
`video`). On the four small demos, allocating per-thread
search state and spawning per-batch threads at 32 threads is measurably slower than 1 thread (1.07x to 1.24x); on the
four larger demos, `t32` vs `t1` is not resolved within 3 rounds because current disjoint batches
average 1.43 nets on `video` and everything after negotiation is single-threaded.

Raw per-run rows are in `runs.jsonl` and aggregated JSON in `summary.json`.

**Processor time says the same as the wall clock.** At 32 threads the router's own processor time
is its wall time on every board (video: 201.6 s of processor time in 196.7 s), so at this commit
the extra threads are given almost no work. 8 threads, where plan decision 19 states its bar, were
not measured here.

The verdicts are `tools/ab_bench.py`'s: ranges that do not overlap, from three runs each. `ecc83-pp`
shows the same rounded range twice and "slower" because the tool compares the unrounded times
(0.036 s against 0.038 s to 0.040 s): a 2 ms difference on a 40 ms process, resolved by the rule
and of no consequence.
