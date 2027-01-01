# Where the time goes

## StudyPC workloads on 31 December 2026

At `42e19c128` the default pass took **465.71 s** for 29 boards with zero new
DRC violations. The [suite totals and source records](BENCHMARKS.md#studypc-on-31-december-2026)
cover all 29. The comparisons here are narrower screens. StudyPC used Windows 11
Pro, Ryzen 9 9950X3D2, Radeon RX 9070 XT, ordinary pages, AC power and KiCad
10.0.9. The exclusive slots ran sequentially. Windows background services
remained active. No A/B estimate comes from dividing two history records.

![Selected workload ratios, including the cost of turning on corridor profiling](graphs/studypc-workloads.svg)

### Slots 1 to 4 in detail

The time columns give **median [min..max] in ms** and spread (range divided by
median). Each arm discarded a warm-up. The `video` pair has three interleaved
rounds. The other pairs have five. Ratios divide reference by candidate.

| Slot · operation | Reference | Candidate | Ratio |
|---|---:|---:|---:|
| 1 · 100,000 elements, 100 transient points, fresh SPICE vs prepared with 16 workers | 8,045.88 [7,853.29..8,260.29] 5.06% | 764.78 [743.29..775.49] 4.21% | 10.52× |
| 2 · `video`, default vs `--profile-corridors` | 107,491.8 [105,812.5..108,247.4] 2.27% | 123,391.1 [122,309.0..124,394.5] 1.69% | 0.87× |
| 3 · 2 million 16-box compactions, scalar vs AVX-512 | 165.72 [160.80..166.52] 3.5% | 16.84 [15.83..18.20] 14.1% | 9.84× |
| 3 · 16k × 4k capsules, CPU vs Vulkan ray queries | 6,807.11 [6,641.73..6,954.22] 4.6% | 378.09 [365.77..386.33] 5.4% | 18.00× |
| 3 · 256 × 256 × 4 zero-copy wave ring, CPU vs resident HIP | 740.07 [734.85..747.30] 1.7% | 43.68 [40.68..45.39] 10.8% | 16.94× |
| 3 · 512 × 512 × 4 exact raster, CPU vs HIP | 161.94 [157.75..176.46] 11.6% | 17.42 [17.22..17.97] 4.3% | 9.30× |
| 4 · 2,000 parts, 400 heat sources, 20 iterations, 1 vs 16 threads | 7,413.96 [7,335.46..8,415.37] 14.57% | 737.49 [730.30..743.38] 1.77% | 10.05× |

**Slot 1.** Reusing the prepared circuit avoids parsing it at each point.
Preparation is included. The one-worker prepared run already reached 9.075×.
On the separate 100,000-node, 100-step solver probe Vulkan reached only 0.267×
relative to 16 CPU workers. On the large field grid, AVX2 reached 1.485× and
Vulkan 0.083× relative to scalar.

**Slot 2.** The corridor logger preserved all eight demo sessions and expansion
counts. Six demos showed 6.03–22.33% overhead and the other two were unresolved.
Repair was the largest phase on each of the five profiled boards. The static
distance bound cut negotiation expansions to 20.8% of baseline on `ecc83-pp`
and 23.6% on `StickHub`. The `tigard` observation (39.9%) had only one run.
`splitflap_driver` timed out at 180 s. Recheck the overhead and the missing
hardware counters before considering wider use.

**Slot 3.** AVX-512 also reached 2.75× for exact copper queries. A* neighbour
evaluation and pinning `coldfire` to one CCD were unresolved. GPU work used
standalone probes. The shared CLI fell back to CPU for independent-set selection
and escape macros. HIP ran on the discrete GPU after initialization. Clearance
used Vulkan because the HIP BVH loader needs POSIX. The GPU missed none of the
2,956 capsule violations, but the HIP Dijkstra table took longer (0.34×).
The Studio Vulkan render at 2048 × 1400 and 256 samples/pixel took 2.884 s
[2.819..2.906], spread 3.02%. All five pixel hashes matched. The CPU reference
at that size used 16 samples/pixel, so there is no equal-work ratio.

### Slot 4 routing choices

Item 95 compared default wide batches with `--no-wide-batch` in three
alternating rounds. Both arms added zero DRC violations. The faster arm
sometimes left more opens. Each delta below is default minus disabled.

| Board | Disabled median ms | Default median ms | Disabled ÷ default | Connection delta |
|---|---:|---:|---:|---:|
| StickHub | 1,717.8 | 1,977.1 | 0.87× | −1 |
| interf_u | 5,664.9 | 3,146.9 | 1.80× | +1 |
| coldfire | 41,711.1 | 28,802.9 | 1.45× | 0 |
| glasgow_revC | 49,608.5 | 26,304.3 | 1.89× | −7 |
| orangecrab_ext_pll | 30,662.8 | 17,819.4 | 1.72× | −5 |
| ulx3s | 91,872.5 | 20,781.1 | 4.42× | −14 |

The five faster results span 1.45× to 4.42×. `StickHub` was slower.
Separately, eight shards accelerated coarse-table construction by 1.55×
and 1.78× on two `video` grids. This is a kernel measurement.

Item 94 recovered eight connections on `orangecrab_ext_pll`, four on
`glasgow_revC` and one each on `StickHub` and `ulx3s`. The two other counts
held. Item 135 used 3.21–8.11 times the default wall time on seven demos for
no net connection gain. Both options remain off by default.

### Slot 4 large boards and interactive work

Item 232 used 16 threads and a 60 s router limit on each Antmicro board.
Five runs stopped early. Process wall time includes work outside that limit.

| Board | Connected | Wall s | Peak MiB | Stopped early | New DRC |
|---|---:|---:|---:|---|---:|
| jetson-agx-thor-baseboard | 2,696/3,462 | 67.55 | 6,262.3 | yes | 0 |
| k410t-devboard | 2,291/3,231 | 66.69 | 4,980.4 | yes | 0 |
| lpddr4-test-board | 1,328/1,331 | 54.46 | 3,931.0 | no | 0 |
| polarfire-som | 1,523/1,667 | 62.94 | 4,122.8 | yes | 199 |
| data-center-rdimm-ddr4-tester | 1,624/2,209 | 63.98 | 4,651.9 | yes | 0 |
| data-center-rdimm-ddr5-tester | 2,134/2,544 | 64.77 | 4,262.2 | yes | 0 |

KiCad counted 11,596/14,444 across the six. **All 199 new errors were
`drill_out_of_range`** on `polarfire-som`. Through-vias had a 0.1000 mm drill
where the project required at least 0.1500 mm. Respect the project minimum
and repeat the round trip before treating the board as clean.

The item 745 burst and sequential shove replay ranges overlapped. Item 819
restored 32 MiB of slot 0 from NVMe in 129.68 ms [123.81..144.62], spread
16.04%. All five met 200 ms. At 64 MiB the median rose to 259.32 ms.
The item 958 change ribbon took 1.068 and 3.494 ms on its two inputs.
These are isolated operations. The results do not measure a live AI session.

## Tiled video scaling

![Input connections and peak resident memory by tile count on ub-4](graphs/video-scaling.svg)

Item 294 (`3b0194803`, router `2829a362`) used Linux x86-64 on `ub-4` with a
swap-free 10 GiB limit. Each size ran once with one thread and twice with four.
All three session hashes and counts agreed per size. The router verifier
reported no violations. The study did not perform KiCad round trips.

| Tiles | Connected / input | Pitch µm | Peak MiB, 1 thread | Higher peak MiB, 4 threads |
|---:|---:|---:|---:|---:|
| 1× | 1,434/1,458 | 90.714 | 1,479.16 | 3,823.10 |
| 2× | 2,774/2,916 | 90.714 | 3,199.71 | 5,226.04 |
| 4× | 5,650/5,832 | 102.500 | 4,577.40 | 7,055.02 |
| 8× | 11,197/11,664 | 135.887 | 5,254.13 | 8,414.98 |
| 16× | 22,502/23,328 | 192.276 | 5,435.98 | 9,077.97 |
| 32× | 44,996/46,656 | 272.144 | 5,910.70 | 9,124.14 |

The cell limit held the grid near 58.9 million cells from 8× onward by
increasing pitch. Memory growth at fixed resolution remains unmeasured.
For a power fit to the six sizes, `cleanup` had the steepest growth.
Its exponent α was 1.206 for expansions, 1.243 for four-thread elapsed time
and 1.350 for single-thread elapsed time. These Linux fits guide further
profiling. They do not predict StudyPC performance.

## Historical profiles

The original 2-core VM profiles below predate the PC timing protocol.
Use the named machine and date for each later experiment. Expansion counts
can be compared across machines for the same build, inputs and settings.

The profile of the router, first measured for plan item 3 and measured again for plan item 22 so
that the speed items after it have today's numbers to move. Measured 2026-11-19 at commit
`f8c6c7b` (the two commits since, `d7fbd49` and `1be83dc`, changed no file under `src/` or
`include/`, so the router is the same) on the 2-core x86-64 VM (Intel Xeon at 2.10 GHz) with KiCad 10.0.8, all threads, no time limit, pours stripped. The router is a Release build (GCC, `-O3`) of sources identical to
that commit's. The 8 demos are the boards of record 0012 in
[BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md); StickHub-rules and interf_u-rules come from
`tools/rule_corpus.py` and are **synthetic**: KiCad's demos with a POWER and an HV class and their
custom rules added by the generator. Wherever this page names them, in text or in a table, it
means those generated boards; they are not evidence about any real board. The ten boards were routed one after another in one job, under a machine
lock that excluded other builds and routing; light editing sessions were present. The load
average stayed between 0.9 and 1.4 through the job.

Since plan item 25 (2026-11-19) the generator places the high-voltage class elsewhere on
StickHub. The synthetic StickHub-rules of this page is the board now written by
`tools/rule_corpus.py --sealed` and called **StickHub-rules-sealed** (synthetic too): re-run for item 25 at
`f8c6c7b`, it took the same 16,362,627 expansions (248.4 s). interf_u-rules is unchanged. The new
synthetic StickHub-rules is in the `rule-corpus` series of the history page.

**What changed since item 3 (commit `8770370`), and what did not:**

- **The work did not change.** Every board's expansions, routed count and vias equal record
  0012's, phase by phase, and the two rules boards expand exactly what item 3 measured
  (16,362,627 and 72,284,936). Items 4, 6 and 8 landed in between; none moved a count. So every
  expansion count, batch count, share of expansions and search in this page is as it was.
- **The seconds changed, because of item 8** (the A* layout and open list). The 8 demos take
  956 s of router time against 1,282 s; video 665 s against 916 s (1.38x), coldfire 251 s
  against 313 s (1.25x), interf_u 25.3 s against 34.3 s (1.36x). Not interleaved with the old
  build, so allow about 10% either way: record 0012 measured this same routing at 887 s (video
  627 s, coldfire 221 s) earlier the same day, and another session's run of the demos just before
  this one gave coldfire 244 s and video 669 s.
- **The high-clearance board did not get faster.** StickHub-rules takes 246.9 s against 250.4 s
  (1.01x), and interf_u-rules 76.1 s against 86.5 s (1.14x). Item 8 made the A* loop cheaper; on
  StickHub-rules the time is in the exact clearance checks, which it did not touch. That is
  plan item 10's case, now measured rather than supposed.
- New in this page: the cost per expansion, per board and per phase; the rules boards in the
  parallel table; the 1-thread run of video.

How to get these numbers for any board:

- `hyperroute ... -v` ends with the phase table; `--report FILE` has it as `phases`, with the
  work outside A* as `work` (see the README's `--report` row).
- `--profile-searches N` lists the N searches that expanded the most nodes (`top_searches`).
- `tools/bench.py` records each round-trip stage (`stages`) and prints a stage table;
  `--threads 1,2,4,8,16` sweeps one board over thread counts.
- `tools/bench_history.py record` keeps both in the history (schema 2).

This page's run was `tools/bench.py --router hyperroute --demos StickHub-rules.kicad_pcb
interf_u-rules.kicad_pcb -- --profile-searches 10`: the search list costs one comparison per
search, and the expansions equal those of record 0012, which ran without it.

Expansions are the measure the CI gate holds; seconds inform. The phases partition the run, so
their expansions add up to the report's total (tested, and checked again on these ten runs), and
every count here is the same for any thread count (tested). Wall times are for 2 threads on this
VM. No routing changed, so this measurement has no record in the benchmark history.

## Pre-run resource estimates (item 123)

`estimate_route_resources` takes the board after project rules and the same `RouterOptions`
as the route. It plans the nets and uses the router's grid calculation, including automatic
pitch, pad alignment and the cell limit. It stops before the cell arrays, stamps and search.
The connection count is the router's count of on-board tree edges or fan-outs. KiCad counts
fewer on five boards. No routing time, expansion count or other result is an input.

[The time calibration](../bench/sweeps/2026-12-28_item123-estimate/README.md) uses
`pc/0038` and `krt-boards/0032` at `7684f17`. Both ran on StudyPC under WSL2 with
ordinary pages, 16 requested threads and the PC in use. The log fit uses a constant,
log(1 + connections/16) and log(1 + cells/100000). The second lowest and second highest
log residuals set the limits, rounded outwards to 0.001. The interval includes 27/29
recorded wall times. The misses are `multichannel_mixer-unrouted` and `fb_t2q_fresh`.
The original phase memory fit stays in that record for comparison.

[The process peak check](../bench/sweeps/2026-12-28_item292-memory-estimate-check/README.md)
uses 38 ordinary-page runs on StudyPC. The six large boards use the published 15-second
limit. All three tiled video runs and all 29 public runs have no time limit. The estimates
span 101.83% to 121.96% of the measured process peaks on this sample. The point
uses grid, index and worker array sizes, the router's scratch planner and a fit for
lazy allocation and retained search queues. The lower figure shows the grid, index and
two search identity tables. The upper figure adds the cost of eight direction values
per cell and one flood generation array per worker to the point. These are planning
figures. Do not use them to admit or reject a job. Allocation and worker use can vary.

Run `python3 tools/fit_estimate.py` to reproduce the original fit and check the recorded
points against peak RSS. The `[estimate]` test also evaluates the compiled memory model
on the stored pre-route inputs. The comparisons use unrounded process bytes. No result
here measures a change in speed.

The time fit covers 80,802 to 16,274,180 cells, 2 to 10 layers and 0 to 1,458
connections. A value outside those limits, a fixed pitch, a time limit, extra replicas, large pages,
disabling escape planning, a changed scratch budget or an explicit thread count other than 16
sets the out-of-domain flag. The default thread setting uses the StudyPC reference.
A board without connections also has low confidence.

The input table records one call per board on StudyPC (MSVC Release, PC in use).
Export with KiCad 10.0.9 `pcbnew` and `tools/kicad_roundtrip.py`'s `prepare`, apply
`project_rules`, read the DSN, then time only the library call with a steady clock.
The Windows exports have different DSN hashes from the WSL2 records. All grid dimensions
match the grid table at `057199bc2` and all connection counts match the
[item 94 ledger](../bench/sweeps/2026-12-19_item94-escape-lanes/results.json).
The library check excludes CLI startup and parsing. Check end-to-end time separately
in an exclusive PC slot when the CLI is connected.

## The three questions

**Which phase dominates on coldfire and on video?** Negotiation, on both, but only about half:

| board | router (s) | negotiation | endgame | second chance | repair | clean-up |
|---|---|---|---|---|---|---|
| coldfire | 251 | 109 s, 52% of expansions | 10 s, 5% | 87 s, 28% | 11 s, 2% | 33 s, 13% |
| video | 665 | 330 s, 53% | 135 s, 21% | 149 s, 17% | 0 s, 0% | 49 s, 9% |

"Second chance" is both of its runs: after the endgame and after clean-up. Setup and static
build take under 2 s; export, smoothing and verify under 0.1 s. After negotiation, the work is
second chance and clean-up on coldfire, and the endgame and second chance on video, where repair
finds its work budget already spent. On video, 50% of the time is after negotiation (333 s), and
on coldfire 56% (141 s), so speeding up negotiation alone cannot take either below about half
its time. The shares are item 3's; item 8 sped every phase up by about the same factor (video:
negotiation 1.35x, endgame 1.40x, second chance 1.39x, clean-up 1.50x; coldfire: 1.29x, 1.26x,
1.24x, 1.20x, and repair 1.06x).

**What fraction of negotiation ran in parallel?** Little, because batches are small. These
counts do not depend on the machine and equal item 3's; the two rules boards are new here:

| board | passes | batches | mean nets per batch | expansions in batches of 2+ nets |
|---|---|---|---|---|
| video | 18 | 3,034 | 1.43 | 24% |
| coldfire | 20 | 1,336 | 1.26 | 5% |
| interf_u | 17 | 717 | 1.24 | 17% |
| StickHub | 40 | 393 | 1.10 | 4% |
| multichannel | 11 | 114 | 1.79 | 13% |
| complex_hierarchy | 9 | 70 | 1.80 | 12% |
| pic_programmer | 17 | 111 | 1.24 | 2% |
| StickHub-rules (synthetic) | 15 | 262 | 1.19 | 7% |
| interf_u-rules (synthetic) | 22 | 873 | 1.25 | 9% |

A batch takes up to 32 nets whose windows don't overlap, scanning at most 256 nets ahead, so on a
dense board nearly every batch holds one net. No net failed in its window and had to be rerouted
alone (0 on all ten). With unlimited threads, negotiation on video could be at most 1/(1 - 0.24) =
1.3x faster, and coldfire's 1.06x; the whole run less. The thread sweep agrees: interf_u at 1 and
2 threads took 25.3 s and 24.4 s (1.04x), with identical expansions and a byte-identical session.
Item 12's 5x at 8 threads needs batches of many nets, which needs a different grouping, not more
threads.

**What share of an end-to-end run on a small board is KiCad?** On the small demos, most of it.
The end-to-end run is KiCad's DSN export, the router process, the session import and KiCad's DRC
of the routed board:

| board | export (s) | route (s) | import (s) | DRC (s) | KiCad's share |
|---|---|---|---|---|---|
| ecc83-pp | 0.14 | 0.04 | 0.02 | 0.61 | 96% |
| complex_hierarchy | 0.33 | 1.20 | 0.04 | 0.71 | 47% |
| multichannel | 0.30 | 2.68 | 0.11 | 0.74 | 30% |
| pic_programmer | 0.29 | 3.88 | 0.04 | 0.70 | 21% |
| StickHub | 0.41 | 7.79 | 0.07 | 0.70 | 13% |
| interf_u | 0.30 | 25.27 | 0.06 | 0.75 | 4% |
| coldfire | 0.79 | 250.91 | 0.15 | 0.91 | 0.7% |
| video | 2.07 | 664.72 | 0.35 | 1.19 | 0.5% |

KiCad's part is 0.8 to 1.2 s on the six smaller demos, 1.9 s on coldfire and 3.6 s on video,
and DRC is most of it. It is as it was at item 3; the router is faster, so KiCad's share rose a
little (complex_hierarchy's fell: its export took 0.58 s then). Below about 5 s of routing, a
faster router barely changes what the user waits for. The export here is `kicad_roundtrip.py`'s,
which also strips the board and saves a copy; the plugin's own export (item 7) should be a
little faster.

## Phase profile, all ten boards

Wall seconds, with the share of the run's A* expansions in brackets. The expansions and the
shares equal item 3's; the seconds are new.

| board | router (s) | expansions | negotiation | endgame | second chance | repair | clean-up |
|---|---|---|---|---|---|---|---|
| ecc83-pp | 0.03 | 52,290 | 0.0 (100%) | 0.0 | 0.0 | 0.0 | 0.0 |
| complex_hierarchy | 1.2 | 1,234,017 | 1.0 (89%) | 0.0 | 0.0 | 0.0 | 0.1 (11%) |
| pic_programmer | 3.9 | 5,975,912 | 3.6 (92%) | 0.0 (1%) | 0.0 | 0.0 | 0.1 (7%) |
| multichannel | 2.7 | 5,776,850 | 1.6 (74%) | 0.0 | 0.4 (14%) | 0.0 | 0.4 (12%) |
| StickHub | 7.8 | 6,901,002 | 6.6 (87%) | 0.0 | 0.1 (0%) | 0.6 (6%) | 0.4 (6%) |
| interf_u | 25.3 | 64,367,582 | 8.7 (29%) | 1.5 (8%) | 6.8 (27%) | 6.6 (32%) | 1.4 (5%) |
| coldfire | 250.9 | 293,643,806 | 108.5 (52%) | 10.1 (5%) | 87.2 (28%) | 11.0 (2%) | 33.1 (13%) |
| video | 664.6 | 1,178,726,653 | 329.7 (53%) | 135.0 (21%) | 149.1 (17%) | 0.0 (0%) | 49.0 (9%) |
| StickHub-rules (synthetic) | 246.9 | 16,362,627 | 54.3 (27%) | 0.2 (0%) | 11.5 (8%) | 174.2 (63%) | 6.3 (3%) |
| interf_u-rules (synthetic) | 76.1 | 72,284,936 | 47.7 (57%) | 2.2 (5%) | 7.7 (16%) | 16.1 (18%) | 2.3 (4%) |

The 8 demos together: 1,556,678,112 expansions in 956.3 s of router time. By KiCad's count they
route 2,698 of 2,875 connections, StickHub-rules 206 of 226 and interf_u-rules 178 of 200, all
with 0 new DRC violations.

On interf_u, 71% of the expansions come after negotiation, 59% in second chance and repair. That is
where plan item 1's extra time went: it added penalised passes after clean-up and re-searches
after barring cells (record 0008: 14.6% more expansions there, 29% more time). This profile has
no before-item-1 counterpart, so the split of that increase is not measured.

## Cost per expansion

Router seconds divided by expansions, in microseconds, for the whole run and for each phase
(the phase's seconds over the phase's expansions). The phase seconds include the phase's
stamping, conflict counting and ripping up, not only A*. "Item 3" is the whole-run figure at
`8770370`. A dash is a phase with under 100,000 expansions: too few to divide by.

| board | item 3 | now | negotiation | endgame | second chance | repair | clean-up |
|---|---|---|---|---|---|---|---|
| complex_hierarchy | 1.07 | 0.97 | 0.89 | – | – | – | 0.96 |
| pic_programmer | 0.86 | 0.65 | 0.65 | – | – | – | 0.31 |
| multichannel | 0.57 | 0.46 | 0.37 | – | 0.55 | – | 0.53 |
| StickHub | 1.26 | 1.13 | 1.10 | – | – | 1.29 | 1.01 |
| interf_u | 0.53 | 0.39 | 0.47 | 0.31 | 0.39 | 0.33 | 0.48 |
| coldfire | 1.07 | 0.85 | 0.71 | 0.64 | 1.05 | 2.00 | 0.90 |
| video | 0.78 | 0.56 | 0.53 | 0.55 | 0.73 | – | 0.47 |
| StickHub-rules (synthetic) | 15.30 | 15.09 | 12.48 | – | 8.96 | 17.01 | 13.12 |
| interf_u-rules (synthetic) | 1.20 | 1.05 | 1.17 | 0.61 | 0.64 | 1.23 | 0.82 |

ecc83-pp is left out: 52,290 expansions in 0.03 s.

What the table says:

- A plain expansion costs 0.4 to 0.6 µs on this VM (interf_u, multichannel, video): 1.8 to
  2.6 million a second.
- coldfire's cost 0.85 µs, half as much again as video's, and most in second chance (1.05 µs)
  and repair (2.00 µs). coldfire makes 51.5 M exact edge checks in 294 M expansions, video
  46.9 M in 1,179 M (the table below), so the likely cause is the exact checks its net classes
  need; that is read from the counters, not timed.
- StickHub-rules' cost 15 µs in every phase, 13 times StickHub's, and item 8 did not move it.
  interf_u-rules costs 2.7 times interf_u.
- Since the expansions are fixed, a speed item that keeps the output identical must lower these
  figures, and one that changes the search must lower the expansions in the table above.

## Work outside A*

The counts equal item 3's; the seconds are new.

| board | stamps | stamping (s) | conflict checks | conflict counting (s) | exact edge checks | cached edge lookups | via checks |
|---|---|---|---|---|---|---|---|
| StickHub | 1,003 | 0.3 | 2,657 | 0.0 | 6.8 M | 7.9 M | 5.7 M |
| interf_u | 2,419 | 1.2 | 12,469 | 0.1 | 7.8 M | 17.2 M | 38.4 M |
| coldfire | 3,891 | 5.2 | 21,287 | 1.2 | 51.5 M | 26.9 M | 105.9 M |
| video | 9,835 | 20.8 | 87,201 | 7.9 | 46.9 M | 203.9 M | 444.9 M |
| StickHub-rules (synthetic) | 2,689 | 1.8 | 19,892 | 0.1 | 62.4 M | 6.7 M | 13.3 M |
| interf_u-rules (synthetic) | 2,835 | 2.5 | 19,392 | 0.2 | 88.1 M | 12.4 M | 43.2 M |

Stamping and conflict counting are 2.5 to 5% of the run on interf_u, coldfire and video (item 8
left them alone, so their share rose from 2 to 4%), and under 1% on StickHub-rules: stamping is
not where that board's time goes. The exact checks
(a spatial-index query each) run inside A* and are not timed apart, but the rules boards show
what they cost: StickHub-rules expands 2.4x the nodes StickHub does and takes 32x as long, about
15 µs per expansion against 1.1 µs, with 62 M exact edge checks against StickHub's 6.8 M. Wide
classes (the 0.8 mm POWER class) are checked exactly near every obstacle; repair is 71% of
StickHub-rules' time. Which nets repair spends it on is not yet measured. Faster exact checks (a cache by net class, as
`edge_blocker` already does for default-class nets) would serve every board with net classes.

**By function, 2026-11-20 (`13a9977`, one sampled run of the ordinary build).**
StickHub-rules-sealed (synthetic), 276.6 s, 27,447 samples of processor time
([bench/profiles/2026-11-20_stickhub-rules-sealed](../bench/profiles/2026-11-20_stickhub-rules-sealed/README.md)): `exact_ok` and everything under it is 86% of the samples, and the grid's disk
loops (`occupancy`, `static_ok`, `wire_ok`) 7%. **46% of all samples are inside the C library's
`hypot`**, reached through `norm()` in `include/kr/geometry.hpp` from `dist_point_segment`;
`segments_intersect` is 12% and `point_in_polygon` 9%. An instrumented run gives the counts:
62.3 M exact checks make 293.9 M segment-to-shape distances and 3,972 M segment-to-segment
distances. So the exact checks are now timed apart, on this one synthetic board: they are most
of its cost, and half of that is one library call. `src/router_internal.hpp` avoids
`std::hypot` in the grid router because C libraries may round it differently; the exact checks
still used it when this profile was made. Not measured on any other board. (Since #42, on
2026-11-21, `norm()` takes `sqrt` instead: see "`hypot` in the exact checks" at the end of this
page for the change and what it gained.)

**Compiler vectorisation, 2026-11-20 (read from GCC 13.3's report, `-O3`, `13a9977`).** The
Release build already runs the vectoriser, for SSE2 only, since no instruction set is named. In
`src/router_search.cpp` it vectorises 1 loop of ours and reports 80 it could not; in
`src/router_grid.cpp` 2 and 59. The disk loops are refused for control flow in the loop (a
bounds check and an early return per cell). With `-march=x86-64-v3` (AVX2) `ctest` passes 167 of
167, the golden session hashes included: the output did not move on this compiler and machine.
No speed was measured in this profile; the existing VM build sweep is recorded in `bench/sweeps/2026-11-20_vm-hypot-avx2-weight/README.md`, while plan item 10 still holds the Lee's-PC measurement.

## The most expensive searches

`--profile-searches 10` on the two big boards, run again for item 22: the same twenty searches
as at item 3, count for count. 18 of the 20 are whole-board searches
(the full grid: 3,445 x 1,181 = 4,068,545 cells per layer on video, 1,865 x 1,085 = 2,023,525 on
coldfire; /RCON- and one /UCTS0 search had 81% and 71% of it), all after negotiation, none in a corridor.

| board | net | phase | expansions | path found |
|---|---|---|---|---|
| video | /PTNUM1 | second chance | 10,896,185 | yes, 349 cells |
| video | /graphic/CSIO- | second chance | 10,585,027 | yes |
| video | /PTBE-2 | second chance | 10,566,913 | yes |
| video | /ADR6 | second chance | 10,146,095 | yes |
| video | /PTBE-1 | second chance | 9,416,128 | yes |
| video | /CSYNC-OUT | endgame | 7,544,421 | no (twice, identical) |
| video | /X_PROG- | endgame | 7,441,243 to 7,458,141 | no (three times, two identical) |
| coldfire | /QSPI_CS1 | second chance | 7,140,820 and 7,141,849 | yes (twice) |
| coldfire | /UCTS0 | second chance | 7,037,876 | yes |
| coldfire | /QSPI_CS1 | endgame, second chance, clean-up | 6,195,016 to 6,268,091 | no (four times) |
| coldfire | /UCTS0 | second chance | 4,299,653 to 6,186,843 | no (twice) |
| coldfire | /RCON- | clean-up | 4,951,417 | no |

Of the ten costliest searches, five fail on video and seven on coldfire. Two pairs on video fail
with the same net and the same expansion count (/CSYNC-OUT and /X_PROG-), which suggests the
same search run twice; the list records no endpoints and no board state, so it does not prove
it. A failed whole-board search costs as much as 7.5 M expansions: about 4 s on video and
6 to 7 s on coldfire at the phase costs above (worked out from them; single searches are not
timed). Remembering a failure until the copper near the net changes, or bounding the whole-board
fallback, are the candidates for items 23 and 13.

The twelve failures listed cost 77.7 M expansions between them: 37.4 M on video (3.2% of its
total) and 40.3 M on coldfire (13.7%). That is the cost of the failed searches among the ten
costliest of each board, and nothing more. It is **not** what a memo of failures would save,
and not a lower bound on it: the first search of each kind must still run, and a later failure
can reuse it only if its endpoints, its window and the copper it met are the same, which this
list does not record. The second runs of the two equal pairs come to 15.0 M expansions, all on
video; on coldfire no two failures have the same count. What a memo can save is unmeasured
until plan item 23's counters of search identity exist.

## Repeated and failed searches (plan item 23)

Measured 2026-11-20 on the 2-core VM at `3b25631` (the counters, nothing skipped), all 8 demos
at default settings. The sessions are byte-identical to `main`'s (`13a9977`) and the expansions
equal, board by board. Shares are of each board's fine expansions (coarse corridor work left
out). "Exact" is the event stamp, which cannot call a changed window the same; "by content"
is the hash of the values in reach, which also sees a net unstamped and stamped back as no
change (see [ARCHITECTURE.md](ARCHITECTURE.md), "Search identities").

| board | fine expansions | failed | repeated failures, exact | repeated finds, exact | repeated failures, by content | repeated finds, by content | interior failures (fallbacks that found a path) | their fallbacks |
|---|---|---|---|---|---|---|---|---|
| ecc83-pp | 52,290 | 0.00% | 0.00% | 0.00% | 0.00% | 0.00% | 0 (0) | 0.00% |
| interf_u | 63,709,686 | 42.28% | 0.00% | 0.00% | 12.34% | 2.26% | 29 (0) | 0.09% |
| pic_programmer | 5,690,577 | 0.54% | 0.00% | 0.00% | 0.00% | 0.00% | 0 (0) | 0.00% |
| StickHub | 6,901,002 | 7.51% | 0.00% | 0.00% | 3.02% | 0.82% | 71 (0) | 3.31% |
| multichannel | 5,622,899 | 0.34% | 0.00% | 0.00% | 0.00% | 0.04% | 0 (0) | 0.00% |
| complex_hierarchy | 1,184,384 | 0.30% | 0.00% | 0.00% | 0.00% | 0.00% | 0 (0) | 0.00% |
| coldfire | 290,016,333 | 27.15% | 0.00% | 0.00% | 0.01% | 0.17% | 85 (0) | 0.01% |
| video | 1,162,040,169 | 27.19% | 4.88% | 0.00% | 4.88% | 0.00% | 360 (0) | 4.91% |

What it says:
- **Failed searches are a quarter to two fifths of the work** on the big boards (coldfire and
  video 27%, interf_u 42%), nearly all after negotiation, and most of it in the fallback link
  of a connection's chain: on video 189 M of the 316 M failed expansions are fallbacks.
- **Exact repeats are one thing only: the fallback that repeats the window search.** On video
  the 4.88% is 38 failures, 36 of them in the endgame and second chance, whose fallback window is
  the window search's own (the whole board, outside hard mode), so the fallback is the same search again.
  Across the run, no other failed search, and no search that found a path, is asked again
  exactly: a memo over the whole run would save nothing these rules don't.
- **By content, interf_u repeats 12.3% of its expansions in failures** (repair and second
  chance) and StickHub 3.0%: a net ripped up and put back leaves the same values, which the event
  stamp cannot see. Saving those needs the content key, whose "same" is a 128-bit hash, not a
  comparison (decision 23 in the plan).
- **The interior hypothesis held on every board**: 545 window searches failed without
  expanding a node on their window's edge, and not one of the fallbacks after them found a path.
- **Repeated finds stay under the plan's 3%** by either key, so paths are not remembered.

## Legality tests a cost test placed first would skip (2026-11-21, a count, not a timing)

The A* loop tests a track neighbour's legality before it asks whether that neighbour is already
reached at no greater cost. `--count-cost-first` counts, by kind, the legality tests the loop
runs and how many of them were on a neighbour the cost test would have rejected, using the
cell's least cost (`node_cost(nb, 0)`) as a lower bound that needs no occupancy
([ARCHITECTURE.md](ARCHITECTURE.md), "Profile"). **Nothing is skipped: this is a count of what
could be.** `main` at `6603df8` plus the counter, the 2-core VM, KiCad 10.0.8, all 8 demos at
default settings and the two synthetic StickHub rule boards; every figure is a count, the same
on any machine. Each cell is "share skippable of the tests run".

| board | routed | A* expansions | cell | disk | exact | cached edge | all kinds |
|---|---|---|---|---|---|---|---|
| ecc83-pp | 20/20 | 52,290 | 71% of 396,067 | none run | 91% of 24,916 | 75% of 53,940 | 72.8% |
| interf_u | 194/200 | 64,308,313 | 73% of 479,781,411 | 75% of 20,307,635 | 77% of 7,692,418 | 71% of 17,164,482 | 72.7% |
| pic_programmer | 125/125 | 5,975,912 | 76% of 30,009,691 | 75% of 11,040,320 | 81% of 4,224,339 | 77% of 1,539,958 | 76.3% |
| StickHub | 224/226 | 6,672,479 | 73% of 47,251,571 | none run | 87% of 6,636,065 | 77% of 7,700,135 | 75.0% |
| multichannel_mixer-unrouted | 160/200 | 5,776,850 | 77% of 43,405,730 | none run | 94% of 1,286,425 | 76% of 1,785,991 | 76.9% |
| complex_hierarchy | 112/112 | 1,234,017 | 72% of 3,000,197 | 76% of 4,916,928 | 78% of 1,465,805 | 74% of 275,905 | 75.2% |
| kit-dev-coldfire-xilinx_5213 | 516/534 | 293,620,764 | 75% of 1,850,973,810 | 79% of 404,875,927 | 80% of 50,983,184 | 74% of 26,916,206 | 76.0% |
| video | 1347/1458 | 1,121,643,719 | 73% of 8,728,202,053 | 76% of 13,200,602 | 93% of 45,898,025 | 74% of 194,832,755 | 73.2% |
| StickHub-rules-sealed (synthetic) | 206/226 | 15,662,482 | 71% of 50,941,841 | 77% of 15,017,354 | 76% of 59,545,239 | 75% of 6,546,712 | 74.3% |
| StickHub-rules (synthetic) | 197/226 | 13,363,826 | 73% of 52,741,517 | 71% of 6,854,575 | 75% of 47,644,081 | 76% of 6,709,179 | 74.0% |

- **About three quarters of the legality tests are on neighbours the search then discards**:
  72.7 to 76.9% over the ten boards, and no kind on any board under 71%.
- **The rule held everywhere it was tried:** in 12.3 billion tests no neighbour the cost test
  would have rejected was then accepted (`skippable_relaxed` is 0 on every board).
- **Counting changed nothing:** each board's expansions are `main`'s (video 1,121,643,719,
  interf_u 64,308,313, StickHub 6,672,479), the routed counts are record 0014's, and no board
  has a new DRC violation.
- **What it could be worth is not measured.** A skipped cell test saves two loads; a skipped
  disk or exact test saves more. How much more on today's build is not known: the one profile
  by function (pull request #40, at `13a9977`) gave the exact checks 86% of
  StickHub-rules-sealed's time and the disk loops 7%, but it predates the change to `norm()`
  (#42), which made the exact checks cheaper, so those shares are not this build's. What the
  count does say for that board is that 76% of its exact tests are skippable. The time is to
  be measured on the PC, on all 8 demos, once the test is moved (a change of a few lines that
  keeps every session byte for byte, by the rule above).
- Not counted: via moves, whose legality goes through its own memo.

Raw counts: [bench/sweeps/2026-11-21_cost-first-count/](../bench/sweeps/2026-11-21_cost-first-count/README.md).

### Measured on Lee's PC after building count 1 + A* hot-path speedups (2026-11-21)

Measured on Lee's PC (AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, 125.6 GB, Windows 11, KiCad
10.0.8, PC in use), Clang `23.1.6` (`-O3 -ffp-contract=off`), CMake `4.5.1`, Ninja, 3 interleaved
rounds across all 8 demos on identical pre-exported DSNs (`main` `170c3ee` vs
`item-33-astar-hot-path` `889d84c`, combining cost-first track/via pruning, 16 B `NodeRec` / 8 B
`SiteRec`, O(1) `since_via` guard, O(1) `RadixHeap` bitmask, and per-item `need` AABB reject +
early exit in `exact_ok` / `SpatialIndex::query`):

| board | base median `[min..max]` (s) | opt median `[min..max]` (s) | speed-up (median / paired) | `exact_edge_checks` | `.ses` identical |
|---|---:|---:|---:|---:|---|
| ecc83-pp | 0.03 `[0.03..0.03]` | 0.02 `[0.02..0.02]` | 1.58x (1.45x) | 30,380 -> 7,783 | yes (3/3) |
| complex_hierarchy | 1.12 `[0.98..1.18]` | 0.50 `[0.42..0.54]` | 2.27x (2.27x) | 1,500,077 -> 355,915 | yes (3/3) |
| multichannel_mixer-unrouted | 2.12 `[1.86..2.25]` | 1.43 `[1.40..1.66]` | 1.48x (1.32x) | 1,375,111 -> 166,762 | yes (3/3) |
| pic_programmer | 2.72 `[2.70..3.35]` | 1.52 `[1.52..1.81]` | 1.79x (1.79x) | 4,259,603 -> 853,676 | yes (3/3) |
| StickHub | 7.30 `[7.19..8.25]` | 2.18 `[2.12..2.57]` | 3.34x (3.34x) | 6,677,375 -> 896,577 | yes (3/3) |
| interf_u | 14.25 `[13.78..17.13]` | 10.11 `[10.07..12.60]` | 1.41x (1.36x) | 7,751,232 -> 1,824,791 | yes (3/3) |
| kit-dev-coldfire-xilinx_5213 | 134.32 `[113.49..139.64]` | 68.02 `[68.01..83.03]` | 1.97x (1.68x) | 51,468,489 -> 10,693,548 | yes (3/3) |
| video | 370.24 `[342.16..374.68]` | 294.85 `[267.09..295.56]` | 1.26x (1.27x) | 46,679,739 -> 4,206,203 | yes (3/3) |

Clear gain (non-overlapping ranges) on all 8 boards: sum of medians 532.10 s -> 378.63 s (1.41x
overall), `coldfire` 1.97x, `StickHub` 3.34x, `video` 1.26x, with identical expansions and
byte-identical `.ses` output on every board. Raw data:
[bench/sweeps/2026-11-21_astar-hot-path-ab/](../bench/sweeps/2026-11-21_astar-hot-path-ab/README.md).

## Failed searches from the target's end (plan item 33, count 2; 2026-11-22)

`--count-target-failures` runs a cost-free reverse BFS from `marked_goals` inside the same search
window on each failed search (capped at 100,001 cells; checks static obstacles, hard occupancy,
corridors, `forbid`, own vias, and BFS-tree same-path via spacing) and buckets how many failures
end within 1k, 10k and 100k cells (`work.target_failures`). Because it is a single-visit BFS (and
checks non-default-class disks per cell rather than predecessor `sc_or`/`narrow_seg`, and does not
re-prune cells marked unreachable by item 9's backward heuristic), individual bucket boundaries are
a close reachability estimate; note that on `coldfire` and `video`, even the total of **all**
failed searches regardless of bucket is only 0.98% and 2.91% of expansions, so no bucket shift can
change the verdict. Measured on Lee's PC (AMD Ryzen 9 9950X3D2, Clang 23.1.6, KiCad 10.0.8) on
branch `item-33-counts-2-and-3` (based on `main` `354b529`, after item 9 merged). Every figure is
a deterministic count, identical at 1 and 4 threads; all 8 demos produce byte-identical `.ses`
files and equal expansions with the option on or off, and all zeros when off. Shares are of each
board's total `expansions` (forward + coarse/heuristic).

| board | total expansions | failed searches | failed exp (%) | <=1k (exp %) | <=10k (exp %) | <=100k (exp %) | >100k (exp %) |
|---|---:|---:|---:|---:|---:|---:|---:|
| ecc83-pp | 51,968 | 0 | 0 (0.00%) | 0 (0.00%) | 0 (0.00%) | 0 (0.00%) | 0 (0.00%) |
| interf_u | 57,178,706 | 519 | 14,981,929 (26.20%) | 97 (1.43%) | 335 (13.83%) | 448 (23.37%) | 71 (2.83%) |
| pic_programmer | 5,311,093 | 4 | 20,394 (0.38%) | 3 (0.36%) | 3 (0.36%) | 4 (0.38%) | 0 (0.00%) |
| StickHub | 6,632,984 | 82 | 297,829 (4.49%) | 9 (0.67%) | 25 (0.98%) | 81 (4.49%) | 1 (0.00%) |
| multichannel_mixer-unrouted | 5,026,043 | 1 | 4,993 (0.10%) | 0 (0.00%) | 0 (0.00%) | 1 (0.10%) | 0 (0.00%) |
| complex_hierarchy | 1,020,459 | 2 | 3,469 (0.34%) | 0 (0.00%) | 1 (0.06%) | 2 (0.34%) | 0 (0.00%) |
| kit-dev-coldfire-xilinx_5213 | 192,474,031 | 751 | 1,895,802 (0.98%) | 122 (0.40%) | 217 (0.54%) | 402 (0.78%) | 349 (0.21%) |
| video | 715,031,871 | 1,240 | 20,804,662 (2.91%) | 334 (1.14%) | 558 (1.69%) | 892 (2.00%) | 348 (0.91%) |

- **Item 9 already captured the target-end failure win on the big boards.** Compared with item
  23 (`3b25631`, above), failed-search expansions fell from 27.15% to **0.98%** on `coldfire`
  and from 27.19% to **2.91%** on `video`, because item 9's post-negotiation backward A*
  already floods from the target and exits early on boxed-in failures. Only 0.40% (`coldfire`)
  and 1.14% (`video`) of expansions remain in failures with `<=1k` target-reachable cells (and
  0.78% / 2.00% even up to `<=100k`).
- **`interf_u` is the one board with significant remaining failed-search work** (26.20% of its
  57.2M expansions, 13.83% at `<=10k` and 23.37% at `<=100k`), mostly in `repair` (7.16M fine),
  `second chance` (2.81M) and `cleanup` (2.77M) searches below or near item 9's fine backward
  trigger — only ~1.4% of the 8-demo expansion sum (~2.8 s on the PC). Verdict in
  [PLAN.md](PLAN.md) item 33: **do not build a separate target-end failure probe**.

## Pin chaining order sensitivity (plan item 33, count 3; 2026-11-22)

`--pin-order prim|farthest|dsn` varies the deterministic order in which a net's pads join its
growing tree (measurement option; changes routes; 0 new KiCad DRC violations in all 24 runs).
Same build (`f3aa853`, KiCad 10.0.8).

| board | prim routed | prim exp | farthest routed | farthest exp (vs prim) | dsn routed | dsn exp (vs prim) | new DRC (P/F/D) |
|---|---:|---:|---:|---:|---:|---:|---|
| ecc83-pp | 20/20 | 51,968 | 20/20 | 78,044 (1.50x) | 20/20 | 69,507 (1.34x) | 0/0/0 |
| interf_u | 198/200 | 57,178,706 | 195/200 | 83,385,053 (1.46x) | 197/200 | 44,343,319 (0.78x) | 0/0/0 |
| pic_programmer | 125/125 | 5,311,093 | 125/125 | 6,510,891 (1.23x) | 125/125 | 5,350,826 (1.01x) | 0/0/0 |
| StickHub | 224/226 | 6,632,984 | 220/226 | 19,677,443 (2.97x) | 216/226 | 12,359,727 (1.86x) | 0/0/0 |
| multichannel_mixer-unrouted | 160/200 | 5,026,043 | 160/200 | 8,644,040 (1.72x) | 160/200 | 6,834,579 (1.36x) | 0/0/0 |
| complex_hierarchy | 112/112 | 1,020,459 | 112/112 | 2,253,346 (2.21x) | 112/112 | 1,761,365 (1.73x) | 0/0/0 |
| kit-dev-coldfire-xilinx_5213 | 516/534 | 192,474,031 | 519/534 | 240,541,002 (1.25x) | 514/534 | 273,144,726 (1.42x) | 0/0/0 |
| video | 1347/1458 | 715,031,871 | 1290/1458 | 1,461,052,474 (2.04x) | 1332/1458 | 914,416,740 (1.28x) | 0/0/0 |
| **total** | **2702/2875** | **982,727,155** | **2641/2875** | **1,822,142,293 (1.85x)** | **2676/2875** | **1,258,280,789 (1.28x)** | **0/0/0** |

- **Prim already wins decisively.** Total expansions rise 1.28x under `dsn` (losing 26 routed
  connections; worse on 7 of 8 boards) and 1.85x under `farthest` (losing 61 routed connections;
  worse on all 8 boards, with `video` dropping from 1347 to 1290 and taking 2.04x expansions and
  1,114 vs 707 vias). Verdict in [PLAN.md](PLAN.md) item 33: **keep Prim; do not build another
  pin-order scheme**.

Raw data for counts 2 and 3:
[bench/sweeps/2026-11-22_item33-counts-2-and-3/](../bench/sweeps/2026-11-22_item33-counts-2-and-3/README.md).

## Inside the A* loop (item 8's measurement, not repeated)

The A* loop's own costs, single-threaded on video's first minute, after item 8 (perf sampling):
the open list about a quarter of the loop, `via_check` 13% (its occupancy max over the via disk),
the walk up the parent chain for nearby own vias 10%, and `track_ok` 7% (the first touch of
another layer's node record). Expansions per second rose 1.31x on interf_u and 1.25x on video
(1.36x in negotiation), single-threaded; details in [PLAN.md](PLAN.md), item 8. Item 22 did not
sample again: the code is the same.

## Thread sweep

On the VM, measured for item 22 at `f8c6c7b`. It has two cores, so this says only that the
result does not depend on the thread count and that a second thread gains almost nothing:

| machine | board | threads | router (s) | speed-up | expansions |
|---|---|---|---|---|---|
| 2-core VM | interf_u | 1 | 25.32 | 1.00x | 64,367,582 |
| 2-core VM | interf_u | 2 | 24.39 | 1.04x | 64,367,582 |
| 2-core VM | video | 1 | 660.82 | 1.00x | 1,178,726,653 |
| 2-core VM | video | 2 | 664.64 | 0.99x | 1,178,726,653 |

The sessions at 1 and 2 threads are the same file, byte for byte, on both boards, and video's
expansions are equal phase by phase. At item 3 the interf_u sweep gave 34.70 s and 35.13 s.

video's two rows are separate runs half an hour apart (the 2-thread row is the profile above),
so the 0.99x is within the VM's drift: a second thread neither helps nor hurts. video's
negotiation took 327.5 s at 1 thread and 329.7 s at 2, although 24% of its expansions ran in
batches of two or more nets. Why that 24% gains nothing here is **not measured**: two threads on
this VM may compete for memory or for one physical core. The PC's sweep (2026-11-20, below) did
not settle it: there the same phase gains 1.16x to 1.31x, inside a spread between runs of about
that size.
Plan item 8 recorded a larger gain from its change at 2 threads than at 1 (record 0012) and
supposed memory traffic; that comparison was against the older build, and this one does not
bear on it.

### On Lee's PC: first sweep, 2026-11-20

Run by a session through the desktop app's command tool, on Windows itself. AMD Ryzen 9 9950X3D
(16 cores, 32 threads), 126 GB, Windows 11 Pro, KiCad 10.0.8. A Release build with Visual Studio
18 2026 (MSVC), in a folder outside the clone, from the clone when it stood at `e6d8969`; no file
under `src/` or `include/` differs between that commit and `ca58967`. **The PC was in use the
whole time** (Lee was working on it; between 8% and 28% of the processor was busy with other
programs when looked at), and **each thread count was run once**, in rising order.

| board | threads | route (s) | against 1 thread | expansions | routed | new DRC |
|---|---|---|---|---|---|---|
| interf_u | 1 | 19.52 | 1.00x | 64,367,582 | 194/200 | 0 |
| interf_u | 2 | 16.13 | 1.21x | 64,367,582 | 194/200 | 0 |
| interf_u | 4 | 14.24 | 1.37x | 64,367,582 | 194/200 | 0 |
| interf_u | 8 | 18.80 | 1.04x | 64,367,582 | 194/200 | 0 |
| interf_u | 16 | 15.93 | 1.23x | 64,367,582 | 194/200 | 0 |
| interf_u | 32 | 17.77 | 1.10x | 64,367,582 | 194/200 | 0 |
| coldfire | 1 | 136.88 | 1.00x | 293,643,806 | 516/534 | 0 |
| coldfire | 2 | 137.79 | 0.99x | 293,643,806 | 516/534 | 0 |
| coldfire | 4 | 144.64 | 0.95x | 293,643,806 | 516/534 | 0 |
| coldfire | 8 | 156.08 | 0.88x | 293,643,806 | 516/534 | 0 |
| coldfire | 16 | 154.84 | 0.88x | 293,643,806 | 516/534 | 0 |
| coldfire | 32 | 154.35 | 0.89x | 293,643,806 | 516/534 | 0 |
| video | 1 | 420.22 | 1.00x | 1,178,726,653 | 1347/1458 | 0 |
| video | 2 | 358.58 | 1.17x | 1,178,726,653 | 1347/1458 | 0 |
| video | 4 | 341.39 | 1.23x | 1,178,726,653 | 1347/1458 | 0 |
| video | 8 | 338.09 | 1.24x | 1,178,726,653 | 1347/1458 | 0 |
| video | 16 | 356.42 | 1.18x | 1,178,726,653 | 1347/1458 | 0 |
| video | 32 | 361.21 | 1.16x | 1,178,726,653 | 1347/1458 | 0 |

A check on the order, straight after: coldfire again with 8 threads first and 1 thread second.

| board | order | threads | route (s) | second chance (s), a one-thread phase |
|---|---|---|---|---|
| coldfire | first | 8 | 126.65 | 30.6 |
| coldfire | second | 1 | 146.79 | 40.2 |

What the sweep shows, and what it does not:

- **The Windows build routes what the Linux build routes.** Every row has the VM's expansions,
  routed count and no new DRC violation (record 0013), at every thread count.
  `tools/determinism.py` on interf_u and coldfire (two runs on all cores, one on a single
  thread) reports the same session for all three. video's determinism run was not made.
- **More threads give nothing that can be told from the spread between runs.** coldfire took
  between 126.7 s and 156.1 s over eight runs, and the same thread count is both the fastest and
  among the slowest depending on when it ran: 8 threads 156.1 s then 126.7 s, 1 thread 136.9 s
  then 146.8 s. The apparent fall of coldfire with more threads in the first table is that
  spread, not the threads.
- **Phases that run on one thread move by up to 30% from run to run** (coldfire's second chance:
  30.6 s to 40.2 s; video's endgame: 64.3 s in the first run, 52.0 s to 54.0 s after). So one run
  per count on a PC in use cannot show an effect under about 20%, and interf_u's 1.37x at 4
  threads is not evidence of a gain: its one-thread phases moved by the same amount.
- **video is the one board where a gain may be real, and it is small**: negotiation takes 260.4 s
  at 1 thread and between 198.6 s and 223.9 s at 2 to 32, the whole run 1.16x to 1.24x. That is
  about the 1.15x that the parallel shares above allow. The first run was also the slowest in
  its one-thread phases, so part of even this is the spread.
- **The PC is 1.3x to 1.9x faster than the VM on one thread**: interf_u 19.5 s against 26.3 s,
  coldfire 136.9 s against 254.2 s, video 420.2 s against 694.3 s (record 0013, 2 threads there).

Per phase on video, seconds (negotiation is the only phase with threads):

| threads | negotiation | endgame | second chance | clean-up | whole run |
|---|---|---|---|---|---|
| 1 | 260.4 | 64.3 | 67.7 | 26.6 | 420.1 |
| 2 | 223.9 | 54.0 | 55.9 | 23.5 | 358.4 |
| 4 | 206.7 | 52.8 | 57.2 | 23.4 | 341.2 |
| 8 | 198.6 | 52.0 | 58.7 | 27.5 | 337.9 |
| 16 | 211.7 | 54.0 | 65.0 | 24.4 | 356.3 |
| 32 | 216.0 | 53.3 | 60.7 | 30.0 | 361.0 |

At 8 threads 138 s of video's 338 s (41%) is in phases that run on one thread.

**For the next sweep** (plan item 27, step 3): three runs per thread count, with the counts
interleaved and not in rising order, the median reported with the range, on the PC when Lee is
not using it. Every run of this sweep, with its phases, is in
[bench/sweeps/2026-11-20_pc-first-sweep](../bench/sweeps/2026-11-20_pc-first-sweep/README.md),
with the determinism result; the full reports and logs were left on the PC in `D:\hr-sweep`.
Nothing was added to the benchmark history, whose schema has no place for a sweep.

The commands, as first written for Lee. They ran on Windows as written, with three differences:
the build went to `D:\hr-sweep\build` and not into the clone, `-DKR_BUILD_TESTS=OFF` was
added, and the determinism step was given two boards. KiCad's own Python is used because the
tools import `pcbnew`.

```powershell
cd D:\github\hyperroute
git pull
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release --parallel
$env:Path = "C:\Program Files\KiCad\10.0\bin;" + $env:Path
$py = "C:\Program Files\KiCad\10.0\bin\python.exe"
$hr = "build\Release\hyperroute.exe"
$demos = "C:\Program Files\KiCad\10.0\share\kicad\demos"

# 1. The core count, for decision 2.
(Get-CimInstance Win32_Processor | Select-Object Name, NumberOfCores, NumberOfLogicalProcessors)

# 2. The sweep: one board per run, about 5 runs each. Close other programs first.
& $py tools\bench.py --router $hr --threads 1,2,4,8,16,32 --out sweep\interf_u --json sweep\interf_u.json "$demos\interf_u\interf_u.kicad_pcb"
& $py tools\bench.py --router $hr --threads 1,2,4,8,16,32 --out sweep\coldfire --json sweep\coldfire.json "$demos\kit-dev-coldfire-xilinx_5213\kit-dev-coldfire-xilinx_5213.kicad_pcb"
& $py tools\bench.py --router $hr --threads 1,2,4,8,16,32 --out sweep\video --json sweep\video.json "$demos\video\video.kicad_pcb"

# 3. Determinism: two runs on all cores and one on a single thread, per board. The DSNs are
#    the ones step 2 left behind.
& $py tools\determinism.py --router $hr --project-rules --json sweep\determinism.json sweep\interf_u\hyperroute-t1\interf_u.dsn sweep\coldfire\hyperroute-t1\kit-dev-coldfire-xilinx_5213.dsn sweep\video\hyperroute-t1\video.dsn
```

What to send back: the three `sweep\*.json` files, `sweep\determinism.json` and the output of
step 1. Each `bench.py` run ends with a sweep table; every row of a board must show the same
expansions (64,367,582 for interf_u, 293,643,806 for coldfire, 1,178,726,653 for video), or the
PC's build routes differently from the VM's and that comes before any timing. Step 2 routes
video five times: on the VM one such run takes 11 minutes.

The parallel shares above put video's negotiation at no more than 1.3x at any thread count until
batching changes; the sweep measured 1.16x to 1.31x for that phase.

## `hypot` in the exact checks (2026-11-20 and 21)

A sampled profile of StickHub-rules-sealed (synthetic) put 46% of its processor time in the C
library's `hypot`, which the exact clearance checks reached through `norm()`. `norm()` now takes
`sqrt` of the sum of squares, as the grid router's `len2` does, and falls back to `std::hypot`
only where that sum would overflow or vanish (a coordinate beyond about 1e140 or below 1e-140).
A gap within 1e-6 um (`kZeroGap`) is touching for `pull_tight` and the verifier, so that copper
exactly tangent to other copper is judged the same whichever way its gap rounds;
`point_in_shape` stays exact, because a tolerance there changes which cells are a pad's
terminals.

Against `main` at `593144f`, on the 2-core VM
([bench/profiles/2026-11-20_hypot-ab](../bench/profiles/2026-11-20_hypot-ab/README.md) has every
run): the session of `main` byte for byte on ten boards, with the same expansions. On
StickHub-rules-sealed, three interleaved pairs: 272 to 283 s before, 200 to 204 s after, 1.38x by
the medians. interf_u-rules (synthetic), interf_u and coldfire moved by less than this VM can
show. A first trial the evening before, of the bare `sqrt` and of an alternative that compares
squared lengths in the exact checks only (1.44x and 1.52x on the `main` of that day), is on the
same page. **Nothing was measured on Lee's PC: by plan decision 24 these cloud times stand until
the PC's are made, and do not stand in for them.**

## Micro-optimisation A/B, 2026-11-20

Six ways of running the same routing faster were compared with `main` (`13a9977`) on the 2-core
VM, one thread, interleaved, on the DSN files of the PC's first sweep. Every variant gave the
same expansions and the same session as `main` on every board. Every run, the harness and how
far to trust each figure are in
[bench/sweeps/2026-11-20_micro-ab](../bench/sweeps/2026-11-20_micro-ab/README.md). No router
source changed, and KiCad was not run: the sessions were compared.

| variant | interf_u | coldfire, 2 passes | video, a third of the nets |
|---|---|---|---|
| huge pages (`GLIBC_TUNABLES=glibc.malloc.hugetlb=1`, no code change) | 1.00x, 1.05x | 1.18x, 1.20x | 1.03x |
| jemalloc in place of glibc's allocator | 0.98x | 0.99x | 0.94x |
| Clang 18 in place of GCC 13 | 0.94x | 0.99x | 0.93x |
| `-march=x86-64-v3` | 1.00x | 1.00x | 0.99x |
| the A* loop's unchanging reads copied into locals | 1.03x | 1.00x | 0.98x |
| huge pages + hoisting (second screen) | 1.09x | 1.19x | not measured |

Three rounds each (two screens for huge pages); a figure within 5% of 1 is not resolved, because
`main` alone ranged over 11 to 13% between rounds.

**Huge pages are the one clear gain: 1.14x on the whole of coldfire** (258 s and 274 s without,
231 s and 233 s with, interleaved) **and 1.14x on the whole of video** (685 s against 600 s, one
run each, so an indication). On coldfire every phase gained: negotiation 1.06x, second chance
1.15x, clean-up 1.19x, the endgame 1.26x, repair 1.32x. The process holds about 0.6 GB on
coldfire and 1.3 GB on video; that the gain comes from fewer address-translation misses is an
inference, since this VM has no counters to read.

What follows from it, none of it built:

- On Linux the gain is there today with the environment variable, for glibc 2.35 or later where
  transparent huge pages are `madvise` or `always`. The router asking for huge pages itself, for
  its grid arrays, would make it the default.
- **It does not reach the PC as it stands.** Windows has no transparent huge pages; a program
  must ask for large pages and the account needs the "Lock pages in memory" right. Whether the
  9950X3D gains as the VM's Xeon does is not known: its caches and its address-translation
  buffers are not the VM's.
- If translation misses are the cost, one packed record per cell, in place of the separate
  static, occupancy and history arrays the loop reads for each neighbour, should help on every
  platform. That is a hypothesis for plan item 10, which reworks those arrays.
- The allocator, the compiler and the instruction set are not where the time is. Item 8 had
  already found the same of prefetch, link-time and profile-guided optimisation.

## Grid layout, 2D via occupancy, stamp tables and scoped conflicts on Lee's PC (2026-11-21)

Three interleaved rounds on all 8 KiCad 10.0.8 demos on Lee's PC (AMD Ryzen 9 9950X3D2, 16 cores /
32 threads, Windows 11 Pro, PC in use; Clang 23.1.6 `-O3 -ffp-contract=off`, CMake 4.5.1, Ninja),
comparing `main` at `4710c3d` (post-PR #56) against branch `perf-grid-via-stamp-conflicts`
(`9290c53`; raw data in
[bench/sweeps/2026-11-21_grid-via-stamp-ab](../bench/sweeps/2026-11-21_grid-via-stamp-ab/README.md)).
Every board matched `main` in expansions, routed connections and byte-identical `.ses` output on
all 3 rounds, with non-overlapping ranges across all 8 boards:

| board | `main` (`4710c3d`, s) | optimised (s) | speedup (median) | stamp (s) | conflicts (s) |
|---|---:|---:|---:|---:|---:|
| `ecc83-pp` | 0.02 `[0.02..0.02]` | 0.02 `[0.02..0.02]` | 1.41x | 0.005 → 0.001 | 0.000 → 0.000 |
| `complex_hierarchy` | 0.53 `[0.52..0.55]` | 0.38 `[0.38..0.40]` | 1.40x | 0.123 → 0.023 | 0.002 → 0.002 |
| `multichannel_mixer-unrouted` | 1.77 `[1.76..1.77]` | 1.29 `[1.29..1.31]` | 1.37x | 0.401 → 0.086 | 0.020 → 0.004 |
| `pic_programmer` | 1.95 `[1.93..2.01]` | 1.51 `[1.51..1.52]` | 1.29x | 0.397 → 0.085 | 0.009 → 0.006 |
| `StickHub` | 2.68 `[2.58..2.69]` | 2.27 `[2.15..2.27]` | 1.18x | 0.301 → 0.074 | 0.007 → 0.005 |
| `interf_u` | 13.13 `[12.81..13.27]` | 10.18 `[10.10..10.34]` | 1.29x | 1.124 → 0.255 | 0.087 → 0.038 |
| `kit-dev-coldfire-xilinx_5213` | 86.46 `[82.91..87.01]` | 70.77 `[69.13..73.82]` | 1.22x | 4.946 → 1.310 | 0.665 → 0.199 |
| `video` | 286.51 `[283.00..306.90]` | 246.62 `[195.24..249.69]` | 1.16x | 18.011 → 4.891 | 5.471 → 1.028 |
| **sum of medians** | **393.05** | **333.04** | **1.18x** | **25.31 → 6.73** | **6.26 → 1.28** |

## First PC benchmark record and 1t vs 32t spread (plan item 35, 2026-11-21)

Measured on Lee's PC (AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, 125.6 GB RAM, Windows 11 Pro,
PC in use) at `main` = `0acc613` (post-PR #58) with Clang 23.1.6 (`-O3 -ffp-contract=off`), CMake
4.5.1, Ninja and KiCad 10.0.8.

- **First PC record (`bench/history/pc/0001_...`):** all 8 KiCad 10.0.8 demos at default settings
  (32 threads, pours stripped, full KiCad export/route/import/DRC) completed in **268.0 s** total
  (**2698/2875 routed**, **0 new DRC violations**), matching cloud record `0015` on routed
  connections, vias, track length and expansions on all 8 boards.
- **3-round interleaved `1t` vs `32t` spread** (`tools/ab_bench.py`, raw data in
  [bench/sweeps/2026-11-21_pc-spread-1t-vs-32t](../bench/sweeps/2026-11-21_pc-spread-1t-vs-32t/README.md)):
  every board — including `video` (6 runs: 3 at `t1` and 3 at `t32`) — produced the exact same
  session hash (ignoring filename headers) and expansion count:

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

Observed wall-time spread while the PC was in use, as (max − min) / median of the three runs, was
1.3% to 2.9% on `t1` and 1.8% to 5.9% on `t32` across `interf_u`, `coldfire` and `video`. At 32 threads the four small demos are measurably slower
than at 1 thread (per-thread scratch allocation and per-batch thread creation), and the four larger
demos are unresolved within 3 rounds (current disjoint batches average 1.43 nets on `video` and all
post-negotiation phases are single-threaded).

At 32 threads the router's processor time equals its wall time on every board (video: 201.6 s in
196.7 s), so the extra threads are given almost no work at this commit; the four small demos are
1.07x to 1.24x slower with them. 8 threads, where plan decision 19 states its bar, were not
measured in this spread.

### Pull request #58's review fixes, measured after them (2026-11-21)

A second three-round interleaved A/B on the PC (in use), all 8 demos, of the build of `9290c53`
against `8dab11c` (the commit whose router source `main` took as `0acc613`): every session,
expansion count and routed count identical, and **no speed difference resolved on any board**
(ratios of medians 0.94x to 1.13x, every pair of ranges overlapping; sum of medians 319.4 s
against 300.8 s). With the self-check off, the review fixes cost nothing that three runs can see.
The table, the caveats (the third round ran about 20% to 30% slower for both builds) and the raw rows
are in [bench/sweeps/2026-11-21_grid-via-stamp-ab](../bench/sweeps/2026-11-21_grid-via-stamp-ab/README.md).

## Item 27: the worker pool, and how many nets could run at once (2026-11-22)

From pull request #63. The tables, the method and the raw figures are in
[bench/sweeps/2026-11-22_item27-pool-step1](../bench/sweeps/2026-11-22_item27-pool-step1/README.md).

**Creating threads was never the cost.** A run of video creates at most 1301 threads (coldfire
347): a batch of s nets creates s - 1, and batches average 1.43 nets. On Lee's PC a thread costs
78 to 82 microseconds to create and join, and 0.7 microseconds to wake when it is parked. That is
0.10 s of video's 196.6 s. The pool of plan item 27 (`src/scheduler.hpp`) removes it, and it
cannot be seen.

**What many threads cost was their search state.** Every thread's full-grid arrays were sized at
the start, used or not: 0.05 s to 0.23 s a board at 32 threads, all of it in "static build", and
the whole of what the four small demos lost at 32 threads against 1 (7% to 24%). A worker's
state is now sized the first time that worker routes a net.

**On the PC** (three interleaved runs, `main` against the pool, the PC in use, every session
identical): at 32 threads complex_hierarchy, multichannel and pic_programmer are 1.24x, 1.18x and
1.15x faster, resolved; no other difference is resolved at 1 thread or at 32. video's median at 1
thread was 9% above `main`'s in those rounds; five more rounds with the same binary put it 2%
below, the ranges on top of each other. It was the machine.

**How many nets could run at once** (`--profile-nets`, `tools/ready_set.py`; in expansions, so
the same on every machine). Speed-up of negotiation over one worker, with workers to spare, and
of the whole run in brackets with everything else on one thread:

| board | today's batches | by dependence (item 27, step 2) | groups of 32 against a snapshot (item 12's ceiling) | groups of 32, 8 workers |
|---|---|---|---|---|
| interf_u | 1.03x (1.01x) | 1.01x (1.00x) | 6.00x (1.32x) | 4.84x (1.30x) |
| coldfire | 1.02x (1.01x) | 1.03x (1.02x) | 6.13x (1.77x) | 4.33x (1.66x) |
| video | 1.07x (1.04x) | 1.15x (1.08x) | 7.91x (1.95x) | 5.17x (1.82x) |

- **Today's batches give at most 1.07x on video's negotiation**, not the 1.3x estimated above
  from the share of expansions in batches of two or more: a batch waits for its slowest net, and
  the nets that share a batch are the cheap ones. This is why 32 threads measured the same as 1.
- **Scheduling by dependence is a no-go** (item 27, step 2): the windows overlap in long chains,
  so even with workers to spare 1.15 nets run at once on video.
- **Routing nets side by side whatever their windows has room** (item 12): the work is spread
  over many nets (the costliest 1% of net routings hold 12% of video's negotiation work). The
  figures are a ceiling: they count no net twice, and nets routed without sight of each other
  may need more passes.
- **Negotiation is about half of a run** (44% of video's expansions are outside it, 48% of
  coldfire's, 71% of interf_u's), so the whole run gains under 2x from item 12 alone. The rest
  is item 13.

### Item 12's experiment (2026-11-22): a no-go for the cores, and two findings

`--snapshot-batch N` routes a pass's nets N at a time whatever their windows
([bench/sweeps/2026-11-22_item12-snapshot-experiment](../bench/sweeps/2026-11-22_item12-snapshot-experiment/README.md);
expansions and the router's own routed counts, no KiCad check).

- **Schedules that route many nets side by side lose the routing; those that keep the routing
  route few side by side.** Groups of 8 throughout lose 21 connections on video. Halving the
  group every 2 passes, or keeping apart the nets whose routes overlap (`--snapshot-apart`),
  keeps the routing on most boards but allows 1.15x to 1.43x on negotiation with workers to
  spare. The exact keep-if-unchanged schedule, estimated from sequential runs, allows 1.03x to
  1.23x. Item 12's bar is 5x.
- **The order nets see each other in matters more than the threads.** One net at a time
  (`--batch-size 1`) routes coldfire with 0.66x the expansions (one connection fewer), video
  with 1.07x (16 fewer), interf_u with 1.12x. Keeping contending nets apart routes coldfire with
  0.80x and 3 more connections, interf_u with 0.55x to 0.86x and the same, StickHub worse.

### Item 12, taken up again (2026-11-22): the first pass at once, and the worker cap

From pull request #75
([bench/sweeps/2026-11-22_item12-first-pass-at-once](../bench/sweeps/2026-11-22_item12-first-pass-at-once/README.md)).
Cloud machine: expansions and identical output only. **Nothing here is a time, and nothing was
measured on the PC.**

- **`--first-pass-at-once`** (off by default) routes the first pass's nets in one run of the
  pool. Sharing is free in that pass, so the routes are the batches' own: every session and
  expansion count is `main`'s on ten boards at 1 and 2 threads.
- **Since the review of the pull request (`8fdec3e`) the report agrees too, the search table
  included.** A search's identity is finished after the pass's run, batch by batch, from the
  maps the batches would have read, so `repeats` and `search_table_drops` are the batches' own
  (video: 3 drops with the option and without; it was 4 against 3). The batch size no longer
  caps the workers with the option, so `--batch-size 1 --first-pass-at-once` gives that pass
  every worker, unclipped: not timed.
- **On Lee's PC (three interleaved rounds, 32 threads, large pages, build `96f711b`): nothing
  resolved.** `--max-scratch-mb 16384` takes video from 4 workers to 32 and coldfire from 9 to
  32 for 163.60 s against 165.68 s and 54.86 s against 56.56 s; adding `--first-pass-at-once`
  gives 160.59 s and 54.18 s; every ratio on the 8 demos is within the spread. video uses about
  170 s of processor time for 164 s of wall time, so the run is close to one thread's work and
  the worker count is not what limits it. Raw files in the sweep folder (`pc-ab-scratch-and-at-once.*`).
- **Its ceiling in expansions is small on the large boards**: the first pass is 3.9% of
  video's negotiation and 5.4% of coldfire's (1.04x and 1.05x on negotiation with any number of
  workers). It is 55% on `interf_u-rules` (synthetic rules), where one net is half the pass:
  1.38x on negotiation, 1.22x on the run. On the small demos 1.03x to 1.32x of the run. Item
  12's bar of 5x is not approached.
- **The worker count on a large board is set by the scratch budget, not by `--threads`.** At the
  default 2048 MiB, video has 4 workers and coldfire 9 at `--threads 32` (interf_u all 32). So
  the thread sweeps recorded above cannot have given video more than a few workers at any count
  (4 on today's `main`; what the cap was on the commits they ran was not measured). `--max-scratch-mb`
  lifts it (video: about 0.42 GiB a worker), and the report's `workers` says what a run had.
  A sweep that means to give video 8, 16 or 32 workers must pass it.

## Item 34: large pages for the grid's arrays (2026-11-22)

From pull request #64. The tables and the raw figures are in
[bench/sweeps/2026-11-22_item34-large-pages](../bench/sweeps/2026-11-22_item34-large-pages/README.md).

`--large-pages` (off by default) asks the system for large pages for the arrays the search
reads at random: the node records of each thread and the per-node and per-cell maps
([ARCHITECTURE.md](ARCHITECTURE.md), "Memory for the grid's arrays"). The routes do not change.

**On Lee's PC** (all 8 demos, 32 threads, three interleaved rounds against a build of `main`
`2e0fb79`, the PC in use, every session and expansion count identical, the pages obtained in
every run with the option):

| board | `main` (s) | `--large-pages` (s) | |
|---|---|---|---|
| `video` | 205.76 [200.84..206.59] | 192.04 [191.21..193.49] | 1.07x |
| `kit-dev-coldfire-xilinx_5213` | 60.79 [60.27..62.64] | 57.87 [57.20..58.19] | 1.05x |
| `multichannel_mixer-unrouted` | 1.02 [0.97..1.02] | 0.93 [0.89..0.96] | 1.10x |
| the other five | | | not resolved |

All 8 by the sum of the medians: 279.4 s to 262.6 s, 1.06x. The gain is after negotiation
(1.11x on coldfire, 1.14x on video) far more than in it (1.02x, 1.03x). The two game engines
the plan cites reported 5 to 10% and up to 30%; this router is at the low end of the first.

**With the option off** the build was 1.6% slower than `main` on video in that run, resolved by
the tool's rule, and not on the other seven.
A second run of those two builds alone, five interleaved rounds on video and coldfire, did not
find it again: video 207.54 [201.78..238.90] against 209.17 [206.41..236.90], coldfire 60.63
against 61.01, neither resolved, the option-off build the faster in two of video's five rounds.
A cost of at most about 1% with the option off is neither shown nor ruled out.

**On Linux** the same option is advice to the kernel's transparent huge pages. A screen on the
2-core cloud machine (not a result: decision 24): coldfire 1.14x with 508.5 of 510.5 MB in
huge pages, interf_u not resolved; the figure #44 found with a glibc setting and no code.

## Item 9: obstacle-aware heuristic on Lee's PC (2026-11-22)

Measured on Lee's PC (AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, 125.6 GB RAM, Windows 11 Pro,
PC in use) with Clang 23.1.6 (`-O3 -ffp-contract=off`), CMake 4.5.1, Ninja and KiCad 10.0.8,
comparing `main` `fb846e3` against item 9 `624332c` (merged with `fb846e3`, default settings, all
32 threads, `--large-pages` off). Full tables and raw rows are in
[bench/sweeps/2026-11-22_item-9-heuristic-ab](../bench/sweeps/2026-11-22_item-9-heuristic-ab/README.md),
and the full KiCad round-trip record is `pc/0002` in [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md).

3-round interleaved A/B (`tools/ab_bench.py`, all 8 demos):

| board | `main` `fb846e3` (s) | item 9 `624332c` (s) | vs `main` | exp Δ | KiCad routed |
|---|---:|---:|---|---:|---:|
| `ecc83-pp` | 0.03 `[0.03..0.06]` | 0.04 `[0.03..0.04]` | 0.97x (not resolved) | -0.62% | 20/20 |
| `complex_hierarchy` | 0.28 `[0.28..0.29]` | 0.26 `[0.26..0.27]` | **1.10x** (faster) | -17.31% | 112/112 |
| `multichannel_mixer-unrouted` | 0.93 `[0.91..0.94]` | 0.93 `[0.91..0.94]` | 1.00x (not resolved) | -13.00% | 160/200 |
| `pic_programmer` | 1.10 `[1.07..1.15]` | 1.04 `[1.04..1.10]` | 1.05x (not resolved) | -11.13% | 125/125 |
| `StickHub` | 1.81 `[1.78..1.85]` | 1.87 `[1.84..1.88]` | 0.97x (not resolved) | -0.59% | 224/226 |
| `interf_u` | 7.60 `[7.32..7.61]` | 8.49 `[8.44..9.09]` | 0.90x (slower; +4 routed) | -11.09% | 194 -> 198/200 |
| `kit-dev-coldfire-xilinx_5213` | 55.44 `[54.97..55.67]` | 48.18 `[47.30..48.40]` | **1.15x** (faster) | **-34.45%** | 516/534 |
| `video` | 186.49 `[182.58..186.60]` | 141.98 `[137.87..144.83]` | **1.31x** (faster) | **-36.25%** | 1347/1458 |
| **sum / total** | **253.68** | **202.79** | **1.25x** (-50.89 s) | **-34.45%** | **2698 -> 2702/2875** |

What drove the expansion savings (1-run screen on `interf_u`, `coldfire`, `video` against `a5507d8`,
details in the sweep README and [PLAN.md](PLAN.md) item 9):
- **Current costs vs static costs:** current occupancy and history costs save 341 M expansions on
  `video` over a static-only backward pass (-36.3% vs -5.8%).
- **3D per-layer vs 2D projected:** keeping layers separate saves 367 M expansions on `video`
  (-36.3% vs -3.5%), because 2D projection hides single-layer routed copper walls on 4-layer boards.
- **Exact failure test:** cutting off searches whose backward pass exhausts the window without
  reaching any source saves 297.5 M expansions on `video` (-36.3% vs -9.7%) and 31.2 M on
  `coldfire` (-34.4% vs -23.8%), with equal or better completion.
- **Static ALT landmark table (16 landmarks, `B=8`, cached):** saved only 3.1% on `video` (201 s)
  because static landmarks cannot see dynamic routed copper or congestion; not kept.
- **Corridors remain essential:** turning corridors off with the new heuristic raised `coldfire`
  expansions by +65.3% and `video` by +72.6% (though routing +9 and +46 more connections — relevant
  context for plan item 11).


## Item 10: the class nets' static tests, remembered (2026-11-22)

**Where it stands on the merged router** (item 9 merged while this was in review; PC, `main`
`354b529` against the branch, five interleaved rounds, 32 threads, a busy PC, sessions and
expansions identical): StickHub-rules-sealed 9.54 s to 5.41 s (1.76x), StickHub-rules 6.99 s to
4.02 s (1.74x), interf_u-rules 12.24 s to 9.38 s (1.27x to 1.33x round by round). interf_u-rules
is 0.86x interf_u, against the item's bar of 1.25x; it was already 1.07x on that `main`, because
item 9 made interf_u slower and the rule board's search shorter. On the 8 demos against that
`main` (three rounds, a busy PC) every session is identical and no board is resolved either
way: the medians of coldfire and video point opposite ways (1.11x and 0.91x) inside ranges 10 to
30 s wide, and neither board has a class net. The rest of this section was
measured against `main` before item 9 and is the record of how the item got there.

From pull request #66. The tables are in
[bench/sweeps/2026-11-22_item10-class-tests](../bench/sweeps/2026-11-22_item10-class-tests/README.md)
and the profile that chose what to build in
[bench/profiles/2026-11-22_interf_u-rules](../bench/profiles/2026-11-22_interf_u-rules/README.md).
**The rule boards are synthetic.**

A net outside the default class asked three things afresh at every move: the exact check of
the grid edge against the obstacles, the static test of a disk of cells, and the largest
occupancy under that disk. A sampled profile of interf_u-rules on today's router had them at
11%, 10% and 6% of the run (28% together, against 2% on interf_u). All three are now remembered
([ARCHITECTURE.md](ARCHITECTURE.md), "Nets in wider or higher-clearance classes"); the routes
do not change.

**On Lee's PC** (32 threads, five interleaved rounds against a build of `main` `fb846e3`, the
PC in use, every session and expansion count identical; the quietest of the runs, with the
answers read in the search's loop, which is the second of three steps):

| board | `main` (s) | with it (s) | |
|---|---|---|---|
| `StickHub-rules-sealed` | 8.60 [8.51..8.73] | 4.04 [3.87..4.09] | 2.13x |
| `StickHub-rules` | 6.81 [6.77..6.97] | 3.45 [3.38..3.49] | 1.97x |
| `interf_u-rules` | 13.72 [13.61..13.94] | 10.40 [10.35..10.48] | 1.32x |
| `StickHub`, `interf_u` | | | not resolved |

On the 8 demos (the first step against `main`, three rounds, a busy PC) no board is slower by
the tool's rule and every session is identical.

**Against the item's bars.** StickHub-rules under 30 s: met before this change (8.5 s on the PC
after #42, #56 and #58; the bar was set at 248 s on the 2-core machine) and 4.0 s with it.
interf_u-rules no more than 25% slower than interf_u: **on the line, not met.** Three runs of
five rounds give 1.24x, 1.26x and 1.31x by the median of the rounds' ratios (the last on a
busy PC), from 1.71x on `main`; the rule board also expands 1.11x the nodes, which this item
does not touch. KiCad's DRC on the rule corpus, the sealed layout and item 25's 19 stand-in
boards: the same routed counts, vias and track length as `main`, 0 new violations (the cloud
machine).

**A third step, at Lee's request: a near-obstacle zone per class, and no exact check where a
net's padded disks are free at both ends.** The exact checks asked fall about 3x (interf_u-rules
21.9M to 7.3M) and the routes do not change, **but no time is gained that the PC can show**
(five rounds, the second step against the third: not resolved on any board). An exact check
already remembered costs two loads from a table, and what replaces it costs one or two. The
zone is sound by the argument the board-wide zone rests on. The free-disk skip rests on a
geometric claim that is searched and tested, not proved
([ARCHITECTURE.md](ARCHITECTURE.md); the bench page's section 1d).

**What is left of the three tests** is about 16% of interf_u-rules by the cloud profile, most
of it the loads from the tables themselves.

## Item 11: congestion-aware global routing (`--global-route`, opt-in; 2026-11-22)

Measured on Lee's PC (AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, 125.6 GB RAM, Windows 11 Pro,
PC in use) with Clang 23.1.6 (`-O3 -ffp-contract=off`), Ninja and KiCad 10.0.8, comparing default
(`--large-pages`) against `--global-route --large-pages` on top of `main` `a29d38c` (same default
routes and expansions as `pc/0003`). Full KiCad DRC round trip, 3-round interleaved A/B, 32t/1t
determinism and the `v1`–`v8` design-space sweep are in
[bench/sweeps/2026-11-22_item11-global-routing](../bench/sweeps/2026-11-22_item11-global-routing/README.md).

3-round interleaved A/B (`tools/ab_bench.py --demos --rounds 3`) with KiCad 10.0.8 routed counts
and coarse stage counts (`run_final.json`; 0 new DRC violations on all 8 boards):

| board | `default` (s) | `--global-route` (s) | vs default | exp Δ | coarse nodes / time | KiCad routed |
|---|---:|---:|---|---:|---:|---:|
| `ecc83-pp` | 0.04 `[0.04..0.05]` | 0.04 `[0.04..0.04]` | 0.93x (not resolved; skipped) | 0.0% | 0 / 0.00 s | 20/20 |
| `interf_u` | 8.71 `[8.60..10.29]` | 9.56 `[9.13..10.71]` | 0.91x (not resolved) | +8.9% | 28,290 / 0.03 s | 198 -> 189/200 |
| `pic_programmer` | 1.09 `[1.06..1.11]` | 0.78 `[0.74..0.90]` | **1.39x (faster)** | -39.6% | 35,490 / 0.03 s | 125/125 |
| `StickHub` | 1.98 `[1.98..2.09]` | 2.05 `[1.89..2.08]` | 0.96x (not resolved; skipped) | 0.0% | 0 / 0.00 s | 224/226 |
| `multichannel_mixer-unrouted` | 0.99 `[0.96..1.07]` | 0.87 `[0.84..0.92]` | **1.14x (faster)** | -23.5% | 24,864 / 0.01 s | 160/200 |
| `complex_hierarchy` | 0.27 `[0.26..0.34]` | 0.39 `[0.39..0.48]` | 0.70x (slower) | +33.6% | 18,190 / 0.01 s | 112/112 |
| `kit-dev-coldfire-xilinx_5213` | 47.95 `[47.82..58.06]` | 48.38 `[42.43..49.60]` | 0.99x (not resolved) | -10.8% | 56,784 / 0.09 s | 516 -> 515/534 |
| `video` | 149.09 `[142.61..155.97]` | 109.35 `[108.14..111.59]` | **1.36x (faster)** | **-40.9%** | 135,648 / 0.51 s | 1347 -> 1342/1458 |
| **sum / total** | **210.12** | **171.41** | **1.23x (-38.71 s)** | **-31.6%** | | **2702 -> 2687/2875** |

Negotiation expansions fell on every board that ran the global stage (`-3.9%` `complex_hierarchy`,
`-27.3%` `coldfire`, `-35.9%` `multichannel_mixer`, `-52.2%` `pic_programmer`, `-57.1%` `video`,
`-62.6%` `interf_u`), while the coarse stage itself cost `0.01 s` to `0.51 s` (`0.4%` of `video`).
The option stays opt-in because no tested variant kept `interf_u`'s 2-layer completion (`189–195/200`
across all 8 variants) or hit `>= 1347/1458` on `video` simultaneously with `-40%` expansions.
Default routing (`--no-global-route`) is unchanged on all 8 demos.

<a name="item-30-function-profile-and-fixed-point-search-costs-on-lees-pc-not-kept"></a>

## Item 30: function profile and fixed-point search costs on Lee's PC (not kept; 2026-11-22)

Measured on Lee's PC (`AMD Ryzen 9 9950X3D2`, 16 cores / 32 threads, 126 GB Windows-reported RAM,
Windows 11 Pro, PC in use) with Clang 23.1.6 (`-O3 -ffp-contract=off`), Ninja, KiCad 10.0.8 and
`--large-pages`, against `main` `9ecbdb9`. Raw data:
[bench/profiles/2026-11-22_item30-search-costs](../bench/profiles/2026-11-22_item30-search-costs/README.md)
and
[bench/sweeps/2026-11-22_item30-integer-costs](../bench/sweeps/2026-11-22_item30-integer-costs/README.md).

### Step 0: active-CPU function profile on `main` `9ecbdb9` (all 8 demos + synthetic `interf_u-rules`)

Sampled on active threads (`QueryThreadCycleTime` filter + `StackWalk64` + `llvm-symbolizer` with
inline frames; `FastDiv` coordinate decoding counted separately from `open_list`; `ecc83-pp` via
1 ms leaf RIP sampling over 200 reps because a single run takes ~15 ms):

| board | active samples | `open_all` | `via_walk` (`recent_via_near`) | **`open + via`** | `fast_div` | `search_window` (incl. helpers) | other + OS |
|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` *(in-exe, 200 reps)* | 1,690 *(4,317 tot)* | 11.36% *(4.45% tot)* | 0.00% | **11.36%** | 0.71% | 22.49% | 65.44% |
| `StickHub` | 1,568 | 11.10% | 0.06% | **11.16%** | 1.21% | 40.11% | 47.51% |
| `kit-dev-coldfire-xilinx_5213` | 15,568 | 13.88% | 0.61% | **14.49%** | 2.24% | 37.71% | 45.56% |
| `multichannel_mixer-unrouted` | 2,185 | 15.29% | 0.05% | **15.33%** | 2.56% | 38.90% | 43.20% |
| `complex_hierarchy` | 1,344 | 15.70% | 0.00% | **15.70%** | 1.34% | 51.86% | 31.10% |
| `pic_programmer` | 2,082 | 15.90% | 0.10% | **15.99%** | 1.83% | 51.10% | 31.08% |
| `video` | 75,842 | 17.30% | 0.84% | **18.14%** | 1.80% | 49.72% | 30.34% |
| `interf_u` | 2,198 | 18.47% | 1.32% | **19.79%** | 1.55% | 53.55% | 25.11% |
| `interf_u-rules` *(synthetic)* | 2,552 | 20.85% | 0.55% | **21.39%** | 0.63% | 53.96% | 24.02% |

Side finding on `coldfire`: ~10–15% of active CPU sits outside A* in `route_connection`'s
`near_tree` distance scan and sorting (`vector_algorithms.cpp`), not in the open list.

### Step 1 & Step 2: 3-round interleaved PC A/B across all 8 demos (`tools/ab_bench.py`)

Comparing `float` (`main` `9ecbdb9`), Step 1 `int-radix` (`128/181` fixed-point `uint32_t`,
`uint16_t hist_` at `1/16`, `pres_` at `1/256` capped at `65,536` real = `16,777,216` ticks;
re-tested widened to `uint64_t` at `1e9` real on branch `archive/item-30-integer-costs` with
byte-identical sessions on all 8 demos and 0 saturations, max `pres` `2,433.06`, max cost `2.01%`
of `kCostMax`), 128-bit multiply, exact integer
heuristics, `RadixHeap`), Step 2a `int-fradix` (32-bucket `f`-only radix heap + `QuadHeap32`), and
Step 2b `int-dial` (`DialRadixHeap<4096>`). Both Step 2 queues produced **byte-identical sessions
and exact identical expansions to `int-radix` on all 8 demos**:

| board | `float` median s (`ns/exp`) | `int-radix` median s (`ns/exp`, Δ) | `int-fradix` (`ns/exp`, Δ vs `int-radix`) | `int-dial` (`ns/exp`, Δ vs `int-radix`) | router routed `float -> int` | exp Δ |
|---|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 0.05 (1035.3) | 0.05 (998.6, -3.5%) | 0.05 (979.5, -1.9%) | 0.05 (1006.3, +0.8%) | 20 -> 20 | +0.6% |
| `complex_hierarchy` | 0.33 (322.7) | 0.31 (332.6, +3.1%) | 0.31 (330.7, -0.5%) | 0.32 (340.9, +2.5%) | 112 -> 112 | -8.7% |
| `multichannel_mixer-unrouted` | 1.00 (198.1) | 1.05 (177.7, -10.3%) | 1.10 (185.3, +4.3%) | 1.09 (183.7, +3.4%) | 160 -> 160 | +18.1% |
| `pic_programmer` | 1.07 (200.8) | 0.97 (212.7, +5.9%) | 0.91 (198.3, -6.8%) | 1.03 (225.1, +5.8%) | 125 -> 125 | -13.7% |
| `StickHub` | 2.23 (337.0) | 1.94 (266.1, -21.0%) | 2.01 (275.8, +3.6%) | 1.96 (269.3, +1.2%) | 231 -> 228 | +9.9% |
| `interf_u` | 10.57 (184.9) | 7.71 (172.9, -6.5%) | 7.60 (170.5, -1.4%) | 7.88 (176.6, +2.1%) | 198 -> 193 | -22.0% |
| `kit-dev-coldfire-xilinx_5213` | 54.12 (281.2) | 44.15 (246.4, -12.4%) | 45.04 (251.4, +2.0%) | 44.42 (247.9, +0.6%) | 525 -> 523 | -6.9% |
| `video` | 144.46 (202.0) | 134.54 (206.6, +2.3%) | 137.73 (211.5, +2.4%) | 137.30 (210.8, +2.1%) | 1360 -> 1356 | -8.9% |

Item 30 is recorded as **not kept** and added to `AGENTS.md`'s ruled-out list: `128/181` lost 14
routed connections across 4 demos, took extra passes on 2 demos, moved expansions outside ±5% on 7
of 8 demos, and did not approach the 15% lower `ns/exp` bar on `interf_u` (-6.5% unresolved) or
`coldfire` (-12.4% unresolved; quiet Round 2 -2.3%) while slowing `video` (+2.3%). Re-profiling
`s7_fradix` on `interf_u` (`open_list` 18.47% -> 17.23%) confirmed that the A* loop on Zen 5 is
cache-latency and memory-bandwidth bound rather than floating-point ALU bound.



## Item 29 on the PC, 2026-11-23

At `9557422`, median video wall time was 186.12 s off and 399.39 s on. The full per-board medians, ranges, phase seconds and thread comparisons cover eight demos and 21 KRT boards in the [29-board PC evidence](../bench/sweeps/2026-11-23_item29-pc/README.md).

## Item 29: what the escape planner costs on today's `main` (2026-11-22; counts, then the PC's times)

**Times, on Lee's PC** (`main` `54edc04`, Clang 23.1.6, `--threads 32 --large-pages`, three
interleaved rounds, median and range; the PC not known to be idle): video 286.16 s
[284.14..292.05] with the planner against 153.89 s [153.88..156.38] without, 1.86x the time for
2.005x the expansions; coldfire 62.60 s [62.24..62.73] against 51.48 s [51.39..54.08], 1.22x for
1.50x. The six smaller boards route identically and differ by 0.95x to 1.05x, not resolved. Raw
files: `bench/sweeps/2026-11-22_item29-planner-retest/pc-ab-planner-vs-default.*`.

