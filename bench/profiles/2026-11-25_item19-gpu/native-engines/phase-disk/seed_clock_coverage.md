# First-seed coverage on the original StudyPC video clocks

The full tile set retired 7,471 of the 1,880,676 expansions in the 24 captured windows (0.3973%). The first ring retired 933 (0.0496%). Both runs began at the first seed. On the original StudyPC windows, the clock gives a ceiling of 12.4164–13.9269 ms for the 12 negotiation prefixes together and 20.0777–22.2300 ms for the 12 second-chance prefixes together. These ranges describe the six trial-specific **upper bounds**. The measured lower bound for the work attributable to the pops is zero in every trial. [All 288 window, arm and trial joins](seed_clock_coverage.csv)

| Captured phase | Window pops | Full committed | Share | Ring committed | Share |
|---|---:|---:|---:|---:|---:|
| Negotiation | 599,896 | 3,614 | 0.6024% | 498 | 0.0830% |
| Second chance | 1,280,780 | 3,857 | 0.3011% | 435 | 0.0340% |

The replay checks the scalar expansion rows, offers, geometry requests and committed counts for each arm. For example, window 4,956 contributes 222 pops to the full arm after geometry rejected the next proposed row. The clock join then verifies all 22,410 ordered identities per trial, including phase, net, bounds and accepted count. Only the measured Windows intervals supply durations. The 24 IDs are chronological stratum midpoints in the four-layer, single-disk pool admitted by the previous-window placement rule. [Portable seed archive](m5-seed-edge-demand.zip) · [Windows clock archive](studypc-window-clocks.zip) · [Reader and fitting code](seed_clock_coverage.py)

## Clock bounds

Each sampled window qualifies for entry, so its eligible forward interval is the whole window minus time spent activating the coarse heuristic. For a long window we also subtract the exclusive suffix that starts on expansion 8,193. Every committed prefix fits before that boundary. For a short window the suffix is zero. The remainder includes seed setup, the prefix and later work up to the split or exit. Both arms retired at least one pop at every entry and both fit before the same split, so the resulting time ceilings coincide. The shorter ring prefix is contained within the longer full prefix on the same scalar run. Per-pop clocks would be needed to price the difference. [Clock boundaries](window_clock.py)

| Original trial, in run order | Negotiation eligible (ms) | Prefix upper (ms) | Upper share | Second chance eligible (ms) | Prefix upper (ms) | Upper share |
|---|---:|---:|---:|---:|---:|---:|
| HIP 1 | 79.9017 | 13.3988 | 16.77% | 252.6681 | 21.5772 | 8.54% |
| CPU 1 | 85.2122 | 13.6198 | 15.98% | 256.3123 | 22.2300 | 8.67% |
| CPU 2 | 84.8813 | 13.9269 | 16.41% | 263.1440 | 21.8631 | 8.31% |
| HIP 2 | 78.9356 | 12.8619 | 16.29% | 251.8828 | 20.0777 | 7.97% |
| HIP 3 | 78.1191 | 12.5948 | 16.12% | 250.7744 | 20.8436 | 8.31% |
| CPU 3 | 77.3244 | 12.4164 | 16.06% | 255.0763 | 21.2227 | 8.32% |

The denominator in this table is the exclusive forward time of the 12 captured windows in each phase. Relative to eligible time across the **whole phase** under the prior-net entry-or-suffix policy, the sampled prefix ceilings cover just 0.02045–0.02134% in negotiation and 0.18182–0.19731% in second chance. The CSV gives both denominators. At window 20,316 the full command retired all 348 pops. The exclusive whole-window clock there was 45.6–60.7 µs across the six trials. It contains setup and exit as well as the entire prefix. No trial records the elapsed time of those 348 pops alone.

## Chronological entry selector

The selector asks whether one entry is likely to retire at least 240 expansions, half of its 480-pop limit. This is a work-count target chosen for this screen. There is no measured break-even cost for these commands in the six reference runs. The prior-net rule first requires an earlier count above 8,192. It takes the last window with matching phase family, net and bounds, falling back to the latest same-net count in the family when exact history is absent. The secondary selector can use this prior count, the number of supplied seed keys (capped at 256) and the number of distinct seed-center tiles in the initial selection. The current window's eventual length, elapsed time and proposal outcomes are labels for evaluation.

