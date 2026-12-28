# Item 396. Verify the connections of a skipped pour

26 December 2026. **PC in use, functional/count check only, no speed claims**.

The base was `7684f177a282f2f922fde1975689eb695a9dfd5d`. The test used GCC 13.3.0
at `-O3`, ordinary pages and four routing threads. The PC had an AMD Ryzen 9 9950X3D2
with 16 cores and 32 threads. The build and the checks ran on Ubuntu 24.04 in WSL 2.
Both `kicad-cli` and the Python module `pcbnew` used KiCad 10.0.9.

## Two open connections on pic_programmer

Keep the pours when you remove the tracks. Export the DSN and use `--skip-net GND`.
For this case, use the DSN alone without the project options.
The base counted 125 of 125 connections. KiCad found two open GND connections after refill.

The direct route and the plan now count 86 of 125 connections without a native board.
They report 39 estimated pour connections and no verified pour connections.
Both give exit code 2. The 2,306,179 expansions and the session bytes did not change.
The SHA-256 digest of the session was
`f2e8d245c7c79d68a1d69b1013e4c66011ba6954783d54d3c85f321d6a87cd02`.

To check the same copper, import that session into the board and export the DSN again.
Supply the board with `--pcb-in`. The direct route and the native plan each verified
37 of the 39 estimated GND connections. Each report gave 123 of 125 connections.
Both audits gave `incomplete`. Both jobs gave exit code 2.
A separate KiCad refill found the same two open connections.

If you supply the native board and the project rules before routing, the router selects different copper.
For that input, the base counted 123 of 125 connections. Both jobs now count 121 of 125.
KiCad confirms four open GND connections. The estimate was 37 and the verified count was 35.
Both versions used 2,440,622 expansions. The SHA-256 digest of all four sessions was
`09375d112de475d5953dd53560bc2fe204b4c9f3898df4e57f2cf685b1d69b33`.

## Three pads on GND

The live tests use each board for a direct route and a native plan.
Each test compares the report, the audit and the exit code with a separate KiCad refill.
Two adjacent zones overlap in the last case. The outline estimate misses the connection between them.

| Case | Verified connections | KiCad opens | Exit code |
| --- | ---: | ---: | ---: |
| Fill at all pads | 2 | 0 | 0 |
| Fill at two pads | 1 | 1 | 2 |
| Cutout through the fill | 1 | 1 | 2 |
| No saved fill and pad connections disabled | 0 | 2 | 2 |
| Saved fill from before the change to the pad rule | 0 | 2 | 2 |
| Two zones with an overlap | 2 | 0 | 0 |

## Default routes

The check compared the base with `cd3f3cbab2ac0f4f03de8538591133530113c8b6`.
All 29 session files were identical to the base files. The exit codes, connection counts and expansions also stayed the same.
KiCad found no new DRC errors. It counted 6,729 of 7,523 connections. Both tools found 794 open connections.

The check used the eight KiCad demos and the 21 KRT boards.
For each board, the export removed the tracks and pours. Both versions used the same DSN and project rules.
The check compared exit codes, connection counts, expansions and SHA-256 digests of the sessions.
KiCad imported each identical session once. The DRC check compared each finding with the stripped board.
The "Off board" column gives the connections that KiCad excludes because the pads are off the board.
The last column gives the first 12 digits of each session digest.

### Source of the hashes

This comparison applies to `7684f177` and `cd3f3cba` only. The merge with Train 20 did not repeat it.
The [original output](sweep.txt) has one row for each board. The script stopped on any difference
in exit code, total, routed count, expansions or full session digest. It printed the row only after this check.
The last four values give the KiCad total, KiCad routed count, connections off the board and new DRC errors.

The [two commands and digests for each board](paired.csv) come from that output and the original script.
The script printed the common digest once. The table repeats it for both runs.
The original session files and separate command logs from this run are unavailable.
The commands use relative paths in place of the original absolute input paths.
The project options agree with the saved options of a separate run of the same base executable.

| Executable | Commit | SHA-256 |
| --- | --- | --- |
| Base | `7684f177` | `753211ec43b5f4e618d20f6594b8bd5e927a241fb088cc16256c261e4e8fe400` |
| Change | `cd3f3cba` | `5d54720d9c5c9d3dd710f623fd1cfbe1838e5d20a62e64211c7c039c27b12774` |

All 29 full session digests also match the separate base run with 16 threads and the `pcbnew` export.
The [item 240 record](../2026-12-25_item240-free-angle-open/results.json) and the
[item 293 record](../2026-12-26_item293-lane-order/gate.csv) use the earlier base `8df7a18c`.
Those two records agree on all 29 digests. They differ from the item 396 base on 19 boards.
All 29 expansion counts agree with item 293.

For 13 of the 19 differences, saved sessions with both digests were available.
Only wire lines differed. For example, both `StickHub` headers give `StickHub.ses` and `StickHub.dsn`.
Four tracks have different intermediate points on `Net-(D15-1)`, `/U1D-`, `/U1D+` and `/U2D-`.
The six missing earlier sessions were `fb_t2q_pairs2`, `glasgow_revC`, `haasoscope_pro_max_test`,
`ulx3s`, `video` and `watchy`. The records do not identify the first commit that changed each path.

### Why some totals differ

The router counts one connection for each pad after the first pad on a net.
The KiCad score starts with the open connections on the stripped board.
Pads that touch can already have a connection after removal of all tracks and pours.
The check used the connected pad groups from `pcbnew` to count these connections once each.

