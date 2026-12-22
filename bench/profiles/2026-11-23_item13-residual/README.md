# Item 13: how much work remains in endgame and clean-up

The [completed 2026-11-24 PC capture](../2026-11-24_item13-residual-pc/README.md) contains all 174 reports, the recovery record and the step 22 decision.

**Decision, 2026-11-23.** Keep step 22 conditional. On video, endgame and clean-up together took 54.0% of the five post-negotiation phases with #73's run-ahead enabled. On coldfire, even eliminating *both* phases would leave a median 9.711 s of repair, against a 4.675 s target for all three. The profiles identify worthwhile work to trace on video. They do not identify two expensive endgame attempts that can be run together and replayed in serial order. No router change was trialled in this study.

## Which runs are these?

[reports.zip](reports.zip) holds the original per-run router JSONs recovered from Lee's PC. The [#73 sweep](../../sweeps/2026-11-23_item13-pc-threads/README.md) holds the interleaved orders, whole-run records, scripts and the separate private-memory sample. The CPU was an AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, running Windows and Clang 23.1.6 with large pages. Both sweep records label the PC in use.

| Archive prefix | Original directory on D: | Builds | Coverage |
| --- | --- | --- | --- |
| `before-82/` | `hr-item13-2026-11-22/ab` | #73 branch `c3523d7` and main `54edc04` | Three rounds × five variants × eight demos = 120 reports |
| `after-82/` | `hr-item13b-2026-11-23/ab` | #73 branch `a613913` and main `a89feea` | Five rounds × three variants × three demos = 45 reports |

Within either prefix, `r<round>_<variant>/<board>.json` identifies one run. `br1` and `br8` select the #73 branch at one and eight threads. At eight threads `br8` used auto-width speculation (today's `--speculate 0`), `br8off` disabled it, and `main8` used the corresponding main build. #73 landed later as `7e4bbca`. The checkout inspected for this decision was `9557422`. None of these times measures that checkout or a new prototype.

For each sweep the saved A/B summary matched the committed JSON byte for byte. For all 165 runs we matched connections, routed count, expansions, searches, stop flag and router seconds to its row. We recomputed each original SES digest with `tools/ab_bench.py:session_hash` and byte-compared every archived JSON to its source. The summaries report equal session hashes within each board and sweep. This is DSN/SES evidence. These runs did not perform a fresh KiCad DRC round trip.

Run `python check_reports.py` from this folder to check the archive against the committed run records and recalculate the three-phase target and endgame-only ceiling. The SES files used for the original digest check remain on the PC.

## The three phases in the target

The plan's 3× target counts **endgame + repair + cleanup**. #73 also published a five-phase figure including both second chances. The table below sums the three phase times *within each run*, then gives the median [minimum–maximum] across the three rounds before #82. Router JSON distinguishes `cleanup` from `cleanup second chance`. Values shown as 0.0000 s round to four decimal places.

| Demo | 1 thread, three phases (s) | 8 threads, three phases (s) | 8 threads, endgame (s) | 8 threads, clean-up (s) |
| --- | --- | --- | --- | --- |
| StickHub | 0.1336 [0.1279–0.1407] | 0.1317 [0.1272–0.1663] | 0.0005 [0.0004–0.0006] | 0.0836 [0.0806–0.1046] |
| complex_hierarchy | 0.0232 [0.0218–0.0362] | 0.0216 [0.0214–0.0356] | 0.0001 [0.0001–0.0001] | 0.0216 [0.0213–0.0354] |
| ecc83-pp | 0.0000 [0.0000–0.0000] | 0.0000 [0.0000–0.0000] | 0.0000 [0.0000–0.0000] | 0.0000 [0.0000–0.0000] |
| interf_u | 3.4689 [3.4161–4.6911] | 2.8829 [2.8807–4.0740] | 0.2861 [0.2798–0.4142] | 0.5002 [0.4818–0.7327] |
| coldfire | 14.0236 [13.9388–14.6466] | 12.9948 [12.6879–13.7019] | 1.2031 [1.1118–1.2082] | 2.0824 [2.0757–2.2587] |
| multichannel_mixer | 0.0951 [0.0879–0.0994] | 0.0903 [0.0869–0.0945] | 0.0001 [0.0001–0.0001] | 0.0859 [0.0826–0.0900] |
| pic_programmer | 0.0408 [0.0402–0.0410] | 0.0449 [0.0393–0.0469] | 0.0052 [0.0047–0.0059] | 0.0396 [0.0346–0.0410] |
| video | 20.6321 [20.1493–20.8749] | 20.3767 [20.2119–20.9224] | 9.5422 [9.5246–10.0514] | 10.8345 [10.6873–10.8710] |

