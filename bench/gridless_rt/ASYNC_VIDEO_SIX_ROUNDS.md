# Six monitored rounds on video

Asynchronous batching beat CPU in one of the three new rounds and synchronous GPU in two. Across all six rounds, asynchronous batching beat CPU four times and synchronous GPU five times. The median whole-board times were 165.64 s for asynchronous GPU, 168.93 s for CPU and 168.96 s for synchronous GPU. The follow-up CPU median was 153.62 s, 10.53 s below the follow-up asynchronous median. The timing advantage varied across rounds.

| Round | Run order | CPU (s) | Synchronous GPU (s) | Asynchronous GPU (s) |
|---:|---|---:|---:|---:|
| 1 | CPU → async → sync | 173.277 | 179.406 | 168.857 |
| 2 | async → sync → CPU | 178.792 | 169.537 | 167.134 |
| 3 | sync → CPU → async | 164.575 | 164.303 | 149.337 |
| 4 | sync → async → CPU | 153.621 | 165.555 | 164.149 |
| 5 | CPU → sync → async | 145.943 | 168.386 | 174.742 |
| 6 | async → CPU → sync | 176.671 | 180.340 | 156.643 |

Rounds 4–6 reversed the orders in rounds 1–3, covering all six permutations. All runs used the same executable, shader, video DSN, board rules and 32 requested threads with large pages active. Times include process startup and shutdown. The process monitor observed zero competing routers in 23,735 snapshots across all 18 runs. The largest gap between snapshots was 0.254 s rounded up. No run required a retry.

Direct byte comparison against the original CPU session passed for all 18 session files. Each contained 245,191 bytes, with SHA-256 `761edb859a2be6ebb4feb2c9aa25e20dea3a35a2d956152fe475c6d3b34f4569`. All runs routed 1,347 of 1,458 connections in 37,011 searches and 715,031,871 expansions. All asynchronous workers reported zero failures and zero cache conflicts.

To repeat the follow-up, pass `--include-async --exclusive --reverse-order` to the benchmark driver with a fresh output directory.

[First three rounds](video_async_exclusive_results.json) · [Three additional rounds](video_async_followup_results.json)
