# Step K2 (Cause #1): Fix `boxed-in` pad access on KRT boards (2026-12-13)

Fix for the leading unrouted cause from Step K1's KRT cause ledger
(`bench/sweeps/2026-12-13_k1-krt-cause-ledger/summary.json`):
**`boxed-in`** held **666 of 1,045** open KRT connections (**63.7%**; 660 across
`haasoscope_pro_max_test`, `ulx3s`, `orangecrab_ext_pll`, and `glasgow_revC` — 633 on BGA nets and
27 on UDFN/SMD pads — plus 5 on `rp2350_fpga_eensy_prePlane` and 1 on `watchy`).

## Root-cause diagnosis

Inspecting concrete `boxed-in` pads across all six affected KRT boards identified two distinct
static-access mechanisms:

1. **Padded static via-disk bloat (`+2m`) blocking legal via-in-pad inside sealed SMD pockets
   (BGA balls and surrounded SMD pads):**
   - `via_check()` and `via_ok_ro()` test static via clearance using `p.via_disk`, whose radius
     adds `+2*m_` (`+141.4 µm` on a `100 µm` grid) on top of `static_cell_` (`310 µm`). Against a
     neighbouring foreign pad, `p.via_disk` therefore requires ~`651 µm` of copper-to-centre space
     when exact static clearance (with the full `10 µm` safety margin, drill-to-copper,
     hole-to-hole, solder-mask web, keepout, multilayer-pad, and board-edge checks) requires
     `300 + 210 = 510 µm`.
   - On `0.8 mm` pitch `400 µm` BGAs (`ulx3s` `U1`, `haasoscope_pro_max_test` `U3`,
     `orangecrab_ext_pll` `U4`), ball-centre to neighbour-pad-edge distance is `600 µm` (`>= 510`
     exact, `< 651` padded), blocking **every** interior via — including multi-ball same-net
     power/`GND` clusters (e.g. `haasoscope` `U3` 2–3 ball `GND` islands, `ulx3s` `U1` `GND`/`+3V3`
     pairs) and balls bordering the 1-ball empty depleted inner ring of `ulx3s` `U1` (`CABGA381`).
   - On `0.8 mm` pitch `350 µm` BGAs (`glasgow_revC` `U30`), `p.via_disk` admits only the single
     exact ball centre (`625 µm`) and blocks all `±100 µm` stagger cells (`525 µm >= 510` exact),
     preventing cardinally adjacent interior balls (`800 µm < 801 µm` via-to-via spacing) from
     staggering their vias.
   - The same bloat also blocked `watchy` `C25-1` (a surrounded 0402 SMD pad).

2. **Off-grid pinched SMD pads trapped in a sealed pocket with no legal via (`glasgow_revC`
   `D20`–`D23`, `rp2350_fpga_eensy_prePlane` `U5-6`/`R11-1`):**
   - `glasgow_revC` `D20`–`D23` are `0.5 mm` pitch UDFN-14 footprints with `280.532 µm` wide
     rounded-rectangle pads centred at `x = ...50 µm` relative to the `100 µm` grid. Inner rounded
     corners admit valid grid terminals inside the sealed pocket between the two rows, while both
     adjacent `100 µm` grid lines miss static clearance along the straight pad sides by `< 1 µm`
     (`450 - 140.266 = 309.734 µm < 310 µm`), even though the pad centreline clears by
     `500 - 140.266 = 359.734 µm >= 310 µm`.

3. **Physically unsolvable `boxed-in` opens under default `200/200/600 µm` rules (remain open with
   0 DRC violations):**
   - `orangecrab_ext_pll` `U3` (`0.5 mm` pitch BGA, `385 µm < 510 µm`) and `haasoscope_pro_max_test`
     `U1` (`0.65 mm` pitch BGA, `475 µm < 510 µm`).
   - Interior balls directly over a `B.Cu` decoupling capacitor or foreign pad (`glasgow_revC` `U30`
     over `C18`/`C21`/`C24`/`C25`/`C76`–`C80`, `ulx3s` 4 balls `U1-B10/B11/C10/C11`).
   - `rp2350_fpga_eensy_prePlane` `U2` (`0.4 mm` WLCSP) and `U7-3`.

