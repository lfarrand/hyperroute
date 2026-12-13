# Repair that goes round locked nets (`--repair-bar-locked`), 2026-11-29

**Result: not kept as the default.** On all 29 boards the option routes 6,227 connections against
6,229 without it (interf_u −1, kit-dev-coldfire-xilinx_5213 −2, fb_t2q_human +1, 26 boards the
same). Neither arm has a new KiCad DRC violation on any board. It stays an option, off by default.

## What was tried

TraceMaker's PR #99 (merged 2026-11-29, `42304ec3`) made its protected nets hard obstacles
during the search, where before it refused a finished path that crossed one
([LITERATURE.md](../../../docs/LITERATURE.md), "TraceMaker, read as a source"). HyperRoute's repair
has the same shape. `repair_net` (`src/router_repair.cpp`) adds each net it moves to `locked`.
When a moved net loses connections, it is moved again, by the same function, with a penalised
search that does not know of `locked`. If its new copper crosses a locked net, the move is undone.

The count came first. This branch adds a note to every report: how many repair moves were undone
because the new copper crossed a locked net, and how many because they met more than 4
blockers. With no other change, moves crossing a locked net were undone on interf_u (5),
StickHub (1), kit-dev-coldfire (5) and fb_t2q_* (10 to 13 each): `results.json`, `repair_note`.

`--repair-bar-locked` (`RouterOptions::repair_bar_locked`) then bars, for that search only, every
cell where a locked net's copper puts a track of the default class in conflict: the cells its
stamp adds to the counts the search reads (`GridRouter::visit_stamp`, which `stamp_net` now uses
too). The searched net's own pads stay open. The bars use the search's existing per-cell
`forbid` marks, and are turned off after the search.

## Results

Off: `main` at `159c384` with the counting note only (its routed counts and expansions match
`FULL_BASELINES` on every demo). On: the same build with `--repair-bar-locked`. Routed and new DRC
are KiCad's (`tools/bench.py`, default settings, no time cap reached). Expansions are the
router's and are the same on every machine. Times are not given: they were taken on a MacBook
(Apple M5 Max), not Lee's PC.

