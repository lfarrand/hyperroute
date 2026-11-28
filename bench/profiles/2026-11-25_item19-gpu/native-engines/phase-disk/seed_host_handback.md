# Returning a completed first-seed search to the host

**Item 31.** The complete-exit and rollback oracles distinguish four outcomes. The three scalar successes return paths of 96, 55 and 87 nodes. The empty search returns a failure with 348 expansions. The denial and the rekey require a live continuation. The contract below was tested on the six video windows and on synthetic invalidation and cache cases. [Complete scalar exits](seed_complete_exit.csv) · [Rollback certificates](seed_rollback.csv)

**Item 37.** The portable diagnostic now returns directly from a fully validated, untruncated, stage-zero empty queue. In the packet test, window 20,316 took that branch. It retained the scalar expansion digest and border bit, charged 321 fresh via checks and retired 99 directed geometry requests. It cleared the host heap and skipped all 428 host offer writes. The other five windows exercised partial retirement. [Reusable patch against the archived diagnostic](seed_host_handback.patch) · [Per-window evidence and hashes](seed_host_handback.csv)

## Item 31. Host contract

The command belongs to one router, one active window and one worker with frozen maps. Capture the identity before dispatch. Immediately before retirement compare the search generation, window ordinal, net, map epoch, heuristic stage, corridor and forbid generations, barred-cell count, goal and own-via hashes, expansion cursor and first eligible queue key. Check the position and actual minimum again at each partial row. The single worker owns the geometry, rules, window bounds, prices and heap throughout the synchronous call. Reusing this contract across workers or asynchronous commands would require ownership or locking spanning validation and application.

| Outcome | Caller-visible result | Search state at the boundary |
|---|---|---|
| Complete success | Return true and the entire ordered source-to-goal path. Debit the goal pop. Preserve the border bit even on the goal. | Check the parents lead to a source. A truncated seed queue can establish the goal only when every consumed minimum is strictly below its first excluded key. Pending keys may expire at exit. |
| Complete failure | Return false, with the expansion delta and accumulated border bit. The caller reads the path only on success. | Require every seed and exhaust every eligible key. Stale keys contribute zero expansions. The next search increments the generation, clears the heap, and clears marks on generation wrap. Preserve terminal, goal, neck, target and own-via marks. |
| First denied request | Keep only wholly accepted rows. Even a passing check on the denied row is read-only. | Discard the proposed tile snapshot. Preserve the exact queued keys, expanded flags, labels, parents, via-valid bit and per-site generation/occupancy produced by the retained rows. The scalar loop handles the denied row from its original minimum. |
| Rekey | Charge only the old-stage rows committed before the transition. Leave the window open. | Invalidate the pending command, cursor, tile mirror and installed bounds. The existing scalar rekey keeps the boundary node, drops stale entries, sorts/deduplicates live nodes, recomputes their priorities and continues under the new heuristic. |

The host accounts for each accepted pop exactly once, including ordered trace, per-stage and suffix counters, expansions, border and fresh via checks. The ordinary search caller owns the search/failure and repeat records, per-role failure expansions, budget consumption and widening decision. It receives the window's Boolean and counter delta once. Successful complete receipts were checked against independent parent walks and path hashes. The current portable command stops before emitting a goal row or path, so its goal stop cannot authorize a complete return.

Validate every requested direction in order, using both endpoints' live terminal flags. At retirement call the ordinary terminal predicate or native near-edge blocker. These calls own the counters and the persistent numeric blocker cache. The completed stage-zero path can omit replaying pure octile probes and generation-local label and via-site writes. A same-generation continuation must replay heuristic probes in order, preserve repeated label writes and push each offered priority/node pair. The summary in the CSV counts host operations. For example, the empty search made 428 device offers and replayed zero host offers.

The complete branch requires the first seed, all rows accepted, a complete seed queue, stage zero, and no due coarse or fine trigger through the last accepted pop. A trigger at exactly the last pop can run before the host drains stale keys. Corridor footprint profiling, speculative cancellation and native price polling stay on the ordinary row loop. An unexpected identity mismatch discards the mirror and fails the diagnostic before accepting the stale row. A scheduled rekey takes the ordinary transition.

## Item 37. Captured cases

