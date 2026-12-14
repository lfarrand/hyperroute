# Step M2: PC timing protocol validation on `video` (2026-12-14)

Validation block for **Step M2: Adopt one PC timing protocol** ([docs/NEXT_STEPS.md](../../../docs/NEXT_STEPS.md)), codifying the unified PC timing protocol in [AGENTS.md](../../../AGENTS.md) and [docs/BENCHMARKS.md](../../../docs/BENCHMARKS.md#pc-timing-protocol).

Raw sanitized data (no local paths): [results.json](results.json).

## Executive result (Step M2 exit)

- **Exit bar:** a second block on `video` with ordinary pages in an exclusive PC slot inside **5%** spread (`(max - min) / median <= 0.05`).
- **Measured (5 consecutive ordinary-page runs after 1 untimed warm-up):**
  - Wall time: **`523.4638 s` .. `525.3824 s`**, median **`523.9496 s`**, range **`1.9186 s`**, spread **`0.366%`** (`0.003662`) — **13.6× tighter** than the 5% exit bar.
  - Router-reported time: **`523.220 s` .. `525.181 s`**, median **`523.757 s`**, range **`1.961 s`**, spread **`0.374%`**.
  - Compares cleanly with `#134`'s `0.73%` median absolute paired change on ordinary pages (`bench/gridless_rt/video_ordinary_affinity_20261128/REPORT.md`).
  - Untimed warm-up run (`530.0106 s`) was **`+6.061 s` (`+1.16%`)** slower than the post-warm-up median, confirming the value of discarding a warm-up run before timed measurements.
- **Byte-identical output across all 7 runs** (1 warm-up + 5 ordinary + 1 `--large-pages` diagnostic):
  - Normalized `.ses` SHA-256 (`ab_bench.session_hash`): `38f6f42d43e866948f00d694b60cc83c56d0dd25bc4111cea380695b46dec953`
  - Expansions: `1,162,163,375` (matches `pc/0015` exactly)
  - Searches: `71,341`; routed: `1424/1458`; workers: `4` (32 requested threads, capped at 4 by `--max-scratch-mb 2048`)
- **`--large-pages` diagnostic (`lp_01`, 1 full run):**
  - `large_pages.first_refusal == null`, `setup_error == null`, `refused_events == 0`, `refused_blocks == 0`, `event_count == 26`, `backing_ratio_eligible == 1.0` (`2,338,425,689 / 2,338,425,689` bytes = `2,230.1 MiB` backed by 2 MiB pages at ~6.16 h uptime, `CommitTotal / TotalPhys = 0.4518`).
  - Wall time `506.8857 s` (router `506.727 s`); single diagnostic run only, not an interleaved A/B speed claim.

## Environment and provenance

- **Commit:** `5785ea15307469914adbd84027f8df8406f4769c` (`origin/main`, no C++ or routing changes)
- **Compiler:** AMD clang 24.0.0git (`ROCm/llvm-project 522f87a2aede45bb5060a6a1972ac45945c07138`, target `x86_64-pc-windows-msvc`), Ninja, Release (`-O3 -DNDEBUG -ffp-contract=off`), built outside the clone
- **Host:** Lee's PC — AMD Ryzen 9 9950X3D2 (16 cores, 32 logical processors), 128 GB RAM installed (`134,877,642,752` B Windows visible), Windows 11 Pro (`10.0.26300`), KiCad `10.0.8`
- **Power plan (checked before and after):** `Power Scheme GUID: 8c5e7fda-e8bf-4a96-9a85-a6e23a8c635c (High performance)`, `STANDBYIDLE = 0` (Never), `HIBERNATEIDLE = 0` (Never)
- **Sleep guard:** `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)` held for the full run; wall-vs-monotonic drift stayed within `[-0.0071 s, -0.0065 s]` across all 7 runs (`sleep_suspected = false`)
- **Slot state:** `exclusive` — zero competing router, compiler, or benchmark processes before or after every run
- **Inputs:**
  - Binary SHA-256: `df53e3cb892e51ed8890fc8806b597b549fb34b1c91c2ec38a1fc3bfb6e84b6c`
  - Pre-exported `video.dsn` (KiCad 10.0.8 demo, pours stripped) SHA-256: `0fea64679e7f6ea00ab7dc1d5d27dbc9a576e0f9bbb3ac8c43472fb1dc37fe59`
  - Project rules: `--edge-clearance-um 10.0 --min-clearance-um 100.0 --hole-clearance-um 0.0 --hole-to-hole-um 250.0`

## Per-run measurements (`video`, 1,162,163,375 expansions, 1424/1458 routed)

| Run | Mode | Wall (s) | Router (s) | CPU (s) | Clock drift (s) | Host uptime (s) | `Commit / Phys` | `first_refusal` | Backing ratio | `.ses` SHA-256 (prefix) |
|---|---|---:|---:|---:|---:|---:|---:|---|---:|---|
| `warmup_ordinary` *(discarded)* | ordinary | 530.0106 | 529.746 | 549.8906 | −0.0070 | 18,950.3 | 0.4478 | `null` (off) | n/a | `38f6f42d43e8` |
| `ord_01` | ordinary | 523.9496 | 523.757 | 543.4531 | −0.0070 | 19,548.2 | 0.4507 | `null` (off) | n/a | `38f6f42d43e8` |
| `ord_02` | ordinary | 523.4638 | 523.220 | 543.2344 | −0.0070 | 20,072.8 | 0.4486 | `null` (off) | n/a | `38f6f42d43e8` |
| `ord_03` | ordinary | 523.6360 | 523.408 | 544.0625 | −0.0071 | 20,596.9 | 0.4490 | `null` (off) | n/a | `38f6f42d43e8` |
| `ord_04` | ordinary | 524.0241 | 523.820 | 543.6719 | −0.0070 | 21,121.2 | 0.4483 | `null` (off) | n/a | `38f6f42d43e8` |
| `ord_05` | ordinary | 525.3824 | 525.181 | 545.6719 | −0.0068 | 21,646.0 | 0.4505 | `null` (off) | n/a | `38f6f42d43e8` |
| `lp_01` *(diagnostic)* | `--large-pages` | 506.8857 | 506.727 | 524.8594 | −0.0065 | 22,172.1 | 0.4518 | **`null`** | **1.0000** | `38f6f42d43e8` |

### Summary of the 5-run ordinary-page block (`ord_01`–`ord_05`)

| Metric | Min | Median | Max | Range (`max - min`) | Spread (`(max - min) / median`) |
|---|---:|---:|---:|---:|---:|
| Wall time (s) | 523.4638 | **523.9496** | 525.3824 | 1.9186 | **0.366%** (<= 5% exit bar) |
| Router seconds (s) | 523.220 | **523.757** | 525.181 | 1.961 | **0.374%** |
| Process CPU time (s) | 543.2344 | 543.6719 | 545.6719 | 2.4375 | 0.448% |

## Notes

- All 7 runs ran sequentially on the same binary and DSN in one continuous session without sleep, power-plan change, or competing processes.
- `lp_01` confirms Step M1's finding: on a low-commit host (`CommitTotal / TotalPhys = 0.45`), Windows grants 100% of `video`'s 26 large-page blocks (`2,230.1 MiB`, `first_refusal == null`), whereas on a long-uptime high-commit host (`CommitTotal > TotalPhys`), Windows silently falls back with error 1450. Ordinary pages eliminate that failure mode for routine A/B timing and calibration while keeping noise well below 1%.
