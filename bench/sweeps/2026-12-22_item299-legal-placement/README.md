# Item 299: legal placement on curved outlines and dense boards

The PC was in use. This record makes no speed claims.
The base is `main` at `5dc17aea`. The runs use the eight KiCad 10.0.9 demos, the trials of
[item 178](../2026-12-20_item178-demo-placement/README.md), equal weights with seed 1, and inferred weights with seeds 1 to 3.
That gives 68 placements. No run routed a board.

## Placements that were not legal

| Board | Trial | Runs | Placed before | Outside the outline before | Placed now | Outside the outline now | Legal now |
|---|---|---:|---|---|---|---|---|
| StickHub | all | 4 | 88/94 | J3, J4, J5, J6, J7, J8 | 93/94 | J8 | no |
| StickHub | synthetic_missing | 4 | 9/10 | J7 | 9/10 | J7 | no |
| complex_hierarchy | all | 4 | 62/68 | P101, P102, P201, P202, P301, P302 | 68/68 | none | yes |
| ecc83-pp | all | 4 | 11/15, 12/15 | P5, P6, P7, P8; P6, P7, P8 | 15/15 | none | yes |
| multichannel_mixer-unrouted | all | 4 | 113/114 | J5; J9 | 114/114 | none | yes |
| video | synthetic_missing | 3 | 18/19 | U10 | 19/19 | none | yes |

An unplaced part keeps its staged position off the board, so it is outside the outline.

`StickHub` keeps one part without a position. The report names the part and the reason:

- All parts movable: `J8` fits on a board edge alone, but not with the other movable parts.
- Withheld parts: `J7` has no legal position on a board edge with only the fixed parts.

These results come from the search in the placer. They are not a proof that no other arrangement exists.

## Placements that were legal

All 45 placements that were legal before have the same bytes now.

## Overlap area

The overlap area on `StickHub` and `multichannel_mixer` is 0 mm² before and now, with exact courtyards.
The failures were parts without a position, not overlaps.
The check in `tools/demo_placement_score.py` did report overlaps on `StickHub`: 0.833 mm² in one run before, and 1.665 mm² in four runs now.
These were errors of the check. `H1` has no courtyard, and the check did not turn its 4 x 1.5 mm pad with the footprint.
The check is corrected.

## Threads

One thread and four threads gave the same board and the same report on `StickHub`, `ecc83-pp`, `complex_hierarchy` and
`multichannel_mixer` (all parts movable, inferred weights, seed 2).

`results.json` gives the parts and the SHA-256 digest of each placement.
