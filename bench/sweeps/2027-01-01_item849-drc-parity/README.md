# Plan Item 849: Seeded Physical DRC Defect Parity Sweep (2027-01-01)

This record reports the live physical DRC parity sweep for Plan Item 849.
HyperRoute's native C++ checker (`kr_local_board_check --physical-drc`) runs against live `kicad-cli pcb drc --refill-zones` (`10.0.9`).
Each mutated copy receives one recorded physical defect or one paired legal same-net control.
The harness verifies exact byte-span readback and deterministic seed replay on every case.

## Environment and Scope

| Setting | Value |
| --- | --- |
| Base commit | `023bd899b653df63927c60b30bf3db96ee97d0b5` (`origin/merge-train-31`) |
| Native checker | `kr_local_board_check --physical-drc` (Windows x86-64 MSVC Release `/W4 /WX`) |
| KiCad oracle | `kicad-cli` `10.0.9` with `--refill-zones --format json --all-track-errors --units mm --severity-all` |
| Boards | 4 KiCad `10.0.9` demos (`ecc83-pp`, `pic_programmer`, `interf_u`, `StickHub`) |
| Unique mutated copies | `151` (`79` positive defect cases, `72` paired legal same-net controls) |
| Seed-replay check | `pic_programmer`, `8` positive and negative cases replayed twice (`passed = true`) |
| Summary data | [summary.json](summary.json) |

Note: this sweep verifies deterministic physical DRC parity and does not make a wall-clock speed claim.

## Per-Board Summary

| Demo board | Eligible classes | Seeds | Cases | Passed | Disagreements |
| --- | ---: | ---: | ---: | --- | ---: |
| `ecc83/ecc83-pp` | 20 (board has 0 vias) | 2 | 40 | Yes | 0 |
| `pic_programmer/pic_programmer` | 23 (all classes) | 2 | 46 | Yes | 0 |
| `interf_u/interf_u` | 23 (all classes) | 2 | 46 | Yes | 0 |
| `stickhub/StickHub` | 19 (dense board without 2 mm isolated copper sites) | 1 | 19 | Yes | 0 |
| **Total** | **23 unique classes covered** | — | **151** | **Yes** | **0** |

## Aggregate Confusion Matrix

The harness keeps `unsupported`, `unobservable`, and `skipped` separate from `tp` and `tn`.

| Base defect class | TP | FN | TN | FP | Unsupported | Unobservable | Skipped |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `crossing_short` | 7 | 0 | 7 | 0 | 0 | 0 | 0 |
| `cut_track` | 7 | 0 | 7 | 0 | 0 | 0 | 0 |
| `dangling_stub` | 7 | 0 | 7 | 0 | 0 | 0 | 0 |
| `floating_via` | 6 | 0 | 4 | 0 | 0 | 0 | 0 |
| `pad_short` | 7 | 0 | 7 | 0 | 0 | 0 | 0 |
| `padless_island` | 6 | 0 | 7 | 0 | 0 | 0 | 0 |
| `preexisting_unrelated_defect_control` | 6 | 0 | 0 | 0 | 0 | 0 | 0 |
| `shortened_link` | 7 | 0 | 7 | 0 | 0 | 0 | 0 |
| `solder_mask_bridge` | 7 | 0 | 7 | 0 | 0 | 0 | 0 |
| `track_touch_short` | 7 | 0 | 7 | 0 | 0 | 0 | 0 |
| `via_short` | 5 | 0 | 5 | 0 | 0 | 0 | 0 |
| `zone_short` | 7 | 0 | 7 | 0 | 0 | 0 | 0 |
| **Total** | **79** | **0** | **72** | **0** | **0** | **0** | **0** |

## Root-Cause Fixes Verified by This Sweep

1. `src/board_audit.cpp` now prevents a short dangling stub from anchoring its free end to the wide host track that anchors its base.
2. `src/board_audit.cpp` now keeps netless floating vias unanchored from unrelated netless copper.
3. `src/board_audit.cpp` now uses exact pad copper shapes, board/project `solder_mask_min_width`, `ignore_solder_mask_bridge`, and footprint `allow_soldermask_bridges` for KiCad-parity solder-mask bridge checks.
4. `src/drc_defect_check.cpp` now combines Item 848 integer-nm zone refill (`kr::zone::refill_zones`), exact clearances (`kr::complete_clearance`), refilled-zone foreign clearances (`DruRuleEngine`), `kr::verify_routes`, exact physical copper connectivity, and `kr::audit_board_hygiene`.
