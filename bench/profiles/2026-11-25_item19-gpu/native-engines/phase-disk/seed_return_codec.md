# First-seed returned offers, 28 November 2026

The sparse return used **408,856 bytes** across 48 first-seed commands. The exact length-coded return used **503,052 bytes**. Both decoded to the captured proposal, ordered probes and directed geometry masks byte for byte across all 8,662 proposed pops and 24,549 offers. Of those pops, 8,404 retired. Comparing decoded data to the independent scalar oracle covered each retired pop. Replaying every decoded offer, including the rejected suffix, reproduced each arm's full speculative snapshot.

Commit `334d405` archived the portable video diagnostic used here. It used 12 windows per phase and two tile selections for the same seed queues. These are counts of encoded bytes. Native command, transfer and decode clocks for these formats remain unmeasured. [Source archive](m5-seed-edge-demand.zip) · [All 48 commands and byte components](seed_return_codec.csv)

| Arm and phase | Proposed / retired | Offers incl. rejected | Input B | Captured row, probe and mask streams B | Length return B | Sparse return B | Input + length B | Input + sparse B |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Full, negotiation | 3,872 / 3,614 | 11,959 | 316,540 | 474,340 | 236,580 | 186,956 | 553,120 | 503,496 |
| Full, second chance | 3,857 / 3,857 | 11,115 | 335,216 | 450,168 | 226,092 | 186,012 | 561,308 | 521,228 |
| Ring, negotiation | 498 / 498 | 729 | 97,480 | 38,436 | 20,844 | 18,584 | 118,324 | 116,064 |
| Ring, second chance | 435 / 435 | 746 | 99,136 | 36,644 | 19,536 | 17,304 | 118,672 | 116,440 |

Full negotiation window 4,956 proposed 480 pops and 1,957 offers. The host retired 222 pops. At pop 223 the scalar oracle allowed direction 0 from node 3,313,344 and denied direction 1. The host log records the same two decisions and stops there. Its 258 discarded rows carried 1,058 offers and cost 18,888 length-coded bytes or 13,840 sparse bytes, including their geometry masks. The codec check replays the host's directed geometry decisions through that denial. For the rest of the suffix, both decoders are compared with the device's recorded proposal and speculative snapshot.

## Wire formats

Both formats use little-endian 32-bit words and decode using the command's grid dimensions and generation. A 12-byte header holds proposed row count, stop code and core-body word count. The top bit of the last word selects sparse decoding. Exactly one original 32-bit geometry request mask per proposal follows the core body. A caller replacing the geometry stream can subtract exactly `request_bytes` and supply its own geometry encoding. The body has no row-offset table. Sequential decoding advances by the actual number of offers in each row.

The five-word row header holds the popped node, ordered priority, control word, site generation and memo. Control bits 0–11 name probed neighbours, bits 12–23 name offered neighbours, and bits 24–25 hold valid and miss. The ordered directions recover the exact probe and offer node IDs, including probes without offers. A planar code is one of eight directions and a via code is eight plus its destination layer. An offer's parent is the popped node and its generation is the command generation. The encoder checks both per offer. The length format stores the remaining priority, cost and fields as three literal words. Its body and header reproduce the existing independent packed-return reader's contract. The geometry masks extend that older packet. [Independent length-packet checker](packed_return_evidence.py)

Sparse decoding starts each pop with an empty history. For its offered direction, predict the priority and cost from the previous offer in that pop of the same kind (axial, diagonal, via). The first of each kind predicts the popped priority and zero cost bits. Predict the fields word from the previous offer's high 24 bits, initially zero, and the direction in its low byte (8 for a via). Bitwise inequality emits the original 32-bit literal. This preserves signed zero, arbitrary float bit patterns, flags and reopened-node state. The sparse directory uses three bits per offer, in priority, cost, fields order. The first six occupy control bits 26–31. Three or more offers require one extra 32-bit directory word. A pop retires only after host validation, regardless of its representation.

| Arm and phase | Key / cost / fields literals | Extra sparse directory B | Largest length / sparse packet B (window) | Largest length / sparse row B |
|---|---:|---:|---|---:|
| Full, negotiation | 8,122 / 8,324 / 4,797 | 8,912 | 35,016 / 25,832 (4,956) | 120 / 92 |
| Full, second chance | 8,237 / 8,757 / 4,371 | 7,840 | 33,540 / 26,448 (20,032) | 120 / 100 |
| Ring, negotiation | 578 / 621 / 307 | 464 | 4,788 / 4,588 (10,984) | 108 / 72 |
| Ring, second chance | 632 / 630 / 280 | 552 | 3,264 / 3,116 (20,404) | 120 / 96 |

Every measured sparse packet shrank and the largest per-row increase was zero in each group. For arbitrary input, a row with at least three offers can grow by four bytes when all three words per offer need literals. At 11 offers the maximum length / sparse row is 156 / 160 bytes including geometry, so a 480-row packet is bounded by 74,892 / 76,812 bytes including its header. The focused test reaches the 11-offer bound and checks bit preservation. A single scan from the start suffices for the host's ordered retirement. Jumping directly to a row would require an additional index.

## Accounting and reproduction

The input includes the existing encoded search and coarse-bound words. Per-command `input_header_bytes` includes four wire words, thirty search words and sixteen bound words. The CSV lists tile IDs, halo flags, field references and compressed-bound directories separately. The remainder includes seeds, search constants and encoded field values. For both returns, `direction_directory_bytes` is the control word **inside** `row_header_bytes`. Only the sparse extra word is additional. Each phase/arm group includes 144 bytes of packet headers. Audit snapshots and scalar oracle files are comparison data and are excluded from transfer totals.

The archive strips unused slots from its row and probe streams. Its fixed result buffer instead reserves 1,024 slots of 73 row words, 12 probe words and one geometry word, plus two header words, or 352,264 bytes. The CSV's `fixed_used_bytes` prices those fixed strides for only the proposed rows. The archived host's span log omits the geometry word from its older 340-byte-per-pop counter. None of these buffer sizes measures bytes physically transferred by the portable adapter.

Run in this directory with Python 3.10 or later. The first command checks the regenerated CSV byte for byte. The tests also change the recorded retirement count, erase the denied direction and corrupt the last discarded row to check that each discrepancy is detected. The archive SHA-256 is `5db0f00997f05e34e5ef43a5dd56cf55e30aee5043bc9af241e01c2504557602`. [Codec and archive reader](seed_return_codec.py) · [Focused tests](test_seed_return_codec.py)

```sh
python3 -B seed_return_codec.py | cmp - seed_return_codec.csv
python3 -B -m unittest test_seed_return_codec test_seed_edge_evidence test_packed_return
```
