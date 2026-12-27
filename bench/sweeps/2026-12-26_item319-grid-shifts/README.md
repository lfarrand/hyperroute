# Half-cell grid shifts on 27 December 2026

Item 319 is complete. This record covers all 29 benchmark boards and all 794 open connections from the [item 240 record](../2026-12-25_item240-free-angle-open/README.md).

The base commit is `29207c0798c335591ca9136202fd8aab0cc4009b`. The eight recovered default sessions came from the item 240 router base `8df7a18c029d0bd886575861a9a650a1a0d997fe` under KiCad `10.0.9` (`pcbnew` and `kicad-cli`, `KR_NO_SWIG=0`, ordinary pages, 16 threads).
The PC was in use. This record makes no speed claim. No router code changed.

## Result and threshold verdict

- **Routed boards:** **16** distinct open connections gained a verified path across five boards (`StickHub`: 1, `glasgow_revC`: 1, `haasoscope_pro_max_test`: 2, `orangecrab_ext_pll`: 2, `ulx3s`: 10).
  The three shifts produced 32 individual routed paths for those 16 connections.
  Every routed path passed exact clearance (`margin`, `rule` and `copper`), physical connectivity after reload in KiCad `10.0.9`, and KiCad `10.0.9` DRC with **0** new violations.
- **Bare boards:** **1** distinct open connection gained a verified path (`orangecrab_ext_pll` edge 130 on `P2.5V`, `x` and `xy` shifts).
  Both bare paths passed exact clearance, physical connectivity after reload, and KiCad `10.0.9` DRC with **0** new violations.
- **Threshold verdict:** The kill criterion stops the work if fewer than 10 distinct open connections gain a verified path on routed boards.
  The verified count is **16** (`16 >= 10`), so the kill criterion does not fire.
  No change enters the router in item 319. Larger boards stay open until the same study runs on them.
- **Thread identity:** One and four replay threads produced byte-identical records (`screen.json` SHA-256 `326cfac5ec9a9a0ecba01321140fd4b556386833188a20e1b3cb4899f72b9145`).
- **Original grid agreement:** The original grid matched item 240's `has_grid_path` on all 794 bare and all 794 routed connections (0 differences).
  The screen rejected 0 paths after reconstruction.

## Totals across all 29 boards (794 open connections)

| Copper | Shift | Paths | Exhausted | Via restriction | No access | Work limit | Excluded (access) | Expansions |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| Bare | Original | 502 | 159 | 0 | 83 | 50 | 83 | 9,098,743 |
| Bare | X | 496 | 155 | 0 | 93 | 50 | 99 | 9,395,649 |
| Bare | Y | 494 | 156 | 0 | 91 | 53 | 95 | 9,026,191 |
| Bare | XY | 500 | 159 | 0 | 86 | 49 | 96 | 9,410,182 |
| Routed | Original | 64 | 534 | 35 | 88 | 73 | 88 | 13,120,909 |
| Routed | X | 85 | 506 | 33 | 90 | 80 | 95 | 15,000,982 |
| Routed | Y | 88 | 501 | 34 | 90 | 81 | 93 | 14,807,936 |
| Routed | XY | 85 | 512 | 36 | 84 | 77 | 92 | 14,617,840 |

Shifted routed grids found more total paths than the original grid on `haasoscope_pro_max_test` (14, 18, 14 against 5) and `rp2350_fpga_eensy_prePlane` (6, 2, 6 against 4).
Most of those extra paths do not count as gains because the original grid stopped at the work limit or lacked terminal access, so it had no proof of absence in that window.

## Counts by board (all 29 boards)

The path columns list `Original/X/Y/XY`. The expansion columns list `Original / X / Y / XY`.
Every candidate passed board-copy verification, so verified gains equal candidate counts on every board.

