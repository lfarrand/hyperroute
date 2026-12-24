# Item 41, C10. Local pad access on the eight demos

KiCad 10.0.9 counted 2,807 of 2,835 connections with `--c10-pad-recovery` on 21 December 2026.
The option closed 2 of the 30 open connections. It kept all previous pad pairs.
No board had a new DRC violation, a class width error or an exact verifier violation.

**Note, 23 December 2026.** On `main` at `55e4318`, the option also tries local vias and connects 2,812 of 2,835.
The 24 open connections on video are now 19. The list of the 30 default gaps is the same, but 11 local cores or reasons changed.
The [new record](../2026-12-23_item41-via-access/README.md) gives the figures. The figures below stay as measured on 21 December.

The option is off by default. Item 41 stays in progress. Step C11 waits for C10.
Decision 33 reserves a change of target for Lee.

## Results

| Demo | Default | C10 | Closed | Open | Lost pad pairs | New DRC |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `ecc83-pp` | 20/20 | 20/20 | 0 | 0 | 0 | 0 |
| `interf_u` | 198/200 | 198/200 | 0 | 2 | 0 | 0 |
| `pic_programmer` | 125/125 | 125/125 | 0 | 0 | 0 | 0 |
| `StickHub` | 222/226 | 224/226 | 2 | 2 | 0 | 0 |
| `multichannel_mixer-unrouted` | 160/160 | 160/160 | 0 | 0 | 0 | 0 |
| `complex_hierarchy` | 112/112 | 112/112 | 0 | 0 | 0 | 0 |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | 534/534 | 0 | 0 | 0 | 0 |
| `video` | 1434/1458 | 1434/1458 | 0 | 24 | 0 | 0 |

## StickHub

The first trial at `549c06e6` added offsets only at the terminals. All eight session hashes matched the default hashes.
The second trial also moved the complete diagonal between two rows of rotated pads.
This trial connected C13-1 and U1-28 to the other six pads on `+1V8`.
All 4,693 previous pad pairs on StickHub stayed together.

The new copper consists of five 150 µm segments on `B.Cu`.
Three segments connect C13-1 to C4-1. The middle segment runs from (147.2982, 103.8018) to (148.7982, 105.3018) mm in KiCad coordinates.
Each end has an offset of 320 µm on each axis from its pad center.
Two segments connect U1-28 to C13-1. The router added no vias.

## Pad list

The [results](results.json) give the pad groups, session hashes and the scope of each explanation.
The [C10 list](../2026-12-17_c10-final-access/demo_pads.csv) gives the original pad names.
The [item 130 check](../2026-12-20_item130-29boards/README.md) gives the default session hashes.

The default router found 25 minimal UNSAT cores in local windows. It gave a reason for five cases without a core.
Of the 28 remaining cases, 24 have a local core and four have a reason without a core.
Each core applies only to its window and candidate set. None proves that the board has no legal route.