| Window | Portable disposition | Rows retired / proposed | Geometry calls retired (terminal / near) | Fresh via checks | Captured keys remaining |
|---:|---|---:|---:|---:|---:|
| 7,971 | Tile fallback | 96 / 96 | 6 / 27 | 96 | 432 |
| 16,982 | Tile fallback | 92 / 92 | 5 / 37 | 92 | 425 |
| 20,316 | Complete empty exit | 348 / 348 | 2 / 97 | 321 | 0 |
| 21,004 | Tile fallback | 218 / 218 | 22 / 68 | 100 | 576 plus unseen seeds |
| 4,956 | Near-edge denial | 222 / 480 | 4 / 71 | 222 | 580 |
| 19,950 | Forced rekey | 2 / 343 | 0 / 0 | 0 | 258 plus unseen keys |

**Window 20,316.** All 15 seeds and 428 offers are accounted for by 348 accepted minima and 95 stale pops. The accepted positions are interior. The shared handback code returned the empty disposition, cleared the heap and speculative tile mirror, charged fresh via checks and expansions and emitted the original ordered-key digest. The entry tile image remained byte-identical on the host fixture. The archived scalar callback ledger independently establishes zero near-edge misses for this window. [Scalar callback and queue evidence](seed_complete_exit.md)

**Denial and rekey.** At window 4,956 the test checked 77 requests. It replayed the 75 belonging to complete rows, recovered all 580 keys including duplicates and stale entries, and matched the next eligible scalar key, 14163173250094501568. The 258 rejected rows made zero host writes. At window 19,950 it consumed the earlier archived coarse command's first two rows, applied four offers, and rejected the next old-stage row after changing the stage. The first discarded old key was 14274401663133419063. The prior paired route establishes the 5,684-pop fine continuation. This packet replay ends at the transition. [Earlier forced transition](m5-fused-bound-rekey.zip)

**Three successful scalar controls.** The complete scalar totals were 758, 270 and 260 expansions. Their prefixes stopped at 96, 92 and 218. The test checked the complete paths separately, using the source-to-goal stream from the path-only archive. For each prefix it compared the actual retained tile bytes, ordered probes, via validity and remaining captured queue multiset against scalar rows. The CSV identifies the scalar path and the earlier portable stopping point separately. [Complete paths and counters](seed_complete_exit.md)

**Native cache control.** A synthetic two-cell pad owned by net 1 exercised the diagnostic's actual geometry function. Read-only checks allowed net 1 and denied net 0 while leaving the slot unknown and both counters at zero. A change of map epoch after validation also left the slot cold. An accepted replay filled the reverse endpoint slot with owner 1 and recorded one lookup and one miss. A reverse-direction check for net 0 hit that slot and denied passage. Marking the endpoint terminal selected the exact predicate and charged one exact check on retirement. The captured-window fixture uses the recorded scalar geometry answers. Its order and kind are checked; its inputs do not contain the original board index and per-call numeric blocker-cache contents.

## Reproduction and limits

From this directory on the Mac, the runner verifies the source archive SHA-256, expands only its diagnostic source into a fresh private directory, applies the patch, then builds the portable router and the packet test against the same C++ library. Five first-seed commands are freshly encoded and executed. Their wire bytes, rows, probes and masks must match the archived commands. The rekey uses the older captured command and trusted transition ordinal. The test-only target uses compiler access to the private blocker cache for the synthetic control. The build used Apple Clang 21.0.0, CMake 4.5.1, Python 3.15.2 and disabled floating-point contraction. [Runner](seed_host_handback.py) · [C++ tests](seed_host_handback_test.cpp) · [Pinned source archive](m5-seed-edge-demand.zip)

```sh
python3 -B seed_host_handback.py | diff -u seed_host_handback.csv -
python3 -B -m unittest test_seed_complete_exit test_seed_rollback test_seed_edge_evidence test_fused_bound
```

Pass `--private NEW_DIRECTORY` to retain the patched source, build log, binaries, host snapshots and the exact remaining keys for every case. The six rows describe packet-level host retirement. Whole-route caller accounting, session equality, ordered window reports and a fresh KiCad import remain to be checked with this patch before integration. There is no timing result for this change.
