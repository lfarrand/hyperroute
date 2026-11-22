# Plan item 10: the class nets' static tests, remembered, 2026-11-22

From `item-10-constant-time-clearance` (pull request #66) against `main` at `fb846e3`, whose
router source is that of `7f17d3c`. **The rule boards are synthetic** (`tools/rule_corpus.py`:
KiCad's demos with a POWER and an HV class added); they are not evidence about any real board.

## 1. On Lee's PC (`pc-ab-rule-boards.json`, `pc-baseline-1-and-32-threads.json`)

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

- All 8 demos on the PC against `main`: running when this was written; see the pull request.
- A quiet PC: every figure above has the PC in use.
- Memory: each exact class keeps 32 bytes per node near an obstacle, each disk class 4 bytes per
  node, and each thread that routes such a net 8 bytes per node per disk. Not measured on a
  large board with classes (coldfire and video have none that take this path; see the
  `large_pages` arrays of a run).
- The profile that chose what to build is in
  [bench/profiles/2026-11-22_interf_u-rules](../../profiles/2026-11-22_interf_u-rules/README.md).
