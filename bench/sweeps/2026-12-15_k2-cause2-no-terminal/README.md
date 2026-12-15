# Step K2 (Cause #2): Fix `no-terminal` pad access on KRT boards (2026-12-15)

Fix for the second leading unrouted cause from Step K1's KRT cause ledger
(`bench/sweeps/2026-12-13_k1-krt-cause-ledger/summary.json`):
**`no-terminal`** held **202** open KRT connections across six boards (`rp2350_fpga_eensy_prePlane`
64, `haasoscope_pro_max_test` 47, `watchy` 34, `orangecrab_ext_pll` 33, `tigard` 23, and
`esp_prog` 1; unchanged at 202 after Step K2 Cause #1 `#168`), while all 8 KiCad demos and the
other 15 KRT boards had 0 `no-terminal` opens.

## Root-cause diagnosis

Inspecting all 202 `no-terminal` opens against the live KiCad 10.0.8 `.kicad_pcb` geometry and
live KiCad 10.0.8 DRC separated them into two distinct sub-causes:

### Sub-cause A: 3 `<no net>` footprint `F.Cu` copper-graphic keepouts (DRC-impossible without editing source footprints)

- **`esp_prog` `U2-2` (`1` open):** A `<no net>` `F.Cu` polygon (`[131.99..136.79, 95.74..97.64] mm`)
  inside the SOT-89 footprint completely encloses SMD pad `U2-2` (`[132.039..133.541, 96.24..97.14] mm`).
- **`watchy` `AE1-1`, `AE1-2` (`2` opens):** `<no net>` `F.Cu` meander-antenna polygons are
  completely coincident with SMD pads `AE1-1` and `AE1-2`.
- **Live KiCad 10.0.8 DRC verification:** Even the unrouted stripped boards carry pre-existing
  KiCad 10.0.8 DRC violations on these pads. Adding any `F.Cu` track connecting to `esp_prog U2-2`
  or `watchy AE1-1`/`AE1-2` immediately triggers a new KiCad 10.0.8
  `clearance (0.2000 mm; actual 0.0000 mm)` violation against `Polygon [<no net>]`. Keeping them
  open with 0 stubs preserves 0 new KiCad DRC violations.

### Sub-cause B: 199 grid-quantisation and fine-pitch clearance `no-terminal` opens

Two distinct geometric regimes blocked grid terminals under default `200/200 µm` rules (`100 µm`
grid, `10 µm` static safety margin -> `310 µm` track-centre-to-foreign-pad-edge requirement):

1. **Regime A (interior off-grid legal strip straddled by the `100 µm` grid):**
   - Asymmetric `0402` convex resistor arrays (`tigard` `RN1`–`RN8` 23 opens, `orangecrab_ext_pll`
     `RN1`–`RN10` 18 opens, `rp2350_fpga_eensy_prePlane` `RN1`–`RN2` 3 opens), elongated `0.5 mm`
     USB-C connector pins (`rp2350` `J1` 5 opens), and tight `0.5 mm` SMD pads (`watchy` `U6` 5
     opens, `rp2350` `U5` 1 open).
   - A legal interior band (`>= 310 µm` to every foreign pad edge) exists strictly inside the pad
     copper, but adjacent `100 µm` grid lines straddle it.

2. **Regime B (`0.4 mm` pitch track-width fine-pitch pads whose body is narrower than `w + 2*(c + margin)`):**
   - `haasoscope_pro_max_test` `U2` (QFN-76, `200 × 875 µm` pads at `0.4 mm` pitch, 47 opens),
     `rp2350_fpga_eensy_prePlane` `U6` (QFN-60, `200 × 800 µm`, 37 opens), `watchy` `U4` (QFN-56,
     `200 × 875 µm`, 27 opens) & `U1` (2 opens), `orangecrab_ext_pll` `U8` (WSON-10, `200 × 500 µm`,
     5 opens), plus `0.4 mm` WLCSP perimeter balls (`rp2350` `U2`, `orangecrab_ext_pll` `U1`/`U2`/`U7`).
   - Along the pad centreline between adjacent `0.4 mm` pins, clearance to neighbour edges is
     `300 µm < 310 µm`, so zero interior grid points pass.
   - Live KiCad 10.0.8 DRC verification on `watchy` `U4-20` confirmed that a `200 µm` track whose
     semicircular end cap overlaps the rounded pad tip by `20–100 µm` connects cleanly in KiCad's
     ratsnest (`connected_pads = ['20']`), passes `verify_routes()` with the full `10 µm` static
     margin (`>= 310 µm` to neighbouring pads), passes `krtest::copper_connected()`, and produces
     `0` new KiCad 10.0.8 DRC violations.
   - On QFN footprints with a wide inner thermal-pad moat (`rp2350` `U6`: `1.35 mm`, `haasoscope`
     `U2`: `1.095 mm`), sorting candidate pads spatially along each footprint allows adjacent `0.4 mm`
     leads to alternate cleanly outward and inward without colliding.

3. **Remaining `41` `no-terminal` opens (physically unsolvable under default `200/200 µm` rules):**
   - **3** Sub-cause A `<no net>` footprint copper-graphic opens (`esp_prog` `U2-2`, `watchy`
     `AE1-1`/`AE1-2`).
   - **22** surrounded interior `0.4 mm` WLCSP balls (`rp2350` `U2`: 19 interior balls `B2`–`F6`;
     `orangecrab_ext_pll` `U1-A3`, `U7-A3`, `U2-A3`).
   - **12** interleaved `0.4 mm` QFN-56 pins on `watchy` `U4` whose thermal pad leaves only
     `~425 µm` inward clearance (`< 620 µm`) while outward escape requires `410 µm` track-to-track
     pitch across `400 µm` lead pitch (alternating pins escape outward, `15/27` routed).
   - **4** tightly pinched pads on `rp2350` (`U6-49`, `U6-51`, `C6-2`, `RN1-2`).

## Implementation (`GridRouter::plan_no_terminal_pad_access()`)

Scoped tightly to `src/router_grid.cpp` and `src/router_internal.hpp` (no changes to
`src/router_search.cpp`, `src/paged_grid.hpp`, or `FULL_BASELINES`):

- Runs in `build_static()` immediately after `plan_boxed_pad_access()`, collecting **only** on-board
  pads that have **zero** legal grid terminals (at `p.w`, or at `w_def_` when neck-down is permitted
  and not blocked by a `RuleFloor`) and no prior escape stub. Boards with zero `no-terminal` pads
  (all 8 KiCad demos and 15 KRT boards) return immediately with zero change.
- Skips pads near named graphic/mask keepouts (`has_named_keepouts` + `near_graphic` check) so
  `plan_graphic_access()`'s strict pad-inset contact contract and Sub-cause A keepouts remain intact.
- Sorts pending pads deterministically by `(ref, first_layer, llround(x * 1e3), llround(y * 1e3), net, k)`
  (strict weak ordering) so adjacent fine-pitch pins alternate cleanly outward/inward instead of
  fragmenting rows in net-index order.
- **Regime A:** Maximises static obstacle margin inside the pad (with polygon inset safety margin)
  using a 12×12 sample grid plus 4-level local refinement, then searches direct 1-segment snaps and
  2-segment cardinal/45° exit stubs.
- **Regime B:** When Regime A finds no landing and the pad is track-width fine-pitch
  (`minor <= w * 1.25 + 1e-6`), bisects the semicircular-cap landing along 8 compass rays from the
  pad edge (`>= min_overlap` copper overlap into the pad, `>= 20 µm`) and fans out along straight
  and ±45° directions.
- Every stub is checked with `detail::StaticChecker::clear()` (full static margin, edge clearance,
  keepouts, mask keepouts, holes, foreign copper, and previously accepted stubs) plus local
  escapability (or same-net mate pad in pocket). Wide-class necked-down stubs propagate
  `p.neck_pad[k] = 1; p.has_neck = true;` in `build_terminals()` while honouring `RuleFloor`
  `min_width`. Unused stubs are dropped by `finish_escapes()`.

## Reduced synthetic fixtures (`tests/test_krt_no_terminal.cpp`)

Seven Catch2 test cases (`[krt_no_terminal]`, 73 assertions) verify both sub-causes, `verify_routes().empty()`,
`krtest::copper_connected()`, and `--threads 1` vs `--threads 4` byte-identical `.ses` output:

1. Footprint `<no net>` `F.Cu` copper graphic covering SMD pad (Sub-cause A control): stays open,
   0 stubs, reports obstructing graphic label, 0 violations.
2. Asymmetric `0402` resistor array (`RN4` modelling `tigard`/`orangecrab`): routes `4/4` using 2
   off-grid interior stubs, 1t vs 4t byte-identical.
3. Elongated `0.5 mm` off-grid USB-C connector (`rp2350` `J1`): routes `4/4`, 1t vs 4t byte-identical.
4. `0.4 mm` pitch QFN row with exposed pad (`haasoscope` `U2` / `rp2350` `U6`): routes `4/4`
   interior pins alternating outward/inward, 1t vs 4t byte-identical.
5. `0.4 mm` WLCSP at `200 µm` (`rp2350` `U2`) and `225 µm` (`orangecrab` `U7`): perimeter ball
   connects while surrounded interior ball stays open with 0 violations, 1t vs 4t byte-identical.
6. Wide-class (`400 µm`) neck-down inside `--neckdown-um` vs `RuleFloor` `min_width = 400 µm`
   refusal.
7. Standard open-pad no-op control (0 stubs) and enclosed-pocket two-pin mate hop (1 stub).

Changed-line coverage (`llvm-cov` over `[krt_no_terminal],[pad_access],[krt_boxed_in]`):
**378 / 382 (99.0%)** changed executable lines in `src/router_grid.cpp`.

## Provenance

- **Base commit:** `924e203b` (`origin/main`, 2026-12-15; default-settings baselines `pc/0018` and
  `krt-boards/0011`).
- **Compilers verified (`-DKR_WERROR=ON`, 0 warnings, 511/511 CTest passing on both):**
  - `AMD clang version 24.0.0git (https://github.com/ROCm/llvm-project.git 522f87a2aede45bb5060a6a1972ac45945c07138)`,
    target `x86_64-pc-windows-msvc`, Ninja, `Release` (`-O3 -DNDEBUG -std=c++20 -ffp-contract=off`).
  - MSVC 19.52 (`/W4 /WX`, Ninja, `Release`).
- **KiCad:** `10.0.8` (`pcbnew` Python module and `kicad-cli`).
- **Machine:** Windows 11 Pro, AMD Ryzen 9 9950X3D2 (16 cores, 32 threads), 128 GB RAM installed.
- **Timing note (NOT speed evidence):** All runs executed while the PC was `in use` (concurrent
  background sessions active). Wall-clock seconds are omitted and no speed claim is made. Final
  exclusive-slot `bench/history/pc/` and `bench/history/krt-boards/` records (and `FULL_BASELINES`,
  if needed) are deferred until landing one output-changing PR at a time after in-flight PR #193.
- **Expansions note:** The 8 demos ran at default settings (without `--explain-unrouted`); the 21
  KRT boards ran with `--explain-unrouted`, so KRT expansion counts include post-routing diagnostic
  explanation searches.

## 6 affected KRT boards (K1 `no-terminal` cause)

| board | routed before | routed after | gain | K1 `no-terminal` | K2 `no-terminal` | `no-terminal` delta | new DRC | off-grid stubs used |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `haasoscope_pro_max_test` | 318/544 | 346/544 | +28 | 47 | 0 | -47 | 0 | 18 |
| `rp2350_fpga_eensy_prePlane` | 151/227 | 176/227 | +25 | 64 | 23 | -41 | 0 | 32 |
| `tigard` | 267/290 | 290/290 | +23 | 23 | 0 | -23 | 0 | 23 |
| `watchy` | 158/192 | 177/192 | +19 | 34 | 14 | -20 | 0 | 20 |
| `orangecrab_ext_pll` | 533/735 | 540/735 | +7 | 33 | 3 | -30 | 0 | 18 |
| `esp_prog` | 45/46 | 45/46 | +0 | 1 | 1 | +0 | 0 | 0 |
| **6 affected KRT boards** | **1472/2034** | **1574/2034** | **+102** | **202** | **41** | **-161 (-79.7%)** | **0** | **111** |

`tigard` now routes **290/290 (100.0%)** cleanly with `0` new KiCad 10.0.8 DRC violations, raising
complete KRT boards from `9/21` to `10/21`.

## KRT open connections by cause (`tools/gap_report.py`)

| cause | K1 baseline | after K2 Cause #1 (`boxed-in`) | after K2 Cause #2 (`no-terminal`) | delta vs K2 Cause #1 |
|---|---:|---:|---:|---:|
| `no-terminal` | 202 | 202 | 41 | -161 |
| `boxed-in` | 666 | 247 | 275 | +28 |
| `fine-pitch` | 80 | 240 | 258 | +18 |
| `congestion` | 68 | 125 | 151 | +26 |
| `no-blocker` | 29 | 41 | 12 | -29 |
| **total open** | **1045** | **855** | **737** | **-118** |

(Totals vs `krt-boards/0011` (`839` open on `main` post-C6 `#157`): `839 -> 737`, `-102` open.)

## Full 29-board before/after table

Before = `pc/0018` (8 demos) and `krt-boards/0011` (21 KRT boards). After = this PR (`0` new KiCad
10.0.8 DRC violations across all 29 boards).

| suite | board | routed before | routed after | change | new DRC before / after | vias before / after | expansions before | expansions after | `no-terminal` before / after |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| demos | `ecc83-pp` | 20/20 | 20/20 | +0 | 0 / 0 | 0 / 0 | 51,955 | 51,955 | — |
| demos | `interf_u` | 197/200 | 197/200 | +0 | 0 / 0 | 66 / 66 | 28,873,633 | 28,873,633 | — |
| demos | `pic_programmer` | 125/125 | 125/125 | +0 | 0 / 0 | 1 / 1 | 6,681,417 | 6,681,417 | — |
| demos | `StickHub` | 224/226 | 224/226 | +0 | 0 / 0 | 49 / 49 | 3,355,339 | 3,355,339 | — |
| demos | `multichannel_mixer-unrouted` | 160/160 | 160/160 | +0 | 0 / 0 | 40 / 40 | 3,242,262 | 3,242,262 | — |
| demos | `complex_hierarchy` | 112/112 | 112/112 | +0 | 0 / 0 | 0 / 0 | 1,026,405 | 1,026,405 | — |
| demos | `kit-dev-coldfire-xilinx_5213` | 531/534 | 531/534 | +0 | 0 / 0 | 251 / 251 | 119,400,347 | 119,400,347 | — |
| demos | `video` | 1429/1458 | 1429/1458 | +0 | 0 / 0 | 902 / 902 | 1,170,228,205 | 1,170,228,205 | — |
| krt-boards | `cap_chain` | 4/4 | 4/4 | +0 | 0 / 0 | 0 / 0 | 3,252 | 3,252 | 0 / 0 |
| krt-boards | `esp_prog` | 45/46 | 45/46 | +0 | 0 / 0 | 14 / 14 | 879,998 | 879,998 | 1 / 1 |
| krt-boards | `fb_t2q_fresh` | 121/139 | 121/139 | +0 | 0 / 0 | 118 / 118 | 170,116,771 | 179,466,501 | 0 / 0 |
| krt-boards | `fb_t2q_human` | 121/139 | 121/139 | +0 | 0 / 0 | 111 / 111 | 137,800,373 | 143,593,496 | 0 / 0 |
| krt-boards | `fb_t2q_pairs` | 121/139 | 121/139 | +0 | 0 / 0 | 118 / 118 | 170,116,771 | 179,466,501 | 0 / 0 |
| krt-boards | `fb_t2q_pairs2` | 120/139 | 120/139 | +0 | 0 / 0 | 105 / 105 | 133,770,757 | 144,986,008 | 0 / 0 |
| krt-boards | `flat_hierarchy` | 127/127 | 127/127 | +0 | 0 / 0 | 1 / 1 | 5,596,203 | 5,596,203 | 0 / 0 |
| krt-boards | `glasgow_revC` | 744/811 | 744/811 | +0 | 0 / 0 | 275 / 275 | 313,134,509 | 330,482,331 | 0 / 0 |
| krt-boards | `haasoscope_pro_max_test` | 318/544 | 346/544 | +28 | 0 / 0 | 146 / 186 | 793,277,408 | 2,667,130,919 | 47 / 0 |
| krt-boards | `lvds_converter_dualclk` | 54/54 | 54/54 | +0 | 0 / 0 | 12 / 12 | 1,533,836 | 1,533,836 | 0 / 0 |
| krt-boards | `orangecrab_ext_pll` | 533/735 | 540/735 | +7 | 0 / 0 | 136 / 133 | 188,678,835 | 304,926,000 | 33 / 3 |
| krt-boards | `qfn_csi_underpad_diff` | 4/4 | 4/4 | +0 | 0 / 0 | 3 / 3 | 1,511,055 | 1,511,055 | 0 / 0 |
| krt-boards | `qfn_diffpair_escape` | 1/1 | 1/1 | +0 | 0 / 0 | 0 / 0 | 4 | 4 | 0 / 0 |
| krt-boards | `qfn_interior_pads` | 3/3 | 3/3 | +0 | 0 / 0 | 0 / 0 | 38 | 38 | 0 / 0 |
| krt-boards | `qfn_underpad_coupling` | 0/0 | 0/0 | +0 | 0 / 0 | 0 / 0 | 0 | 0 | 0 / 0 |
| krt-boards | `rp2350_fpga_eensy_prePlane` | 151/227 | 176/227 | +25 | 0 / 0 | 32 / 71 | 37,683,553 | 117,891,096 | 64 / 23 |
| krt-boards | `sonde_u` | 66/66 | 66/66 | +0 | 0 / 0 | 3 / 3 | 1,178,302 | 1,178,302 | 0 / 0 |
| krt-boards | `splitflap_driver` | 201/201 | 201/201 | +0 | 0 / 0 | 106 / 106 | 8,994,962 | 8,994,962 | 0 / 0 |
| krt-boards | `tigard` | 267/290 | 290/290 | +23 | 0 / 0 | 97 / 111 | 14,475,797 | 16,673,003 | 23 / 0 |
| krt-boards | `ulx3s` | 690/827 | 690/827 | +0 | 0 / 0 | 247 / 247 | 444,669,175 | 492,318,511 | 0 / 0 |
| krt-boards | `watchy` | 158/192 | 177/192 | +19 | 0 / 0 | 51 / 77 | 5,154,459 | 6,152,279 | 34 / 14 |
| | **8 demos** | **2798/2835** | **2798/2835** | **+0** | **0 / 0** | **1309 / 1309** | **1,332,859,563** | **1,332,859,563** | **—** |
| | **21 KRT boards** | **3849/4688** | **3951/4688** | **+102** | **0 / 0** | **1575 / 1691** | **2,428,576,058** | **4,602,784,295** | **202 / 41** |
| | **all 29 boards** | **6647/7523** | **6749/7523** | **+102** | **0 / 0** | **2884 / 3000** | **3,761,435,621** | **5,935,643,858** | **—** |

## Determinism (`tools/determinism.py --threads 8 --project-rules`)

| suite | board | runs | status | routed (router) | expansions | searches | SHA-256 (16 hex) |
|---|---|---|---|---:|---:|---:|---|
| krt-boards | `esp_prog` | 8t-a, 8t-b, 1t | identical | 45 | 879,998 | 305 | `1e6dc4d2a0b3e933` |
| krt-boards | `watchy` | 8t-a, 8t-b, 1t | identical | 177 | 6,152,251 | 1,442 | `5d0e6d226c1d15dd` |
| krt-boards | `tigard` | 8t-a, 8t-b, 1t | identical | 311 | 16,673,003 | 2,472 | `290092d66203f9c3` |
| krt-boards | `rp2350_fpga_eensy_prePlane` | 8t-a, 8t-b, 1t | identical | 190 | 110,655,902 | 10,706 | `3ae3e3484162bd06` |
| krt-boards | `orangecrab_ext_pll` | 8t-a, 8t-b, 1t | identical | 544 | 276,658,157 | 21,943 | `1e892ac7d901ee2e` |

Note: `haasoscope_pro_max_test` is capped to single-worker context allocation on this 10-layer grid
under default scratch budget (`max_scratch_mb`), and all five affected multi-threaded boards match
`bench_krt/*.ses` byte-for-byte across `1t`, `8t-a`, and `8t-b`.
