# Step 09: tracing `glasgow_revC`'s 967 "no legal grid terminal" pads and `44/811` count (2026-11-23)

Diagnostic trace of `bench/corpus/krt/glasgow_revC.kicad_pcb` + `glasgow_revC.kicad_pro`
against `main` at `9557422` (and CI run `45143482009` on `94b14aa`), establishing why
HyperRoute reports **967** `"no legal grid terminal"` pads, routes **44/811** (KiCad) /
**163/946** (router) with **0 vias** and **0/226** complete nets, and separating import/mapping
defects from genuinely illegal pad geometry.

**No router or DSN-reader source is changed here.** This folder holds the evidence, counts,
representative pad trace, and minimal geometry fixture feeding Step 16 (which waits for the
canonical 29-board PC baseline before any comparative verdict). No timing is claimed here.

## Short answer

Two distinct bugs in `src/dsn_reader.cpp` explain **100%** of the 967 reported pads and the
`44/811` (`163/946`) counts — **zero** routable pads on `glasgow_revC` are genuinely blocked
by board rules or grid discretization:

1. **Primary defect (`src/dsn_reader.cpp:239-247`, `read_keepout_shapes`): `(window ...)`
   cutouts inside Specctra `(keepout ...)` entries are silently dropped.**
   - `glasgow_revC.kicad_pcb` contains one rule-area keepout zone
     (`uuid 00000000-0000-0000-0000-00005cca7240`, layers `F.Cu` and `B.Cu`,
     `tracks not_allowed`, `vias not_allowed`, `pads allowed`). It is a ~1.7 mm perimeter
     enclosure-rail frame: an outer rectangle `[50, 130] × [71, 120]` mm (the whole board)
     with a 12-vertex interior cutout `[51.7, 128.3] × [72.7, 118.3]` mm (plus two notches
     for the USB-C receptacle and switch).
   - KiCad 10.0.8's Specctra DSN exporter writes this faithfully (`glasgow_revC.dsn`, lines
     39–50) as two standard `(keepout "" (polygon LAYER ...) (window (polygon LAYER ...)))`
     blocks, one on `F.Cu` and one on `B.Cu`.
   - `read_keepout_shapes()` calls `read_shape()` on each child list of `(keepout ...)`;
     `read_shape()` returns `false` on `(window ...)`, so the cutout is silently skipped
     (unlike `read_planes()` at `src/dsn_reader.cpp:298`, which parses `(window ...)` into
     `Plane::windows`). `Keepout` (`include/kr/board.hpp:34-39`) and `Shape`
     (`include/kr/geometry.hpp:57-71`) have no hole representation.
   - As a result, `GridRouter` receives two **solid** board-wide keepouts on `F.Cu` and `B.Cu`:
     - `build_static()` (`src/router_grid.cpp:401-405`) stamps `stamp_no_via()` (a 2D mask
       across all layers) over 100% of the board -> **0 vias are legal anywhere**.
     - `build_terminals()` (`src/router_grid.cpp:640-675`) runs `exact_ok()`, which rejects
       every cell on `F.Cu` and `B.Cu` -> **all 961 unique F.Cu/B.Cu-only routable pads**
       (`792 F.Cu + 169 B.Cu`) fail with `"no legal grid terminal"`.
     - Only the **144** through-hole (`*.Cu`) routable pads survive, strictly on inner layers
       `In1.Cu` and `In2.Cu`. All 18 nets that have `>= 2` through-hole pads route their
       through-hole subsets completely on `In1.Cu`/`In2.Cu` (`94` wire paths on `In1.Cu`,
       `4` on `In2.Cu`, `0` on `F.Cu`/`B.Cu`, `0` vias), producing exactly **44/811** by
       KiCad's connectivity count.

