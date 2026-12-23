# Item 41, C10. Local via access on the 29 boards

With `--c10-pad-recovery`, KiCad 10.0.9 counted 2,812 of 2,835 connections on the eight demos on 23 December 2026.
The default router has 2,805. The option closes 7 of the 30 open connections: 5 on video and 2 on StickHub.
On the 21 KRT boards the count goes from 3,940 to 3,945 of 4,688.
All previous pad pairs stay connected, all previous copper stays in place, and no board has a new DRC violation.

The option stays off by default. Item 41 stays in progress, and step C11 waits for C10.
23 connections stay open on the demos. Each has a cause below. No check proves that a connection is impossible.

## Base

`main` at `55e4318`. The code of the option is at `3eb3ff2` on the branch of PR #287.
The default count and the 30 open pads are the same as in the [record of 21 December](../2026-12-21_item41-c10-recovery/README.md).
The default sessions of coldfire and video changed with `main`. The other six sessions are the same.
The local core or reason changed on 11 of the 30 pads. On 10 of them, `main` now reports that its candidate limit stopped the check. 15 pads have a core (25 before), and 15 have a reason without a core.

## Method

The pass of 21 December stays on one layer. The new part starts if that pass finds no path.
It searches all layers on a square lattice with a point at the center of the open pad. It can change layers at a legal via.
Each step and each via must pass the exact clearance check. The search moves no copper.
If one pad of the net stays open, or if the exact check of the board fails, the router removes all trial copper for that net.
The [router description](../../../docs/ARCHITECTURE.md) gives the search and its limits.

## Demos

| Board | Default | Option | Tracks added | Vias added | Lost pad pairs | New DRC |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `kit-dev-coldfire-xilinx_5213` | 534/534 | 534/534 | 0 | 0 | 0 | 0 |
| `complex_hierarchy` | 112/112 | 112/112 | 0 | 0 | 0 | 0 |
| `ecc83-pp` | 20/20 | 20/20 | 0 | 0 | 0 | 0 |
| `interf_u` | 198/200 | 198/200 | 0 | 0 | 0 | 0 |
| `multichannel_mixer-unrouted` | 160/160 | 160/160 | 0 | 0 | 0 | 0 |
| `pic_programmer` | 125/125 | 125/125 | 0 | 0 | 0 | 0 |
| `StickHub` | 222/226 | 224/226 | 5 | 0 | 0 | 0 |
| `video` | 1434/1458 | 1439/1458 | 108 | 25 | 0 | 0 |

The option connects U24-7 on `/graphic/HDOUT`, U24-6 on `/graphic/HDREFOUT`, U10-68 on `/TVG6`, U23-39 on `/ADR6` and U23-86 on `/X_CLK` on video.
On StickHub it connects C13-1 and U1-28 on `+1V8`, as before. That needs no via.
No connection of interf_u changes.
The eight sessions with the option are the same byte for byte at 1, 4 and 16 threads.

## KRT boards