Holding the measured repair and clean-up times fixed and assigning endgame zero seconds gives the following arithmetic ceiling. This calculation concerns an endgame-only change on these historical inputs. It excludes secondary effects on later work, and assumes zero replay and scheduling cost.

| Demo | 1-thread median (s) | 3× target (s) | 8-thread repair + clean-up (s), if endgame free | Ceiling from free endgame alone |
| --- | --- | --- | --- | --- |
| coldfire | 14.024 | 4.675 | 11.787 [11.576–12.499] | 1.19× |
| video | 20.632 | 6.877 | 10.835 [10.687–10.871] | 1.90× |

## Residual serial share after #82

Five rounds, eight threads, three demos. Both phases still ran on the routing thread. Ratios below use each run's own phase sum and router seconds before taking the median and range. The fifth phase in the denominator is the second chance after clean-up.

| Demo | Variant | Endgame (s) | Clean-up (s) | Endgame + clean-up / five phases (%) | Endgame + clean-up / router (%) |
| --- | --- | --- | --- | --- | --- |
| interf_u | main8 | 0.36 [0.29–0.47] | 0.63 [0.56–0.71] | 16.3 [15.8–17.4] | 10.3 [10.0–10.9] |
| interf_u | br8off | 0.33 [0.32–0.45] | 0.54 [0.54–0.75] | 16.8 [15.5–17.1] | 10.7 [9.7–11.3] |
| interf_u | br8 | 0.36 [0.30–0.44] | 0.57 [0.50–0.68] | 21.0 [18.6–21.3] | 11.9 [10.9–12.4] |
| coldfire | main8 | 1.43 [1.20–1.59] | 2.01 [1.98–2.37] | 15.5 [15.0–16.4] | 8.2 [7.9–8.7] |
| coldfire | br8off | 1.40 [1.16–1.58] | 2.08 [1.80–2.38] | 15.5 [14.9–15.7] | 8.2 [8.1–8.3] |
| coldfire | br8 | 1.50 [1.31–1.69] | 2.05 [1.87–2.42] | 19.1 [17.3–20.8] | 9.0 [8.5–10.1] |
| video | main8 | 11.44 [11.30–13.23] | 11.73 [10.08–13.74] | 47.5 [44.7–47.6] | 16.6 [15.5–17.4] |
| video | br8off | 12.00 [11.10–12.88] | 12.64 [12.13–14.36] | 47.5 [45.8–48.5] | 17.3 [16.7–17.5] |
| video | br8 | 11.95 [11.57–13.89] | 12.96 [11.41–13.77] | 54.0 [53.4–55.6] | 18.1 [17.7–19.0] |

## How large is a unit?

The after-#82 phase counts below are stable in all five `br8` rounds. One net can issue several A* searches. The endgame note counts iterations that select a conflicting net and the successful seeded reroutes. The clean-up note counts accepted changes. Neither gives the ordered attempts, the cost of a rejected attempt, or the overlap with another candidate.

| Demo | Phase | Searches | Expansions | Expansions/search (mean) | Outcome in router notes |
| --- | --- | --- | --- | --- | --- |
| interf_u | endgame | 105 | 2268689 | 21607 | 25 conflicting nets were rerouted without sharing after negotiation (6 kept their clean connections) |
| interf_u | cleanup | 213 | 4019045 | 18869 | clean-up rerouted 17 nets, removing 19 vias |
| coldfire | endgame | 224 | 7604036 | 33947 | 58 conflicting nets were rerouted without sharing after negotiation (18 kept their clean connections) |
| coldfire | cleanup | 733 | 9410326 | 12838 | clean-up rerouted 42 nets, removing 22 vias |
| video | endgame | 1033 | 58963135 | 57080 | 192 conflicting nets were rerouted without sharing after negotiation (95 kept their clean connections) |
| video | cleanup | 2136 | 51528215 | 24124 | clean-up rerouted 120 nets, removing 73 vias |