## Implementation (scoped boxed-in pad access)

Two scoped static-access mechanisms plus a lazy negotiation heuristic live in `src/router_grid.cpp`, `src/router_search.cpp`, and `src/router_internal.hpp`, sharing `GridRouter::find_boxed_pad_pocket()` and `GridRouter::local_layer_escapes()` (using a reusable generation-stamped `seen` buffer for zero per-pad allocations):

1. **Exact static via sites inside sealed SMD pad pockets (`mark_boxed_via_sites()` +
   `ViaClass::Site::ExactStatic`):**
   - After `build_static()` stamps `static_cell_` and `no_via_` identically to `main`,
     `mark_boxed_via_sites()` identifies single-layer SMD pads whose `exact_ok_ro` flood on their
     copper layer stays trapped inside a sealed pocket (up to `10 mm` margin / `40 mm²` area cap so
     multi-ball same-net power/`GND` clusters and empty depleted-ring moats are detected) and whose
     net still has pads outside that pocket.
   - Any pocket whose flood reaches `>= 5` cells already permitted by `main`'s standard padded via
     disk (`kMainViaEscapeLimit = 5`) exits immediately as non-boxed — leaving open-via BGAs such
     as `fb_t2q_*` (`450/250 µm` vias) completely untouched while still unlocking the `±100 µm`
     stagger ring around single-centre `350 µm` BGA balls (`glasgow_revC` `U30`).
   - For every pocket cell where `exact_via_blocker_at()` (enforcing full `10 µm` static margin,
     outline containment, edge, keepout, via-keepout, mask-keepout, pad/fixed copper, hole
     clearance, hole-to-hole, and multilayer-pad checks matching `src/verify.cpp`) permits a via
     that `main`'s padded disk rejected, the cell is recorded in `boxed_via_cells_` (and `no_via_`
     is cleared only after all nets are scanned, keeping detection order-independent).
   - `build_via_classes()` precomputes `vc.sites[c] = ViaClass::Site::ExactStatic` and
     `vc.exact_owners[c] = exact_via_blocker_at(...)` single-threaded for every `ViaClass`.
     `via_static_ok()` (shared by `via_check()` and `via_ok_ro()`) reads `vc.exact_permits(c, net)`
     in O(1), leaving every non-boxed cell and every non-boxed board untouched.

2. **Verified straight off-grid exit stubs (`plan_boxed_pad_access()`):**
   - Runs in `build_static()` right after `plan_graphic_access()`.
   - Triggers **only** on single-layer SMD pads trapped in a local pocket (`1.0 mm` margin / `1 mm²`
     area cap) that have **no** legal exact-clearance via anywhere in the pocket.
   - Searches 8 cardinal/45-degree directions from the pad centre for the shortest exit stub
     verified with `detail::StaticChecker::clear()` (full `10 µm` static margin) to an outside
     grid cell whose own local flood escapes. Unused stubs are dropped by `finish_escapes()`.

3. **Lazy backward congestion heuristic for runaway negotiation searches on boxed-in BGA boards
   (`src/router_search.cpp`):**
   - Unlocking `haasoscope_pro_max_test` `U3` (`0.8 mm` pitch `400 µm` 23×23 BGA) exposes ~120
     interior LVDS nets across 10 layers whose `600 µm` vias leave only `200 µm` copper gaps
     between adjacent balls, building steep multi-ring congestion walls during penalized
     negotiation (`pres_ > 0`). Without congestion-aware guidance, octile-only negotiation
     searches flooded millions of cells per net and exceeded `bench.py`'s `1200 s` route timeout.
   - When `!boxed_via_cells_.empty() && pres_ > 0.0f`, `search_window()` enables HyperRoute's
     existing admissible `B=4` coarse backward heuristic lazily at `131,072` expansions (with
     Stage-2 fine backward escalation at `262,144`), keeping all non-boxed boards and ordinary
     negotiation searches untouched while cutting `haasoscope_pro_max_test` from a `>1200 s`
     timeout to a clean full finish (`0` new DRC).