`main` `a29d38c` (after items 9 and 10), all 8 demos at default settings and with
`--escape-planner`, KiCad 10.0.8. **Counted on a 2-core cloud machine: expansions, routed
connections, vias and sessions do not depend on the machine, and no time was taken.** The archived PC phase times put video's negotiation at a median
103.21 s off and 203.40 s on. All three rounds per board and setting are in
[pc-phase-seconds.csv](../bench/sweeps/2026-11-22_item29-planner-retest/pc-phase-seconds.csv). The cloud counts and raw results are in the
[item 29 sweep](../bench/sweeps/2026-11-22_item29-planner-retest/README.md). The default run reproduces record `pc/0003` exactly on all 8 boards.

| board | KiCad routed, off | planner | new DRC, planner | vias, off | planner | expansions, off | planner | planner / off |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| the six smaller boards | 839/883 | 839/883 | 0 | 188 | 188 | 75,221,253 | 75,221,253 | 1.000x (sessions identical) |
| `kit-dev-coldfire-xilinx_5213` | 516/534 | 532/534 | 0 | 297 | 416 | 192,474,031 | 287,853,392 | 1.496x |
| `video` | 1347/1458 | 1365/1458 | 0 | 707 | 1044 | 715,031,871 | 1,433,824,185 | 2.005x |
| all 8 | 2702/2875 | 2736/2875 | 0 | 1192 | 1648 | 982,727,155 | 1,796,898,830 | 1.828x |

