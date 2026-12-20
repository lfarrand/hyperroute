# Video whole-board routing with process monitoring

Asynchronous batching finished first in each of three interleaved rounds. Median process wall time fell by 6.14 s (3.5%) against CPU and 2.40 s (1.4%) against synchronous GPU. The observed timing ranges overlap. Three rounds support a small measured improvement on this board, with limited precision on its size.

| Mode | Round 1 (s) | Round 2 (s) | Round 3 (s) | Median (s) |
|---|---:|---:|---:|---:|
| CPU | 173.277 | 178.792 | 164.575 | 173.277 |
| Synchronous GPU | 179.406 | 169.537 | 164.303 | 169.537 |
| Asynchronous GPU | 168.857 | 167.134 | 149.337 | 167.134 |

The driver waited for ten seconds clear of HyperRoute before each launch. During each timed run it enumerated Windows processes matching `hyperroute*.exe` and checked that the only observed router PID belonged to its own child. All nine attempts passed. Across 11,994 process snapshots the longest interval was 0.186 s rounded up. The run used the same executable, shader, DSN and project flags as the preceding comparison, with 32 requested threads and active large pages. The timer includes process startup, routing, session output and shutdown. The ten-second wait is outside the timer.

Each of the nine emitted sessions matched the previous CPU reference byte for byte. All contained 245,191 bytes and had SHA-256 `761edb859a2be6ebb4feb2c9aa25e20dea3a35a2d956152fe475c6d3b34f4569`. Each run routed 1,347 of 1,458 connections with 37,011 searches and 715,031,871 expansions. Each asynchronous worker issued GPU batches and recorded zero failures and zero conflicts.

Use the [benchmark driver](time_board.py) with `--include-async --exclusive` and a fresh output directory to repeat the rotating CPU/async/sync, async/sync/CPU and sync/CPU/async order. [Full run data and process audits](video_async_exclusive_results.json)