All 45 after-#82 reports have an empty `top_searches` list. A separate [video profile at `54edc04`](../2026-11-22_video-single-thread/README.md) kept the 50 most expensive A* searches across the whole run. Six of the 16 endgame entries used the whole 4,068,545-cell window (11,321,789 expansions). Five of the 11 clean-up entries did so (8,196,257 expansions). Those are lower bounds on recorded work with a whole-board window. A search window does not show the cells actually read or where a valid clipped alternative exists. The sample omits cheaper searches and supplies no order among candidate nets.

## Discarded work and cancellation

The table uses #73's per-phase speculation counters from the five `br8` rounds after #82. Wasted work includes cancelled units and unused calls in a replay log. Scheduled minus taken includes work dropped in the queue. Neither counter measures cancellation latency. Endgame and clean-up scheduled zero speculative units in these runs.

| Demo | Phase | Units scheduled | Units taken | Replayed expansions (M) | Discarded expansions (M) |
| --- | --- | --- | --- | --- | --- |
| interf_u | second chance | 45 [45–45] | 21 [21–21] | 8.40 [8.40–8.40] | 2.21 [1.51–2.30] |
| interf_u | repair | 38 [38–38] | 5 [5–5] | 5.23 [5.23–5.23] | 38.61 [37.91–39.61] |
| interf_u | cleanup second chance | 10 [10–10] | 2 [2–2] | 0.51 [0.51–0.51] | 2.10 [1.73–2.13] |
| coldfire | second chance | 118 [118–118] | 49 [49–49] | 24.92 [24.92–24.92] | 14.05 [10.21–17.22] |
| coldfire | repair | 47 [47–47] | 31 [31–31] | 13.58 [13.58–13.58] | 16.66 [16.57–17.01] |
| coldfire | cleanup second chance | 30 [30–30] | 13 [13–13] | 7.68 [7.68–7.68] | 14.67 [14.25–15.30] |
| video | second chance | 360 [360–360] | 190 [190–190] | 79.47 [79.47–79.47] | 28.69 [27.03–30.92] |
| video | repair | 0 [0–0] | 0 [0–0] | 0.00 [0.00–0.00] | 0.00 [0.00–0.00] |
| video | cleanup second chance | 0 [0–0] | 0 [0–0] | 0.00 [0.00–0.00] | 0.00 [0.00–0.00] |

On interf_u the repair crew discarded a median 38.61 M expansions while the committed repair phase charged 17.33 M. Reusing that policy for another phase has a real CPU cost. The committed budget counts replay in order. An in-flight replica polls its task's cancellation bit at 1,024-expansion intervals in the A* loop. Setup, synchronization and teardown are outside that bound. A cancelled search, a build abandoned at shutdown and a user cancelling a run are three different events.

## Worker scratch and replica construction

The first two columns use five `br8` rounds after #82. The array sizes are identical across those rounds. `finish_profile` reads the master router's page pool. `nodes` and `sites` are grid-sized per-context arrays, so (bytes / blocks) for each gives their combined cost per initialized search context. The two right-hand columns give the master's aggregate lazy occupancy memo and forbid allocations. A worker may need additional heap, vectors, maps and copies of net state.

| Demo | Replicas built | Summed build seconds | Nodes + sites / context (MiB) | Nodes / sites blocks | class_occ total (MiB) / blocks | forbid total (MiB) / blocks |
| --- | --- | --- | --- | --- | --- | --- |
| interf_u | 7 [7–7] | 0.51 [0.39–0.55] | 19.2 | 7 / 7 | 7.7 / 1 | 3.8 / 1 |
| coldfire | 7 [7–7] | 14.47 [3.04–29.16] | 138.9 | 8 / 8 | 123.5 / 2 | 30.9 / 1 |
| video | 3 [3–3] | 5.48 [1.77–9.31] | 279.4 | 4 / 4 | 496.6 / 4 | 62.1 / 1 |

