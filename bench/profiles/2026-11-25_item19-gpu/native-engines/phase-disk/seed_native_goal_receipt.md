# First-seed goal and empty returns through the Radeon interface

28 November 2026. Portable emulation of the native host adapter, DLL and kernel reproduced all 24 archived coupled commands from video and one older full-tile empty search. The coupled commands proposed 8,980 ordinary pops and geometry accepted 8,722. The goal adds one expansion to each count. [Packet ledger and hashes](seed_native_goal_receipt_result.json) · [Original scalar and KiCad comparisons](seed_goal_handback.md)

| Layout and window | Result at host | Receipt bytes | Separate snapshot bytes |
|---|---|---:|---:|
| Coupled 16,982 | 269 ordinary rows, then goal key 14010383842988484293. All 55 path nodes matched the archive. | 37,012 | 888,588 |
| Coupled 4,956 | Denial on row 223. The host accepted 222 of the 480 proposed rows. | 70,652 | 888,148 |
| Coupled 20,316 | Outside the selected tiles after 334 rows. Scalar continuation required. | 22,464 | 887,724 |
| Original full tiles 20,316 | Empty queue after 348 rows. The host certified the exhausted frontier, accounted for every row and released the window once. | 23,484 | 887,724 |

The versioned DLL entry takes caller-owned output and a capacity in 32-bit words. A 16-byte header gives the occupied words, ordinary row count, stop and path length. The device writes only the occupied row and probe fields, four direction masks per word and, for a proven goal, its key and source-to-goal path. The hard bounds are 480 ordinary rows and 481 path nodes. The host checks the header before downloading its body, verifies the geometry prefix and replays the queue certificate before accepting a complete window. The snapshot is a separate mandatory diagnostic download. [Native source overlay](seed_native_goal_receipt.patch) · [Archive and source SHA-256 pins](seed_native_goal_receipt_pins.json)

**Native price eligibility remains open.** The single-worker diagnostic requires `HR_SEED_NATIVE_GOAL_RECEIPT=1` and a quiet price queue before launching the prefix. It checks the current window's pending flag, output pointer and poll counter, and the engine's outstanding flag for work carried from an earlier window. A pending price operation takes the scalar loop from pop one. The guard reads host state without querying the driver. Window 16,982 spans 110 × 66 × 4 = 29,040 price cells, inside the native submission range of 256–65,536. The recorded portable goal therefore establishes no native acceptance rate.

The replay passed ASan and UBSan. It compared the actual host upload, receipt, decoded rows, probes, masks, and snapshot with archived bytes, verified the complete sequence of requested geometry through the first denial, and reused emulated DLL storage across all 25 cases. Negative cases covered malformed lengths and stops, short output capacity, stale generation and progress, an excluded queue minimum, incomplete acceptance, a corrupt goal key or chain and unresolved prices. The archived price engine ran against a scripted driver, including a previous busy command. The native router translation unit passed a syntax check with declarations for Windows tracing. [Packet and fallback tests](seed_native_goal_receipt_test.cpp) · [Scripted price engine test](seed_native_goal_receipt_prices.cpp)

Reproduce from this directory on the Mac with the following command.

```sh
python3 -B seed_native_goal_receipt.py | diff -u seed_native_goal_receipt_result.json -
```

Before enabling handback on StudyPC, build the pinned overlay for gfx1201 and compare one-worker scalar and enabled controls with the same coupled selector. Record the actual price submission, outstanding state, scheduled polls, ready pop and consumption at sampled windows, alongside receipts and upload, command, return and audit intervals. Confirm the full report, ordered pops, paths, copper and fresh KiCad DRC. If window 16,982 has a pending price batch, scalar completion there is the required result. This recovery ran packet fixtures on the Mac. Radeon execution, whole-route correctness and native timing remain unmeasured for this overlay.