Where the extra expansions are:

| phase | coldfire, off | coldfire, planner | video, off | video, planner |
|---|---:|---:|---:|---:|
| negotiation | 106,809,538 (16 passes) | 210,566,908 (23 passes) | 510,705,762 (15 passes) | 1,099,807,692 (12 passes) |
| endgame | 7,604,042 | 12,594,886 | 58,963,135 | 106,548,523 |
| second chance | 27,660,180 | 21,001,858 | 93,834,759 | 171,476,443 |
| repair | 33,004,227 | 14,938,809 | 0 | 0 |
| clean-up and its second chance | 17,396,044 | 28,750,931 | 51,528,215 | 55,991,527 |

- **Negotiation holds it**: all of coldfire's net increase and 82% of video's. On coldfire the
  planner run takes seven more passes and each costs more; on video it takes three fewer, and a
  pass costs 2.7x as much for about the same number of searches (40,800 expansions per search
  against 15,900).
- **Item 9 changed the planner's place on coldfire.** Before it the planner run took 0.81x the
  default's expansions (236,854,861 against 293,620,764: the gate's baselines before `354b529`).
  Item 9 cut the default by 34.45% and the planner run rose by 21.5%: it is 1.50x now. The
  planner saved work on coldfire; it now costs work. On video it doubled the work before and
  doubles it now.
