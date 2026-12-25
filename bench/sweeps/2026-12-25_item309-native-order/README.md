# Item 309. Measure the effect of declaration order on native inputs

This record sits beside the [item 114 DSN order record](../2026-12-19_item114-dsn-order/README.md).
Item 114 changed only Specctra `.dsn` inputs. Here we test all three native input formats:
KiCad `.kicad_pcb`, Altium `.PcbDoc`, and Allegro `.brd`.

Each input board is written in three declaration orders (seeds `0`, `1`, and `2` of
`tools/determinism.py --permutations 3 --seed 0`). For each format we permute:

- **KiCad `.kicad_pcb`:** top-level non-zero `(net ...)`, `(footprint ...)`, per-footprint `(pad ...)`, `(segment ...)`, and `(via ...)` declarations. `(net 0 "")` stays fixed.
- **Altium `.PcbDoc`:** `Nets6/Data`, `Components6/Data`, `Pads6/Data`, `Tracks6/Data`, `Vias6/Data`, and `UniqueIDPrimitiveInformation/Data` streams inside the MS-CFB container, with all `net_idx`, `comp_idx`, `pad_idx`, and `PRIMITIVEINDEX` references remapped.
- **Allegro `.brd`:** `head_padstack`, `head_net`, `head_comp_inst`, per-component `first_pin_id`, `head_cline`, `head_via` linked lists, and record directory order.

Each variant is routed headlessly with `--cross-format-report` and `--output` at 4 threads.
We compare the exact measures of item 114 (`connections_routed`, `vias`, `track_mm`), plus
`expansions`, `searches`, `.ses` SHA-256, and exact clearance verification (`verify_violations`).

## Boards measured

1. **`native_order_cross`** (`tests/fixtures/native_order/`, CC0-1.0, 2-layer, 9 connections):
   four equal-HPWL crossing signal nets (`SIG_1`/`SIG_4` at 22 mm, `SIG_2`/`SIG_3` at 18 mm),
   a multi-pad same-footprint net (`PWR_3V3` on `U1-5` and `U1-6`), a 3-pad `GND` net, locked
   existing copper with two locked vias on `SIG_LOCKED`, and two through-via padstacks
   (`VIA_THRU_600` and `VIA_THRU_700`) in Allegro.
2. **`hr_crossfmt_4l`** (`tests/fixtures/cross_format/`, CC0-1.0, 4-layer, 4 connections):
   the shared cross-format ground-truth board in KiCad, Altium, and Allegro.
3. **Stripped KiCad 10.0.9 demos** (`/usr/share/kicad/demos`, existing `(segment ...)` and
   `(via ...)` copper removed): `ecc83-pp` (20 connections), `complex_hierarchy` (112 connections),
   and `pic_programmer` (125 connections). `StickHub` is refused as inspection-only by
   `preflight.stack` in native mode. On stripped `interf_u` (200 connections), the unmodified
   router had order-dependent pass/fail across seeds (seed 2 reached 200/200 and passed SES
   round-trip; seeds 0 and 1 failed round-trip), whereas after the fix all three seeds behave
   identically.

## Where reader declaration order reaches a routing decision

### Router and session writer (kept unchanged so default DSN sessions stay byte-identical)