| suite | board | routed off | routed on | change | new DRC off / on | expansions off | expansions on | vias off / on |
|---|---|--:|--:|--:|--:|--:|--:|--:|
| demos | ecc83-pp | 20/20 | 20/20 | +0 | 0 / 0 | 51,968 | 51,968 | 0 / 0 |
| demos | interf_u | 198/200 | 197/200 | -1 | 0 / 0 | 57,278,240 | 58,561,217 | 77 / 75 |
| demos | pic_programmer | 125/125 | 125/125 | +0 | 0 / 0 | 5,759,315 | 5,759,315 | 7 / 7 |
| demos | StickHub | 224/226 | 224/226 | +0 | 0 / 0 | 6,632,984 | 6,643,055 | 65 / 65 |
| demos | multichannel_mixer-unrouted | 160/160 | 160/160 | +0 | 0 / 0 | 4,414,300 | 4,414,300 | 34 / 34 |
| demos | complex_hierarchy | 112/112 | 112/112 | +0 | 0 / 0 | 1,020,459 | 1,020,459 | 3 / 3 |
| demos | kit-dev-coldfire-xilinx_5213 | 518/534 | 516/534 | -2 | 0 / 0 | 188,376,314 | 184,852,393 | 284 / 270 |
| demos | video | 1347/1458 | 1347/1458 | +0 | 0 / 0 | 715,034,267 | 715,034,267 | 707 / 707 |
| krt-boards | cap_chain | 4/4 | 4/4 | +0 | 0 / 0 | 3,252 | 3,252 | 0 / 0 |
| krt-boards | esp_prog | 45/46 | 45/46 | +0 | 0 / 0 | 1,482,244 | 1,482,244 | 18 / 18 |
| krt-boards | fb_t2q_fresh | 111/139 | 111/139 | +0 | 0 / 0 | 122,138,940 | 120,506,796 | 87 / 96 |
| krt-boards | fb_t2q_human | 115/139 | 116/139 | +1 | 0 / 0 | 121,745,950 | 121,277,395 | 105 / 110 |
| krt-boards | fb_t2q_pairs | 111/139 | 111/139 | +0 | 0 / 0 | 122,138,940 | 120,506,796 | 87 / 96 |
| krt-boards | fb_t2q_pairs2 | 111/139 | 111/139 | +0 | 0 / 0 | 148,724,984 | 148,729,632 | 86 / 86 |
| krt-boards | flat_hierarchy | 127/127 | 127/127 | +0 | 0 / 0 | 6,060,717 | 6,060,717 | 10 / 10 |
| krt-boards | glasgow_revC | 657/811 | 657/811 | +0 | 0 / 0 | 251,204,182 | 251,266,046 | 262 / 262 |
| krt-boards | haasoscope_pro_max_test | 256/544 | 256/544 | +0 | 0 / 0 | 242,664,496 | 242,659,023 | 78 / 78 |
| krt-boards | lvds_converter_dualclk | 54/54 | 54/54 | +0 | 0 / 0 | 1,853,340 | 1,853,340 | 21 / 21 |
| krt-boards | orangecrab_ext_pll | 493/735 | 493/735 | +0 | 0 / 0 | 219,398,143 | 220,947,675 | 114 / 114 |
| krt-boards | qfn_csi_underpad_diff | 4/4 | 4/4 | +0 | 0 / 0 | 1,534,125 | 1,534,125 | 3 / 3 |
| krt-boards | qfn_diffpair_escape | 1/1 | 1/1 | +0 | 0 / 0 | 4 | 4 | 0 / 0 |
| krt-boards | qfn_interior_pads | 3/3 | 3/3 | +0 | 0 / 0 | 38 | 38 | 0 / 0 |
| krt-boards | qfn_underpad_coupling | 0/0 | 0/0 | +0 | 0 / 0 | 0 | 0 | 0 / 0 |
| krt-boards | rp2350_fpga_eensy_prePlane | 140/227 | 140/227 | +0 | 0 / 0 | 102,799,821 | 103,010,697 | 41 / 41 |
| krt-boards | sonde_u | 66/66 | 66/66 | +0 | 0 / 0 | 1,041,031 | 1,041,031 | 4 / 4 |
| krt-boards | splitflap_driver | 201/201 | 201/201 | +0 | 0 / 0 | 18,998,709 | 18,998,709 | 116 / 116 |
| krt-boards | tigard | 261/290 | 261/290 | +0 | 0 / 0 | 45,606,556 | 46,227,390 | 98 / 98 |
| krt-boards | ulx3s | 608/827 | 608/827 | +0 | 0 / 0 | 531,110,050 | 531,114,117 | 198 / 198 |
| krt-boards | watchy | 157/192 | 157/192 | +0 | 0 / 0 | 10,200,839 | 10,200,839 | 59 / 59 |
| | **all 29** | **6229** | **6227** | **-2** | 0 / 0 | 2,927,274,208 | 2,923,756,840 (-0.12%) | |

On 216 synthetic two-layer boards where repair undid such a move (a scan of 400 seeds of
`locked_repair_board` in `tests/test_router.cpp`; synthetic, not evidence about real boards),
the option routed 2,266 connections against 2,265: 3 boards better, 2 worse.

## Why it does not pay

- The bars cut the undone moves, but not to zero (`tests/test_router.cpp`). They cover what the
  counts hold for a track of the default class; a via, or a net of a wider class, reaches further,
  and the check after the search still catches those.
- Where a move that used to be undone now succeeds, it takes room that a later repair, or the
  search for a nearby open net in `try_rip_up`, would have used. interf_u and coldfire lose
  connections this way. Repair is greedy: one more kept move is not one more routed connection.
- Repair depth is 1 (`kRepairDepth`). The search that can cross a locked net is only the second
  move of a blocker. The first search, of the net that started the repair, has nothing locked yet.

## What it leaves for items 14 and 53

- The count of undone moves is now in every report: a figure to watch when those items change
  repair.
- Barring a set of nets in a search, exactly where the counts say they conflict, now exists
  (`bar_locked_copper`). Item 14's region rip-up keeps the nets outside the region fixed, and
  could bar them the same way. Whether that pays there has to be measured there.

## Files

- `results.json`: per board and arm, routed, new DRC, expansions, vias, track length and the
  repair note.