| Board | Net | Pad | Default core or reason | C10 |
| --- | --- | --- | --- | --- |
| StickHub | `/U7D-` | U1-37 | `+3.3V, /U7D-` | open |
| StickHub | `/U3D-` | U1-13 | `GND, /U3D-` | open |
| StickHub | `+1V8` | C13-1 | `+3.3V, +1V8` | closed |
| StickHub | `+1V8` | U1-28 | `sat_solution_not_committed` | closed |
| interf_u | `/PC-A5` | BUS1-57 | `/PC-A3, /PC-A5` | open |
| interf_u | `/DONE` | U9-L11 | `/DONE, /LED1` | open |
| video | `/IRQ_SRL` | U24-134 | `/buspci.sch/P_INTA#, /IRQ_SRL` | open |
| video | `/buspci.sch/EA9` | U11-113 | `/buspci.sch/EA9, /X_IRQ` | open |
| video | `/DQ1` | U24-22 | `+5V, /DQ1` | open |
| video | `/DQ1` | U10-93 | `/DQ1, /DQ2` | open |
| video | `/DQ5` | U10-97 | `/DQ1, /DQ2` | open |
| video | `/DQ12` | U4-6 | `/DQ14, /DQ12` | open |
| video | `/graphic/HDOUT` | U24-7 | `no_contending_blockers` | open |
| video | `/graphic/HDREFOUT` | U24-6 | `no_contending_blockers` | open |
| video | `/TVG6` | U10-68 | `/TVG6, /TVG2` | open |
| video | `/TVG4` | U10-70 | `/TVB6, /TVG4` | open |
| video | `/TVG3` | U10-71 | `+5V, /TVG3` | open |
| video | `/TVR5` | U10-60 | `/TVG7, /TVR5` | open |
| video | `/TVR1` | U10-64 | `/TVR6, /TVR1` | open |
| video | `/TVR0` | U10-65 | `/TVG2, /TVR0` | open |
| video | `/CSYNC-OUT` | U24-13 | `GND, /CSYNC-OUT` | open |
| video | `/BT812_WR-` | U23-70 | `window_cell_limit_exceeded` | open |
| video | `/F_PALIN` | U24-43 | `/DQ15, /F_PALIN` | open |
| video | `/BE-2` | U11-62 | `GND, /BE-2` | open |
| video | `/ADR4` | U11-66 | `GND, /buspci.sch/EA5` | open |
| video | `/PTWR` | U23-16 | `GND, /PTWR` | open |
| video | `/PTBE-1` | U23-21 | `/PTBE-0, /PTBE-1` | open |
| video | `/PTBE-1` | U24-157 | `/PTRDY-, /PTBE-1` | open |
| video | `/ADR6` | U23-39 | `+5V, /ADR6` | open |
| video | `/X_CLK` | U23-86 | `no_contending_blockers` | open |

## Method

The checks used commit `4b29a812649dd66c07a04a73490f012d01f25fd2`. The [router description](../../../docs/ARCHITECTURE.md) gives the search limits.

The pass adds tracks on one layer per path. It keeps previous tracks and vias in place.
Each net must connect all its pads. The board must pass the exact clearance check.
If either check fails, the router removes all trial tracks for that net.

The [earlier trials](../2026-12-19_c10-demo-access/README.md) removed the copper on selected nets before a new route.
Those trials added vias on video. The C10 pass adds no vias.
The 24 open connections on video and the two on interf_u did not change.
For video, check local via access with all previous pad pairs fixed before a change to the default router.

The checks used WSL2 Ubuntu 24.04 on the Ryzen 9 9950X3D2 PC, Clang 18, Ninja and ordinary pages.
`PC in use (functional/completion check, zero wall-clock speed claims)`.
The tests used the installed KiCad 10.0.9 demos and their project rules.

On the five complete demos, the C10 session hashes matched the default hashes.
On the other three demos, the new default sessions matched the item 130 hashes.
For each of those boards, the check compared all KiCad pad groups by UUID and all track and via shapes with multiplicity.
Each previous group stayed together. All previous copper stayed in place.

## Replay

Use an output directory outside the source tree. Run one router at a time.

```bash
cmake -S . -B ../build -G Ninja -DCMAKE_CXX_COMPILER=clang++-18 -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON
ninja -C ../build -j 3
kicad-cli version
python3 -c "import pcbnew; print(pcbnew.GetBuildVersion())"
python3 tools/bench.py --demos --router ../build/hyperroute --out ../c10 --json ../c10.json --route-timeout 3600 -- --threads 16 --c10-pad-recovery --explain-unrouted
demos=/usr/share/kicad/demos
python3 tools/bench.py --router ../build/hyperroute --out ../default --json ../default.json --route-timeout 3600 "$demos/stickhub/StickHub.kicad_pcb" "$demos/interf_u/interf_u.kicad_pcb" "$demos/video/video.kicad_pcb" -- --threads 16 --explain-unrouted
python3 tools/determinism.py --router ../build/hyperroute --threads 4 --project-rules ../c10/*.dsn -- --c10-pad-recovery --explain-unrouted
```

The recorded checks used `route_once` and `compare` from `tools/determinism.py` with the same rules and options.
They compared the 1-thread and 4-thread sessions with the 16-thread session from the KiCad run.
All eight sessions matched byte for byte at 1, 4 and 16 threads. The router also reported identical counts for connections, searches and expansions.