The five smaller demos in the earlier eight-demo sweep built zero replicas in every `br8` round. Replica build seconds are summed across concurrent workers, including construction and preparation. A long build may finish before the master needs the result. The reports give neither time blocked in `spec_report` nor bytes allocated by each replica. The earlier, separately sampled process peaks were 6,465 MiB vs 2,727 MiB on video and 6,878 MiB vs 1,835 MiB on coldfire (auto-width vs main). Those process peaks include private allocations outside the master's page pool.

The earlier single-thread branch reports provide a closer proxy for one replica. These are the master's named page allocations in all three `br1` rounds. Static layout includes `static_cell`, `no_via`, `edge_slot` and `class_slot`. Static-answer caches include `edge_val`, `class_edge` and `class_disk`, which are populated lazily. Private search arrays include `nodes`, `sites`, `class_occ` and `forbid`. The remainder includes occupancy, history and stamping. Layout and caches together are a minority on all three boards. Other allocations and each replica's actual high-water usage still need attribution before deciding how much memory sharing would save.

| Demo | Static layout (MiB) | Static-answer caches (MiB) | Private search arrays (MiB) | Other page arrays (MiB) | Total (MiB) | Layout + caches (%) |
| --- | --- | --- | --- | --- | --- | --- |
| interf_u | 12.0 | 19.0 | 30.7 | 10.6 | 72.3 | 42.9 |
| coldfire | 94.6 | 149.9 | 231.6 | 77.2 | 553.2 | 44.2 |
| video | 190.1 | 208.6 | 465.6 | 155.2 | 1019.6 | 39.1 |

## Candidate and measurement handoff

1. **Endgame.** `settle_conflicts` selects the fewest connections, then the most conflicts, then the first net in the fixed order. After rip-up the master refreshes neighbouring counts. Each accepted route, trim or removal changes the state on which the next choice depends. The bounded candidate to trace first is the *whole-net fallback for the same selected net*. It could run on one replica beside a seeded attempt. Its result is needed only when the seeded attempt rejects. The replica could start at seed launch and continue through stamping, conflict validation and rollback. The available head start ends when the master launches the whole-net fallback. A seedless net offers no pair. The reports do not say which failed seeded attempts reached the fallback, or what either branch cost. The existing two-branch opportunity alone cannot provide 3× on these measurements.
2. **Clean-up.** The fixed net order makes one later candidate plausible. A committed improvement changes copper and nearby conflict counts. Each worker must see the tripled via cost, the right occupancy, clearance margin and budget. An old net bounding box alone cannot validate new copper or everything the search read. Record eligible and rejected nets as well as successes, the old and proposed touch boxes including clearance, and every serial invalidation. Recall that cancelling a unit can leave work to drain.
3. **Next diagnostic capture.** The commands below record three rotated trace/off rounds per board at eight threads with `--large-pages --speculate 0`. Record per-call expansions and decisions alongside durations, actual serial clean-up changes, and the existing crews’ copy, drain and memory costs. See the field definitions below for the scope of each observation. The speed of a future worker still requires a separate comparison.
4. **Decision from the trace.** For a seeded rejection followed by a fallback, sum `min(seed launch to fallback launch, fallback route duration)` for those selections. Every other selection contributes zero. Compare that optimistic saving with observed copy/sync, excess work, and wall time on the critical path. Only if useful pairs remain, try one replica and one outstanding fallback. The master owns serial selection, conflict and eligibility checks, stamps and budget charging. Discard a mismatched snapshot or stopped log and run the serial path. Test a winning seed, a rejected seed, overlapping copper and margin, a mid-unit cancel with a deterministic barrier, and an exact budget boundary. Compare 1/2/8-thread sessions, logical expansions, stop net, self-check counts and copper connectivity, including the sanitizer jobs.
5. **PC qualification if a prototype advances.** Run the eight demos and 21 KRT boards serially on the PC, one router process at a time. Compare main at 1 and 8 threads, and candidate at 1 and 8 threads with the feature enabled and a candidate-off control at 8. Fix the compiler, inputs, rules and all other options. Use `tools/ab_bench.py --rounds 3 --require-identical` or more rotated interleaved rounds, with `--large-pages` for every variant. Preserve per-run reports and compare sessions, expansions, ordinal of the budget cutoff, routed counts, KiCad DRC and peak private memory. Report each board's median and range for endgame, repair, clean-up, their three-phase sum, both second chances separately and total router time. Compare coldfire and video against the 3× target using the candidate's 1-thread time divided by its 8-thread time. Preserve the 21 named board identities and their project rules through export. Use the KRT main control for its known DRC exceptions.

