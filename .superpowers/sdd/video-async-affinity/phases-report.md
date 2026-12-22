# Video phase timings under normal Windows scheduling

Round 6 finished 40.212 s earlier than round 1. Negotiation accounted for 26.662 s (66.3%) and second chance for 7.146 s (17.8%). The same two groups led when either endpoint moved by one round.

## First and last rounds

The difference is round 1 minus round 6. A positive value means round 6 took less time. Shares use the full wall difference.

| Group | Round 1 (s) | Round 6 (s) | Difference (s) | Share of wall difference |
| --- | ---: | ---: | ---: | ---: |
| Negotiate | 101.717 | 75.055 | +26.662 | 66.3% |
| Second chance | 29.601 | 22.455 | +7.146 | 17.8% |
| Endgame | 13.603 | 10.242 | +3.361 | 8.4% |
| Cleanup | 13.424 | 11.153 | +2.272 | 5.6% |
| Static build | 1.051 | 0.577 | +0.474 | 1.2% |
| Outside phases | 0.627 | 0.331 | +0.296 | 0.7% |
| Other phases | 0.104 | 0.101 | +0.002 | 0.0% |
| Wall | 160.127 | 119.914 | +40.212 | 100% |

Cleanup includes cleanup second chance. Other phases include setup, repair, export, smoothing and verify. Outside phases equals harness wall time minus the sum of the 25 phase timers. The timed phases account for 39.917 s of the difference. The remaining 0.296 s came from outside those timers.

## Negotiation passes

All 15 passes took less time in round 6. Passes 7, 4 and 5 together account for 10.759 s, or 40.4% of the negotiation difference.

| Pass | Round 1 (s) | Round 6 (s) | Difference (s) |
| --- | ---: | ---: | ---: |
| 7 | 9.133 | 5.033 | +4.100 |
| 4 | 9.143 | 5.267 | +3.875 |
| 5 | 8.162 | 5.379 | +2.783 |
| 6 | 7.093 | 5.032 | +2.061 |
| 12 | 6.940 | 5.034 | +1.906 |
| 8 | 6.801 | 4.950 | +1.850 |
| 10 | 6.760 | 5.093 | +1.667 |
| 11 | 6.485 | 4.967 | +1.518 |
| 13 | 6.145 | 4.903 | +1.242 |
| 3 | 6.752 | 5.614 | +1.137 |
| 15 | 6.204 | 5.108 | +1.096 |
| 9 | 6.009 | 4.945 | +1.064 |
| 14 | 6.081 | 5.086 | +0.994 |
| 1 | 3.584 | 2.774 | +0.810 |
| 2 | 6.427 | 5.871 | +0.557 |

## All six normal rounds

| Group (seconds) | Round 1 | Round 2 | Round 3 | Round 4 | Round 5 | Round 6 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Negotiate | 101.717 | 85.856 | 78.429 | 78.888 | 76.548 | 75.055 |
| Second chance | 29.601 | 28.356 | 23.333 | 22.817 | 22.649 | 22.455 |
| Endgame | 13.603 | 12.765 | 10.185 | 10.301 | 9.906 | 10.242 |
| Cleanup | 13.424 | 12.599 | 11.061 | 10.768 | 10.389 | 11.153 |
| Static build | 1.051 | 0.577 | 0.580 | 1.348 | 0.771 | 0.577 |
| Other phases | 0.104 | 0.111 | 0.103 | 0.100 | 0.101 | 0.101 |
| Outside phases | 0.627 | 5.355 | 0.326 | 0.280 | 0.286 | 0.331 |
| Phase sum | 159.500 | 140.264 | 123.692 | 124.223 | 120.363 | 119.583 |
| Wall | 160.127 | 145.619 | 124.019 | 124.503 | 120.649 | 119.914 |

Wall time fell 36.108 s by round 3. Rounds 3–6 stayed within 4.589 s of one another. Negotiation took slightly longer in round 4 than round 3. Outside the phase timers, round 2 took 5.355 s. The other rounds took 0.280–0.627 s. These records do not identify what used that time.

## Endpoint sensitivity

| Earlier to later round | Wall difference (s) | Negotiation (s) | Negotiation share | Second chance (s) | Outside phases (s) |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1 to 6 | +40.212 | +26.662 | 66.3% | +7.146 | +0.296 |
| 1 to 5 | +39.478 | +25.170 | 63.8% | +6.952 | +0.341 |
| 2 to 6 | +25.705 | +10.801 | 42.0% | +5.901 | +5.024 |
| 2 to 5 | +24.971 | +9.308 | 37.3% | +5.708 | +5.069 |
| 3 to 6 | +4.104 | +3.374 | 82.2% | +0.878 | -0.005 |

Moving the last endpoint to round 5 keeps the negotiation share near two thirds. Starting at round 2 drops it to 42.0% against round 6. Round 2 also contributes 5.024 s outside the timers to that comparison. The endpoint choice affects the size of each contribution. These six normal runs cannot establish an effect of CPU affinity or a cause for the timing changes.

## Source and checks

Read the 18 session paths in the run index and opened the sibling video.json for each. The timing tables use the six records with policy free, in block order. The index supplies wall seconds and the phase reports supply phase seconds. [Run index](../../../bench/gridless_rt/video_async_pin_repeat_results.json)

All 18 reports have the same 25 phase names, expansion counts and search counts in order. Each run reports 715,031,871 expansions and 37,011 searches. All 18 session files have the reference length of 245,191 bytes and SHA-256 hash `761edb859a2be6ebb4feb2c9aa25e20dea3a35a2d956152fe475c6d3b34f4569`. In each normal run the phase sum agrees with the router’s total seconds within 0.0005 s. Calculations use the saved precision, then round for display.

