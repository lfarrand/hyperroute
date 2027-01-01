# HyperRoute benchmarks

Run with:

```bash
python3 tools/bench.py --router build/hyperroute --demos -- --time-limit-s 600
```

Every version's results are kept in [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md), one table per
version, newest first. How other autorouters are run is in [OTHER_ROUTERS.md](OTHER_ROUTERS.md).

## StudyPC on 1 January 2027, Slot 5B

The [per-board results](../bench/sweeps/2027-01-01_studypc-exclusive-m2-slot5b/README.md) compare the default router with
`--crowded-source --reachability-abort`. KiCad counted 6,729 and 6,737 of 7,523
connections respectively. The combination lost one connection each on `interf_u`
and coldfire. Keep both options off. Eight boards lack clean timings. The learned
potential matched all 19 completed boards on session bytes and expansions.
Neither comparison supports a suite speed claim.

## StudyPC on 31 December 2026

**6,729 of 7,523 connections, 794 open, zero new KiCad DRC violations.**
The default CPU router completed 15 of the 29 development boards. A board can
pass DRC and still have open connections. The separate large-board screen below
has a drill failure.

![Default routing results on the eight KiCad demos and 21 KRT boards](graphs/studypc-baseline.svg)

| Suite | Connected | Open | Complete | Vias | Expansions | Wall time | New DRC |
|---|---:|---:|---:|---:|---:|---:|---:|
| KiCad demos | 2,805/2,835 | 30 | 5/8 | 1,465 | 1,305,287,321 | 156.08 s | 0 |
| KRT | 3,924/4,688 | 764 | 10/21 | 1,680 | 3,702,123,501 | 309.63 s | 0 |
| **Both** | **6,729/7,523** | **794** | **15/29** | **3,145** | **5,007,410,822** | **465.71 s** | **0** |

