# Node-record layout in long video searches

Each row describes 8,192 measured fine expansions, preceded by 8,192 warm-up expansions from that search. Entries are node-table cache-line fills in separate 48 KiB and 1 MiB models. Both use 64-byte lines and exact LRU, with 12 and eight ways respectively. The table also gives the number of distinct 4 KiB pages containing measured references. Each model uses only direct node-record accesses from the fine loop. Heap traffic, other arrays, hardware prefetch, address translation and the cost of computing a new address are outside the model.

## Negotiate 3, window 3775

Net 276, 440,167 accepted pops in the full window. The measured portion had 109,352 logical node-record references.

| Physical layout | 48 KiB fills | 1 MiB fills | 4 KiB pages touched |
|---|---:|---:|---:|
| layer-major | 14,200 | 5,721 | 707 |
| stripe-1 | 19,083 | 6,223 | 314 |
| stripe-4 | 14,369 | 5,835 | 314 |
| stripe-16 | 14,369 | 5,835 | 314 |
| stripe-64 | 14,369 | 5,835 | 314 |
| tile-8x8 | 14,925 | 5,759 | 244 |
| layer-2x2 | 16,399 | 6,196 | 465 |
| tile-2x2 | 16,456 | 6,196 | 250 |

## Negotiate 8, window 10066

Net 371, 92,910 accepted pops in the full window. The measured portion had 116,228 logical node-record references.

| Physical layout | 48 KiB fills | 1 MiB fills | 4 KiB pages touched |
|---|---:|---:|---:|
| layer-major | 20,150 | 5,186 | 504 |
| stripe-1 | 34,656 | 4,741 | 292 |
| stripe-4 | 20,795 | 5,226 | 292 |
| stripe-16 | 20,795 | 5,226 | 292 |
| stripe-64 | 20,795 | 5,226 | 292 |
| tile-8x8 | 21,379 | 5,159 | 311 |
| layer-2x2 | 25,913 | 4,910 | 369 |
| tile-2x2 | 26,262 | 4,904 | 263 |

## Negotiate 13, window 16300

Net 220, 161,133 accepted pops in the full window. The measured portion had 127,048 logical node-record references.

| Physical layout | 48 KiB fills | 1 MiB fills | 4 KiB pages touched |
|---|---:|---:|---:|
| layer-major | 14,667 | 7,453 | 1,099 |
| stripe-1 | 27,123 | 7,523 | 457 |
| stripe-4 | 16,400 | 7,491 | 457 |
| stripe-16 | 16,400 | 7,491 | 457 |
| stripe-64 | 16,400 | 7,491 | 457 |
| tile-8x8 | 16,382 | 7,807 | 313 |
| layer-2x2 | 18,228 | 8,165 | 672 |
| tile-2x2 | 17,870 | 7,881 | 353 |

## Second chance, window 20027

Net 221, 131,251 accepted pops in the full window. The measured portion had 114,696 logical node-record references.

| Physical layout | 48 KiB fills | 1 MiB fills | 4 KiB pages touched |
|---|---:|---:|---:|
| layer-major | 22,536 | 4,034 | 962 |
| stripe-1 | 25,123 | 3,806 | 358 |
| stripe-4 | 23,692 | 4,004 | 358 |
| stripe-16 | 23,692 | 4,004 | 358 |
| stripe-64 | 23,692 | 4,004 | 358 |
| tile-8x8 | 23,792 | 4,021 | 184 |
| layer-2x2 | 17,276 | 4,023 | 555 |
| tile-2x2 | 17,983 | 4,008 | 255 |

## Second chance, window 20355

Net 324, 3,267,087 accepted pops in the full window. The measured portion had 128,850 logical node-record references.

| Physical layout | 48 KiB fills | 1 MiB fills | 4 KiB pages touched |
|---|---:|---:|---:|
| layer-major | 39,945 | 4,831 | 415 |
| stripe-1 | 52,670 | 4,861 | 256 |
| stripe-4 | 36,676 | 4,828 | 256 |
| stripe-16 | 36,676 | 4,828 | 256 |
| stripe-64 | 36,676 | 4,828 | 256 |
| tile-8x8 | 40,645 | 4,851 | 242 |
| layer-2x2 | 38,467 | 4,864 | 290 |
| tile-2x2 | 40,557 | 4,866 | 226 |