| Board | Default | Option | Tracks added | Vias added | Lost pad pairs | New DRC |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `cap_chain` | 4/4 | 4/4 | 0 | 0 | 0 | 0 |
| `esp_prog` | 45/46 | 45/46 | 0 | 0 | 0 | 0 |
| `fb_t2q_fresh` | 115/139 | 115/139 | 0 | 0 | 0 | 0 |
| `fb_t2q_human` | 118/139 | 118/139 | 0 | 0 | 0 | 0 |
| `fb_t2q_pairs` | 115/139 | 115/139 | 0 | 0 | 0 | 0 |
| `fb_t2q_pairs2` | 118/139 | 119/139 | 20 | 4 | 0 | 0 |
| `flat_hierarchy` | 127/127 | 127/127 | 0 | 0 | 0 | 0 |
| `glasgow_revC` | 745/811 | 745/811 | 0 | 0 | 0 | 0 |
| `haasoscope_pro_max_test` | 336/544 | 336/544 | 0 | 0 | 0 | 0 |
| `lvds_converter_dualclk` | 54/54 | 54/54 | 0 | 0 | 0 | 0 |
| `orangecrab_ext_pll` | 548/735 | 549/735 | 20 | 3 | 0 | 0 |
| `qfn_csi_underpad_diff` | 4/4 | 4/4 | 0 | 0 | 0 | 0 |
| `qfn_diffpair_escape` | 1/1 | 1/1 | 0 | 0 | 0 | 0 |
| `qfn_interior_pads` | 3/3 | 3/3 | 0 | 0 | 0 | 0 |
| `qfn_underpad_coupling` | 0/0 | 0/0 | 0 | 0 | 0 | 0 |
| `rp2350_fpga_eensy_prePlane` | 181/227 | 183/227 | 7 | 0 | 0 | 0 |
| `sonde_u` | 66/66 | 66/66 | 0 | 0 | 0 | 0 |
| `splitflap_driver` | 201/201 | 201/201 | 0 | 0 | 0 | 0 |
| `tigard` | 290/290 | 290/290 | 0 | 0 | 0 | 0 |
| `ulx3s` | 691/827 | 692/827 | 2 | 0 | 0 | 0 |
| `watchy` | 178/192 | 178/192 | 0 | 0 | 0 | 0 |

The gains are `/DDR3 16x1/SBA2` on `fb_t2q_pairs2`, `SD0_DAT3` on `orangecrab_ext_pll`, `Net-(J1-D+-PadA6)` (2) on `rp2350_fpga_eensy_prePlane` and `SDRAM_nCS` on `ulx3s`.
Of the 550 nets that stay open, 548 have a pad that the search cannot leave. The other two are `GND` nets with plane fan-out, which this pass does not change.

## The 23 open connections on the demos

A pad is closed if the search expands each lattice point that it can reach and finds no way out.
The table gives the number of points and of legal via sites in this region at the pitch of the router.
[results.json](results.json) names the nets with routed copper around each region.
The local core comes from `--explain-unrouted` in the same run. It applies only to its window and its candidates.

| Board | Net | Open | Closed pads (points, via sites) | Local core |
| --- | --- | ---: | --- | --- |
| interf_u | `/DONE` | 1 | U8-20 (9,943, 1,442) | `/DONE, /LED1` |
| interf_u | `/PC-A5` | 1 | BUS1-57 (1,049, 0) | `/PC-A3, /PC-A5` |
| StickHub | `/U3D-` | 1 | U1-13 (121, 0), D5-2 (1,512, 0) | `GND, /U3D-` |
| StickHub | `/U7D-` | 1 | U1-37 (97, 0), J8-2 (1,735, 11) | `+3.3V, /U7D-` |
| video | `/IRQ_SRL` | 1 | U24-134 (91, 0) | `/buspci.sch/P_INTA#, /IRQ_SRL` |
| video | `/buspci.sch/EA9` | 1 | U11-113 (234, 0) | `/buspci.sch/EA9, /X_IRQ` |
| video | `/DQ1` | 2 | U10-93 (888, 0), U24-22 (64, 0) | `/DQ1, /DQ2`; none (`window_candidate_cap_exceeded`) |
| video | `/DQ5` | 1 | U10-97 (1,317, 0) | `/DQ1, /DQ2` |
| video | `/DQ12` | 1 | U4-6 (348, 0) | none (`window_candidate_cap_exceeded`) |
| video | `/TVG4` | 1 | U10-70 (118, 0) | none (`window_candidate_cap_exceeded`) |
| video | `/TVG3` | 1 | U10-71 (118, 0) | none (`window_candidate_cap_exceeded`) |
| video | `/TVR5` | 1 | U10-60 (65, 0) | none (`window_candidate_cap_exceeded`) |
| video | `/TVR1` | 1 | U10-64 (550, 0) | `/TVR6, /TVR1` |
| video | `/TVR0` | 1 | U10-65 (558, 0) | none (`window_candidate_cap_exceeded`) |
| video | `/CSYNC-OUT` | 1 | U24-13 (66, 0) | none (`window_candidate_cap_exceeded`) |
| video | `/BT812_WR-` | 1 | U10-83 (2,437, 0) | none (`window_cell_limit_exceeded`) |
| video | `/F_PALIN` | 1 | U10-104 (1,179, 0), U24-43 (730, 0) | `/DQ15, /F_PALIN` |
| video | `/BE-2` | 1 | U11-62 (796, 0), U23-36 (1,153, 0) | `GND, /BE-2` |
| video | `/ADR4` | 1 | U11-66 (111, 0) | `GND, /buspci.sch/EA5` |
| video | `/PTWR` | 1 | U11-108 (1,080, 0) | `GND, /PTWR` |
| video | `/PTBE-1` | 2 | U11-118 (622, 0), U23-21 (169, 0), U24-157 (117, 0) | `/PTBE-0, /PTBE-1`; `/PTRDY-, /PTBE-1` |