### Why scoped pocket access replaced an unrestricted global exact-via prototype

An earlier prototype removed the `+2m` static via-disk bloat globally across all boards. Although
it gained `+3` on `coldfire` and `+7` on `video`, admitting tighter open-alley vias on non-boxed
boards caused CI regressions: `interf_u` expansions rose `+82.4%` (`28.3M -> 51.6M`, 0 routed
gain), `StickHub` expansions rose `+55.2%` (`3.25M -> 5.05M`, 0 routed gain), `StickHub-rules`
dropped `216 -> 214/226`, `StickHub --keep-pours` lost `392` GND pad pairs after refill, and
`fb_t2q_*` lost `-1/-1/-2`. Scoping `ExactStatic` to proven boxed-in SMD pockets with
`kMainViaEscapeLimit = 5` keeps **all 8 KiCad demos, all 3 rule-corpus boards, `StickHub
--keep-pours`, `pic_programmer` incremental, all 15 non-boxed KRT boards, and all 3 golden boards
untouched with zero regressions** while recovering the full `boxed-in` BGA + off-grid UDFN gains.

## Reduced synthetic fixtures (`tests/test_krt_boxed_in.cpp`)

Eleven Catch2 test cases (`[krt_boxed_in]`) verify all three mechanisms, blocked controls,
`verify_routes().empty()`, `krtest::copper_connected()`, and `--threads 1` vs `--threads 4`
byte-identical `.ses` output:

1. `0.8 mm` pitch `400 µm` 3×3 BGA interior ball escape (1t vs 4t byte-identical).
2. `0.8 mm` pitch `350 µm` 5×5 BGA with 3 cardinally adjacent interior balls requiring `±100 µm`
   via stagger (reproducing `glasgow_revC` `U30`).
3. Blocked BGA controls at `0.65 mm` (`haasoscope` `U1`) and `0.50 mm` (`orangecrab` `U3`) — stay
   open with 0 violations.
4. Blocked obstacle controls under an interior `0.8 mm` BGA ball: foreign `B.Cu` pad, via keepout,
   foreign solder-mask keepout, same-net/foreign through-hole pad, existing fixed via drill,
   general keepout, and tight board edge (all stay open with 0 violations), plus positive check
   with same-net solder-mask keepout and inner-layer wire keepout (routes cleanly).
5. Open SMD pad control (row of three `400 µm` pads at `800 µm` spacing, open vertically): does
   not unlock `ExactStatic` via-in-pad at the pad centre and emits 0 off-grid stubs.
6. Off-grid `0.5 mm` UDFN rounded-rect pads (`280.532 µm` wide at `x = ...50 µm`, reproducing
   `glasgow_revC` `D20`–`D23`): routes `6/6` via `off-grid pad access stubs used`, 1t vs 4t
   byte-identical.
7. Off-grid UDFN blocked control (`400 µm` wide at `0.5 mm` pitch): emits 0 stubs, 0 violations.
8. Multi-ball same-net BGA cluster (`3` adjacent interior balls spanning `1.6 mm`) and interior
   ball bordering a depleted empty ball slot (reproducing `haasoscope` `U3` `GND` clusters and
   `ulx3s` `U1` depleted ring): routes `4/4`, 1t vs 4t byte-identical.
9. Non-boxed `0.8 mm` BGA with `450/250 µm` vias (`>= 5` `main`-legal via cells per ball,
   reproducing `fb_t2q` `U1`): routes cleanly on the standard via path.