Fit separately for each phase and arm on its first six captured entries. Freeze the rule before scoring the next six. Candidates are skip all, enter all and one threshold comparison on an entry fact. Thresholds come only from distinct training values. Maximize correct classifications, then prefer fewer starts. Further ties use the candidate order in the code. The six Windows trials repeat the clock measurement on the same ordered workloads and contribute no new training or test cases.

| Arm and phase | Frozen entry rule | Train correct / 6 | Test starts / 6 | Test TP / FP / FN / TN | Committed with selector / enter all |
|---|---|---:|---:|---|---:|
| Full negotiation | At least 256 supplied keys | 4 | 0 | 0 / 0 / 4 / 2 | 0 / 1,994 |
| Full second chance | Fewer than 256 supplied keys | 5 | 3 | 3 / 0 / 1 / 2 | 1,204 / 2,031 |
| Ring negotiation | Skip all | 6 | 0 | 0 / 0 / 0 / 6 | 0 / 314 |
| Ring second chance | Skip all | 6 | 0 | 0 / 0 / 0 / 6 | 0 / 174 |

| Held-apart phase | Full-arm decisions, in order (window and committed pops) |
|---|---|
| Negotiation | Skip 10,984 (480), 12,581 (466), 13,982 (156), 15,609 (480), 16,982 (92), 18,304 (320) |
| Second chance | Skip 20,271 (129), enter 20,316 (348), enter 20,361 (376), enter 20,404 (480), skip 20,830 (480), skip 21,004 (218) |

A short **window** means at most 8,192 pops, regardless of prefix yield. Five of the 24 prior-net long predictions were short. One (7,971) was in training. In held-apart negotiation the rule skipped the 270-pop window 16,982. In held-apart second chance it entered the complete 348-pop window 20,316 and skipped the 7,772-pop window 20,830 and the 260-pop window 21,004. Window 20,830 still sustained all 480 pops. Across the two full-arm holdouts the rule launched three commands and recovered 1,204 of the 4,025 available committed pops. Always entering would recover all 4,025 with 12 commands and classify eight of the twelve correctly, versus seven for the fitted selector. Every ring command yielded fewer than 240 pops. The full-arm rules chose opposite sides of the same seed-count threshold in the two phases.

## Outside the captures

The complete candidate pool has 6,048 negotiation and 272 second-chance windows. Its 6,036 and 260 unsampled windows include 777 and 69 short prior-net predictions, respectively. Of those unsampled windows, 3,269 and 141 occur after the sixth training capture of their phase. The queue features and committed outcomes of the unsampled windows are unknown. The frozen ring rule skips them all after fitting. For the full-arm rules the post-fit unsampled start counts lie between zero and 3,269 in negotiation and between zero and 141 in second chance. With a single 480-pop command per start, the corresponding covered-pop intervals are 0–1,556,255 and 0–63,164, obtained by summing each window's capped scalar count. These upper endpoints grant entry at every unknown queue and successful execution to the cap or window exit. No hidden entry is credited in the held-apart score.

Each gap record gives the half-open range of ranks between successive captures, including before the first and after the last. For each of the six trials it supplies the short-window count, eligible interval and exclusive pre-split time ceiling if every candidate entered. Across *all* unsampled ranks these one-command time ceilings range from 6.856 to 7.440 s in negotiation and 0.419 to 0.452 s in second chance. The lower bounds are zero. Windows outside the candidate pool never trigger this seed selector. Midpoint sampling supplies neither per-gap representative weights nor independent board replicates. A deployment decision needs actual yield and entry cost at additional seeds, especially in negotiation where the fitted rule missed all four high-yield holdouts. [All 156 trial and gap records](seed_clock_coverage_gaps.csv)

From this directory, run `python3 seed_clock_coverage.py` to regenerate both CSVs, then `python3 -m unittest test_seed_clock_coverage test_seed_edge_evidence` to check their contents, the source proposals and the held-apart counts.
