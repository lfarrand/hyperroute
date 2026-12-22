# Wave census for GPU research (2026-12-22)

This folder holds counts from the current router on two large boards.
[docs/GPU_VENDOR_FEATURES_RESEARCH.md](../../../docs/GPU_VENDOR_FEATURES_RESEARCH.md) uses them.

**This is not a speed record.** The runs were made on a MacBook Pro that was in use. It has an Apple M5 Max, 18 CPU cores, 128 GiB and macOS 27.3.
Speed is measured only on StudyPC. Use the counts and the ratios in one run. Do not compare the seconds with other records.

## What was run

- Source: `84e38ae1`. Build: `cmake -S . -B BUILD -DCMAKE_BUILD_TYPE=Release -DKR_NATIVE_GPU=ON`. The build made the `metal` module.
- `hr_gpu_check metal` reported: "All six native GPU batches matched the CPU bit for bit on Apple M5 Max".
- Boards: `polarfire-som` (14 layers) and `lpddr4-test-board` (8 layers) from [bench/corpus/large/](../../corpus/large/README.md).
- Preparation: `kicad_roundtrip.prepare` with the Python of KiCad 10.0.9. It removes tracks and pours and exports a DSN.
- Route: `hyperroute --input BOARD.dsn --output BOARD.ses --report BOARD.json --threads 14 --time-limit-s 90 --profile-nets`.
- Reduce: `python3 census.py census.json polarfire-som=polarfire.json lpddr4-test-board=lpddr4.json`.

| Board | Grid | Cells in all layers | Connections routed | Nets | Expansions | Searches | Time | Passes | Stopped at the time limit |
|---|---|---:|---:|---:|---:|---:|---:|---:|---|
| `polarfire-som` | 1215 × 885 × 14, 45.45 µm | 15.05 M | 1,549 of 1,677 | 481 | 1,804,878,252 | 39,707 | 94.25 s | 17 | yes |
| `lpddr4-test-board` | 1985 × 1625 × 8, 55.56 µm | 25.80 M | 1,328 of 1,331 | 325 | 314,149,273 | 34,273 | 30.84 s | 20 | no |

## Phases

"Worker use" is the sum of the busy time of all workers, divided by 14 times the phase time.
"Busiest worker" is the busy time of the one worker with the most work, as a share of the phase time.

| Board | Phase | Share of run | Waves | Mean nets per wave | Searches | Expansions | Worker use | Busiest worker |
|---|---|---:|---:|---:|---:|---:|---:|---:|
| `polarfire-som` | negotiation, pass 1 | 14.2% | 1 | 481.0 | 2,604 | 307.4 M | 0.33 | 1.00 |
| `polarfire-som` | negotiation, passes 2 to 7 | 21.5% | 24 | 90.4 | 14,221 | 591.9 M | 0.82 | 0.89 |
| `polarfire-som` | negotiation, passes 8 to 17 | 31.5% | 39 | 47.0 | 19,796 | 618.7 M | 0.54 | 0.81 |
| `polarfire-som` | second chance | 26.6% | 11 | 13.5 | 2,360 | 268.3 M | 0.31 | 0.48 |
| `polarfire-som` | endgame (serial) | 5.3% | 0 | | 726 | 18.6 M | | |
| `polarfire-som` | static build | 0.7% | | | | | | |
| `lpddr4-test-board` | negotiation, pass 1 | 1.5% | 1 | 325.0 | 2,130 | 18.9 M | 0.56 | 0.96 |
| `lpddr4-test-board` | negotiation, passes 2 to 6 | 18.8% | 20 | 38.4 | 9,116 | 133.7 M | 0.38 | 0.96 |
| `lpddr4-test-board` | negotiation, passes 7 to 20 | 36.0% | 92 | 2.4 | 16,732 | 87.7 M | 0.10 | 0.91 |
| `lpddr4-test-board` | layer-change reroute | 19.1% | 83 | 52.2 | 3,038 | 9.4 M | 0.39 | 0.44 |
| `lpddr4-test-board` | second chance | 13.0% | 5 | 3.2 | 187 | 26.3 M | 0.09 | 0.96 |
| `lpddr4-test-board` | static build | 1.5% | | | | | | |

All negotiation together: `polarfire-som` 63.34 s (67.2% of the run), 36,621 searches, 41,452 expansions per search, worker use 0.58.
`lpddr4-test-board` 17.36 s (56.3%), 27,978 searches, 8,585 expansions per search, worker use 0.21.

## Work counters

| Counter | `polarfire-som` | `lpddr4-test-board` |
|---|---:|---:|
| Exact edge checks | 53,593,655 | 3,869,269 |
| Edge cache lookups (misses) | 21,839,089 (1,382,119) | 12,905,873 (1,053,432) |
| Class disk lookups (misses) | 1,606,082,064 (12,817,332) | 0 |
| Class occupancy lookups (misses) | 1,593,643,433 (539,239,146) | 0 |
| Via checks | 299,682,477 | 70,470,704 |
| Stamps | 8,832 | 5,518 |

The router log of `polarfire-som` says "native GPU prices 0 batches". The log of `lpddr4-test-board` says "native GPU prices 747 batches, 115231 consumed".
The price module of item 19 was active in the two runs. A build without `KR_NATIVE_GPU` was not compared.

## What the counts show

1. A wave holds many nets. Pass 1 is one wave of 481 or 325 nets. Later waves of `polarfire-som` hold 38 to 108 nets.
   The item 19 record gave 1.00 to 1.82 nets in a batch for the router without `--wide-batch`.
2. A pass does not use all workers. One worker is busy for 81% to 100% of most negotiation phases.
   The other workers wait. The cause is not measured here. It can be one long search, one net with many connections or serial work between waves.
3. Passes 2 to 7 of `polarfire-som` are different. All 14 workers are busy there (worker use 0.82).
4. Search phases take more than 90% of the two runs. Static build takes 0.7% and 1.5%.

## What was not done

- No speed measurement. No StudyPC run.
- The routes were not imported into KiCad. No DRC was run on them.
- Each board was run one time. The time limit stopped `polarfire-som`, so its counts depend on the speed of this machine.
- The size of each wave is not in the report. The table gives the mean for each pass.
- The report has no list of the largest searches for these runs.

## Files

| File | Contents |
|---|---|
| [census.json](census.json) | Counts for each phase of the two runs. It has no path and no net name. |
| [census.py](census.py) | Makes `census.json` from two `--report` files. |
| [metal_probe.swift](metal_probe.swift), [metal_probe.txt](metal_probe.txt) | Metal capability probe and its output on the Apple M5 Max. |

SHA-256 of the inputs and outputs of the two runs:

| File | SHA-256 |
|---|---|
| `polarfire-som.dsn` | `1450dc4706e67d6c111ad719179536eaeee88b46f5014362bb0f60d4fba4cff9` |
| `lpddr4-test-board.dsn` | `69d57571ef9e3c186069df63d63f16d183d7dacb13456e34fd405847b29b7c91` |
| `polarfire-som.ses` | `c66a08fdc890178f266870bf8001cbaa7c4f1d19c30daacc8f08e9597e3bd3ed` |
| `lpddr4-test-board.ses` | `0e3f08d5909a568f711008fa86b18d935d62eb41fc64f3a25b3f5f644337fefc` |
