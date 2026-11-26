# Fine-search octile cache

The independent CPU sample on StudyPC identified the fine search as the largest hotspot. This experiment builds a 64 × 64 table per search thread for the goal-box octile term. The table is keyed by the exact bits of the A* weight and indexed by the two nonnegative distances to the goal box. It covers distances below 64 fine cells on both axes and takes 16 KiB per thread. Farther queries use the original double-precision expression. The dynamic coarse and fine heuristic lookups still run in their original order.

Apply `instrument.py` to an isolated copy of `0c39bb0` with the standard native HIP Release settings. Use `-DHR_OCTILE_CACHE=ON` for the candidate and add `-DHR_OCTILE_AUDIT=ON` for the diagnostic build. The audit compares every table hit with the scalar expression bit for bit. Run it separately from the serial four-arm `experiments/native_gpu/bench.py --compare-router` timing screen.

On StudyPC the screen uses the saved current-export inputs and paired scalar references under `D:/hr-gpu-item19-a6b3dc2`. Place a source archive named `octile-base.zip`, `instrument.py`, `screen.py` and `run-study.ps1` in a new sibling directory under that root and run `run-study.ps1` in PowerShell. It builds each arm in turn, pins all executable hashes and requires the same HIP module in all arms. `screen.py` requires the audit route to match the saved scalar session and work before timing. Timing rows are reopened against their input manifest and independently recorded scalar sessions. Keep any incomplete audit artifacts under a separate name before resuming with the same pinned binaries.

The screen covers ecc83-pp, StickHub and video, with three interleaved repetitions each of scalar and staged HIP, with and without the table. Timing ranges and the remaining boards are pending. The experiment applies the table on the CPU while the GPU pricing engine works as before.

## Video correctness audit

The Radeon run matched the saved scalar session, 37,011 searches, 715,034,267 expansions and 1,347 of 1,458 connections. It compared all 283,617,311 cached distances with the scalar expression bit for bit. The other 2,478,631,961 queries used that expression directly. The table caught 10.27% of queries. Live verification checked 36,468,648 consumed GPU prices. The first audit parser saw a zero-count thread before the routing-thread counters. The resumed parser summed the per-thread rows and reopened the existing session and report before starting timings. [Checked row, log, session, report and binary pins](video-audit.zip)