| Board | Open | Bare paths (O/X/Y/XY) | Bare gains | Bare expansions (O / X / Y / XY) | Routed paths (O/X/Y/XY) | Routed gains | Routed expansions (O / X / Y / XY) |
|---|---:|---|---:|---|---:|---:|---|
| `StickHub` | 4 | 4/4/4/4 | 0 | 2,617 / 3,874 / 2,536 / 3,888 | 1/2/2/1 | 1 | 8,923 / 8,794 / 8,682 / 9,012 |
| `complex_hierarchy` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `ecc83-pp` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `interf_u` | 2 | 2/2/2/2 | 0 | 373 / 384 / 371 / 346 | 0/0/0/0 | 0 | 35,941 / 35,131 / 35,658 / 35,740 |
| `kit-dev-coldfire-xilinx_5213` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `multichannel_mixer-unrouted` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `pic_programmer` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `video` | 24 | 22/21/23/22 | 0 | 27,435 / 21,487 / 27,409 / 22,983 | 1/1/1/1 | 0 | 736,483 / 722,113 / 780,398 / 780,285 |
| `cap_chain` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `esp_prog` | 1 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `fb_t2q_fresh` | 24 | 24/24/24/24 | 0 | 10,885 / 11,426 / 11,379 / 11,060 | 1/1/1/1 | 0 | 91,469 / 91,497 / 116,870 / 129,458 |
| `fb_t2q_human` | 21 | 21/21/21/21 | 0 | 10,511 / 10,758 / 11,018 / 10,528 | 2/2/2/2 | 0 | 104,276 / 99,828 / 85,588 / 116,592 |
| `fb_t2q_pairs` | 24 | 24/24/24/24 | 0 | 10,885 / 11,426 / 11,379 / 11,060 | 1/1/1/1 | 0 | 91,469 / 91,497 / 117,287 / 129,885 |
| `fb_t2q_pairs2` | 21 | 21/21/21/21 | 0 | 7,743 / 8,045 / 8,283 / 7,779 | 0/0/0/0 | 0 | 239,838 / 237,694 / 324,664 / 251,314 |
| `flat_hierarchy` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `glasgow_revC` | 72 | 39/39/39/39 | 0 | 1,033,408 / 996,012 / 1,006,848 / 1,017,396 | 14/13/15/13 | 1 | 474,877 / 471,837 / 404,351 / 490,189 |
| `haasoscope_pro_max_test` | 208 | 97/97/97/97 | 0 | 6,830,692 / 6,810,263 / 6,852,595 / 6,803,571 | 5/14/18/14 | 2 | 5,372,745 / 6,901,706 / 6,554,500 / 6,527,629 |
| `lvds_converter_dualclk` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `orangecrab_ext_pll` | 193 | 103/104/103/104 | 1 | 293,420 / 879,373 / 449,280 / 893,300 | 23/23/24/23 | 2 | 217,261 / 387,490 / 274,062 / 395,934 |
| `qfn_csi_underpad_diff` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `qfn_diffpair_escape` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `qfn_interior_pads` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `qfn_underpad_coupling` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `rp2350_fpga_eensy_prePlane` | 48 | 12/7/3/8 | 0 | 82,382 / 445 / 3,739 / 3,633 | 4/6/2/6 | 0 | 3,709 / 3,312 / 3,898 / 3,636 |
| `sonde_u` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `splitflap_driver` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `tigard` | 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| `ulx3s` | 138 | 133/132/133/134 | 0 | 788,392 / 642,156 / 641,354 / 624,638 | 12/22/22/23 | 10 | 5,743,918 / 5,950,083 / 6,101,978 / 5,748,166 |
| `watchy` | 14 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 | 0/0/0/0 | 0 | 0 / 0 / 0 / 0 |
| **All (29 boards)** | **794** | **502/496/494/500** | **1** | **9,098,743 / 9,395,649 / 9,026,191 / 9,410,182** | **64/85/88/85** | **16** | **13,120,909 / 15,000,982 / 14,807,936 / 14,617,840** |

## Verified board-copy proofs (all 17 connections, 34 paths)

The [proof record](proofs.json) checked each shifted path on a separate copy of its board.
After a save and reload in KiCad `10.0.9`, every path joined the two specified pad groups (`connected_before=false`, `connected_after=true`), passed exact clearance (`margin=[]`, `rule=[]`, `copper=[]`), and added **0** KiCad `10.0.9` DRC violations at all severities.
On `orangecrab_ext_pll` bare edge 130, KiCad DRC truncates `unconnected_items` at 499 on the unrouted 735-connection board (`opens=null`), so connectivity came directly from `pcbnew.BOARD.GetConnectivity()` after reload.

