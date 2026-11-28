# Sparse return in the portable first-seed adapter

On 28 November 2026 the compiled portable prefix kernel reproduced all 48 archived first-seed proposals with the item 27 return format. All 382,920 packet bytes matched the independent Python encoder. The compiled host decoder recovered every row, ordered probe and geometry mask, including all 258 discarded rows at window 4,956. The 24 full-tile returns used 349,796 bytes versus 2,635,796 with item 25’s fixed row and probe slots. The separate dense diagnostic snapshots matched all 24,808,712 archived bytes across both arms. [Per-command return and audit hashes](seed_portable_return.csv) · [Item 27 byte ledger](seed_combined_wire.md)

| Portable replay | Commands | Proposed / retired | Offers | Return bytes |
|---|---:|---:|---:|---:|
| Full tiles | 24 | 7,729 / 7,471 | 23,074 | 349,796 |
| First ring | 24 | 933 / 933 | 1,475 | 33,124 |

The patch applies to the source in the item 25 archive. In `portable_run` the kernel writes its existing fixed scratch, then the encoder validates occupied records and packs the complete contiguous return. The receiver in `patch_live::run` decodes directly into the host’s `Batch`. Both use the command’s four-layer grid and generation. The kernel scratch, dense audit and host replay still exist. Native device emission, a whole-route check of this image, fresh KiCad import and timing belong to the later integration and qualification items. [Source patch](seed_portable_return.patch) · [Base source and archived full-tile adapter returns](seed_request_packing.zip)

## Bounds checked in the compiled fixture

Each command holds at most 480 rows. A row holds at most 11 probes and 11 offers. The maximum sparse body per row is 39 words, comprising five row-header words, one extended directory and 33 literals. The 12-byte command header and aligned geometry tail give a maximum packet of **75,372 bytes**. A synthetic 480-row command attained this bound, with all 11 destinations and all 33 literals in each row. Its round trip preserved each bit, including NaN payloads, priorities with the sign bit set and all geometry bytes. The largest archived packet was 25,008 bytes in second-chance window 20,032. [Compiled fixture](seed_portable_return_fixture.cpp)

The fixture also exercises the empty packet and rejects short scratch, excess row/probe/offer counts, invalid implicit parents or generations, malformed headers and lengths, illegal directions, offers without probes, missing literals or directories, reserved directory bits, surplus words and dirty final mask padding. AddressSanitizer and UndefinedBehaviorSanitizer passed the synthetic cases and every captured kernel call. The replay compared each retired row and its probes with the independent scalar trace. For the 24 full-tile commands it also reopened item 25’s exact contiguous returns. The archived cut at window 4,956 was 222 of 480 rows and the discarded rows carried 1,058 offers. Replay exercised the complete proposal and speculative snapshot. Host cut and geometry decisions come from the preceding archived diagnostic route. [Driver and pinned inputs](seed_portable_return.py)

## Reproduction

Run the following from this directory with an empty private build directory. The driver verifies both input archives, applies the patch, links the Release router, builds the fixture with Clang and runs individual command replays. The 48-row CSV records the actual return and audit hashes.

```sh
stage=$(mktemp -d)
python3 -B seed_portable_return.py "$stage" > "$stage-results.csv"
cmp "$stage-results.csv" seed_portable_return.csv
```

The local check used Apple Clang 21.0.0 (clang-2100.4.1.1), arm64 and CMake 4.5.1. The patch SHA-256 is `b9ba09f0854a94e9aea16c8d3cd09481dc2dcd259a2422e2ef8bad51f3a46c57`. The linked Release executable SHA-256 in this build was `dfe05ae517dd9b05dab7cf6248064715ff43283ca9394e9c46ce6a8c009ff0d1`.