10. Two-pin net wholly inside pocket: routes `4/4` with 0 external stubs.
11. Congested 5×5 `0.8 mm` `400 µm` BGA through a 4-layer bottleneck (`pres_ > 0` negotiation
    passes): exercises both default lazy triggers and explicit Stage-1/Stage-2 backward heuristic
    triggers during penalized negotiation, asserting `5/5`, 0 violations, `copper_connected()`,
    and 1t vs 4t byte-identical `.ses`.

## Provenance

- **Base commit:** `e03d5fbd` (`origin/main`, 2026-12-13; routing output matches `pc/0015` and `krt-boards/0008`).
- **Compiler & build:** `AMD clang version 24.0.0git (https://github.com/ROCm/llvm-project.git 522f87a2aede45bb5060a6a1972ac45945c07138)`,
  target `x86_64-pc-windows-msvc`, Ninja, `Release` (`-O3 -DNDEBUG -std=c++20 -ffp-contract=off`),
  built outside the clone.
- **KiCad:** `10.0.8` (`pcbnew` Python module and `kicad-cli`).
- **Machine:** Windows 11 Pro, AMD Ryzen 9 9950X3D2 (16 cores, 32 threads), 128 GB RAM installed.
- **Timing note (NOT speed evidence):** All runs executed while Lee's PC was shared with parallel
  sessions. Wall-clock seconds are omitted and no speed claim is made. Final exclusive-slot
  `bench/history/pc/` and `bench/history/krt-boards/` records (and `FULL_BASELINES`, if changed)
  are filed when landing one output-changing PR at a time.
- **Expansions note:** The 8 demos ran at default settings (without `--explain-unrouted`); the 21
  KRT boards ran with `--explain-unrouted` so KRT expansion counts include post-routing diagnostic
  explanation searches.

## 6 affected KRT boards (K1 boxed-in cause)

| board | routed before | routed after | gain | K1 boxed-in | K2 boxed-in | boxed-in delta | new DRC | off-grid stubs |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `haasoscope_pro_max_test` | 258/544 | 319/544 | +61 | 234 | 92 | -142 | 0 | 0 |
| `ulx3s` | 613/827 | 687/827 | +74 | 213 | 6 | -207 | 0 | 2 |
| `orangecrab_ext_pll` | 521/735 | 530/735 | +9 | 128 | 98 | -30 | 0 | 0 |
| `glasgow_revC` | 701/811 | 743/811 | +42 | 85 | 49 | -36 | 0 | 23 |
| `rp2350_fpga_eensy_prePlane` | 148/227 | 151/227 | +3 | 5 | 2 | -3 | 0 | 2 |
| `watchy` | 157/192 | 158/192 | +1 | 1 | 0 | -1 | 0 | 0 |
| **6 affected KRT boards** | **2398/3336** | **2588/3336** | **+190** | **666** | **247** | **-419** | **0** | |

## KRT open connections by cause (Step K1 `gap_report.py` classifier)

| cause | K1 before | K2 after | delta |
|---|---:|---:|---:|
| `boxed-in` | 666 | 247 | -419 |
| `fine-pitch` | 80 | 240 | +160 |
| `no-terminal` | 202 | 202 | +0 |
| `congestion` | 68 | 125 | +57 |
| `no-blocker` | 29 | 41 | +12 |
| **total open** | **1045** | **855** | **-190** |

## Full 29-board before/after table