2. **Secondary defect (`src/dsn_reader.cpp:437-447`, `pads_of`): KiCad's explicit `@N`
   duplicate-pin tokens in `(network (net ... (pins ...)))` are double-counted.**
   - When a footprint has multiple pads sharing a pad number (`U1-57` with 27 pads,
     `MK1..MK4-1` with 9 each, `U8-7` with 4, `U36-7` with 4, `J1-S1` with 4), KiCad 10.0.8
     exports them in the image as `PIN`, `PIN@1`, ..., `PIN@k` **and lists every explicit
     token in `(pins ...)`** (for example `glasgow_revC.dsn` line 5828:
     `(pins C13-1 J1-S1 J1-S1@1 J1-S1@2 J1-S1@3 R3-1)`).
   - `pads_of(ref, pin)` matches both `id == pin` and any `id` starting with `pin + "@"`.
     Reading the bare token `J1-S1` therefore appends all 4 pads to `net.pads`, and reading
     `J1-S1@1`, `J1-S1@2`, `J1-S1@3` appends those 3 pads a **second time**.
   - Across the 8 duplicate-pin groups on `glasgow_revC`, this injects **+67** duplicate pad
     entries into `net.pads`:
     - **+6** duplicate SMD entries (`U1-57@13`, `U1-57@14`, `U8-7@1`, `U8-7@2`, `U36-7@1`,
       `U36-7@2` on `GND`), each emitting a duplicate `"no legal grid terminal"` note:
       **`961 + 6 = 967`**.
     - **+61** duplicate through-hole entries (`+58` on `GND`, `+3` on `/SHLD`), which route
       as zero-length/self-pad connections inside the router: **`102 + 61 = 163`** routed of
       **`879 + 67 = 946`** total router connections.

## Matched reproduction (CI `45143482009` vs canonical PC baseline `9557422`)

Read-only comparison of the historical CI run (`45143482009`, `main` `94b14aa`, Ubuntu 24.04,
KiCad 10.0.8) against the canonical PC baseline run (`D:/hr-krt-9557422-2026-11-23/boards/glasgow_revC.*`,
`main` `9557422`, Windows 11, KiCad 10.0.8) under `glasgow_revC.kicad_pro` rules (`width 200 um`,
`clearance 200 um`, `edge 500 um`, `hole 250 um`, `hole-to-hole 250 um`, `+10 um` safety margin):

| Metric | CI `45143482009` (`94b14aa`) | PC baseline (`9557422`) | Match |
|---|---|---|---|
| KiCad routed / connections | `44/811` (5.43%) | `44/811` (5.43%, `off_board: 0`) | Exact |
| New KiCad DRC violations | `0` (`74` pre-existing) | `0` (`74` pre-existing) | Exact |
| Router routed / connections | `163/946` (`0/226` nets) | `163/946` (`0/226` nets) | Exact |
| Grid | `100 um` (`805 × 495`) | `100 um` (`805 × 495`) | Exact |
| Expansions / searches / iters | `1,348,095` / `1,280` / `7` | `1,348,095` / `1,280` / `7` | Exact |
| Copper (tracks / mm / vias) | `170` / `372.3` / `0` | `170` / `372.3` / `0` | Exact |
| SES wire paths by layer | — | `In1.Cu: 94`, `In2.Cu: 4`, `F.Cu: 0`, `B.Cu: 0` | Inner only |
| `"no legal grid terminal"` notes | `967` | `967` | Exact string match |
| Temporary graphic keepouts (`kr_tmp_keepout`) | `0` | `0` | All 37 `U1` `F.Mask` graphics touch `U1`'s pad |

## Exact count reconciliation

### 1. Why 967 "no legal grid terminal" notes

| Reason | Count | Notes |
|---|---:|---|
| Dropped keepout `(window ...)` blocking `F.Cu` SMD pads | 792 | All 792 unique `F.Cu`-only routable pads |
| Dropped keepout `(window ...)` blocking `B.Cu` SMD pads | 169 | All 169 unique `B.Cu`-only routable pads |
| Duplicate `@N` pin-token repeat notes (`pads_of()` bug) | 6 | `U1-57@13`, `U1-57@14`, `U8-7@1`, `U8-7@2`, `U36-7@1`, `U36-7@2` (`GND`, each reported twice) |
| Genuinely inside true keepout border rim | 0 | Tightest interior clearance to frame is `600.0 um` (`R4-1`) vs `310.0 um` needed |
| Board edge clearance (`< 610 um`) | 0 | Tightest routable pad interior is `1,697.6 um` (`MK1..MK4-1`); `SW1-3` (`/SWSH`) is single-pad non-routable |
| Foreign-pad clearance (`< 310 um`) | 0 | All 1,105 unique routable pads have at least one clear `100 um` grid point (tightest `310.0 um` on `RN*`, `310.1 um` PCB / `313.0 um` DSN on `D20`) |
| Grid discretization (no grid point inside pad) | 0 | Smallest pad is `280 × 500 um` on a `100 um` grid (`offset (0, 0)`) |
| `add_graphic_keepouts` (`F.Mask` / copper graphics) | 0 | `0` `kr_tmp_keepout` zones generated on stripped board |
| **Total reported** | **967** | `961` unique SMD pads + `6` duplicate `@N` notes |

