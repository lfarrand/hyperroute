# Wave 13 routing checks on ub-5

**Linux `ub-5` functional/screen verification only — no StudyPC speed claim.**

Base `2829a362f608ff4308aba81e9cd347aa33ee9af8`, AMD Ryzen 9 7940HS,
Linux 7.0.0-56-generic, GCC 14.3.0 Release, KiCad 10.0.9. Routes overlapped
on a shared host. [Results](results.json) include input hashes, project rules,
requested threads, actual workers, expansions and session SHA-256 hashes.

## Memory boundary on 30 December 2026

At 21:02:34 UTC, `systemd-oomd` killed the agent scope with SIGKILL. The journal
reported 83.97% memory pressure on the user service, above 50.00% for more than
20 seconds with reclaim activity. The host had 27,990,820 KiB of RAM and
8,388,604 KiB of swap. The journal's **15.7G peak** covers the whole agent scope,
including three concurrent default routes. None left a session, final report or
per-route peak RSS. The last watchdog entries in `interruption.attempts` show
progress only.

| Interrupted board | Threads | Last stage | Last watchdog total (s) |
| --- | ---: | --- | ---: |
| video-4x | 1 | Second chance | 3054.5 |
| video-8x | 1 | Negotiation pass 16 | 2458.6 |
| jetson-agx-thor-baseboard | 16 | Cleanup second chance | 1804.9 |

## Item 81 · Partial RND check

Only `video` completed both modes at 1 and 4 threads. All four sessions were
byte-identical. KiCad confirmed 1,434 of 1,458 connections, 927 vias, 33,488.6 mm
of track and zero new errors in both modes. The 1-thread default also appears
in items 82 and 298. Peak RSS is the maximum across the two thread counts.

| Mode | Expansions at each thread count | Peak RSS (MiB) |
| --- | ---: | ---: |
| Default | 1,003,230,893 | 3,827.703 |
| `--rnd-decompose` | 1,057,598,784 | 3,755.824 |

RND reported zero regions and zero portals. The tiled baselines had 183 errors
on 4× and 215 on 8×. Neither tile produced a completed route. The three-round
16-thread comparison never ran, so there is no median or tiled quality verdict.

## Item 82 · Track B conflict repair

On all eight demos and 21 KRT boards, KiCad counted **6,729 → 6,731 of 7,523**
connections with `--conflict-repair`. `StickHub` went from 222 to 223 of 226
and `fb_t2q_human` from 118 to 119 of 139. The other 27 board totals held.
Both modes added zero DRC errors on every board. Within each mode, 1 and 16
threads produced identical session hashes and expansion counts on all 29 boards.

The 1-thread repair runs used GDB breakpoints on `solve_conflict_zone` and
`CdclSolver::solve` with `conflict_repair_pass` on the stack. They counted
62 zone solves and 252 CDCL calls, including core minimization. The router
reported 60 cores and two commits. Repair RSS excludes the debugger runs.

## Item 298 · Linux perf screen

All four `perf stat` attempts failed with `perf_event_paranoid=4`.
[Raw output](perf_screen.txt) includes the event list, permission errors and
GNU `time -v` fallback for the item 82 default runs. The two `video` runs
exited 2 with opens remaining. Both ColdFire runs exited 0.

| Board | Threads | RSS (KiB) | Minor faults | Major faults | Voluntary switches | Involuntary switches |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| video | 1 | 1,511,960 | 386,685 | 1 | 46 | 5,133 |
| video | 16 | 5,740,836 | 1,488,777 | 0 | 3,324 | 124,644 |
| kit-dev-coldfire-xilinx_5213 | 1 | 753,484 | 189,947 | 0 | 50 | 4,807 |
| kit-dev-coldfire-xilinx_5213 | 16 | 2,491,748 | 624,579 | 0 | 1,800 | 7,103 |

These counters cannot identify cache or translation stalls. The AMD uProf
IBS profile and any speed comparison still require an exclusive StudyPC run.

## Item 232 · Hydration and baseline checks only

All six large boards were hydrated, exported to DSN and checked before routing.
KiCad counted 14,444 opens and 34 existing errors in total.
**Zero uncapped routes completed.** Only Jetson started. Its DSN log also warned
that layer-specific custom rules could not reach the router. The other five
routes never started. There are no routed DRC or completion figures for this set.

| Board | Baseline opens | Baseline errors |
| --- | ---: | ---: |
| jetson-agx-thor-baseboard | 3,462 | 0 |
| k410t-devboard | 3,231 | 8 |
| lpddr4-test-board | 1,331 | 24 |
| polarfire-som | 1,667 | 2 |
| data-center-rdimm-ddr4-tester | 2,209 | 0 |
| data-center-rdimm-ddr5-tester | 2,544 | 0 |

## How the checks were made

- Use `tools/tiled_video.py` for the two synthetic boards and `tools/corpus.py`
  for the large-board copies. The PolarFire export copy uses the 150 µm drill
  minimum in all nine classes. The project hash covers the copy used for export.
- Prepare stripped boards with `tools/kicad_roundtrip.py`. Run
  `hyperroute --input ../BOARD.dsn --output route.ses --report report.json`
  with the recorded rules, `--threads N` and the mode flag where applicable.
- Import the saved sessions at 1 thread for item 81 and 16 threads for item 82.
  Use KiCad connection counts and copper statistics, then compare error signatures
  and multiplicities against the stripped board. Each matching session hash
  covers the other thread count. A separate 1-thread default `ecc83-pp` run
  under `strace -f -qq -e trace=network` recorded zero network calls and the same hash.
- Verify the saved record offline from the repository root with
  `pytest tests/python/test_ub5_items_81_82_298_232_record.py`.
