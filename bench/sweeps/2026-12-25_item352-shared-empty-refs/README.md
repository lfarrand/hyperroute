# Item 352: Place boards with shared or empty references (2026-12-25)

## Goal

Verify [plan item 352](../../../docs/PLAN.md#352-place-a-board-where-parts-share-a-reference-or-have-none) on the eight real boards named in the plan, on the eight unique-reference KiCad 10.0.9 demos against `main` (`8df7a18c`), and on `watchy` with reversed footprint order at one thread and four threads.

## Test environment

- Host: AMD Ryzen 9 9950X3D2, 128 GB RAM, Windows 11 Pro (native Windows build, MinGW GCC 16.2.0 `-O3`) and WSL2 Ubuntu (GCC 13.3.0 `-O3 -DKR_WERROR=ON -DCMAKE_COMPILE_WARNING_AS_ERROR=ON` for Catch2 unit tests).
- KiCad version: `kicad-cli` 10.0.9.
- Base commit: `8df7a18c`.
- Mode: functional and determinism checks only (no speed claims).

## Eight boards with shared or empty references

Commands run for each board:

- `hyperroute --pcb-in BOARD --place missing --place-only --pcb-out OUT.kicad_pcb --place-report OUT.json`
- `hyperroute --pcb-in BOARD --place all --place-only --pcb-out OUT.kicad_pcb --place-report OUT.json`
- `kicad-cli pcb drc --format json --severity-all --output DRC.json OUT.kicad_pcb`

Zero boards stopped for shared or empty references in either mode.
Every written board loaded in KiCad 10.0.9, preserved every footprint UUID, reference, pad count and pad net (`identity_ok = true`), and had zero `duplicate_footprints` violations.

| Board | Shared / empty parts | Mode | Placed / movable | Moved / total | KiCad 10.0.9 load | Courtyard overlaps (before -> after) | Stop reason on terminal line (`ok=false` only) |
|---|---|---|---:|---:|---|---|---|
| `watchy` | `TP4` (x2, connected), `TP5` (x2, connected) | `missing` | 0 / 0 | 0 / 86 | Pass | 1 -> 1 | `courtyard of 'M1' extends outside board outline` |
| `watchy` | `TP4` (x2, connected), `TP5` (x2, connected) | `all` | 86 / 86 | 86 / 86 | Pass | 1 -> 0 | None (`ok=true`, rc 0) |
| `orangecrab_ext_pll` | `G***` (x3, 0 pads, static) | `missing` | 0 / 0 | 0 / 167 | Pass | 16 -> 16 | `courtyards of 'C16' and 'J4' overlap` |
| `orangecrab_ext_pll` | `G***` (x3, 0 pads, static) | `all` | 163 / 164 | 163 / 167 | Pass | 16 -> 9 | `unable to legally place 1 part(s): J1` |
| `ulx3s` | `EMARD` (x2, 0 pads, static) | `missing` | 0 / 0 | 0 / 235 | Pass | 63 -> 63 | `courtyard of 'AE1' extends outside board outline` |
| `ulx3s` | `EMARD` (x2, 0 pads, static) | `all` | 233 / 233 | 233 / 235 | Pass | 63 -> 0 | None (`ok=true`, rc 0) |
| `glasgow_revC` | `REF**` (x7, 0 pads, static) | `missing` | 0 / 0 | 0 / 272 | Pass | 68 -> 68 | `courtyard of 'MK1' extends outside board outline` |
| `glasgow_revC` | `REF**` (x7, 0 pads, static) | `all` | 243 / 243 | 243 / 272 | Pass | 68 -> 9 | `courtyard of 'MK1' extends outside board outline` |
| `microwave` | `POLY` (x4, unconnected pads, static) | `missing` | 0 / 0 | 0 / 4 | Pass | 0 -> 0 | None (`ok=true`, rc 0) |
| `microwave` | `POLY` (x4, unconnected pads, static) | `all` | 0 / 0 | 0 / 4 | Pass | 0 -> 0 | None (`ok=true`, rc 0) |
| `esp_prog` | Empty ref (x3, static), `Ref*` (x2, unconnected) | `missing` | 0 / 0 | 0 / 21 | Pass | 0 -> 0 | `courtyards of '00000000-0000-0000-0000-00005a3b5201' and 'USB1' overlap` |
| `esp_prog` | Empty ref (x3, static), `Ref*` (x2, unconnected) | `all` | 19 / 19 | 19 / 21 | Pass | 0 -> 0 | None (`ok=true`, rc 0) |
| `One-Air-Max` | Empty ref (x6, 0 pads, static) | `missing` | 0 / 0 | 0 / 210 | Pass | 0 -> 0 | `courtyards of 'BAT1' and 'C11' overlap` |
| `One-Air-Max` | Empty ref (x6, 0 pads, static) | `all` | Timed out (> 900 s) | — | — | — | Did not stop for empty refs; pre-existing legalizer runtime around locked `BAT1` (same timeout on `8df7a18c` with empty refs renamed) |
| `tinytapeout-demo` | `G***` (x4), `REF**` (x3), `STITCH1` (x130), `STITCH6` (x3) | `missing` | 0 / 0 | 0 / 309 | Pass | 8 -> 8 | `pad 'S1' of 'J15' lies outside board outline` |
| `tinytapeout-demo` | `G***` (x4), `REF**` (x3), `STITCH1` (x130), `STITCH6` (x3) | `all` | 302 / 302 | 302 / 309 | Pass | 8 -> 0 | `board has no closed Edge.Cuts outline` (unlocked `J15` contains an `Edge.Cuts` line) |

Additional check on `One-Air-Max` with `C1` moved off-board (`--place missing --place-only`): `placed=1/1`, `kicad-cli` 10.0.9 load passed, 6 empty-reference graphics stayed fixed.

## Input-order and thread-count invariance (`watchy`)

`watchy.kicad_pcb` (`--place all --place-only`) ran in four combinations:

- Original footprint order, `--threads 1`: `rc=0`, `ok=true`, `placed=86/86`, report SHA-256 prefix `2a7d6940f680531e`.
- Original footprint order, `--threads 4`: byte-identical report and all 86 footprint poses identical.
- Reversed footprint order, `--threads 1`: byte-identical report and all 86 footprint poses identical.
- Reversed footprint order, `--threads 4`: byte-identical report and all 86 footprint poses identical.

## Byte-identical check on unique-reference boards against `8df7a18c`

Both `--place missing --place-only` and `--place all --place-only` compared output `.kicad_pcb` SHA-256 and `--place-report` JSON SHA-256 between `8df7a18c` and this branch on all eight KiCad 10.0.9 demo boards (`ecc83-pp`, `complex_hierarchy`, `pic_programmer`, `StickHub`, `interf_u`, `sonde_xilinx`, `coldfire`, `video`).

- Result: 16 / 16 runs byte-identical on exit code, output `.kicad_pcb`, and JSON placement report (`UNIQUE_MISMATCHES=0`).