- **Observed on video, not explained**: searches that find a path inside their coarse-grid
  corridor fall from 95.0% (13,865 of 14,601) to 82.2% (9,500 of 11,557) with the planner. On
  coldfire the share stays at 94.0%. It fits item 15's hypothesis about the escapes' fixed
  copper, and nothing here tests it.
- **Determinism with the planner on** (`tools/determinism.py`, 2 threads twice and 1 thread
  once): all 8 boards pass.
- **Checked again after item 11 merged** (`main` `9ecbdb9`): all 16 sessions, expansions and
  searches are the same.
- **A screen, two boards, one run: `--escape-planner` with `--global-route`.** coldfire 516/534
  (the planner alone 532), 401 vias, 216,131,523 expansions; video 1308/1458 (default 1347, the
  planner alone 1365), 999 vias, 766,839,746 expansions; 0 new DRC. The expansions fall and the
  planner's gain is lost: the two options do not add up as they stand.

## Item 32: allocator and profile-guided build on Lee's PC (2026-11-22)

Two changes to the build that must leave every route as it is, measured on the PC (pull request
#69). 32 threads, the 8 demos, interleaved rounds, the PC in use. **Every session and expansion
count is identical across all seven builds tried** (Clang 23.1.6: default, mimalloc, link-time
optimisation, profile-guided; MSVC 19.52: default, `/LTCG`, profile-guided).

| build (Clang) | sum of medians (s) | resolved |
|---|---|---|
| default | 217.5 | |
| mimalloc 3.7.0 (`KR_MIMALLOC`) | 220.1 | video slower, 0.98x |
| link-time optimisation (`KR_LTO`) | 216.5 | nothing |
| profile-guided with it (`KR_PGO`) | 212.3 | video faster, 1.01x |

Five rounds of the profile-guided build on the three largest boards: coldfire 51.1 to 48.6 s
(1.05x, resolved), interf_u 1.07x and video 1.01x not resolved. Its training boards were
pic_programmer, StickHub and interf_u. MSVC against Clang, three rounds on a busier PC: 241.0 s
against 242.2 s, nothing resolved but multichannel_mixer (MSVC 0.97x).

**Kept: none as a default.** The allocator buys nothing because the search does not allocate.
The profile-guided build is worth 1% to 5% on the large boards and costs a two-stage build; it
is a candidate for release binaries and nothing more until Lee says. The build options stay,
off. Tables, raw runs and the scripts are in
[bench/sweeps/2026-11-22_item32-build-experiments](../bench/sweeps/2026-11-22_item32-build-experiments/README.md).

## Hot-loop `std::max` fix on Lee's PC and Linux (2026-11-23)

Replacing the four hot-loop `std::max(std::initializer_list<double>)` expressions across three lines
in `src/router_search.cpp` (two in `dist_to_pad` on lines 2121–2122 and two in `make_corridor` on
line 1927, plus single `decode` in `dist_to_pad`) with binary `std::max(0.0, std::max(...))`
eliminates MSVC STL's non-inlined `vector_algorithms.cpp` dispatch on Windows without changing any
route. Measured on Lee's PC (`AMD Ryzen 9 9950X3D2`, 3 interleaved rounds, all 8 KiCad 10.0.8 demos,
`--large-pages --require-identical`, PC in use, base `main` `e5ae357`; full tables and raw JSON in
[bench/sweeps/2026-11-23_dist-to-pad-max](../bench/sweeps/2026-11-23_dist-to-pad-max/README.md);
full KiCad 10.0.8 round-trip PC record `pc/0005` in [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md)):

