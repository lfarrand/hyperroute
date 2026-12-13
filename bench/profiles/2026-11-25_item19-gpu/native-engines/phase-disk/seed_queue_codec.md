# Cold seed queues and their first excluded keys, 28 November 2026

A capacity of **76 seed keys** certified all 7,471 accepted full-tile pops and all 933 accepted first-ring pops in the 24 sampled video windows. At 75 keys both arms first lost pop 82 in negotiation window 13,982. At that window the 75th and 76th seeds had the same ordered priority word, 3,271,622,656, and consecutive node IDs, 2,853,608 and 2,853,609. Pop 82 needed the latter node. Keeping 75 keys certified 81 of 156 full-tile pops and 81 of 89 ring pops. Keeping all 76 cleared the floor there. Exact truncation still sends the first excluded key, so both choices took 176 bytes at that window. [Per-window counts, floors, keys and bytes](seed_queue_codec.csv)

## Wire layout

The original queue section starts at byte 120 of the wire packet or byte 104 of its dense image. It holds a four-byte count, a four-byte floor-present flag, an eight-byte floor and eight bytes per seed. Each key has the node ID in its low 32 bits and the ordered priority word in its high 32 bits. Unsigned 64-bit comparison orders by priority and then by node ID. The original 256-key cap left an external floor in five windows, 1,811, 20,198, 20,271, 20,830 and 21,004. Both tile selections started with the same keys and floor in every window. [Cold queue and wire captures](m5-cold-seed-tiles.zip)

The compact section starts with ASCII `Q1` and a little-endian 16-bit count. Bit 15 marks a present floor. The sequence contains the retained keys in order and then the floor if present. The first entry uses eight little-endian bytes. Each subsequent entry uses two unsigned base-128 varints, the priority increase and the zigzag-encoded signed node delta. A zero delta preserves duplicate keys. Zero padding to four-byte alignment and a little-endian CRC-32 of the preceding section bytes finish the record. A decoder consumes exactly one section and reconstructs the original queue fields before using the original packet offsets. The codec restored all 48 original wire packets byte for byte at their captured capacity. [Encoder, decoder and replay](seed_queue_codec.py)

| Arm and phase (12 entries each) | Accepted pops | Certified at 64 / 75 / 76 | Original queue B | Compact queue B, all seeds / cap 76 | Original input B | Modeled input B, all seeds / cap 76 |
|---|---:|---:|---:|---:|---:|---:|
| Full, negotiation | 3,614 | 3,528 / 3,539 / 3,614 | 7,616 | 4,012 / 2,876 | 316,540 | 312,936 / 311,800 |
| Full, second chance | 3,857 | 3,653 / 3,857 / 3,857 | 11,896 | 6,416 / 3,148 | 335,216 | 329,736 / 326,468 |
| Ring, negotiation | 498 | 479 / 490 / 498 | 7,616 | 4,012 / 2,876 | 97,480 | 93,876 / 92,740 |
| Ring, second chance | 435 | 435 / 435 / 435 | 11,896 | 6,416 / 3,148 | 99,136 | 93,656 / 90,388 |

Modeled input replaces the original queue section once, including its 16-byte header, and keeps the original tile directory and field data. A consumer implementing this policy can still choose tiles using the complete host queue. Changing tile selection requires a separate replay. The byte counts describe offline encodings. Native transfer and decode times remain unmeasured.

## Replay at shorter capacities

Dropping any captured keys sets the floor to the first one dropped. Keeping them all preserves the original floor, including its presence bit. The heap replays recorded offers in order, discards stale pops and reopens a node on a successful offer. Every local pop must sort strictly below the floor, including stale entries. An equal combined key stops replay even when the device also holds a copy. If the retained heap empties while a floor exists, control must return to the host before declaring the search exhausted.

For a nonempty accepted prefix, its minimum capacity is the number of original seed keys **less than or equal to** its greatest popped key. All stale entries preceding a recorded pop are at most that pop's key, because no offers intervene. The replay checked the bound against the heap at each sampled capacity, including the minimum and one below it for every arm and window. The full second-chance boundary was window 20,032, where 74 keys certified 324 of 480 accepted pops and 75 certified all 480. For the ring arm, 60 sufficed for every second-chance window.

| Phase | Window | Captured seeds | Minimum for full tiles | Minimum for first ring |
|---|---:|---:|---:|---:|
| Negotiation | 1,811 | 256 | 11 | 1 |
| | 3,393 | 57 | 54 | 9 |
| | 4,956 | 2 | 2 | 1 |
| | 6,445 | 132 | 1 | 1 |
| | 7,971 | 59 | 4 | 3 |
| | 9,576 | 58 | 58 | 51 |
| | 10,984 | 60 | 60 | 60 |
| | 12,581 | 57 | 57 | 3 |
| | 13,982 | 76 | 76 | 76 |
| | 15,609 | 57 | 57 | 18 |
| | 16,982 | 57 | 6 | 3 |
| | 18,304 | 57 | 56 | 13 |
| Second chance | 19,937 | 57 | 57 | 18 |
| | 19,997 | 60 | 41 | 14 |
| | 20,032 | 75 | 75 | 5 |
| | 20,068 | 57 | 57 | 37 |
| | 20,128 | 58 | 58 | 48 |
| | 20,198 | 256 | 8 | 4 |
| | 20,271 | 256 | 4 | 1 |
| | 20,316 | 15 | 15 | 15 |
| | 20,361 | 57 | 57 | 8 |
| | 20,404 | 60 | 60 | 60 |
| | 20,830 | 256 | 12 | 1 |
| | 21,004 | 256 | 7 | 1 |

The minima use the observed accepted rows and apply to these prefixes. Window 4,956 retired 222 rows in the full arm before scalar geometry denied the next row. Its 258 discarded proposals contribute zero certified pops. Downstream uses still need the original geometry, tile and state checks, and a separate check before asserting a complete exit. [Scalar and proposed rows](m5-seed-edge-demand.zip)

To regenerate the CSV and compare it with the archive replay, run these commands in this directory. The tests cover omitted and zero-valued floors, identical keys, same-priority node ties, stale and reopened keys, damaged packets and both observed boundaries. [Tests](test_seed_queue_codec.py)

```sh
python3 -B seed_queue_codec.py
python3 -B -m unittest test_seed_queue_codec test_seed_edge_evidence
```
