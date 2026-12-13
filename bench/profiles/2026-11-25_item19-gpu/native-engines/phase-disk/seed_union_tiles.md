# Combining the two first-seed tile directories on video

The compiled portable search certified 13,342 ordinary expansion rows on the same 24 video commands, compared with 12,474 for the coupled directory and 8,751 for the original full directory at the same 4,096-pop cap. Keeping the coupled keys and adding the original tiles gained 868 rows, 2,923 improving offers and 2,923 ordered heuristic probes. Eight windows gained certified work. Sixteen tied. The additional packed input was 137,288 bytes over the 24 commands. [All 72 command results, stopping accesses and packet hashes](seed_union_tiles.csv) · [Every additional certified row, offer, probe, mask and scalar geometry call](seed_union_tiles_rows.jsonl.gz)

| Phase and split | Original rows | Coupled rows | Union rows | Extra rows vs coupled | Extra offers | Extra packed bytes | Extra decoded bytes, summed |
|---|---:|---:|---:|---:|---:|---:|---:|
| Negotiation, first six | 1,903 | 1,991 | 2,338 | 347 | 1,348 | 42,760 | 1,812,092 |
| Negotiation, held-out six | 2,764 | 3,096 | 3,574 | 478 | 1,433 | 44,156 | 1,726,572 |
| Second chance, first six | 1,890 | 3,878 | 3,892 | 14 | 84 | 24,112 | 964,148 |
| Second chance, held-out six | 2,194 | 3,509 | 3,538 | 29 | 58 | 26,260 | 975,960 |

The union recovers the held-out losses at 18,304, 20,316 and 20,361. At 20,316 it exhausts the local queue after all 348 scalar rows with no excluded key. At 16,982 it produces 269 ordinary rows and reaches the scalar goal on the next pop. These counts use the long-prefix convention that excludes the goal pop. The three starts chosen in the earlier entry study, 20,316, 20,361 and 20,404, move from 334, 361 and 675 rows to 348, 376 and 675. Together they gain 29 rows for an extra 9,984 packed bytes. The final six strata per phase retain their original held-out designation. The union uses both previously specified directories at every window. [Entry selection](seed_selector_budget.md) · [Goal receipt under the coupled directory](seed_goal_handback.md)

## Input and working set

At each first seed, the original selector uses up to 256 ordered keys and the coupled selector uses the first 128 with its phase's existing ray length. Their union needs both selectors' seed inputs on the host. It stages the coupled keys and its original first-excluded combined priority/node key. The core is the sorted union of both 81-tile directories reconstructed from those keys alone. Every resulting 89–119-tile core has its full via-disk halo. The fixture checks the exact radius-clipped halo against the world tile IDs. It compares every word of all 1,439 shared writable tiles, every shared occupancy-only tile and every halo-to-core overlap, including the block count and all occupancy planes. It compares grid, net, search generation, stage bounds and pricing tables before joining. All 4,323 current-generation input labels in these unions have the original no-parent sentinel. Stale labels retain their captured stamp and initialization fields. Scalar comparison includes every new absolute parent written by an accepted offer.

The native cold encoder produced the exact archived uploads of both controls. The fixture raises its core-count guard from 81 to 162, the largest possible union of two 81-tile sets. For these stage-zero commands the bound section contains 16 words and only its tile count changes. The compiled decoder reconstructed each merged image word for word. The search then consumed those decoded words. The integration adapter's separate 81-tile guard in the bound packer would also need changing for production. [Reconstruction and checks](seed_union_tiles.py) · [Native packet round trip](seed_union_tiles_codec.hpp)

Packed input across the sample rose from 628,752 to 766,040 bytes. The extra input per command ranged from 2,016 to 8,868 bytes. Decoded input grew from 21,330,464 to 26,809,236 bytes summed over sequential commands. The largest single decoded image grew from 891,268 to 1,303,164 bytes at window 1,811. At equal caps the two fixtures use the same row/probe/mask scratch (1,396,744 bytes) and the same per-window heap capacity (up to 361,472 bytes). The ordinary fixed-slot returns for the completed proposals grew from 4,534,512 to 4,863,228 bytes. Host mirror, audit copies, allocator overhead and actual upload clocks would depend on the integrated adapter. At the original 480-pop cap, clipping both prefixes to that cap gives 9,171 certified union rows versus 8,722 coupled.

