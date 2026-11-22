# Plan item 10: the class nets' static tests, remembered, 2026-11-22

From `item-10-constant-time-clearance` (pull request #66) against `main` at `fb846e3`, whose
router source is that of `7f17d3c`. **The rule boards are synthetic** (`tools/rule_corpus.py`:
KiCad's demos with a POWER and an HV class added); they are not evidence about any real board.

## 0. The result on the merged router (`pc-ab-after-item-9.json`)

Item 9 (the obstacle-aware heuristic, pull request #67) merged into `main` while this item was
in review. It changes routes and expansions, so everything in sections 1 to 1d, measured against
`main` before it (`fb846e3`), is the record of how this item got here, and this section is
where it stands. `main` at `354b529` against this branch with `main` merged in (`f2f00cc`), five
interleaved rounds, 32 threads, **the PC in use and busy** (round 1 ran about 20% faster than
the other four for both builds, which is what widens the ranges):

| board | `main` (item 9) | this branch | round by round |
|---|---|---|---|
| `StickHub-rules-sealed` | 9.54 [7.56..9.80] | 5.41 [4.86..5.79] | 1.55, 1.86, 1.71, 1.69, 1.74 |
| `StickHub-rules` | 6.99 [5.61..7.14] | 4.02 [3.44..4.10] | 1.63, 1.74, 1.77, 1.82, 1.72 |
| `interf_u-rules` | 12.24 [9.54..12.59] | 9.38 [7.48..9.68] | 1.27, 1.33, 1.28, 1.28, 1.30 |
| `interf_u` | 11.58 [11.14..11.64] | 10.94 [10.45..11.69] | 1.00, 1.01, 1.02, 1.06, 1.11 |
| `StickHub` | 2.32 [2.06..2.33] | 2.21 [2.01..2.30] | 1.02, 1.01, 1.03, 1.06, 1.05 |

The tool resolves the two StickHub rule boards (1.76x and 1.74x) and calls interf_u-rules "not
resolved", because round 1's fast runs overlap the other build's range; round by round it is
1.27x to 1.33x. Every session, expansion count and routed count is the same in all 50 runs.

**The 25% bar on the merged router.** interf_u-rules over interf_u, round by round: on `main`
0.82, 1.10, 1.07, 1.05, 1.09 (median 1.07x); on this branch 0.64, 0.83, 0.86, 0.87, 0.93
(median 0.86x). **Met, and item 9 had already met it:** its heuristic made interf_u slower on
the PC (11.6 s here against 8.3 s before it; it routes 198 of 200 where it routed 194) and left
the rule board expanding fewer nodes than interf_u (50,548,611 against 57,178,706). This item's
own part is the 1.3x on the rule board.

**The 30 s bar:** the sealed layout is 5.4 s.

On the merged router the exact checks asked fall from 8,528,191 to 3,663,316 on
`StickHub-rules`, 12,015,866 to 6,115,370 on the sealed layout and 15,594,503 to 5,682,169 on
`interf_u-rules` (the cloud machine's reports; sessions the same as `main`'s on all five boards
there too).

**All 8 demos on the merged router** (`pc-ab-8-demos-after-item-9.json`: `main` `354b529`
against this branch, three interleaved rounds, 32 threads, the PC in use and busy). Every
session and expansion count the same (48 runs); **no board resolved either way**:

| board | `main` (item 9) | this branch |
|---|---|---|
| `ecc83-pp` | 0.03 [0.03..0.03] | 0.03 [0.03..0.03] |
| `complex_hierarchy` | 0.29 [0.27..0.30] | 0.25 [0.24..0.28] |
| `multichannel_mixer-unrouted` | 0.99 [0.90..1.18] | 0.97 [0.92..1.08] |
| `pic_programmer` | 1.11 [1.06..1.30] | 1.16 [0.99..1.27] |
| `StickHub` | 1.90 [1.85..2.31] | 2.04 [1.87..2.13] |
| `interf_u` | 8.85 [8.79..11.27] | 8.82 [8.53..10.95] |
| `kit-dev-coldfire-xilinx_5213` | 58.43 [56.23..63.93] | 52.39 [50.70..61.69] |
| `video` | 165.66 [163.95..187.12] | 181.17 [154.24..184.64] |

The medians of the two large boards point opposite ways (coldfire 1.11x, video 0.91x) with
ranges 10 to 30 s wide, which is the PC and not the change: neither board has a net outside the
default class, so the search takes the same loop in both builds. Round by round, `main` then
the branch, video: 187.1 and 181.2; 164.0 and 184.6; 165.7 and 154.2; coldfire: 63.9 and 61.7; 58.4 and 50.7; 56.2 and 52.4. A quiet PC would be needed to say
more than "not resolved".

## 1. On Lee's PC, before item 9 (`pc-ab-rule-boards.json`, `pc-baseline-1-and-32-threads.json`)

AMD Ryzen 9 9950X3D2, Windows 11, Clang 23.1.6, Release. `tools/ab_bench.py --rounds 5
--require-identical -- --threads 32`, the DSNs exported once on the cloud machine with KiCad
10.0.8 and the rules given as options (`--class-clearance-um HV=1500 --class-width-um
POWER=800` and each board's minimum clearances). **The PC was in use, and visibly busy in
rounds 1 and 5.** Wall seconds, the median of five and the range.

| board | `main` | this branch | |
|---|---|---|---|
| `StickHub-rules-sealed` | 9.70 [8.32..10.08] | 4.24 [3.93..4.57] | **2.29x** |
| `StickHub-rules` | 6.99 [6.79..7.75] | 3.56 [3.38..3.82] | **1.96x** |
| `interf_u-rules` | 14.79 [13.38..16.57] | 11.47 [10.54..12.34] | **1.29x** |
| `StickHub` | 2.03 [1.95..2.08] | 2.05 [1.99..2.07] | not resolved |
| `interf_u` | 8.38 [7.99..9.45] | 9.17 [7.81..9.40] | not resolved |

Every session, expansion count and routed count is the same in all 50 runs.

`interf_u` has two nets in a class of its own (a 21-cell disk), so the change reaches it. Round
by round, `main` then this branch: 9.45 and 9.17; 8.38 and 9.40; 7.99 and 7.87; 8.32 and 7.81;
9.40 and 9.21. The branch is the faster in four rounds of five; the medians say the opposite
because of round 2. Not resolved either way.

**The item's bar is `interf_u-rules` no more than 25% slower than `interf_u`.** Round by round on
this branch the ratio is 1.34, 1.12, 1.46, 1.39 and 1.34 (median 1.34x); on `main` 1.67, 1.60,
1.85, 1.71 and 1.76 (median 1.71x). **Not met: 1.34x against 1.25x.** `interf_u-rules` expands
1.11x the nodes `interf_u` does (71,691,483 against 64,308,313), which this item does not touch.

**The 30 s bar for StickHub-rules** was set when the board took 248 s on the 2-core cloud
machine. Before this branch it was already 8.5 s on the PC (the baseline file: 8.56 s at 1
thread, 8.51 s at 32, three rounds) after #42, #56 and #58. It is 4.2 s with it.

## 1b. The second step (`pc-ab-second-step.json`)

The first step's build (`fd89730`, section 1's "this branch") called a function for each of the
three tests at every move and checked at every call that its occupancy table still stood. The
second (`340edde`) reads an answer already kept in the search's loop and checks the table once
per search. Same answers, counts and routes. Three builds, five interleaved rounds, 32
threads, the PC in use (a quieter run than section 1's: see the ranges):

| board | `main` | first step | second step | second step against `main` |
|---|---|---|---|---|
| `interf_u-rules` | 14.05 [13.86..16.04] | 11.05 [10.81..11.17] | 10.44 [10.28..10.57] | **1.35x** |
| `interf_u` | 8.22 [8.14..8.25] | 8.26 [8.15..8.35] | 8.37 [8.18..8.56] | not resolved |

Sessions and expansions the same in all 30 runs.

**The 25% bar with the second step.** interf_u-rules over interf_u, each build against
itself, round by round: 1.24, 1.23, 1.26, 1.28, 1.24. **Median 1.24x (1.25x by the two
medians): met, by a hair,** with two rounds of five over the line. On `main` in this run:
1.94, 1.73, 1.71, 1.71, 1.68 (median 1.71x); the first step 1.34x. `interf_u` itself is not
resolved against `main` (8.37 s against 8.22 s; if that 2% is real it is what puts the ratio
under the line, and against `main`'s own interf_u the rule board is 1.27x).

**A second run of the second step did not confirm that**
(`pc-ab-rule-boards-second-step.json`: `main` against the second step on all five boards, five
rounds, a quiet run):

| board | `main` | second step | |
|---|---|---|---|
| `StickHub-rules-sealed` | 8.60 [8.51..8.73] | 4.04 [3.87..4.09] | **2.13x** |
| `StickHub-rules` | 6.81 [6.77..6.97] | 3.45 [3.38..3.49] | **1.97x** |
| `interf_u-rules` | 13.72 [13.61..13.94] | 10.40 [10.35..10.48] | **1.32x** |
| `StickHub` | 1.95 [1.91..2.02] | 1.93 [1.87..1.98] | not resolved |
| `interf_u` | 8.33 [8.13..8.54] | 8.19 [8.01..8.61] | not resolved |

Here the ratio is 1.26, 1.21, 1.29, 1.26, 1.31: median 1.26x. A third run (section 1d, a busy
PC) gives 1.31x. **Taking the three runs together the second step is at about 1.26x: on the
line, not under it. The bar is not met.**

## 1d. The third step: a zone per class, and no exact check where the disks are free (`pc-ab-third-step.json`)

Asked for by Lee (2026-11-22, 13:31 UTC) after both had been set aside: the first because it
should save no memory loads once the answers are remembered, the second for want of a proof.
Both are built (`a20fc5d`; `docs/ARCHITECTURE.md` says what each rests on). They change the
work, not the routes: the exact checks asked fall about 3x.

| board | exact checks asked, before | after | moves the class zone sent to the disk test | moves with both disks free |
|---|---:|---:|---:|---:|
| `StickHub-rules` | 11,723,280 | 4,124,284 | 5,066,603 | 2,532,393 |
| `StickHub-rules-sealed` | 14,218,163 | 5,220,195 | 6,709,056 | 2,288,912 |
| `interf_u-rules` | 21,864,880 | 7,270,681 | 12,607,445 | 1,986,754 |
| `interf_u` | 1,824,791 | 1,678,127 | 0 | 146,664 |

`main`, the second step and the third step, five interleaved rounds, 32 threads, **the PC in
use and busy (the ranges are wide)**. Sessions and expansions the same in all 75 runs.

| board | `main` | second step | third step | third against second |
|---|---|---|---|---|
| `StickHub-rules-sealed` | 9.48 [8.52..9.92] | 4.38 [4.01..4.48] | 4.07 [3.79..4.49] | not resolved |
| `StickHub-rules` | 6.78 [6.54..7.01] | 3.29 [3.13..3.34] | 3.26 [3.21..3.69] | not resolved |
| `interf_u-rules` | 13.62 [13.41..14.24] | 10.41 [9.96..11.87] | 10.58 [10.06..11.25] | not resolved |
| `StickHub` | 1.87 [1.83..2.03] | 1.92 [1.84..2.01] | 1.87 [1.83..1.94] | not resolved |
| `interf_u` | 8.56 [8.05..9.42] | 8.28 [7.94..9.32] | 8.05 [7.93..8.26] | not resolved |

**No time is gained by the third step that these runs can show.** Round by round the second
step over the third is 1.08, 0.98, 1.18, 0.97, 1.04 on the sealed board, 1.02, 0.98, 0.87,
1.01, 1.02 on StickHub-rules and 0.96, 1.15, 0.99, 0.93, 1.02 on interf_u-rules. That is what
was expected of the zone (an exact check already remembered costs two loads, and the disk test
that replaces it costs one or two); the free-disk skip trades two loads for two as well.
interf_u-rules over interf_u in this run: 1.31x for both steps.

**The evidence for the free-disk skip** (it is not proved):
- `free_disk_scan.py` in this folder: a search over point obstacles on a 0.02-cell lattice,
  for an axis and a diagonal edge. It finds counterexamples for every rasterised radius under
  m tried, which is why the router takes the skip only at or above m; for
  152 cases at or above m (36 chosen, the rest drawn at random with r up to 4 cells and the
  excess up to 12; `free_disk_scan.py 40 0.03`, 85 s) it finds none.
- `kr_tests "[.stress]"` (not in ctest): 300 random boards with a wide and a high-clearance
  class, the self-check comparing each skip with the exact check it stands for: 2,939,363
  free-disk skips and 24,161,593 zone skips, 0 disagreements (243,611,771 comparisons in all,
  the remembered answers included).
- The five boards above route byte for byte as `main` does.

## 1c. All 8 demos (`pc-ab-8-demos.json`)

The first step's build against `main`, three interleaved rounds, 32 threads, the PC in use and
busy (video's range is 30 s wide). Every session and expansion count the same (48 runs).

| board | `main` | first step | |
|---|---|---|---|
| `ecc83-pp` | 0.03 [0.03..0.03] | 0.03 [0.03..0.03] | not resolved |
| `complex_hierarchy` | 0.33 [0.33..0.33] | 0.27 [0.26..0.32] | 1.23x |
| `multichannel_mixer-unrouted` | 1.10 [0.99..1.16] | 1.10 [0.97..1.12] | not resolved |
| `pic_programmer` | 1.34 [1.25..1.36] | 1.24 [1.14..1.30] | not resolved |
| `StickHub` | 1.94 [1.91..2.08] | 2.01 [1.91..2.05] | not resolved |
| `interf_u` | 8.55 [8.32..9.66] | 8.30 [8.11..9.26] | not resolved |
| `kit-dev-coldfire-xilinx_5213` | 62.29 [62.26..71.96] | 64.10 [59.25..67.33] | not resolved |
| `video` | 226.73 [210.11..239.40] | 214.87 [209.46..232.77] | not resolved |

No demo is slower by the tool's rule. complex_hierarchy's 1.23x is 0.06 s on a board with one
class net; `main`'s three runs there happen to agree to the hundredth, which is what resolves
it, and it should not be read as a gain. The second step was not run on the 8 demos by
`ab_bench`; the benchmark record `pc/0002` is that build on all 8.

## 2. What is remembered, and how often (the cloud machine's reports; counts are the same anywhere)

| board | expansions | exact edge checks asked | of which ran a query | disk tests asked | walked the disk | occupancy under a disk asked | walked the disk |
|---|---:|---:|---:|---:|---:|---:|---:|
| `StickHub-rules` | 13,363,826 | 11,723,280 | 436,312 | 3,623,342 | 65,475 | 13,392,356 | 2,382,403 |
| `StickHub-rules-sealed` | 15,662,482 | 14,218,163 | 413,730 | 5,364,679 | 67,836 | 17,198,468 | 3,372,226 |
| `interf_u-rules` | 71,691,483 | 21,864,880 | 1,246,494 | 52,365,833 | 664,332 | 71,430,895 | 13,447,992 |
| `interf_u` | 64,308,313 | 1,824,791 | 211,045 | 6,009,737 | 544,254 | 7,393,919 | 3,384,961 |

The queries and the first two walks vary a little with the thread count (a shared table two
threads may both fill); the rest do not. The disks: 21 and 277 cells on `interf_u-rules`, 109
and 1305 on `StickHub-rules`, 21 on `interf_u`.

## 3. KiCad's DRC before and after (`cloud-kicad-summary.json`)

The 2-core cloud machine, KiCad 10.0.8, `tools/bench.py --boards` on three corpora with both
builds: the rule corpus (`StickHub-rules`, `interf_u-rules`), the sealed layout
(`StickHub-rules-sealed`) and item 25's stand-in boards (`--stand-in`, 19 boards). **On all 22
boards the two builds give the same routed count by KiCad, the same vias, the same track length
and 0 new DRC violations.** The seconds in the file are one run each with other work running on
the machine: a screen (plan decision 24). For what they are worth: `synthetic-StickHub-pw16`
32.3 s to 13.3 s, `synthetic-interf_u-pw16` 29.5 s to 17.0 s, `synthetic-StickHub-pw08` 9.7 s
to 3.7 s; the `hv15` and `hv30` boards are all under 2 s before and after.

## What was not measured

- An A/B of the second or third step on the 8 demos (the benchmark record is the third step on
  all 8, one run).
- The free-disk skip on a board whose obstacles are rasterised under m: it is off there, and
  no test here has such a board with classes.
- A quiet PC: every figure above has the PC in use.
- Memory: each exact class keeps 32 bytes per node near an obstacle, each disk class 4 bytes per
  node, and each thread that routes such a net 8 bytes per node per disk. Not measured on a
  large board with classes (coldfire and video have none that take this path; see the
  `large_pages` arrays of a run).
- The profile that chose what to build is in
  [bench/profiles/2026-11-22_interf_u-rules](../../profiles/2026-11-22_interf_u-rules/README.md).
