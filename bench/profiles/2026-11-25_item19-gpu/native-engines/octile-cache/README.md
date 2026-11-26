# Fine-search octile cache

The independent CPU sample on StudyPC identified the fine search as the largest hotspot. This experiment builds a 64 × 64 table per search thread for the goal-box octile term. The table is keyed by the exact bits of the A* weight and indexed by the two nonnegative distances to the goal box. It covers distances below 64 fine cells on both axes and takes 16 KiB per thread. Farther queries use the original double-precision expression. The dynamic coarse and fine heuristic lookups still run in their original order.

Apply `instrument.py` to an isolated copy of `0c39bb0` with the standard native HIP Release settings. Use `-DHR_OCTILE_CACHE=ON` for the candidate and add `-DHR_OCTILE_AUDIT=ON` for the diagnostic build. The audit compares every table hit with the scalar expression bit for bit. Run it separately from the serial four-arm `experiments/native_gpu/bench.py --compare-router` timing screen.

On StudyPC the screen uses the saved current-export inputs and paired scalar references under `D:/hr-gpu-item19-a6b3dc2`. Place a source archive named `octile-base.zip`, `instrument.py`, `screen.py` and `run-study.ps1` in a new sibling directory under that root and run `run-study.ps1` in PowerShell. It builds each arm in turn, pins all executable hashes and requires the same HIP module in all arms. `screen.py` requires the audit route to match the saved scalar session and work before timing. Timing rows are reopened against their input manifest and independently recorded scalar sessions. Keep any incomplete audit artifacts under a separate name before resuming with the same pinned binaries.

The screen covers ecc83-pp, StickHub and video, with three interleaved repetitions each of scalar and staged HIP, with and without the table. The experiment applies the table on the CPU while the GPU pricing engine works as before.

## Video correctness audit

The Radeon run matched the saved scalar session, 37,011 searches, 715,034,267 expansions and 1,347 of 1,458 connections. It compared all 283,617,311 cached distances with the scalar expression bit for bit. The other 2,478,631,961 queries used that expression directly. The table caught 10.27% of queries. Live verification checked 36,468,648 consumed GPU prices. The first audit parser saw a zero-count thread before the routing-thread counters. The resumed parser summed the per-thread rows and reopened the existing session and report before starting timings. [Checked row, log, session, report and binary pins](video-audit.zip)


## Complete StudyPC routes

Three interleaved trials per cell, one routing worker and large pages, with the PC available for normal use. Clang 23.1.6 Release, Ryzen 9 9950X3D2 and Radeon RX 9070 XT with staged HIP pricing. All 36 reports and sessions were reopened against the saved DSNs, project rules, scalar sessions, connections, searches and expansions. The binaries matched the audit and timing pins. [Every trial, report, session, setting and binary hash](studypc-timings.zip)

| Board | CPU | CPU with cache | HIP | HIP with cache |
|---|---:|---:|---:|---:|
| ecc83-pp | 0.051 [0.044–0.214] | 0.045 [0.044–0.247] | 0.369 [0.357–0.553] | 0.370 [0.358–0.559] |
| StickHub | 1.343 [1.326–1.538] | 1.357 [1.304–1.504] | 1.647 [1.630–1.812] | 1.694 [1.687–1.873] |
| video | 127.712 [123.528–131.317] | 129.103 [129.085–129.196] | 132.381 [131.968–138.354] | 130.506 [124.126–130.910] |

Values are median whole-process seconds [full range]. On video the CPU cache median increased 1.1%, with overlapping ranges. The HIP cache median decreased 1.4% and its three observations fell below the three HIP controls. The cached HIP median still exceeded the scalar control median. This three-board screen leaves the 3× identical-video target open. The via owner experiment targets a static answer shared across far more live queries. [Timing plot](studypc-timings.svg)

The reports also show where the video time moved. Static build includes preparing the router and opening the native pricing engine. Negotiation sums the 15 passes of each individual run before computing its median and range. [Phase samples for every board and trial](studypc-phases.json)

| Video variant | Static build, s | Negotiation, s |
|---|---:|---:|
| CPU | 0.440 [0.439–0.459] | 83.161 [80.351–84.934] |
| HIP | 0.745 [0.738–0.760] | 86.856 [85.752–88.693] |
| CPU with cache | 0.457 [0.456–0.460] | 83.873 [83.685–84.275] |
| HIP with cache | 0.740 [0.727–0.752] | 84.076 [81.093–84.269] |
