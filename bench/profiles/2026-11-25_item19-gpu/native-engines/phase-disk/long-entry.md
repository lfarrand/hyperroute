# Starting four long negotiation searches on Metal

The M4 Pro router selected the first eligible graph in each of four layer-cell size bands at search entry. It required the preceding negotiation window with the same net and clipped bounds to have exceeded 8,192 pops. This screen covers four-layer, fixed-heuristic, single-cell-track searches without necking. The selector used only completed earlier windows and present search parameters. All four selections occurred in negotiation pass 2.

| Window | Net | Layer-cells | Seeds | Graph input bytes | Accepted pops | Path nodes | Touched window edge |
|---:|---:|---:|---:|---:|---:|---:|---|
| 1,477 | 46 | 352,704 | 1,108 | 5,652,584 | 17,094 | 144 | no |
| 1,517 | 317 | 132,512 | 263 | 2,122,752 | 27,984 | 79 | no |
| 1,646 | 530 | 127,776 | 284 | 2,047,144 | 73,336 | 431 | yes |
| 2,412 | 177 | 65,340 | 132 | 1,046,952 | 42,691 | 239 | yes |

The integrated router formed each weighted graph from the live occupancy, history, costs and project rules. The graph and seeds were the only search inputs to the existing strict Metal kernel. After the dispatch, the CPU consumed the recovered path, edge result and expansion count and continued routing. The audit translated each returned key from window-local to board numbering before checking its SHA-256 against the original live trace. Across the four live dispatches, all 161,105 accepted keys, four path lengths and edge flags agreed with the independent CPU captures. The separate Metal replays compared all 893 path nodes. The complete video session, expansions, phase work and every one of the 22,410 ordered window digests matched the independent reference. A fresh KiCad 10.0.8 import on the original stripped board also reproduced 1,347 routed connections and zero new violations. [KiCad connectivity, DRC and copper](m4-long-entry-live-kicad.json) [Live route, logs, source and image pins](m4-long-entry-live.zip) · [Router integration](long_entry_live.py) · [Metal host code](entry_metal.mm)

## Additional work during graph preparation

| Non-time work counter | Scalar video | Integrated video | Additional calls |
|---|---:|---:|---:|
| exact_edge_checks | 2,929,006 | 2,950,859 | 21,853 |
| edge_cache_lookups | 31,841,761 | 31,948,777 | 107,016 |
| edge_cache_misses | 1,867,939 | 1,914,837 | 46,898 |
| via_checks | 355,590,013 | 355,705,855 | 115,842 |

These four fields fail the strict work-equivalence gate. Every other non-time logical field matched. Preparing all cells in a clipped window asks for legality and costs even at cells the search never reaches. The four graph inputs contained 10,869,432 bytes before staging. The candidate needs on-demand access to the original pricing and legality state, or another way to avoid these extra queries. This is a correctness result on the M4. The separate StudyPC frozen screen measures the CPU, resident Radeon and upload-inclusive Radeon costs of these exact graphs. Six StudyPC whole-route diagnostic runs measured the original integrated windows. [Window clocks](studypc-window-clocks.md) Neither screen times an integrated HIP replacement. [Radeon replay driver](after-chance-tiles.ps1) · [Trial and audit checks](long_entry_screen.py)

## Independent graph and path checks

The first capture saved windows 1,477 and 1,517, then stopped at window 1,640 because its track disk covered several cells. Both completed files and the failed process log are preserved. A separate full route applied the eligibility check at entry, saved windows 1,646 and 2,412 and reused the original files for the two larger bands. The Metal checker reopened all four independent CPU paths, edge flags, counts and full key streams. The graph-capture route also increased its four work counters, archived beside the scalar values. [Original graphs, device outputs, per-window checks, failed attempt and complete capture route](m4-long-entry-replay.zip) · [Key translation and validation](entry_evidence.py)

## How much of the prepared graph did the GPU read?

The strict M4 Pro Metal kernel recorded which input fields it read at least once at each layer-cell. The audit distinguished outgoing flags at a popped node from a destination-layer passability test. Both occupy the same 32-bit flag word. Across the four pass-2 searches, the host prepared 2,713,328 graph words. The GPU read 663,176 distinct words (24.44%). The table counts logical words, regardless of how often they were read or which cache lines the hardware fetched.

| Window | Layer-cells | Cells with any read | Flag words | Heuristics | Track costs | Via costs | Share of prepared words read |
|---:|---:|---:|---:|---:|---:|---:|---:|
| 1,477 | 352,704 | 24,589 | 21,961 | 24,589 | 18,596 | 17,148 | 5.83% |
| 1,517 | 132,512 | 33,296 | 32,208 | 33,296 | 29,550 | 16,251 | 21.00% |
| 1,646 | 127,776 | 81,679 | 80,159 | 81,679 | 75,607 | 31,628 | 52.65% |
| 2,412 | 65,340 | 55,379 | 54,919 | 55,379 | 44,147 | 46,059 | 76.72% |

Each source-flag mask matched the set of actually popped nodes. As a separate check, we replaced every unread floating-point field with a NaN and flipped every unused flag word. For a cell read only as a via destination, we preserved its passability bit and flipped the others. The original, uninstrumented Metal kernel on the four altered graphs reproduced every ordered key, path node, edge result and touched-node bitmap. Both runs checked all four streams against the original live video.

The largest window read only 5.83% of its prepared words. A next candidate could keep board state on the device and evaluate the original legality and pricing predicates as each expansion requests them. It must preserve the scalar cache and predicate semantics, and its timing must include uploading changes between searches. These four measured footprints vary substantially and cover negotiation pass 2 only. They give no elapsed-time estimate for second chance or whole video. [Raw device masks, altered graphs, both replay outputs and pins](m4-entry-graph-reads.zip) · [Instrumentation](entry_graph_reads.py) · [Independent mask and perturbation checks](graph_read_counts.py)

Across seven StudyPC rounds per window and mode, repeat Radeon resident medians ranged from 121.078 to 341.719 ms. The same four original negotiation windows took 1.676 to 7.449 ms inside the clocked HIP route. All four comparisons had separated ranges. Preloading the graph still left the single-wave ordered expansion far outside the integration budget. [84 frozen replay processes, comparisons to the original window ordinals and full ranges](studypc-long-entry-replay.md)
