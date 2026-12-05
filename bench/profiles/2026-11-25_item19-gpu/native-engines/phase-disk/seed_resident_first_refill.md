# One tile supplied inside an interrupted first-seed expansion

On the 24 coupled first-seed video windows, seven exact tile replies extended the scalar-certified prefix from 12,137 to 12,730 rows. Four negotiation windows gained 557 rows and three second-chance windows gained 36. Window 20,316 reached the scalar window exit. The other six resumed runs reached another missing neighbor. This is a portable correctness result from the original captures. Native execution, synchronization cost and route speed remain unmeasured. [All 24 windows](seed_resident_first_refill.csv)

## What changed from the published two-handoff experiments

The paired field-reuse experiment let the host perform one scalar expansion and gather another entry. The later Metal experiment retained a live queue, inspected its minimum before removing it, and supplied a tile with a planar border. The independent 24-entry screen used that clean exit at pop 8,193 and added 17 negotiation and 562 second-chance pops. Here the coupled command starts at the first seed. The key has already left the heap, the current label has its expanded bit set and some directions may have produced writes before the first missing neighbor. The captured coupled entry keeps its original seed keys, external floor and occupancy halo. Exactly one 8×8 core tile can arrive afterward. [Paired entries](live-patch-frontier.md#retaining-fields-across-one-scalar-fallback-expansion) · [Clean minimum handoff](live-patch-frontier.md#resuming-the-forward-queue-at-its-first-exterior-minimum) · [24-entry screen](live-patch-frontier.md#one-refill-on-24-independently-selected-video-entries) · [First-seed long control](seed_coupled_long_prefix.md)

| Window | Certified before | Added rows | Added offers | Final boundary |
|---:|---:|---:|---:|---|
| 9,576 | 295 | 265 | 992 | Neighbor tile |
| 10,984 | 597 | 63 | 260 | Neighbor tile |
| 15,609 | 877 | 66 | 238 | Neighbor tile |
| 18,304 | 98 | 163 | 338 | Neighbor tile |
| 20,128 | 110 | 13 | 79 | Neighbor tile |
| 20,316 | 334 | 14 | 20 | Empty queue at row 348 |
| 20,361 | 361 | 9 | 22 | Neighbor tile |

At 9,576 the fixture suspended row 296 at direction 3. One improving offer and one heuristic probe had already occurred in this row, and 250 keys remained on the heap. At 20,316 row 335 suspended at direction 1 after one improving offer and probe, with nine keys left. The coroutine kept the exact pop and its next direction, the heap, parent labels, generation, cache-valid flag, site memo, ordered probes and partial geometry mask live. The handler installed the requested tile into a reserved local slot. Resuming the same frame once continued at the failed lookup. Both examples matched their eager controls through the final boundary.

For each reply the original full layout supplied all 64 sites and all four layers of 64 node records. The window ordinal, generation, dimensions, fixed parameters, search tables and every overlapping core tile matched across the two input captures. The eager control installed only that same tile before its first pop. Its final heap array, cache-valid flag, sites, node words and result scratch, including the next partial row, matched the resumed run byte for byte. The independent scalar trace separately certified all completed keys, offers with parents and generation/flags, ordered heuristic probes and directed geometry checks. Across the added rows, 99 adjacent pop pairs had equal priority words and different nodes. [Private fixture](seed_resident_first_refill.cpp) · [Pinned build, eligibility and checks](seed_resident_first_refill.py)

Thirteen first faults lacked a core tile in the original layout. A halo occupancy value cannot supply a neighbor label, owner, history or parent. Window 16,982 reached its goal. In 4,956 the scalar geometry trace denied direction 1 from node 3,313,344 at row 223. The demand path retained 222 completed rows and issued zero tile requests. In 20,068 and 20,830 the original independent trace ended at row 1,024. At 20,068 the speculative neighbor read came at row 1,037. At 20,830 the kernel encountered key 14063434926852196189 above the excluded floor 14063432860968882391 after 1,349 proposals, before any refill request. Each successful window also ran with the previous generation in its reply. All seven rejected it before mutation, reproducing the no-refill heap, fields and partial scratch exactly. A duplicate install was rejected on each accepted reply.

## Incremental bytes and scalar-certified work

| Across all 24 windows | Negotiation | Second chance | Total |
|---|---:|---:|---:|
| Issued refills | 4 | 3 | 7 |
| Request bytes | 96 | 72 | 168 |
| Tile reply bytes | 43,056 | 32,292 | 75,348 |
| Additional bytes in packed adapter return | 189,932 | 12,272 | 202,204 |
| Additional rows | 557 | 36 | 593 |
| Additional improving offers and ordered probes, each | 1,828 | 121 | 1,949 |
| Additional directed geometry checks | 63 | 16 | 79 |

The fixture serializes a 24-byte request with the window, generation, tile, both words of the active key and direction. The uncompressed reply has a 12-byte window/generation/tile header and 10,752 bytes of captured site and node fields. Only the successful replay arm contributes to the counts. The return delta is the measured growth in the portable adapter's fixed row/probe slots and packed direction masks. The heap, coroutine frame and live tile fields stay in private memory. Scalar geometry decisions come from the archived audit. A native implementation would need its own cost for validating them before a refill. File I/O, oracle reads, eager controls and diagnostic state dumps are excluded from the transfer counts.

From this directory, run the following to compile the pinned portable search in a temporary directory, exercise the controls and rejection paths, and reproduce the table.

```sh
python3 -B seed_resident_first_refill.py > /tmp/first-refill.csv
cmp /tmp/first-refill.csv seed_resident_first_refill.csv
```