| Board | Copper | Edge | Net | Original exp | Verified shifts (exp; segs/vias) | Open count | DRC (before -> after) |
|---|---|---:|---|---:|---|---|---|
| `StickHub` | Routed | 4 | `+1V8` | 709 | `x` (556; 31/0), `y` (541; 31/0) | 4 -> 2 | 94 -> 94 (0 new) |
| `glasgow_revC` | Routed | 8 | `/IO_Banks/U4` | 90,157 | `y` (4,003; 300/2) | 72 -> 71 | 335 -> 335 (0 new) |
| `haasoscope_pro_max_test` | Routed | 43 | `/fpga_adc/lvds_rx4_7_N` | 502 | `x` (27,599; 508/4) | 208 -> 207 | 8 -> 8 (0 new) |
| `haasoscope_pro_max_test` | Routed | 55 | `/fpga_adc/lvds_rx1_12_P` | 117 | `y` (1,994; 529/4), `xy` (2,014; 530/4) | 208 -> 207 | 8 -> 8 (0 new) |
| `orangecrab_ext_pll` | Routed | 14 | `/sheetHyperRAM/RAM_VDD` | 31 | `x` (10,816; 36/1) | 193 -> 192 | 363 -> 363 (0 new) |
| `orangecrab_ext_pll` | Bare | 130 | `P2.5V` | 378 | `x` (27; 25/0), `xy` (28; 25/0) | truncated (499) | 363 -> 363 (0 new) |
| `orangecrab_ext_pll` | Routed | 183 | `SPI_CONFIG_SCK` | 548 | `y` (238; 5/1), `xy` (244; 5/1) | 193 -> 192 | 363 -> 363 (0 new) |
| `ulx3s` | Routed | 13 | `FPDI_D0-` | 2,057 | `xy` (491; 46/2) | 138 -> 137 | 683 -> 683 (0 new) |
| `ulx3s` | Routed | 15 | `LED1` | 326 | `xy` (2,238; 137/3) | 138 -> 137 | 683 -> 683 (0 new) |
| `ulx3s` | Routed | 36 | `GN21` | 83,078 | `x` (7,537; 441/4), `y` (7,461; 442/4), `xy` (7,563; 442/4) | 138 -> 137 | 683 -> 683 (0 new) |
| `ulx3s` | Routed | 46 | `FPDI_SCL` | 10,384 | `x` (2,318; 120/2), `y` (2,241; 119/2), `xy` (2,337; 119/2) | 138 -> 137 | 683 -> 683 (0 new) |
| `ulx3s` | Routed | 49 | `USB_FPGA_D-` | 57 | `x` (6; 6/0), `y` (6; 6/0) | 138 -> 137 | 683 -> 683 (0 new) |
| `ulx3s` | Routed | 70 | `SD_CLK` | 60,453 | `x` (1,387; 226/2), `y` (1,363; 227/2), `xy` (1,406; 227/2) | 138 -> 137 | 683 -> 683 (0 new) |
| `ulx3s` | Routed | 77 | `SD_D0` | 63 | `x` (5,251; 98/2), `y` (5,905; 91/2), `xy` (5,410; 98/2) | 138 -> 137 | 683 -> 683 (0 new) |
| `ulx3s` | Routed | 126 | `SDRAM_nCAS` | 98 | `x` (6,006; 237/4), `y` (6,204; 243/2), `xy` (41,433; 273/2) | 138 -> 137 | 683 -> 683 (0 new) |
| `ulx3s` | Routed | 133 | `/flash/FPGA_INITN` | 1,250 | `x` (652; 47/1) | 138 -> 137 | 683 -> 683 (0 new) |
| `ulx3s` | Routed | 134 | `JTAG_TDO` | 99 | `x` (4,487; 162/4), `y` (4,617; 161/4), `xy` (4,875; 162/4) | 138 -> 137 | 683 -> 683 (0 new) |

## Inputs and replay fixes

All 29 boards match item 240's session SHA-256, router expansion count, grid pitch, open count, track count, via count, and 0 new KiCad `10.0.9` DRC violations:

- 21 boards came from the saved sessions of items 148, 242 and 296 (re-exported with KiCad `10.0.9` `pcbnew` where needed, as recorded on 26 December 2026).
- The remaining 8 boards (`video`, `fb_t2q_pairs2`, `glasgow_revC`, `haasoscope_pro_max_test`, `orangecrab_ext_pll`, `rp2350_fpga_eensy_prePlane`, `ulx3s`, `watchy`) ran serially with the `8df7a18c` reference router under KiCad `10.0.9` (`KR_NO_SWIG=0`, ordinary pages, 16 threads). Every recovered session matched its expected SHA-256 and expansion count.