- **Windows 11 Pro (`Clang 23.1.6`, MSVC STL 14.52):** sum of medians **200.54 s -> 171.42 s**
  (**1.17x**, `-29.12 s`, `-14.5%`), with resolved wins on 5 of 8 demos: `StickHub` **1.45x**
  (`1.92 -> 1.32 s`), `coldfire` **1.28x** (`47.35 -> 37.04 s`), `multichannel_mixer` **1.21x**
  (`0.96 -> 0.80 s`), `complex_hierarchy` **1.17x** (`0.26 -> 0.22 s`), `video` **1.14x**
  (`140.34 -> 122.88 s`), and `pic_programmer` `1.13x` / `interf_u` `1.05x` / `ecc83-pp` `0.99x`
  not resolved.
- **Linux check (WSL2 Ubuntu 24.04, `GCC 13.3.0`, `libstdc++`):** sum of medians **178.15 s ->
  177.32 s** (`1.005x`), all 8 demos `not resolved` (zero regression). All 96 sessions across both
  operating systems and both variants match byte for byte (`--require-identical` passed on both, and
  Windows/Linux `.ses` SHA-256 hashes match on all 8 demos).

## GCC with libstdc++ against Clang on Lee's PC (2026-11-28)

Lee asked whether C++23, or GCC and libstdc++, could make the router faster. Measured on the PC
(`main` `111d29b`, 3 interleaved rounds, all 8 demos, `--threads 32 --large-pages`, PC in use):
GCC 16.2.0 (MinGW-w64, libstdc++, `-static`) against Clang 23.1.6 (MSVC STL). **Sum of medians
176.07 s against 176.09 s; no board resolved; every session and expansion count identical.** The
GCC build passes 353 of 353 tests with warnings as errors, and large pages work under MinGW.
With the `std::max` fix above in place, the two standard libraries are level on this code. No
C++23 feature targets the hot path, so the build stays C++20. Details in
[bench/sweeps/2026-11-28_gcc-vs-clang](../bench/sweeps/2026-11-28_gcc-vs-clang/README.md).

