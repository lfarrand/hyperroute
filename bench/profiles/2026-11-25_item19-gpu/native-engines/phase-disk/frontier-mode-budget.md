# Which video search modes must a resident frontier cover?

On the three StudyPC Radeon clock trials, accelerating only the two specialised modes left negotiation 5.270 s short of half time and second chance 1.049 s short. Including the single-cell searches on the open grid gave negotiation 3.516 s for integration. Second chance had only 0.080 s left across the entire phase, even with block-grid backward search running twice as fast.

## Assumptions and coverage

The new Radeon audit selected a mode at entry to each search. All three boards reproduced the original ordered search traces and full logical reports. All 22,410 video windows matched the independent M4 mode records, and fresh KiCad imports reproduced the scalar results. The six window-clock runs used the dense-owner control and the same video. We joined by window ordinal, phase, net, bounds and accepted pop count. [Radeon checks and pins](studypc-search-modes-checks.zip) · [Fresh release imports](studypc-search-modes-kicad.json) · [Original time measurements](studypc-window-clocks.md)

We used the prior-net placement rule. A previous search over 8,192 accepted nodes predicts starting at entry. The rule uses the last search with matching bounds when available and the last search for that net in the same phase family otherwise. Other searches qualify after 8,192 accepted nodes. The eligible interval excludes nested backward work. For each trial and phase the signed allowance in seconds is two thirds of its covered forward time plus half its unambiguous block-grid backward time minus half its full phase time. This assumes 3× faster execution of the entire covered forward interval and 2× faster block-grid backward execution. Negotiation had zero block-grid time. A positive allowance must still pay for setup, data movement, synchronisation and return. [Placement rule and original checks](frontier-handoff.md) · [Reader](frontier_mode_budget.py)

| Video phase | Supported forward modes | Seconds left for integration, median [full range] |
|---|---|---:|
| Negotiation | Two existing specialisations | -5.270 [-5.530–-5.110] |
| Negotiation | Specialisations plus single-cell open grid | 3.516 [3.480–3.582] |
| Negotiation | All modes | 3.613 [3.576–3.686] |
| Second chance | Two existing specialisations | -1.049 [-1.093–-1.011] |
| Second chance | Specialisations plus single-cell open grid | 0.080 [0.076–0.083] |
| Second chance | All modes | 0.612 [0.606–0.630] |

## Cost of leaving one mode on the CPU

Each row excludes only the named mode and assumes 3× speed on the eligible forward interval of every other mode. The window counts and accepted pops are deterministic. Seconds are medians and full ranges over the three HIP trials. The wide group contains the nine-cell track footprint on this video. Soft open and hard open both use a single-cell footprint without a coarse corridor. Hard open also enforces the hard occupancy checks.

| Phase | Mode left on CPU | Windows | Eligible pops | Eligible forward seconds in this mode | Seconds left if omitted |
|---|---|---:|---:|---:|---:|
| Negotiation | soft corridor | 12,832 | 378,239,564 | 48.763 [48.151–50.827] | -28.895 [-30.198–-28.525] |
| Negotiation | soft open | 6,188 | 95,686,089 | 13.180 [12.885–13.668] | -5.173 [-5.426–-5.014] |
| Negotiation | wide, necked or dominance-counted | 205 | 973,256 | 0.146 [0.144–0.156] | 3.516 [3.480–3.582] |
| Second chance | penalised forbid | 158 | 40,624,593 | 8.261 [8.138–8.528] | -4.896 [-5.055–-4.819] |
| Second chance | hard open | 407 | 13,910,913 | 1.688 [1.636–1.763] | -0.514 [-0.545–-0.484] |
| Second chance | penalised corridor and forbid | 117 | 4,981,833 | 0.706 [0.698–0.723] | 0.141 [0.141–0.148] |
| Second chance | hard corridor | 445 | 856,834 | 0.095 [0.090–0.096] | 0.548 [0.547–0.566] |
| Second chance | wide, necked or dominance-counted | 23 | 15,549 | 0.002 [0.002–0.002] | 0.611 [0.605–0.629] |

For negotiation the initial device implementation needs both soft corridor and soft open under these assumptions. For second chance the penalised forbid and hard open searches are both necessary. Including the penalised searches that use both a corridor and a forbid map would recover about 0.47 s of additional integration time at 3×. The measured intervals include queue selection, legality, pricing, label updates and other work in each covered window. Timing the integrated release on StudyPC will show how much of that interval the device can actually replace.

## Original trials

Seconds from each instrumented control route. The last two columns are the calculated allowances for the two existing specialisations plus the open grid.

| Round | Engine | Negotiation | Second chance | Within-run sum | Whole route | Negotiation allowance | Second-chance allowance |
|---:|---|---:|---:|---:|---:|---:|---:|
| 1 | HIP | 78.829 | 21.038 | 99.866 | 120.513 | 3.582 | 0.083 |
| 1 | CPU | 78.328 | 21.585 | 99.913 | 119.915 | 3.736 | 0.121 |
| 2 | CPU | 79.244 | 21.434 | 100.678 | 120.712 | 3.782 | 0.079 |
| 2 | HIP | 75.558 | 20.308 | 95.866 | 114.984 | 3.516 | 0.076 |
| 3 | HIP | 74.422 | 19.989 | 94.411 | 113.189 | 3.480 | 0.080 |
| 3 | CPU | 73.593 | 21.562 | 95.155 | 114.747 | 3.579 | 0.175 |

The original sessions, reports, stderr hashes and timings are in the clock archive. The joined record retains the complete per-mode counts and signed allowances for every trial. [Raw clock routes](studypc-window-clocks.zip) · [Full joined record](studypc-frontier-mode-budget.json)