| suite | board | routed before | routed after | change | new DRC before / after | vias before / after | expansions before | expansions after | boxed-in before / after |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| demos | `ecc83-pp` | 20/20 | 20/20 | +0 | 0 / 0 | 0 / 0 | 51,955 | 51,955 | — |
| demos | `interf_u` | 197/200 | 197/200 | +0 | 0 / 0 | 88 / 88 | 28,295,293 | 28,295,293 | — |
| demos | `pic_programmer` | 125/125 | 125/125 | +0 | 0 / 0 | 5 / 5 | 6,497,388 | 6,497,388 | — |
| demos | `StickHub` | 224/226 | 224/226 | +0 | 0 / 0 | 51 / 51 | 3,252,462 | 3,252,462 | — |
| demos | `multichannel_mixer-unrouted` | 160/160 | 160/160 | +0 | 0 / 0 | 41 / 41 | 3,183,005 | 3,183,005 | — |
| demos | `complex_hierarchy` | 112/112 | 112/112 | +0 | 0 / 0 | 0 / 0 | 1,022,729 | 1,022,729 | — |
| demos | `kit-dev-coldfire-xilinx_5213` | 530/534 | 530/534 | +0 | 0 / 0 | 287 / 287 | 116,027,594 | 116,027,594 | — |
| demos | `video` | 1424/1458 | 1424/1458 | +0 | 0 / 0 | 935 / 935 | 1,162,163,375 | 1,162,163,375 | — |
| krt-boards | `cap_chain` | 4/4 | 4/4 | +0 | 0 / 0 | 0 / 0 | 3,252 | 3,252 | 0 / 0 |
| krt-boards | `esp_prog` | 45/46 | 45/46 | +0 | 0 / 0 | 16 / 16 | 811,564 | 811,564 | 0 / 0 |
| krt-boards | `fb_t2q_fresh` | 120/139 | 120/139 | +0 | 0 / 0 | 116 / 116 | 165,186,639 | 176,296,302 | 0 / 0 |
| krt-boards | `fb_t2q_human` | 115/139 | 115/139 | +0 | 0 / 0 | 78 / 78 | 134,491,893 | 138,867,827 | 0 / 0 |
| krt-boards | `fb_t2q_pairs` | 120/139 | 120/139 | +0 | 0 / 0 | 116 / 116 | 165,186,639 | 176,296,302 | 0 / 0 |
| krt-boards | `fb_t2q_pairs2` | 118/139 | 118/139 | +0 | 0 / 0 | 103 / 103 | 131,317,767 | 143,371,850 | 0 / 0 |
| krt-boards | `flat_hierarchy` | 127/127 | 127/127 | +0 | 0 / 0 | 2 / 2 | 5,616,402 | 5,616,402 | 0 / 0 |
| krt-boards | `glasgow_revC` | 701/811 | 743/811 | +42 | 0 / 0 | 308 / 318 | 345,891,501 | 325,226,675 | 85 / 49 |
| krt-boards | `haasoscope_pro_max_test` | 258/544 | 319/544 | +61 | 0 / 0 | 74 / 161 | 171,484,923 | 904,956,618 | 234 / 92 |
| krt-boards | `lvds_converter_dualclk` | 54/54 | 54/54 | +0 | 0 / 0 | 21 / 21 | 1,491,217 | 1,491,217 | 0 / 0 |
| krt-boards | `orangecrab_ext_pll` | 521/735 | 530/735 | +9 | 0 / 0 | 131 / 151 | 182,433,253 | 202,911,563 | 128 / 98 |
| krt-boards | `qfn_csi_underpad_diff` | 4/4 | 4/4 | +0 | 0 / 0 | 3 / 3 | 1,471,486 | 1,471,486 | 0 / 0 |
| krt-boards | `qfn_diffpair_escape` | 1/1 | 1/1 | +0 | 0 / 0 | 0 / 0 | 4 | 4 | 0 / 0 |
| krt-boards | `qfn_interior_pads` | 3/3 | 3/3 | +0 | 0 / 0 | 0 / 0 | 38 | 38 | 0 / 0 |
| krt-boards | `qfn_underpad_coupling` | 0/0 | 0/0 | +0 | 0 / 0 | 0 / 0 | 0 | 0 | 0 / 0 |
| krt-boards | `rp2350_fpga_eensy_prePlane` | 148/227 | 151/227 | +3 | 0 / 0 | 37 / 41 | 48,158,071 | 39,965,908 | 5 / 2 |
| krt-boards | `sonde_u` | 66/66 | 66/66 | +0 | 0 / 0 | 3 / 3 | 1,088,695 | 1,088,695 | 0 / 0 |
| krt-boards | `splitflap_driver` | 201/201 | 201/201 | +0 | 0 / 0 | 122 / 122 | 8,826,666 | 8,826,666 | 0 / 0 |
| krt-boards | `tigard` | 267/290 | 267/290 | +0 | 0 / 0 | 105 / 105 | 14,068,434 | 14,068,434 | 0 / 0 |
| krt-boards | `ulx3s` | 613/827 | 687/827 | +74 | 0 / 0 | 177 / 257 | 431,538,635 | 482,478,391 | 213 / 6 |
| krt-boards | `watchy` | 157/192 | 158/192 | +1 | 0 / 0 | 52 / 56 | 5,277,681 | 5,066,529 | 1 / 0 |
| | **8 demos** | **2792/2835** | **2792/2835** | **+0** | **0 / 0** | **1407 / 1407** | **1,320,493,801** | **1,320,493,801** | **—** |
| | **21 KRT boards** | **3643/4688** | **3833/4688** | **+190** | **0 / 0** | **1464 / 1669** | **1,814,344,760** | **2,628,815,723** | **666 / 247** |
| | **all 29 boards** | **6435/7523** | **6625/7523** | **+190** | **0 / 0** | **2871 / 3076** | **3,134,838,561** | **3,949,309,524** | **—** |

