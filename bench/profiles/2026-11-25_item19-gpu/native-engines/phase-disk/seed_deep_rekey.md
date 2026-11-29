# Both adaptive rekeys in video window 19,903

The offline C++ fixture reproduced all **87,440** binary32 heuristic values, replacement priorities and ordered heap keys in the two filtered frontiers for second-chance net 331. Item 38 can use these as expected results at both activation boundaries. Only the first boundary has an accepted-key checkpoint in the handoff archive. The second key below is the unique minimum reconstructed from the recorded field replies. [Replay, byte counts and SHA-256 digests](seed_deep_rekey.json) · [Field packets and original Metal replies](m4-live-rekey-fields.zip) · [Independent handoff](m4-frontier-handoff.zip)

| Observation | Block-grid activation | Fine-grid activation |
|---|---:|---:|
| Accepted forward expansions before activation | 8,192 | 131,072 |
| Backward expansions during successful setup | 17,872 | 250,000 |
| Old queue entries visited | 9,278 | 182,665 |
| Expanded entries discarded | 2,213 | 37,212 |
| Surviving occurrences before deduplication | 7,065 | 145,453 |
| Duplicate occurrences discarded | 1,217 | 63,861 |
| Unique IDs evaluated and finite keys inserted | 5,848 | 81,592 |
| Occupied 64-node bitmap words | 758 | 4,475 |
| Minimum rebuilt key, hexadecimal | `c40332d600626b19` | `c42c322c00a8e897` |
| Priority and node of minimum | 524.7943115234375 · 6,449,945 | 688.783935546875 · 11,069,591 |

The 3,445 × 1,181 × 4 penalised-forbid window accepted 231,884 forward expansions. Of those, 8,192 used the goal-box heuristic alone, 122,880 used the block field alone and 100,812 used both fields. Each packet supplies the current cost and octile estimate per node, coarse square generations and corner samples, plus fine samples at the second activation. The compiled fixture reads those inputs, evaluates the bounds by field address and reinserts finite keys using the router's radix heap. An independent Python implementation checks the raw replies bit for bit. The driver compares every emitted node, heuristic, priority and sorted key. The first minimum also matches the recorded key at expansion 8,193, with 5,847 other keys pending. The original indexed trace records the digest of the entire accepted stream, which cannot identify an individual key at expansion 131,073. [Fixture](seed_deep_rekey.cpp) · [Reader](seed_deep_rekey.py) · [Independent binary32 calculation](rekey_field_check.py) · [Original indexed trace](../indexed-search/m4-video-batches.zip)

**What the old queues establish.** The raw field packets start after expanded entries and duplicate IDs were removed. The drain counts in the table come from separate live bitmap audits. The M4 and StudyPC logs agree on all 991 rebuilds. In order, their pre-filter counts sum to the independent priority-band drain total in each of the 875 windows that rebuilt a frontier. Window 19,903 accounts for rebuilds 209 and 210 (zero-based), with 191,943 old entries in total. Matching by survivor count alone would also pick nearby repeated searches. The compiled fixture gives each captured ID a surrogate old priority. Tests supply synthetic old keys for the held fine-trigger pop, duplicates, expanded flags, a reopened label, ties and infinite bounds. The historical counts establish the volume discarded. The field packets omit the discarded IDs, specific held key and pre-rebuild priority order. Popping the rebuilt heap to exhaustion verifies its initial ordering; later forward expansions would add new keys. [M4 bitmap audit](../rekey-scan/m4-bitmap-checks.zip) · [StudyPC bitmap audit](../rekey-scan/studypc-bitmap-six-checks.zip) · [Per-window drains](../indexed-search/m4-live-band-video.zip) · [Tests](seed_deep_rekey_test.py)

**What a resident implementation could reuse.** The two packets address 701 and 7,257 goal squares, 1,136 and 9,828 distinct corners, and 0 and 81,592 fine samples. Coarse generation 2,352 is shared. All 481 shared square tags and 854 shared corner samples agree. At the second activation the fine generation is 280 and 7,538 fine samples are settled. Of 3,657 shared pending IDs, 80 have a changed cost from the start of the search (`g`) between packets. A resident implementation can check retained coarse samples against these values, but must read current labels on rekey. Using four-byte addresses, four-byte goal tags and eight-byte distance/tag pairs would require 19,240 and 1,155,096 bytes for the sampled fields alone. These are layout calculations. The observations cover only addresses queried at each boundary. [Field layout and samples](seed_deep_rekey.json)

## Archived StudyPC clocks

Values are exact milliseconds for this window in the original six single-worker, large-page video trials. The split occurred at accepted expansion 8,193. Each side contains exactly one call to build a backward field. The nested timers therefore give a duration for each activation. The queue drain, filtering, sort, priority evaluation and reinsertion run outside those timers, alongside other search work. The archive has no separate time for either queue rebuild or for the forward interval after the second activation. [Clock sites](window_clock.py) · [Stage events](m4-activation-stages.zip) · [Raw StudyPC timings](studypc-window-clocks.zip)

| Trial and pricing engine | Whole window (ms) | Block setup (ms) | Other work before split (ms) | Fine setup (ms) | Other work after split (ms) |
|---|---:|---:|---:|---:|---:|
| 1 HIP | 90.2469 | 12.1192 | 1.6872 | 27.3699 | 49.0706 |
| 1 CPU | 91.9791 | 12.1225 | 1.6158 | 28.1671 | 50.0737 |
| 2 CPU | 94.9901 | 12.4016 | 1.6622 | 28.1612 | 52.7651 |
| 2 HIP | 89.6358 | 11.9211 | 1.6234 | 26.9223 | 49.1690 |
| 3 HIP | 85.4622 | 11.2677 | 1.4807 | 25.6653 | 47.0485 |
| 3 CPU | 87.3463 | 11.4381 | 1.4938 | 26.3660 | 48.0484 |

For item 38, the remaining verification is to drive both rebuilds from an evolving queue and current-generation labels, then compare ensuing offers, accepted keys and exit against scalar. Timing that implementation would need to include field maintenance and queue handling. This offline check built only the fixture and read archived records.

From this directory run `python3 -B seed_deep_rekey.py --check` and `python3 -B -m unittest -v seed_deep_rekey_test test_rekey_field_check test_activation_stages`.
