# Item 40, step 20: make the search and conflict checks agree

Measured on 24 November 2026 on Lee's Windows PC, while other agents shared it (so no time
figure here is a measure: timing is to be measured on the PC in its own slot). KiCad 10.0.8,
MSVC (Visual Studio 18 2026) Release, `tools/bench.py` with the demos' own project rules,
`--explain-unrouted --threads 2`. Counts, DRC and expansions do not depend on the machine.

- **Base**: `cb721fb` (step 19's evidence, router sources the same as `main`).
- **Head**: `b0f4a7b` (d583b07's exact rim confirmation, plus the block index and tests of this
  branch).

## Why KiCad passed 8 and refused 27 of the 35 paths

[geometry.py](geometry.py) reads step 19's verified archives; its output is
[geometry.out.txt](geometry.out.txt).

- **The 8 clean paths: the 2m rim of a padded via disk.** Every one of their 20 reverse blockers
  is a via of another net beside the trial track, clear of the rule by 5.6 to 89.4 µm, which is
  inside the 2m rim of the old padded via disk (2m = 119.7 µm on coldfire, 128.3 µm on video).
  The reverse test read the padded disk; the forward test read the exact one. No other cause.
- **The 27 refused paths: the diagnostic searched copper that pull-tight then moved.** All 93
  errors KiCad found (9 on coldfire, 84 on video) are against another net's track that is no
  longer on the router's grid: `export_result()` runs the diagnostic search before
  `pull_tight()` straightens wires, and the step 19 capture put the searched path into the
  smoothed session. 80 of the 93 are against nets the diagnostic did not name at all. So these
  27 say nothing against the rim fix: KiCad refused copper the router's checks never saw.

## The fix (d583b07, reviewed here) and what this branch adds

d583b07 confirms a padded-disk rim hit against the other net's exact copper, in both directions,
and drops the 2m padding from the no-sharing margin map. Reviewed as unreviewed code, it held:
the verifier, `copper_connected()` and KiCad DRC found no fault on any board below. This branch:

1. Fixes the four test cases d583b07 left red (each new route checked with the verifier and
   `copper_connected()` first), and re-records the golden hashes and profile pins.
2. Adds a block index of each stamped net's vertices (`exact_items_`), so the exact check reads
   only nearby copper. Same coldfire session and expansions with and without it (its effect on
   time is to be measured on the PC).
3. Adds the wider-class fixture the plan asks for (a 600 µm track beside a 200 µm one, legal and
   one cell inside, from both ends) and a hidden test that routes a DSN under `self_check`.
4. `self_check` compares each net's index with its copper.

Tested and dropped: putting the 2m padding back into the margin map while keeping the exact
confirmation ("variant A"): interf_u 196/200, coldfire 542/543 at +33% expansions over head.
It recovers no connection that head loses.

## All 8 demos, default settings

KiCad's count of the imported board (router's own count in the second column).

| board | KiCad routed base → head | router base → head | new DRC | expansions base → head | vias | reverse-only |
|---|---|---|---|---|---|---|
| ecc83-pp | 20 → 20 / 20 | 20 → 20 | 0 | 51,968 → 51,955 (−0.0%) | 0 → 0 | 0 → 0 |
| interf_u | **198 → 197** / 200 | 198 → 197 | 0 | 58,260,888 → 28,737,278 (−50.7%) | 77 → 90 | 0 → 0 |
| pic_programmer | 125 → 125 / 125 | 125 → 125 | 0 | 5,311,093 → 5,496,594 (+3.5%) | 9 → 10 | 0 → 0 |
| StickHub | 224 → 224 / 226 | 231 → 231 | 0 | 6,637,516 → 3,184,790 (−52.0%) | 65 → 58 | 0 → 0 |
| multichannel_mixer | 160 → 160 / 160 | 160 → 160 | 0 | 4,414,300 → 3,076,371 (−30.3%) | 34 → 43 | 0 → 0 |
| complex_hierarchy | 112 → 112 / 112 | 112 → 112 | 0 | 1,020,459 → 1,012,942 (−0.7%) | 3 → 1 | 0 → 0 |
| coldfire | 517 → **532** / 534 | 526 → 541 | 0 | 199,888,791 → 108,756,503 (−45.6%) | 297 → 311 | 6 → 0 |
| video | 1347 → **1424** / 1458 | 1360 → 1437 | 0 | 805,686,202 → **1,230,339,088 (+52.7%)** | 707 → 1029 | 29 → 0 |

Also measured: the rule corpus of the CI job (pic_programmer-rules 125/125, complex_hierarchy-rules
112/112, StickHub-rules 197 → 216/226; 0 new DRC, no class-width issue), and coldfire with
`--escape-planner` (533 → 534/534, 0 new DRC, 288,427,883 → 222,967,442 expansions, 416 → 426
vias, reverse-only 1 → 0).

**Video's expansions.** Negotiation keeps finding progress, so it runs 38 passes where base
stopped at 15 (stall rule: 6 passes without a new best). From pass 10 each pass costs less (18 to 28M
against 33 to 35M) and ends with fewer nets in conflict (131 against 213 to 230). Capped at 15 passes
(`--max-iterations 15`, a diagnostic run only), head routes 1415/1458 at 749,878,596 expansions
(−6.9% on base), 0 new DRC. The bar "+5% on video" is missed at the default 40 passes; the
choice between the extra 9 connections and the expansions is Lee's.

## Determinism

Coldfire: identical session (apart from its file name) and identical expansions at 1, 2 and 4
threads; video: identical session in two runs at 2 threads (4 threads: see the report).

## The 35 historical cases on head

All 6 coldfire cases route. On video, 22 route (all 7 KiCad-clean and 15 of the refused) and 7
of the refused stay open: 5 blocked by forward conflicts (6 to 48 conflicting vertices), and 2
(`/DQ6` U10-99, `/TVI1` U24-107) where the diagnostic finds a path with no conflict either way
that negotiation and the endgame did not take. No open connection on any of the 8 demos, or on
coldfire with the planner, is reverse-only. `self_check` on coldfire: 213 comparisons,
`forward_reverse` 0, every other count 0.

## Not run

- Timing on the PC, and `tools/other_routers.py`: to be measured on the PC in their own slot.
- `self_check` over video (a self-checked video run takes hours on this shared machine).
- The KRT boards (`bench/corpus/krt`), the incremental gate, the full weekly gate on hosted CI.
