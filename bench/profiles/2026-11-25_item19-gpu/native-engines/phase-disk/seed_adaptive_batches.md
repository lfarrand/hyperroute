# How many expansions of video window 19,903 can start together?

**At 64 lanes a hindsight scheduler can admit at most 4.07 accepted expansions per batch on average. The executable frontier rule committed 1.84.** These are counts for all 223,692 accepted expansions after pop 8,192, through the fine rekey and goal. At the same lane width the oracle admits 2.63 per batch in the coarse stage and 12.24 in the fine stage. The online rule commits 1.91 and 1.76 respectively. The fine stage has more keys ready in the required order, but its proposals frequently read labels changed by earlier lanes. [Complete capture](seed_adaptive_crossing.md) · [Counts by stage and lane width](seed_adaptive_batches.json)

| Lanes | Oracle minimum batches, coarse | Oracle minimum batches, fine | Oracle ceiling, accepted/batch | Online batches, coarse | Online batches, fine | Online accepted/batch | Discarded raw-pop proposals |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 4 | 57,013 | 28,143 | 2.63 | 93,493 | 74,392 | 1.33 | 289,319 |
| 8 | 50,671 | 16,612 | 3.32 | 76,432 | 64,070 | 1.59 | 741,795 |
| 16 | 48,015 | 11,345 | 3.77 | 68,736 | 59,595 | 1.74 | 1,671,075 |
| 32 | 47,030 | 9,119 | 3.98 | 65,479 | 57,783 | 1.81 | 3,562,163 |
| 64 | 46,728 | 8,236 | 4.07 | 64,274 | 57,135 | 1.84 | 7,387,955 |

The four-mode selector needs **9.72–16.87× exclusive suffix speed** across its selected windows with CPU prefixes, free handoffs and 2× faster block-grid work. At equal per-expansion cost, packing accepted expansions in scalar order on this window supplies only 4.07 per 64-lane batch even before charging validation, stale work and rekeys. The 32-to-64-lane increase buys 0.03 additional committed expansions per online batch and more than doubles discarded proposals. This capture gives little support for doubling speculative width as the route to that target. Different costs per expansion, work within an expansion, parallel rekey construction, and other windows could change the elapsed result. No device clock or end-to-end speed was measured. [Selector population and trial budgets](seed_deep_selection.md)

## Production depth and ordered bounds

| Stage | Accepted | Stale | Directed track / via offers | Heap before / after activation | Minimum key-production depth |
| --- | ---: | ---: | ---: | ---: | ---: |
| Coarse, after 8,192 | 122,880 | 95,043 | 230,553 / 164,187 | 9,278 / 5,848 | 230 |
| Fine, after 131,072 | 100,812 | 63,486 | 160,206 / 112,537 | 182,665 / 81,592 | 360 |

A rebuilt key starts at depth zero. Accepting it takes one level, and every key that expansion offers inherits that level. The previous prefix estimator allows reuse of the shallowest earlier producer forever. We also replayed actual key lifetimes, erasing producer information when the last copy was popped, and assigned identical keys to actual producers in insertion order as a witness. All three calculations give 230 and 360 levels, or at least **590 dependent expansion levels** with the rekey barrier between stages. There were 814 and 800 accepts with multiple identical keys pending. Their individual insertion identities are ambiguous. The matching lower bound and witness establish the minimum depth under that ambiguity. Rekey work itself is unpriced. [Prefix dependency calculation](prefix_key_dependencies.py) · [Full-window bound](seed_adaptive_batches.py)

Depth alone allows arbitrary reordering. To bound ordered batches we replay every raw minimum and directed offer in a binary heap. At every possible batch start, we count how many consecutive future accepted keys already exist in the heap, with multiplicity, up to the lane cap. A shortest segmentation through those intervals finds the minimum number of batches. This bound applies to disjoint contiguous acceptance batches, with all work for a batch started together. A scheduler that retains speculative results across batches or starts dependent work as lanes retire would need a different model. The oracle knows the future, can select any waiting entries, handles all intervening stale work for free, and ignores mutable label and site conflicts. It cannot draw the first copy of an accepted key from an offer made inside its own batch. Using only the looser, unlimited-width ever-produced bound still requires 46,304 + 7,820 ordered batches, at most 4.13 accepted expansions per batch.

## Executable frontier rule

Peek the first K raw entries of the live heap, including duplicates. Run each candidate once against the same starting labels, site memo and global via-spacing validity bit. Each proposal uses a private one-key heap, runs the resident stale and goal checks and directed relaxations, and journals its label reads and writes, including spacing parent walks. At retirement, recheck the live heap minimum and all observed mutable label records, the queried site record, and the validity bit. Apply the proposal's label and site writes and ordered offers only if all match. Discard the remaining proposals on the first preemption, mismatch, missing input, activation or goal. The next batch starts from the last committed state. This host experiment executes lanes sequentially with snapshot restoration to test independence. The selector and validator read no future accepted keys or row-indexed offer records. [Transaction checker](seed_adaptive_batches.cpp) · [Earlier prefix transaction rule](prefix_transactions.cpp)

At width 64, 42,524 coarse batches ended on a new minimum and 21,360 on a changed label. Fine had 3,994 preemptions and 52,854 label conflicts. The rule checks the heap first, so each count records the first reason to stop. Of 7,770,176 proposals, 382,221 retired, including 158,529 stale pops. The packed sparse inputs could not answer 758 off-path speculative proposals. All were discarded before reaching a commit decision on missing input. Every width reproduced all accepted keys, all raw pops, and each of the 667,483 directed offers including its resulting label. Both queue rebuilds matched the captured multisets. The exit check matched the 339,041 labels, 56 flags-only nodes, 190,037 pending keys, 182,648 forward sites and 498-node path.

The experiment uses captured immutable heuristic samples, directed geometry replies and via occupancy replies. The forward site memo, parent-label reads and global spacing-cache validity participate in validation. The barrier rebuilds priorities from live labels. Backward field construction, its 24,468 backward-only site writes, and the cost of filling an uncaptured geometry or field entry remain outside the model. Ordered heap maintenance, real hardware caches, lane divergence, memory traffic, communication and validation also have no timing weight here. [Resident expansion](seed_adaptive_resident.hpp) · [Input packer](seed_adaptive_resident_pack.py) · [Capture limitations](seed_adaptive_crossing.md)

## Reproduce

From this directory, with Python 3.10+ and a C++20 compiler supporting the resident header, run the full count check and the focused tests. Both use temporary host files and the two filed captures.

```sh
python3 -B seed_adaptive_batches.py --check
python3 -B seed_adaptive_batches_test.py
```