The historical study above reused saved reports. The endgame trace below was added subsequently.

## Run the 29-board residual phase capture on Lee's PC

Run in the reserved PC slot, in a Visual Studio Developer PowerShell with CMake and Ninja on PATH. Start at this branch's repository root. These commands build the observed router outside the checkout, export each of the eight KiCad demos and 21 original corpus boards once using KiCad's Python, and reuse each DSN and its source project's rules in all six runs. The two variants use the same binary, eight threads and #73's opt-in late-phase policy. Only `trace` enables `--profile-residual`, covering endgame, clean-up and the existing second-chance/repair crew in the same runs. The harness rotates variant order, reverses board order between rounds, and runs one router at a time.

```powershell
$ErrorActionPreference = 'Stop'
$kiPython = 'C:\Program Files\KiCad\10.0\bin\python.exe'
$revision = git rev-parse HEAD
$run = "D:\hr-endgame-$($revision.Substring(0,8))-$(Get-Date -Format yyyyMMdd-HHmmss)"
$build = Join-Path $run 'build'
$sweep = Join-Path $run 'ab'
$corpus = Get-Content -Raw bench/corpus/krt/corpus.json | ConvertFrom-Json
$boards = @($corpus.boards | ForEach-Object { (Resolve-Path (Join-Path 'bench/corpus/krt' $_.file)).Path })
& $kiPython -c "import sys; sys.path.insert(0,'tools'); import bench; assert len(bench.demo_boards()) == 8"
if ($LASTEXITCODE -ne 0 -or $boards.Count -ne 21) { throw 'Expected 8 demos and 21 corpus boards' }
cmake -S . -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release '-DCMAKE_CXX_COMPILER=C:/Program Files/LLVM/bin/clang++.exe' -DCMAKE_CXX_FLAGS=-D_CRT_SECURE_NO_WARNINGS -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF
if ($LASTEXITCODE -ne 0) { throw 'Configure failed' }
cmake --build $build
if ($LASTEXITCODE -ne 0) { throw 'Build failed' }
$exe = Join-Path $build 'hyperroute.exe'
$revision | Set-Content (Join-Path $run 'revision.txt')
Get-CimInstance Win32_Processor | Select-Object Name,NumberOfCores,NumberOfLogicalProcessors | Out-File (Join-Path $run 'processor.txt')
& 'C:/Program Files/LLVM/bin/clang++.exe' --version | Out-File (Join-Path $run 'compiler.txt')
Get-FileHash $exe | Out-File (Join-Path $run 'binary-hash.txt')
& $kiPython tools/ab_bench.py --variant "off=$exe" --variant "trace=${exe}::--profile-residual" --demos --out $sweep --rounds 3 --require-identical @boards -- --threads 8 --large-pages --speculate 0
if ($LASTEXITCODE -ne 0) { throw 'Incomplete run or trace/off mismatch; see ab/summary.json' }
& $kiPython tools/endgame_overlap.py --require-residual $sweep | Set-Content -Encoding utf8 (Join-Path $run 'overlap.json')
if ($LASTEXITCODE -ne 0) { throw 'Invalid overlap capture' }
```

**Recorded.** The endgame array is in selection order. It records the selected net index, whether it had a clean seed, each route call's elapsed nanoseconds and fine plus coarse expansions, and which state survived. A null call was skipped. A zero is a measurement. Each route-call timer stops before stamping and validation. On a rejected seed followed by a whole-net fallback, `seed_to_fallback_ns` measures start to start on the same steady clock, including the master’s stamp, clash check and rollback. It is null when either call is absent. Trim and removal issue no route call. The summarizer checks A/B equality and per-phase work, then matches the ordered net indices, seed availability, outcome, call presence and per-call expansions for each board across trace rounds before pooling their timings. A stopped run is excluded from a full-run estimate by failing the capture.

