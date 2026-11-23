# The KiCad Routing Tools boards: a first look (2026-11-23)

**A screen, not a benchmark record.** One run of each of the 21 boards of
[bench/corpus/krt](../../corpus/krt/README.md) on a 2-core cloud machine, to see that the
harness takes them and what comes out. `AGENTS.md` keeps every time and every record for Lee's
PC, so no time is given here and nothing is filed in `bench/history/`.

- Router: `main` at `94b14aa`, GCC 13.3, Release, default settings, with `--time-limit-s 170`
  under a 200 s cap. Only ulx3s reached the limit; its counts are what the router had by then
  and depend on the machine. The other 20 ended on their own, so their counts and expansions
  are the same on any machine.
- Two runs of the same build: the first 16 boards, then the five added later the same day (the
  four `fb_t2q_*` and `rp2350_fpga_eensy_prePlane`), from a folder holding only those five.
- Scored by KiCad 10.0.8 as the demos are: tracks, vias and pours stripped, routed, brought back,
  DRC. The command is the one in the corpus's README, with those limits.
- 15 of the 21 boards have no project file, so they ran at the harness's defaults, not at
  rules their designers set. Pours are stripped, so the power nets of boards made for planes
  were routed as tracks.

| Board | Routed (KiCad) | New DRC violations | Vias | Expansions | Pads with no legal grid terminal | Stopped by |
|---|---|---|---|---|---|---|
| cap_chain | 4/4 | 0 | 0 | 3,252 |  |  |
| esp_prog | 46/46 | 4 clearance, 2 shorting_items | 17 | 1,011,145 |  |  |
| fb_t2q_fresh | 111/139 | 0 | 87 | 122,138,940 |  |  |
| fb_t2q_human | 115/139 | 0 | 105 | 121,745,950 |  |  |
| fb_t2q_pairs | 111/139 | 0 | 87 | 122,138,940 |  |  |
| fb_t2q_pairs2 | 111/139 | 0 | 86 | 148,724,984 |  |  |
| flat_hierarchy | 127/127 | 0 | 14 | 5,959,492 |  |  |
| glasgow_revC | 44/811 | 0 | 0 | 1,348,095 | 967 |  |
| haasoscope_pro_max_test | 256/544 | 0 | 78 | 242,664,496 | 47 |  |
| lvds_converter_dualclk | 54/54 | 0 | 21 | 1,853,340 |  |  |
| orangecrab_ext_pll | 494/735 | 0 | 99 | 256,191,093 | 33 |  |
| qfn_csi_underpad_diff | 4/4 | 0 | 3 | 1,534,125 |  |  |
| qfn_diffpair_escape | 1/1 | 0 | 0 | 4 |  |  |
| qfn_interior_pads | 3/3 | 0 | 0 | 38 |  |  |
| qfn_underpad_coupling | 0/0 | 0 | 0 | 0 |  |  |
| rp2350_fpga_eensy_prePlane | 145/227 | 0 | 46 | 27,916,653 | 86 |  |
| sonde_u | 66/66 | 0 | 4 | 1,036,537 |  |  |
| splitflap_driver | 201/201 | 0 | 116 | 18,998,709 |  |  |
| tigard | 261/290 | 0 | 98 | 45,609,269 | 23 |  |
| ulx3s | 259/827 | 5 clearance, 1 hole_clearance, 6 solder_mask_bridge | 80 | 364,316,265 |  | time limit |
| watchy | 159/192 | 3 clearance, 3 shorting_items | 56 | 12,496,711 | 34 |  |
| **all 21** | **2572/4688** | | | | | |

## What it shows

1. **New DRC violations on three boards: esp_prog (2 shorts, 4 clearance), watchy (3 shorts,
   3 clearance) and ulx3s (6 solder-mask bridges, 5 clearance, 1 hole clearance).** The 8 demos
   have none, and the gate is "zero new violations on every board". On esp_prog the router
   itself ended with exit 0 and all 46 routed, and both shorts name one item that is already in
   a clearance violation before routing. The cause is not looked into: it may be the router, or
   a pad the DSN does not describe as KiCad sees it.
2. **glasgow_revC: 44 of 811**, in 1.3 M expansions. The router reports 967 pads with "no legal
   grid terminal" and completes no net. The board comes with its project (0.2 mm tracks and
   clearance, 0.5 mm to the edge). rp2350_fpga_eensy_prePlane reports 86 such pads, and four
   other boards 23 to 47. Not looked into.
3. **The boards with ball arrays and many layers are far from complete**: haasoscope_pro_max_test
   256/544 (10 layers), orangecrab_ext_pll 494/735, ulx3s 259/827 at the limit. They are made for
   planes and package fanout, which HyperRoute does not have
   ([docs/KRT_PARITY.md](../../../docs/KRT_PARITY.md)).
4. **10 of 21 are complete** by KiCad's count, among them every 2-layer board but the four of the
   bus bench, and none of the real 4-layer and 6-layer ones (tigard 261/290, watchy 159/192,
   rp2350_fpga_eensy_prePlane 145/227).
5. **The bus bench (`fb_t2q_*`): 111 of 139, and 115 of 139 at `fb_t2q_human`'s rules**, with 86 to
   105 vias and no new violation. `fb_t2q_fresh` and `fb_t2q_pairs` are one file and give one
   result, to the expansion. The designer's own copper on `fb_t2q_human` is 119 vias and leaves
   44 of the bench's connections open, so the two are not compared: copper is only comparable
   between routings that connect the same things. Nor is this a comparison with the figures of
   Haas's paper, which are of the bus nets alone, routed after a fanout.
6. The five feature boards are a handful of connections each (`qfn_underpad_coupling` has none
   left to route once its pour is stripped): they say nothing until the features they test exist.

## The first comparison in CI, the same day

Not this folder's run: `.github/workflows/benchmark.yml`, run 45143482009 on pull request #83,
one shared 2-core runner per router, the same build of HyperRoute, a 1200 s cap a board and no
limit of our own. Its figures are CI's and its times a shared runner's; the per-board table is
on that run's summary page.

| Router | Boards with a result | Routed (KiCad) | New DRC violations |
|---|---|---|---|
| fastroute | 21 | 3876/4688 (82.7%) | 1682 |
| HyperRoute | 21 | 2922/4688 (62.3%) | 32 |
| AutoRoute | 20 | 2596/4688 (55.4%) | 2110 |
| KiCad Routing Tools | 15 | 1464/4688 (31.2%) | 5436 |
| Freerouting | 16 | 1331/4688 (28.4%) | 640 |
| pcb-routing | 13 | 1090/4688 (23.3%) | 0 |
| tscircuit | none | | |

- HyperRoute's 2922 against this folder's 2572 is ulx3s: 609 of 827 with no limit of 170 s, and
  20 new violations there. Its other 20 boards have the counts of the table above. Its 32 new
  violations are on the same three boards: esp_prog 6, watchy 6, ulx3s 20.
- tscircuit has no result because its runner was shut down 883 s into `fb_t2q_human`, after
  three boards. The same version on that board on a cloud machine ran to its limit at 1.95 GB
  at most, so the usual cause, memory, is not reproduced; the cause is not known.
- No job reached its time limit: the slowest, fastroute's, took just under three hours.

## Not done

No other router was run on these boards, KRT included. No run on the PC. No cause found for
items 1 and 2. `results.json` holds the per-board figures; the full rows were not kept.
