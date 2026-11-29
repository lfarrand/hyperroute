# Complete exits from the first seed on video

Investigation items 8 and 21, 28 November 2026, checked at `9dea9fac`. Four of the 24 sampled windows fit entirely in the 1,024-row scalar capture. Window **20,316** also fits in the portable full-tile command. It exhausted the queue after 348 expansions. The three successful searches have complete scalar offers and parent walks. Their portable commands all stopped before the goal. [Per-case CSV](seed_complete_exit.csv)

| Window | Phase | Portable rows / scalar pops | Scalar exit | Path nodes | Terminal calls | Near-edge lookups / misses | Fresh via checks |
|---:|---|---:|---|---:|---:|---:|---:|
| 7,971 | Negotiation | 96 / 758 | Goal | 96 | 6 | 42 / 0 | 701 |
| 16,982 | Negotiation | 92 / 270 | Goal | 55 | 5 | 37 / 0 | 191 |
| 20,316 | Second chance | 348 / 348 | Empty | 0 | 2 | 97 / 0 | 321 |
| 21,004 | Second chance | 218 / 260 | Goal | 87 | 24 | 81 / 0 | 140 |

## The failed search

Window 20,316 started with 15 keys, all present. Adding 428 planar offers gives 443 keys. Removing the 348 accepted minima and 95 stale entries accounts for all 443. Every accepted key reproduced the ordered digest. The replay reproduced all 428 ordered probes, the recorded portable commit for every pop, and the final full-tile snapshot. The portable stop code was 6. The independent scalar parent-walk stream has a zero-length entry for this window. All accepted positions were inside the window border, so the host receives `found=false` and `met_edge=false`. The latter matters to the caller’s decision about widening a failed search. [First-seed scalar and portable captures](m5-seed-edge-demand.zip)

The archive records **99** directed geometry calls at their scalar pop and direction. Two were terminal exact checks. The other 97 called the native near-edge blocker. All returned an allowed edge. The portable direction masks and ordered host validations reproduce all 99. A separate run with identical ordered window digests marked every accepted pop that incremented the native edge-miss counter. Its count for this window was **zero**. That establishes 97 lookups, zero misses and zero persistent blocker-cache fills during these pops. The 97 answers alone could establish none of the cache outcomes. The callback marks count pops containing an event, so a *positive* edge-miss tally would need call-level evidence for the exact number of misses. [Callback instrumentation](pop_callbacks.py) · [Callback ledger](m4-pop-callbacks.zip)

The 321 via requests each computed a fresh site memo in generation 20,317. Of those, 232 stored illegal occupancy. No via was offered. The callback ledger also gives zero via-spacing parent-walk pops and zero rekeys. Via-site memos are separate from the shared near-edge blocker cache. The reported 348 expansions exclude stale keys. The 428 offers and their probes describe internal work and the audit digest identifies its ordering.

## The three successful exits

The replay removes ordered minima from the seed heap, uses the scalar offers to write labels and push new keys, and follows the latest parent of each node from the popped goal back to a captured source. It reverses the walk and compares every node to the independent explicit-CPU path in the path-only archive. The whole sequence of 22,410 indexed identities and digests agrees across the seed oracle, full portable route, callback run and path oracle. The CSV includes source, goal and SHA-256 of each uncompressed little-endian path. [Path-only archive](m4-path-only-exit.zip)

| Window | Source → goal node | Scalar pops / offer writes outside staged tiles | Known keys left at goal | Packed path B |
|---:|---|---:|---:|---:|
| 7,971 | 2,253,928 → 1,926,655 | 391 / 2,053 | 2,881 | 52 |
| 16,982 | 3,327,359 → 3,368,645 | 126 / 444 | 639 | 31 |
| 21,004 | 10,251,268 → 9,954,998 | 41 / 123 | 657 | 47 |

