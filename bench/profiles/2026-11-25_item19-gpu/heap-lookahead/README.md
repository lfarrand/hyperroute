# Can the GPU prepare upcoming A* expansions in advance?

During one complete video route, the observer took a copy of the live CPU heap at the first accepted fine-search pop and every 8,191 accepted pops thereafter. It inspected the lowest-priority entries, omitting the current node, already-expanded nodes and duplicates. At each of the next 64 accepted pops **in the same search window**, it checked whether the popped node was in the snapshot and whether its heap key, cost bits, parent, incoming direction and distance since a via still matched. The CPU continued routing from its original heap.

Sampling covered all 642,481,426 fine expansions, with 78,438 snapshots and 5,015,397 subsequent pops observed. The canonical session, 715,031,871 total expansions, 37,011 searches and 1,347/1,458 connections matched the control. The table gives the fraction of observed pops with all recorded fields still matching. Each column limits how far into the current heap the predictor could look. [Counts by routing mode and lag](video.csv)

| Future pop positions | Observed pops | First 8 candidates | First 32 | First 64 | First 128 |
|---|---:|---:|---:|---:|---:|
| 1–8 | 627,444 | 73.0% | 73.0% | 73.0% | 73.0% |
| 9–16 | 627,296 | 6.5% | 71.2% | 71.2% | 71.2% |
| 17–32 | 1,254,149 | 2.9% | 69.8% | 69.8% | 69.8% |
| 33–64 | 2,506,508 | 1.1% | 9.3% | 67.9% | 67.9% |

The first 64 entries predicted matching labels for 67.9% of pops 33–64 positions later. This permits preparing path-independent work for several future pops while the CPU retains its heap order. A label match alone cannot authorize a relaxation. A neighbour's best cost or an ancestor affecting via spacing may have changed, and the CPU must still apply its original checks in order. The coverage also includes terminal pops which require no neighbour work. The stencil around the current node and first eight candidates (their same-layer 3×3 neighbourhoods) contained 81.2% of the next eight pops, falling to 4.7% at positions 33–64.

This experiment measures predictability on one board, in operation counts. It supplies no GPU latency or router speed measurement. A live implementation must pay to extract candidates, share board state, dispatch and make results available before the CPU needs them. Wider snapshots test how much coverage survives over longer dispatch lead times.

To reproduce, run `instrument.py <isolated-cf53e5e-source>`, build that source in Release, and route the [video input](../video/README.md) with one worker and the original rules. Set `HR_LOOKAHEAD_CSV` to the output filename. The instrument only supports one non-speculating worker. Compile `check.cpp` as C++20 with the router's `src` include directory for the duplicate, stale-entry, changed-label and window-boundary checks. CSV sample and issued counts repeat across lag bands. Each observed count repeats across candidate widths. The ordinary, penalised and hard rows correspond to the flags at the time of the snapshot.

## Longer lead times

A second complete route sampled the same heap positions, increasing both the snapshot and observation horizon to 1,024 entries. The copper, searches and expansions matched again. In each routing mode the first 64 observations at width 64 reproduced every overlapping count from the shorter experiment. [Wide snapshot counts](video-wide.csv)

| Future pop positions | Observed pops | First 64 candidates | First 256 | First 512 | First 1,024 |
|---|---:|---:|---:|---:|---:|
| 1–64 | 5,015,397 | 69.5% | 69.5% | 69.5% | 69.5% |
| 65–256 | 14,985,368 | 5.8% | 62.2% | 62.2% | 62.2% |
| 257–512 | 19,866,815 | 1.1% | 13.7% | 54.7% | 54.7% |
| 513–1,024 | 39,409,620 | 0.4% | 3.4% | 14.7% | 46.3% |

To reproduce this capture, add `-DKR_LOOKAHEAD_WIDE` to the instrumented C++ compiler flags. A deeper snapshot offers more time to overlap a GPU dispatch. It also prepares more candidates that the search may never use. These observations count matching labels before considering the costs of extracting the snapshot, gathering inputs and validating individual neighbour updates.
