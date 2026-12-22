# Retaining first-seed input vectors on video

An exact-content dictionary with 1,024 slots reduced the 24 full-tile uploads from 651,756 to 635,760 bytes (2.45%) and the 24 first-ring uploads from 196,616 to 193,032 bytes (1.82%). Both totals include the dictionary controls. Across all four capacities and both retention policies, independent encoder and receiver banks reconstructed the original packet byte for byte on all 384 replays. Each of the 48 original packets also reproduced its dense audit image, including clipped-tile parents, halo occupancy and zero padding. This is the offline transfer experiment for work-plan items 6 and 19 at `9dea9fa`. [Window accounts](seed_field_reuse_windows.csv) · [Field accounts](seed_field_reuse_fields.csv)

## What each entry transfers

The capture has 12 negotiation windows and 12 second-chance windows. Each layout starts with an empty dictionary and processes those windows in ascending order, retaining state across the phase change. The full and ring layouts have separate banks. The dense input has six site vectors per writable tile, eight transmitted node vectors per tile per layer and one or four occupancy vectors per halo tile. Each vector has 64 words. The ninth dense node word is zero. The capture supplies a separate heuristic command, whose offset and size were checked against each native log row. The table charges the original packet's packed definitions to the field that first introduces them, and the four-byte references to every field that uses them. [Cold entry archive and source](m5-cold-seed-tiles.zip)

| Lifetime used for the scoped policy | Fields | Full dense bytes | Full cold wire bytes | Ring dense bytes | Ring cold wire bytes |
|---|---|---:|---:|---:|---:|
| Board | Static cell flags and owner | 1,990,656 | 67,896 | 309,248 | 13,576 |
| Net/class | Via owner | 497,664 | 26,088 | 77,312 | 4,048 |
| Search generation | Site stamp, cached via occupancy, g, relative parent, node stamp, flags and pad | 8,957,952 | 181,888 | 1,391,616 | 31,320 |
| Window | Site, block and halo occupancy, corridor, track count, history, forbidden | 7,781,888 | 261,124 | 1,289,216 | 45,336 |
| Sent per packet or regenerated | Headers, seed keys, bend and direction tables, via spans and spacing disk, tile and halo IDs, halo block counts, heuristic command and audit padding | 2,103,496 | 114,760 | 409,664 | 102,336 |
| Total | | 21,331,656 | 651,756 | 3,477,056 | 196,616 |

The original full wire total is 114,760 metadata bytes, 300,440 reference bytes and 236,556 definition bytes. The ring uses 102,336, 47,928 and 46,352 respectively. Only the last component is eligible for dictionary savings. The original command already shares repeated definitions within a packet, including across fields. Attributing a shared constant to its first field preserves that saving exactly once. The four wire-header words and heuristic command occur only on the wire. Dense audit padding has zero wire cost. [Complete per-field ledger](seed_field_reuse_fields.csv)

## Cross-window policy and storage

Both endpoints keep a least-recently-used dictionary of immutable packed definitions. At the first reference to a definition in each packet, the encoder looks up its mode and every packed word. The **scoped** bank also keys on the field and clears expired lifetimes before lookup. A new net clears the net and generation domains, a changed search generation clears the generation domain, and each new window clears the window domain. These are conservative reuse rules for this fixed board and routing setup. The **content** bank may share identical mode and bytes across fields, nets and generations. The host must still read and encode the current vector to establish equality. A matching tile address alone gives no permission to use an old value.

A miss sends the original definition. A hit substitutes a tagged slot in the existing four-byte reference. Later aliases retain their original packet offsets, even if the dictionary slot has since been evicted. First references update LRU in wire order. Invalidated slots go onto the free stack in slot-map insertion order. Both endpoints apply the same updates, so eviction and reuse need zero per-slot wire bytes. Each packet sends 12 additional bytes for format/policy, capacity and previous sampled ordinal, plus a four-byte invalidation mask, including a zero mask on the first packet and on content-policy packets. The original header already supplies the current ordinal, net and generation.

