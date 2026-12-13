# Where first-seed geometry validation can stop

Experiment 28, 28 November 2026. In the 24 archived video commands, the first denied request allowed the host to skip 58 of 3,457 proposed direction checks. All 58 belonged to the discarded suffix of window 4,956. The other 23 commands passed every requested check. Across the sample, 7,471 rows retired with 91,858 logical journal events matching the independent scalar capture. [Per-window results and certificate](seed_geometry_rollback.csv) · [Offline replay](seed_geometry_rollback.py)

| Window 4,956 | Read-only preflight | Scalar retirement |
|---|---|---|
| Pops 1–222 | 75 allowed requests | 222 expansions, 4 terminal calls, 71 near-edge calls, 899 heuristic probes, 899 offers and 222 via misses |
| Pop 223, node 3,313,344 | Near direction 0 passed. Near direction 1 denied. Both observations enter the certificate. | The whole row returns to scalar search at its original queue key, 14163173250094501568. Scalar makes both calls. The proposal’s one offer disappears. The scalar row has zero offers. |
| Remaining 257 proposed rows | 58 set bits skipped | All rows discarded. The host resumes from the retired prefix with its original search state. |

The 44 certificate bytes issued from the packed mask return match the earlier full-mask certificate exactly. Its digest still binds the proposed suffix to the original command. Stopping the geometry predicates leaves packet integrity checks in force. The verifier independently checks the current packet, stage and cursor, ordered scalar keys, labels, offers, heuristic probes, memo fields and geometry call kind and direction. The archived host commit ledger agrees pop by pop. [Earlier certificate](seed_rollback.csv) · [Original scalar and full traces](m5-seed-edge-demand.zip) · [Packed adapter returns and host source](seed_request_packing.zip)

Across all 24 commands, 3,399 preflight calls include the two calls on the denied row. Retirement executes all 389 terminal calls and 3,008 near-edge lookups from the accepted rows. The host’s terminal call increments its exact-check counter. A near-edge call increments its lookup counter and consults the live owner cache. A miss increments the miss counter and fills an available slot with the owner. A permit bit alone cannot reproduce those effects. A fresh 37-entry directed-answer cache per command serves one read-only repeat in window 20,830. Both occurrences still retire. Geometry and rules must stay fixed within that packet. [Geometry cache assumptions](seed_geometry_cache.md)

Once all remaining mask bytes are known to be zero, geometry preflight may finish. In 18 commands, 522 accepted rows followed the final request. Those rows still retire their expansions, probes, label writes, pushes, via and site effects. The sample totals include 22,016 probes, 22,016 offers and 6,674 via misses. A host rekey before a row takes precedence even if its mask is empty. The old-stage row and suffix then return to the host for queue reconstruction. Tests cover a rekey before the first row, before a requested row and before an empty-mask row. [Focused tests](seed_geometry_rollback_test.py)

This offline comparison uses the archived call kind and Boolean for each request. It checks the ordered logical journal of each retained prefix and joins it to the original scalar continuation through the end of its capture. The captures omit per-lookup cache owner values and miss outcomes, so the contract preserves those effects by calling the original retiring operations. Integration still needs a live stage and cursor check at the point of retirement. The experiment provides counts from one video sample.

Reproduce from this directory with Python 3.10 or later.

```sh
python3 -B seed_geometry_rollback.py | cmp - seed_geometry_rollback.csv
python3 -B -m unittest seed_geometry_rollback_test seed_request_packing_test test_seed_rollback test_seed_geometry_cache
```
