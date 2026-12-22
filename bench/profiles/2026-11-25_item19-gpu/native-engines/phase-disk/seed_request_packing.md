# Packed geometry requests on the first forward seed

On one complete video correctness route on the Apple M5 Max, four 8-bit geometry request masks fit in one 32-bit word. Across 24 first-seed proposals the aligned mask return fell from 30,916 to 7,744 bytes, a saving of 23,172 bytes (75% of the mask field, 0.87% of the occupied proposal bytes). The portable adapter returned 2,635,796 proposal bytes plus 21,331,656 bytes of diagnostic state. No request, retired expansion or fallback changed. [Per-window counts](seed_request_packing.csv) · [Source, image, original scalar report and sessions, raw results, import and manifests](seed_request_packing.zip)

## What crossed the adapter

For N proposed rows, the contiguous return consists of two 32-bit header words, N fixed 73-word rows, N fixed 12-word probe records, and ceil(N/4) mask words. Direction d is bit d. The first row in each group takes the low byte, and unused final bytes are zero. The diagnostic saves exactly the returned vector and records its size at the adapter. With 480 rows, the largest proposal was 163,688 bytes versus 165,128 occupied bytes in the old layout. The largest return including its separate dense audit was 1,054,396 bytes, at windows 1,811 and 20,830.

| First-seed bytes | Negotiation, 12 entries | Second chance, 12 entries | Total |
|---|---:|---:|---:|
| Encoded input | 316,540 | 335,216 | 651,756 |
| Old 32-bit masks | 15,488 | 15,428 | 30,916 |
| Packed masks including padding | 3,876 | 3,868 | 7,744 |
| Old occupied proposal slots, masks included | 1,332,064 | 1,326,904 | 2,658,968 |
| Captured contiguous proposal | 1,320,452 | 1,315,344 | 2,635,796 |
| Separate captured audit | 10,663,952 | 10,667,704 | 21,331,656 |
| Total returned | 11,984,404 | 11,983,048 | 23,967,452 |

The old adapter gave the portable kernel a pointer into a 352,264-byte host buffer on each call. Its logged return count covered the header and occupied row/probe slots only. Adding the separately recorded 32-bit masks gives the comparable old occupied size. The old buffer capacity includes gaps for unused rows. Neither allocation size nor the old log measures a physical device transfer. The candidate preserves fixed row and probe slots and adds 15 bytes of final mask padding across the sample. The audit and the host's local audit mirror have equal sizes. Only the audit crosses the adapter. [Original full and scalar runs](m5-seed-edge-demand.zip)

## Retirement and whole-route verification

The independent scalar oracle matched the rows and probes for all 7,471 retired pops. All 7,729 proposed rows, probes and masks matched the previous full arm, including its speculative suffix. Replaying each proposal into its initial tile image reproduced the returned state word for word. The two live arms recorded identical ordered commit and preflight traces. [Replay code](seed_request_packing.py) · [Original scalar row and probe captures](m5-cold-seed-tiles.zip)

| Host work | Negotiation | Second chance | Total |
|---|---:|---:|---:|
| Proposed / retired pops | 3,872 / 3,614 | 3,857 / 3,857 | 7,729 / 7,471 |
| Direction bits in proposals | 1,587 | 1,870 | 3,457 |
| Read-only preflight, terminal / near | 130 / 1,399 | 259 / 1,611 | 389 / 3,010 |
| Retirement replay, terminal / near | 130 / 1,397 | 259 / 1,611 | 389 / 3,008 |

At window 4,956 the first 222 rows retired. On row 223, direction 0 passed and direction 1 failed at node 3,313,344. The host discarded that row and the remaining 257, then resumed scalar search. The two preflight calls on row 223 account for the difference between 3,399 checks and 3,397 retirement replays. Packing changed neither the checks nor their order.

The complete non-time report agreed with the original CPU report and the scalar and full diagnostics, including 37,011 searches and 715,034,267 expansions. All 22,410 ordered window digests and modes agreed. The canonical SES hash was `4da8408e2ef04ce2257ec60f0d8bd2f098f00c3fe1af333f572a8114f7f1a6a7` for all four sessions. Fresh KiCad 10.0.8 import and DRC on the same stripped export gave 1,347/1,458 connections, 5,371 tracks, 707 vias and zero new violations.

## Diagnostic trial clocks

Each row records a single one-worker Mac correctness trial, with the phase sum calculated within that run. Large pages were requested and reported unsupported. The route exercised the portable CPU implementation of the prefix kernel. These clocks include diagnostics, and establish no StudyPC or native GPU speed result.

| Mac video trial | Negotiation (s) | Second chance (s) | Phase sum (s) | Whole process (s) |
|---|---:|---:|---:|---:|
| Earlier scalar oracle | 69.68870 | 16.35980 | 86.04850 | 101.816019416 |
| Earlier full masks | 70.89333 | 16.45940 | 87.35273 | 103.457202625 |
| Earlier ring, reference only | 71.08994 | 16.44040 | 87.53034 | 103.420218959 |
| Packed full masks | 71.09728 | 16.82650 | 87.92378 | 104.397009959 |

The candidate built with AppleClang 21.0.0.21000401 in Release mode. Its archived source changes the kernel's mask store, gathers occupied slots into the portable adapter result, decodes those bytes on the host and saves the exact return. The archived image and all source files are pinned in `settings.json`. The replay tests reopen the zip, verify the pins, reconstruct the table and exercise malformed packets and a corrupt unretired mask. Run `python3 -m unittest seed_request_packing_test` from this directory. [Tests](seed_request_packing_test.py)
