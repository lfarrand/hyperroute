# Earlier issue of known next-net work on video

The archived CPU producer covered second chance only. Its best observed ready-unit set could cover at most **2.288–2.433 s** of selected exclusive suffix time in the six scalar reference clocks. Halving second chance needs **6.436–7.059 s** after the existing 2× block-grid credit. If every unit eventually demanded had finished in advance, the corresponding ceiling rises to **7.927–8.911 s**. That leaves room for earlier issue to matter within second chance. Even granting that entire ceiling, the other selected suffixes still need **8.66–15.03×** execution speed to meet the 41.997 s process target with free integration. These are bounds on the four-mode selector at pop 8,193, with CPU prefixes. [Reader](seed_deep_lookahead.py) · [Selector and assumptions](seed_deep_selection.md)

## What was ready at demand

Both arms used two routing threads. Speculation widths 2 and 8 created one and seven separate replicas and set the lookahead to two and fourteen predicted units respectively. Each run eventually reused the same 190 descriptors and 79,468,512 expansions. The third numeric column counts only expansions in completed, demanded, accepted units. The last column maps those units to possible scalar windows by logical work, as described below. [Six raw StudyPC journals](../../parallel-paths/studypc-width-diagnostics.zip) · [Original scheduler comparison](../../parallel-paths/README.md)

| Replicas / horizon | Trial | Ready units / accepted expansions ready | Selected second-chance windows in ready units, lower–upper |
|---|---:|---:|---:|
| 1 / 2 | 1 | 23 / 1,249,190 | 1–1 |
| 1 / 2 | 2 | 21 / 137,547 | 0–0 |
| 1 / 2 | 3 | 20 / 137,352 | 0–0 |
| 7 / 14 | 1 | 139 / 26,427,163 | 90–105 |
| 7 / 14 | 2 | 142 / 27,763,304 | 94–109 |
| 7 / 14 | 3 | 133 / 25,777,859 | 82–95 |

At **fixed seven replicas**, net 238 pass 3 was ready after 387.529 ms of issue-to-demand lead and active after both 400.620 and 602.566 ms. It supplied 622,080 accepted expansions and contains selected penalised-forbid windows 20,201 and 20,203. Of the 190 descriptors, 14 changed readiness across the three seven-replica rounds and six were unfinished with longer lead than a ready observation. The one-replica counts were three and one. At net 332 pass 3, the one replica did finish with 457.473 ms of lead and was active with 424.030 and 422.910 ms. The archive varies elapsed lead within a fixed crew. It has no controlled change of the configured issue distance with that crew held fixed. Queue delay, copying and execution share the lead interval.

Net 326 pass 2 illustrates what the two wider settings together achieved. It was active with 1.037–1.078 ms of lead in all one-replica runs, then ready with 1.904–2.306 s of lead in all seven-replica runs. Its six selected windows are the even ordinals 20,380 through 20,390. The wider journal issued this descriptor twice in each run. Only the second occurrence reached demand. A lookup by net and pass alone would count the discarded issue too. In contrast the resident correctness fixture, window **19,903** on net 331, had **zero issues** at either width. Its reproduced search generation identifies the local labels only. [Producer fields and sampling point](../../parallel-paths/trace_predictions.py) · [Window fixture](seed_adaptive_crossing.md)

## Which crossings can be attributed

The 4,701 soft-corridor and 1,575 soft-open negotiation windows had no next-net producer in these traces. Nor did 144 hard-open endgame or 224 hard-open cleanup windows. Of the 222 selected second-chance windows, the logical counts force 178 into a unique demanded pass, allow another 24 in a demanded or unobserved pass, and exclude 20 from all demanded units.

| Second-chance mode | Unique demanded pass | Ambiguous demand membership | Outside demanded units |
|---|---:|---:|---:|
| Penalised forbid | 117 | 14 | 8 |
| Hard open | 61 | 10 | 12 |

The attribution assumes the recorded deterministic scalar window sequence for the same route. All six crew runs match its DSN digest, canonical session digest, total work and second-chance work, with zero replay mismatches. For each net, passes 0 then 1 serve hard windows, and passes 2 then 3 serve penalised windows. Enumerate every split within each pair, allowing either pass to have zero windows. A demanded pass must fit all its fine pops and nested backward expansions inside its accepted work. Across the phase, 556,205 additional expansions remain outside these measured windows and activations. Reject a split if its unexplained accepted work plus the minimum required by the other nets exceeds that residual. A window counts toward the lower bound when every surviving assignment places it in a ready unit. For an upper bound, include it whenever any such assignment does. Different windows' upper bounds may use different assignments. [Scalar modes and stage counts](clock_modes.py) · [Pass order and invalidation](../../../../../src/router_endgame.cpp) · [Ordered replay](../../../../../src/router_speculate.cpp)

**Zero of the 6,866 crossings has a complete version-and-deadline join.** The journal records a unit's observation index by issue order, descriptor, relative lead, status at demand, and accepted calls and work. The router invalidates pending work on a commit and validates replay in order. The journals omit the issue and synced board revision, issue-side master ordinal, worker start and finish instants, demand/retirement instants on the same timeline, and a unit-to-window/call identifier at the crossing. The 178 unique structural memberships can inherit a whole unit's observed readiness under the common-route assumption. They cannot establish when a versioned GPU suffix would finish. No deadline credit is assigned for unfinished work or hindsight selection.

## Six original qualification clocks

All values except the final multiplier are seconds. Each second-chance ceiling sums that reference trial's exclusive suffix clocks for structurally eligible windows. “Observed ready” takes the largest such sum for any one of the six observed readiness sets. “All demanded” relaxes readiness for every accepted descriptor. Both ignore integration and contention. No elapsed time from a crew run enters the arithmetic. The required saving is half that trial's second-chance time less its block-grid credit. [Exclusive window clocks](seed_deep_transfer_windows.csv) · [Original phase and process targets](seed_deep_ownership.csv)

| Reference | Negotiation miss at 3× suffix speed | Second-chance saving required | Observed ready ceiling | All demanded ceiling | Whole floor with free second chance and 3× other suffixes | Remaining suffix speed needed with all demanded suffixes hidden |
|---|---:|---:|---:|---:|---:|---:|
| HIP 1 | 1.387 | 6.778 | 2.381 | 8.332 | 52.281 | 15.03× |
| CPU 1 | 1.201 | 7.001 | 2.433 | 8.617 | 51.241 | 12.56× |
| CPU 2 | 1.184 | 6.877 | 2.428 | 8.404 | 51.680 | 13.27× |
| HIP 2 | 1.203 | 6.556 | 2.351 | 8.086 | 49.346 | 9.52× |
| HIP 3 | 1.155 | 6.436 | 2.288 | 7.927 | 48.558 | 8.66× |
| CPU 3 | 1.000 | 7.059 | 2.406 | 8.911 | 48.426 | 8.94× |

The whole-floor column grants **the entire second-chance phase zero elapsed time**, 2× speed for block-only work outside that phase, and 3× speed for the selected exclusive suffixes outside it. Every floor exceeds 41.997 s. The final column instead grants zero cost only to the possibly demanded suffixes, and 2× block-only speed across the route. It divides the remaining selected suffix time by the trial's allowance for all suffix execution and integration. Both scenarios preserve CPU prefixes outside the intervals they give away.

Run `python3 -B seed_deep_lookahead.py` here for both tables and the fixed-crew comparisons. Add `--windows` for all 222 ordinals and their possible and demanded pass numbers. The inputs are archived video traces. No board was routed.
