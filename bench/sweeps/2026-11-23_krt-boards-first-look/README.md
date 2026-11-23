# The KiCad Routing Tools boards: a first look (2026-11-23)

**A screen, not a benchmark record.** One run of each of the 16 boards of
[bench/corpus/krt](../../corpus/krt/README.md) on a 2-core cloud machine, to see that the
harness takes them and what comes out. `AGENTS.md` keeps every time and every record for Lee's
PC, so no time is given here and nothing is filed in `bench/history/`.

- Router: `main` at `94b14aa`, GCC 13.3, Release, default settings, with `--time-limit-s 170`
  under a 200 s cap. Only ulx3s reached the limit; its counts are what the router had by then
  and depend on the machine. The other 15 ended on their own, so their counts and expansions
  are the same on any machine.
- Scored by KiCad 10.0.8 as the demos are: tracks, vias and pours stripped, routed, brought back,
  DRC. The command is the one in the corpus's README, with those limits.
- 14 of the 16 boards have no project file, so they ran at the harness's defaults, not at
  rules their designers set. Pours are stripped, so the power nets of boards made for planes
  were routed as tracks.

| Board | Routed (KiCad) | New DRC violations | Vias | Expansions | Pads with no legal grid terminal | Stopped by |
|---|---|---|---|---|---|---|
| cap_chain | 4/4 | 0 | 0 | 3,252 |  |  |
| esp_prog | 46/46 | 4 clearance, 2 shorting_items | 17 | 1,011,145 |  |  |
| flat_hierarchy | 127/127 | 0 | 14 | 5,959,492 |  |  |
| glasgow_revC | 44/811 | 0 | 0 | 1,348,095 | 967 |  |
| haasoscope_pro_max_test | 256/544 | 0 | 78 | 242,664,496 | 47 |  |
| lvds_converter_dualclk | 54/54 | 0 | 21 | 1,853,340 |  |  |
| orangecrab_ext_pll | 494/735 | 0 | 99 | 256,191,093 | 33 |  |
| qfn_csi_underpad_diff | 4/4 | 0 | 3 | 1,534,125 |  |  |
| qfn_diffpair_escape | 1/1 | 0 | 0 | 4 |  |  |
| qfn_interior_pads | 3/3 | 0 | 0 | 38 |  |  |
| qfn_underpad_coupling | 0/0 | 0 | 0 | 0 |  |  |
| sonde_u | 66/66 | 0 | 4 | 1,036,537 |  |  |
| splitflap_driver | 201/201 | 0 | 116 | 18,998,709 |  |  |
| tigard | 261/290 | 0 | 98 | 45,609,269 | 23 |  |
| ulx3s | 259/827 | 5 clearance, 1 hole_clearance, 6 solder_mask_bridge | 80 | 364,316,265 |  | time limit |
| watchy | 159/192 | 3 clearance, 3 shorting_items | 56 | 12,496,711 | 34 |  |
| **all 16** | **1979/3905** | | | | | |

## What it shows

1. **New DRC violations on three boards: esp_prog (2 shorts, 4 clearance), watchy (3 shorts,
   3 clearance) and ulx3s (6 solder-mask bridges, 5 clearance, 1 hole clearance).** The 8 demos
   have none, and the gate is "zero new violations on every board". On esp_prog the router
   itself ended with exit 0 and all 46 routed, and both shorts name one item that is already in
   a clearance violation before routing. The cause is not looked into: it may be the router, or
   a pad the DSN does not describe as KiCad sees it.
2. **glasgow_revC: 44 of 811**, in 1.3 M expansions. The router reports 967 pads with "no legal
   grid terminal" and completes no net. The board comes with its project (0.2 mm tracks and
   clearance, 0.5 mm to the edge). Not looked into.
3. **The boards with ball arrays and many layers are far from complete**: haasoscope_pro_max_test
   256/544 (10 layers), orangecrab_ext_pll 494/735, ulx3s 259/827 at the limit. They are made for
   planes and package fanout, which HyperRoute does not have
   ([docs/KRT_PARITY.md](../../../docs/KRT_PARITY.md)).
4. **10 of 16 are complete** by KiCad's count, among them every 2-layer board but none of the
   real 4-layer ones (tigard 261/290, watchy 159/192).
5. The five feature boards are a handful of connections each (`qfn_underpad_coupling` has none
   left to route once its pour is stripped): they say nothing until the features they test exist.

## Not done

No other router was run on these boards, KRT included. No run on the PC. No cause found for
items 1 and 2. `results.json` holds the per-board figures; the full rows were not kept.
