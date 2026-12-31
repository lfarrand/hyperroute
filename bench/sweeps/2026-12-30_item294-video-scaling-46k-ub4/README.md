# Item 294. Scaling the video demo to 46,656 connections

ub-4 Linux — deterministic scaling, expansion, peak RSS memory, SHA-256 determinism, and phase-growth exponent record (descriptive Linux times only; exclusive StudyPC wall-clock timing to follow)

## Summary

All 18 runs across `1×`, `2×`, `4×`, `8×`, `16×`, and `32×` (`1,458` to `46,656`
connections) completed without early stops, verifier violations, or memory-limit
events under a 10 GiB swap-free cgroup cap on ub-4. Every scale passed both
repeat determinism (`4t A == 4t B`) and thread-count parity (`1t == 4t`) with
identical session SHA-256 digests, routed/open counts, vias, searches, and
expansions.

**Fastest-growing phase (`1×..32×`, `n = 6`):** `cleanup` has the largest
power-law exponent `α` on router seconds (`1t`: `α = 1.35046`, `R² = 0.9303`;
`4t`: `α = 1.24252`, `R² = 0.9079`), expansions (`α = 1.20600`, `R² = 0.9010`),
and searches (`α = 1.00150`, `R² = 0.9992`). On coarse expansions, the summed
`negotiate` phase has the largest exponent (`α = 1.02127`, `R² = 0.9858`).

## Measurements

The two four-thread runs use the same input as the single-thread run. Counts
come from the router. Seconds are the router's own elapsed time, with the
median of the two observations for four threads.

ub-4 Linux — deterministic scaling, expansion, peak RSS memory, SHA-256 determinism, and phase-growth exponent record (descriptive Linux times only; exclusive StudyPC wall-clock timing to follow)

| Tiles | Connections | Routed | Open | Vias | Expansions | 1t s | 4t s |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 1× | 1,458 | 1,434 | 24 | 927 | 1,003,230,893 | 513.61 | 259.11 |
| 2× | 2,916 | 2,774 | 142 | 2,338 | 3,036,097,101 | 1,664.62 | 905.95 |
| 4× | 5,832 | 5,650 | 182 | 4,808 | 5,638,682,057 | 3,051.79 | 1,462.90 |
| 8× | 11,664 | 11,197 | 467 | 10,761 | 8,849,250,835 | 5,444.47 | 2,368.28 |
| 16× | 23,328 | 22,502 | 826 | 21,950 | 12,769,073,709 | 9,111.89 | 3,575.02 |
| 32× | 46,656 | 44,996 | 1,660 | 43,095 | 15,352,000,246 | 10,174.50 | 4,135.06 |

## Peak resident memory

Each run starts a new process. The recorded peak is the larger of GNU time's
maximum RSS in KiB and the router's phase high-water marks, converted to MiB.
The default cell limit widens the grid pitch as the board grows, holding total
cells near 58.9M from `8×` through `32×`.

ub-4 Linux — deterministic scaling, expansion, peak RSS memory, SHA-256 determinism, and phase-growth exponent record (descriptive Linux times only; exclusive StudyPC wall-clock timing to follow)

| Tiles | Pitch µm | Cells | 1t MiB | 4t A MiB | 4t B MiB |
| --- | --- | --- | --- | --- | --- |
| 1× | 90.714 | 16,274,180 | 1,479.16 | 3,823.04 | 3,823.10 |
| 2× | 90.714 | 32,796,400 | 3,199.71 | 5,226.04 | 5,224.51 |
| 4× | 102.500 | 51,528,792 | 4,577.40 | 7,055.02 | 7,054.04 |
| 8× | 135.887 | 58,861,880 | 5,254.13 | 8,414.98 | 8,414.84 |
| 16× | 192.276 | 58,908,672 | 5,435.98 | 9,077.97 | 9,059.26 |
| 32× | 272.144 | 58,930,008 | 5,910.70 | 9,124.14 | 9,104.61 |

## Determinism