### 2. Why `811` (KiCad) vs `879` (unique PCB) vs `946` (router), and `44` vs `102` vs `163` routed

| Quantity | Value | Exact accounting |
|---|---:|---|
| Unique routable pads on `glasgow_revC` | 1,105 | `792 F.Cu + 169 B.Cu + 144 *.Cu` across `226` nets with `>= 2` pads |
| Unique pad spanning-tree connections (`sum(n - 1)`) | 879 | `1,105 - 226` |
| Overlapping same-net copper islands merged by KiCad | −68 | `GND`: `66` (`U1-57`: 26, `MK1..4`: 32, `U8-7`: 3, `U36-7`: 3, `J1` `A1/B12` & `A12/B1`: 2); `/xVBUS`: `2` (`J1` `A4/B9` & `A9/B4`) |
| **KiCad baseline unconnected count** | **811** | `879 - 68 = 811` |
| Duplicate `@N` pad entries added by `pads_of()` | +67 | `GND`: `+64` (`U1-57`: +26, `MK1..4`: +32, `U8-7`: +3, `U36-7`: +3); `/SHLD`: `+3` (`J1-S1`: +3) |
| **Router total connections** | **946** | `879 + 67 = 946` |
| Through-hole-only KiCad connections routed (`In1.Cu`/`In2.Cu`, 0 vias) | **44** | `8` (`/IO_Banks/IO_Buffer_A/Z0..Z7`) + `8` (`/IO_Banks/IO_Buffer_B/Z0..Z7`) + `3` (`/SHLD`) + `25` (`GND`: 26 full-net islands touched by its 84 `*.Cu` pads) |
| Intra-island TH pairs already joined in KiCad (`U1-57`, `MK1..4`, `U8-7`, `U36-7`) | +58 | `24` (`U1-57`) + `32` (`MK1..4`) + `1` (`U8-7`) + `1` (`U36-7`) -> `44 + 58 = 102` unique TH connections |
| Duplicate `@N` TH entries routed as 0-length/self-pad links | +61 | `58` (`GND`) + `3` (`/SHLD`) |
| **Router connections routed** | **163** | `44 + 58 + 61 = 163` |

## Counterfactual check with the keepout `(window ...)` respected

Evaluating all **1,105** unique routable pads on the `100 um` grid (`offset (0, 0)`) against the
true border-frame keepout (`outer \ hole`), `Edge.Cuts`, and all foreign pads at
`glasgow_revC.kicad_pro` rules + `10 um` safety margin (`need_pad = 310 um`, `need_keepout = 310 um`,
`need_edge = 610 um`):

- **Legal unique routable pads:** **1,105 / 1,105** (**0** failed).
- **Tightest keepout-frame margin** (need `310.0 um`): `600.0 um` at `R4-1` (`+3V3`).
- **Tightest board-edge margin** (need `610.0 um`): `1,697.6 um` at `MK1..MK4-1` (`GND`).
  (The 5 pre-existing `copper_edge_clearance` baseline violations are the outer rims of
  `MK1..MK4`'s 7.0 mm pads at `497.6 um` and the single-pad non-routable net `/SWSH` on `SW1-3`
  at `170.0 um`.)
- **Tightest foreign-pad margin** (need `310.0 um`): `310.0 um` on `RN1..RN12` (`0.8 mm` pitch
  resistor arrays) and `310.1 um` (PCB) / `313.0 um` (DSN chord approximation) on `D20` (`0.5 mm`
  pitch UDFN-14). Note for Step 16: `RN*` and `D20..D23` sit right at the `310 um` boundary on a
  `100 um` grid, so grid offset or rounding shifts of even `1–3 um` matter there.

## Representative pad trace (KiCad -> DSN -> grid -> terminal admission)

Full per-pad numbers are in `evidence.json` (generated by `trace_glasgow.py`).

