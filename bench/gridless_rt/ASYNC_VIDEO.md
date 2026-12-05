# Asynchronous GPU batching on video

All nine whole-board runs produced identical routing sessions. The asynchronous median was 3.3% lower than CPU and 6.9% higher than synchronous GPU. Its run times overlapped both comparison ranges. A second router process was observed during round 2 while the asynchronous router was running. The timings leave the performance benefit unresolved.

| Mode | Round 1 (s) | Round 2 (s) | Round 3 (s) | Median (s) |
|---|---:|---:|---:|---:|
| CPU | 175.089 | 170.861 | 167.712 | 170.861 |
| Synchronous GPU | 147.533 | 164.178 | 154.616 | 154.616 |
| Asynchronous GPU | 185.740 | 165.264 | 150.316 | 165.264 |

The benchmark used one Release executable, 32 requested routing threads, active large pages and the same video DSN and project rules. Each measurement starts a fresh process and includes GPU setup, session output and shutdown. Round orders were CPU/async/sync, async/sync/CPU and sync/CPU/async. The timing host was the Windows Ryzen 9 9950X3D2 and Radeon RX 9070 XT PC.

Direct byte comparison of each emitted session against the first CPU session passed. Each file is 245,191 bytes with SHA-256 `761edb859a2be6ebb4feb2c9aa25e20dea3a35a2d956152fe475c6d3b34f4569`. All nine runs routed 1,347 of 1,458 connections in 37,011 searches and 715,031,871 expansions. All three asynchronous workers reported zero failures and zero conflicting cache values. The worker submitted 12,091–12,279 batches per run, compared with 18,850 synchronous batches. CPU edge-cache misses ranged from 1,552,387 to 1,556,043 in asynchronous mode, compared with 1,472,990 in synchronous mode.

[Per-run times, worker counters and fingerprints](video_async_results.json) · [Benchmark driver](time_board.py)

To reproduce the three-mode run on Windows, use the build in [the persistent index instructions](PERSISTENT_VIDEO.md) and pass `--include-async` to the benchmark driver with a fresh output directory.