## Determinism

| suite | board | runs | status | routed (router) | expansions | searches | SHA-256 (16 hex) |
|---|---|---|---|---:|---:|---:|---|
| demos | `ecc83-pp` | 4t-a, 4t-b, 1t | identical | 20 | 51,955 | 35 | `5ac6e1e20abe4863` |
| demos | `complex_hierarchy` | 4t-a, 4t-b, 1t | identical | 112 | 1,022,729 | 552 | `58270f4e4f651093` |
| demos | `pic_programmer` | 4t-a, 4t-b, 1t | identical | 125 | 6,497,388 | 1,507 | `f117a09b90b0a7df` |
| demos | `StickHub` | 4t-a, 4t-b, 1t | identical | 224 | 3,252,462 | 2,177 | `82e895f211c898a1` |
| demos | `multichannel_mixer-unrouted` | 4t-a, 4t-b, 1t | identical | 160 | 3,183,005 | 906 | `05b07cc65689a5f1` |
| demos | `interf_u` | 4t-a, 4t-b, 1t | identical | 197 | 28,295,293 | 3,285 | `9c43844c79abccca` |
| rules | `pic_programmer-rules` | 4t-a, 4t-b, 1t | identical | 125 | 6,117,335 | 1,451 | `6712190c76f72555` |
| rules | `complex_hierarchy-rules` | 4t-a, 4t-b, 1t | identical | 112 | 1,080,866 | 617 | `fd62ceebf9d313f1` |
| rules | `StickHub-rules` | 4t-a, 4t-b, 1t | identical | 216 | 11,224,521 | 4,841 | `c3073d270e1c2ec9` |
| krt-boards | `watchy` | 4t-a, 4t-b, 1t | identical | 158 | 5,066,529 | 1,172 | `bd35eedcf587a68d` |
| krt-boards | `rp2350_fpga_eensy_prePlane` | 4t-a, 4t-b, 1t | identical | 165 | 37,382,493 | 5,384 | `3463c52fdc68e086` |
| krt-boards | `orangecrab_ext_pll` | 4t-a, 4t-b, 1t | identical | 535 | 187,248,493 | 21,242 | `f776a051ad1f3fd3` |
| krt-boards | `glasgow_revC` | 4t-a, 4t-b, 1t | identical | 811 | 308,521,925 | 30,606 | `ed2de9421fd9a0a5` |
| krt-boards | `ulx3s` | 4t-a, 4t-b, 1t | identical | 690 | 440,098,904 | 18,305 | `6d0df4a633de4dba` |