| Pad | Net | Layers | Pos (mm) | In window? | Current terms | Counterfactual terms | Classification |
|---|---|---|---|---|---:|---:|---|
| `TP5-1` | `/SCL` | `F.Cu` | (76.4, 105.0) | Yes | 0 | 81 | Import defect: dropped keepout window |
| `TP12-1` | `GND` | `B.Cu` | (88.3, 111.0) | Yes | 0 | 81 | Import defect: dropped keepout window |
| `U30-H9` | `/SCL` | `F.Cu` | (82.1, 97.9) | Yes | 0 | 9 | Import defect: 0.8 mm BGA ball (0.35 mm pad) |
| `D20-10` | `GND` | `F.Cu` | (105.45, 108.075) | Yes | 0 | 10 | Import defect; tightest UDFN foreign-pad margin (`310.1 um` PCB / `313.0 um` DSN vs `310 um`) |
| `R4-1` | `+3V3` | `F.Cu` | (62.8, 117.97) | Yes | 0 | 21 | Import defect; closest SMD pad to real keepout frame (`600.0 um` vs `310 um`) |
| `C77-2` | `GND` | `B.Cu` | (84.9, 95.015) | Yes | 0 | 30 | Import defect; pre-existing `0.16 mm` DRC pair with `C21-1`, far half clears at `386.1 um` |
| `U1-57` (27 pads) | `GND` | `25 *.Cu, 1 F.Cu, 1 B.Cu` | (69.85, 95.5) | Yes | 0 (SMD) | 3,782 (SMD) | Both defects: 2 SMD pads blocked AND double-counted (`@13`, `@14` -> +2 notes, +24 TH) |
| `U8-7`, `U36-7` (4 pads each) | `GND` | `2 *.Cu, 1 F.Cu, 1 B.Cu` | (65.9, 115.0 / 109.9) | Yes | 0 (SMD) | 173 (SMD) | Both defects: 2 SMD pads each blocked AND double-counted (`@1`, `@2` -> +4 notes, +2 TH) |
| `J2-3` | `.../IO_Buffer_A/Z0` | `*.Cu` | (95.11, 77.72) | Yes | 458 (`In1`/`In2`) | 916 (all 4) | Survives on inner layers; contributes to `44/811` |
| `J1-S1` (4 pads) | `/SHLD` | `*.Cu` | (55.78, 91.18) | Yes | 378 (`In1`/`In2`) | 756 (all 4) | Survives on inner layers (+3 connections in KiCad, +3 dup `@N` entries in router) |
| `MK1-1` (9 pads) | `GND` | `*.Cu` | (51.375, 116.0) | Rim (stitch via) / Yes (center) | 96 (`In1`/`In2`) | 96 (`In1`/`In2`) | Stitching via sits in `F.Cu`/`B.Cu` keepout rim (`pads allowed`); legal on `In1`/`In2` |
| `SW1-3` | `/SWSH` | `*.Cu` | (74.65, 119.23) | Yes | 144 | 288 | Non-routable single-pad net (baseline `0.17 mm` edge violation; never routed) |

## Representative legal/illegal geometry fixture

`fixture_glasgow_terminals.dsn` (and the matching C++ test in `tests/test_router.cpp`,
`[router][dsn][glasgow]`) puts all five cases on one `30 × 20 mm`, 4-layer board at
`glasgow_revC.kicad_pro` rules (`200/200/500 um`, `100 um` grid):

| Net / pads | Geometry | Under hollow `(keepout ... (window ...))` today | Under equivalent 4-bar border frame | Category |
|---|---|---|---|---|
| `N_SMD_FRONT` (`U_F1-1`, `U_F2-1`) | `F.Cu` SMD pads inside window | Rejected (`no legal grid terminal`), `0/1` | Legal, routes `1/1` clean | Import defect (dropped window) |
| `N_SMD_BACK` (`U_B1-1`, `U_B2-1`) | `B.Cu` SMD pads inside window | Rejected (`no legal grid terminal`), `0/1` | Legal, routes `1/1` clean | Import defect (dropped window) |
| `N_TH_INNER` (`J_TH1-1`, `J_TH2-1`) | `*.Cu` TH pads inside window | Routes `1/1` on `In1.Cu`/`In2.Cu`, `0` vias | Legal, routes `1/1` clean | Reproduces `44/811` inner-layer routing |
| `N_RIM_BLOCKED` (`U_RIM-1`, `U_RIM2-1`) | `U_RIM-1` inside `[0, 2]` mm border rim | Rejected (`U_RIM-1` + `U_RIM2-1`) | `U_RIM-1` stays rejected (`0/1`), `U_RIM2-1` legal | Genuinely illegal (keepout rim) |
| `N_PITCH_BLOCKED` (`U_TIGHT-2`, `U_PFAR-1`) | `U_TIGHT-2` flanked by `N_PITCH_GUARD` `400 um` apart (`<= 200 um < 310 um`) | Rejected | `U_TIGHT-2` stays rejected (`0/1`), `U_PFAR-1` legal | Genuinely illegal (foreign-pad clearance) |
| `N_DUP_EXPLICIT` (`U_DUP-EP`, `@1`, `@2`, `J_DUP-1`) | Explicit `@1`, `@2` tokens as KiCad 10.0.8 writes them | `6` pad entries (`5` conns, `2` `U_DUP-EP@1` notes) at `9557422`; `4` entries (`3` conns, `1` `U_DUP-EP@1` note) after PR #98 | Legal, routes cleanly (`complete()` + `copper_connected()`); `4` entries (`3` conns) after PR #98 | Mapping defect (`@N` double-counting, fixed in PR #98) |

