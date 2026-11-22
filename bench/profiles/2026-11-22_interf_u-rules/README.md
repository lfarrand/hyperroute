# Profile by function: interf_u-rules (synthetic) against interf_u, 2026-11-22

Made for plan item 10, to see where a board with wide and high-clearance classes spends its
time on today's router, before choosing what to build. **interf_u-rules is synthetic** (KiCad's
interf_u demo with a POWER and an HV class added by `tools/rule_corpus.py`).

The 2-core cloud VM, GCC, Release with `-g`, 2 threads, gperftools' `libprofiler` preloaded at
250 samples a second of processor time, read with `google-pprof --text`. "Before" is `main`
`fb846e3`; "after" is the item-10 branch. One run each; other work was running on the machine
during the "before" runs, which changes wall time and not the samples of processor time.
`*.flat.txt` are the first rows by self time, `*.cumulative.txt` chosen rows with what they call.

| | interf_u before | interf_u-rules before | interf_u-rules after | interf_u after |
|---|---:|---:|---:|---:|
| samples | 2681 | 4511 | 3470 | 2660 |
| the exact check of an edge (`exact_ok`; after: `class_edge_ok`) | 31 | 456 | 210 | 15 + 15 |
| the occupancy under a disk (`occupancy`; after: `class_occupancy`, which calls it) | 14 | 507 | 238 | 31 |
| the static disk test (`static_and_wire_ok`; after: `class_disk_ok`) | 18 | 292 | 103 | 18 |
| the three together | 63 (2%) | 1255 (28%) | 551 (16%) | 79 (3%) |

**What it says.**
- Before, the three tests of the nets outside the default class were 28% of interf_u-rules and
  2% of interf_u: 1192 of the 1830 samples by which the rule board exceeds the plain one. The
  rest is the search itself on 1.11x the expansions.
- No one of the three dominated (the profile of 2026-11-20, before #42, #56 and #58, had the
  exact check at 86%): the occupancy walk 11%, the exact check 10%, the disk test 6%. So all
  three were built, not the exact check alone.
- After, what is left of them is mostly the loads from the tables themselves (`class_edge_ok`
  169 of its 210 samples are its own, `class_occupancy` 130 of 238), not queries or walks.
- By samples the rule board is 1.68x the plain one before and 1.30x after.

**A hypothesis this leaves, not built.** Which cells take the exact check is decided by the
widest class on the board (`kStaticNearWide`, within the largest class excess of an obstacle):
on these boards the HV class's 1.5 mm puts nearly every cell there, so the POWER nets, whose
own excess is 0.33 mm, ask for the exact check almost everywhere. A zone per class would send
them to the disk test instead beyond their own reach. Whether that gives the same routes rests
on the padded disk being safe wherever it is free, which is what the router relies on outside
the zone today; it would have to be shown by `RouterOptions::self_check` counting edges whose
disks are free at both ends and whose exact check fails.
