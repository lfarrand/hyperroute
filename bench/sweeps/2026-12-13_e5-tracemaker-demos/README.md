# Step E5: TraceMaker comparison on the KiCad demos

Investigation of `.github/workflows/benchmark.yml` runs on `main` (and PR `#131`) from
2026-12-05 through 2026-12-13, and the workflow split that isolates TraceMaker's demos job.

## Finding: the shutdown repeated on every run of `main`

Every completed `benchmark.yml` run since `#131` (6 of 6 runs) passed
`route (tracemaker, krt-boards)` in ~4 h 03 m–4 h 05 m and failed
`route (tracemaker, demos)` while routing `video`:

| Run | Date (UTC) | Trigger / commit | TraceMaker version | `tracemaker, demos` duration | Failure |
|---|---|---|---|---:|---|
| [47511575991](https://github.com/lfarrand/hyperroute/actions/runs/47511575991) | 2026-12-05 | PR `#131` (`tracemaker-benchmark`) | `tip v0.12.1-114-g42304ec3` | 1 h 19 m 42 s | Exit 143 (`The runner has received a shutdown signal`), 12 m 00 s into `video` |
| [47512932333](https://github.com/lfarrand/hyperroute/actions/runs/47512932333) | 2026-12-05 | `main` (`#131`) | `tip v0.12.1-114-g42304ec3` | 1 h 24 m 03 s | Exit 143 (`The runner has received a shutdown signal`), 14 m 20 s into `video` |
| [49082255002](https://github.com/lfarrand/hyperroute/actions/runs/49082255002) | 2026-12-13 | `main` (`#140`) | (runner lost before log upload) | 1 h 57 m 02 s | `The hosted runner lost communication with the server` (CPU/Memory starvation) |
| [49098883943](https://github.com/lfarrand/hyperroute/actions/runs/49098883943) | 2026-12-13 | `main` (`#113`) | (runner lost before log upload) | 1 h 58 m 09 s | `The hosted runner lost communication with the server` (CPU/Memory starvation) |
| [49124379642](https://github.com/lfarrand/hyperroute/actions/runs/49124379642) | 2026-12-13 | `main` (`#135`) | (runner lost before log upload) | 1 h 58 m 02 s | `The hosted runner lost communication with the server` (CPU/Memory starvation) |
| [49134705880](https://github.com/lfarrand/hyperroute/actions/runs/49134705880) | 2026-12-13 | `main` (`#144`, `25380761`) | `tip v0.12.1-124-gc9644392` | 1 h 21 m 00 s | Exit 143 (`The runner has received a shutdown signal`), 11 m 47 s into `video` |

The remaining pushes on `main` between `#131` and `#148` (`49084583191`, `49097895471`,
`49121451915`, `49123400652`, `49132144278`, `49133232186`) were superseded in the
`benchmark-refs/heads/main` concurrency queue before running.

## Per-board progress before the shutdown

In all three runs whose runner flushed logs before exiting (`47511575991`, `47512932333`,
`49134705880`), TraceMaker finished the first seven demos cleanly in ~64–65 minutes and
died exclusively during the eighth board (`video`):

| Demo board | `47511575991` (PR `#131`) | `47512932333` (`main` `#131`) | `49134705880` (`main` `#144`) |
|---|---|---|---|
| `ecc83-pp` | 20/20 in 0.2 s | 20/20 in 0.3 s | 20/20 in 0.3 s |
| `interf_u` | 200/200 in 124.1 s | 200/200 in 154.1 s | 200/200 in 131.1 s |
| `pic_programmer` | timeout (1200 s) | timeout (1200 s) | timeout (1200 s) |
| `StickHub` | 226/226 in 83.4 s | 226/226 in 101.9 s | 226/226 in 88.7 s |
| `multichannel_mixer-unrouted` | timeout (1200 s) | timeout (1200 s) | timeout (1200 s) |
| `complex_hierarchy` | 112/112 in 9.6 s | 112/112 in 11.0 s | 112/112 in 10.2 s |
| `kit-dev-coldfire-xilinx_5213` | timeout (1200 s) | timeout (1200 s) | timeout (1200 s) |
| `video` | runner shutdown at +12 m 00 s | runner shutdown at +14 m 20 s | runner shutdown at +11 m 47 s |

Because the runner VM itself terminated (exit 143 or lost heartbeat), the `if: always()`
`This router's table` and `Keep the results` steps were skipped on all six runs, discarding
the seven completed boards and leaving `tracemaker` absent from `benchmark-demos.md`
(`No result from: tracemaker`).

## Root cause

1. **Board size outlier:** `video.kicad_pcb` is 312.0 × 106.7 mm across 4 copper layers
   (133,153 mm²·layers, 1,458 connections) — 2.1× the copper-layer area of the largest KRT
   board (`haasoscope_pro_max_test`: 100.7 × 62.3 mm × 10 copper layers = 62,736 mm²·layers)
   and 2.3× the next largest demo (`kit-dev-coldfire-xilinx_5213`: 157.5 × 91.4 mm × 4 copper
   layers = 57,600 mm²·layers).
2. **TraceMaker's default 8-variant memory footprint on a 16 GiB runner:** With default
   settings (`tracemaker route {pcb} -o {pcb_out} --time-total 1190`), TraceMaker runs an
   8-variant portfolio on 8 threads simultaneously (`r_threads = 8` in upstream
   `src/app/main.cpp`), even on the 4-vCPU, 16 GiB `ubuntu-24.04` GitHub runner. As upstream's
   `docs/decisions/D199.md` documents, `--search-mem` defaults to 4,096 MB **per search in
   every concurrent variant**, and other per-window arrays are uncapped and multiplied by 8.
   Early short connections on `video` fit in small windows; after ~12–14 minutes, wider
   searches across all 8 parallel variants exceed the runner's 16 GiB RAM, either thrashing
   and killing `Runner.Worker` (the 1 h 57 m–1 h 58 m "lost communication" runs, where GitHub's
   heartbeat timeout adds ~40 minutes after ~1 h 16 m of routing) or triggering the runner
   shutdown signal (exit 143).
3. **Unbounded router cgroup and unsharded demos job:** Because `bench.py` ran in the same
   unbounded memory domain as `Runner.Worker` and all 8 demos shared one job, an OOM on
   `video` took down the whole runner and lost all 7 prior demos.

## Fix applied in `.github/workflows/benchmark.yml`

1. **Three-shard split for TraceMaker on `demos`:** Matrix `exclude` + `include` splits
   `route (tracemaker, demos)` into three parallel jobs whose union is exactly `bench.DEMOS`:
   - `small`: `ecc83-pp`, `interf_u`, `pic_programmer`, `StickHub`,
     `multichannel_mixer-unrouted`, `complex_hierarchy` (~44 min)
   - `coldfire`: `kit-dev-coldfire-xilinx_5213` (~20 min)
   - `video`: `video` (isolated on its own runner)
2. **Shard-aware merge in `results table`:** Collects both unsharded
   `parts/benchmark-$suite-$r/rows-$suite-$r.json` and sharded
   `parts/benchmark-$suite-$r-*/rows-$suite-$r-*.json` files and passes them to
   `tools/bench.py --merge`, producing one combined `tracemaker` column and total row across
   all 8 demos even if a single shard fails.
3. **Cgroup memory guard and resource logging:** Runs `bench.py` inside a transient
   `systemd-run --scope` with `MemoryMax` set to `MemTotal - 2560 MiB` (floor 4096 MiB),
   `MemorySwapMax=0`, and `OOMPolicy=continue` (dropping privileges back to the runner UID/GID
   via `setpriv`), with graceful fallback if `systemd-run` is unavailable. If a router exceeds
   the memory ceiling on a board, the kernel cgroup OOM killer terminates only that router
   process (`SIGKILL`, exit `-9`), leaving `bench.py`, `Runner.Worker`, and artifact upload
   intact, and logs `memory.peak`, `memory.events`, `free -m`, `df -h`, and any kernel `dmesg`
   OOM lines in `resources.txt` and `runner-*.txt`.