| Slots per endpoint | Full scoped wire B | Full content wire B | Full content hits | Full peak content B | Ring scoped wire B | Ring content wire B | Ring content hits | Ring peak content B |
|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| 64 | 652,140 | 652,024 | 8 | 1,848 | 196,992 | 196,912 | 13 | 1,552 |
| 256 | 651,628 | 650,988 | 96 | 6,344 | 196,748 | 195,180 | 251 | 5,724 |
| 1,024 | 645,672 | 635,760 | 1,316 | 23,764 | 196,740 | 193,032 | 415 | 21,740 |
| 65,536 | 645,108 | 608,804 | 2,818 | 193,220 | 196,740 | 192,624 | 448 | 41,976 |

Peak content bytes count the live packed definition bodies at every insertion. An implementation also needs a mode and length per slot, a lookup index, free slots, LRU links and packet scratch. The study gives these structures no wire charge and supplies no allocation measurement for them. At 65,536 slots both content banks avoided capacity evictions. The full bank reached 8,788 live slots and the ring reached 1,994. All capacities send the same 384 control and invalidation bytes across 24 commands per arm. At 64 slots even the content hits recover less than this overhead.

## First use and changes of net and generation

The cold entry is window 1,811, net 218, generation 1,812. In all 23 transitions to the next sampled window both net and generation changed. Twenty-one distinct nets occur, with three appearing again after other nets. At 1,024 slots, the observed split is as follows. Each retained definition replaces one literal transfer and still costs one ordinary reference. Local aliases are already covered in the reference column.

| Arm and entry | Policy | Metadata B | Refs B | New definitions | New definition B | Retained definitions | Avoided B | Invalidated slots | Evictions | Control + mask B |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| Full, cold | Both | 6,052 | 12,528 | 409 | 8,536 | 0 | 0 | 0 | 0 | 16 |
| Full, 23 changes | Scoped | 108,708 | 287,912 | 10,956 | 221,552 | 241 | 6,468 | 10,113 | 427 | 368 |
| Full, 23 changes | Content | 108,708 | 287,912 | 9,881 | 211,640 | 1,316 | 16,380 | 0 | 9,266 | 368 |
| Ring, cold | Both | 5,496 | 1,600 | 97 | 1,872 | 0 | 0 | 0 | 0 | 16 |
| Ring, 23 changes | Scoped | 96,840 | 46,328 | 2,314 | 44,220 | 31 | 260 | 2,051 | 0 | 368 |
| Ring, 23 changes | Content | 96,840 | 46,328 | 1,930 | 40,512 | 415 | 3,968 | 0 | 1,003 | 368 |

All scoped hits across these changes came from static cells. Under the content policy the largest full-arm savings came from track counts (5,616 bytes) and history (3,744 bytes). Generation-stamp vectors for nodes saved zero bytes in both layouts. The field CSV separates the first sample from the joint change, by arm, phase, capacity and field. It includes mandatory metadata, original local aliases, invalidations and evictions charged to the departing field.

The 24 windows are chronological stratum midpoints from eligible pools of 6,048 negotiation and 272 second-chance windows on video. The model stores only these 24 entries out of the route's 22,410 windows. Intervening commands could introduce useful definitions, invalidate state or evict definitions used here. The archive contains no adjacent sampled generation-only or net-only change. Synthetic tests isolate those boundaries and change an occupancy-related vector at fixed generation. These byte counts give neither a full-route hit rate nor an upload or execution time. A device implementation would need synchronized dictionary updates on retries, a fresh bank on board/format change and a separate writable buffer for speculative search effects.

Run `python3 seed_field_reuse.py` in this directory to regenerate both CSVs. Run `python3 -m unittest test_seed_field_reuse` to verify the archive replays, totals, independent boundary cases, eviction, changed contents, corrupt packets and receiver recovery. The tests also reopen all 48 first-entry wire and dense pairs in the later edge-demand archive and compare them with the cold captures. The identical inputs allow the field charges to be combined with that study's queue and return counts. Count the original queue, wire header and heuristic command just once in such a model. [Replay](seed_field_reuse.py) · [Tests](test_seed_field_reuse.py) · [Edge-demand archive](m5-seed-edge-demand.zip)