## First stopping accesses

The coordinates below are grid cells on the first attempted row after the last *proposed* row. The CSV records the layer, node, combined key, attempted read and tile ID for each control as well. A neighbor exit means the kernel read the directory for the first missing in-window planar neighbor. The retained rows have already been checked for an earlier scalar geometry denial.

| Window | Original certified | Coupled certified | Union certified | Union proposed | Extra packed bytes | Union kernel stop |
|---:|---:|---:|---:|---:|---:|---|
| 1811 | 601 | 685 | 685 | 685 | 8868 | Neighbor (1686, 359) |
| 3393 | 307 | 428 | 428 | 428 | 5360 | Neighbor (1224, 846) |
| 4956 | 222 | 222 | 222 | 1045 | 7964 | Neighbor (2599, 964) |
| 6445 | 35 | 75 | 75 | 75 | 6560 | Neighbor (1135, 591) |
| 7971 | 96 | 286 | 286 | 286 | 7596 | Neighbor (897, 575) |
| 9576 | 642 | 295 | 642 | 642 | 6412 | Neighbor (575, 784) |
| 10984 | 770 | 597 | 770 | 770 | 7752 | Neighbor (1104, 696) |
| 12581 | 466 | 502 | 502 | 502 | 7196 | Neighbor (1204, 903) |
| 13982 | 156 | 753 | 753 | 753 | 6752 | Neighbor (1111, 788) |
| 15609 | 960 | 877 | 960 | 960 | 6752 | Neighbor (2976, 1048) |
| 16982 | 92 | 269 | 269 | 269 | 7272 | Goal (2880, 977) |
| 18304 | 320 | 98 | 320 | 320 | 8432 | Neighbor (999, 519) |
| 19937 | 243 | 599 | 599 | 599 | 3596 | Neighbor (783, 735) |
| 19997 | 531 | 919 | 919 | 919 | 4340 | Neighbor (873, 728) |
| 20032 | 493 | 964 | 964 | 964 | 3800 | Neighbor (680, 702) |
| 20068 | 282 | 1036 | 1037 | 1133 | 3188 | Neighbor (1095, 495) |
| 20128 | 123 | 110 | 123 | 123 | 3808 | Neighbor (951, 570) |
| 20198 | 218 | 250 | 250 | 250 | 5380 | Neighbor (2996, 696) |
| 20271 | 129 | 556 | 556 | 556 | 5240 | Neighbor (2970, 720) |
| 20316 | 348 | 334 | 348 | 348 | 4204 | Empty queue |
| 20361 | 376 | 361 | 376 | 376 | 3764 | Neighbor (775, 816) |
| 20404 | 597 | 675 | 675 | 675 | 2016 | Neighbor (887, 688) |
| 20830 | 526 | 1349 | 1349 | 1349 | 8064 | External floor, local pop (3078, 580) |
| 21004 | 218 | 234 | 234 | 234 | 2972 | Neighbor (2392, 551) |

At 4,956 scalar geometry denied direction 1 from node 3,313,344 on row 223. Both coupled-key runs kept 222 rows and discarded 823 speculative rows with 3,538 offers. At 20,068 the added tile allowed the union to complete scalar row 1,037, including its five offers. It proposed 96 further rows and 394 offers through row 1,133. The next attempt read missing tile 26,427 at (1095, 495). The independent trace ends at 1,037, so its next scalar key, geometry and offers are unknown. At 20,830 the union still stops before row 1,350. Its retained local minimum is 14063434926852196189, above the first excluded key 14063432860968882391. That excluded key is the next independent scalar pop. [Long scalar capture](seed_long_oracle.zip)

The replay checked the ordered pop, every six-word improving offer, ordered probe list, directed geometry calls and reconstructed speculative and retained snapshots. For covered non-denied neighbor exits it independently checked the next scalar pop and the first missing direction in the scalar neighbor order. No run reached 4,096 rows. Whole-route cost, integration suitability and performance on the two benchmark suites remain open. This experiment ran the packet kernel on the Mac and used the archived routes as inputs.

From this directory, reproduce the table and exercise the generation, parent, halo and full-replay checks with the following commands.

```sh
python3 -B seed_union_tiles.py > /tmp/seed-union.csv
cmp /tmp/seed-union.csv seed_union_tiles.csv
python3 -B -m unittest seed_union_tiles_test
```
