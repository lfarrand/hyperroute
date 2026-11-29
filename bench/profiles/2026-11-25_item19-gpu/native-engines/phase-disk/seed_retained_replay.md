# Retained input and scalar retirement on video

Work-plan experiment 35, 28 November 2026. Across 24 archived full-tile commands, the receiver reconstructed every original input from 635,760 bytes. Exact-content retention saved 15,996 bytes (2.45%) against 651,756 cold bytes, including the controls. The host retired 7,471 of 7,729 proposed pops. Its 91,858 ordered journal events matched the independent scalar arm, and the captured host commit log agreed on every retired pop. [Per-window ledger](seed_retained_replay.csv) · [Replay prototype](seed_retained_replay.py)

| Sample | Cold input B | Retained input B | Definition hits / evictions | Geometry hits / preflight calls | Retired / proposed pops | Scalar journal events |
|---|---:|---:|---:|---:|---:|---:|
| 12 negotiation commands | 316,540 | 311,512 | 470 / 4,041 | 0 / 1,529 | 3,614 / 3,872 | 45,072 |
| 12 second-chance commands | 335,216 | 324,248 | 846 / 5,225 | 1 / 1,870 | 3,857 / 3,857 | 46,786 |
| Both phases | 651,756 | 635,760 | 1,316 / 9,266 | 1 / 3,399 | 7,471 / 7,729 | 91,858 |

The sender and receiver started with separate empty 1,024-slot banks. The sender used the current field contents on each upload. The receiver expanded the retained stream to the exact cold wire and then to the independently archived dense image. The check also covered the producer’s separate heuristic command, every resident slot and the LRU order after each packet. The 23 successive sample boundaries changed both net and generation. Across those boundaries the endpoints transmitted 10,290 literal definitions in total, including the initial fill. [Input codec and lifetime assumptions](seed_field_reuse.md)

The same replay decoded the archived packed returns (2,635,796 bytes). The single denial generated a 44-byte rollback certificate. Window 4,956 retained 222 rows and discarded 258, beginning at pop 223. The 77 preflight observations included both calls on pop 223. Only the 75 calls on earlier rows entered retirement. Across the 24 commands, the 37-entry net-tagged geometry cache served one read-only hit, on window 20,830. It evicted 3,361 entries. All 3,397 retiring geometry calls remained in the journal. Joining the accepted writes to the 14,645 recorded scalar continuation rows reproduced the entire captured journal in order. [Static-geometry key](seed_geometry_cache.md) · [Retirement oracle](seed_geometry_rollback.md)

## Integration contract

- Keep the dictionary immutable by content. Compare mode and every packed word of the current vector before sending a slot. Speculative search writes need separate storage. The receiver reconstructs changed occupancy even at an unchanged address and generation.
- Associate each return with the specific in-flight command, including its auxiliary heuristic payload. The replay compares the SHA-256 of the producer’s pinned wire with the reconstructed wire. The digest and dense comparison are offline witnesses. The reported bytes cover the retained input codec, packed return and rollback certificate. A deployed transport would also need to account for its own command identity and acknowledgment.
- Validate directed geometry against the current endpoint flags under a fixed geometry/rules epoch and net. Reset both banks and geometry answers when the board, mapping, rules, algorithm or format changes. A net change selects different geometry keys. A search or occupancy transition replaces the outstanding command. Only exact-content definitions and applicable static geometry answers may survive.
- Stage both endpoint updates. A malformed command, a stale reply or a lost attempt requires retry from the last acknowledged state or a coordinated cold reset. The replay has one host owner and one in-flight command. Under that assumption it can check the current host token and publish the verified prefix once. Its token includes the wire, start cursor and host invalidation epochs. Every replacement invalidates the prior token, including a transition back to identical bytes. In a native implementation all relevant host mutations must advance or replace that token before retirement.
- Retire through the scalar operations for expansions, labels, queue pushes, probes and geometry/cache accounting. The scalar oracle records ordered calls but omits per-lookup native cache owners and miss outcomes. A validated permit bit cannot supply those effects. A denied row resumes at scalar with none of its speculative writes. A rekey returns to the current-stage scalar owner.

## Negative checks and scope

Focused tests changed the net at a fixed generation and then changed the geometry epoch for the same net, forcing opposite decisions on one directed edge. A single changed occupancy vector forced one new definition at the same generation. Small banks forced field and geometry evictions. The verifier rejected a valid but incorrect occupied slot, a changed accepted label, a changed heuristic payload with the same dense image, and stale acknowledgments after changes to net, generation, occupancy, heuristic stage, cursor and rules. An away-and-back occupancy change also invalidated the pending acknowledgment. A valid retry succeeded after corruption, a duplicate retirement failed, and a forced rekey before the first pop produced an empty journal. [Tests](seed_retained_replay_test.py)

The sample consists of 24 chronological strata on one video route. Intervening commands could change either cache’s contents. This offline experiment supplies correctness and transfer counts for that sample. Live integration still needs synchronized ownership, native scalar side effects and full-route verification. No host routing or timing was run.

```sh
python3 -B seed_retained_replay.py | cmp - seed_retained_replay.csv
python3 -B -m unittest seed_retained_replay_test seed_geometry_rollback_test test_seed_geometry_cache test_seed_field_reuse test_seed_rollback
```