Slot 4 ran the default settings once after warm-up on Windows 11 Pro, Ryzen 9
9950X3D2 (16 cores, 32 logical processors), 128 GB RAM, ordinary pages, at
`42e19c128`. KiCad CLI and `pcbnew` both reported 10.0.9. The times sum router
process wall time. They exclude export, import and DRC. The run used the
[PC timing protocol](#pc-timing-protocol) for isolation and power. No other
build or router ran. Windows management and antimalware services remained
active. The overnight log records the break before Slot 4 block 3 and the
binary checks on resumption. A single pass cannot measure a speed change.

All 29 session SHA-256 values, connection counts and via counts matched
`pc/0038` and `krt-boards/0032` (`7684f17`, 26 December). Expansion counts rose
on `glasgow_revC` (+4,201,156), `haasoscope_pro_max_test` (+2,301,995) and
`orangecrab_ext_pll` (+612,757). The other 26 counts matched. The [published
router comparison](OTHER_ROUTERS.md#published-comparison-on-31-december-2026)
used `2cbd4fd4` and reported 3,940 on KRT. Keep the two records separate.

### Four overnight slots

The ratios below divide the reference median by the candidate median. A value
below one means the candidate took longer. The tests discarded warm-ups, then
alternated or rotated arms. A timing result with overlapping ranges is
**not resolved**. The comparisons are screens for the stated workloads.
Only the default run above covered all 29 boards together.

| Slot and record commit | Items | What the run established |
|---|---|---|
| 1 · `3d5083711` | 418, 510, 532 | The `video` calibration spread was 2.2246%. Five sessions matched. Across 5,170 edits on 29 boards, the slowest keystroke took 1.9749 ms. Four parallel placement starts gave 3.735× against serial on 300 parts. |
| 1 | 639, 405, 546 | Prepared SPICE gave 10.52× against fresh runs. Vulkan took longer in the node and field tests. AVX2 gave 1.485× on the large field grid. |
| 2 · `06b5031fc` | 291, 206, 208 | Corridor profiling missed its 2% overhead target. Repair took 26.2–54.6% on the five-board profile. The wave occupancy bound missed 1.15×. The static distance test timed out on `splitflap_driver`. |
| 2 | 81, 82, 290, 298, 230, 836, 853 | Conflict repair gained one connection on `StickHub` but cost time on four boards. The AMD profiler was absent. Items 290 and 230 had C++ entry points only. Items 836 and 853 had no live router path. |
| 3 · `23696b7d2` | 83, 84, 212, 213, 216, 217 | The RX 9070 XT accelerated specific clearance, raster and wave cases. HIP independent-set selection and escape scoring took longer. Vulkan placement tested eight starts against one CPU start. |
| 3 | 832, 833, 870, 871 | AVX-512 reached 9.84× on spatial compaction. Studio baked at 20 µm/pixel and rendered 2048 × 1400 at 256 samples/pixel in 2.884 s. These were standalone probes. |
| 4 · `0ba2cd3d4` | 135, 94, 95 | Seven demo portfolios gained no connections. Post-smoothing recovery gained 14 across six boards. Wide batches cut time on five of six, sometimes with fewer connections. |
| 4 | 232, 96, 745, 819, 958 | Five of six large designs added no DRC errors. `polarfire-som` added 199. Thermal placement gave 10.05× at 16 threads. A 32 MiB NVMe restore took 129.68 ms. Shove replay and AI controls were measured separately. |

![Ratios for selected workloads in the four StudyPC slots and absolute Studio rendering time](graphs/studypc-workloads.svg)

The [performance notes](PERFORMANCE.md#studypc-workloads-on-31-december-2026)
give the inputs, reference arms, timing ranges, exceptions and work left.

### Apple Silicon on 30 December 2026

The binary64 field test compared three arms in each retained exclusive block.
It used ordinary pages, one discarded warm-up per arm and five rounds under
the [Apple protocol](#apple-hardware-timing-protocol). All 15 field hashes
matched within each case. Metal beat scalar on each selected grid. NEON was
faster again. These are field updates, not complete routes.

![Ratios to the same Mac's scalar CPU for Metal and NEON field updates](graphs/apple-fields.svg)

| Host and source | Grid | Scalar ÷ Metal | Scalar ÷ NEON |
|---|---|---:|---:|
| [M1 Max](../bench/sweeps/2026-12-30_m1max-exclusive-metal-546-212-217/README.md) · `2829a362` | 128 × 128 × 64 | 1.11× | 1.21× |
| [M4 Pro](../bench/sweeps/2026-12-30_m4pro-exclusive-metal-546-212-217/README.md) · `ea3fdcd7` | 128 × 128 × 64 | 1.09× | 1.23× |
| [M5 Max](../bench/sweeps/2026-12-30_m5max-exclusive-metal-202-546-212-217-919/README.md) · `ea3fdcd7` | 129 × 129 × 65 | 1.10× | 1.23× |

The 129 grid on M1 Max was in use and is excluded. The grids and revisions
differ. Compare only arms on the same host. The [M1 Max wave and solver
record](../bench/sweeps/2026-12-30_m1max-exclusive-metal-213-216/README.md)
separates repeatability from CPU agreement. The [RX 7900 XTX HIP tests](../bench/sweeps/2026-12-30_ub5-rx7900xtx-item211-p2-and-83-84/README.md)
matched the CPU on 12 cases. The Linux [Intel Vulkan checks](../bench/sweeps/2026-12-30_ub3-intel-cuda-212-213-216/README.md)
and [solver checks](../bench/sweeps/2026-12-30_ub3-intel-cuda-405-546-217/README.md)
include CUDA compilation only. They establish no physical NVIDIA result.

### Tiled video on Linux

![Six sizes from 1,458 to 46,656 connections and peak four-thread resident memory](graphs/video-scaling.svg)

On `ub-4` (Linux x86-64), item 294 compared two four-thread runs and one
single-thread run per size. All three sessions matched at each size. The
router made 44,996 of 46,656 connections at 32× with 1,660 open. The 10 GiB
limit held. The [phase fits and memory table](PERFORMANCE.md#tiled-video-scaling)
explain why the grid pitch matters. No Linux timing enters a StudyPC comparison.

### Rebuild the charts

Run `python tools/qualification_graphs.py` from the repository root and use
`python tools/qualification_graphs.py --check` to check the four SVGs without
writing. The [dated extract](graphs/2026-12-31.json) includes all 29 rows,
the paired workload medians, the scaling measurements and the record commits
and directories. `tests/python/test_qualification_graphs.py` checks the
extract against the committed JSON for StudyPC slots 1–4 and item 294 under
`bench/sweeps/`. The script reads the three Apple `item546_fdtd.json` files
directly. The rolling Actions comparison uses `tools/benchmark_graph.py`.
The version history stays under `tools/bench_history.py`.

## Half-cell grid shifts on 27 December 2026

The [item 319 study](../bench/sweeps/2026-12-26_item319-grid-shifts/README.md) covers all 29 benchmark boards and all 794 open connections.
On routed boards, 16 distinct open connections gained verified paths across five boards (32 shifted paths).
On bare boards, 1 open connection gained verified paths (`orangecrab_ext_pll` edge 130; 2 shifted paths).
Every board copy passed exact clearance and reload connectivity with zero new KiCad 10.0.9 DRC violations.
The threshold of 10 routed gains is met (`16 >= 10`). No router code changed. Larger boards stay open until the same study runs on them.

## Item 94 on 21 December 2026

The [29-board check](../bench/sweeps/2026-12-21_item94-qualification/README.md) used `83354300`.
KiCad 10.0.9 found no new DRC violations. Each option gave identical sessions with 1, 4 and 16 threads.
The PC was in use. These results apply to the earlier commit only.

| Option | Demo connections | KRT connections | Change |
|---|---:|---:|---:|
| Default | 2,805 | 3,940 | 0 |
| `--post-smooth-recovery` | 2,807 | 3,955 | +17 |
| `--gnd-conegotiate` | 2,805 | 3,940 | 0 |
| `--escape-lanes` | 2,793 | 3,948 | −4 |

## Item 238, Topola and GridLess on public boards (25 December 2026)

The [29-board public check](../bench/sweeps/2026-12-25_item238-topola-gridless/README.md) ran Topola
(`2d92f8d9`, MIT, `cargo build --release -p topola-cli`) and GridLess (`22e9a10a` / `v0.2.0`, MIT,
`cargo build --release -p gridless-cli`) twice on each of the 8 KiCad `10.0.9` demos and 21 public
KRT boards (7,523 connections total; 120 s cap per run). No private board was used. All runs used
KiCad `10.0.9` as the referee while the PC was in use (no speed claims).

- **Topola:** 7/29 boards scored, 0/29 clean, 14/7,523 net connections, at least 1,530 new DRC
  violations, 16 crashes (DSN parse panics), and 6 time limits. All 7 scored boards were
  byte-identical across two runs.
- **GridLess:** 10/29 boards scored, 6/29 clean, 463/7,523 connections, 15 new DRC violations, 10
  crashes (6 `mesh.rs` panics and 4 `spade` CDT panics), and 9 time limits. 9/10 scored boards were
  byte-identical across two runs; `splitflap_driver` wrote the same 1,435 copper items in a
  different order.

## Item 282, hard-case regions (25 December 2026)

[bench/corpus/hard_regions](../bench/corpus/hard_regions/README.md) holds 36 hard routing regions cut from public boards: 12 `two_layer_bus`, 12 `fine_pitch` and 12 `array_escape`.
`tools/hard_regions.py` (`tools/corpus.py cut-region`) cuts each region with one fixed rule: keep all pads inside the cut box, add one edge anchor pad for each crossing net, save the designer's copper inside the box as the reference and write canonical LF-terminated KiCad S-expressions (`version 20241229`).
The cutter gives byte-identical SHA-256 digests on Linux and Windows.

The [first record](../bench/corpus/hard_regions/results.json) at `8df7a18c` used KiCad 10.0.9 and ordinary pages on Windows (**PC in use**, functional/count verification only, zero wall-clock speed claims).
HyperRoute routed **2,245 of 2,388 connections** with **zero new KiCad DRC violations**.
Every region routed alone in at most `13.05 s` (limit `< 60 s`).

| Region type | Regions | Complete | Partial | Failed | Routed (KiCad) | New DRC | Max time (s) |
|---|---:|---:|---:|---:|---:|---:|---:|
| `two_layer_bus` | 12 | 11 | 1 | 0 | 498/499 | 0 | 2.04 |
| `fine_pitch` | 12 | 6 | 6 | 0 | 849/870 | 0 | 13.05 |
| `array_escape` | 12 | 6 | 6 | 0 | 898/1,019 | 0 | 12.81 |
| **Total** | **36** | **23** | **13** | **0** | **2,245/2,388** | **0** | **13.05** |

Run `python3 tools/corpus.py check-hard-regions` to verify the provenance hashes, LF endings and record limits, and `python3 tools/corpus.py report-hard-regions` to print the per-region table.

## Item 120, detour retry (21 December 2026)

The [29-board check](../bench/sweeps/2026-12-21_item120-29boards/README.md) used KiCad 10.0.9, ordinary pages and 16 threads.
Retry improved 16 of 857 flagged paths on 6 boards. The flag count fell from 857 to 856.
No board lost a connection or gained a DRC violation.
The 29 default sessions matched main at `9077feb2` byte for byte.
PC in use (functional/count verification only, zero wall-clock speed claims).

## Item 5. Private MPS boards (21 December 2026)

KiCad 10.0.9 counted **3,316 of 3,950 connections** and zero new DRC errors on four private boards.
The [sweep](../bench/sweeps/2026-12-21_item5-mps-corpus/README.md) lists all 29 initial rule notes, input revisions and session hashes.
The [record](../bench/history/lee-boards/0001_2026-12-21_mps-private-boards_d02ed31.json) excludes private net lists and rule expressions.
Lee keeps the projects outside HyperRoute. All runs used ordinary pages on the **PC in use**. Times give no speed comparison.

| Board | Routed | Open | Vias | Track mm | A* expansions | New DRC | Stored vias | Stored track mm | Stored open |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 13s-bms | 123/124 | 1 | 145 | 2,038.3 | 33,366,706 | 0 | 0 | 89.1 | 96 |
| MPS_Switching_Cell_Controller | 2,179/2,227 | 48 | 1,431 | 18,050.9 | 3,785,038,775 | 0 | 2,819 | 17,192.1 | 103 |
| MPS_Switching_Cell | 647/1,231 | 584 | 254 | 8,599.0 | 218,271,516 | 0 | 1,515 | 11,976.1 | 0 |
| FaradynePortCell | 367/368 | 1 | 205 | 1,902.5 | 65,572,712 | 0 | 1,197 | 1,506.5 | 0 |

The source boards include their original copper and fills. The benchmark removes tracks, vias and pours.
KiCad measures connections after import. All four sessions and expansion counts matched at one and four threads.
The 12-layer controller used all four workers with the default scratch budget (item 95).

The first cell route failed with 330 clearance and 28 creepage errors.
The DSN harness now passes grouped net selectors, plated-object minima and conservative clearance floors for selected creepage rules.
The cell lost 442 connections against that invalid route. Items 67 and 142 cover rule scope and surface checks.
The 11 mm floor applies on all layers and can rule out legal paths.

| Board | Open connections with pours stripped | Plan items |
|---|---|---|
| BMS | One fine-pitch conflict | 70, 128 |
| Controller | 46 congestion, one fine-pitch conflict, one clear path | 81, 82, 84, 94, 128 |
| Cell | 60 without terminals, 439 ambiguous, 85 absent from the DRC list | 67, 127, 128, 183 |
| Port | One open that only KiCad reported | 37, 52, 127 |

With `--keep-pours`, KiCad found zero new errors after refill on all three boards.
The controller left 211 open (1,209/1,420), the cell 675 (481/1,156) and the port 58 (180/238).
Refill changes the initial connection count. At least 302 opens belong to nets left to pours.
Item 17 must check each pad and tap. Items 177 and 179 still need independent load and thermal evidence.

The [synthetic controls](../bench/history/synthetic-mps/0001_2026-12-21_mps-widths-and-clearances_644a7bc.json) gave 2,392/2,610 and zero new errors across 17 cases.
Decision 15 uses widths of 1 and 3 mm and clearances of 2 and 8 mm.
Only two demos had room for 2 mm. None had an eligible 8 mm gap.
These synthetic cases do not measure MPS performance.

## Item 112, designer comparison (19 December 2026)

The [live check](../bench/sweeps/2026-12-21_item112-29boards/README.md) on 21 December 2026 used KiCad 10.0.9 and 16 threads.
All 29 boards matched the saved routed counts, expansion counts and session hashes.
The [live tables](BENCHMARK_HISTORY.md#live-comparison-on-21-december-2026) show both the clearance comparison and the designer survey.
PC in use (functional/count verification only, zero wall-clock speed claims).

The [history](BENCHMARK_HISTORY.md) shows all 29 saved results from `pc/0034` and
`krt-boards/0027`. The two JSON supplements use the record names in each series'
`designer-parity` folder. They include SHA-256 hashes of the original board, session
and routed board. The old records have not changed. The new benchmark writes
`designer_parity` directly into each HyperRoute result that has a routed board.

To compare one pair, run `python3 tools/compare_routes.py survey ORIGINAL.kicad_pcb ROUTED.kicad_pcb`.
Use two copies of the same board. The tool measures each segment and arc of positive
length once for the minimum, median and maximum widths. It uses track length for the
shares on inner layers and at widths of 0.4 mm or more. It compares median widths
only for named nets with track on both boards. The via ratio is the result count
divided by the original count. An empty set or a zero denominator gives `null`.
A measured zero stays zero. Check the connection counts before you compare routes.
Some original boards have only part of the routing.

To repeat the offline check, use KiCad 10.0.9 Python and the two saved output folders
from the default run at `80b3995a`. Run the [survey script](../bench/sweeps/2026-12-19_item112-designer-parity/survey.py)
with the demo folder first and the KRT folder second. It checks each session against
the item 94 hash, imports it into the saved stripped board and compares the copper
with the saved result. It also checks the track counts, lengths and via counts against
the records. Run `python3 tools/bench_history.py report` to update the page.

## Item 113, connectivity checks (19 December 2026)

Use either tool to check connectivity without a router. Run these commands from the repository root.
Use the KiCad 10.0.9 Python interpreter for the first two commands.

```text
python tools/connectivity_score.py --mode noop --demos --boards bench/corpus/krt --json empty.json
python tools/paired_bench.py --mode gold --demos --boards bench/corpus/krt --json designer.json
python tools/paired_bench.py --rescore empty.json --json empty-replay.json
python tools/connectivity_score.py --rescore designer.json --json designer-replay.json
python tools/connectivity_score.py --rescore bench/sweeps/2026-12-13_e1-net-pad-scoring/scores_29boards.json --json session-replay.json
```

You can also give one or more board paths. Each report contains the inputs and the verdicts.
The controls use the KiCad 10 connection graph when the adapter is available.
With `KR_NO_SWIG=1`, they use the Python reader and KiCad CLI.

- `noop` removes tracks, vias and pours from a copy. Pads that already touch earn no credit.
  The score must be zero for new connections and newly completed nets.
- `gold` checks the original copper. When KiCad finds no open connections, all routable nets and
  independent connections must be complete. An open design has status `incomplete_design`.
  The report counts it as a skipped check. A zero denominator gives no evidence of a new connection.
- `--rescore` repeats the checks offline. For the E1 report, it repeats the complete-net assertions
  using the stored pad groups and DRC data. The paired tool can also verify the comparisons in
  a paired or correctness ledger from this version. No new DRC check occurs.

Exit 0 means the checks passed. For E1 replay it means the verdicts agree, including failed cases.
Exit 1 indicates a failed control, no applicable check or a failed pair.
Exit 2 indicates an input error or a change in the stored verdicts.
For a pair, `successes` counts zero exits. A valid partial session can also have exit code 2.
Only matching sessions with matching expansion and routed counts give `verified_match`.
An explicit refusal, a crash, a skipped arm and a missing export each have a separate count.
An export without a session hash or a valid count goes into `unverified`.
Zero is a valid count. Only arms with all three values contribute to `valid_results`.
A pair can complete with unverified arms. Use `--require-identical` to reject such a pair.

The [29-board results](../bench/sweeps/2026-12-19_item113-harness/results.json) give the control verdicts and
the SHA-256 of each saved session. All 29 empty boards scored zero. Seven complete designs
had work to do. One complete design had no routable net. The other 21 designs had open connections.
The KiCad and pad-only open counts differ on four of the skipped designs. The report keeps both counts.
KiCad 10.0.9 imported all 29 saved E1 sessions. Their pad groups and scores matched the
[original record](../bench/sweeps/2026-12-13_e1-net-pad-scoring/scores_29boards.json). The 13 accepts and 16 false refusals were unchanged.

### SWIG-free replay

The [SWIG-free results](../bench/sweeps/2026-12-19_item113-harness/swig-free.json) cover the same
29 boards on Windows with KiCad CLI 10.0.9. The first four demos used saved snapshots from the
initial check. That check stripped the copper directly and copied the project rules. For the
other 25 boards, the self-test used `KR_NO_SWIG=1` and saved each pair of snapshots separately.
The empty check used the stripped snapshot from each pair. No router ran.

All 29 empty boards scored zero new connections out of 7,523. The designer check passed eight
boards and skipped 21. Both tools reproduced each full JSON report byte for byte with `--rescore`.
The file above gives the report hashes and the results for each board. Use the full reports
as inputs to `--rescore`.

### Four isolated vias on haasoscope_pro_max_test

The two counts measure different things. The pad graph counts a gap between two groups of pads.
KiCad also counts a gap to an isolated via on the same net. No pad changes groups.

The check used the KRT file at `786bd6a2` (SHA-256
`ddb3cffd6e8c7f6950d934980079c61ccfa8ace1a6dec39fdfea2529b1910b39`).
There was no project file, custom rule file, off-board pad, track segment or zone.
Both readers found the same 1,070 separate pads on 526 nets before and after the strip.
Each net needs one fewer connection than its number of pad groups. This gives 544 pad opens.

The designer file has four free vias. Each via touches no other copper on its net.
The table gives the full net name, the via centre in mm and the pad numbers on IC1.

| Net | Via (x, y) | IC1 pads | Pad opens | KiCad opens |
| --- | --- | --- | ---: | ---: |
| `/fpga_adc/VLVDS` | 147, 77 | G11 G12 H11 H12 H13 J11 J12 J13 K11 K12 | 9 | 10 |
| `/fpga_adc/VA19` | 133, 77 | G3 G4 G5 G6 H3 H4 H5 H6 J3 J4 J5 J6 K3 K4 K5 K6 | 15 | 16 |
| `/fpga_adc/VA11` | 138, 77 | E4 E5 E6 F3 F4 F5 F6 L3 L4 L5 L6 M4 M5 M6 | 13 | 14 |
| `/fpga_adc/VD11` | 142, 77 | E8 F8 G8 K8 L8 M8 | 5 | 6 |

KiCad 10.0.9 counted 548 opens. Removal of any one via from a fresh copy gave 547.
Removal of all four gave 544. The controls did not refill zones. A second check with
refill enabled gave the same counts. Both controls still skip the incomplete design in `gold`.

The CLI listed 499 opens on each copy of the original design. KiCad can cut a list of this length
short, so it gives no count. The reader then counts the copper of the board itself. The count includes
tracks, vias and copper graphics without a pad. For this design it also gives 548.
New control reports put this count in `geometry_open` and set `kicad_open` to `null`.
The snapshot keeps the numeric `kicad_unconnected` field and names the method in `unconnected_source`:
`pcbnew`, `kicad-cli` or `geometry`. In a benchmark row, `score.count_method` names the method of the
count before the route (`connections`) and after it (`unconnected`).
Replay of older reports keeps their original fields.

To repeat the check, put KiCad 10.0.9 on PATH and use its Python interpreter from the repository root.

```text
python tests/python/test_connectivity_score.py LiveKiCadConnectivityScoreTest.test_haasoscope_free_vias_explain_the_four_extra_opens
```

### Isolated copper on the mixer and the two QFN boards

The other three differences also come from copper that has no connection to a pad.
Both readers found the same physical pad groups on each net, before and after the strip.
The table gives the counts after the exclusion of off-board pads. The designer check used
the saved zone fills. The last column gives the KiCad count after removal of all isolated
groups of tracks and vias from a copy of the designer board.

| Board | Stripped opens | Designer pad opens | Designer KiCad opens | After removal |
| --- | ---: | ---: | ---: | ---: |
| `multichannel_mixer-unrouted` | 160 | 101 | 108 | 101 |
| `qfn_diffpair_escape` | 1 | 1 | 2 | 1 |
| `qfn_interior_pads` | 3 | 3 | 4 | 3 |

For each test, start with a fresh copy. Remove one complete group at a time.
Each removal decreased the KiCad count by one. No pad changed groups.
All three designer boards remain incomplete. The tests keep the original scores and verdicts.

**Mixer.** KiCad counted 148 opens before the exclusion of 44 off-board pads and 108 after it.
The same seven isolated groups were present before and after the exclusion.
The coordinates below are in mm.

- `vbias` has ten separate pads and nine pad opens. The pads are C2-1, IC1-3, IC1-6, IC1-7,
  IC2-3, IC2-5, IC4-3, IC4-5, IC5-3 and IC5-5. Four isolated vias increase the count to 13.
  Their centres are (125, 83.000002), (127.8, 86.8), (147, 83.000002) and (149.8, 86.8).
- `+12V` has nine pad groups and eight pad opens. C39-2 and IC5-8 share one group.
  C3-2, C12-2, C30-2, IC1-8, IC2-8, IC4-8, J5-1 and R1-2 are separate.
  Three isolated groups increase the count to 11. Two groups each contain a via and three
  F.Cu segments. They run from (120.6, 86.2) to (125.46, 93.66) and from (142.6, 86.2)
  to (147.46, 93.66). The third group is one F.Cu segment from (18.675, 91.225) to (37.675, 91.225).

A separate zone refill connected C29-1 to the `GND` group that contains C1-2.
Both readers found only this change. The counts decreased to 100 pad opens and 107 KiCad opens.
The difference stayed at seven.

**QFN boards.** On each board, `FOREIGN` has two separate pads, U1-31 and U1-32.
One isolated F.Cu segment runs from (14.4, 9.55) to (16.5, 9.55) mm.
KiCad counts two opens on this net. The pad check counts one.
On `qfn_interior_pads`, both checks also count two opens between U1-33, U1-36 and U1-37 on `GND`.
Neither board has zones or off-board pads.

Use the KiCad 10.0.9 mixer demo and the two KRT files at `a1c862fd`.
Check the SHA-256 of each input before you repeat the tests.

| Board | SHA-256 |
| --- | --- |
| `multichannel_mixer-unrouted` | `c67047cd400b5ac498b5a94b41a5b597ce5ff1f9508181679dd12eb12fd4ba9d` |
| `qfn_diffpair_escape` | `70b666c3d59dd8264a3c6c3cffd8a5027521f12ff827605f155897b4bacfc747` |
| `qfn_interior_pads` | `ef1e6ab7694753c3e501bb42383891030a1c5074654b36b1946af55064d2760b` |

Put KiCad 10.0.9 on PATH. Use its Python interpreter from the repository root.

```text
python tests/python/test_connectivity_score.py LiveKiCadConnectivityScoreTest.test_mixer_seven_padless_components_and_zone_refill
python tests/python/test_connectivity_score.py LiveKiCadConnectivityScoreTest.test_qfn_foreign_track_adds_one_open_without_a_pad
```

## Item 94, escape lanes (19 December 2026)

The [29-board comparison](../bench/sweeps/2026-12-19_item94-escape-lanes/README.md)
at `80b3995a` matched all 29 default sessions from item 82. KiCad 10.0.9 counted
2,805 of 2,835 on the demos (`pc/0034`) and 3,940 of 4,688 on the KRT boards
(`krt-boards/0027`). With `--escape-lanes`, the demos lost 12 connections overall
and the KRT boards lost 13. Neither run added a DRC violation. The option stays
off by default. The PC was in use. These runs measure routing quality only.

## Item 82, joint conflict repair (18 December 2026)

The [29-board comparison](../bench/sweeps/2026-12-18_item82-conflict-repair/README.md)
at `52d98c6d` matched all default sessions from item 81. KiCad 10.0.9 counted
2,805 of 2,835 on the demos (`pc/0033`) and 3,940 of 4,688 on the KRT boards
(`krt-boards/0026`). With `--conflict-repair`, each suite gained one connection.
The two suites together used seven more vias. Neither run added a DRC violation.
The PC was in use. These runs measure routing quality only.

## Item 81, parallel endgame (18 December 2026)

The [comparison on 29 boards](../bench/sweeps/2026-12-18_item81-endgame/README.md)
at `53afac2f` matched all default sessions from item 98. KiCad 10.0.9 confirmed
**2,805 of 2,835** connections on the demos (`pc/0032`) and **3,940 of 4,688** on the
KRT boards (`krt-boards/0025`). With `--rnd-decompose`, every board kept its connection
count. Neither run added a DRC violation. The PC was in use. Both options stay off
by default because the earlier synthetic tests lost connections.

## Item 98, track cost on inner layers (18 December 2026)

The [default runs and separate tests with pours](../bench/sweeps/2026-12-18_item98-pour-layer-cost/README.md)
used `0b3383af` and KiCad 10.0.9. The eight demos reached **2,805 of 2,835** connections
(`pc/0031`). The 21 KRT boards reached **3,940 of 4,688** (`krt-boards/0024`).
All 29 sessions matched item 99. No board gained a DRC violation. The PC was in use.

The standard harness strips pours. With pours retained, `--pour-layer-cost` gained 16
connections on ColdFire and 123 on video. Both boards used more vias. Video lost
one signal connection at U24-11. Use the KiCad counts after refill for power nets.

## Item 99, clearance metrics (18 December 2026)

The [default comparison](../bench/sweeps/2026-12-18_item99-clearance/README.md) at `bb5cc07d`
matched all 29 sessions, expansion counts and via counts from item 97. KiCad 10.0.9 counted
**2,805 of 2,835** connections on the demos (`pc/0030`) and **3,940 of 4,688** on the KRT
boards (`krt-boards/0023`). No board gained a DRC violation. The PC was in use.

The records include `clearance_min_ratio` and `tight_segment_share` for each board.
Both are null on `qfn_underpad_coupling`, which has no routed segments.
The optional `clearance_scale` setting was absent from these runs.

## Item 97, geometry (18 December 2026)

The [geometry checks](../bench/sweeps/2026-12-18_item97-geometry/README.md) at `f722457f`
matched every session, expansion count and via count from item 172. KiCad 10.0.9 confirmed
**2,805 of 2,835** connections on the eight demos (`pc/0029`) and **3,940 of 4,688** on the
21 KRT boards (`krt-boards/0022`). No board gained a DRC violation. The PC was in use.
The existing gate limits still apply.

## Item 172, Glasgow (17 December 2026)

At `b4746063`, KiCad 10.0.9 found no new DRC violations on the 29 boards.
The [eight demos](../bench/history/pc/0028_2026-12-17_pr-269-glasgow-via-contact-on-windows_b474606.json) kept **2,805 of 2,835 connections**.
The [21 KRT boards](../bench/history/krt-boards/0021_2026-12-17_pr-269-glasgow-via-contact-on-krt-boards_b474606.json) reached **3,940 of 4,688 connections**.

Three sessions changed from `krt-boards/0020`.
Only `glasgow_revC` gained connections.
KiCad now counts 745 of 811 connections, up from 743.
The via at the bend keeps the In2.Cu track on the tree and connects U30-C10 on F.Cu.
The [Glasgow results](../bench/sweeps/2026-12-17_glasgow-transition/README.md#result-after-item-41) account for all 66 open edges.

The router used 221,876,514 expansions on Glasgow, a decrease of 23,226.
Haasoscope used 8,796 more expansions and `ulx3s` used 1,877 more.
Both boards kept their connection counts. No board lost connections or used more vias.
The other 26 sessions and expansion counts match the previous records.

All demo limits stay the same. The PC was in use. These records give no speed comparison.

## Item 41, Step C10 (17 December 2026)

The [default demo run](../bench/history/pc/0027_2026-12-17_pr-274-step-c10-pad-access-after-via-removal-on-windows_35664b4.json)
at `35664b4a` gave **2,805 of 2,835 connections** and no new KiCad 10.0.9 DRC violations.
Five of eight demos are complete. The PC was in use. These results give no speed comparison.

On `video`, the router connected `/TVG1` and `/CLKCDA` after via removal.
Both `video` floors in `FULL_BASELINES` increase to 1,434 of 1,458.
The [pad list and test procedure](../bench/sweeps/2026-12-17_c10-final-access/README.md)
give the two changes and the remaining 30 open demo connections.

The [KRT run](../bench/history/krt-boards/0020_2026-12-17_pr-274-step-c10-pad-access-after-via-removal-on-krt-boards_35664b4.json)
gave **3,938 of 4,688 connections**. Glasgow and OrangeCrab gained one connection each.
Haasoscope and `ulx3s` gained two each. KiCad found no new DRC violations on any of the 29 boards.
The [results](../bench/sweeps/2026-12-17_c10-final-access/README.md#all-29-boards) include the remaining difference on Glasgow.

## Fabrication tiers

The [116 results](../bench/sweeps/2026-12-17_fab-tier-checks/README.md) use the #263 router.
They precede the default route changes in #274.

Use one output directory per tier. For example, use this command for the standard tier.

```bash
python3 tools/bench.py --router build/hyperroute --out standard --json standard.json board.kicad_pcb -- --fab-tier standard
```

The router exit code describes the internal check. The benchmark imports the session
even after a tier failure. It checks the original project and custom rule files on both
board copies. It compares the KiCad errors with those on the stripped board.

The JSON field `fab_check.changes_um` gives the original and selected dimensions for each net.
Each new KiCad error entry has one row in `fab_check.findings`. The count includes
repeated signatures. KiCad can limit its reports. The count cannot establish the
number of distinct physical defects.

A dimension match identifies a possible cause. It does not cancel an error.
A solder mask bridge always breaks the original rules.

The benchmark also checks the net class widths. A class width error fails the result
even if native DRC passes.
The benchmark returns 3 for a failure, 2 for an incomplete check or route, and 0 for success.
These exit codes apply to fabrication tiers.

The `--merge` command keeps a separate result for each board, router and tier.
If a check has more than one result, a failure takes priority over an incomplete result.
An incomplete result takes priority over a pass.

The `rescore` command calculates a new score without a new DRC check.
It changes a previous native pass to `unchecked`, even if a class width error gave exit 3.
It keeps failures, their findings and exit 3. It marks other tier results as incomplete.

Run the tier benchmark again to check the board.

## Route quality

The route report has a `quality` object with `board` and `classes`. Each class has the
same fields as the board. A composite class stays together. The board uses totals
before division. A null value means that the measure does not apply or the input
is missing. Older records have no quality object.

Use `tools/compare_routes.py routed.kicad_pcb original.kicad_pcb --labels router,designer`
to compare two saved boards. Keep each project file beside its board for class names.
The benchmark keeps the session measurements in `quality` and the original board
measurements in `designer_quality`. A supplied board can have partial routing or no
tracks. Do not assume that a person routed it.

The [offline comparison](../bench/sweeps/2026-12-19_item138-route-quality/README.md)
uses the 29 saved results and original boards from item 112. Each result includes
the direct pad links. Check these before you compare it with the KiCad gain.

- **Connections.** The session counts new connections only. It excludes existing
  connections and fixed copper. On saved boards use pads minus connected pad groups
  on each net. The graph uses direct copper contacts and excludes zone fills.
  Compare like inputs. Kept copper, off-board pads and zones can change the counts.
- **Segments and bends.** Count each nonzero straight span or saved arc.
  Use arc tangents for turns and integrate direction over the arc. Only a straight
  span can be a jog. If a bus or pair has an arc, its score is unavailable for
  the board and affected classes. Count a bend where exactly two same-layer
  segment ends on one net meet
  and change direction by more than 5 degrees. An inside angle of 85 to 95 degrees
  counts as a right angle. Below 85 degrees it counts as acute. Divide the segment
  and bend totals by the connection count. A jog is one span of at most two track
  widths between two bends with parallel outer arms in opposite directions
  (within 5 degrees). These counts do not identify removable copper.
- **Wrong-way share.** Use the router convention even when its cost is off. From
  layer zero, alternate horizontal and vertical preference. Weight each length by
  the squared sine of the angle to that axis. Divide by total length. A 45-degree
  span contributes half its length. This direction is for reference only.
- **Vias.** `two_pad_vias` maps each exact via count to the number of connected
  two-pad nets. A shared tree does not identify a via owner. For
  `vias_per_connection`, divide net vias by connected links on that net. Count
  those links in four bins, zero, above zero through one, above one through two,
  and above two. Omit nets with no connected links.
- **Adjacent tracks.** Use the union of parallel projections on the same layer.
  The maximum centre distance is twice the sum of the two widths. The tolerance
  for the sine of the angle is 0.000001. These are geometric estimates. Check
  the actual electrical constraints separately.
- **Bus coherence.** Match consecutive decimal suffixes such as `D0` and `D1`
  or `D[0]` and `D[1]`. For each adjacent pair, measure both members. Orient
  each span along its positive dominant axis, with X first on a tie. Use the
  larger of the two side totals for that member. Divide the sum by the length
  examined. A middle member contributes once for each neighbour. A side swap,
  wide spacing or a layer change can reduce the score.
- **Uncoupled length.** Match `_P` with `_N` and `+` with `-`. Sum the length
  outside the adjacent projections on both legs in millimetres. Each class gets
  only its own leg. Names can miss a pair or identify unrelated nets. No matched
  length gives a null score for the applicable bus or pair measure.

## Tracking progress

Benchmark each version that changes routing (a PR, a release) and record it. **Since 2026-11-21
the benchmark is run on Lee's PC** (`AGENTS.md`, "Speed is measured on Lee's PC") and filed into the
`pc` series (`bench/history/pc/`; cloud VM records stop at 0015):

```bash
python3 tools/bench.py --demos --route-timeout 1200 --json run.json --router build/hyperroute
python3 tools/bench_history.py record run.json --series pc --label "PR #N" \
  --commit $(git rev-parse --short HEAD) --compiler "Clang 24.0.0 (-O3 -ffp-contract=off)" \
  --settings "all threads, 1200 s cap, pours stripped, ordinary pages"
git add bench/history/pc docs/BENCHMARK_HISTORY.md
```

The JSON rows from `tools/bench.py` and the records from `tools/bench_history.py`
include `clearance_min_ratio` and `tight_segment_share` when the router supplies them.
Both values are ratios without units. A value of `null` indicates no applicable segment.
Older rows can omit these keys. See the [clearance rules](USER_GUIDE.md#copper-clearance).

### Repeat a benchmark record (item 283)

New benchmark rows from `tools/kicad_roundtrip.py` and `tools/bench.py` keep five fields
for clean-checkout repeatability:

- `command`: the portable argument list for each board (`{kicad_demos}`, `{outdir}`, `{router}`,
  and repository-relative paths, with no local home paths).
- `inputs`: the sorted SHA-256 digest of each input file (`.kicad_pcb`, `.kicad_pro`,
  `.kicad_dru`, option files, and the exported `.dsn` with its header directory stripped).
- `kicad_version`: the KiCad version from the DRC report (for example, `10.0.9`).
- `session_sha256`: the SHA-256 digest of the output `.ses` file.
- `nets`: the sorted per-net result (`connections`, `routed`, `open`, and `status`).

Old records in `bench/history/` omit these fields and stay readable.

Run one command to verify a record from a clean checkout:

```bash
python3 tools/bench_history.py repeat --series pc --router build/hyperroute
python3 tools/bench_history.py repeat bench/history/krt-boards/0032_...json --router build/hyperroute
```

Use `--boards BOARD ...` to repeat a subset of boards. The command checks the KiCad version
and every source input hash before routing. It then runs each recorded board command, checks
the exported `.dsn` hash, compares the `.ses` session byte by byte, and compares the per-net
results. It returns exit code 1 and names every board whose input, session, net result, or
count differs. Use `--allow-legacy` only for count-only checks on records filed before item 283.

The non-required workflow `.github/workflows/repeat-record.yml` runs this check with KiCad 10.0.9
for the newest `pc` and `krt-boards` records.
For strict replay, use the same KiCad package as the record. The DSN hash excludes the output
directory but includes the full `host_version`. The [item 296 comparison](../bench/sweeps/2026-12-26_item296-train18/README.md#pc-comparison)
shows why the Ubuntu and Mac DSN hashes differ even when the sessions match.

**Clearance checks (item 108).** The round trip compares the final verifier findings with new
KiCad clearance errors. It removes baseline errors by type and item ID, one occurrence at a time.
It matches the two items by net, position to 1 nm and copper layer. The order of the items can change.
If two tracks start at the same position, the comparison can have more than one possible pair.
The verifier uses DSN coordinates. KiCad uses the opposite Y direction.

The JSON field `checker_comparison` keeps the items and measured distances in µm.
The comparison rounds the absolute difference to nine decimal places in µm to remove floating-point
noise. A difference above 0.05 µm exceeds half the last digit in the KiCad report.
The history counts pairs within this tolerance even if the measured values differ.
A finding from only one checker also counts as a disagreement. The other distance is `null`.
If the pair is ambiguous, a distance is missing from a matched pair, or the DRC limit prevents
a decision, inspect `uncompared`. The disagreement count excludes these groups.
A zero count does not certify clearance. The checkers only report failures.
The history shows `unavailable` if a row has no comparison. Old records keep their original data.

**Page mode in PC records (updated by Steps M1 and M2, 2026-12-14).** From 2026-11-22 (`pc/0002`
onward) PC records were run with `--large-pages` (plan item 34), which changes no route so counts,
expansions and DRC compare across every record. Step M1
([bench/sweeps/2026-12-13_m1-large-page-refusal](../bench/sweeps/2026-12-13_m1-large-page-refusal/README.md))
and `#134` showed that on a long-uptime or high-commit Windows 11 host (`CommitTotal > TotalPhys`),
Windows refuses large-page allocations with `ERROR_NO_SYSTEM_RESOURCES` (1450) while
`large_pages.status` still reports `"ok"`, moving `video` wall time by +17% to +34% depending on how
many blocks fall back. Under the PC timing protocol below, **ordinary pages are the default for A/B
timing and calibration blocks**, and `--large-pages` is allowed for timing or records only when
every run verifies `large_pages.first_refusal == null` and 100% backing of eligible bytes.

Other routers may be installed and run on the PC since 2026-11-22 (Lee; plan decision 28 has his
words and how it is done).

## PC timing protocol

Adopted in Step M2 (2026-12-14) after `#134` reached 0.73% ordinary-page calibration noise on
`video`, Step M1 explained Windows error 1450 partial large-page fallback, and the 25 November runs
showed the same binary running at two speed levels 1.28× apart and the PC sleeping mid-run. Every PC
speed measurement follows these six rules:

1. **Page mode.** Use **ordinary pages** (omit `--large-pages`) by default for A/B timing
   comparisons and calibration blocks so physical-memory fragmentation cannot confound wall time.
   `--large-pages` may be used for timing or benchmark records **only** when every run in the block
   verifies `large_pages.first_refusal == null` (zero refused events and 100% of eligible
   `>= page_bytes` bytes backed in `.route.json`), and records host uptime and
   `CommitTotal / TotalPhys`. Never compare a partially-backed `--large-pages` run against a
   fully-backed one, and never mix page modes across arms of an A/B run.
2. **Exclusive slot vs. in-use PC.** Every A/B speed claim, calibration block, thread sweep, and
   profiling run requires an **exclusive PC slot**: zero other builds, routers, benchmarks, or heavy
   background workloads running on the PC (verify no competing router or compiler processes before
   and after each run). Runs taken while the PC is shared (`in use`) are permitted **only** for
   deterministic, machine-independent records (routed counts, expansions, vias, `.ses` SHA-256,
   KiCad DRC); they must be labelled `in use` and their seconds carry no speed claim.
3. **Warm-up.** Run at least one untimed warm-up pass on the target board (or a representative board
   in a multi-board sweep) and discard it before starting timed runs, to settle filesystem caches,
   boost clocks, and thermal state.
4. **Pairs, ordering, and reporting.** Run at least **three interleaved rounds** (rotating or
   alternating arm order — AB / BA — across rounds so no arm holds a fixed position) via
   `tools/ab_bench.py`, passing `--require-identical` whenever arms must route identically, on the
   exact same pre-exported DSN and project rule flags. Report per board: `min`, `median`, `max`,
   range `[min..max]`, spread `(max - min) / median`, and exact session SHA-256 and expansion
   equality. A calibration block on `video` should sit within **5%** spread
   (`(max - min) / median <= 0.05`). Overlapping arm ranges are **"not resolved"**, never "no gain".
5. **Power plan and sleep guard.** Before and after each timed block, query and record the active
   Windows power plan (`powercfg /getactivescheme`) and sleep/hibernate timeouts
   (`powercfg /query SCHEME_CURRENT SUB_SLEEP`). Require AC power and a non-sleeping
   high-performance or balanced-without-sleep plan (`STANDBYIDLE == 0`, `HIBERNATEIDLE == 0`), and
   prevent idle sleep during multi-run blocks (for example with
   `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED)`). Track wall-clock against
   monotonic elapsed time per run: if the PC sleeps, changes power plan mid-block, or shows an
   unexplained wall-clock jump or multi-level speed shift, mark the whole block **invalid**, discard
   its timing claims, and re-run after diagnosing the cause.
6. **What a record's seconds may claim.** Benchmark records (`bench/history/pc/`,
   `bench/history/krt-boards/`) record single-run router seconds with full provenance: commit SHA,
   compiler and flags (including `-ffp-contract=off`), KiCad version, thread and worker count, page
   mode (plus `large_pages.first_refusal` and eligible backing ratio when `--large-pages` is used),
   active power plan, and slot state (`exclusive` vs. `in use`). **A record's seconds never stand in
   for an interleaved A/B speed claim**, even when taken in an exclusive slot. Speed claims require
   interleaved pairs under this protocol, and any single-board or subset measurement is a **screen**
   only; a project-wide verdict names all 29 boards.

### Harness checks for item 89

Use this command only on an idle PC.

```console
python tools/ab_bench.py --variant base=base/hyperroute.exe --variant trial=trial/hyperroute.exe --idle --warmup 1 --rounds 3 --require-identical --out ab-out video.dsn
```

The harness discards one warm-up pass per board and variant by default with `--idle`.
The Windows checks use the AC power plan and the process list.
The operator must also check for other heavy workloads.
The sleep guard restores the previous thread state when the block ends.
A clock difference above one second or a spread above 5% on `video` invalidates the block.
An early stop also invalidates the block, even if the router saved a session.
Without `--idle`, the report gives no speed verdict.

All variants must use the same page mode.
The harness rejects a large page refusal, incomplete coverage or missing diagnostics.
On Windows, each large page run records the uptime and memory use.
The MC8 audit accepts complete L3 domains only when they partition the process mask.
The main thread can use its selected CPU or the first domain.
Workers can use the full mask or a complete domain.

The Python reader supplies pad groups for `connectivity_score.py` and direct copper contacts for `compare_routes.py`.
The contact graph for route comparisons excludes pours.
KiCad CLI supplies the open count. If its list has 499 entries, the reader counts the copper of the board instead.
The optional KiCad 10 adapter supplies the editor API and the native DSN reference export.

Use `score-bench --compact-nets` for a report without pad groups.
Use the full score for assertions.

The paired DRC runner applies `--refill` or `--no-refill` to both boards.
By default, it refills retained pours and the output of a board template.
Version 3 checkpoints keep all three choices and distinguish missing exports from successful exits.
The harness repeats runs from older checkpoints.
The placement exporter sends copper planes and track and via keepouts to the router.
KiCad refills the zones for both DRC checks.

**Validation block (2026-12-14, Step M2):** on `origin/main` (`5785ea15`, AMD clang 24.0.0git
Release `-O3 -ffp-contract=off`, High performance plan, `STANDBYIDLE = 0`, exclusive slot, 1
discarded warm-up at `530.01 s`), five consecutive ordinary-page runs on `video` finished in
**`523.46 s` .. `525.38 s`** (median **`523.95 s`**, spread **`0.366%`**, well inside the 5% bar),
with byte-identical `.ses` output (`38f6f42d43e8...`) and `1,162,163,375` expansions across all 7
runs including a full `--large-pages` diagnostic check (`first_refusal == null`, 100% eligible
backing). Full data:
[bench/sweeps/2026-12-14_m2-pc-timing-protocol](../bench/sweeps/2026-12-14_m2-pc-timing-protocol/README.md).

**Main-thread CCD pinning (2026-12-14 to 2026-12-15, Step M3 — closed in `#196`):** on `origin/main` (`73110c89`, 78
exclusive-slot ordinary-page runs across `interf_u`, `kit-dev-coldfire-xilinx_5213`, and `video`,
100% `.ses` SHA-256 and `pc/0018` expansion match), pinning only the main thread to either physical
core on **CCD1** (`CPU 20` or `CPU 26`, workers unrestricted on all 32 logical CPUs) beat Windows
normal scheduling in **14 of 15** balanced rounds per core (`+5.26%` to `+15.32%` median paired
saving) and cut `coldfire` spread from **`17.99%`** (`free`) / **`24.44%`** (CCD0 `CPU 4`) to
**`3.32%–4.66%`**, directly explaining the `~1.3×` CCD0 bimodal shifts seen in Steps S4/S5. Normal
scheduling remains the default; `tools/ab_bench.py --pin-main-cpu <N>` exposes opt-in main-thread
pinning on Windows with topology validation and live worker-mask auditing. Separate-day `2026-12-15`
Ticket Step 10 verification (`#196`, [qualification evidence](../bench/sweeps/2026-12-15_mc3b-m3step10-c8c9-qualification/README.md))
passed on `interf_u` (`+16.82%`, `3/3` wins) and `coldfire` (`+16.05%`, `3/3` wins, **`0.87%`** spread)
with `ci_regression.py` and `determinism.py` `8/8` PASS, closing Step M3. Step 7–9 data:
[bench/sweeps/2026-12-14_m3-main-thread-pinning](../bench/sweeps/2026-12-14_m3-main-thread-pinning/README.md).

**Step S5 `--wide-batch` 29-board record (2026-12-14, Plan item 64):** on `origin/main`
(`73110c89`, AMD clang 24.0.0git Release `-O3 -ffp-contract=off`, ordinary pages, exclusive slot),
opt-in `--wide-batch` (32 threads requested; default `--max-scratch-mb 2048` caps `video` to 4
workers and `coldfire` to 9) was recorded in
[pc/0019](../bench/history/pc/0019_2026-12-14_step-s5-item-64-wide-batch-on-windows_73110c8.json)
(`2,780/2,835` demos, `-18` vs `pc/0018`, `1,285` vias, `0` new DRC) and
[krt-boards/0012](../bench/history/krt-boards/0012_2026-12-14_step-s5-item-64-wide-batch-on-krt-boards_73110c8.json)
(`3,786/4,688` KRT, `-63` vs `krt-boards/0011`, `1,525` vias, `6` new `copper_edge_clearance` DRC
violations on `watchy`, `0` on the other 20 KRT boards), with `29/29` exact `1t == 8t == 32t`
`.ses` SHA-256 and expansion determinism and interleaved A/B speed verification (`video`
`379.85 s -> 139.05 s`, `2.73×`, `coldfire` `1.31×`, `interf_u` `1.19×`; short of Step S8's
`>= 3.00×` bar on `video` due to the 4-worker scratch cap and Step C6's serial
`layer-change reroute`). `FULL_BASELINES` stays on default-settings `pc/0018`. Full evidence:
[bench/sweeps/2026-12-14_s5-wide-batch-29boards](../bench/sweeps/2026-12-14_s5-wide-batch-29boards/README.md).

**Step C7 `--escape-planner` 29-board record (2026-12-14, Plan items 15 and 29):** on `origin/main`
(`3ee6f87c`, AMD clang 24.0.0git Release `-O3 -ffp-contract=off`, ordinary pages, 32 threads),
opt-in `--escape-planner` was recorded in
[pc/0020](../bench/history/pc/0020_2026-12-14_step-c7-items-15-and-29-escape-planner-on-windows_3ee6f87.json)
(`2,799/2,835` demos, `+1` vs `pc/0018`: `coldfire` `531 -> 534` `+3` passing `PLANNER_BASELINES`,
`video` `1,429 -> 1,427` `-2`; `1,791` vias, **`+482` / `+36.82%`** vs `1,309`; `0` new DRC) and
[krt-boards/0013](../bench/history/krt-boards/0013_2026-12-14_step-c7-items-15-and-29-escape-planner-on-krt-boards_3ee6f87.json)
(`3,492/4,144` across 20 completed KRT boards, `-39` vs default on those 20 boards; `haasoscope_pro_max_test`
timed out at the `1,200 s` harness cap; `orangecrab_ext_pll` and `ulx3s` are now `0` new DRC, but
`watchy` added `7` new `copper_edge_clearance` DRC violations on `Track [GND] on F.Cu`). Interleaved
Step M2 A/B verification (3 alternating rounds, ordinary pages, disjoint ranges) measured **`video`
`2.60×` slower** (`245.51 s` -> `638.20 s`, `3,307.0M` vs `1,170.2M` expansions = `2.83×`) and
`coldfire` `1.48×` slower (`32.02 s` -> `47.29 s`). `--escape-planner` passes 1 of 4 Step C9
promotion bars (`coldfire` `534/534`) and fails 3 (`video` time, demo vias `<= +15%`, and 29-board
clean DRC/completion). `FULL_BASELINES` stays on default-settings `pc/0018`. Full evidence and Step C8
per-pad maps:
[bench/sweeps/2026-12-14_c7-escape-planner-29boards](../bench/sweeps/2026-12-14_c7-escape-planner-29boards/README.md).

**Steps MC2, S7, hybrid MC3, and Step C8/C9 exclusive M2 qualifications (2026-12-14 to 2026-12-15, PRs `#190`–`#194`, `#196`):**
following Step S5 and Step C7, two exclusive-slot ordinary-page `--pin-main-cpu 20` qualification blocks
([#194](../bench/sweeps/2026-12-14_mc2-s7-mc3-m2-qualification/README.md), 97 runs;
[#196](../bench/sweeps/2026-12-15_mc3b-m3step10-c8c9-qualification/README.md), 84 runs) settled the
follow-up gates on Lee's PC:
- **Step MC2 (`#190`) + Step S7 (`#191`) + Hybrid Step MC3 (`#193`):** parallel `layer-change reroute`
  passed `>= 2.5×` at `8t` vs `1t` on both `video` (`2.56×`, `26.90 -> 10.53 s`) and `coldfire`
  (`2.56×`, `7.71 -> 3.01 s`, re-scoring Step S10 full late to `2.11×` / `2.54×`, closed short of `3.0×`);
  Step S7 eliminated `watchy`'s cutout DRC (`0/29` new DRC) and recovered `+33` `--wide-batch`
  connections (`7/8` demos at/above default, signed 9-board remaining trade list); and Hybrid MC3b
  (zero-overhead flat dispatch + `32×32` tile-paged scratch with `recycle_warm()`) earned **KEEP**
  (`<= 3%` `1t` overhead PASS on all 4 boards, `video` default `2 GiB` `4w -> 16w` **`1.41×` / `-29.01%`**
  `93.01 -> 66.03 s` at **`2.62×` less RAM**, whole-board `video` **`4.40×` / `64.43 s`** vs `283.39 s`
  default, `100%` bit-identical) — leaving **Step S8** (`--wide-batch` default) ready for Lee.
- **Step C8 (`#192`) + Step C9 `video` A/B (`#196`):** selective 4-sided hollow QFP planning (`gap <= w_def_`,
  dead-end 1-layer via omission) brought `--escape-planner` to `coldfire 534/534`, `video 1,435/1,458`
  (`+6`, `-320` vias / `-57.41%` exp vs C7), 8-demo vias `+10.92% <= +15%`, `haasoscope` clean completion,
  and `0` new DRC, with exclusive `video` M2 A/B **`1.189×`** (`283.70 -> 337.26 s`) — 3/4 Step C9
  scorecard ready for Lee.
- **Step MC6(b) deterministic `--portfolio N` (2026-12-14, PR `#195`):** opt-in `--portfolio 8`
  ([evidence](../bench/sweeps/2026-12-14_mc6b-deterministic-portfolio/README.md), `in use` slot
  functional/DRC check — no exclusive wall-time claim) closed **`+40` additional KiCad 10.0.8-verified
  clean connections** across 11 incomplete boards (`StickHub 226/226`, `coldfire 534/534`,
  `interf_u 199/200`, `video 1,439/1,458` `-37` vias, `+23` KRT, `0` new DRC, `1t == 8t == 16t`
  identical, `4.0×` over `>= +10` kill bar); default `--portfolio 1` stays bit-identical.
- **Default-settings PC records `pc/0021` and `krt-boards/0014` (2026-12-15, PR `#198` Step K2 Cause #2):**
  exclusive-slot ordinary-page records under Step M2 for `plan_no_terminal_pad_access()` + wide-class
  neck-down propagation ([pc/0021](../bench/history/pc/0021_2026-12-15_pr-198-step-k2-cause-2-no-terminal-pad-access-on-windows_0cb3814.json),
  [krt-boards/0014](../bench/history/krt-boards/0014_2026-12-15_pr-198-step-k2-cause-2-no-terminal-pad-access-on-krt-boards_0cb3814.json),
  [Step K2 Cause #2 evidence](../bench/sweeps/2026-12-15_k2-cause2-no-terminal/README.md)): 8 demos
  **`2,798 / 2,835`** (`1,309` vias, `1,332.9M` exp, `388.73 s`, exact match to `pc/0018` and
  `FULL_BASELINES` on all 8 demos), 21 KRT **`3,951 / 4,688`** (**`+102`** vs `krt-boards/0011`,
  `10/21` complete including `tigard 290/290`, `haasoscope +28`, `rp2350 +25`, `watchy +19`,
  `orangecrab +7`, `no-terminal` opens cut `202 -> 41` [`-79.7%`], `1,691` vias, `918.65 s`), and
  **`0` new KiCad 10.0.8 DRC** across all 29/29 boards. `FULL_BASELINES` is now tied to
  default-settings `pc/0021`.
- **Steps MC6(a) (`#199`) and MC5 (`#200`) exclusive M2 qualification (2026-12-15, PR `#201`):**
  210-run exclusive-slot ordinary-page `--pin-main-cpu 20` qualification
  ([evidence](../bench/sweeps/2026-12-15_mc6a-mc5-m2-qualification/README.md)): PR `#199` (Zen 5
  AVX-512 / AVX2 SoA exact-copper clearance) passed `29/29` default + `2/2` `--wide-batch` exact
  `.ses` SHA-256 bit-identity with `0` resolved slowdowns (`2.75×–6.35×` kernel micro-screen;
  `-1.56%` on 8 demos, `-3.44%` resolved on `coldfire --wide-batch`), merged under Lee's relaxed
  memory/architecture keep criterion; PR `#200` (single-CCD `Q=8` sharded-ownership deterministic
  parallel A*, [design evidence](../bench/sweeps/2026-12-15_mc5-single-ccd-parallel-astar/README.md))
  measured `2.57×–3.23×` pure A* on solo `>= 100K` searches and `1.26×–1.46×` faster `endgame` on
  heavy `--wide-batch` boards with `1t == 4t == 8t == 32t` determinism and `0` new DRC, and merged
  gated behind opt-in `--parallel-astar` (default OFF, preserving `100%` SHA-256 bit-identity on
  default and plain `--wide-batch` `video 1,420/1,458`).
- **Step S13 (`#204`, Plan item 11, 2026-12-15):** 48-run exclusive-slot interleaved M2/M3 A/B
  (`--pin-main-cpu 20`, ordinary pages) of opt-in `--global-route` vs default on all 8 KiCad demos
  at `main` `76149457` ([evidence](../bench/sweeps/2026-12-15_s13-global-route-8demos/README.md)):
  `video` resolved **`1.621×` faster** (`305.61 -> 188.49 s`, `-45.62%` exp) at `-6` routed
  (`1,423/1,458`) and `pic_programmer` resolved `1.190×` faster (`125/125`), while `coldfire`
  resolved **`0.505×` slower** (`34.06 -> 67.43 s`, `-7` routed) and `interf_u` resolved
  **`0.439×` slower** (`4.62 -> 10.53 s`, `+1` routed) due to post-negotiation `repair` blow-up;
  `0` new KiCad 10.0.8 DRC on all 8 demos and `1t == 32t` deterministic. Default promotion closed
  **NO-GO**; `--global-route` stays opt-in as-is (item 11 closed `done 2026-12-15`).
- **Step S14 / S15 (PR #205, Plan item 31, 2026-12-15):** 21 timed runs on `1×–16×` synthetic
  tiled `video` (`1,458–23,328` connections) on Lee's PC (`--pin-main-cpu 20`, ordinary pages)
  with **`0` new KiCad 10.0.8 DRC across `17/17` checked boards**: coarse global routing stays
  **`<= 1.371%`** of router time (`9.40 s / 685.48 s`, `2,361,248` coarse nodes, `99.64%` hit rate
  at `video-16x`) and peak memory stays **`<= 11.21 GiB`** (`8.9%` of `126 GiB`), while
  `max_cells` (`60M`) coarsens the fine grid at `4×`/`8×`/`16×` (a fine-grid representation cap,
  not a coarse-graph scaling limit). 3-round M2 interleaved A/B on `video-2x` (`--wide-batch
  --global-route` vs `--wide-batch`) resolved **`1.492×` faster** (`249.85 -> 167.45 s`, `-45.66%`
  exp, `3/3` wins) at `-45` routed (`2,745` vs `2,790/2,916`). Third coarse level closed **NO-GO**
  (`N` left unset; item 31 closed `done 2026-12-15`). Phase P census at `16×` showed `60.8%–70.6%`
  serial `endgame + second_chance`, `2 GiB` scratch capping `16 -> 7` workers despite `701 MiB`
  paged slabs (`53K–81K` `slab_frees`), and pass-1 concurrency reaching `2,968` (`8×`) and `5,936`
  (`16×`).

### 2026-12-16 sprint closeout records (`pc/0022`–`pc/0026`, `krt-boards/0015`–`krt-boards/0019`) and PR `#258` qualification

All five exclusive-slot default PC record pairs below ran on Lee's PC (AMD Ryzen 9 9950X3D2,
Windows 11 Pro, AMD Clang `24.0.0git` Release `-O3 -ffp-contract=off`, ordinary pages, KiCad
`10.0.9`, `0/29` new KiCad `10.0.9` DRC violations on every record):

| Records | PR / Commit | Change | 8 demos (routed, vias, exp, router s) | 21 KRT (routed, vias, exp, router s) |
|---|---|---|---|---|
| [pc/0022](../bench/history/pc/0022_2026-12-16_step-s12-m-40m-sequential-negotiation-stop-rule-on-windows_d12821e.json) / [krt/0015](../bench/history/krt-boards/0015_2026-12-16_step-s12-m-40m-sequential-negotiation-stop-rule-on-krt-boards_d12821e.json) | `#252` (`8d88aa04`) | Step `S12` `M=40M` sequential stop rule + KiCad `10.0.9` alignment | `2,792/2,835`, `1,216v`, `879.0M`, `256.27 s` | `3,935/4,688`, `1,675v`, `2,402.5M`, `564.26 s` |
| [pc/0023](../bench/history/pc/0023_2026-12-16_step-s8-promote-wide-batch-to-default-on-windows_9e2ee24.json) / [krt/0016](../bench/history/krt-boards/0016_2026-12-16_step-s8-promote-wide-batch-to-default-on-krt-boards_9e2ee24.json) | `#254` (`70dd1357`) | Step `S8` / item `64` `--wide-batch` default + `--no-wide-batch` | `2,783/2,835`, `1,307v`, `1,096.9M`, `104.30 s` (`2.46×` vs `pc/0022`) | `3,892/4,688`, `1,696v`, `3,382.4M`, `221.32 s` (`2.55×` vs `krt/0015`) |
| [pc/0024](../bench/history/pc/0024_2026-12-16_step-c9-promote-escape-planner-to-default-on-windows_eb6850d.json) / [krt/0017](../bench/history/krt-boards/0017_2026-12-16_step-c9-promote-escape-planner-to-default-on-krt-boards_eb6850d.json) | `#255` (`664f6df4`) | Step `C9` / item `15` `--escape-planner` default + KiCad `10.0.9` 1 nm RoundRect QFP fix (`eb6850dd`) | `2,803/2,835` (`coldfire 534/534`, `video 1,432/1,458`), `1,461v`, `1,300.8M`, `117.07 s` | `3,892/4,688`, `1,696v`, `3,382.4M`, `226.46 s` |
| [pc/0025](../bench/history/pc/0025_2026-12-16_pr-235-step-k2-cause-3-fine-pitch-pad-access-on-windows_3ab9bd9.json) / [krt/0018](../bench/history/krt-boards/0018_2026-12-16_pr-235-step-k2-cause-3-fine-pitch-pad-access-on-krt-boards_3ab9bd9.json) | `#235` (`bea368c7`) | Step `K2` Cause #3 fine-pitch pad access (`+40` KRT) | `2,803/2,835`, `1,461v`, `1,300.8M`, `122.47 s` | `3,932/4,688`, `1,711v`, `3,799.4M`, `234.06 s` |
| [pc/0026](../bench/history/pc/0026_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-windows_69c26b7.json) / [krt/0019](../bench/history/krt-boards/0019_2026-12-16_pr-239-steps-c4-c5-witnessed-regional-repair-on-krt-boards_69c26b7.json) | `#239` (`90aaee99`) | Steps `C4`/`C5` (items `14`/`53`) witnessed regional repair | **`2,803/2,835`** (`5/8` complete, `32` open), `1,461v`, `1,301.8M`, **`111.99 s`** (`113.65 s` wall) | **`3,932/4,688`** (`10/21` complete, `756` open), `1,711v`, `3,799.4M`, **`251.61 s`** (`257.26 s` wall) |

Combined at `pc/0026 + krt-boards/0019`: **`6,735 / 7,523`** (89.5%, `15/29` complete) in **`363.6 s`
total router time** (`3.60×` faster than `1,307.4 s` in `pc/0021 + krt-boards/0014`) with **`0/29`
new KiCad `10.0.9` DRC**. The 16 December gate used `pc/0026`. Reopened PR `#179`
(`e11bff3e`, Step `S2`) also merged on 2026-12-16 per Lee's approval (`-89.7%` tree visits, `-92.4%`
`dist_to_pad`, `-94.6%` FastDiv, `-99.95%` reallocs; byte-identical).

- **Exclusive Step M2 PC qualification (PR `#258` `713f881e`, 2026-12-16, [evidence](../bench/sweeps/2026-12-16_phase-p-c12-m2-qualification/README.md)):**
  - **Step `MC7` (item `79`, `#211` `c88f3d31`):** `MISSES KILL BAR` (`2/2` `.ses` SHA-256 bit-identical; `coldfire +8.57%` not resolved; `video -5.11%` not resolved, `endgame + second_chance` `-8.48%` vs `>= 20%`). Retained as harmless opt-in infrastructure behind `--parallel-astar`.
  - **Step `MC8` (item `80`, `#213` `4b9bb85c`):** `MISSES >= 8% KILL BAR` (`8/8` `.ses` SHA-256 & exp bit-identical; `0/8` resolved faster; `video -2.72%`, `coldfire -6.59%`, 8-demo median sum `-3.72%`).
  - **`main` (`90aaee99`) Default vs `--parallel-astar` (8 demos + KiCad `10.0.9` DRC):** **`KEEP AS OPT-IN`** — **`video` resolves `faster`** (`80.417 -> 74.369 s`, **`-7.52%` / `1.081×`**, `3/3` wins; `endgame 1.42×`, `second chance 1.10×`), `2,803/2,835` (`+0` on all 8 demos), `1,461` vias, `0/8` new DRC; 8-demo median sum `-5.00%`.
  - **Step `C12` (item `87`, `#226` `405da094`, 29 boards × 4 configs = 116 KiCad `10.0.9` round-trips, `0/116` DRC, `6/6` `1t == 32t` PASS):** `--via-renegotiate` **DROP** (`0/41` commits, `+3.08%` exp); `--pass-rollback` **PROMOTE CANDIDATE** (`+7` on `haasoscope_pro_max_test`, `0/29` regressions, `+0.14%` exp via end-of-negotiation best-snapshot settlement); `--prune-unroutable` **KEEP as opt-in** (`+12` net, `orangecrab_ext_pll -8`, `+8.01%` exp); combined **DO NOT BUNDLE**.

`record` keeps a condensed copy of the run in `bench/history/` (every router in it, with the
versions it ran at) and regenerates [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md). A unit test
fails if the page and the records disagree. Nothing pins the other routers: `update`
fetches and builds the latest of each before every run, so every comparison is against the
current state of the art.
`update` builds source routers at their branch tip and takes Freerouting's newest release.

Records are schema 2 since plan item 3: each hyperroute row also keeps the router's per-phase
profile and the round-trip stages (`export`, `route`, `import`, `drc`, plus the bench-only
`baseline_drc` and `score`), and the history page shows them as a phase table and a stage table
under each run. Schema 1 records render as before. `bench.py` prints a stage table after the
results, and `--threads 1,2,4,8,16` sweeps one board over thread counts (hyperroute only; a
column per count, then a sweep table of time, speed-up and expansions, which must not change).
Where the time goes is in [PERFORMANCE.md](PERFORMANCE.md).

## Apple hardware timing protocol

Item 296 sets the timing rules for Apple Silicon hosts (Lee's MacBook Pro M5 Max and Mac mini M4 Pro).
Decision 48 also uses this protocol for Metal-against-CPU runs on the M5 Max.
Follow these rules for each CPU or Metal timing run on macOS:

1. **Check the host before and after the block.** Run `tools/bench.py --check-env` with KiCad's bundled Python.
   Record the hardware model (`hw.model`), CPU name, physical and active core counts, performance levels (`hw.nperflevels`, `hw.perflevel*.name`, `hw.perflevel*.physicalcpu`), power source, power mode, thermal state, load average, and competing processes.
2. **Use KiCad's bundled Python on macOS.** Run `tools/bench.py` and `tools/kicad_roundtrip.py` with `/Applications/KiCad/KiCad.app/Contents/Frameworks/Python.framework/Versions/Current/bin/python3`.
   System Python has no `pcbnew` module and silently falls back to the SWIG-free exporter, which changes DSN inputs and routed counts.
   Verify that `kicad-cli version` and `pcbnew.GetBuildVersion()` report `10.0.9`, and verify `(host_version "10.0.9")` in each exported DSN file.
3. **Require an exclusive slot.** Stop all competing builds, routers, test runners, and heavy workloads before timed runs.
   `tools/ab_bench.py --idle` checks `ps -eo comm=` before and after each run on macOS.
   Runs on a shared Mac (`in use`) give no speed claim; use them only for deterministic counts, expansions, `.ses` SHA-256 hashes, and KiCad DRC.
4. **Control power and prevent sleep.** Connect AC power (`pmset -g batt` must report `'AC Power'`).
   Keep Low Power Mode off (`pmset -g` `powermode` must not be `1`).
   Wrap timed runs in `caffeinate -dims`; `tools/ab_bench.py --idle` also starts `caffeinate -dims -w <pid>` on macOS.
   If AC power drops, power mode changes, or clock drift exceeds `1 s`, mark the block invalid and discard its timing claims.
5. **Keep workers on performance cores.** macOS on Apple Silicon does not provide hard CPU affinity masks (`pthread_setaffinity_np` is absent, and `THREAD_AFFINITY_POLICY` does not pin threads to a core cluster).
   Run at `QOS_CLASS_USER_INTERACTIVE` (or interactive terminal QoS, never under `PRIO_DARWIN_BG` or a `utility`/`background` `taskpolicy` clamp).
   Match `--threads` to the non-Efficiency core count (`performance_cpus` from `--check-env`): `hw.perflevel0.physicalcpu` on chips with Efficiency cores (M4 Pro), or all 18 Super + Performance cores on M5 Max (`--threads 6` for Super cores only).
6. **Check for thermal limits.** Read both `pmset -g therm` (`CPU_Speed_Limit`, `CPU_Available_CPUs`, `CPU_Scheduler_Limit`, and warning notes) and `NSProcessInfo.processInfo.thermalState` (`0` nominal, `1` fair, `2` serious, `3` critical) before and after every block.
   A thermal state of `serious` or `critical`, `CPU_Speed_Limit < 100`, `CPU_Scheduler_Limit < 100`, or reduced `CPU_Available_CPUs` invalidates the timing block.
7. **Warm-up, repeats, and reporting.** Run and discard at least one untimed warm-up pass before timed runs.
   Record at least three repeats per board suite, or at least three interleaved rounds with rotating arm order in `tools/ab_bench.py --idle --warmup 1 --rounds 3 --require-identical`.
   Report `min`, `median`, `max`, range `[min..max]`, spread `(max - min) / median`, and exact `.ses` SHA-256 and expansion equality.
   Target spread is below `3%` on every board longer than `5 s`.
   Overlapping arm ranges are **"not resolved"**, never "no gain".
8. **Record series and comparison limits.** File Apple benchmark records with `--series mac`.
   Never compare seconds from a Mac with seconds from Lee's PC or cloud runners.
   Compare `.ses` SHA-256 hashes and expansion counts against the PC baseline.
9. **What macOS cannot control.** This protocol cannot pin threads to specific physical cores, lock CPU or GPU clock frequencies, override automatic fan control or ambient temperature, stop background macOS daemons (`WindowServer`, Spotlight, iCloud, `coreaudiod`), or allocate privileged large pages (always use ordinary pages).

The [first six Mac records](../bench/history/mac/README.md) use router `3d8fec02` on the M5 Max.
On 26 December 2026, the eight demos and 21 KRT boards matched the PC sessions and expansion counts.
KiCad 10.0.9 found zero new DRC violations. The first KRT block exceeded 3% on four boards.
A second full block passed. The largest spread for boards over 5 s in the records was 2.39%.
The [sweep report](../bench/sweeps/2026-12-25_item296-mac-m5max/README.md) gives the figures for both blocks
and all three interleaved CPU and Metal rounds.

The [Train 18 sweep](../bench/sweeps/2026-12-26_item296-train18/README.md) used router `7684f177` on the same day.
Mac records 0007 to 0012 cover the demos and a full KRT repeat. The largest spread above 5 s was 2.94%.
All 29 boards had zero new DRC violations. Metal was faster on `video`, slower on 18 boards and
not resolved on ten boards. Each of the 324 Mac sessions matched the full session hash in
`pc/0038` or `krt-boards/0032` at the same commit. The PC was in use. Use its results for functional checks only.

## Item 134, variant matrix and sealed evaluation

The [development matrix](../bench/sweeps/2026-12-21_item134-variant-matrix/README.md) covers all 174 attempts.
[The matrix tool](../tools/variant_matrix.py) gave an oracle gain of 50 connections over the default.
Item 135 can proceed. The [earlier screen](../bench/sweeps/2026-12-19_item134-variant-matrix/README.md) used different builds.

Use only the eight KiCad demos and the 21 KRT boards for development. Count each
board once. Keep all four `fb_t2q_*` cases in one group in every split. Do not
inspect the 17 held-out boards, their features or their results during development.
Do not use the external suites or new development boards to change this matrix.

Compare the default with each of these options in isolation, in this order.

1. `--portfolio 8`
2. `--pass-rollback`
3. `--prune-unroutable`
4. `--parallel-astar`
5. `--global-route`

Use one executable and the same project rules, thread count and KiCad 10.0.9
for all six runs on each board. Use ordinary pages. Record the time for each
attempt. Use the [PC timing protocol](#pc-timing-protocol) for any speed claim.
Run parallel A* on all 21 KRT boards as well as the demos. The earlier four-board
test was a screen. Also test soft keep-away with the partner cases from #264
before a change to the default. The 29 boards do not exercise that race.

Use the KiCad connection count after session import. Reject a result with a new
DRC violation. Count skipped, failed and unverified attempts separately. Compare
totals only on boards with valid results for every option. Show gains and losses
against the default for each board. The single best option has the largest sum.
The oracle takes the largest count on each board, then adds those counts. Include
the default in both choices. Keep the first option on a tie, with the default
first. The gap is the oracle total minus the best single total.

Use the oracle gain **over the default** for the item 135 decision. A gain of
less than 15 connections on the full 29-board matrix stops item 135. A gain of
15 or more permits further study. Neither result changes a default. Do not make
this decision from a partial matrix or a comparison of different builds.

### Sealed evaluation log

The original protocol reserved 17 boards for a single proposal.
Before access, append a dated entry here. Give the proposal ID, operator, frozen
commit and binary hashes, options, rules, KiCad version, corpus revision and
pass criteria. Specify the current default as the control. Require all 17 valid
pairs and zero new DRC violations. Freeze the decision rule before the run.

Run the frozen pair once per board. Append the finish time, coverage, aggregate
result, decision and evidence reference to the entry. Log each start, including
an interruption or a failed attempt. An incomplete run cannot pass. Do not
retry to improve the score, select variants from these results or use a failed
case for tuning. Keep case details out of development. A new proposal needs a
new entry and an independent development record. Retire the set if it informs
development.

Item 134 did not use the held-out boards.

**24 December 2026, item 375 (error, not an evaluation).** During development, a scan of all board files in the repository also read the 17 held-out boards with `tools/board_fact_verify.py` and saved copies of them in KiCad 10.0.9.
There was no entry before the access. No router ran, and there is no routing result. The review found the error before the merge, and the data is not in the record. Item 375 changed no router default.

**30 December 2026, item 135 (`--variant-portfolio`) on `bench/corpus/heldout` (17 boards) — `PASS_KEEP_OPT_IN` — OPENED & RETIRED.**
- **Proposal ID:** `item135-variant-portfolio-heldout1-2026-12-30` (operator Lee Farrand, authorized 2026-12-30, executed on `ub-1` Linux `2026-12-30T22:21:03Z` to `2026-12-30T22:48:06Z`).
- **Frozen inputs:** source commit `781b00cf1f837f46d9635caf2e2ea65081c12a5d`, proposal freeze commit `1e75336e7096cfcaf3c3c874430a290b3815f863`, Release binary SHA-256 `1803be1e3233bd6dc4647894433ed81fd656e5a2197e89d95a7ffd26e35da6dc` (GCC 15.2.0 `-O3 -DNDEBUG -ffp-contract=off`), KiCad `10.0.9` (`KR_NO_SWIG=0`), corpus manifest SHA-256 `025ef38f91a0cb061b03cca40afbcc6ba24ce66876dfc671ab8482f3d5931571`, ordinary pages.
- **Options & pass criteria:** control default (`--threads 12`) vs candidate `--variant-portfolio --threads 12` (plus 1-thread determinism check); required 17/17 valid pairs, zero new KiCad `10.0.9` DRC violations on all 51 imports, zero per-board clean-connection losses, byte-identical 1t/12t candidate `.ses` SHA-256, attempt 0 parity, and nonnegative net clean-connection gain.
- **Aggregate result & decision:** **17/17 valid pairs**, **1,074/1,082 vs 1,073/1,082 clean connections (`+1`, `0` losses)**, **`-36` vias** (`568 -> 532`), **`-84.85 mm` wire**, **0/51 new DRC violations**, **17/17 byte-identical 1t==12t candidate sessions** -> **`PASS_KEEP_OPT_IN`** (router defaults unchanged; `--variant-portfolio` remains opt-in; no PC wall-clock speed claim from Linux `ub-1`; exclusive StudyPC timing recorded separately in Slot 4).
- **Evidence & retirement:** [bench/sealed_eval/2026-12-30_item135-heldout/README.md](../bench/sealed_eval/2026-12-30_item135-heldout/README.md) and [results.json](../bench/sealed_eval/2026-12-30_item135-heldout/results.json) (verified by `tests/python/test_item135_sealed_eval_record.py`). **`bench/corpus/heldout` is now OPENED & RETIRED** and must not be reused for tuning or future sealed decisions.

**30 December 2026, item 225 (`v0.3` default options CRTP) on `bench/corpus/heldout2` (20 boards) — `REJECT_KEEP_CURRENT_DEFAULTS` — OPENED & RETIRED.**
- **Proposal ID:** `item225-v03-defaults-crtp-heldout2-2026-12-30` (operator Lee Farrand, authorized 2026-12-30, executed on `ub-2` Linux `2026-12-30T22:40:45Z` to `2026-12-30T22:44:38Z`).
- **Frozen inputs:** source commit `781b00cf1f837f46d9635caf2e2ea65081c12a5d`, proposal freeze commit `51483a531f639e6db89c75cbd794ed2f7a2983e2`, Release binary SHA-256 `ffd2180d9ef6081b1dc584e5c5090ec7fb31f8ae2248cf4bd9d30b70dec66699` (GCC 15.2.0 `-O3 -DNDEBUG -ffp-contract=off`), KiCad `10.0.9` (`KR_NO_SWIG=0`), corpus manifest SHA-256 `cb715cd3a65bf49120790bc3c70851f5a763d3958ead4bad231ab86d2fb13e7`, ordinary pages.
- **Options & pass criteria:** control `--pass-rollback --threads 12` vs candidate CRTP `--pass-rollback --conflict-repair --post-smooth-recovery --route-tidy --pour-layer-cost --threads 12` (plus 1-thread determinism check); required 20/20 valid pairs, zero new KiCad `10.0.9` DRC violations on every board for both arms, zero per-board clean-connection losses, byte-identical 1t/12t candidate `.ses` SHA-256, and positive combined clean-connection gain.
- **Aggregate result & decision:** **20/20 valid pairs**, **1,975/2,220 vs 1,973/2,220 clean connections (`+2`, `0` losses)**, **20/20 byte-identical 1t==12t candidate sessions**, **FAILED the zero-new-DRC gate** due to `272` identical baseline+CRTP new DRC violations across 3 unseen boards (`199` `track_width`, `47` `drill_out_of_range`, `26` `via_diameter`; `0` new DRC on the other 17 boards) -> **`REJECT_KEEP_CURRENT_DEFAULTS`** (router defaults and golden hashes remain unchanged; no PC wall-clock speed claim from Linux `ub-2`).
- **Evidence & retirement:** [bench/sealed_eval/2026-12-30_item225-heldout2/README.md](../bench/sealed_eval/2026-12-30_item225-heldout2/README.md) and [results.json](../bench/sealed_eval/2026-12-30_item225-heldout2/results.json) (verified by `tests/python/test_item225_sealed_eval_record.py`). **`bench/corpus/heldout2` is now OPENED & RETIRED** and must not be reused for tuning or future sealed decisions.

#### Frozen comparisons and replay costs

**30 December 2026. Both sets are now open and retired.** These entries
summarize the frozen evaluation records. Keep both sets out of training,
development, tuning and further decisions. No board identities appear here.

Lee Farrand authorized both one-shot evaluations on Linux at
`781b00cf1f837f46d9635caf2e2ea65081c12a5d` with KiCad 10.0.9. Each preserved
placement and project rules, stripped pours, exported once and reused the same
DSN. Both required every pair to complete, zero new DRC violations per arm,
no board losing clean connections and identical 1-thread and 12-thread
candidate sessions.

| Proposal and UTC interval | Frozen comparison and additional rule | Aggregate decision |
|---|---|---|
| `item135-variant-portfolio-heldout1-2026-12-30` · ub-1 · 22:21:03 to 22:48:06 | Default vs `--variant-portfolio`. Require incumbent parity and a nonnegative gain. | **`PASS_KEEP_OPT_IN`**. 17/17 valid pairs, 1,073 → 1,074 of 1,082 clean connections, 568 → 532 vias, zero new DRC. All incumbent and thread checks passed. |
| `item225-v03-defaults-crtp-heldout2-2026-12-30` · ub-2 · 22:40:45 to 22:44:38 | `--pass-rollback` vs the same plus `--conflict-repair --post-smooth-recovery --route-tidy --pour-layer-cost`. Require a strictly positive gain. | **`REJECT_KEEP_CURRENT_DEFAULTS`**. 20/20 pairs completed. Both arms added 272 errors on three boards each. The 17 DRC-clean pairs gained one connection, insufficient to pass. |

Item 135 selected routes used 257,433,074 expansions against 284,193,561 for
the control (−26,760,487). All variant attempts together used 1,583,972,412
(+1,299,778,851). The winning route's count understates the search cost.

| Evidence commit and record under `bench/sealed_eval/` | Frozen binary SHA-256 | Corpus manifest SHA-256 |
|---|---|---|
| `8b2a30a6c` · `2026-12-30_item135-heldout/results.json` | `1803be1e3233bd6dc4647894433ed81fd656e5a2197e89d95a7ffd26e35da6dc` | `025ef38f91a0cb061b03cca40afbcc6ba24ce66876dfc671ab8482f3d5931571` |
| `2bdae9682` · `2026-12-30_item225-heldout2/results.json` | `ffd2180d9ef6081b1dc584e5c5090ec7fb31f8ae2248cf4bd9d30b70dec66699` | `cb715cd3a65bf49120790bc3c70851f5a763d3958ead4bad231ab186d2fb13e7` |

## Public power boards (item 255)

The [three moteus projects](../bench/corpus/power/README.md) form the `power-boards` series.
Each record compares the routed copper with the original copper.
Keep the pours on all three boards.
KiCad compares the errors on the routed copy with the errors on the stripped copy after a zone refill.
The [manifest](../bench/corpus/power/corpus.json) gives the separate DRC counts for the original copper.
The 29 boards in the regression checks stay the same.

## Public large boards (item 132)

The [six Antmicro projects](../bench/corpus/large/README.md) form the `large-boards`
development series. The series has no regression gate. Keep it separate from the demos,
KRT and the sealed evaluation. Lee's boards remain the requirement for Step W5.

Use `python tools/corpus.py show bench/corpus/large` to check the source files and read
the classes, rule limits and unsupported rules. Some custom rules have no router equivalent.
Use KiCad to check the result against the original project rules.

Run `python tools/corpus.py check-large-rules` with KiCad 10.0.9 Python.

The harness sets the PolarFire drill to the project minimum of 150 µm on a temporary copy.
It keeps the 450 µm pad. The Jetson 1 mm floor applies to all copper on 293 differential nets.
The original rule applies only to zones on the same layer and excludes 93 USB nets.
See the [input checks](../bench/corpus/large/README.md#custom-rules-and-through-drills).

Use `tools/bench.py --boards bench/corpus/large` with a time limit and a JSON output file.
Record the peak resident memory of each router process.
Use `tools/bench_history.py record` with `--series large-boards`.
A timeout without a session gives no evidence of how many connections the router can make.

### First record, 21 December 2026

[large-boards/0001](../bench/history/large-boards/0001_2026-12-21_item-132-large-boards_4e43dc9.json) uses HyperRoute `4e43dc93` on Lee's PC with Ubuntu 24.04 under WSL 2.
**PC in use (functional/DRC/memory record, zero wall-clock speed claims).**
The run used ordinary pages, `--threads 16` and `--time-limit-s 15`.
All other router options kept their defaults except for the project rules.
The external limit was 120 seconds per process.

All six runs stopped early.

The time limit applies to negotiation. The elapsed time includes setup and final work.
The time limit can change the results between runs.
GNU time `%M` gives the peak resident memory of each router process.
The harness compared KiCad 10.0.9 DRC results before and after session import without a zone refill.

| Board | KiCad connections | New DRC | Route (s) | Peak RSS (KiB) | Workers |
|---|---:|---:|---:|---:|---:|
| jetson-agx-thor-baseboard | 1,713 / 3,462 | 1 | 22.91 | 6,326,160 | 8 |
| k410t-devboard | 1,721 / 3,231 | 1 | 22.86 | 5,846,328 | 9 |
| lpddr4-test-board | 1,305 / 1,331 | 1 | 16.56 | 2,160,480 | 14 |
| polarfire-som | 871 / 1,667 | 1 | 17.45 | 3,669,156 | 16 |
| data-center-rdimm-ddr4-tester | 1,231 / 2,209 | 0 | 18.81 | 4,700,148 | 9 |
| data-center-rdimm-ddr5-tester | 1,527 / 2,544 | 0 | 20.10 | 4,735,200 | 8 |

KiCad counted 8,368 of 14,444 connections and four new errors.
Reject the four affected sessions. The JSON record gives the items and coordinates.

- Jetson has 0.1581 mm from the track on `Net-(D65-C)` to the J2 hole. The minimum is 0.2200 mm.
- On Kintex, a 0.0500 mm VDC segment has an open end at (186.05, 182.7) mm on B.Cu.
- LPDDR4 has 0.1665 mm from the shield track to the J1 hole. The minimum is 0.2500 mm.
- The PolarFire solder mask aperture at Y5 pad 3 overlaps a via on `/Bottom Connector/PCIE.TXD0_P`.

### Check with stricter copper clearance

[large-boards/0002](../bench/history/large-boards/0002_2026-12-21_item-132-stricter-copper-floors_e6fda26.json) uses HyperRoute `e6fda265` with the same DSNs, time limits, thread request and page mode.
**PC in use (functional/DRC/memory record, zero wall-clock speed claims).**
For the four affected boards, the router used the project hole clearance as the minimum clearance for all copper.
The `--min-clearance-um` values were 220 for Jetson, 200 for Kintex, 250 for LPDDR4 and 190 for PolarFire.
The RDIMM options did not change.

The new floors also changed the grids on the four boards.
Each JSON row gives the grid size and the project options.
KiCad used the same project files and stripped baselines for both runs.

| Board | KiCad connections | New DRC | Route (s) | Peak RSS (KiB) | Workers |
|---|---:|---:|---:|---:|---:|
| jetson-agx-thor-baseboard | 2,060 / 3,462 | 0 | 18.28 | 5,099,280 | 13 |
| k410t-devboard | 1,227 / 3,231 | 0 | 27.02 | 9,241,936 | 11 |
| lpddr4-test-board | 1,258 / 1,331 | 0 | 15.73 | 2,894,552 | 16 |
| polarfire-som | 835 / 1,667 | 0 | 16.07 | 3,232,408 | 16 |
| data-center-rdimm-ddr4-tester | 1,330 / 2,209 | 0 | 17.13 | 5,049,128 | 9 |
| data-center-rdimm-ddr5-tester | 1,285 / 2,544 | 0 | 18.05 | 5,012,648 | 8 |

KiCad counted 7,995 of 14,444 connections and no new DRC violations.
The stricter floors can prevent valid routes. This result does not clear the errors at the original limits.
The cap can change which connections the router attempts. Do not infer the cause of a change from these two runs.

### Corrected sessions with the original limits (item 231)

[large-boards/0003](../bench/history/large-boards/0003_2026-12-22_item-231-corrected-large-board-sessions_02dfa1a.json) uses HyperRoute `02dfa1a9` with the original project limits, `--threads 16` and `--time-limit-s 15`.
**PC in use (functional/count verification only, zero wall-clock speed claims).**
The run used ordinary pages. Other jobs ran at the same time.

| Board | KiCad connections | New DRC | Peak RSS (KiB) | Workers |
|---|---:|---:|---:|---:|
| jetson-agx-thor-baseboard | 1,713 / 3,462 | 0 | 6,340,088 | 8 |
| k410t-devboard | 1,737 / 3,231 | 0 | 5,938,544 | 9 |
| lpddr4-test-board | 1,307 / 1,331 | 0 | 2,776,976 | 14 |
| polarfire-som | 918 / 1,667 | 0 | 3,781,784 | 16 |
| data-center-rdimm-ddr4-tester | 1,270 / 2,209 | 0 | 4,904,764 | 9 |
| data-center-rdimm-ddr5-tester | 1,565 / 2,544 | 0 | 4,848,892 | 8 |

KiCad counted 8,510 of 14,444 connections and no new DRC violations. All six runs stopped early.
LPDDR4 stopped in pass 5. An earlier run with the same search code stopped in pass 7 with 1,320 connections.
The time limit can change the sessions, so a clean run alone does not show that a cause is corrected.
The [region copies](../tests/fixtures/large_board_regions/README.md) show that: KiCad reports each recorded clearance and mask error on them,
and the corrected export and router give no new error there.

[Item 293](../bench/sweeps/2026-12-26_item293-lane-order/README.md) measured only the bus nets on these six boards.
The default order routed 2,712 of 3,009 bus connections. The previous limit and the new limit for `--bus-lane-orders` gave 2,718.
KiCad found no new DRC violations in the selected sessions. The PC was in use. These counts give no measure of speed.

## Public complex boards (item 585, 28 December 2026)

**PC in use.** This [first record](../bench/history/complex-boards/0001_2026-12-28_item-585-complex-boards_930db4d.json)
gives functional counts and memory use. Do not use the times to compare speed.
The [19 complex boards](../bench/corpus/complex/README.md) form a separate series.
The eight demos and 21 KRT boards keep their baselines.

KiCad counted 26,773 of 29,215 connections. This total includes five rejected sessions with at least 839 new errors.
The other 14 boards had 18,615 of 20,444 connections and no new reported errors.
The JSON field `new_drc_findings` gives each new report with the affected items and their positions in mm.

StudyPC ran the Release build of `930db4da9` with ordinary pages and KiCad 10.0.9 (`pcbnew` and `kicad-cli`).
Each board had one negotiation pass and zero repair rounds. The router kept its normal endgame and cleanup budgets.
The harness ran one board at a time without a time limit.

To repeat the run, use the Python interpreter from KiCad with `kicad-cli` on the path.
The command below disables the default 1,800-second limit on the complete round trip.

```bash
git lfs pull --include="bench/corpus/complex/**"
KR_NO_SWIG=0 python -c "
import sys
sys.path.insert(0, 'tools')
import bench, kicad_roundtrip as kr
bench.run_tree = lambda cmd, outer: kr.run_tree(cmd, None)
sys.exit(bench.main())" \
  --boards bench/corpus/complex --router hyperroute=build/hyperroute.exe --out complex-out --json complex.json \
  -- --threads 8 --max-iterations 1 --repair-rounds 0
```

KiCad counted connections on the board after removal of tracks, vias and copper pours, then after session import.
The counts exclude off-board pads. KiCad used the project rules and rule areas. It did not refill zones.

The DRC columns give error counts before and after import. A plus sign marks a lower bound.
Each new error lacks a match by type and item IDs in the first report. Each match consumes one entry.

Peak memory is the maximum of `phases[].memory.peak_working_set_bytes` for the router, divided by 1,024.
The record includes the command, rule arguments, input and session hashes, worker count and DRC error types for each board.

| Board | Routed | Total | DRC before | DRC after | New DRC | Expansions | Vias | Peak (KiB) | Workers |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| `obc-adcs-board` | 837 | 938 | 26 | 26 | 0 | 159,395,494 | 325 | 2,854,780 | 8 |
| `artix-dc-scm` | 1,579 | 1,710 | 0 | 0 | 0 | 424,520,815 | 710 | 5,334,680 | 8 |
| `Marble` | 3,577 | 3,766 | 23 | 23 | 0 | 1,272,885,876 | 1,982 | 6,708,144 | 8 |
| `EDA-03613-V3-1` | 596 | 622 | 201+ | 201+ | 0 | 66,408,914 | 308 | 1,727,964 | 8 |
| `ddr5-testbed` | 228 | 255 | 0 | 0 | 0 | 83,954,072 | 82 | 1,514,056 | 8 |
| `ducktop2-center` | 2,033 | 2,313 | 0 | 555+ | 555+ | 553,355,004 | 1,043 | 8,840,164 | 8 |
| `haasoscope_pro_adc_fpga_board` | 1,709 | 1,820 | 0 | 0 | 0 | 465,073,952 | 596 | 9,334,160 | 8 |
| `linecard` | 2,553 | 2,643 | 0 | 0 | 0 | 451,507,808 | 766 | 6,832,752 | 8 |
| `switch-engine` | 1,530 | 1,581 | 0 | 199+ | 199+ | 569,983,305 | 574 | 9,768,176 | 8 |
| `lpddr5-testbed` | 736 | 863 | 1 | 1 | 0 | 110,207,539 | 219 | 1,577,060 | 8 |
| `oculink-to-10gbe-adapter` | 1,271 | 1,311 | 6 | 6 | 0 | 171,668,976 | 356 | 3,532,200 | 8 |
| `iMX8MPLUS-SOM-EVB_Rev_B` | 893 | 997 | 4 | 4 | 0 | 206,700,511 | 626 | 4,092,032 | 8 |
| `bmc-reference-osm` | 1,506 | 1,627 | 0 | 0 | 0 | 429,546,727 | 704 | 3,712,832 | 8 |
| `satnogs-comms` | 1,106 | 1,631 | 11 | 11 | 0 | 377,218,097 | 296 | 9,168,536 | 8 |
| `sdi-mipi-video-converter` | 964 | 1,079 | 5 | 88 | 83 | 375,564,862 | 476 | 3,759,816 | 8 |
| `sodimm-ddr5-tester` | 1,813 | 1,915 | 5 | 6 | 1 | 717,561,135 | 794 | 11,469,836 | 8 |
| `thunderbolt-to-10gbe-adapter` | 1,818 | 1,883 | 2 | 3 | 1 | 622,508,256 | 526 | 5,567,824 | 8 |
| `thunderbolt-gpu-adapter` | 1,016 | 1,074 | 70 | 70 | 0 | 168,669,256 | 307 | 4,062,004 | 8 |
| `DFTBoard` | 1,008 | 1,187 | 180 | 180 | 0 | 262,312,548 | 397 | 3,917,944 | 8 |
| All boards | 26,773 | 29,215 | 534+ | 1,373+ | 839+ | 7,489,043,147 | 11,087 |  |  |

On SatNOGS, removal of 13 off-board pads splits a group of connected pads. The count increases from 1,628 to 1,631.
The history gives the difference as `-3 off-board`. Marble excludes two connections and CERN excludes one.

The harness marks 199 or more reports of one type as a possible truncation. Both CERN reports reached this limit for `malformed_courtyard`.
All 199 entries and the two `copper_edge_clearance` errors matched by item ID.
All 198 footprint blocks matched byte for byte after conversion to LF. Session import left the courtyards unchanged.
The CERN row in the generated history shows `0+` new errors because of this limit.

### Ducktop2 Center

Reject this session. The [project rules](../bench/corpus/complex/ducktop2-center/ducktop2-center.kicad_dru)
include constraints that the DSN route did not enforce.
The harness also flagged the 290 clearance reports as a possible lower bound.

| KiCad error | Reports | Cause and correction |
|---|---:|---|
| `clearance` | 290 | The 0.15 mm class clearance did not enforce the NextPCB minimum for vias on different nets (239) or vias near tracks (51). Apply the 0.20 mm and 0.18 mm limits to the respective pairs. |
| `items_not_allowed` | 199+ | The router omitted both track restrictions. Reserve In1, In3 and In6 for GND (192 reports). Restrict controlled impedance tracks to F.Cu, B.Cu and In2.Cu (7 reports). |
| `diff_pair_gap_out_of_range` | 39 | The router omitted the outer layer gap limits. Enforce the 0.1524 mm maximum for DIFF_85 (27) and 0.2032 mm for DIFF_90 (12). |
| `track_width` | 27 | Class width floors applied the outer widths on In2.Cu. Use 0.114 mm for DIFF_85 (18) and 0.111 mm for DIFF_90 (9) on that layer. |

A separate `pcbnew` check applied the two layer restrictions to all 7,031 track segments.
Of the 825 non-GND segments on ground layers and 104 differential segments on prohibited layers, 61 met both conditions.
The 868 distinct segments include all 199 that KiCad reported.
The record lists the other 669 segments separately. They do not increase the KiCad report count.

### LatentRed switch engine

Reject this session. The [ViaToPlaneClearance rule](../bench/corpus/complex/latentred-switch-engine/switch-engine.kicad_dru)
specifies 0.25 mm on inner layers. It has two separate conditions, first for a zone and then for a via.
The router used the project minimum of 0.20 mm. The harness did not apply the custom hole clearance.

KiCad reported 85 track-to-via and 114 via-to-via errors at 0.2186 to 0.2481 mm.
These 199 reports cover 101 distinct item pairs. The report reached the limit.

Two checks on copies of the routed board kept the same copper and removed one condition at a time.
With only the via condition, KiCad 10.0.9 reported 199 errors. With only the zone condition, it reported zero.
Apply the 0.25 mm limit to the affected inner layer copper or refuse the rule before routing.

### SDI-MIPI video converter

Reject this session. All 83 new errors concern tracks in the `50Ohm-se_SDI_D` class on inner layers.
The [SDI_D_inner rule](../bench/corpus/complex/sdi-mipi-video-converter/sdi-mipi-video-converter.kicad_dru)
requires exactly 0.13 mm. The router used one 0.15 mm minimum across all layers and retained the 0.20 mm class width.
Apply both width limits per layer or refuse the class before routing.

### SO-DIMM DDR5 tester

Reject this session. KiCad reported one `track_dangling` error on F.Cu for `/Supply/12V_aux_fused`.
The DSN polygon for Q12 pad 5 spans a notch in the custom pad.
The session ends a 0.10 mm track at (187.1648, 131.2126) mm inside that notch.
At this Y coordinate, the gap extends from X = 187.083001 to 187.338001 mm.
The track radius leaves 0.031799 mm to the nearest copper.

The KiCad pad hit test confirmed that the endpoint lies outside the pad.
Preserve the concave pad outline and check terminal contact against the actual copper.

### Thunderbolt 10GbE adapter

Reject this session. KiCad reported one edge clearance error between the GND track on B.Cu and the non-plated slot in J1.
The 0.10 mm track runs from (125, 150.05) to (125.8, 149.25) mm.
The DSN hole record specifies 0.20 mm clearance for the 0.88 × 0.53 mm slot at (125.975, 150.135) mm.

The actual clearance of 0.3108 mm satisfies that limit. KiCad applies the 0.40 mm board edge minimum to this slot.
Apply the edge minimum to non-plated slots during export and verification.

## A corpus of your own boards

Plan item 25. A corpus is a folder of KiCad projects; `tools/bench.py --boards DIR` routes every
`.kicad_pcb` under it (KiCad's backup folders and autosave files aside), each with the rules of
the project beside it (`.kicad_pro` design rules and net classes, `.kicad_dru` custom rules), and
scores it as the demos are scored.

```bash
python3 tools/corpus.py manifest ~/boards --keep-pours mainboard psu   # writes ~/boards/corpus.json and prints it
python3 tools/bench.py --router build/hyperroute --boards ~/boards --route-timeout 1200 --json run.json -- --time-limit-s 900
python3 tools/bench_history.py record run.json --series lee-boards --label "first run" \
  --commit $(git rev-parse --short HEAD) --settings "all threads, --time-limit-s 900, 1200 s cap"
```

- **The manifest** (`corpus.json`, written by `tools/corpus.py manifest DIR`, no KiCad needed)
  lists per board: copper layers, net classes with track width and clearance, the floors the
  custom rules give the router, how many custom rules the router can't take (KiCad's DRC still
  checks those), the largest clearance and widest track, and the pours with their nets.
  `--keep-pours BOARD...` names the boards routed with their pours kept (their nets are left to
  the pour and the zones refilled before DRC); the others are stripped of pours, as the demos
  are. Without a manifest, `--boards` reads the folder as it stands and keeps no pours. A
  manifest that no longer lists exactly the boards in the folder stops the run: write it again
  (what was set before is kept). Each run reads the boards' facts afresh and takes only the
  settings (synthetic, source, kept pours, notes) from the manifest, so a project or rule file
  edited since the manifest was written is recorded as it was routed.
  `--out` must be outside the corpus folder (the run refuses it otherwise): the board copies it
  writes would be read as corpus boards on the next run.
- **The series.** `record --series NAME` files the run in `bench/history/NAME/`, numbered on its
  own, and [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md) shows each series in its own section
  with the manifest of each run. The demo tables never include a corpus, and `record` refuses
  corpus results without `--series`. The change columns compare a run with the series' run
  before it. A series is all synthetic or all real boards: `record` refuses a run that would
  mix them.
- **Time limits.** A run the router's own `--time-limit-s` cut short is marked `(limit)` beside
  its time: the result is what the router had by then, not a failure to route. `(cap)` and
  `timeout` are runs the harness stopped at `--route-timeout`.
- Two boards may not share a file name: results are filed by board name.
- **Why a pad was left.** `--explain-unrouted` (before the `--`) passes hyperroute's option of
  that name and adds a table to the output and to `--md`: per board, each pad left unrouted,
  the nets in the way with their cells, the pad's place and the stage that lost it. The router
  searches each such connection once more after routing, so the run takes longer; the result is
  the same (checked on one board: synthetic-StickHub-pours-base, 97 of 128 and 1,063,360
  expansions with and without). The full answers are in the `--json` rows under `router`.
- **What the designer did for an open connection.** Run
  `python3 tools/designer_replay.py RUN_DIR NAME DESIGNER.kicad_pcb --verifier build/tests/kr_verify_fixture`.
  It gives the designer's path one or more classes, such as `narrow-track` or `off-grid`. The
  [item 227 ledger](../bench/sweeps/2026-12-22_item227-designer-copper/README.md) has all 778
  connections of the default router (PC in use, zero speed claims).
- **Why a KiCad connection is open.** Run
  `python3 tools/bench.py --demos --router build/hyperroute --explain-unrouted --out bench-out --json run.json`
  with KiCad's Python. Each board gets a cause table and a `BOARD.gaps.json` file. To read
  saved outputs without routing again, run
  `python3 tools/gap_report.py bench-out --json gaps.json` (add `--refill` for a pours-kept run).
  The history record keeps the counts, including the number of blocking nets for congestion.
  An empty count means the board was checked. Older records omit the fields.

  The rows are KiCad ratsnest edges. Pad UUIDs in the routed DRC identify their endpoints.
  A pad named by the reader as missing, an off-board endpoint, a static obstruction, a missing
  terminal, an explicit limit, and forward or reverse conflict counts are direct evidence.
  Fine pitch and congestion are inferences from the saved search and the nearest neighbouring
  copper pad on the footprint. An off-board endpoint appears in its own column. KiCad's count
  before and after removing off-board pads from their nets gives the number actually excluded.
  Removing a pad can replace two DRC edges with one on-board edge. The report measures each
  affected net's change in KiCad, retains the raw endpoints, and lists any additional on-board
  connections under `additional_on_board_connections` with indeterminate causes. On a capped
  DRC, `kicad_comparable` is unknown for per-net comparisons.

  A router explanation can be attached to at most one edge. An ambiguous assignment, missing
  explanation or an edge KiCad omitted from its capped DRC listing is indeterminate. The JSON
  keeps both the unmatched edges and the unmatched explanations, with per-net count differences.
  A DRC cap, a shared pad number or different choices of endpoint can leave an explanation
  unmatched. A board-wide stopping condition alone does not establish the cause at a pad.

  To replay the original 2026-11-22 classification, run
  `python3 -m unittest discover -s tests/python -p test_gap_report.py`. The saved video
  explanations give 71 fine pitch, 29 reverse only, 10 clear paths and one congestion.
  Of the reverse-only pads, 22 met the original fine-pitch rule. Folding these 29 back into
  the original classes gives 93 fine pitch and eight congestion. Coldfire gives ten fine
  pitch, six reverse only and one clear path. Its eighteenth connection was on the omitted
  TA-101 net, diagnosed in a separate reader run. Both interf_u pads were congested.
  On StickHub the saved per-pad classifier gives one fine pitch and one congestion; the sweep
  authors grouped both under the same congested corner. Multichannel's 44 off-board pads
  accounted for 40 open connections. The other three demos were complete.
- **Against the board's own routing.** For a board that comes routed, each row carries
  `original`: the tracks, vias and track length the file came with, and the connections KiCad
  counts open on it (pours as the file has them filled). The output gets a table of ours beside
  it. A ratio is given only where both leave the same number of connections open: copper is
  only comparable between routings that connect the same things. The record keeps `original`
  per board; the history page does not show it.

### Synthetic tiled video inputs (item 31)

Generate the four boards from the KiCad 10.0.9 `video` demo. Pass the
folder containing `video.kicad_pcb` and a new output folder outside the checkout:

```sh
python tools/tiled_video.py /usr/share/kicad/demos/video ../tiled-video-inputs
```

The generator checks SHA-256 pins for the board and project after normalising line endings
and refuses an additional custom rule file. The output contains a board and matching project
per size and a synthetic `corpus.json` for `tools/bench.py --boards`. Only the generator
and tests are distributed here. Keep generated demo derivatives local. The records use
the separate series `synthetic-tiled-video`. Its first two records (item 148) are the 4x and the 16x board.

| Copies of video | Columns × rows | Footprints | Unrouted connections |
|---:|:---:|---:|---:|
| 2 | 1 × 2 | 378 | 2,916 |
| 4 | 2 × 2 | 756 | 5,832 |
| 8 | 2 × 4 | 1,512 | 11,664 |
| 16 | 4 × 4 | 3,024 | 23,328 |

There is one rectangular outline around the tiles, with 2 mm between adjacent copies of
video's bounding box. Each tile keeps the footprint and pad geometry, board copper text,
stackup, and project routing rules. Tracks, vias and the two power pours are stripped.
References and nets have tile prefixes. On the 32 PCI address nets only, the connector's
pad joins the controller on the next tile in row-by-row serpentine order, wrapping at the
last tile. Each address net still has two pads. Power and every other signal stay local.

KiCad 10.0.8 connectivity provides the counts above. To repeat the full offline check,
set `TILED_VIDEO_DEMO` to the installed video folder and run
`python tests/python/test_tiled_video.py` with KiCad's Python. It regenerates the corpus
twice, compares the files and all pads' positions, nets and classes, checks for off-board
pads and prepares a DSN for each size. It compares every exported net's pin multiset with
the source-derived tile mapping, including KiCad's aliases for duplicate pad numbers.
It checks the matching project against the pinned project and verifies the DSN class
memberships, widths, clearances and via padstacks. Step S14 (PR #205, 2026-12-15) measured `1×–16×`
on Lee's PC with `0` new KiCad 10.0.8 DRC across `17/17` boards and closed item 31 / Step S15
**NO-GO** on a third coarse level (`N` left unset: coarse stage stays `<= 1.371%` of router time
and peak RAM stays `<= 11.21 GiB`, while `max_cells = 60M` coarsens the fine grid at `4×–16×`).

### The KiCad Routing Tools boards

`bench/corpus/krt` holds 21 boards copied on 2026-11-23 from KiCad Routing Tools at `61565f3`:
nine real designs (four with ball arrays, one of those of ten copper layers), the four boards of
its bus bench (an Allwinner H3 and its DDR3, one netlist with different copper), two KiCad demos
that are not among our 8, and six of KRT's own test boards. **They are the benchmark's second
suite** (Lee, 2026-11-23: "add all of the new boards to the benchmark"): a routing change is
benchmarked on them as on the 8 demos, and the comparison on `main` routes them with every
router (`AGENTS.md`, "The benchmark's boards"). They are real boards, in a series of their own,
`krt-boards`; the demo tables, the regression gate, the full gate and `FULL_BASELINES` are still
of the 8 demos only.
The folder's [README](../bench/corpus/krt/README.md) has each board's origin and licence, what
was left out and why, and what to know before reading a result: 15 of the 21 come with no
project file, five have no licence stated, and five exercise features HyperRoute does not have
([KRT_PARITY.md](KRT_PARITY.md)).

```bash
python3 tools/bench.py --router build/hyperroute --boards bench/corpus/krt --route-timeout 1200 \
    --out /tmp/krt-out --json krt.json -- --large-pages --threads 32
python3 tools/bench_history.py record krt.json --series krt-boards --label "first run" --commit $(git rev-parse --short HEAD)
```

The [first Windows PC record](../bench/history/krt-boards/0001_2026-11-23_first-krt-baseline-on-windows_9557422.json)
was measured at `9557422` on 2026-11-23 with Clang 23.1.6 and KiCad 10.0.8. KiCad scored
**2916/4688** in 1,687,153,830 A* expansions. Ten rows had no open connection, including
`qfn_underpad_coupling` at 0/0. All 21 runs finished within the 1200 s cap. For this single
run per board, router wall time summed to 371.008 s on the in-use PC.

| Board | New DRC violations against its stripped copy |
|---|---|
| esp_prog | 2 shorts, 4 clearance |
| watchy | 2 shorts, 4 clearance |
| ulx3s | 1 short, 8 clearance, 2 hole clearance, 9 solder-mask bridges |
| Other 18 boards | 0 |

An earlier cloud screen ([bench/sweeps/2026-11-23_krt-boards-first-look](../bench/sweeps/2026-11-23_krt-boards-first-look/README.md))
scored 2572 of 4688 connections, 10 boards complete, and found new DRC violations on esp_prog,
watchy and ulx3s, which the 8 demos have never shown.

The [PR #83 CI artifact](https://github.com/lfarrand/hyperroute/actions/runs/45143482009/artifacts/14804095573)
scored 2922/4688. All 21 denominators and 20 routed counts agree. On
`rp2350_fpga_eensy_prePlane`, CI scored 145/227 and the PC scored 139/227 with zero new
violations. The cause of the six-connection difference is open.

In the Windows run, the two geometry reports list the same 33 normalized off-board U8 pad names.
The router lists 52 occurrences because U8-1 through U8-19 each appear twice, and reports 51 excluded connections.
The harness compares pad occurrences, so this row fails its off-board agreement check.

The same Windows executable also routed all eight demos to verify the 29-board starting point.
Against [pc/0006](../bench/history/pc/0006_2026-11-23_pr-79-plan-item-36-pads-off-the-board-not-counted_8873c92.json), all eight SES files were
byte-identical. Each DSN differed only in its first line, which names its output path. The
KiCad scores (2703/2835 in total, 40 off-board connections excluded), router counts, per-board
expansions and zero new DRC violations all matched. The existing demo record and gate floors apply.

### The synthetic high-voltage stand-in

**Synthetic.** These boards are KiCad's demos with classes and rules added by
`tools/rule_corpus.py --stand-in`. They exist so that the items on wide classes, clearances in
millimetres and pours (plan items 10 and 17) have something to measure before real
high-voltage, high-current boards are in a corpus. They are not evidence about any real board,
and nothing below says how one routes.

For each of pic_programmer, complex_hierarchy, interf_u and StickHub (StickHub twice: stripped
of its pours like the others, and with its GND, +5V and +1V8 pours kept): a control that is the
demo unchanged (`-base`), a wide POWER class at 0.8 and 1.6 mm (`-pw08`, `-pw16`) and, where the
board has room for it, an HV class with a custom clearance of 1.5 and 3.0 mm to every other
class (`-hv15`, `-hv30`). One factor per board. The figures are decision 15's working
assumption, still Lee's to replace: the corpus's own 0.8 mm and 1.5 mm, then one wider and one
higher. `--power-widths MM,MM` and `--hv-clearances MM,MM` make the set with other figures; the
manifest's source line names the figures used, and a set with other figures is recorded as a
series of its own.

**An HV step is made only where there is copper room for it** (since 2026-11-20). A net's
*copper gap* is the smallest distance between the copper of one of its pads and the copper of
any other net's pad on a layer they share, measured on KiCad's own pad shapes to 1 µm (exactly up to 10 mm, or the largest clearance
asked for if that is more; past that a gap is given as a lower bound). A step
is made on a board only if a two-pad net has at least that gap, and both steps of a board use
the same nets. With the demos as they are that gives 19 boards, not 25: one HV net each on
pic_programmer (3.4 mm of gap) and complex_hierarchy (4.713 mm), and no HV board on interf_u
or StickHub, whose largest gaps are 1.14 mm and 0.225 mm; each control's note in the manifest
says so. What the gap does not measure: tracks, vias and pours (the boards are routed stripped
of them), holes with no copper, and the room a track needs to leave the pad. It is a check on
where the class is put, not a clearance check of a layout.

**The boards are not committed; their sources are pinned.** They are made from the demos KiCad
installs. `tools/rule_corpus.py` holds the sha256 of each source `.kicad_pcb` and `.kicad_pro`
as they were when the records were made (kicad-demos 10.0.8), and `--stand-in` refuses to run
on sources that differ, naming the files. `--unpinned` runs anyway and writes that into the
manifest's source line, which every row and record of the run carries. Each control's note
gives its source board's sha256.

```bash
/usr/bin/python3 tools/rule_corpus.py /tmp/standin --stand-in    # the 19 boards and their manifest
python3 tools/bench.py --router build/hyperroute --boards /tmp/standin --out /tmp/standin-out --route-timeout 420 --json standin.json -- --time-limit-s 180
python3 tools/bench_history.py record standin.json --series synthetic-hv-gap --label ... --commit ...
```

Record of 2026-11-20, series `synthetic-hv-gap`, router of `a8184d0`, 2-core VM, under a machine
lock that excluded other builds and routing (one session was editing text on the same machine),
10.7 minutes for the 19 boards. All synthetic; the full tables are that series in
[BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md).

| synthetic board | control | POWER 0.8 mm | POWER 1.6 mm | HV 1.5 mm | HV 3.0 mm |
|---|---|---|---|---|---|
| synthetic-pic_programmer | 125/125, 5.4 s | 125/125, 4.2 s | 125/125, 7.5 s | 125/125, 6.3 s | 125/125, 7.7 s |
| synthetic-complex_hierarchy | 112/112, 1.5 s | 112/112, 2.3 s | 112/112, 4.8 s | 112/112, 2.4 s | 112/112, 5.3 s |
| synthetic-interf_u | 194/200, 27.8 s | 179/200, 84.1 s | 171/200, 172.4 s | not made | not made |
| synthetic-StickHub | 224/226, 9.1 s | 203/226, 71.0 s | 200/226, 180.4 s (limit) | not made | not made |
| synthetic-StickHub-pours (pours kept) | 97/128, 1.5 s | 85/128, 6.7 s | 83/128, 1.2 s | not made | not made |

Every one of the 19 has 0 new KiCad DRC violations and no net routed under its class width.
(limit): the router reached `--time-limit-s 180` and wrote what it had; no run reached the 420 s
cap. The controls and POWER boards are byte for byte those of the first set below (compared
file by file against the old generator's output; only the four HV projects differ), and route
the same connections as they did there. A run of the same 19 an hour earlier gave the same routed
counts on all, and the same expansions on 17; the other two ran to or near the limit
(synthetic-interf_u-pw16 reached it then, at 180.2 s, and finished in 172.4 s here).

What this set can and cannot say about a clearance in millimetres: with room for it, on one net,
a 3.0 mm clearance leaves both boards complete, with about the control's expansions
(pic_programmer: control 5,975,912, 3.0 mm 5,998,683; complex_hierarchy: 1,234,017 and
1,227,794) and more time (5.4 s and 7.7 s; 1.5 s and 5.3 s). It no longer has a dense board under an HV rule at
all, so it says nothing about that case; the first set's StickHub and interf_u HV boards did,
on nets no high-voltage layout would use.

Against the demos' own routing (the table `bench.py` now prints; ratios only where both leave
the same connections open): synthetic-pic_programmer-base uses 9 vias against the demo's 6 and
1698.6 mm of track against 1745.7 mm (0.97x); synthetic-complex_hierarchy-base 3 vias against
none and 1142.8 mm against 1264.7 mm (0.90x). The interf_u and StickHub results leave
connections open that the demos' routing does not, so their copper is not compared.

#### The first set (series `synthetic-hv`, 2026-11-19): chosen by pitch

The first set chose the HV nets by *room*, a centre-to-centre pitch, and asked for 3 mm of it.
That gave 25 boards, with the 3.0 mm step on nets with less copper gap than the clearance (on
interf_u and StickHub no two-pad net had 3 mm even of pitch, so the step sat on nets with
2.54 mm and 1.7 mm of it). Its HV boards are therefore other boards than today's of the same
names, and are kept as a record, not as a baseline. They can be made again only with the tool
as it was at `e6d8969`.

First record, 2026-11-19, router of `f8c6c7b`, 2-core VM, under a machine lock that excluded other builds and routing (other sessions were editing on the same machine), 13.4 minutes
for the 25 boards. All synthetic; the full tables are the `synthetic-hv` series of
[BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md).

| synthetic board | control | POWER 0.8 mm | POWER 1.6 mm | HV 1.5 mm | HV 3.0 mm |
|---|---|---|---|---|---|
| synthetic-pic_programmer | 125/125, 4.0 s | 125/125, 3.6 s | 125/125, 7.6 s | 125/125, 4.7 s | 125/125, 7.0 s |
| synthetic-complex_hierarchy | 112/112, 1.3 s | 112/112, 2.1 s | 112/112, 3.6 s | 112/112, 2.2 s | 112/112, 4.6 s |
| synthetic-interf_u | 194/200, 25.3 s | 179/200, 69.3 s | 171/200, 152.7 s | 191/200, 31.4 s | 191/200, 32.9 s |
| synthetic-StickHub | 224/226, 7.7 s | 203/226, 62.6 s | 200/226, 180.3 s (limit) | 223/226, 34.6 s | 211/226, 97.0 s |
| synthetic-StickHub-pours (pours kept) | 97/128, 1.5 s | 85/128, 5.6 s | 83/128, 1.1 s | 96/128, 4.6 s | 89/129, 9.5 s |

Every one of the 25 has 0 new KiCad DRC violations and no net routed under its class width.
(limit): the router reached `--time-limit-s 180` and wrote what it had; no run reached the
420 s cap. The 12 boards an earlier run of the same day also routed took the same number of
expansions both times.

What the synthetic boards show about the router (and only about the router):

- **A clearance in millimetres makes each expansion dearer, not more numerous.** On
  synthetic-StickHub the control spends 1.1 µs per expansion, the 1.5 mm board 5.1 µs and the
  3.0 mm board 11.4 µs, on 6.9 M, 6.7 M and 8.5 M expansions. That is the cost plan item 10
  sets out to remove, from one HV net.
- **A wide class costs more than a high clearance on these boards, and it costs work.**
  synthetic-StickHub at 0.8 mm takes 2.5x the control's expansions (17.2 M) and routes 21
  connections fewer; at 1.6 mm it reached the limit at 43.2 M. synthetic-interf_u at 1.6 mm takes
  6x the control's time and routes 23 fewer. Item 10's constant-time check would not, by itself,
  bring back the expansions or the connections.
- **Where a board has room, neither costs much.** pic_programmer and complex_hierarchy stay
  complete at every step, within 8 s. synthetic-pic_programmer-pw08 is the control again: the
  demo's POWER class is already 0.8 mm (5,975,912 expansions both).
- **Keeping StickHub's pours is what costs it connections, before any rule is added.** The
  control with pours kept routes 97 of 128 against 224 of 226 stripped. That is the starting
  point for plan item 17, and it is one board.
- The rule corpus's StickHub-rules carries both classes at once, with +5V as its POWER net,
  and takes 193 s; the stand-in's StickHub boards carry one each, with +3.3V as the POWER net
  where pours are kept.

Since this version, "routed" is counted by KiCad's connectivity on the routed board, the same
way for every router. The earlier tables below show the router's own count; KiCad's DRC report
truncates its unconnected list at about 500, so on video and coldfire the DRC list could not
be used. KiCad also counts a few connections fewer than the router where pads overlap (video:
1458 against 1471).

Each KiCad demo board is copied and stripped of tracks, vias and copper pours. Copper and
solder-mask graphics become temporary keepouts. The board is then exported to DSN, routed,
imported back, and checked with `kicad-cli pcb drc`, using the project's own design rules.
"New violations" are violations in the routed board's report that are absent from the unrouted
copy's, matched by identity (type plus the UUIDs of the items involved), so issues already in the
demo are not counted and a fixed violation can't hide a new one. Both boards are checked with the
project's `.kicad_pro`/`.kicad_dru` rules.

## Plan item 36: pads off the board are not counted (2026-11-23)

From this item on, a board's count is of connections between pads on the board. A pad not
wholly inside the outline (outside it, across it, or in a cut-out) is not routed and its
connections are in neither figure of "routed/total"; wherever something is left out the count
says so ("160/160 (40 off-board not counted)", and in the totals row). Every router's row is
scored the same way, so copper run to an off-board pad earns nothing and its violations still
count.

Of the 8 demos only multichannel_mixer has such pads: 44, on 19 parts, 40 connections. It reads
**160/160** where it read 160/200, and the 8 demos total **2703/2835** where they totalled
2703/2875; no other board's count moves, and every session is `main`'s. Records filed before
this (`0001` to `0015`, `pc/0001` to `pc/0005`) hold 160/200 and are not rewritten: the history
page shows them as filed and says from which record the 40 are left out. The other routers'
boards from record 0013 were not kept, so their rows there cannot be scored again by this rule.
Evidence: [bench/sweeps/2026-11-23_item36-off-board](../bench/sweeps/2026-11-23_item36-off-board/README.md).

## The regression gate

The `kicad-roundtrip` CI job runs on every push and PR. It routes five demo boards (ecc83,
complex_hierarchy, pic_programmer, StickHub, interf_u) and two boards of the custom-rules
corpus (below) through a real KiCad 10 round trip with no time limit, then:

- `tools/ci_regression.py` fails a board on a router error, any new KiCad DRC violation (or a
  net routed without a track at its class width), fewer
  connections than its floor, more A* expansions than its baseline plus 5%, or wall time over
  1.5x its baseline plus 5 s. Expansions are the speed measure because the router's work count
  is the same on every machine and for every thread count, so it can be held tightly; wall
  time is only a loose guard, since shared CI runners are noisy. A run that a time limit or a
  cancel cut short fails too: it depends on timing, so its work can't be compared.
- `tools/determinism.py` routes each exported DSN twice with all threads and once with one,
  and fails unless the sessions are byte-identical and the work counts equal.
  The separate [item 114 order test](../bench/sweeps/2026-12-19_item114-dsn-order/README.md) uses
  `--permutations` to change the input. Its ranges do not change the gate.
  The [item 309 native order test](../bench/sweeps/2026-12-25_item309-native-order/README.md) runs
  `--permutations 3 --require-identical` on KiCad `.kicad_pcb`, Altium `.PcbDoc`, and Allegro
  `.brd` inputs in `ctest` and weekly in `.github/workflows/determinism-gate.yml`.

- `tools/incremental_check.py` (plan item 6) moves Q1 of the routed pic_programmer by 3 mm and
  re-routes it with `--only-parts Q1 --drop-dangling`. It fails on a new DRC violation (matched
  by type and place, since importing a session renews every track's UUID), more unrouted
  connections than the full route, any change to a net without a pad on Q1 (in the session, or
  in KiCad beyond its 0.5 µm DSN rounding), more new connections than the move broke, or a
  re-route over 10 s. `incremental-gate.yml` runs the same on coldfire (C105) weekly.

coldfire with `--escape-planner` gets the same checks weekly, and on demand, from the
`planner-gate` workflow: the planner is opt-in, so the default runs never exercise it, and in the
`kicad-roundtrip` job it took that job to 25 minutes on a slow runner.

All 8 demos at default settings get the regression check (not the determinism or incremental
ones) from the `full-gate` workflow (plan item 26): weekly, by hand, and on a pull request that
edits the workflow or `tools/ci_regression.py`. It is not a required check, and it is a release
gate: a release needs a green run at the commit being tagged. It is the only gate on default
coldfire, video and multichannel, which hold 2192 of the 2875 connections. Its baselines are
`FULL_BASELINES` (`--baselines full`): KiCad's count, the expansions and the seconds of
benchmark record 0012, and the router's own count from a run of the same router on the VM
(a record did not hold that count then; one filed since plan item 88 does, as `router_routed`).
A unit test fails while `FULL_BASELINES` disagrees with the newest benchmark record at default
settings (KiCad's count, the expansions and, where the record holds it, the router's own count),
or with `BASELINES` on the five shared boards, so a change of output cannot leave it behind.

The `netlist-gate` workflow (plan item 310) checks the referee. Each week it routes the 29 boards,
extracts the copper nets from the Gerber and drill files with KLayout, and compares the opens and the
shorts with KiCad's. It is not a required check. The
[first record](../bench/sweeps/2026-12-22_item310-netlist-check/README.md) has the same 818 opens in the
two tools.

Measured on GitHub's `ubuntu-24.04` runner on 2026-11-19, on pull request #28 (the workflow can
be started by hand on `main` only once it is merged):

| run | result | whole job | routing step | coldfire | video |
|---|---|---|---|---|---|
| [44602524254](https://github.com/lfarrand/hyperroute/actions/runs/44602524254), commit `00f1aa1` | green | 13 min 22 s | 11 min 31 s | 171.6 s | 473.9 s |
| [44606068591](https://github.com/lfarrand/hyperroute/actions/runs/44606068591), scratch commit `0a1e371` (two wrong baselines) | red, as intended | 16 min 34 s | 15 min 5 s | 224.2 s | 615.9 s |

Both runs gave the same counts and the same expansions on every board; the second runner was
simply slower (1.3x on video). The same boards took 244 s and 669 s on the 2-core VM that
afternoon (221 s and 627 s in record 0012), again with the same counts and expansions. The run
at pull request #28's final commit `16cbdbe`
([44609774375](https://github.com/lfarrand/hyperroute/actions/runs/44609774375)) and the run
started by hand on `main` after it merged
([44612338661](https://github.com/lfarrand/hyperroute/actions/runs/44612338661)) were both
green; their figures are in item 26 of [PLAN.md](PLAN.md). The job's timeout is 60
minutes: each router run is capped at 1500 s, above video's wall-time guard of 946 s, so a slow
board is failed by the gate with its figures before the job's timeout can cut the run off.

The baselines live in `BASELINES` in `tools/ci_regression.py`, the planner board's in
`PLANNER_BASELINES` (`--baselines escape-planner`), and the 8 demos' in `FULL_BASELINES`
(`--baselines full`). Routing is deterministic, so a
change that moves a board moves it exactly: when that's intended, update its line in the same
PR (each run prints the numbers to paste). Checked when the gate went in: four deliberately
broken builds each turned it red on their own measure; the planner board was checked the same way
when it joined.

| broken build | what the gate said |
|---|---|
| no rip-up repair (`repair_rounds` 0) | interf_u: routed 191, floor is 193 |
| session tracks written 30% wider | 3 to 138 new DRC violations on every board |
| weaker A* heuristic (`astar_weight` 0.9) | ecc83 +63%, complex_hierarchy +34%, pic_programmer +18% expansions |
| via cost jittered at random | sessions, connections and expansions differ between runs and thread counts on 4 of 5 boards |
| `--escape-planner` ignored (plan item 2) | coldfire with the planner: routed 525, floor is 539; KiCad counts 516, floor is 530; expansions 24% over |
| incremental routing off (`--no-incremental`, plan item 6) | pic_programmer, Q1 moved: routed 42 connections again; the moved board had only 4 unrouted (every other check passed) |

The full gate was checked with wrong baselines, not a broken build (plan item 26, one scratch
commit of pull request #28, reverted there): video's KiCad floor set one above what the router
reaches, and coldfire's expansions baseline set 10% under its real work. The gate said:

```
FAIL: kit-dev-coldfire-xilinx_5213: 293643806 A* expansions, 11.1% over the baseline 264279425 (allowed 5%)
FAIL: video: KiCad counts 1347 routed, floor is 1348
```

## Route identity

The optional `route-identity` jobs use the DSNs and project files from `kicad-roundtrip`.
They cover the five small demos and the three rule variants in `ci_regression.BASELINES`.
Each platform builds the router with `-DKR_TEST_HASH_SALT=1` and again with `2`.
These builds change the bucket layout of the router maps that use `RouteMap`.
The default build uses the standard hash. The salt does not change the DSN order.
The required build and determinism checks run independently.

Each job uses one thread, the project rules, `--stage-hashes` and `--explain-unrouted`.
The report gives separate copper and airline hashes after escape preparation, each
negotiation pass, endgame, each repair round, clean-up, verification and final publication.
The session SHA-256 checks the actual bytes. The diagnostic comparison includes work
counts, rule findings, refusal codes, selected objects and pad locations when available.
It sorts complete finding records before comparison. It retains duplicate records and
compares coordinates exactly. It excludes times, host paths and worker counts.

To repeat the comparison offline, put the six JSON files from the `identity-*` artifacts
in one folder. Run `python tools/route_identity.py compare FOLDER`. The tool checks all
15 pairs per board. It reports the first different stage for copper and airlines separately.
A session or diagnostic difference can occur when all stage hashes agree. Missing files,
incomplete traces, stopped runs and different inputs cannot establish agreement.
The command returns a nonzero status for any difference or unverified result.
The `compare-routes` job writes these results to the run summary. This is a report only.
It does not replace a KiCad DRC check.

The first completed matrix run ([50555563374](https://github.com/lfarrand/hyperroute/actions/runs/50555563374)
on PR `#325`, `1a01531b`) agreed across all 120 platform-and-salt pairs and all 139 stage
boundaries on the eight small gate boards. See
[bench/sweeps/2026-12-20_item144-route-identity/README.md](../bench/sweeps/2026-12-20_item144-route-identity/README.md).
The [push to `main` on 22 December](../bench/sweeps/2026-12-20_item144-route-identity/README.md#main-push-on-22-december-2026)
at `107efbb9b` also passed all 120 comparisons.

## Plan item 24: differential study against pcb-routing and fastroute (2026-11-23)

Route-by-route, via-by-via, and legality comparison on Lee's PC (`AMD Ryzen 9 9950X3D2`, KiCad
10.0.8, pours stripped; not a timing benchmark) of HyperRoute (`main` `e5ae357`, after items 9 and
37) against `pcb-routing` (`21650e7`, `v0.1.0-74-g21650e7`; defaults on four demos,
`--coarse-first --max-states 60000000` on `coldfire`; explicitly approved under plan decision 28)
and `fastroute` (`368a815`, `v0.1.14-1-g368a815`, `--max-time=1200`), using
`tools/compare_routes.py`. Full per-connection tables, legality JSONs, and reproduction scripts:
[bench/sweeps/2026-11-23_item24-differential-study](../bench/sweeps/2026-11-23_item24-differential-study/README.md).

| board | HyperRoute (`e5ae357`) | `pcb-routing` (`21650e7`) | `fastroute` (`368a815`) |
|---|---|---|---|
| `interf_u` | 198/200, 77 vias, 4863 mm, 0 DRC | **200/200**, 84 vias, 5120 mm, 0 DRC | **200/200**, **45 vias**, 4961 mm, 0 DRC |
| `StickHub` | 224/226, 65 vias, 472 mm, 0 DRC | **225/226**, 64 vias, 1241 mm, 0 DRC | 225/226, 56 vias, 730 mm, 109 `track_width` |
| `pic_programmer` | 125/125, 9 vias, 1699 mm, 0 DRC | 125/125, 3 vias, 1911 mm, 0 DRC | 125/125, **0 vias**, 2103 mm, 0 DRC |
| `kit-dev-coldfire-xilinx_5213` | 517/534, 297 vias, 7105 mm, 0 DRC | **527/534**, **146 vias**, 8921 mm, 0 DRC | 524/534, 226 vias, 9390 mm, 199+ `track_width` |
| `video` | 1347/1458, 707 vias, 27337 mm, 0 DRC | *(refuses board)* | 1458/1458, 729 vias, 35587 mm, 199+ `track_width` + 1 `clearance` |
| `multichannel_mixer-unrouted` | 160/200, 34 vias, 1612 mm, 0 DRC | 160/200, **16 vias**, 1939 mm, 0 DRC | *(same 40 off-board misses)* |

Key findings feeding items 14, 15, 16, 28, and 41:

- **`interf_u` (2 misses, both 100% legal on our `158.75 µm` grid + margin):** both `/DONE`
  (`U8-20`–`U9-L11`) and `/MA10` (`U5-23`–`U9-C9`) route cleanly in fixed-grid `T1` (`2/2`, 0
  existing violations) inside both `pcb-routing`'s and `fastroute`'s boards, and `pcb-routing`'s
  `/MA10` (`60.1 mm`, 0 vias, `top_copper`) has zero hits even under `+10 µm` margin DRC. Ripping
  up only `/DONE`'s 2 explain blockers (`/SEL_LPT`, `/PC-A2`) on our own routed board (`E` test)
  completes `/DONE` cleanly (`199/200`, 0 DRC, `1.89M` exp); `/MA10` stays blocked under a single
  default-order rip-up because `/OE-`, `/MA0`, and `/CS1-` reclaim `top_copper`, whereas both
  reference routers move `/OE-` and `/MA0` to `bottom_copper` (item 14 needs multiple fixed net
  orders). On vias (`77` vs `45` `fastroute`), **`42` vs `9` are on through-hole-only nets**
  (`signal | mid_route` is `35` vs `36`).
- **`StickHub` (settles which connection each `225/226` router leaves):** HyperRoute misses `+1V8`
  (`U1-25`–`U1-28`, `U1-28`–`C13-1`), `pcb-routing` routes both cleanly and misses `/U1D+`
  (`J2-3`–`U1-19`), and `fastroute` routes both (illegally necking 9 `+1V8` and 11 `+3.3V`
  segments to `0.1124 mm < 0.15 mm`) and misses `/U5D-` (`J6-2`–`U1-32`). Every one of the 226
  connections is routed cleanly by at least one clean router. In fixed-grid `T1` (`71.4286 µm`) on
  `pcb-routing`'s board, HyperRoute routes both missed `+1V8` corner links (`5/7`), leaving only
  `U1-21` and `C12-1` boxed in where `pcb-routing`'s tracks pass `3.7–9.3 µm` above `0.15 mm`
  (4 pad hits at `+10 µm` margin). Single-order `E` rip-up regressed to `223/226` (item 14).
- **`coldfire` (all 17 misses on `e5ae357` and the `297` vs `146` via breakdown):** `pcb-routing`
  routes all 16 fine-pitch QFP misses (`15` on `U102`, `1` on `U301-46`; 11/15 nets have 0
  `+10 µm` pad hits, 13/16 pass fixed-grid `84.6667 µm` `T1` directly in at least one reference
  board, and 14/16 use `<= 1` via onto a single inner layer). The 17th miss (`GND` `U102-56`–`C115-2`)
  is left open by both HyperRoute and `pcb-routing` (item 39 budget cut; `fastroute` routes it in
  `3.2 mm`, 0 vias). Conversely, HyperRoute routes 6 of `pcb-routing`'s 7 missed power connections.
  **Via gap (`297` vs `146`, `+151`):** `signal | mid_route` is **`167` vs `71` (`+96`, 63.6%)**,
  `plane` (`GND` + `+3.3V` with pours stripped) is **`81` vs `32` (`+49`, 32.5%)**, and
  `signal | escape` is nearly equal (**`48` vs `43`, `+5`, 3.3%**). HyperRoute trades those extra
  vias for 20% shorter track (`7105 mm` vs `8921 mm`).
- **`pic_programmer` (for items 28 and 16):** `8` of HyperRoute's `9` vias are `th_only`
  (`/CLOCK-RB6` 3, five others 1 each); `fastroute` uses `0` vias (`+24%` track, `65%` on
  `bottom_layer`) and `pcb-routing` `3`. HyperRoute spends `93.2%` of its expansions (`4.95M` of
  `5.31M`) oscillating across 17 negotiation passes (`endgame` 47k, `cleanup` 316k).
- **`video` (111 misses reconciled with `fastroute`'s 1458/1458):** auditing `fastroute`'s copper
  paths against `video`'s `0.2000 mm` minimum track width shows **40 of the 111 (`36%`: 32
  fine-pitch, 5 no-blocker, 3 congestion)** rely on illegal sub-0.20 mm neck-down (`0.15 mm` down
  to `0.10 mm`), and `fastroute` also leaves 1 real clearance violation (`0.147 mm` vs `0.200 mm`).
  The other **71 of 111 (`64%`: 62 fine-pitch, 5 no-blocker, 4 congestion)** use legal `>= 0.20 mm`
  widths throughout. On vias (`707` vs `729`), HyperRoute has `+107` more `signal | mid_route`
  (`462` vs `355`) and `+62` more `plane` (`157` vs `95`), while `fastroute` uses `279` vs `87`
  `signal | escape` vias.
- **`multichannel_mixer-unrouted`:** exact 40-connection agreement with `pcb-routing` (all 40 off
  board; `#76` / decision 30), and `34` vs `16` vias (`signal | mid_route` `16` vs `4`).

## Plan item 37: a pin reference with a quoted id (2026-11-22)

One net of coldfire changed. Default PC record `pc/0005` first includes the change; `pc/0006`
retains it. The original comparison ran on the 2-core cloud VM with KiCad 10.0.8, `main`
`9ecbdb9` against PR #78, through `tools/kicad_roundtrip.py run` and `tools/bench.py`; the
files are in
[bench/sweeps/2026-11-22_item37-quoted-pin](../bench/sweeps/2026-11-22_item37-quoted-pin/README.md).
No time here measures speed.

| coldfire | router's count | KiCad's count | new DRC | expansions |
|---|---|---|---|---|
| default, `main` | 525/542 | 516/534 | 0 | 192,474,031 |
| default, PR #78 | 526/543 | 517/534 | 0 | 192,475,837 (+1,806) |
| `--escape-planner`, `main` (the gate's baseline) | 541/542 | 532/534 | 0 | 287,853,392 |
| `--escape-planner`, PR #78 | 542/543 | 533/534 | 0 | 287,855,248 (+1,856) |

- KiCad writes the net `Net-(BDM_PORT101-P22-Pad26)` as `(pins BDM_PORT101-26 "TA-101"-1)`.
  The reader took the quoted reference and the pin after it for two pins and found neither,
  so the router never saw the connection: its 542 was one short, and its report did not list
  the net. It now reads the reference whole. The default session is `main`'s plus three
  lines, that net and its one wire.
- The saved default sessions at `54edc04` and `e5ae357` match byte for byte on the other seven
  demos, including video. Their expansion counts also match.
  [Paired sessions and SHA-256 hashes](../bench/sweeps/2026-11-22_item37-quoted-pin/closeout/README.md).
- **The benchmark now says when the router's figures miss a connection.** For each hyperroute
  row `tools/kicad_roundtrip.py` records `open_not_reported`: the nets KiCad counts a
  connection open on that the router's report names neither as unrouted nor as the net of a
  pin it could not find (pour nets a run leaves to their pours aside). `tools/bench.py` prints
  them, with the report's `connections_not_attempted` and `pins_not_found`, as a table under
  the results when a row has any. On `main`'s coldfire result the table has one net, the one
  above; in PR #78's full gate it is empty on all eight demos, and the router's open counts equal
  KiCad's on each (video 111, coldfire 17). KiCad cuts the DRC list short at about 500 entries;
  all eight routed demos were below that limit.

## Plan item 9: obstacle-aware heuristic (2026-11-22)

Record `pc/0002` (Lee's PC, AMD Ryzen 9 9950X3D2, 16 cores / 32 threads, Clang 23.1.6
`-O3 -ffp-contract=off`, KiCad 10.0.8, default settings, all 32 threads, pours stripped, PC in use;
commit `624332c`, merged with `main` `fb846e3`, which carries item 27's worker pool and item 34's
allocator with `--large-pages` off). Other routers were not run (plan decision 28).

- **Total expansions across all 8 demos fell 34.45%** (1,499.3 M to 982.7 M), with every board
  lower: **coldfire -34.45%** (293,620,764 to 192,474,031) and **video -36.25%** (1,121,643,719 to
  715,031,871), both beating item 9's 30% bar. Backward heuristic expansions are included in the
  gated total.
- **Completion rose to 2702/2875 (+4 on `interf_u`, 194 to 198/200)** with **0 new KiCad DRC
  violations** on all 8 demos, on both rule-corpus gate boards (`pic_programmer-rules` 125/125,
  -8.6% exp; `complex_hierarchy-rules` 112/112, -19.4% exp), and on `coldfire --escape-planner`
  (532/534 by KiCad, +2 over the 530 floor, 287,853,392 exp, 0 new DRC).
- **3-round interleaved PC A/B against `main` `fb846e3`** (`tools/ab_bench.py`, same compiler,
  PC in use; [bench/sweeps/2026-11-22_item-9-heuristic-ab](../bench/sweeps/2026-11-22_item-9-heuristic-ab/README.md)):
  sum of medians **253.68 s to 202.79 s (1.25x, -50.89 s)**; `video` **1.31x** (186.49 s to
  141.98 s), `coldfire` **1.15x** (55.44 s to 48.18 s), `complex_hierarchy` **1.10x** (0.28 s to
  0.26 s); `interf_u` 0.90x (7.60 s to 8.49 s while routing 4 more connections); the other four
  boards unresolved.

## `norm()` by `sqrt` (#42, a part of plan item 10; 2026-11-21)

Routing unchanged on the demos: record 0015 equals record 0014 in every routed count, via count
and expansion count on all 8 boards, with no new DRC violation, and the sessions of the seven
boards compared directly (not video) are byte-identical to `main`'s before the change. Record
0015 is the change one round of review before it merged (`3e9e13d`). The code as merged
(`ccb96d9`), which adds the contact tolerance in the verifier and `pull_tight`, was run on all 8
demos again with the same counts and expansions
([bench/profiles/2026-11-20_hypot-ab](../bench/profiles/2026-11-20_hypot-ab/README.md),
`demos-as-merged.jsonl`); it has no record, because since 2026-11-21 records are made on Lee's
PC (plan decision 24). Router time on the cloud VM: 882 s and 910 s against 913 s in record
0014, none interleaved: the demos spend little time in the exact checks. The gain is on boards
with wide or high-clearance classes: StickHub-rules-sealed (**synthetic**) 1.38x on that VM by
the medians of three interleaved pairs ([PERFORMANCE.md](PERFORMANCE.md)); **on the PC it is
still to be measured.** No other router had moved since record 0014, so only hyperroute was run.

## Plan item 23: fallbacks known to fail skipped, KRT re-run (2026-11-20)

Record 0014. Routing unchanged: every session is byte-identical to `main` (`13a9977`) routing
the same DSNs, so every routed count, via and violation is record 0013's (2698/2875, 0 new
DRC). Expansions fall where a connection's fallback search could only fail as the search
before it did: video 4.84% (1,178,726,653 to 1,121,643,719), StickHub 3.31%, interf_u 0.09%,
coldfire 0.01%; the other four are unchanged. Router time 913 s for the 8 demos, not
interleaved with `main`, so read the change in expansions. What is repeated and what fails, per
board, is in [PERFORMANCE.md](PERFORMANCE.md), "Repeated and failed searches".

Other routers: only KiCad Routing Tools had moved since record 0013 (v0.24.1-68 to v0.24.1-83,
found with `git ls-remote`), so only it was rebuilt and run again; record 0013 stands for the
other four. KRT routed coldfire 534/534 in 586 s with 842 new violations and the six smaller
boards as before. On video its route step was killed by signal 9 after 1022 s and it shipped
its board from before routing (114/1458); memory was not watched, so the cause is not
established.

## pcb-routing added, all routers re-run (2026-11-19)

[pcb-routing](https://github.com/9thAxis/pcb-routing) joins the routers this benchmark tracks:
a grid router with negotiated congestion, the closest in kind to this one. Because KiCad
Routing Tools had moved since record 0006, every router was fetched and built at its latest
version and the whole comparison was run again (history record 0013). Same VM, KiCad 10.0.8,
all cores, 1200 s cap per board, pours stripped, each other router at its defaults; one router
at a time with nothing else running. hyperroute is main `cc3b951`.

| router | version | routed (KiCad) | boards with no new DRC | new DRC violations | time (s) |
|---|---|---|---|---|---|
| hyperroute | main `cc3b951` | 2698/2875 (93.8%) | 8/8 | 0 | 991 |
| fastroute | tip v0.1.14-1-g368a815 | 2818/2875 (98.0%) | 4/8 | 570+ | 2630 |
| AutoRoute | tip `e4b3e4a` | 2459/2875 (85.5%) | 1/8 | 947+ | 622 |
| KiCad Routing Tools | tip v0.24.1-68-g0813f3ac | 1376/2875 (47.9%): video stopped by the cap | 0/8 | 3157+ | 1284 (7 boards) |
| Freerouting | 2.5.0 | 878/2875 (30.5%): coldfire and video stopped by the cap | 4/8 | 203 | 306 (6 boards) |
| pcb-routing | tip v0.1.0-74-g21650e7 | 842/2875 (29.3%): no result on coldfire and video | 6/8 (every board it finished) | 0 | 697 (6 boards) |

"+" as below: kicad-cli lists at most 199 violations of one type. A board without a result
counts as nothing routed. Per-board tables are in [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md).

pcb-routing, board by board (it ran through its own KiCad bridge, `tools/kicad_route.py`, with
that bridge's defaults):

| board | pcb-routing | time (s) | hyperroute | time (s) |
|---|---|---|---|---|
| ecc83-pp | 20/20 | 0.7 | 20/20 | 0.0 |
| complex_hierarchy | 112/112 | 5.5 | 112/112 | 1.3 |
| pic_programmer | 125/125 | 12.2 | 125/125 | 4.4 |
| multichannel | 160/200 | 123.2 | 160/200 | 2.6 |
| StickHub | 225/226 | 493.3 | 224/226 | 8.2 |
| interf_u | 200/200 | 62.5 | 194/200 | 26.3 |
| coldfire | no result: not finished in 1200 s | | 516/534 | 254.2 |
| video | no result: refused, 54.8M grid states against its default limit of 40M | | 1347/1458 | 694.3 |

What it shows:

- **pcb-routing is the only other router with no new DRC violation on every board it
  finished.** On those six boards it routes 842 connections against our 835.
- **It routes interf_u completely and cleanly (200/200)**, where we stop at 194, and one more
  connection on StickHub. Those seven connections are a real routing gap, the same one plan
  item 14 addresses.
- **It ran on one core.** Its nets are laid one after another within an attempt, and the
  bridge's default is one attempt; threads only run extra attempts side by side. We ran on
  both cores of the VM. Read its times as single-core times.
- **It is slower on every board it finished**, by 2x to 60x (StickHub 493 s against 8 s), and
  it produced nothing on the two large boards within the cap and its default limits. Its
  README reports seconds per board on another board set; that was not reproduced here and
  these boards were not run with its faster `--coarse-first` option, because every router
  runs at its defaults.
- **KiCad Routing Tools now completes coldfire (534/534)** and all of interf_u, with many
  violations from its own fab-floor rules as before. Its drop to 1018 in record 0006 was the
  shared machine: alone, it scores 1376, and loses video to the cap.
- fastroute, AutoRoute and Freerouting are at the versions of record 0006 and score the same
  totals (Freerouting 878 against 876).
- hyperroute's routing is that of record 0012, and so is its work: the A* expansion count is
  the same on every board (video 1,178,726,653, coldfire 293,643,806, interf_u 64,367,582), as
  are the vias and the track length. Its 991 s against 887 s there is therefore the machine,
  three hours apart, not the router: every board that takes more than a second is 1% to 24%
  slower for identical work.

### pcb-routing with its faster options, on the two boards it did not finish (2026-11-19)

Outside the comparison, which runs every router at its defaults, and not in the history: the
same build (`21650e7`), the same VM and cap, with `--coarse-first` (a first pass on a grid twice
as coarse) and `--max-states 60000000` (video's grid has 54.8M states; the default limit is 40M).

| board | pcb-routing, these options | time (s) | new DRC | vias | hyperroute (record 0013) | time (s) | vias |
|---|---|---|---|---|---|---|---|
| coldfire | 527/534 | 496.6 | 0 | 146 | 516/534 | 254.2 | 276 |
| video | no result: not finished in 1200 s | | | | 1347/1458 | 694.3 | |

- **On coldfire it then routes 11 more connections than we do, with no new DRC violation**, in
  about twice our time. KiCad Routing Tools reaches 534/534 there with violations and fastroute
  524/534 with violations; this is the first clean result above ours on that board.
- It uses about half our vias there (146 against 276) and 29% more track (8921 mm against
  6900 mm).
- **On video it still gives nothing in 1200 s.** With the limit raised it accepts the board;
  how long it would need was not measured.
- One run each; not repeated. With these options added to the six boards it finished at its
  defaults, nothing was run.

## Plan item 6: incremental routing (2026-11-19)

The demos are routed from boards stripped of tracks, so nothing changes there (record 0011 is
byte-identical to 0010). The re-route after moving one part, with `tools/incremental_check.py`
on the 2-core VM, from boards this version routed in full:

| board | part moved | re-route | expansions | new connections | unrouted (full route / moved / re-routed) | new DRC |
|---|---|---|---|---|---|---|
| coldfire | C105, 1.5 mm | 0.78 s | 1,760 | 3 | 18 / 20 / 18 | 0 |
| coldfire | C110, 4 mm | 0.56 s | 120,155 | 3 | 18 / 21 / 18 | 0 |
| coldfire | U202 (16 pins), 3 mm | 2.9 s | 1,602,902 | 19 | 18 / 36 / 17 | 0 |
| coldfire | Q101, 2.8 mm | 1.2 s | 116,200 | 4 | 18 / 22 / 18 | 0 |
| pic_programmer | Q1, 3 mm | 0.24 s | 24,028 | 4 | 0 / 4 / 0 | 0 |

The coldfire rows other than C105 started from main's routed board (the same routing: record
0010 equals 0011). Before item 6 the C105 re-route took 380 s, every connection routed again
around the existing copper, and left more unrouted than the full route.

## Plan item 22: the profile measured again (2026-11-19)

No routing change and no record. At `f8c6c7b` the 8 demos expand exactly what record 0012 holds
(1,556,678,112, equal phase by phase) and route the same 2,698 of 2,875; router time was 956 s
against 0012's 887 s for the same routing, which is the VM's drift. With the custom rules passed,
StickHub-rules routes 206/226 in 247 s and interf_u-rules 178/200 in 76 s, both with 0 new DRC
and with item 3's expansions (the table under "Rule fidelity: the custom-rules corpus" below is from before plan item 1).
Seconds per phase and the cost per expansion are in [PERFORMANCE.md](PERFORMANCE.md).

## Plan item 8: A* layout and open list (2026-11-19)

Routing unchanged: record 0012 is byte-identical to 0010 in every session, with equal expansions.
Router time for all 8 demos 887 s against 1468 s (two threads; not interleaved, so allow about
10% drift). Single-threaded, interleaved against `main`: interf_u 30.2 s to 23.1 s (1.31x); video's
deterministic slice (one pass, no repair or clean-up) 622 s to 497 s (1.25x). The plan's 1.8x was
not reached; [PLAN.md](PLAN.md) item 8 says why and what was tried.

## Plan item 3: the profile baseline (2026-11-18)

Routing unchanged (record 0009 matches 0008 in every count; 1282 s against 1355 s in total). The
record is the first with the phase and stage tables. What they say, with the most expensive
searches and the rules boards, is in [PERFORMANCE.md](PERFORMANCE.md).

## Plan item 1: dense negotiation (2026-11-18)

A penalised whole-board search that lands inside a wider net's clearance is re-run with those
cells barred, and incomplete nets get the penalised passes again after clean-up (see
[ARCHITECTURE.md](ARCHITECTURE.md)). KiCad's count, KiCad 10.0.8, the 2-core VM, alone on it,
default settings; main's figures are record 0007's "off" runs.

| board | main `ad2ffbd` | item 1 | vias | router time (s) |
|---|---|---|---|---|
| interf_u | 193/200 | 194/200 (/PROG-) | 59 → 67 | 29.6 → 38.2 |
| coldfire | 514/534 | 516/534 | 273 → 276 | 299.9 → 349.8 |
| video | 1343/1458 | 1347/1458 | 705 → 711 | 913.4 → 946.6 |
| the other five | unchanged | unchanged | unchanged | unchanged |
| total | 2691/2875 (93.6%) | 2698/2875 (93.8%), 0 new DRC on all 8 | | 1267 → 1355 |

interf_u takes 14.6% more A* expansions and 29% more time. Not profiled: the likely rest is
the conflict counting around each barred re-search, which expansions do not measure (item 3's
profile will say). The other routers' latest
versions are unchanged since record 0006, which stands as the comparison.

## Escape planner (`--escape-planner`, opt-in)

**PC record 0008 (item 29, 2026-11-23).** At `9557422` the planner routed 2737/2835 demo connections against 2703/2835 by default, with zero new DRC violations. Vias rose from 1192 to 1648 (+38.3%). On KRT it routed 2901/4688 against 2916/4688. OrangeCrab exceeded its DRC ceiling (4 versus 0), as did ulx3s (26 versus 20). The 29 boards reproduced their planner sessions at one and 32 threads in three rounds. [pc/0008](../bench/history/pc/0008_2026-11-23_item-29-escape-planner_9557422.json) · [29-board PC evidence](../bench/sweeps/2026-11-23_item29-pc/README.md).

**Historical figures (plan item 29, 2026-11-22, `main` `a29d38c`, after items 9 and 10).** KiCad's
count and DRC (KiCad 10.0.8). Counted on a 2-core cloud machine, which changes none of these
columns. The later PC run at `54edc04` measured wall time on all eight demos; on video the
median rose from 153.89 to 286.16 s, and on coldfire from 51.48 to 62.60 s.
[Historical PC archive and run commands](../bench/sweeps/2026-11-22_item29-planner-retest/PC_RECORD.md).
Raw results and the phase split:
[bench/sweeps/2026-11-22_item29-planner-retest](../bench/sweeps/2026-11-22_item29-planner-retest/README.md).

| board | off | `--escape-planner` | escapes used | vias | track (mm) | A* expansions |
|---|---|---|---|---|---|---|
| coldfire | 516/534, 0 new DRC | 532/534, 0 new DRC | 156 of 175 planned (183 fine-pitch pins) | 297 → 416 | 7101.7 → 8350.6 | 192,474,031 → 287,853,392 (1.50x) |
| video | 1347/1458, 0 new DRC | 1365/1458, 0 new DRC | 456 of 572 planned (695 fine-pitch pins) | 707 → 1044 | 27336.7 → 30812.3 | 715,031,871 → 1,433,824,185 (2.01x) |
| StickHub | 224/226 | 224/226 (0 of 46 fine-pitch pins given an escape) | 0 | unchanged | unchanged | unchanged |
| the other five | unchanged | sessions identical | 0 | unchanged | unchanged | unchanged |
| all 8 | 2702/2875, 0 new DRC | 2736/2875, 0 new DRC | | 1192 → 1648 (+38.3%) | 44432.9 → 49157.4 | 982,727,155 → 1,796,898,830 (1.83x) |

+16 on coldfire and +18 on video with no new violation on any board, for 38% more vias and 1.8x
the search work. On coldfire the planner used to cut the work (0.81x the default's expansions
before item 9); since item 9 it costs 1.50x. This is not a benchmark record: the record is made
on the PC. The later scored run at `9557422` is `pc/0008`.

**Record 0007's figures (2026-11-18, before items 1, 6, 8, 9 and 10), kept for comparison.**
KiCad's count and DRC on the routed boards (KiCad 10.0.8, 2-core VM). Only coldfire and video
have parts it plans; on the other demos the output is unchanged.

| board | off | `--escape-planner` | escapes used | vias | router time (s), alone on the VM |
|---|---|---|---|---|---|
| coldfire | 514/534, 0 new DRC | 529/534, 0 new DRC | 154 of 175 planned (183 fine-pitch pins) | 273 → 406 | 299.9 → 207.5 |
| video | 1343/1458, 0 new DRC | 1362/1458, 0 new DRC | 448 of 572 planned (695 fine-pitch pins) | 705 → 1005 | 913.4 → 1871.6 |
| StickHub | 224/226 | 224/226 (the QFN gets too few escapes: planner skips it) | 0 | unchanged | unchanged |

On video the escapes cost 2.0x the time for 19 more connections; on coldfire they take a
third off the time and route 15 more. All 8 demos: 2725/2875 with the planner, 2691 without,
0 new DRC either way (record 0007 in [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md)).
Both, and the extra vias, are why it is opt-in.

Review fixes on #10 moved these numbers (first run: coldfire 520, video 1361 in 2186 s). A wide
net's stub may now neck down to the default width only inside the pad's neck-down zone
(`--neckdown-um`); a stub's grid cells are terminals only where they lie on its copper; an escape
is kept when any path of its net runs through it, not only one that ends on it; same-net escape
vias may not overlap; and pull-tight runs while the escapes are still fixed copper, keeping
contact with them. Every complete net is now one piece of copper by construction, and the
tests check it with a connectivity check of their own.

Early variants measured on coldfire, by the router's count (523/542 off): escapes on every
other pin, inward only, 520 (worse than off); alternating
outward and inward, placed greedily row by row, 530 with 20 pins left without an escape;
choosing the most constrained pins first and allowing dog-legs, 530 with 7 left.

## Rule fidelity: the custom-rules corpus

`tools/rule_corpus.py` makes copies of demo boards whose projects add what the DSN can't carry:
a POWER class (0.8 mm) with a custom `track_width` minimum at that width, and an HV class (up to
two two-pad nets) with a custom 1.5 mm clearance to every other class. The boards are synthetic.
The HV nets are chosen by *room*, which is a pitch (the centre-to-centre distance from the net's
pads to any other net's pad, at least 1 mm): it keeps the class off a fine-pitch row and is not a
clearance check. Each variant's manifest note also gives the net's *copper gap*, the distance
between its pads' copper and any other net's pad copper on a shared layer, measured on KiCad's
pad shapes; that is the figure a clearance is held against. KiCad's DRC then fails any
copper that breaks either rule, and `kicad_roundtrip.py` also fails a net routed without a track
at its class width (KiCad's DRC doesn't check class widths). pic_programmer and
complex_hierarchy variants run in the regression gate.

| board | with the rules passed to the router | rules not passed (control) |
|---|---|---|
| pic_programmer-rules | 125/125, 0 new DRC | 15 HV clearance violations |
| complex_hierarchy-rules | 112/112, 0 new DRC | 80 track width, 4 HV clearance violations |
| interf_u-rules | 178/200, 0 new DRC (75 s) | not run |
| StickHub-rules | 197/226, 0 new DRC (193 s; kept out of CI) | not run |
| StickHub-rules-sealed | 206/226, 0 new DRC (248 s; kept out of CI) | not run |

The last three rows are the `rule-corpus` series of [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md),
run on 2026-11-19 with the router of `f8c6c7b`.

**Where the HV class lands (plan item 25).** The generator used to take the first two two-pad
nets by name. On StickHub those are /LED1 and /LED2, on two 0.5 mm pins of the QFN U1, and a
1.5 mm clearance seals such a pin in. It now measures each two-pad net's *room*, the smallest
centre-to-centre distance from one of its pads to a pad of any other net, and takes the first
two by name with at least 1 mm of it (one net if only one has it, the single roomiest if none
has). pic_programmer-rules, complex_hierarchy-rules and interf_u-rules come out as before, byte
for byte for the two in the gate, so no baseline moved. On StickHub one net has the room
(Net-(J1-Pin_1), 1.7 mm). `--sealed` writes the old choice as StickHub-rules-sealed: a
deliberately hard case, which reproduces the earlier StickHub-rules run exactly (16,362,627
expansions).

**What that showed.** Moving the class off the fine-pitch pins did not make the board fast or
complete: 193 s against 248 s, and 197 connections against 206. So the sealed pins were not
the main cost. This table's earlier figures (interf_u-rules 179, StickHub-rules 205 in
311 s) were measured with an earlier router and are replaced by this run.

The corpus found two real fidelity bugs, both fixed before the numbers above: KiCad writes a net
in two classes under a composite class (`POWER,power`), and its rule conditions compare names
ignoring case, so `A.NetClass == 'POWER'` holds for class `power`. Floors now match the same way.

## PR #7, completed: the other routers re-run (2026-11-17)

Superseded as the latest comparison by record 0013 above.

PR #7's routing (reproduced exactly: 2691/2875, 0 new DRC) against every other router at its
latest version the same evening. Full tables in [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md).

| router | routed (KiCad) | boards with no new DRC |
|---|---|---|
| hyperroute | 2691/2875 (93.6%) | 8/8 |
| fastroute (tip `368a815`) | 2818/2875 (98.0%): now completes video, 1458/1458 | 4/8 (570+ new violations) |
| AutoRoute (tip `e4b3e4a`) | 2459/2875 (85.5%) | 1/8 |
| Freerouting 2.5.0 | 876/2875 (timed out on coldfire and video; interf_u 200/200, clean) | 4/8 |
| KiCad Routing Tools (tip `0c93c129`) | 1018/2875 (1488 last time, the difference mostly video) | 0/8 |

The other routers shared the 2-core VM with other work for this run, so their times are high,
and KiCad Routing Tools' drop is provisional until it is re-run alone.

## PR #7: failure diagnostics, routed margin, rip-up repair (2026-11-17)

Same machine and settings as the comparison below, hyperroute only (the other routers were not
re-run). KiCad's count, 0 new DRC violations on all 8 boards:

| board | baseline `f1b6c1a` | PR #7 `4130942` | time (s) |
|---|---|---|---|
| interf_u | 188/200 | 193/200 | 20.4 → 27.9 |
| StickHub | 215/226 | 224/226 | 6.7 → 8.2 |
| coldfire | 511/534 | 514/534 | 142.8 → 281.4 |
| video | 1351/1458 | 1343/1458 | 1024.9 → 852.1 |
| total | 2682/2875 (93.3%) | 2691/2875 (93.6%) | 1202.8 → 1178.3 |

- **StickHub is now routed cleanly to 224/226.** Freerouting (217) and fastroute (225) leave
  over 100 `track_width` violations there.
- **interf_u still misses 7** where Freerouting and fastroute route all 200 cleanly.
  `--explain-unrouted` shows each needs 2 to 7 nets moved around the PGA (U9) or the bus
  connector at once.
- **coldfire got 2x slower** for 3 more connections: repair runs to its work budget there.
  Item 4 of the plan (endgame and repair in parallel) is the fix.
- **video routes 8 fewer** (1343, 170 s faster). Repair gains nothing there within its budget;
  the loss comes from negotiation settling differently with the smaller routed margin.

## Comparison with other autorouters: 2026-11-17, KiCad 10.0.8, 2-core x86-64 VM

The baseline for tracking progress against the field: hyperroute at main (`f1b6c1a`, the
same router code as PR #3) and four other autorouters, each at its latest version that day.
Every router got all cores and a 1200 s wall-clock cap per board; hyperroute ran without
its own time limit. Pours stripped. Scoring as in [OTHER_ROUTERS.md](OTHER_ROUTERS.md):
routed connections counted by KiCad, new DRC violations against the project's own rules.

| router | version | routed (KiCad) | boards with no DRC violation | new DRC violations | time (s) |
|---|---|---|---|---|---|
| hyperroute | main `f1b6c1a` | 2682/2875 (93.3%) | 8/8 | 0 | 1203 |
| fastroute | tip v0.1.14-1-g368a815 | 2818/2875 (98.0%) | 4/8 | 570+ | 2439 |
| AutoRoute | tip `e4b3e4a` | 2459/2875 (85.5%) | 1/8 | 941+ | 586 |
| Freerouting | 2.5.0 | 874/2875 (30.4%): coldfire and video timed out | 4/8 | 178 | 274 (6 boards) |
| KiCad Routing Tools | tip v0.24.1-9-g0c93c129 | 1488/2875 (51.8%) | 0/8 | 3345+ | 2297 |

"+": kicad-cli lists at most 199 violations of one type, so these are lower bounds. The
per-board numbers are in [BENCHMARK_HISTORY.md](BENCHMARK_HISTORY.md).

What it shows:

- **hyperroute is the only router with zero new DRC violations on every board.**
- **Speed is mixed.** On coldfire it finishes in 143 s, against 289 s for AutoRoute and the
  full 1190 s for fastroute; Freerouting doesn't finish in 1200 s. AutoRoute is the fastest on
  most of the small boards, at the cost of DRC errors and lower completion, and fastroute is
  faster on pic_programmer (0.5 s against 4.0 s). On video, hyperroute takes 1025 s,
  fastroute 961 s and AutoRoute 262 s.
- **It routes less of some boards.** On interf_u, Freerouting and fastroute both reach
  200/200 with no new violations, against our 188: a real routing gap. fastroute also
  completes video (1458/1458, against our 1351) and StickHub (225/226, against 215), but with
  `track_width` violations on both. These are the targets for the next versions: connections
  we leave unrouted where another router finds a legal route.
- **Most of the other routers' violations come from their rules, not from collisions.**
  Freerouting and fastroute neck tracks down at pins below the project's minimum track
  width (`track_width`), which KiCad doesn't write into the DSN; fastroute has
  `--router.min_trace_width_um` for that. KRT routes at its own 0.1 mm fab floor and rewrites
  the net classes. AutoRoute's are mostly real shorts and crossings (`shorting_items`,
  `tracks_crossing`), and StickHub and multichannel trip it badly (103/226, 86/200).
- multichannel: Freerouting's 200/200 appears to include the 40 connections to parts placed
  outside the board outline, which hyperroute leaves alone. KiCad flags 16
  `copper_edge_clearance` and 56 `track_width` violations on that board.

Not run: route-rnd (its Ubuntu build can't read KiCad 10 boards), OrthoRoute (needs the KiCad
GUI and its own exporter), and the cloud and commercial routers. See
[OTHER_ROUTERS.md](OTHER_ROUTERS.md).

## PR #3 (d65b6eb): 2026-11-17, KiCad 10.0.8, 2-core x86-64 VM, all threads

Adds coarse corridors, clash-free no-sharing reroutes, exact checks for wider classes, and
stopping negotiation after 6 passes without progress. Times are the router only, with a 600 s
limit.

| board | layers | routed | nets complete | time (s) | new DRC violations | unconnected after | v0.1 routed |
|---|---|---|---|---|---|---|---|
| ecc83-pp | 2 | 20/20 | 9/9 | 0.04 | 0 | 0 | 20 |
| complex_hierarchy | 2 | 112/112 | 50/50 | 1.13 | 0 | 0 | 112 |
| pic_programmer | 2 | 125/125 | 34/34 | 3.96 | 0 | 0 | 125 |
| multichannel_mixer-unrouted | 2 | 160/200 | 59/79 | 3.01 | 0 | 40 ¹ | 160 |
| StickHub | 2 | 222/233 | 38/45 | 6.74 | 0 | 11 | 211 |
| interf_u | 2 | 188/200 | 98/110 | 19.86 | 0 | 12 | 183 |
| kit-dev-coldfire-xilinx_5213 | 4 | 520/542 | 187/208 | 139.07 | 0 | 23 ² | 468 |
| video | 4 | 1340/1471 | 279/371 | 604.95 ³ | 0 | 131 | 423 |

¹ All 40 are parts placed outside the board outline.
² All but two of the misses are on one LQFP-100 (U102, 0.5 mm pitch): escape routing is next
on the roadmap.
³ Hit the 600 s limit. Against v0.1, video routes three times as many connections. Its
unconnected count went from 499 to 131.

## PR #2 (aa521e6): 2026-11-17, KiCad 10.0.8, 2-core x86-64 VM

Faster A*, batched threads, the safer endgame, clean-up and pull-tight. Two runs: all
threads (2 here) and `--threads 1`. Times are the router only, with a 600 s limit.

| board | layers | routed (2 threads) | time (s) | routed (1 thread) | time (s) | new DRC violations | v0.1 routed |
|---|---|---|---|---|---|---|---|
| ecc83-pp | 2 | 20/20 | 0.03 | 20/20 | 0.04 | 0 | 20 |
| complex_hierarchy | 2 | 112/112 | 1.31 | 112/112 | 1.30 | 0 | 112 |
| pic_programmer | 2 | 125/125 | 2.89 | 125/125 | 2.95 | 0 | 125 |
| multichannel_mixer-unrouted | 2 | 160/200 | 2.52 | 160/200 | 2.69 | 0 | 160 |
| StickHub | 2 | 216/233 | 10.56 | 216/233 | 10.75 | 0 | 211 |
| interf_u | 2 | 179/200 | 38.12 | 179/200 | 38.71 | 0 | 183 |
| kit-dev-coldfire-xilinx_5213 | 4 | 507/542 | 456.88 | 504/542 | 460.95 | 0 | 468 |
| video | 4 | 1023/1471 | 601.37 ¹ | 1026/1471 | 601.57 ¹ | 0 | 423 |

¹ Hit the 600 s limit. With a time limit the results can differ between thread counts,
because the limit cuts the run at a different point; without one they are identical.

The big gains are on the 4-layer boards: video more than doubles, mostly because the endgame
no longer deletes big nets that clash. Two threads barely help on these boards. Most of the
time goes into a few very large searches and the sequential endgame, not into batches that
could run side by side. Profiling video showed that about 88% of the time is spent in A*,
nearly all of it in a few dozen searches that flood large windows to get round dense
obstacles. Coarse-grid corridors (#3) target exactly that.

## v0.1 (main, 51b8ab0): 2026-11-16, KiCad 10.0.8, 2-core x86-64 VM, single thread

Includes the 10 µm clearance safety margin (see ARCHITECTURE.md).

| board | layers | routed | nets complete | time (s) | KiCad DRC new violations | unconnected after |
|---|---|---|---|---|---|---|
| ecc83-pp | 2 | 20/20 | 9/9 | 0.03 | 0 | 0 |
| complex_hierarchy | 2 | 112/112 | 50/50 | 1.72 | 0 | 0 |
| pic_programmer | 2 | 125/125 | 34/34 | 2.69 | 0 | 0 |
| multichannel_mixer-unrouted | 2 | 160/200 | 59/79 | 2.64 | 0 | 40 ¹ |
| StickHub | 2 | 211/233 | 37/45 | 10.46 | 0 | 22 |
| interf_u | 2 | 183/200 | 108/110 | 36.46 | 0 | 17 |
| kit-dev-coldfire-xilinx_5213 | 4 | 468/542 | 185/208 | 436.80 | 0 | 74 ² |
| video | 4 | 423/1471 | 187/371 | 604.40 ³ | 0 | 499 |

¹ All 40 involve parts placed outside the board outline in that demo; nothing else is unrouted.
² Most misses are fine-pitch pads on the 0.4 mm `+3.3V` class, which can't reach them
without neck-down (added after v0.1). The margin cost coldfire 18 connections against the
run without it (486/542), in exchange for no sub-micron DRC misses.
³ Hit the 600 s limit. Large 4-layer boards are speed-bound in v0.1: about 1 M A* expansions/s
on one thread.

**Correctness:** every routed connection on every board passed KiCad's DRC. The router's own
exact verifier did not need to remove any net.

**Not yet compared:** Freerouting and OrthoRoute on the same boards, with the same scoring
(roadmap). Times above are the router only, excluding KiCad export, import and DRC.