In each case, routed copper of other nets is around the closed region.
The router can connect all these nets if the board has no other routed nets: 4/4 on StickHub, 3/3 on interf_u, 49/49 on video, with no violation in the router check.
Thus the pads, the fixed copper and the rules alone do not close them. The routed copper of the other nets does.
To connect them, the router probably must move some of that copper. This option does not move it.

Two causes are weaker than the others:

- `/DQ5`, U10-97: A 33.3 µm lattice connects it. A legal path exists with the other copper in place.
- `/TVG4`, U10-70: The new copper of `/TVG6` closes it. Without `/TVG6`, this net connects. The count is then the same, because `/TVG6` stays open.

## Other lattices

These runs start from the same default copper. They use a trial build that is not in the repository.

| Board | Pitch (µm) | Limit (million points) | Connections |
| --- | ---: | ---: | ---: |
| StickHub | 80 | 2 | 224 |
| StickHub | 40 | 2 | 224 |
| StickHub | 26.7 | 2 | 224 |
| StickHub | 73.7 | 60 | 224 |
| StickHub | 36.9 | 60 | 224 |
| StickHub | 24.6 | 60 | 224 |
| interf_u | 150 | 2 | 198 |
| interf_u | 75 | 2 | 198 |
| interf_u | 50 | 2 | 198 |
| video | 90.7 | 60 | 1,439 |
| video | 45.4 | 60 | 1,439 |
| video | 30.2 | 60 | 1,438 |
| video | 100 | 60 | 1,438 |
| video | 33.3 | 40 | 1,439 |
| video | 25 | 60 | 1,438 |

A finer lattice does not help. On video the count changes between 1,438 and 1,439 with no trend, and a third of the pitch has 9 times the points.
33.3 µm connects `/DQ5` but loses `/ADR6`. 25 µm loses both. Thus the finer lattice is not part of the option.
On StickHub and interf_u, the same pads are closed at each pitch.
A via on the open pad does not connect one more net on the three boards.

## Facts for decision 33

- With the option on, video has 1,439 of 1,458, StickHub has 224 of 226 and interf_u has 198 of 200. The other five demos are complete.
- The default router leaves 30 connections open. The option shows a legal path for 7 of them with the other copper in place.
- Each of the 23 connections has a cause, and the table shows how it was found. The evidence is local: the other copper stays in place.
- The owner of the project decides if a board gets a different bar. This record makes no proposal.

## Replay

The PC was in use. This record makes no speed claim.

```bash
cmake -S . -B ../build -G Ninja -DCMAKE_CXX_COMPILER=clang++-18 -DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON
ninja -C ../build -j 6 hyperroute
python3 tools/bench.py --demos --router ../build/hyperroute --out ../demos --json ../demos.json --route-timeout 3600 -- --threads 6 --explain-unrouted --c10-pad-recovery
python3 tools/bench.py --boards bench/corpus/krt --router ../build/hyperroute --out ../krt --json ../krt.json --route-timeout 3600 -- --threads 6 --explain-unrouted --c10-pad-recovery
```

Remove `--c10-pad-recovery` for the default counts. The `reasons` of `unrouted_details` in each `.route.json` give the closed pads.
