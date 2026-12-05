# Successful first-seed handback on video

Work-plan experiment 37, 28 November 2026. The portable CPU diagnostic completed negotiation window 16,982 by returning the goal and its 55-node path to the host. Across the complete video route, the original scalar copper, full logical report, 22,410 ordered window digests and modes, and every returned path matched. A fresh KiCad 10.0.8 import of the session reported 1,347 of 1,458 connections routed, 5,371 tracks, 707 vias and zero new violations. [Result](seed_goal_handback_result.json) · [Captured route and import](seed_goal_handback.zip)

## Complete and partial handbacks

The selector offered work in 24 first-seed windows. Only window 16,982 returned a goal. Thirteen proposals reached the prefix limit and ten returned the kernel’s outside-state stop (code 1). The host retired 8,723 of 8,981 proposed pops, counting the goal once in each total. All 258 discarded rows came from one proposal. This selector produced zero complete empty-queue returns. The earlier empty-queue fixture used a different tile selection. [Selector control](seed_coupled_route.md) · [Earlier empty return](seed_host_handback.md)

| Window | Observed handback | Scalar comparison |
|---|---|---|
| 16,982 · negotiate 14 | 269 ordinary pops followed by goal key 14010383842988484293. The 232-byte receipt carries the key, length and 55 node indices from source 3,327,359 to goal 3,368,645. | 270 expansions, 996 offers and 996 probes. The host charged 191 fresh via checks, 5 exact checks, 37 edge-cache lookups and 0 misses. No pop touched the window border. Queue replay found 639 remaining keys after the goal. |
| 4,956 · negotiation | Geometry denied direction 1 at node 3,313,344 in row 223. The host committed the first 222 rows of 480 and continued the search. | The next eligible scalar key was 14163173250094501568. All 258 remaining rows were excluded from the host commit ledger. |

The verifier decodes all 24 returns, compares every accepted prefix and its probes with the independent scalar rows, and checks the geometry calls in order through the first denial. For the complete return it also compares the ordered key digest, queue minima, parent path, scalar callbacks and host counter deltas. For the other windows it compares each commit and batch boundary with the selected-layout control. [Verifier](seed_goal_handback_verify.py) · [Scalar packets](m5-seed-edge-demand.zip) · [Scalar callbacks](m4-pop-callbacks.zip)

## Whole-route evidence

The route used one worker on an 18-logical-CPU Apple M5 Max. The archived arm64 Release build used Apple Clang 21.0.0, disabled floating-point contraction and linked the portable CPU implementation of the prefix kernel. Large pages were requested and reported unsupported. The process journal identifies the router PID, parent and command. The patch reproduces all eight changed or added source files from the selected-layout source archive. The archive retains the built image, build settings, process journal, raw route outputs, packet fixtures, all proposal captures, path stream and import log. [Diagnostic patch](seed_goal_handback.patch) · [Source, image and archive SHA-256 pins](seed_goal_handback_pins.json)

The full logical JSON matched the original one-worker CPU, the scalar edge oracle, the previous selector and the explicit CPU path oracle, including all 715,034,267 expansions. The comparison excludes clocks, I/O filenames and OS page-allocation details. Canonical session SHA-256 was `4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7`. The 20,252,276-byte path stream matched the explicit CPU oracle byte for byte, including 21,170 successful paths and 1,240 zero-length failure records. Its SHA-256 was `8fced0eba8fb35786f282f23c9c9ac652a566ceb65c3e25b0623d438234b2cee`. [Original path oracle](m4-path-only-exit.zip)

The archived fresh import matched the scalar capture field for field. The stripped board, exported DSN and project matched their original hashes, and the export had no custom rules file. KiCad counted 111 unconnected connections, 27,336.7 mm of track and zero off-board connections. Both baseline and routed error counts were zero. [KiCad import procedure](seed_coupled_route_import.py) · [Import values and board pins](seed_goal_handback_result.json)

| One instrumented Mac trial | Seconds |
|---|---:|
| Negotiation, sum of 15 iterations | 70.84138 |
| Second chance | 16.61220 |
| Sum of those two phases in this trial | 87.45358 |
| Router-reported time | 103.469 |
| Whole process, launch through exit | 103.642948792 |

These clocks document the captured correctness run. The release timing targets require separate StudyPC measurements.

## Reproduce the checks

From this directory, reopen the zip and rebuild the portable packet tests with a C++20 compiler using the following commands.

```sh
python3 -B seed_goal_handback_verify.py seed_goal_handback.zip | diff -u seed_goal_handback_result.json -
python3 -B -m unittest -v seed_goal_handback_tests
```

The packet tests re-execute both captured commands and compare the wire, return, ordered probes and audit tile image byte for byte. Negative cases cover a denied prefix, incomplete acceptance, an impending stage transition, a stale generation, a wrong goal priority, a damaged parent path, a missing source or receipt, an earlier or unmarked goal, and queue exhaustion. Synthetic checks exercise duplicate stale keys, node-index tie order, excluded-floor equality, a source that is already the goal, and a mismatched stop reason. Separate corruption tests reject missing or duplicate handback records, changed counters, damaged frames, paths, source and import data. [C++ cases](seed_goal_handback_test.cpp) · [Test runner](seed_goal_handback_tests.py)

Before enabling this path in a native build, carry the receipt through the device interface and verify the same whole-route evidence there. This diagnostic preserves native price polling by disabling complete handback in native builds.