1. `src/router_negotiate.cpp` (`std::stable_sort` by HPWL): breaks equal-HPWL ties by `Board::nets` index.
2. `src/router_search.cpp` (Prim's MST): starts at pad `k = 0` of `Board::nets[ni].pads` and breaks equal-distance ties by pad index, which reverses A* search direction when pad order flips.
3. `src/router_endgame.cpp` (`settle_conflicts`): breaks `(connections, conflicts)` ties by net index.
4. `src/router_grid.cpp` (`plan_graphic_access`): iterates nets and pads in `Board` order when committing escape stubs.
5. `src/ses_writer.cpp`: writes `library_out` in `Board::vias` order, `network_out` in `Board::nets` order, and fixed wires and vias in their `Board` vector order.

### Native reader defects found and fixed

1. **KiCad (`src/place_route_loop.cpp`, `src/cross_format.cpp`):**
   - `build_native_board()` sorted layers, nets, and footprints, but left pads within each footprint in file order (leaking into `Board::nets[ni].pads` whenever one footprint has two or more pads on the same net, and into `Board::pad_clearances`) and left `boundaries`, `cutouts`, `keepouts`, and `pad.copper` unsorted.
   - `attach_kicad_existing_copper()` pushed `pcb.segments`, `pcb.vias`, and synthesized via padstacks into `Board` in file declaration order.
   - **Fix:** Sort per-footprint pads canonically by `(pad_number, pos_x, pos_y, pad_type, uuid)`, sort `boundaries`, `cutouts`, `keepouts`, `pad.copper`, and sort `pcb.segments` and `pcb.vias` canonically before attaching existing copper.
2. **Altium (`src/altium_reader.cpp`):**
   - `build_routing_board()` took `Nets6/Data` order for `Board::nets`, `Pads6/Data` order for `Board::pads` and `Board::nets[ni].pads`, `Classes6/Data` order for `Net::class_name`, record index for equal-priority `Rules6`, and stream order for `Tracks6`, `Arcs6`, `Vias6`, and `Regions6`.
   - Synthesized fixed-via padstack names used `"FixedVia_" + std::to_string(via.index)`, leaking stream index into `.ses`.
   - **Fix:** Sort nets, classes, equal-priority rules, pads, pad copper layers, tracks, arcs, vias, regions, boundaries, cutouts, and keepouts canonically inside `build_routing_board()`. Name synthesized fixed-via padstacks from geometry (`Via[l0-l1]_dia:drill_um`).
3. **Allegro (`src/allegro_reader.cpp`):**
   - `read_allegro_input()` walked `head_padstack` in linked-list order and picked the first Through via padstack as `default_via_idx`, so reordering `head_padstack` could silently change the via diameter and drill used by every net.
   - `read_allegro_input()` also took linked-list order for `Board::nets`, `Board::pads`, `Board::nets[ni].pads`, `boundaries`, `cutouts`, `planes`, `keepouts`, `fixed_wires`, and `fixed_vias`.
   - **Fix:** Sort valid via padstacks canonically before populating `Board::vias` and selecting `default_via_idx`, and sort nets, pins, pad copper layers, outlines, cutouts, planes, keepouts, fixed wires, and fixed vias canonically.

Raw native record structs (`KiCadPcb`, `AltiumBoard`, `AllegroBoard`) stay in source order for
inspection and lossless write-back. `src/dsn_reader.cpp` and `src/router*.cpp` are not changed.

## Results on 25 December 2026 (before vs. after)

Measured in WSL2 with `g++-13` 13.3.0 (`Release`, `-DKR_WERROR=ON`, `-ffp-contract=off`),
KiCad 10.0.9, 4 threads, seeds `0`, `1`, and `2`, against base commit `8df7a18c`.
Every board produced three distinct input SHA-256 digests and zero clearance violations
(`verify_violations == 0`, `all_nets_connected == true`).
For apples-to-apples comparison between the unmodified base binary (which did not write `vias`
and `track_mm` to `--cross-format-report`) and the fixed binary, `.ses` total vias and track
lengths are computed from each emitted `.ses` with `tools/session_copper.py`; the fixed binary
also reports routed-only `vias`, `track_mm`, `expansions`, and `searches` in [after.json](after.json).

### Before fix (base `8df7a18c`, [before.json](before.json))

| Board | Format | Routed | `.ses` vias | `.ses` track (mm) | Unique `.ses` |
| --- | --- | ---: | ---: | ---: | ---: |
| `native_order_cross` | KiCad | 9 | 2 | 115.961 | 3 of 3 |
| `native_order_cross` | Altium | 9 | 2 | 114.187 to 124.396 | 3 of 3 |
| `native_order_cross` | Allegro | 9 | 4 | 107.044 to 110.974 | 3 of 3 |
| `hr_crossfmt_4l` | KiCad | 4 | 4 | 59.960 | 3 of 3 |
| `hr_crossfmt_4l` | Altium | 4 | 4 | 60.101 | 3 of 3 |
| `hr_crossfmt_4l` | Allegro | 4 | 4 | 59.960 | 3 of 3 |
| `ecc83-pp` (stripped) | KiCad | 20 | 0 | 205.722 | 1 of 3 |
| `complex_hierarchy` (stripped) | KiCad | 112 | 0 | 1165.978 | 1 of 3 |
| `pic_programmer` (stripped) | KiCad | 125 | 1 | 1819.120 to 1819.142 | 2 of 3 |

Before the fix, all six multi-format native runs produced 3 distinct `.ses` files from 3 orders,
Altium track length varied by 10.209 mm on `native_order_cross`, Allegro track length varied by
3.930 mm (with `default_via_idx` switching padstack on `head_padstack` reorder), and stripped
`pic_programmer` varied by 0.022 mm across 2 distinct `.ses` files.

### After fix ([after.json](after.json))

| Board | Format | Routed | Routed vias (`.ses`) | Routed track (mm) | Expansions | Unique `.ses` |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| `native_order_cross` | KiCad | 9 | 0 (2) | 110.961 | 256,149 | 1 of 3 |
| `native_order_cross` | Altium | 9 | 2 (4) | 101.142 | 258,726 | 1 of 3 |
| `native_order_cross` | Allegro | 9 | 0 (2) | 110.961 | 299,952 | 1 of 3 |
| `hr_crossfmt_4l` | KiCad | 4 | 2 (4) | 47.960 | 67,742 | 1 of 3 |
| `hr_crossfmt_4l` | Altium | 4 | 2 (4) | 48.101 | 68,781 | 1 of 3 |
| `hr_crossfmt_4l` | Allegro | 4 | 2 (4) | 47.960 | 67,742 | 1 of 3 |
| `ecc83-pp` (stripped) | KiCad | 20 | 0 (0) | 205.722 | 45,636 | 1 of 3 |
| `complex_hierarchy` (stripped) | KiCad | 112 | 0 (0) | 1165.978 | 1,295,421 | 1 of 3 |
| `pic_programmer` (stripped) | KiCad | 125 | 1 (1) | 1819.142 | 4,374,662 | 1 of 3 |

After the fix, every board and every native format has zero range across all three declaration
orders: identical `connections_routed`, `vias`, `track_mm`, `expansions`, `searches`, and
byte-identical `.ses` output (`1 of 3` unique `.ses` files on all 9 boards). Default DSN `[golden]`
hashes are unchanged.

## Continuous checks

- **CTest:** `tests/test_native_order.cpp` (`[native-order]`) and `tests/python/test_native_declaration_order.py`
  (`python_native_declaration_order`) verify three declaration orders on KiCad, Altium, and Allegro.
- **Weekly workflow:** `.github/workflows/determinism-gate.yml` runs the C++ and Python tests and
  `tools/determinism.py --permutations 3 --seed 0 --require-identical` across all three native
  formats every week, on demand, and on pull requests that touch the native readers or fixtures.