## Second chance, window 20411

Net 328, 5,113,513 accepted pops in the full window. The measured portion had 113,383 logical node-record references.

| Physical layout | 48 KiB fills | 1 MiB fills | 4 KiB pages touched |
|---|---:|---:|---:|
| layer-major | 28,667 | 3,449 | 1,135 |
| stripe-1 | 31,921 | 3,454 | 390 |
| stripe-4 | 30,738 | 3,580 | 390 |
| stripe-16 | 30,738 | 3,580 | 390 |
| stripe-64 | 30,738 | 3,580 | 390 |
| tile-8x8 | 30,846 | 3,121 | 180 |
| layer-2x2 | 23,613 | 3,082 | 641 |
| tile-2x2 | 24,889 | 3,776 | 262 |

Layer-major is the original flat array. Stripe layouts interleave groups of 1, 4, 16 or 64 consecutive sites across layers. Tile-8x8 and tile-2x2 store a tile’s cells from each layer before advancing to the next tile. Layer-2x2 stores a full plane of 2×2 tiles before advancing to the next layer. The layouts pad partial groups at the board edges.

[All original node streams, ordered window checks, full session and pins](m4-long-window-node-access.zip) · [Selection and instrumentation](node_access.py) · [Cache model](node_locality.py)

## Independent check in twelve further windows

Six windows per phase were chosen by chronological rank among the remaining searches with more than 24,576 expansions. The same warm-up and measurement lengths were used. The comparison was fixed in advance to layer-major and per-layer 2×2. All twelve ordered key digests and the complete scalar session and logical report matched. Each pair of counts below gives layer-major followed by 2×2.

| Phase | Window | Measured references | 48 KiB fills | 1 MiB fills | Distinct 4 KiB pages |
|---|---:|---:|---:|---:|---:|
| negotiate 2 | 2,074 | 107,659 | 31,163 → 27,971 | 4,439 → 4,351 | 826 → 506 |
| negotiate 4 | 5,097 | 115,800 | 16,441 → 18,101 | 7,656 → 7,761 | 567 → 471 |
| negotiate 7 | 8,321 | 108,089 | 21,424 → 21,986 | 4,068 → 3,882 | 381 → 286 |
| negotiate 9 | 11,422 | 111,399 | 13,134 → 14,355 | 4,976 → 4,930 | 941 → 586 |
| negotiate 12 | 14,532 | 111,749 | 18,596 → 18,321 | 3,890 → 3,864 | 659 → 436 |
| negotiate 14 | 17,545 | 104,478 | 9,936 → 13,310 | 5,934 → 5,762 | 523 → 393 |
| second chance | 19,950 | 112,728 | 37,481 → 31,744 | 4,387 → 4,238 | 856 → 575 |
| second chance | 20,032 | 115,360 | 17,750 → 11,303 | 4,171 → 4,025 | 1,246 → 691 |
| second chance | 20,100 | 117,099 | 18,026 → 17,146 | 2,576 → 2,583 | 466 → 322 |
| second chance | 20,273 | 124,108 | 31,254 → 28,331 | 4,064 → 3,923 | 796 → 492 |
| second chance | 20,370 | 119,659 | 25,441 → 22,158 | 3,495 → 3,432 | 816 → 482 |
| second chance | 20,752 | 102,838 | 25,713 → 23,524 | 4,990 → 4,821 | 769 → 495 |

Packing reduced 48 KiB fills in all six second-chance slices, from 155,665 to 134,206 in total (13.8%). The 1 MiB counts fell from 23,683 to 23,022 (2.8%). In negotiation only two of six slices improved at 48 KiB and the total increased from 110,694 to 114,044 (3.0%). Each slice contributes 8,192 expansions, so the totals describe these slices. An integrated second-chance experiment includes address arithmetic, the temporary node table and both full-table conversions in the phase measurement. [Raw holdout streams, layouts, full run and pins](m4-node-access-holdout.zip) · [Integrated experiment](chance_tiles.py)