A pass requires equal session SHA-256, expansions, searches, routed and open
counts, vias, and commit hash. The digest covers the exact session bytes. KiCad
exported the inputs. No session import or KiCad DRC was run.

ub-4 Linux — deterministic scaling, expansion, peak RSS memory, SHA-256 determinism, and phase-growth exponent record (descriptive Linux times only; exclusive StudyPC wall-clock timing to follow)

| Tiles | 4t A = B | 1t = 4t | Session SHA-256 |
| --- | --- | --- | --- |
| 1× | Pass | Pass | `355cc5450a1dc9926e320e912fff4fad2b31cf2dfa72fc722e4034d4146679cd` |
| 2× | Pass | Pass | `e27daa4ef780e96a0af5097e7e19bec1c0824adf4c94e7a10f4ce99cc8dd518b` |
| 4× | Pass | Pass | `e7484147a79f52133279aeadb03ef156cb8e8690e81212317e9d354646fbe1ea` |
| 8× | Pass | Pass | `41f2d57b9158d33f1a7e2cdf4cd02a02288ff82eddfe5374ed03ea21b27de90d` |
| 16× | Pass | Pass | `200bfc373a4bf83d25b05481f0acff8e306e9e1c8a9e3ed237da9f0ef997d51a` |
| 32× | Pass | Pass | `34013be4d93c23c1739b6cddcaa4881f775c77acb7b042397d08b74e2369af35` |

## Growth

Each cell gives α / R² (sizes) for an ordinary least-squares fit of
`log(y) = log(C) + α log(N)` with N in connections. Each scale contributes
one median per thread count. Nonpositive values have no logarithm. A dash
means fewer than two positive points or undefined R² for a constant series.
Only phases present with positive measurements over the entire measured
range compete for the largest exponent. The fits describe these boards and
their changing grid pitch.

ub-4 Linux — deterministic scaling, expansion, peak RSS memory, SHA-256 determinism, and phase-growth exponent record (descriptive Linux times only; exclusive StudyPC wall-clock timing to follow)

| Threads | Router seconds | Peak MiB | Expansions |
| --- | --- | --- | --- |
| 1 | 0.84953 / 0.9357 (6) | 0.35673 / 0.7773 (6) | 0.75845 / 0.9235 (6) |
| 4 | 0.76051 / 0.9125 (6) | 0.25450 / 0.8834 (6) | 0.75845 / 0.9235 (6) |

Fastest-growing phases across all 6 scales (`1×..32×`, identical winner for `1t`
and `4t` on every metric):

- **Router seconds:** `cleanup` (`1t`: `α = 1.35046`, `R² = 0.9303`; `4t`: `α = 1.24252`, `R² = 0.9079`).
- **Expansions:** `cleanup` (`α = 1.20600`, `R² = 0.9010`).
- **Searches:** `cleanup` (`α = 1.00150`, `R² = 0.9992`).
- **Coarse expansions:** `negotiate` (`α = 1.02127`, `R² = 0.9858`).

ub-4 Linux — deterministic scaling, expansion, peak RSS memory, SHA-256 determinism, and phase-growth exponent record (descriptive Linux times only; exclusive StudyPC wall-clock timing to follow)

