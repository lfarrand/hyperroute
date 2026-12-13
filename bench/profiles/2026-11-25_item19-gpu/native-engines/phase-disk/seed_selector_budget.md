# First-seed selector against the six complete StudyPC video routes

Even if the 480-pop command started for free at **every one of the 6,320 candidate windows**, retired every possible row instantly and halved block-only backward time, the whole-video floor would be **99.450–105.982 s** against the 41.997 s target. Both phase floors also miss their half-time targets in all six trials. These are model bounds from the original instrumented video clocks. The entry selector actually chose three of the twelve held-apart windows and retired 1,204 pops. [Prefix evidence and decisions](seed_clock_coverage.md) · [All 216 scores](seed_selector_budget.csv)

## One command per selected window

The first six captures of each phase trained its rule. The remaining six tested it. The results below score the frozen full-tile rule only after fitting in that phase. The pre-fit period and windows outside the two candidate pools run at the original forward speed. Endgame, cleanup and other time outside the captured scopes still count toward the whole-process target. As in the ownership model, every scenario independently grants a 2× speedup to disjoint block-only backward work across the process.

The three known starts are second-chance windows 20,316, 20,361 and 20,404. Negotiation skipped six, including four that retired at least 240 pops when attempted. Four held-apart windows were short despite a long prior-window prediction. Only window 20,316 was selected among those four, and it retired all 348 pops. The frozen ring rules skip every window in both phases. Their whole-route model therefore saves only half the block-only time. [All five short predictions including training](seed_clock_coverage.md)

| Post-fit candidates | Held-apart starts / tested | Unobserved windows | Short among unobserved | Possible extra starts | Possible extra accepted pops |
|---|---:|---:|---:|---:|---:|
| Negotiation | 0 / 6 | 3,269 | 367 | 0–3,269 | 0–1,556,255 |
| Second chance | 3 / 6 | 141 | 59 | 0–141 | 0–63,164 |

The lower endpoint for time attributable to prefix pops alone is zero even on captured entries. Each upper endpoint takes the entire exclusive forward interval before pop 8,193, or through exit for a shorter window. Setup, exit and work beyond the retired prefix can all fall inside that interval. Each unobserved start can retire at most the smaller of 480 and the window's scalar count. Granting all possible starts and upper endpoints gives the most favorable free-handoff score below. No extrapolation from the three starts supplies the missing queue features or yields.

| Trial | Measured whole, s | Known prefix upper, ms | Extra unobserved upper, s | Known only, 3× floor, s | Including unknown, free 3× floor, s | Including unknown, charged 3× floor, s | All 6,320 entries, free instant floor, s |
|---|---:|---:|---:|---:|---:|---:|---:|
| HIP 1 | 120.513 | 4.870 | 4.261 | 113.779 | 110.939 | 113.668 | 105.866 |
| CPU 1 | 119.915 | 4.984 | 4.245 | 113.137 | 110.307 | 113.036 | 105.267 |
| CPU 2 | 120.712 | 4.858 | 4.268 | 113.902 | 111.056 | 113.798 | 105.982 |
| HIP 2 | 114.984 | 4.678 | 4.073 | 108.559 | 105.843 | 108.490 | 101.037 |
| HIP 3 | 113.189 | 4.697 | 3.984 | 106.840 | 104.184 | 106.784 | 99.450 |
| CPU 3 | 114.747 | 4.892 | 3.951 | 108.069 | 105.435 | 108.006 | 100.744 |

The final column removes the training cutoff and grants a free start at every candidate, including original skips. Across all 22,410 windows, 16,090 fall outside the candidate pool. The actual chronological score excludes 2,773 pre-fit or training entries in negotiation and 125 in second chance, including the two sets of six training captures. [Original rank intervals and counts](seed_clock_coverage_gaps.csv)

### Phase targets

Every figure is in seconds. The all-pool floor again grants instantaneous execution and free entry at every candidate. The 3× floor uses the chronological selector with all favorable post-fit unknowns and free starts.

