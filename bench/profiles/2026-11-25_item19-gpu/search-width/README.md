# How many forward A* expansions can run together on video?

The production forward search expanded 642,481,426 nodes on the captured video DSN. The router also counted 72,550,445 coarse and backward expansions, giving the control's 715,031,871. Each model counted every forward expansion in every phase. The final session had the control's canonical SHA-256, `4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7`.

| Consecutive expansions admitted together | Groups | Singleton groups | Steps with 32 lanes | Nodes per 32-lane step |
|---|---:|---:|---:|---:|
| Same popped priority | 214,052,911 | 154,341,182 | 220,133,498 | 2.92 |
| Same priority and no push of the node by this group | 368,815,598 | 301,263,828 | 371,529,471 | 1.73 |
| Any priority and no push of the node by this group | 167,116,418 | 133,871,024 | 177,667,488 | 3.62 |

The second row measures a batch that takes nodes already on the queue at one priority and stops before consuming a node improved within the batch. With the original expansion sequence and group boundaries, it offers just 1.73 expansions per step even if all 32 lanes cost the same as one. The third row allows lookahead across priorities. All three count steps with hindsight and omit conflicts between neighbor updates, different per-node work, synchronization and transfers. They do not predict GPU wall time. Other search orders and running multiple independent nets on the GPU are separate possibilities.

Run `python instrument.py <separate CPU source copy at cf53e5e>`, compile Release, and run from an empty directory using the [video capture's DSN and rule arguments](../video/README.md). Use one worker. The probe writes per-phase totals to [search-width.tsv](video.tsv) on normal process exit, including the partial route's exit code 2. It observes each true expansion, records nodes pushed since the start of each group, and ends groups at rekeys and window boundaries. The width 8, 16, 32 and 64 columns sum the ceiling of each group's size divided by the width. The Mac provided operation counts only.
