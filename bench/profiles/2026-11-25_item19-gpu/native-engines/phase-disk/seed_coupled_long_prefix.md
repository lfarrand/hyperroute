# How far the 24 first-seed commands run with a longer cap

Raising the cap from 480 to 4,096 certified **3,415 additional scalar expansion rows and 13,292 ordered improving offers** on the 24 full-directory video inputs captured at `169076c`. The controls certified 8,722 rows. The extended commands bring the sample to 12,137. Thirteen commands reached the original proposal cap. Ten of those ran to a missing neighboring tile within scalar coverage, one encountered a previously observed denied edge, and two outlasted the independent trace. The other eleven controls already stopped at a tile or the goal. [Per-window results and stop coordinates](seed_coupled_long_prefix.csv) · [All 3,415 extra rows, offers, ordered probes and masks](seed_coupled_long_prefix_rows.jsonl.gz)

| Sample | Capped certified rows | Longer certified rows | Extra rows | Extra offers |
|---|---:|---:|---:|---:|
| Negotiation, all 12 | 4,073 | 5,087 | 1,014 | 4,065 |
| Second chance, all 12 | 4,649 | 7,050 | 2,401 | 9,227 |
| Negotiation, six held out | 2,287 | 3,096 | 809 | 3,514 |
| Second chance, six held out | 2,369 | 3,184 | 815 | 2,206 |

The three starts chosen in item 30 were windows 20,316, 20,361 and 20,404. With those entry decisions held fixed, the full-directory control certified 334, 361 and 480 rows. Raising the cap changed only 20,404, to 675, adding 195 rows and 986 offers. The resulting total is 1,370 versus 1,175 on the same directories. Item 30's 1,204 used the earlier tile layout. These counts identify the effect of the cap on known starts. They carry no timing or board-suite evidence for an integrated selection. [Selector and trial budgets](seed_selector_budget.md) · [Full-directory control](seed_coupled_route.md)

## Where the 13 capped commands stopped

The kernel counts completed proposals. A missing tile stops the next attempted expansion before it can produce a complete row. Each offer count below includes only extra rows checked against the scalar oracle.

| Window | Kernel proposals | Scalar-certified rows | Extra certified offers | Boundary |
|---:|---:|---:|---:|---|
| 1,811 | 685 | 685 | 551 | Neighbor tile |
| 4,956 | 1,045 | 222 | 0 | Near-edge denial at row 223 |
| 10,984 | 597 | 597 | 467 | Neighbor tile |
| 12,581 | 502 | 502 | 176 | Neighbor tile |
| 13,982 | 753 | 753 | 1,389 | Neighbor tile |
| 15,609 | 877 | 877 | 1,482 | Neighbor tile |
| 19,937 | 599 | 599 | 618 | Neighbor tile |
| 19,997 | 919 | 919 | 1,951 | Neighbor tile |
| 20,032 | 964 | 964 | 2,205 | Neighbor tile |
| 20,068 | 1,036 | 1,024 | 2,247 | Oracle ends, kernel later needs neighbor tile |
| 20,271 | 556 | 556 | 250 | Neighbor tile |
| 20,404 | 675 | 675 | 986 | Neighbor tile |
| 20,830 | 1,349 | 1,024 | 970 | Oracle ends, kernel later reaches excluded queue key |

At 20,068, the last 12 proposals contained 50 offers. At 20,830, the last 325 contained 539. Their ordered scalar keys, offers, probe effects and directed geometry decisions after row 1,024 are absent from the independent capture. An earlier scalar denial in either tail could change the handback. The first missing scalar row on both windows is 1,025. The speculative stops occurred on the attempt after 1,036 and 1,349 completed proposals respectively. The recorded mode counts place all these attempts before a heuristic-stage change. No command exhausted the enlarged scratch heap or the 4,096-pop cap.

At 4,956 the longer proposal had 823 discarded rows containing 3,538 offers. Direction 1 at node 3,313,344 failed on row 223. Rolling back the extended command kept all 222 accepted rows and their 899 offers. Replaying only those writes into the original tile image matched the independent reconstruction word for word. Replaying the queue with repeated keys and stale pops recovered the scalar boundary key `14163173250094501568`. The speculative proposal eventually needed a neighbor tile at (2599, 964). Its later work contributes zero extra certified rows. [Rollback contract](seed_host_handback.md)

## Reproduction

The fixture uses the archived portable kernel, each original dense image, and its original first-seed bounds. Apple Clang 21.0.0 compiled it for arm64 with floating-point contraction disabled. The 480-pop controls reproduced all 24 captured adapter returns and speculative snapshots byte for byte. Only the 13 actual cap hits were restarted from their original seeds at 4,096. The fixture allocates 73 row words and 12 probe words per slot, one mask word per four rows and up to 11 new heap keys per slot in addition to the initial seeds. It checks count and index arithmetic, guards each heap push, offer and probe, and records the read that stopped the kernel. A partially attempted row can use a scratch slot but cannot enter the reconstructed snapshot. [Fixture](seed_coupled_long_prefix.cpp) · [Pinned extraction and scalar audit](seed_coupled_long_prefix.py)

The scalar source in the independent archive emits rows, ordered probes and geometry calls through expansion 1,024 or window exit. Every certified row matched the complete scalar pop and six-word offer records, ordered probes and requested directed edges. The audit also compares the resulting tile image. The old checkpoint extension used 14 different inputs after 128 pops. This experiment uses the 81-tile directions and up to 128 seed keys of the new sample at its first pop. [Independent scalar archive](m5-seed-edge-demand.zip) · [Full directories and kernel](seed_coupled_route.zip) · [Earlier checkpoint study](long_prefix_evidence.py)

From this directory, run the following to regenerate the CSV and export the exact additional rows. Each JSON line contains the window, one-based position, complete row words in capture order, ordered probe node IDs and direction mask. The CSV hashes the little-endian concatenation of row words, probe count, probe words and mask for each certified extension. The tests exercise the compiled fixture, denial, missing oracle and invalid caps. [Tests](seed_coupled_long_prefix_test.py)

```sh
python3 -B seed_coupled_long_prefix.py --journal /tmp/seed-long-rows.jsonl > /tmp/seed-long.csv
cmp /tmp/seed-long.csv seed_coupled_long_prefix.csv
python3 -B -m unittest seed_coupled_long_prefix_test
```