| Trial | Negotiation target | Negotiation 3× floor | Negotiation all-pool instant floor | Second-chance target | Second-chance 3× floor | Second-chance all-pool instant floor |
|---|---:|---:|---:|---:|---:|---:|
| HIP 1 | 39.414 | 76.121 | 71.375 | 10.519 | 17.161 | 16.834 |
| CPU 1 | 39.164 | 75.629 | 70.922 | 10.792 | 17.659 | 17.326 |
| CPU 2 | 39.622 | 76.528 | 71.795 | 10.717 | 17.461 | 17.120 |
| HIP 2 | 37.779 | 72.969 | 68.479 | 10.154 | 16.581 | 16.264 |
| HIP 3 | 37.211 | 71.891 | 67.469 | 9.994 | 16.302 | 15.990 |
| CPU 3 | 36.796 | 71.089 | 66.724 | 10.781 | 17.706 | 17.379 |

## Longer ownership sensitivity

A second counterfactual keeps the same three held-apart starts and unknown-queue bounds, then lets each start continue to window exit. This grants all 613,803 pops at the three known starts and up to 261,829,333 more at the 3,410 unknowns. Only the first 1,204 pops at the known starts have demonstrated prefix retirement. Longer ownership also grants the whole exclusive window interval as accelerable forward work. The 3× unrestricted causal comparison from items 10/23 includes 8,321 starts across all phases and their late suffixes. [Start and refill constraints](device_ownership_budget_constraints.csv) · [Ownership assumptions](device_ownership_budget.md)

At 480, 1,024, 4,096, 16,384 and unbounded capacity the three selected windows require at least 1,277, 598, 148, 37 and zero refills respectively for uninterrupted ownership. Entering all unknowns would add 543,756, 254,002, 62,245, 14,360 and zero. Early handbacks or rekeys can cost more. The table gives whole-process floors in seconds, first with free integration, then with the observed host preparation charges applied at each capacity. Each charged value allows a different favorable subset of unknowns.

| Trial | Unrestricted causal free 3× | Selector free 3× to exit | Selector charged 3× at 480 | At 1,024 | At 4,096 | At 16,384 | Unbounded | Selector free instant to exit |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| HIP 1 | 56.721 | 88.452 | 113.930 | 113.806 | 102.622 | 94.300 | 91.743 | 75.786 |
| CPU 1 | 55.948 | 87.630 | 113.287 | 113.166 | 101.796 | 93.474 | 90.917 | 74.875 |
| CPU 2 | 56.328 | 88.338 | 114.050 | 113.929 | 102.510 | 94.184 | 91.627 | 75.554 |
| HIP 2 | 53.718 | 84.041 | 108.707 | 108.587 | 98.184 | 89.880 | 87.324 | 71.780 |
| HIP 3 | 52.864 | 82.794 | 106.992 | 106.872 | 96.914 | 88.626 | 86.069 | 70.769 |
| CPU 3 | 53.447 | 83.700 | 108.218 | 108.079 | 97.809 | 89.527 | 86.970 | 71.514 |

The join uses the same engine, trial, scope and capacity as the causal row in items 10/23. Each route contributes its own elapsed process time, phase targets and block-only credit. At 3×, the maximum saving at one entry is two thirds of its forward upper bound. Instant execution grants the full bound. The host sensitivity charges 1,056.5 µs per start and 177.6 µs per refill, using the observed gather-plus-encode minima from the older native handoff. Each mandatory held-apart start pays even when its ceiling cannot cover the charge. For each missing queue the charged floor takes whichever saves more, skipping it or entering and paying for its own refills. This gives the unknown selector perfect foresight. Real seed costs, transfer, synchronization and scalar retirement require native evidence. [Observed preparation costs](studypc-fused-bound-runs.csv)

The CSV holds six trials × two arms × six ownership models × three scopes. In prefix rows, held-apart pops are recorded retirements. In window rows they are hypothetical full-window counts. Unobserved starts, refills, pops and nanoseconds are upper endpoints with lower endpoint zero. All-pool nanoseconds lift the training cutoff and grant every candidate. The charged and free time columns are lower bounds on elapsed time under the stated model.

From this directory run `python3 -B seed_selector_budget.py` to rebuild the CSV. Run `python3 -B -m unittest test_seed_clock_coverage test_seed_selector_budget test_seed_edge_evidence device_ownership_budget_test test_whole_window_budget` to reproduce the selector, seed proposals, trial clocks, all ownership constraints and the joined scores. [Offline join](seed_selector_budget.py) · [Regression tests](test_seed_selector_budget.py)
