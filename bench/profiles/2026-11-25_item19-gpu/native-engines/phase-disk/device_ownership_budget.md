# Device ownership on video, work-plan items 10 and 23

Even with free starts and refills, accelerating all eligible forward work by 3× misses the 41.997 s process target on all three StudyPC HIP trials. Causal placement misses by 14.724, 11.721 and 10.867 s in trial order. Starting every window misses by 10.813, 8.040 and 7.260 s. Both half-phase targets fit at that speed with free integration. A larger command changes how many refills must be paid for. It cannot close a deficit that already exists with free refills. [Raw StudyPC clocks](studypc-window-clocks.zip) · [Corrected 480-pop model](studypc-whole-window-budget.md)

## Per-trial allowances

At 3×, the three slack columns give seconds available for **all** added costs. The required forward speed and throughput assume free starts and refills. The last column is the maximum spend per start when forward execution and refills are both free. The separate CSV includes all six HIP/CPU trials, both placements, all five capacities and all three target constraints. [180 individual constraints](device_ownership_budget_constraints.csv) · [60 joint envelopes](device_ownership_budget_joint.csv)

| HIP trial | Placement | Negotiation slack, s | Second-chance slack, s | Whole slack, s | Required forward speed | Required M accepted pops/s | Start-only limit, µs |
|---:|---|---:|---:|---:|---:|---:|---:|
| 1 | Causal | 3.686 | 0.630 | −14.724 | 6.199× | 44.191 | 1,659.3 |
| 2 | Causal | 3.613 | 0.612 | −11.721 | 5.240× | 38.859 | 1,886.9 |
| 3 | Causal | 3.576 | 0.606 | −10.867 | 5.022× | 37.843 | 1,937.6 |
| 1 | Every entry | 6.744 | 0.892 | −10.813 | 4.649× | 32.659 | 877.8 |
| 2 | Every entry | 6.480 | 0.863 | −8.040 | 4.136× | 30.273 | 947.0 |
| 3 | Every entry | 6.387 | 0.854 | −7.260 | 4.012× | 29.838 | 960.8 |

Causal placement starts 8,321 times and covers 610,127,224 accepted pops. Every-entry placement starts 22,410 times and covers 642,483,206. With the same start and refill costs in each phase and a common forward multiplier, the **whole process binds throughout the feasible region** on every trial. At the minimum free-handoff speed the budget for paid handoffs is zero. For any faster speed the whole-route line gives the joint cost trade-off. A phase-specific cost schedule can be evaluated by summing its charges in the containing phase and process separately. [Placement rule and raw clock reconciliation](whole_window_budget.py)

## Price of another refill

These refill-only ceilings (µs per refill) assume zero forward and start time. The three values are HIP trials 1, 2 and 3 in order. Charging a positive start cost reduces the refill allowance. The two intercepts cannot both be spent. The observed-host column applies 1,056.5 µs per start and 177.6 µs per refill and gives the forward speed then required by all three targets.

| Placement | Capacity, pops | Whole refills | Refill-only limits, µs | Required speed at observed host costs, HIP 1 / 2 / 3 |
|---|---:|---:|---|---|
| Causal | 480 | 1,266,966 | 10.9 / 12.4 / 12.7 | Infeasible in all three |
| Causal | 1,024 | 591,709 | 23.3 / 26.5 / 27.2 | Infeasible in all three |
| Causal | 4,096 | 144,971 | 95.2 / 108.3 / 111.2 | Infeasible in all three |
| Causal | 16,384 | 33,553 | 411.5 / 467.9 / 480.5 | Infeasible / 86.52× / 59.00× |
| Causal | Unbounded | 0 | No refills | 17.07× / 11.91× / 11.04× |
| Every entry | 480 | 1,328,389 | 14.8 / 16.0 / 16.2 | Infeasible in all three |
| Every entry | 1,024 | 618,456 | 31.8 / 34.3 / 34.8 | Infeasible in all three |
| Every entry | 4,096 | 149,760 | 131.4 / 141.7 / 143.8 | Infeasible in all three |
| Every entry | 16,384 | 34,076 | 577.3 / 622.8 / 631.9 | Infeasible in all three |
| Every entry | Unbounded | 0 | No refills | Infeasible in all three |

For causal placement at 16,384, paying those two observed costs leaves **−0.943, +0.951 and +1.372 s** for all eligible forward work. With every-entry placement, the starts alone exceed the whole budget by 4.004, 2.453 and 2.144 s. The assumed costs are the shortest gather-plus-encode observations in two samples of twelve real mid-search handoffs. Each is charged as a constant in this sensitivity calculation. A device-owned first-seed entry or resident refill would need its own complete charge, including transfers, execution, synchronization and retirement. [Fused host timings](studypc-fused-bound-runs.csv)

## Reproduction and interpretation

From this directory run the following commands using Python 3.10 or newer.

```sh
python3 -B device_ownership_budget.py
python3 -B -m unittest device_ownership_budget_test test_whole_window_budget
```

The reader reopens the raw one-worker, large-page, instrumented StudyPC journals, phase reports and window clocks, then matches the ordered identities and original activations. All clocks and placements come from the same trial. Causal placement uses prior windows of the same phase family to select an entry or begins after 8,192 accepted pops. Each selected window, including an empty one, pays one start. For a capacity of K and n selected pops, additional commands are max(0, floor((n − 1)/K)). Unbounded capacity gives zero refills. Earlier stops, insufficient state, geometry calls and rekeys can force more handoffs. The actual Radeon limit was 480. Larger capacities are hypothetical. [Offline model](device_ownership_budget.py) · [Regression tests](device_ownership_budget_test.py)

For each phase or process, let W be measured time, F eligible forward time and B disjoint block-only backward time. Assuming the block-only interval runs twice as fast, the zero-forward floor L is W − F − B/2. At forward speed v the slack is T − L − F/v. T is half that trial’s measured phase time for negotiation and second chance, and 41.997 s for the whole route. Whole-route accounting includes endgame, cleanup and measured time outside all windows. The cost pair (entry e, refill r), both in µs and nonnegative, must satisfy each inequality

```text
starts × e + refills × r ≤ 1,000,000 × (T − L − F/v).
```

At fixed costs, divide F by the seconds left after charging handoffs to obtain the required multiplier. Dividing covered accepted pops by the same seconds yields the effective throughput required over the full eligible interval. A negative allowance yields an empty cost region, even at zero cost. CSV blanks mark an infeasible intercept or an impossible rate. With positive work and exactly zero allowance the required rate is infinite. An infinite cost intercept means the count on that axis is zero. At each capacity the program checks that both whole-route axis limits lie within both phase limits at the free-handoff threshold and at zero forward time. Since each finite intercept is affine in inverse speed, the inequalities also hold between those endpoints. [Constraint coefficients and signed seconds](device_ownership_budget_constraints.csv)

These are optimistic ceilings for the identical video work in six archived diagnostic routes with the host available for ordinary use. A release speed claim would require end-to-end native clocks and correctness checks. The model grants simultaneous coverage of all selected forward work across phases and the separate 2× backward improvement, while retaining measured residual costs. [StudyPC clock boundaries and conditions](studypc-window-clocks.md)
