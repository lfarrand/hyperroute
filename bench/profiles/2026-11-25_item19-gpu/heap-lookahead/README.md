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
