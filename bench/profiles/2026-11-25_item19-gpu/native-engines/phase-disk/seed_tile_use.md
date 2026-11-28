# First-seed tile use and held-out tile selection · 28 November 2026

In the 24 sampled video windows, the 81-tile layout retired 7,471 expansions. Returned pops, offers and heuristic probes touched 160 of the 972 staged core tiles in negotiation and 178 of 972 in second chance, counting a tile separately at each entry. Rejected work touched seven additional negotiation tiles. A seed-directed layout increased the held-out negotiation address-prefix sum by 294 rows and reduced the second-chance sum by 99 at the same 81-tile budget. Those last two figures are offline coverage estimates.

## Which staged tiles can be identified?

These are the two existing M5 Max portable captures. Each contains the full and first-ring layouts and an independent scalar trace. The analysis pairs their identical initial packets and scalar rows. Each phase has twelve chronologically stratified first-seed windows, sampled from 6,048 eligible negotiation windows and 272 eligible second-chance windows. Each scalar trace extends to 1,024 expansions or the end of its window. The device proposal limit is 480 rows. [Cold inputs and first exits](m5-cold-seed-tiles.zip) · [Edge proposals, snapshots, validation and scalar traces](m5-seed-edge-demand.zip)

| Phase | Layout | Staged core / halo | Proposed / retired rows | Tiles in retired rows | Tiles in all proposed rows | Core tiles with a known access |
|---|---|---:|---:|---:|---:|---:|
| Negotiation | Full | 972 / 620 | 3,872 / 3,614 | 160 | 167 | 176 |
| Negotiation | Ring | 160 / 258 | 498 / 498 | 43 | 43 | 44 |
| Second chance | Full | 972 / 618 | 3,857 / 3,857 | 178 | 178 | 189 |
| Second chance | Ring | 142 / 248 | 435 / 435 | 43 | 43 | 51 |

The first two tile counts use the popped node, each offered destination and each heuristic probe. The populated label and site memo belong to the popped location, and each successful offer writes its destination label and pushes a key. All 48 proposal snapshots were reconstructed from the ordered writes. Every retired row and its probes matched the scalar trace. The final column also includes the minimum seed key, requested geometry destinations and each in-bounds planar neighbor the portable kernel reads for corridor membership on a completed row. The tile ID uses 8×8 cells in the board plane. Four layers share each spatial tile. [Per-window counts](seed_tile_use_runs.csv) · [Per-tile event counts](seed_tile_use_addresses.csv)

| Phase | Layout | Retired offers / probes | Suffix offers / probes | Retired / suffix geometry requests | Host checks / denials | Retired / suffix planar neighbor reads |
|---|---|---:|---:|---:|---:|---:|
| Negotiation | Full | 10,901 / 10,901 | 1,058 / 1,058 | 1,527 / 60 | 1,529 / 1 | 28,747 / 2,064 |
| Negotiation | Ring | 729 / 729 | 0 / 0 | 513 / 0 | 513 / 0 | 3,939 / 0 |
| Second chance | Full | 11,115 / 11,115 | 0 / 0 | 1,870 / 0 | 1,870 / 0 | 30,856 / 0 |
| Second chance | Ring | 746 / 746 | 0 / 0 | 561 / 0 | 561 / 0 | 3,480 / 0 |

The only denial came on full-layout negotiation window 4,956. Its 222 retired rows touched 12 tiles. The 258 rejected rows, including row 223, touched 17, of which seven were new. The host checked two of their 60 requested directions. On row 223 it allowed direction 0 from node 3,313,344, then denied direction 1 to node 3,316,790 in tile 52,057. The remaining 58 requests have no host validation in this proposal. The suffix describes actual speculative addresses. The independent scalar continuation supplies the addresses after rollback.

In the earlier cold capture both layouts stopped on first-row terminal geometry in all 24 windows. Each retained zero rows. The minimum key and the deterministic planar scan through the first requested direction identify 12 negotiation and 15 second-chance tile instances per layout, including 46 and 44 planar reads respectively. The edge capture used identical input and its first mask identifies the stopping direction in each case. In the edge capture all 24 ring proposals stopped at a tile boundary. The full layout had 14 boundary stops, nine 480-row limits and one empty queue, at second-chance window 20,316 after 348 rows.

These are lower bounds on tile use. The archive gives no per-address trace for occupancy halo reads, parent-chain walks, stale queue pops or the partial expansion at an edge-layout boundary. A staged tile outside the known set can still serve any such read. The counts cover search accesses after packet decoding. They cannot establish which input bytes could be dropped while preserving an executable prefix.

## Predicting spatial growth from the seed queue

The alternative starts with up to 40 distinct seed tiles in initial queue order. It extends a ray from the centroid of the lowest-priority-word group, pointing away from the centroid of the highest-word group. Each distinct cell in either group gets one vote across all layers. Both centroids use integer coordinates. Each step advances eight cells on the dominant axis and stops at the grid edge. Clipped Manhattan rings around the seeds and projected tiles fill the remaining budget. The zero-reach control reproduces the original full layout. Prediction uses only the packet dimensions and initial keys.

Within each phase the first six sampled windows select one reach. The objective sums the consecutive scalar rows from the start whose pop, every offer and every probe are in the directory, capped at 480 per window. Ties select the shorter reach. The final six windows score the frozen selection. All four candidate reaches use 81 tiles.

| Phase | Train reach 0 | Train reach 2 | Train reach 4 | Train reach 8 | Selected reach |
|---|---:|---:|---:|---:|---:|
| Negotiation | 1,878 | 1,886 | 1,733 | 2,044 | 8 |
| Second chance | 1,826 | 2,043 | 2,248 | 2,062 | 4 |

| Held-out phase | Layout | Capped consecutive rows | Pops inside / recorded | Offers inside / recorded |
|---|---|---:|---:|---:|
| Negotiation | Full | 1,994 | 4,134 / 5,390 | 13,603 / 19,881 |
| Negotiation | Ring | 314 | 1,250 / 5,390 | 2,114 / 19,881 |
| Negotiation | Reach 8 | 2,288 | 4,542 / 5,390 | 15,627 / 19,881 |
| Second chance | Full | 2,031 | 3,661 / 4,704 | 9,136 / 13,632 |
| Second chance | Ring | 190 | 1,468 / 4,704 | 2,654 / 13,632 |
| Second chance | Reach 4 | 1,932 | 3,816 / 4,704 | 10,099 / 13,632 |

Second-chance reach 4 covered 963 more individual offered destinations than the original layout, but window 20,830 encountered its first uncovered address after 67 rows, down from at least 480. Window 20,316 fell from all 348 rows to 334. Negotiation also had a loss at window 18,304, from 320 rows to 98. Coverage after the first missing address cannot extend an uninterrupted prefix. [All per-window scores](seed_tile_use_scores.csv)

Requiring every in-bounds planar corridor read as well leaves both held-out full and ray sums unchanged. It reduces the held-out second-chance ring sum from 190 to 174. Both scores are ceilings conditional on following the scalar sequence. An unobserved read, an external queue minimum or a geometry denial can end a proposal sooner. The two phases of this single board gave different outcomes. Actual retirement, handling of clipped reads and the cost on StudyPC require a routed candidate.

From this directory, `python3 seed_tile_use.py` rebuilds the three CSVs. `python3 -m unittest test_seed_tile_use test_seed_edge_evidence test_cold_seed_evidence` checks the tables, tile and layer boundaries, held-apart choices, rollback and the original archive audits. [Analysis](seed_tile_use.py) · [Regression tests](test_seed_tile_use.py)