The three portable stop codes were 1 (tile boundary). Outside those prefixes, the scalar oracle supplies offer priorities, costs, flags, parents and memo results. It permits an ordered replay and an exact path comparison. Computing the missing relaxations from device inputs remains open. In 21,004 the packet held 256 initial keys and the first excluded key. Every popped key was strictly below that floor. The 657 remaining known keys exclude the unseen seeds. Exhaustion would require all seeds, but reaching this goal in order does not require popping them.

The path-only experiment separately verified 405 negotiation and 69 second-chance Metal paths and 36 failed second-chance returns. Its Metal selection contains none of these four ordinals. For the three successful candidates the independent path evidence is the original scalar stream. A completed Metal or Radeon search for any of the three would be new evidence. [Independent path archive verifier](path_exit_check.py)

## What the host needs at a completed exit

For these single-worker searches, the host already knows the window, net, generation, search role and seed-stage work. For the accepted fine-search work it needs the following.

- Return the success and border bits and the accepted expansion delta, including the goal pop on success. The normal caller can then account for search/failure totals, expansion budgets and repeat records.
- Return the number of fresh via checks. Ordinary memo hits do not increment this counter. For example, window 21,004 had 230 via-request pops and only 140 fresh checks. The next search advances the generation and clears the heap. At a completed exit the generation-local costs, parents, expanded bits, heap keys and via memo values may expire after producing the path. Preserve the host’s persistent terminal, goal, neck and target flags, site ownership and usual generation-wrap handling.
- Retire the directed geometry effects exactly once. Charging the 2 terminal checks and 97 near lookups is sufficient for their counters in 20,316 **if** the host can establish all answers and the zero-miss state of its own cache. Otherwise replay the normal directed predicates in order, validate their answers and let them charge their own counters and fill the correct native slots. A validation-only probe and an allowed Boolean do not identify a cached owner. A denied edge needs rollback or fallback before any optimistic result can retire.
- On success supply the complete source-to-goal path for normal downstream checks and routing. A goal node alone would require returning or retaining the parent chain. On failure transmit no path payload. The caller consumes the path only on success.

The sample receipt assumes a known window and externally framed byte length. Two little-endian 16-bit words carry the accepted pop count (14 bits), border and success bits, and fresh via-check count. If the host has already validated **and retired** geometry, the four-byte fixed part plus the packed path costs **56, 35, 4 and 51 bytes** in table order. Keeping geometry in the receipt adds a 16-bit call count and four bytes per ordered request (28-bit layer-bearing source, terminal bit and three direction bits). Those four complete frames round-trip at **250, 205, 402 and 473 bytes**. A path starts with a 32-bit source. Each following nibble gives a planar direction or destination layer, low nibble first with a final high F for padding. These are example encodings for this evidence, with no measured transport or timing. [Replay and receipt](seed_complete_exit.py)

The receipt describes a completed all-allowed exit. It omits command identity, integrity protection, per-pop request boundaries, missing-tile data, label checkpoints and ordered audit traces. A prefix that resumes in the same generation needs its live heap, node and site effects. Enabling corridor expansion-footprint profiling requires the expanded cells. Rekeys, cancellation or a heuristic failure can also change the exit or its effects. The next integration check would execute a complete successful device search with the missing tile inputs, then retire its receipt through the normal caller and compare the downstream report and copper.

## Reproduction

Run from this directory. The first command regenerates the CSV on standard output and compares it with the saved file. The final command reopens the original path-only Metal selection as a separate check. [Focused tests](test_seed_complete_exit.py)

```sh
python3 -B seed_complete_exit.py | diff -u seed_complete_exit.csv -
python3 -B -m unittest test_seed_complete_exit test_seed_edge_evidence test_path_exit
python3 -B path_exit_check.py
```

| Archive | SHA-256 |
|---|---|
| m5-seed-edge-demand.zip | `5db0f00997f05e34e5ef43a5dd56cf55e30aee5043bc9af241e01c2504557602` |
| m4-pop-callbacks.zip | `b6b97e5f020ca242e91712ee09466375c8f59a519e1e8a9e5bd57633867ae845` |
| m4-path-only-exit.zip | `6d49620907d98de5dda7d83851cd753710744b7d32ab3f80f69aa90332bca2a8` |