Two deterministic replay defects appeared when the eight boards entered the study:

1. **Duplicate KiCad DSN pin and reference suffixes (`tests/verify_fixture.cpp`):** KiCad's Specctra DSN exporter appends `@<digits>` to duplicate pin numbers on one footprint (`SW1-1@1` on `orangecrab_ext_pll`, `U8-31@1` on `rp2350_fpga_eensy_prePlane`, `B6-2@1` on `ulx3s`) and `_<digits>` to duplicate footprint references (`TP4_1` and `TP5_1` on `watchy`).
   `find_pad` previously checked only exact `ref` and `pin` equality, so item 319's `2.0 um` coordinate guard rejected those pads.
   `find_pad` in `--grid-only 1` mode now accepts exact matches plus KiCad's `_<digits>` and `@<digits>` suffixes on the same net while keeping the strict `2.0 um` coordinate guard.
   Because item 240's exact-string lookup collapsed `@1` duplicate pins onto the first unsuffixed pad, six bare-board edges (`orangecrab_ext_pll` edges 150, 151, 152 and `ulx3s` edges 74, 120, 132) now use the true closer pad pair instead of the collapsed pad.
   `shift_board` verifies that all six bare-window deltas match item 240's unsuffixed first-pad windows and records `bare_item240_window` on each of those six entries in [screen.json](screen.json).
   All 788 other bare windows and all 794 routed windows match item 240 with zero differences.
2. **Vertex-incident KiCad DRC representatives (`tools/gridless_window_replay.py`):** On six edges (`video` 13 and 23, `orangecrab_ext_pll` 11 and 40, `rp2350_fpga_eensy_prePlane` 39, `watchy` 10), `pcbnew.ImportSpecctraSES` assigned new random UUIDs, and KiCad DRC named the adjacent copper segment or via meeting at the same ratsnest vertex.
   `match_shift_edges` now resolves an unmatched edge only when one end description is identical and `routed.kicad_pcb` has a unique copper item matching item 240's description that shares a vertex within `2.0 um` with the DRC item, with strict one-to-one matching.
   Each resolved edge records `anchor_resolution` in [screen.json](screen.json) and matches item 240's exact routed window.

## Method

Each grid origin uses the original pitch, eight directions, endpoint pad groups, project rules, foreign copper, window bounds, and via spacing.
The shifts add half a pitch in X, Y, or both axes.
Each search rebuilds legal terminals, edges, and via sites from geometry at its own origin without translating a mask.
Each grid stops after 120,000 expansions per connection.

| Status | Evidence |
|---|---|
| `verified_grid` | The path passed clearance checks, all via-pair checks, and `verify_routes()`. |
| `no_access` | At least one end has no legal terminal. Both grids must have access at both ends. |
| `exhausted` | One search queue became empty without a path-dependent via restriction. |
| `via_pruned` | Each empty queue lost a via option because of an earlier via. |
| `work_limit` | Both queues still had entries at 120,000 expansions. |
| `rejected` | The path failed final verification. |

Only an `exhausted` original grid paired with a comparable `verified_grid` shifted path enters the candidate list.
[screen.json](screen.json) stores full wire and via coordinates for every candidate path and segment/via counts for all searches.
Each distinct connection counts once across the three shifts after independent board-copy verification in [proofs.json](proofs.json).

## Repeat the study

Use the saved `bench.py` directories (`matched` and `recovered`) that hold the 29 KiCad `10.0.9` DSN, SES, board, rule, route report, routed board, and routed DRC files.

```bash
cmake --build "$BUILD" --target kr_verify_fixture
for n in 1 4; do
  /usr/bin/python3 tools/gridless_window_replay.py \
    --shift-runs "$MATCHED" --shift-runs "$RECOVERED" \
    --verifier "$BUILD/tests/kr_verify_fixture" --shift-threads "$n" \
    --out-json "screen-$n.json"
done
cmp screen-1.json screen-4.json
/usr/bin/python3 bench/sweeps/2026-12-26_item319-grid-shifts/check_paths.py \
  screen-1.json "$BUILD/tests/kr_verify_fixture" "$WORK/proofs" "$MATCHED" "$RECOVERED" > proofs.json
```