## Handoff notes for Step 16

1. **Hollow keepouts (`(window ...)` inside `keepout` / `wire_keepout` / `via_keepout`):**
   - Represent polygon holes on `Keepout` (or decompose hollow keepout polygons into simple
     hole-free shapes / store `std::vector<std::vector<Vec2>> holes` on `Shape` or `Keepout`,
     handling distance/point-in-shape/segment-closer-than in `src/geometry.cpp`, `src/obstacles.cpp`,
     `src/router_grid.cpp`, `src/router_search.cpp`, `src/verify.cpp`, and `src/smooth.cpp`).
   - Beware `build_static()`'s `stamp_no_via()` (`src/router_grid.cpp:404`): a hollow keepout
     must NOT block vias inside its `(window ...)` hole, and a `Keepout` whose outer polygon
     has holes must check `dist_point_shape` / `dist_segment_shape` against the punctured
     polygon `outer \ union(windows)` (zero inside `outer \ union(windows)`, positive inside
     a window equal to distance to the window boundary).
   - Also check `src/dsn_reader.cpp:269` (`board_.cutouts`): only a solid keepout on layer
     `"signal"` is a board cut-out.
2. **Duplicate `@N` pin tokens (`src/dsn_reader.cpp:437-492`, fixed separately in PR #98):**
   - When `(pins ...)` lists `U1-57` and `U1-57@1..@26`, PR #98 resolves explicit `@N`
     references across all nets before expanding implicit siblings from bare tokens, preserving
     bare-only DSNs (e.g. `test_dsn_reader.cpp:112`) while eliminating the `+67` phantom
     connections and `+6` duplicate notes on KiCad 10.0.8 exports (`967 -> 961` notes and
     `946 -> 879` router connections on `glasgow_revC`).
   - To avoid a merge-order conflict between this diagnostic PR (#95) and PR #98, the
     historical `9557422` observations stay preserved in `evidence.json` and this report while
     `tests/test_router.cpp` (`[router][dsn][glasgow]`) checks the membership-to-diagnostic
     invariant across both `9557422` and the merged PR #98 reader (and PR #98's own reader
     tests enforce exact single-membership binding).
3. **Other KRT boards with `"no legal grid terminal"` (`haasoscope_pro_max_test` 47,
   `orangecrab_ext_pll` 33, `rp2350_fpga_eensy_prePlane` 86, `tigard` 23, `watchy` 34):**
   - None of the other 20 KRT boards has a multi-polygon/hollow keepout zone in its `.kicad_pcb`.
     Their `23–86` no-terminal pads have separate causes (not hollow keepouts) and will need
     their own inspection in Step 16 or follow-up.
4. **Files in this folder:**
   - `trace_glasgow.py`: deterministic, stdlib-only analyzer over checked-in `bench/corpus/krt/glasgow_revC.*` (plus optional exported `.dsn`, `.route.json`, `.ses`).
   - `evidence.json`: structured output of `trace_glasgow.py` matched against the `9557422` PC baseline and CI run `45143482009`.
   - `fixture_glasgow_terminals.dsn`: compact 4-layer legal/illegal geometry fixture.
   - Covered by `tests/python/test_glasgow_trace.py` and `tests/test_router.cpp` (`[router][dsn][glasgow]`).