## Why `video` runs on one thread (2026-11-22, Lee's PC)

Profiled on Lee's PC (`AMD Ryzen 9 9950X3D2`, Clang 23.1.6 `-O3 -g -gcodeview -ffp-contract=off`,
`--large-pages`, `main` `54edc04`) to explain why `video` uses ~1.03x CPU/wall at both 4 and 32
workers. Raw profiles, the Windows cycle-gated stack/concurrency profiler source
(`win_video_prof.cpp`), and analysis script:
[bench/profiles/2026-11-22_video-single-thread](../bench/profiles/2026-11-22_video-single-thread/README.md).

- **Per-poll thread cycle activity (`32,769` polls averaging `4.75 ms/poll`, 4 workers):** **95.86%**
  of polls show only **1 thread accumulating `> 50k` cycles** since the previous check (`2` active:
  `3.15%`, `3`: `0.54%`, `4`: `0.41%`; these are per-poll activity shares rather than exact
  wall-time or instantaneous-concurrency shares because each poll covers a variable-length window
  and synchronous stack walks make multi-thread polls slightly longer — `win_video_prof.cpp` now
  also records per-bucket elapsed microseconds for future runs). By recorded `QueryThreadCycleTime`
  active poll deltas (`> 50k` cycles per live-thread poll in this capture, omitting sub-50k bursts,
  pre-discovery cycles, and post-last-poll cycles; `win_video_prof.cpp` now records cumulative
  counters directly for future runs), the routing thread holds **90.13%** of recorded active CPU
  cycles (`total/main = 1.109x`). Even inside `negotiate 1..15` (`68.22%` of active CPU
  samples), `88.0%` of samples came from 1-active-thread polls; post-negotiation (`second chance`
  `15.76%`, `cleanup` `7.83%`, `endgame` `6.82%`, `static_build` `0.22%`) is `100.0%` in
  1-active-thread polls (`30.6%` of active CPU samples; non-negotiation phases take `41.94 s` /
  `31.8%` of wall time in `video_prof.json`, including `0.50 s` in zero-expansion phases).