**Calculated.** For a selection with both calls, the seeded route was rejected before the whole-net fallback ran. For each such selection, `ideal_overlap_upper_ns` uses the smaller of the launch-to-launch interval and the fallback route duration. If a seed takes 1 ms, rejection takes 9 ms and the fallback takes 10 ms, the ideal saving is 10 ms. The separate `route_only_overlap_ns` is 1 ms. Only the launch-to-launch estimate enters the board’s median and range. This assumes simultaneous starts, serial call durations and free cancellation, preparation and replay. A winning seed contributes zero possible saving even though a future speculative fallback could consume CPU. No fallback was launched concurrently in this experiment.

**Functional fixture.** The [first synthetic CI probe](https://github.com/lfarrand/hyperroute/actions/runs/45269188347) exhausted 48 inputs without a rejected seed followed by a fallback. The [targeted probe](https://github.com/lfarrand/hyperroute/actions/runs/45281203175) found one on case 13. Its input is pinned in `tests/fixtures/rejected-seed.dsn`. On this board the selected net T rejected its seeded route (19,750 expansions), kept the whole-net fallback (19,779 expansions), and both nets finished connected. The fixture exercises the branch and JSON representation in CI. The 29-board PC capture is still needed to measure how often this happens and what it costs on those boards.

**Serial clean-up.** `cleanup_choices` records each visited net in order and its incoming revision (the number of prior clean-up commits). Empty routes, via-free routes and routes already in conflict have separate skip reasons. An attempted route records old and proposed via counts, grid lengths and connected counts, widened copper boxes, the union of the fine A* search windows, route time and expansions. The outcome distinguishes a commit, lost connections, no improvement, and a newly introduced conflict. On rejection, `rollback_ns` covers removal of proposed copper, restoration of the saved route and stamps, and restoration of the affected neighbours' conflict counts. Times are measured on the master. The boxes are grid-cell bounds, with x1 < x0 denoting empty. A search window omits other state the router reads; it cannot certify independence.

The summarizer checks the order, decisions, geometry and expansion counts before combining rounds. `modeled_one_ahead` considers pairs of successive eligible attempts in the observed serial trace, ignoring skipped nets. If the predecessor commits, a worker which started the next attempt on the preceding whole-board revision would have a stale snapshot. This counts possible invalidations under that rule. The summarizer also counts how often the preceding commit’s old or proposed widened copper box intersects the next eligible net’s recorded fine-search window. That window was observed after the commit. Eligibility before a hypothetical worker starts, actual stale work, replay costs and local spatial independence were not observed.

**Existing speculation crew.** `work.crew_profile` records the workers actually started by the second-chance/repair policy. Per-worker prepare time ends before taking the crew mutex. Sync time sums successful copies after acquiring the master state lock. The final wait starts under the crew mutex and ends when all surviving workers are idle. It is zero if they already were idle. `preparing_at_final_wait` counts surviving workers that had neither taken a unit nor become idle at the predicate check. The wait excludes mutex acquisition, report serialization, joins and destruction. `phase_drain_sum_ns` separately sums exposed master waits for discarded tasks to drain at phase boundaries. First discard requests are classified as queued, active (including syncing), or already finished. The active-cancel time is summed from request until the unit is marked done under the mutex; this can include scheduling delay and does not identify the instant A* noticed the cancel. Per-phase wasted expansions remain in the report. Counts and durations for these workers may vary across rounds; they are retained individually.

With `--large-pages`, each started slot keeps its own peak simultaneous requested bytes for allocations tracked by its page pool, including fallback to ordinary pages and work on replicas subsequently retired. Each named array has an independent peak. Their peaks can occur at different times and must not be added to estimate simultaneous usage. This omits small untracked blocks, non-pool allocations (including the board copy, heaps, net state and replay logs), page rounding and other runtime overhead. `process_peak_private_bytes` is Windows' process-wide peak commit charge observed after the final crew wait, or null if unavailable. It cannot be apportioned to workers. With no crew the replica list is empty; with page tracking off the per-replica byte fields are absent.

**Decision criteria at staging.** Use the raw reports and per-round results in `overlap.json` to compare possible endgame savings against all three target phases, and to decide which clean-up candidates merit a trial. Existing crew costs describe an implemented worker on other phases. Actual costs for a new endgame or clean-up replica, its cancellations and its net speed-up still require a prototype and a fresh PC comparison.
