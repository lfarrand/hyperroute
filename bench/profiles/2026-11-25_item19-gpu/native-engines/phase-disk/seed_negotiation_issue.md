# Earliest usable negotiation snapshots on the six StudyPC clocks

When a worker requires an untouched 8×8 occupancy footprint, earlier issue at scalar speed misses both the negotiation and whole-process targets on every video reference. Even granting unlimited workers, private application of the target batch’s rip-ups and a separate snapshot for every window, negotiation needs at least **47.928–51.583 s**. The six half-phase targets are 36.796–39.622 s. The corresponding whole-process floors are **62.601–66.866 s**, already 20.604–24.869 s above 41.997 s with every other selected suffix instantaneous. This result applies to the specified tile check, serial master work and ordered net chains. [Full calculation](seed_negotiation_issue.csv) · [Recorded tile changes](seed_negotiation_snapshot.md)

| Original clock | Negotiation target (s) | Negotiation floor (s) | Whole floor, other suffixes free (s) |
|---|---:|---:|---:|
| HIP 1 | 39.414 | 51.180 | 66.866 |
| CPU 1 | 39.164 | 50.884 | 66.090 |
| CPU 2 | 39.622 | 51.583 | 66.819 |
| HIP 2 | 37.779 | 49.107 | 63.546 |
| HIP 3 | 37.211 | 48.378 | 62.601 |
| CPU 3 | 36.796 | 47.928 | 62.831 |

The unconstrained model permitted all selected suffixes to start as much as fourteen batches early. This calculation chooses the earliest usable snapshot **individually** within each same-pass horizon. It can start later whenever the furthest snapshot fails. Only 1,867 of 6,276 selected windows can start even one batch early after privately applying the current batch’s rip-ups. They contain 11.296–12.072 s of exclusive suffix time. Requiring one snapshot to cover every observed search window of the net’s current batch reduces the early set to 756 selected windows and 4.743–5.060 s. Requiring an untouched raw snapshot per window admits only 93, covering 0.273–0.302 s. Every remaining search gets its current-batch input immediately. [Perfect-input comparison](seed_negotiation_deadlines.md) · [All 19,225 negotiation footprints](seed_negotiation_snapshot_windows.csv)

| Snapshot test | Max lead (batches) | Workers | Assumed suffix rate | Negotiation floor (s) |
|---|---:|---:|---:|---:|
| Private, per window | 1 | 7 | 1× | 48.350–52.025 |
| Private, per window | 2 | 7 | 1× | 48.011–51.664 |
| Private, per window | 4 | 7 | 1× | 47.929–51.583 |
| Private, per window | 14 | 7 | 1× | 47.928–51.583 |
| Private, whole net batch | 14 | 7 | 1× | 50.086–53.885 |
| Raw, per window | 14 | 7 | 1× | 51.644–55.532 |
| Private, per window | 14 | 1 | 3× | 21.108–22.747 |

A genuinely 3× worker would change the scheduling question. In the last row, negotiation adds 0.947–1.210 s to the other serial work in that phase. Getting that low requires free access to exact starting states and ignores preparation, failed predictions, transfers and ordered validation. The other phases would still need execution and integration inside their own budgets. A stamp touching a tile does not establish that a cell read by the search changed value. A value-aware or narrower certificate could permit earlier issue. [Six-trial process and second-chance budgets](seed_negotiation_deadlines.md)

## Reproduction

The reader joins every window, net and batch in the original Mac membership trace to the new StudyPC ledger. Both identify the same 2,619 batches in 15 negotiation passes. The six original StudyPC time traces supply each selected forward suffix with its nested coarse time excluded. At the start of a batch, its pre-rip epoch can serve a window if it is at least the window’s last relevant stamp epoch. For private rip-ups use the last stamp outside the target batch’s own removals. The reader searches the full allowed interval of earlier boundaries, including distances between the published one-, two-, four- and eight-batch samples.

Each net’s selected suffixes form an ordered chain. A chain member starts after its own snapshot becomes available and the preceding member finishes. For finite worker counts the solver additionally charges the aggregate service of every job that must fit between a source boundary and a due batch. The master covers all unselected searches, the first 8,192 expansions of every crossing, and all other measured negotiation costs. The pass boundary and whole-route calculation use the same assumptions as the perfect-input comparison. The unlimited-worker calculation keeps the net dependencies and drops the worker capacity constraint.

Run `python3 -B seed_negotiation_issue.py` in this directory to regenerate all 840 rows. The tests compare the capacity calculation with independent interval enumeration and check boundary epochs, private versus raw state and the common-snapshot net rule. [Reader](seed_negotiation_issue.py) · [Tests](seed_negotiation_issue_test.py) · [Raw Windows ledger and KiCad evidence](studypc-negotiation-snapshot.zip)