- **Expansion-work speedup estimates (`--profile-nets`, `3,827` net tasks across `2,619` batches):**
  *(uniform cost-per-expansion assumption, not exact wall-time bounds: negotiation averages
  `176.0 ns/exp` vs `202.8 ns/exp` post-negotiation, and `13.83%` of active CPU sits in
  non-expansion `route_connection` tree scanning)*
  - Current disjoint `net_window()` batches give **1.0786x** (4w) and **1.0792x** (32w or infinite
    workers) on negotiation expansion work, and **1.0549x** (4w) vs **1.0553x** (32w, a **+0.040%**
    difference in critical-path expansion work) on total expansions. `76.6%` of negotiation
    expansions (`2,081 / 2,619` batches) are `size = 1` batches and `97.8%` sit in `size <= 4`.
    Within the `538` multi-net batches, `68.7%` of expansions sit in the single heaviest net
    (`1.46x` expansion-work ratio).
  - `video`'s grid is `3445 x 1181` (`2.92:1` wide), and `net_window()` inflates every pad bbox by
    `max(30, 0.5 * span)` in both axes, making all 15 costliest nets claim `100.0%` of the board
    (median `2.63x` larger than the actual search `read` box). Infinite lookahead produces the exact
    same `2,619` batches.
  - **Counterfactual expansion-work estimates** *(caution: computed from one profiled run of one
    board under a uniform cost-per-expansion assumption; the full-pass figure also assumes zero
    overhead and zero conflicts between concurrent nets, so it is an upper-bound work estimate, not
    a wall-time forecast)*: an oracle using each net's exact `read ∪ route_old ∪ route_new` box
    only raises negotiation expansion-work parallelism to **1.30x** (**1.20x** whole-run, avg `2.33`
    nets/batch), because `video`'s buses genuinely cross the same central corridor (`mean read =
    13.9%`, `p75 = 28.7%`). Running all nets of a pass concurrently (overlapping) has a **19.90x**
    negotiation expansion-work estimate (top net `+5V` is `4.93%`, `GND` `3.23%`) and **3.11x** on
    total expansions with 1-thread post-neg — showing that item 12's disjoint-window model cannot
    unlock `video`, and that item 13 owns a third of the run (`second chance`, `cleanup`,
    `endgame`).
  - In PR #75's 32-worker `--first-pass-at-once` PC A/B, lazy per-worker `Ctx` allocation/first-touch in
    `negotiate 1` added ~17 s of CPU (`worker_busy_seconds` sum `4.25 s -> 21.38 s`) for a `2.08 s`
    wall saving on pass 1.
- **Hot-thread active-CPU breakdown (`34,541` samples):** `search_window` core `33.91%`,
  `RadixHeap` `17.43%`, **`route_connection` `dist_to_pad` + tree scan `13.83%`** (`18.66%` of
  `negotiate`), `via_check` `11.94%` (`src/router_search.cpp:661` is the single hottest line at
  `4.65%`), `CoarseHeuristic` + `FineBackwardHeuristic` `9.31%` (`34.2%` of `second chance`,
  `28.7%` of `cleanup`, `24.5%` of `endgame`), `FastDiv` `2.30%`, obstacle legality `2.33%`,
  `stamp_net` `2.19%`. Of `route_connection`'s `13.83%`, **`10.41%`** (plus `0.68%` in
  `make_corridor`) sits in four `std::max({0.0, ...})` expressions across three lines
  (`src/router_search.cpp:2121-2122`, `:1927`), where MSVC's `initializer_list` overload dispatches
  to a non-inlined library routine (`vector_algorithms.cpp`) — the same hotspot earlier noted on
  `coldfire`.

## Item 13: the second chance and repair run ahead on replicas (2026-11-22; counts, then the PC's times)

**Times, on Lee's PC** (`c3523d7` against `main` `54edc04`, Clang 23.1.6, `--large-pages`, three
interleaved rounds, sessions identical in all five variants; the PC not known to be idle
throughout). At 8 threads the whole run is 39.66 s against `main`'s 44.02 s on coldfire (1.11x)
and 126.20 s against 132.56 s on video (1.05x). The five phases after negotiation together are
1.27x faster at 8 threads than at 1 on coldfire and 1.20x on video, so the item's 3x is not met;
the second chance alone is 1.88x and 1.46x faster, repair 1.11x on coldfire, and the endgame and
clean-up (not built) do not move. At 1 thread and with `--speculate 1` the branch is `main`
within the spread. Tables: `bench/sweeps/2026-11-23_item13-pc-threads/README.md`.

**Peak private memory on the PC at 8 threads** (one run each, `--large-pages`): video 6,465 MB
by default against `main`'s 2,727 MB, and 11,940 MB with `--speculate 8`; coldfire 6,878 MB
against 1,835 MB; with `--speculate 1`, `main`'s exactly. **For that memory the run-ahead is
opt-in since 2026-11-23** (`--speculate 1` is the default; "by default" above is now
`--speculate 0`).

Nothing here is a time: the cloud machine has two cores shared with other sessions. The times are
to be taken on the PC ([PLAN.md](PLAN.md), item 13, says which runs).

**Where the work after negotiation is today** (`main` `a29d38c`, one thread, expansions, the cloud
machine; the same on any machine):

| board | all | negotiation | endgame | second chance | repair | clean-up | second chance after clean-up |
|---|---:|---:|---:|---:|---:|---:|---:|
| interf_u | 57,178,706 | 21,761,753 | 2,268,689 | 10,897,051 | 17,325,470 | 4,019,045 | 906,698 |
| coldfire | 192,474,031 | 106,809,538 | 7,604,042 | 27,660,180 | 33,004,227 | 9,410,344 | 7,985,700 |
| video | 715,031,871 | 510,705,762 | 58,963,135 | 93,834,759 | 0 | 51,528,215 | 0 |

On video the work budget is gone before repair starts, so repair and the second chance after
clean-up do nothing there: of the four phases this item names, only the second chance has units
on video, and the endgame and clean-up (110 M of the 204 M after negotiation) are untouched by
what is built.

**What the units are made of** (one run with every post-negotiation search logged). coldfire's
second chance is 31 net attempts of 0.0 M to 6.1 M expansions, 64 whole-board detour searches
holding 19.6 M of its 27.7 M; its clean-up is 98 attempts of which 42 change the board; its
endgame 58, nearly all of which change it. That is why the second chance and repair are run
ahead whole (attempts that mostly change nothing) and the endgame and clean-up are not.

**With `--speculate`** (opt-in since 2026-11-23; these runs were made when it was on by default, which is now `--speculate 0`: with 2 threads, one replica; sessions byte-identical to
`main`'s and expansions equal on all nine boards routed, video among them at the default width). Units handed to the crew, units taken,
and the phase's expansions that came from them:

| board | width | phase | units | taken | from units run ahead | of the phase's | wasted by the crew |
|---|---:|---|---:|---:|---:|---:|---:|
| interf_u | 2 | second chance | 26 | 21 | 8,399,247 | 10,897,051 | 0 |
| interf_u | 2 | repair | 15 | 5 | 5,232,499 | 17,325,470 | 1,583,400 |
| interf_u | 4 | second chance | 34 | 21 | 8,399,247 | 10,897,051 | 475,145 |
| interf_u | 4 | repair | 33 | 5 | 5,232,499 | 17,325,470 | 13,445,176 |
| coldfire | 2 | second chance | 59 | 49 | 24,922,295 | 27,660,180 | 28,065 |
| coldfire | 2 | repair | 35 | 31 | 13,576,772 | 33,004,227 | 337,000 |
| coldfire | 2 | second chance after clean-up | 17 | 13 | 7,676,584 | 7,985,700 | 47,539 |
| coldfire | 3 | second chance | 69 | 49 | 24,922,295 | 27,660,180 | 1,700,817 |
| coldfire | 3 | repair | 37 | 31 | 13,576,772 | 33,004,227 | 3,257,718 |
| coldfire | 3 | second chance after clean-up | 21 | 13 | 7,676,584 | 7,985,700 | 2,237,918 |
| video | 2 | second chance | 247 | 190 | 79,467,451 | 93,834,759 | 675,724 |

The units taken are the same at every width; the wasted figure depends on timing. The share from
units run ahead says how much of a phase the routing thread no longer searches for; it is not a
speed-up. The routing thread still does every stamp and conflict check of those units, and the
units it runs itself (the first after each change of the board, the first of each repair round)
run beside the crew's. On interf_u's repair the crew at width 4 wasted three quarters of what
the phase costs, because five repairs pay there and each cancels what was started ahead:
that phase may gain nothing.

**Memory** (peak resident, the cloud machine): interf_u 121 MB alone, 253 MB with one replica,
362 MB with two; coldfire 730 MB, 1,638 MB and 2,341 MB; video 1,416 MB alone at one thread and
3,133 MB at two threads with one replica.

## Item 28: how negotiation converges, per pass, on all 8 demos (2026-11-23; counts, Lee's PC)

The per-pass record of the default (`--profile-nets`, read by `tools/convergence.py`), at
`00546dc` (`main` `94b14aa` merged in); expansions, which are the same on every machine. Each
board's table of passes is in
[bench/sweeps/2026-11-23_item28-screen/default-per-pass.md](../bench/sweeps/2026-11-23_item28-screen/default-per-pass.md).

| board | routed | passes | negotiation exp | pass 1 | last pass | last/first | nets in the last pass | in conflict at the end |
|---|---|---|---|---|---|---|---|---|
| pic_programmer | 125/125 | 17 | 4,948,442 | 471,811 | 211,852 | 0.45 | 3 | 2 |
| StickHub | 231/233 | 40 | 5,964,413 | 284,358 | 16,862 | 0.06 | 2 | 2 |
| complex_hierarchy | 112/112 | 9 | 911,873 | 222,856 | 6,788 | 0.03 | 1 | 0 |
| ecc83-pp | 20/20 | 2 | 51,968 | 30,284 | 21,684 | 0.72 | 6 | 0 |
| multichannel_mixer-unrouted | 160/200 | 10 | 3,858,093 | 408,249 | 40,881 | 0.10 | 3 | 0 |
| interf_u | 198/200 | 19 | 21,761,753 | 884,247 | 1,342,471 | 1.52 | 43 | 41 |
| kit-dev-coldfire-xilinx_5213 | 526/543 | 16 | 106,811,839 | 5,720,383 | 5,636,417 | 0.99 | 67 | 68 |
| video | 1360/1471 | 15 | 510,705,762 | 20,046,706 | 34,618,249 | 1.73 | 222 | 227 |

- **pic_programmer**: from pass 9, 2 to 4 nets in conflict a pass, yet each pass costs 31% to
  45% of the first, because the nets are large (GND, `/pic_sockets/VCC_PIC`, `/DATA-RB7`) and
  are rerouted whole: the most expensive net takes 40% to 58% of its pass. They move round one
  small patch and never trade the same cells twice in the last five passes.
- **StickHub**: `+1V8` and `+3.3V` are in conflict in all 40 passes (in the last five in one
  small region, at different cells each pass); the pass limit ends it.
- **interf_u, coldfire, video**: the last pass costs 1.52x, 0.99x and 1.73x the first, with 34,
  53 and 187 nets in conflict in every one of the last five passes: they are not converging when
  negotiation stops.

**The candidates (`--converge`), 24 variants, none kept.** Every variant that halves
pic_programmer's expansions loses StickHub connections (2 to 9); every one that loses nothing
falls short of the halving. The best of those, `tail-partial=8`, takes pic_programmer from
5,311,093 to 3,247,528 expansions (0.611x), leaves interf_u, coldfire and video byte-identical,
and costs StickHub 14% more. `soft-margin` routes 11 more connections on coldfire and 34 more on
video but 5 fewer on StickHub and interf_u together (no DRC was run on it). Every figure is in
[bench/sweeps/2026-11-23_item28-screen/README.md](../bench/sweeps/2026-11-23_item28-screen/README.md).

## Item 12: disjoint padded-corridor upper bound on all 8 demos (2026-11-24; counts)

Measured at `origin/main` `d9d00429` with `--profile-corridors` (`src/corridor_profile.hpp`), all 8
KiCad 10.0.8 demos at default routing settings (timing to be measured on the PC in its own slot; all
figures here are machine-independent A\* expansion counts, matching `FULL_BASELINES` `pc/0006` on
every board). Each negotiation search's domain is dilated by its Euclidean clearance-and-margin disk
`max(0, max(stamp_r, via_stamp_r) - 0.5*w_def) + m`, and evaluated on 8 workers under exact 2D row-span
geometry (`[...]` adds `--first-pass-at-once`):

| board | passes | neg. expansions (% of run) | explicit corridor % | confined (`corr+win`) % | `confined` fixed-order DAG 8w | `confined` unordered LPT 8w | `confined` oracle 8w | `expanded` oracle 8w | `path` DAG 8w |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 2 | `51,968` (`100.0%`) | `0.0%` | `63.7%` | `1.00x` `[1.32x]` | `1.02x` `[1.33x]` | `1.02x` `[1.33x]` | `1.70x` `[1.70x]` | `1.60x` `[1.63x]` |
| `interf_u` | 19 | `21,761,753` (`38.1%`) | `23.9%` | `98.9%` | `1.11x` `[1.15x]` | `1.61x` `[1.65x]` | `1.64x` `[1.68x]` | `2.46x` `[2.49x]` | `2.53x` `[2.60x]` |
| `pic_programmer` | 17 | `4,948,442` (`93.2%`) | `31.9%` | `100.0%` | `1.21x` `[1.30x]` | `2.37x` `[2.47x]` | `2.42x` `[2.52x]` | `3.23x` `[3.28x]` | `2.08x` `[2.20x]` |
| `StickHub` | 40 | `5,964,413` (`89.9%`) | `0.0%` | `88.0%` | `1.00x` `[1.04x]` | `1.03x` `[1.06x]` | `1.03x` `[1.06x]` | `2.64x` `[2.65x]` | `1.51x` `[1.54x]` |
| `multichannel_mixer-unrouted` | 10 | `3,858,093` (`87.4%`) | `71.7%` | `100.0%` | `1.60x` `[1.67x]` | `3.31x` `[3.17x]` | `3.45x` `[3.28x]` | `4.69x` `[4.29x]` | `2.03x` `[2.10x]` |
| `complex_hierarchy` | 9 | `911,873` (`89.4%`) | `42.4%` | `100.0%` | `1.18x` `[1.35x]` | `1.84x` `[1.98x]` | `1.98x` `[2.08x]` | `3.96x` `[3.34x]` | `1.84x` `[1.91x]` |
| `kit-dev-coldfire-xilinx_5213` | 16 | `106,811,839` (`55.5%`) | `87.7%` | `100.0%` | `1.27x` `[1.32x]` | `3.35x` `[3.46x]` | **`4.19x`** `[4.31x]` | `4.77x` `[4.89x]` | `1.58x` `[1.64x]` |
| `video` | 15 | `510,705,762` (`71.4%`) | `79.5%` | `100.0%` | `1.38x` `[1.43x]` | `4.32x` `[4.40x]` | **`4.89x`** `[4.96x]` | `5.63x` `[5.71x]` | `1.80x` `[1.86x]` |

The stop rule applies when each search reserves its whole recorded, clearance-padded 2D domain for all its expansions. With eight workers the ceilings are 4.19x on coldfire and 4.89x on video. Reserving only padded expanded cells gives 4.77x and 5.63x. On video the unordered LPT simulation gives 4.74x for expanded cells. The 5.63x ceiling leaves 5x open with another schedule. The fixed-order DAG figures also describe one list schedule. Determinism alone does not require the original commit order. Per-pass tables and the global-route check follow.
  [bench/sweeps/2026-11-24_item12-corridors/README.md](../bench/sweeps/2026-11-24_item12-corridors/README.md).

## Item 291: wide-batch corridor profiles (2026-12-25; counts, `PC in use, screen only`)

`--profile-corridors` now records all negotiation passes in default `--wide-batch` mode
(`src/router_negotiate.cpp`, `GridRouter::merge_corridor_batch`). Verification on `glasgow_revC`,
`lpddr4-test-board`, `video` and synthetic `video-4x` (`PC in use, screen only`, ordinary pages,
KiCad `10.0.9`, no exclusive speed claims;
[bench/sweeps/2026-12-25_item291-wide-batch-corridor-profile/README.md](../bench/sweeps/2026-12-25_item291-wide-batch-corridor-profile/README.md))
confirms 20/20 negotiation pass coverage, byte-identical `.ses` output (`on == off`), exact repeat
equality and exact thread-count equality (`1t == 4t == 8t`, plus `8t == 16t` on `video-4x`). On
`video-4x` (5,832 connections, 3,271,902,951 negotiation expansions across 97,682 searches), 100.0%
of negotiation expansions stay confined on all 20 passes, with 8-worker expanded-footprint oracle
bounds of 8.00x on passes 1 to 12 and 5.06x to 7.78x on passes 13 to 20. An exclusive PC timing
slot is still required to measure the `< 2%` route-time overhead gate.

## Item 40: the 35 reverse-only paths under KiCad DRC, and 8-demo `self_check` (2026-12-13; counts)

The 35 historical default-settings `reverse-only` explanations (`29` on `video`, `6` on
`kit-dev-coldfire-xilinx_5213`, zero on the other six demos) were replayed through KiCad 10.0.8
native DRC on their diagnostic-matched reconstructions
([bench/sweeps/2026-11-23_item40-reverse-paths/README.md](../bench/sweeps/2026-11-23_item40-reverse-paths/README.md),
analysed in [bench/sweeps/2026-11-24_item40-check-agreement/README.md](../bench/sweeps/2026-11-24_item40-check-agreement/README.md)):

| board | cases | KiCad-clean | KiCad-refused | refused DRC errors (all 93 against copper moved by `pull_tight`) |
|---|---:|---:|---:|---|
| `video` | 29 | 7 | 22 | 42 `clearance`, 38 `shorting_items`, 4 `tracks_crossing` (84) |
| `kit-dev-coldfire-xilinx_5213` | 6 | 1 | 5 | 5 `clearance`, 4 `shorting_items` (9) |
| **Total** | **35** | **8** | **27** | **47 `clearance`, 42 `shorting_items`, 4 `tracks_crossing` (93)** |

- **8 KiCad-clean paths:** every one of their 20 reverse blockers was a via of another net clear by
  5.6 to 89.4 µm, inside the old `+2m` rim of a padded via disk.
- **27 KiCad-refused paths:** all 93 KiCad errors were against tracks that `pull_tight` straightened
  *after* `export_result()` ran `--explain-unrouted` on the pre-smoothing grid.

With padded-disk rim hits confirmed against exact copper geometry in both directions and `+2m`
bloat removed from `count_m_` (PR #112, `pc/0015` and `krt-boards/0008`), `reverse-only` dropped
from `35` to **`0`** on all 8 demos (confirmed both pre-`pull_tight` and after moving
`--explain-unrouted` to run post-`pull_tight`), with `0` new KiCad 10.0.8 DRC violations on all 29
benchmark boards (`2,792/2,835` demos, `+88`; `3,643/4,688` KRT, `+118`). Lee accepted both missed
bars as trades (2026-11-24 and 2026-11-30: `interf_u` at `197/200` and `video` `+61.3%` expansions
for `+77` connections).

`RouterOptions::self_check` with post-`pull_tight` `--explain-unrouted` passed on all 8 demos
(including `video`) with `0` failures (`forward_reverse = 0`, all other self-check counters `0`,
and `.ses` output byte-identical to default `pc/0015`; full table in
[bench/sweeps/2026-12-13_c2-item40-closeout/README.md](../bench/sweeps/2026-12-13_c2-item40-closeout/README.md)):

| board | routed | routing expansions (= `pc/0015`) | `self_check.runs` | `class_compared` | `forward_reverse` | `failures` | post-smooth `reverse-only` |
|---|---:|---:|---:|---:|---:|---:|---:|
| `ecc83-pp` | 20/20 | 51,955 | 6 | 0 | 0 | 0 | 0 |
| `interf_u` | 197/200 | 28,295,293 | 230 | 5,887,988 | 0 | 0 | 0 |
| `pic_programmer` | 125/125 | 6,497,388 | 36 | 3,020,799 | 0 | 0 | 0 |
| `StickHub` | 224/226 | 3,252,462 | 98 | 0 | 0 | 0 | 0 |
| `multichannel_mixer-unrouted` | 160/160 | 3,183,005 | 48 | 0 | 0 | 0 | 0 |
| `complex_hierarchy` | 112/112 | 1,022,729 | 11 | 2,123,590 | 0 | 0 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 530/534 | 116,027,594 | 363 | 98,243,975 | 0 | 0 | 0 |
| `video` | 1,424/1,458 | 1,162,163,375 | 1,346 | 3,581,482 | 0 | 0 | 0 |
| **Total** | **2,792/2,835** | **1,320,493,801** | **2,138** | **112,857,834** | **0** | **0** | **0** |

## Step M5: post-`#112` profile on Lee's PC (2026-12-14, exclusive quiet slot)

