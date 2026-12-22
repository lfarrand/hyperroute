# First-seed rollback certificates, 28 November 2026

Two 44-byte certificates reproduced the cuts in archived video searches. Window 4,956 retained 222 of 480 proposed pops at a near-edge denial. Window 19,950 retained two of 343 at a forced heuristic rekey. The verifier returned the accepted rows only after an independent scalar replay agreed with the certificate. The captured host commit log matched each retained pop's expansion number, key, offer count, via misses and probe count. [Exact certificate bytes and counts](seed_rollback.csv) · [Replay](seed_rollback.py)

| Archived cut | First discarded pop and old queue key | Retired / discarded | Geometry calls | Heuristic probes / offers | Via misses | Journal events |
|---|---|---:|---:|---:|---:|---:|
| Near-edge denial, window 4,956 | 223 · 14163173250094501568 | 222 / 258 | 75 | 899 / 899 | 222 | 3,438 |
| Forced rekey, window 19,950 | 8,227 · 14274401663133419063 | 2 / 341 | 0 | 4 / 4 | 0 | 18 |

**Denial.** The independent scalar route and full-tile proposal agreed through pop 222. On pop 223 at node 3,313,344 the read-only validation allowed direction 0 and denied direction 1. Both answers enter the certificate. Neither call retires. The proposal offered node 3,316,790 on this pop, while the scalar row had zero offers. The captured host discarded the speculative snapshot, kept the queue and labels produced by the 222 accepted pops, and resumed scalar expansion at the boundary. Of the 77 validation calls through the denial, only the 71 near and four terminal calls on accepted rows enter the journal. [Proposal, separate scalar trace and host implementation](m5-seed-edge-demand.zip)

**Rekey.** The scalar-only control independently logged the transition after expansion 8,226. The fused arm started at 8,225 and logged two commits. The rekey cleared the cursor and 81 resident tile slots and discarded the remaining 341 pops. The earlier scalar oracle starts at 8,193. Zero-based rows 32 and 33 give the two retained rows, and row 34 gives the next coarse-stage key. The forced run continued for 5,684 scalar fine-stage pops. The older oracle records offer destinations. For these two rows the archived probe counts equal the offer counts, so the four probe destinations are inferred from their offers. The rekey arm predates speculative edge requests and its replay uses zero masks. [Forced scalar and fused logs](m5-fused-bound-rekey.zip) · [Earlier scalar oracle](m4-patch-frontier.zip)

## Tested bytes and retirement

The 12-byte little-endian header stores the retained row count (2 bytes), cause (1 byte, near = 1, terminal = 2, rekey = 3), direction (1 byte, 255 for rekey), and the first discarded queue key (8 bytes, priority bits above node index). The final 32 bytes are SHA-256. The digest binds the header and ordered read-only geometry checks to the command identity. That identity covers the dense entry packet, absolute starting pop, epoch, stop code, row count and every proposed row with its ordered probes and direction mask, including the discarded suffix. The archived stage word supplies the epoch in these two fixtures. The verifier also checks the live packet, starting pop and epoch. [Encoder and verifier](seed_rollback.py)

| Archived input | Dense entry bytes | Returned row stream bytes | Probe stream bytes | Request mask bytes on disk | Certificate bytes |
|---|---:|---:|---:|---:|---:|
| Denial | 888,676 | 60,416 | 9,748 | 1,920 | 44 |
| Rekey | 896,780 | 31,548 | 5,028 | 0 | 44 |

The journal describes logical operations. For each accepted row it records the expansion debit and expanded flag as one event, ordered geometry calls, ordered heuristic probes, a label write and heap push for each offer, a via-validity assignment and miss delta, and the site's generation and occupancy. Calls are counted even when a cache hits. Geometry validation on the rejected row leaves all of these effects to the scalar continuation. Repeated writes remain in order. The 3,438 events for the real denial also agree individually with a journal assembled from the independent scalar rows, probes and edges. [Journal comparison and negative tests](test_seed_rollback.py)

## Deterministic boundary and corruption checks

| Synthetic change | Verified outcome |
|---|---|
| Deny the first request of the 480-row proposal, terminal direction 4 on pop 1 | Zero retained, 480 discarded, empty journal. |
| End the proposal at row 222 and deny its first request, near direction 0 | 221 retained, one discarded, 3,430 journal events. |
| Move the trusted rekey to immediately before pop 8,225 | The original two-row certificate fails. A certificate for the earlier transition returns an empty journal. Changing the first discarded coarse-stage key and recomputing the digest also fails against the scalar oracle. |
| Flip the low bit of each of the 44 real-denial certificate bytes in turn | All 44 mutations fail before a journal is returned. |

The tests also reject stale generation, epoch and cursor, altered accepted-row or boundary keys, and resealed changes to accepted labels, memo fields, probes and request masks. Changing the suffix mask breaks the original digest. Changing a passing geometry call's kind in the reference also breaks replay even when its permit bit is identical. [Focused tests](test_seed_rollback.py)

These checks use two recorded portable commands and synthetic boundary variants. The digest is unkeyed. A verifier needs trusted scalar answers and a current host identity to decide what may retire. Scalar agreement extends through the accepted prefix and the boundary decision. The suffix is bound to the submitted bytes and discarded. Before native use, the host must establish that the identity and rollback boundary still hold when it applies the journal, including invalidation between verification and commit. The journal groups side effects and leaves actual cache updates, normal scalar continuation and fine-stage reconstruction to the router. Packet lengths above describe offline evidence. Transfer, replay cost and native timing remain unmeasured.

Run from this directory. The first command compares both generated certificates with the stored CSV byte for byte. The tests also reopen the archived route reports, sessions and import results.

```sh
python3 -B seed_rollback.py | cmp - seed_rollback.csv
python3 -B -m unittest test_seed_rollback test_seed_edge_evidence test_fused_bound
```