| Phase | 1t seconds | 4t seconds | Expansions | Searches | Coarse expansions |
| --- | --- | --- | --- | --- | --- |
| cleanup | 1.35046 / 0.9303 (6) | 1.24252 / 0.9079 (6) | 1.20600 / 0.9010 (6) | 1.00150 / 0.9992 (6) | 0.89549 / 0.8821 (6) |
| cleanup second chance | 0.86152 / 0.8136 (6) | 0.85411 / 0.8935 (6) | 0.77744 / 0.8074 (6) | 0.99545 / 0.9752 (6) | 0.72489 / 0.7228 (6) |
| endgame | 0.91402 / 0.7167 (6) | 0.87067 / 0.7716 (6) | 0.84504 / 0.7690 (6) | 0.93355 / 0.9926 (6) | 0.68153 / 0.8107 (6) |
| escape planning | 1.05662 / 0.9966 (6) | 1.01951 / 0.9996 (6) | — | — | — |
| export | 0.50508 / 0.8574 (6) | 0.49119 / 0.8039 (6) | — | — | — |
| finish escapes | 0.67664 / 0.9770 (6) | 0.66134 / 0.9669 (6) | — | — | — |
| layer-change reroute | -0.35339 / 0.5918 (6) | -0.23180 / 0.3136 (6) | -0.20258 / 0.8462 (6) | -0.04032 / 0.0890 (6) | -0.23906 / 0.9286 (6) |
| negotiate | 0.68084 / 0.9351 (6) | 0.56447 / 0.9234 (6) | 0.62056 / 0.9200 (6) | 0.94314 / 0.9971 (6) | 1.02127 / 0.9858 (6) |
| post-via recovery | — | — | — | — | — |
| repair | 0.16626 / 0.6722 (6) | 0.16345 / 0.7697 (6) | — | — | — |
| second chance | 0.83938 / 0.9165 (6) | 0.78299 / 0.9048 (6) | 0.82332 / 0.9292 (6) | 0.93577 / 0.9931 (6) | 0.64220 / 0.8239 (6) |
| setup | 1.11652 / 0.9582 (6) | 0.96550 / 0.9178 (6) | — | — | — |
| smoothing | 1.05062 / 0.9949 (6) | 1.05537 / 0.9950 (6) | — | — | — |
| static build | 0.55670 / 0.9209 (6) | 0.52907 / 0.9584 (6) | — | — | — |
| verify | 1.07681 / 0.9907 (6) | 1.05721 / 0.9986 (6) | — | — | — |
| via pair removal | 0.35004 / 0.4356 (6) | 0.35070 / 0.4437 (6) | 0.91612 / 0.8669 (6) | 0.95240 / 0.9553 (6) | 0.49777 / 0.4904 (6) |

[results.json](results.json) keeps every pass and its counters. The fits sum
numbered negotiation passes per route. Expansions, searches, and coarse
expansions are identical between `1t` and `4t` at every scale. The record also
stores via-attempt totals by mode and outcome; per-net traces stay in the
temporary router reports.

## Reproduce

ub-4 runs Ubuntu 26.04.1 LTS, Linux 7.0.0-56-generic x86-64, on a four-core
Intel N100 with 15,610,856 KiB physical memory. GCC 15.2.0 built commit
`2829a362f608ff4308aba81e9cd347aa33ee9af8` in Release mode with
`-O3 -DNDEBUG -ffp-contract=off`. The scope limits the entire serial sweep
to 10 GiB with no swap. Ordinary pages, default routing budgets, no time limit.

KiCad 10.0.9 with pcbnew exported the original demo and five synthetic boards
after stripping tracks, vias and pours. Both source files match the tiler's
pins. The 32× layout extends its serpentine sequence to four columns and
eight rows. The router checks the connection count with `--estimate` before
routing. Project rule flags and canonical DSN hashes are in each record.
This revision writes JSON via `--report`.

From the pinned checkout with the study tool present, use an unused work
directory. The CLI combines the preparation and measurement steps.

```sh
cmake -S . -B /tmp/hr294-build -G Ninja -DCMAKE_BUILD_TYPE=Release -DKR_BUILD_GUI=OFF
cmake --build /tmp/hr294-build --target hyperroute --parallel 4
systemd-run --user --scope -p MemoryMax=10G -p MemorySwapMax=0 \
  python3 tools/scale_46k_study.py --router /tmp/hr294-build/hyperroute \
  --video /usr/share/kicad/demos/video --work /tmp/hr294-work/replay --threads 4 \
  --label 'ub-4 Linux — deterministic scaling, expansion, peak RSS memory, SHA-256 determinism, and phase-growth exponent record (descriptive Linux times only; exclusive StudyPC wall-clock timing to follow)'
python3 -m unittest tests/python/test_scale_46k_study.py
```

For StudyPC, use KiCad's Python and the local executable, demo and work paths.
Omit the Linux scope and use the PC's logical processor count. A speed claim
still requires the exclusive PC timing protocol in the benchmark guide.