Measured on Lee's PC (`AMD Ryzen 9 9950X3D2`, 16 cores / 32 threads, 125.6 GiB Windows-reported RAM,
Windows 11 Pro) with AMD clang `24.0.0git` (`522f87a2`, Ninja Release, `-O3 -DNDEBUG -ffp-contract=off`)
and KiCad `10.0.8` under the Step M2 PC timing protocol (exclusive quiet slot, `0` competing processes,
ordinary pages, untimed warm-up, `High performance` power plan with idle sleep disabled, `>= 3`
interleaved rounds per board). Interleaves `d65d7b4` (after `#113`, `pc/0014`) against `95482ad`
(after `#112`, `pc/0015`) and checks `origin/main` (`5785ea15`, adding Step H5 bounded clearance
memory). Full tables, per-phase `ns/exp`, Step S11 PC-seconds translation, and symbolized CPU stacks:
[bench/profiles/2026-12-14_m5-post-112-profile](../bench/profiles/2026-12-14_m5-post-112-profile/README.md).

### Interleaved A/B timing, `ns/expansion` and peak memory

Every run within an arm produced identical expansions and byte-identical `.ses` output; `main`
(`5785ea15`) matched `95482ad` byte for byte on all 4 boards and sped up multi-class `coldfire` by
`3.6%` (`58.64 s -> 56.56 s`, non-overlapping ranges).

| board | `d65d7b4` wall (s) | `95482ad` wall (s) | `95482ad / d65d7b4` (exp × `ns/exp`) | `main` `5785ea15` wall (s) | `d65d7b4 -> 95482ad` `ns/exp` | peak WS / commit on `main` (MiB) |
|---|---:|---:|---|---:|---:|---:|
| `multichannel_mixer-unrouted` | 1.003 `[0.991..1.042]` | 0.990 `[0.890..0.991]` | 0.99x (`0.70x` × `1.40x`, not resolved) | 0.937 `[0.922..0.975]` | 187.6 -> 262.9 | 840 / 837 |
| `kit-dev-coldfire-xilinx_5213` | 51.01 `[49.84..52.59]` | 58.64 `[57.75..58.76]` | **1.15x** (`0.61x` × `1.89x`) | **56.56** `[56.37..56.80]` | 266.9 -> 503.6 | 2,079 / 2,087 |
| `glasgow_revC` | 50.43 `[50.31..50.45]` | 107.52 `[106.98..108.42]` | **2.13x** (`1.37x` × `1.56x`) | 107.72 `[107.22..108.18]` | 199.3 -> 310.4 | 480 / 480 |
| `video` | 172.35 `[171.96..174.20]` | 534.02 `[528.24..539.22]` | **3.10x** (`1.61x` × `1.92x`) | 526.60 *(1-run ref)* | 238.8 -> 459.3 | 2,795 / 2,842 |

Per-phase `ns/exp` on `video` (`d65d7b4 -> 95482ad`, router seconds): `negotiate` `202.8 -> 405.1`
(`1.998x`, `103.6 -> 370.2 s`, `15 -> 38` passes), `endgame` `245.8 -> 512.3` (`2.084x`), `second chance`
`345.4 -> 686.0` (`1.986x`), `cleanup` `274.4 -> 594.0` (`2.165x`), `layer-change reroute`
`1,250.8 -> 2,292.4` (`1.833x`). On `coldfire`: `negotiate` `218.1 -> 457.4` (`2.097x`), `second chance`
`308.6 -> 957.8` (`3.104x`), `repair` `317.9 -> 883.5` (`2.779x`), `cleanup` `250.2 -> 447.3` (`1.788x`).
Translating Step S11's `W=4` stop-rule menu into exclusive-slot `95482ad` PC seconds puts `video` at
`384.1 s` (`-149.7 s`, `-28.0%`) for zero lost connections (`M = 40M`, `K = 25`), `324.0 s` (`-209.8 s`,
`-39.3%`) for `-2` connections (`M = 20M`, `K = 16`), and `448.9 s` (`-84.9 s`, `-15.9%`) for `+1`
connection (`M = 50M`, `K = 30`).

### Ranked active-CPU hotspots on `main` (`5785ea15`)

Sampled on `-O3 -DNDEBUG -g -gcodeview` builds (`win_video_prof` + `llvm-symbolizer --inlining=true`),
comparing `d65d7b4` against `main` across all 4 boards (`video` `118,743` samples, `glasgow_revC`
`30,893`, `coldfire` `16,064`, `mixer` `220`; `>= 98.2%` of samples attributed):

| rank | component | 4-board est. s (% of 691 s) | `video` | `glasgow_revC` | `coldfire` | `mixer` |
|---:|---|---:|---:|---:|---:|---:|
| 1 | **S1: `#112` exact-copper rim & diagonal checks** | **284.5 s (41.2%)** | **44.20%** | **26.10%** | **41.98%** | **11.82%** |
| 2 | `search_window` core A* loop (`NodeRec` DRAM/LLC) | 188.6 s (27.3%) | 26.02% | 35.08% | 24.38% | 26.82% |
| 3 | **S3: `RadixHeap` open list** (refill `6.0%` `video`) | 67.0 s (9.7%) | 8.93% | 13.71% | 9.11% | 14.09% |
| 4 | `via_check` disk occupancy scan | 40.5 s (5.9%) | 6.36% | 4.45% | 3.85% | 7.73% |
| 5 | Obstacle-aware heuristics (`Coarse` + `FineBackward`) | 33.5 s (4.9%) | 5.45% | 2.29% | 4.12% | 4.09% |
| 6 | OS / CRT / `WorkerPool` sync & external | 12.5 s (1.8%) | 1.65% | 2.39% | 1.88% | 20.91% |
| 7 | **S2: `route_connection` tree scans & `dist_to_pad`** | 11.2 s (1.6%) | 1.03% | 4.11% | 2.46% | 1.36% |
| 8–14 | `stamp_net`, obstacle legality, `FastDiv`, `via_walk`, `make_corridor`, `track_occ_disk`, misc | 53.3 s (7.7%) | 6.36% | 11.87% | 12.22% | 13.18% |

Key takeaways for the speed queue:
- **Step S1 owns ~93% of the `#112` `ns/exp` regression** (`44.20%` of `video`, `41.98%` of `coldfire`,
  `26.10%` of `glasgow_revC`). It splits across exact geometry checks (`kr::norm` / `dist_point_segment`
  / `dist_segment_segment`: `20.98%` `video`, `24.03%` `coldfire`), per-net `std::lower_bound` in
  `any_exact_item` (`13.45%` / `10.73%`), the `O(N_nets)` loop + `boxes_overlap` (`7.40%` / `5.39%`),
  and MSVC `vector_algorithms.cpp` from `std::min/max({...})` in `src/geometry.cpp:94,120` (`2.33%` /
  `1.79%` / `2.74%` `glasgow_revC`), while `build_exact_items` is negligible (`0.03%–0.04%`). Crucially,
  **`segment_exact_conflict` on diagonal track moves in `search_window` (`src/router_search.cpp:1577`)
  is `18.44%` of `video`, `16.18%` of `glasgow_revC` (larger than `via_check`'s `9.12%`), and `10.82%`
  of `coldfire`** — Step S1 must speed up both `vertex_exact_conflict` and `segment_exact_conflict`
  (and on multi-class boards, `track_occupancy`: `8.53%` of `coldfire`).
- **Step S2 is low priority** (`1.03%` `video`, `2.46%` `coldfire`, `4.11%` `glasgow_revC` now that PR
  #78 removed `std::max({...})` from `dist_to_pad`).
- **Step S3 (`RadixHeap`)** is `8.9%–14.1%` today (~`16%–20%` once S1 lands); `pop()` min-scan is
  `1.54%–2.72%` while `pop()` bucket redistribution is `4.41%–7.14%`.

## Steps S9, S10, and MC1: `--wide-batch` thread & memory scaling on Lee's PC (2026-12-14, exclusive quiet slot)

Measured on Lee's PC (`AMD Ryzen 9 9950X3D2`, 16 cores / 32 threads, 128 GB RAM, Windows 11 Pro,
KiCad `10.0.8`) at `origin/main` `db388ae7` (AMD clang `24.0.0git`, Ninja Release `-O3 -DNDEBUG
-ffp-contract=off`) under the Step M2 PC timing protocol with Step M3 CCD1 main-thread pinning
(`--pin-main-cpu 20`, workers unrestricted on `0xffffffff`, ordinary pages, `0` competing processes,
High performance power plan with idle sleep disabled, `3` balanced rotated rounds per board after
warm-up). All `--wide-batch` arms produced byte-identical normalized `.ses` SHA-256 and exact
`pc/0019` expansion counts across `1t/4t/8t/16t/32t` (`coldfire`: `129,837,210`, `d58f7e527085`;
`video`: `742,281,059`, `1621f77e11af`), and `video` `def-32t` matched `pc/0018` (`1,170,228,205`,
`b3e7b0a092ac`). Full tables, per-pass breakdowns, and raw telemetry:
[bench/sweeps/2026-12-14_s9-s10-mc1-wide-batch-scaling](../bench/sweeps/2026-12-14_s9-s10-mc1-wide-batch-scaling/README.md).

| board | arm | workers | wall med `[min..max]` (s) | neg. (s, vs `1t`) | pre-C6 late (s, vs `1t`) | full late (s, vs `1t`) | `layer-change` (s) | eff. cores (`÷32`) | peak PF (MiB) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `coldfire` | `wb-1t` | 1 | 37.55 `[36.68..44.49]` | 16.90 (`1.00×`) | 10.90 (`1.00×`) | 20.06 (`1.00×`) | 8.94 | 0.99 (`3.1%`) | 748 |
| `coldfire` | `wb-4t` | 4 | 22.77 `[22.61..24.08]` | 6.18 (`2.73×`) | 6.84 (`1.59×`) | 15.96 (`1.26×`) | 8.92 | 1.67 (`5.2%`) | 1,709 |
| `coldfire` | `wb-8t` | 8 | 21.61 `[21.41..30.36]` | 5.41 (`3.13×`) | 6.58 (`1.66×`) | 15.54 (`1.29×`) | 8.76 | 1.78 (`5.6%`) | 2,689 |
| `coldfire` | `wb-16t` | 16 | 21.34 `[21.34..22.63]` | 5.56 (`3.04×`) | 6.44 (`1.69×`) | 15.25 (`1.32×`) | 8.60 | 2.04 (`6.4%`) | 4,288 |
| `coldfire` | `wb-32t` | 32 | 22.01 `[21.82..22.20]` | 5.57 (`3.03×`) | 6.59 (`1.65×`) | 15.57 (`1.29×`) | 8.78 | 2.30 (`7.2%`) | 6,985 |
| `video` | `wb-1t` | 1 | 176.73 `[176.01..178.23]` | 83.66 (`1.00×`) | 62.89 (`1.00×`) | 92.03 (`1.00×`) | 28.63 | 1.00 (`3.1%`) | 1,616 |
| `video` | `wb-4t-2g` *(default cap)* | 4 | 83.73 `[83.42..85.25]` | 24.40 (`3.43×`) | 29.68 (`2.12×`) | 58.23 (`1.58×`) | 28.22 | 2.17 (`6.8%`) | 3,799 |
| `video` | **`wb-8t`** | **8** | **72.55** `[71.70..72.75]` | **16.69 (`5.01×`)** | 25.87 (`2.43×`) | 54.61 (`1.69×`) | 28.42 | 2.70 (`8.4%`) | 6,346 |
| `video` | **`wb-16t`** | **16** | **68.57** `[67.59..69.78]` | **14.28 (`5.86×`)** | 24.60 (`2.56×`) | 52.98 (`1.74×`) | 28.04 | 3.36 (`10.5%`) | 10,635 |
| `video` | `wb-32t` | 32 | 68.69 `[68.24..68.77]` | 14.73 (`5.68×`) | 23.61 (`2.66×`) | 52.15 (`1.76×`) | 27.96 | 4.05 (`12.7%`) | 18,410 |
| `video` | `def-32t` *(baseline)* | 4 | 239.81 `[239.63..240.72]` | 146.74 (`0.57×`) | 61.71 (`1.02×`) | 91.81 (`1.00×`) | 29.63 | 1.04 (`3.2%`) | 3,007 |

- **Step S9 (Plan item 12):** Uncapped `8` workers on `video` clears the `>= 5.0×` negotiation bar
  (**`5.01×`**, `83.66 -> 16.69 s`; `16t` **`5.86×`**) and the expansion bar (`-36.57%` vs `def-32t`),
  whereas shipped `--max-scratch-mb 2048` caps `video` at `4` workers (**`3.43×`**, short) and
  `--wide-batch` remains `-19` routed connections below `def-32t` (`1410` vs `1429`, Step S7).
  Uncapped `8t` / `16t` already clear Step S8's `>= 3.00×` whole-board bar on `video` vs `def-32t`
  (**`3.31×`** / **`3.50×`**), while `wb-4t-2g` stays short (**`2.86×`**).
- **Step S10 (Plan item 13):** Short of `3.0×` on both boards under both definitions (`coldfire`
  `1.66×` pre-C6 / `1.29×` full; `video` `2.43×` pre-C6 / `1.69×` full at `8t`). Batched `cleanup`
  (`5.49×` / `5.78×`) and `video` `second chance` (`4.24×`) clear `3.0×`, but serial Step C6
  `layer-change reroute` consumes **41.1%** (`coldfire`, `8.76 s`) and **39.4%** (`video`, `28.42 s`)
  of `8t` router time alongside serial `endgame` (`11.95 s` on `video`).
- **MC1 verdict -> MC2 + MC3:** On negotiation, `8–16` workers beat `4` workers by **`-31.6%` /
  `-41.5%`** on `video` (passes `>= 25%`) and only **`-12.6%` / `-10.1%`** on `coldfire` (misses),
  then regress at `32` workers (`14.73 s`, **`18.0 GiB`** Peak PF, `+58%` CPU inflation, `negotiate 1`
  page-fault storm). Next priorities: **MC2** (parallelize serial `layer-change reroute` — ~`21–25 s`
  upside on `video` -> `4.7×–5.5×` vs `def-32t`) and **MC3** (tile-paged worker scratch to unlock
  `8–16` workers inside the default `2 GiB` budget without `6–18 GiB` flat-scratch bloat).