| Board | Connections that pads already make | Difference in totals |
| --- | --- | ---: |
| `glasgow_revC` | 26 at U1, 32 at MK1 to MK4, 4 at J1, 3 each at U8 and U36 | 68 |
| `orangecrab_ext_pll` | 3 at U8 and 2 at J3 | 5 |
| `rp2350_fpga_eensy_prePlane` | 32 at U8, 10 at U6 and 4 at J1 | 14 |
| `tigard` | 17 at U3 and 4 at J1 | 21 |
| `ulx3s` | 3 at U8 and 1 at SD1 | 4 |

On `rp2350_fpga_eensy_prePlane`, the router excludes 32 connections at U8 because the pads cross the board outline.
KiCad already joins these pads. Thus 46 connections between pads give a difference of 14 in the totals.
The same difference occurs in the routed count on each board. The open count agrees on all 29 boards.
The default check removes pours. The separate tests above keep them to check the new verdict.

### KiCad demos

| Board | Exit | Router | KiCad | Off board | Expansions | New DRC errors | Session SHA-256 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `ecc83-pp` | 0 | 20/20 | 20/20 | 0 | 51,955 | 0 | `5ac6e1e20abe` |
| `interf_u` | 2 | 198/200 | 198/200 | 0 | 32,889,047 | 0 | `4eac34039491` |
| `pic_programmer` | 0 | 125/125 | 125/125 | 0 | 3,247,439 | 0 | `b322b8dbcba0` |
| `StickHub` | 2 | 222/226 | 222/226 | 0 | 8,840,897 | 0 | `49109c462cde` |
| `multichannel_mixer-unrouted` | 0 | 160/160 | 160/160 | 40 | 4,342,918 | 0 | `624e8084bcdd` |
| `complex_hierarchy` | 0 | 112/112 | 112/112 | 0 | 1,029,658 | 0 | `14f6a629341c` |
| `kit-dev-coldfire-xilinx_5213` | 0 | 534/534 | 534/534 | 0 | 251,654,514 | 0 | `17f4e0bcff0e` |
| `video` | 2 | 1434/1458 | 1434/1458 | 0 | 1,003,230,893 | 0 | `355cc5450a1d` |
| Total | | 2,805/2,835 | 2,805/2,835 | 40 | 1,305,287,321 | 0 | |

### KRT boards

| Board | Exit | Router | KiCad | Off board | Expansions | New DRC errors | Session SHA-256 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| `cap_chain` | 0 | 4/4 | 4/4 | 0 | 3,252 | 0 | `024ff4874f00` |
| `esp_prog` | 2 | 45/46 | 45/46 | 0 | 882,569 | 0 | `2af46792f43e` |
| `fb_t2q_fresh` | 2 | 115/139 | 115/139 | 0 | 155,665,937 | 0 | `5e640224a63f` |
| `fb_t2q_human` | 2 | 118/139 | 118/139 | 0 | 127,439,869 | 0 | `f0aa97184428` |
| `fb_t2q_pairs` | 2 | 115/139 | 115/139 | 0 | 155,665,937 | 0 | `89500748628d` |
| `fb_t2q_pairs2` | 2 | 118/139 | 118/139 | 0 | 117,590,150 | 0 | `5c2582332049` |
| `flat_hierarchy` | 0 | 127/127 | 127/127 | 0 | 5,283,367 | 0 | `c98734013d5d` |
| `glasgow_revC` | 2 | 807/879 | 739/811 | 0 | 229,017,623 | 0 | `43b00beb142b` |
| `haasoscope_pro_max_test` | 2 | 336/544 | 336/544 | 0 | 2,043,978,323 | 0 | `ff710888e50c` |
| `lvds_converter_dualclk` | 0 | 54/54 | 54/54 | 0 | 1,547,820 | 0 | `8f4493e16973` |
| `orangecrab_ext_pll` | 2 | 547/740 | 542/735 | 0 | 220,168,196 | 0 | `8a41b844722e` |
| `qfn_csi_underpad_diff` | 0 | 4/4 | 4/4 | 0 | 1,511,886 | 0 | `83f91e23ce33` |
| `qfn_diffpair_escape` | 0 | 1/1 | 1/1 | 0 | 4 | 0 | `fc071c4d42d2` |
| `qfn_interior_pads` | 0 | 3/3 | 3/3 | 0 | 38 | 0 | `8dc7bf63837f` |
| `qfn_underpad_coupling` | 0 | 0/0 | 0/0 | 0 | 0 | 0 | `36097d1896f2` |
| `rp2350_fpga_eensy_prePlane` | 2 | 193/241 | 179/227 | 0 | 98,788,999 | 0 | `edec6f97ff12` |
| `sonde_u` | 0 | 66/66 | 66/66 | 0 | 1,221,785 | 0 | `314c0e8d05f1` |
| `splitflap_driver` | 0 | 201/201 | 201/201 | 0 | 9,764,432 | 0 | `b2b6f69af4c7` |
| `tigard` | 0 | 311/311 | 290/290 | 0 | 16,395,620 | 0 | `44731192382d` |
| `ulx3s` | 2 | 693/831 | 689/827 | 0 | 502,891,487 | 0 | `151d6b499988` |
| `watchy` | 2 | 178/192 | 178/192 | 0 | 7,190,299 | 0 | `178cec1a3b3d` |
| Total | | 4,036/4,800 | 3,924/4,688 | 0 | 3,695,007,593 | 0 | |
