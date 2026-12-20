# `ulx3s`: DRC identity matching and violation isolation (steps 08 and 14)

**Scope.** This folder holds the `ulx3s` portion of roadmap step 08 (reproducing and matching original, stripped, routed, and re-imported DRC identities) and step 14 (splitting mask bridges, copper clearance/shorting, and hole clearance; comparing rule settings; producing small synthetic reproductions; and classifying causes before step 15 proposes any fix). `esp_prog` and `watchy` are tracked separately.

All 20 new DRC violations on uncapped `ulx3s` (`609/827` routed) are confirmed real KiCad 10.0.8 DRC errors caused by **two export/model omissions** across **four footprints** (`BAT1`, `RP1`, `RP2`, `RP3`):

1. **Per-pad local `(clearance 0.7)` on `BAT1` Pad 1 (`21cf6b4c-e743-45c8-845d-22fe3575b9e2`, `/power/VBAT` on `B.Cu`)** — **6 new violations**: 4 copper `clearance` + 2 `hole_clearance`. KiCad's Specctra DSN exporter omits per-pad clearance overrides completely, and `Board::Pad` / `src/obstacles.cpp` has no per-pad clearance field.
2. **Normally-closed solder-jumper footprints `RP1`, `RP2`, `RP3` (`jumper:R_0805_2012Metric_Pad1.29x1.40mm_HandSolder_Jumper_NC` on `B.Cu`)** — **14 new violations**:
   - **5 copper violations** (4 `clearance` + 1 physical `shorting_items`) against the footprint's `<no net>` `B.Cu` `fp_poly` bridge.
   - **9 `solder_mask_bridge` violations** (6 track-vs-`B.Mask` + 3 multiplicity increases on pre-existing `(B.Mask, Pad 1)` pairs) against the footprint's `B.Mask` `fp_line` aperture.
   - KiCad's DSN exporter omits `fp_poly` on copper layers and exports the `B.Mask` line only as a cosmetic `(outline (path signal ...))`; `tools/kicad_roundtrip.py` (`add_graphic_keepouts`, line 678) then skips both graphics because their bounding boxes intersect pads of their own footprint.

The three synthetic fixtures reproduce the pad-clearance, copper and mask mechanisms. The mask fixture also admits a clean outer-corner approach. A full-board reroute would be needed to establish how many of the 20 entries can be removed at the same connectivity.

---

## 1. Evidence sources and cross-run comparison (step 08)

Primary evidence comes from the sole Windows KRT baseline at `main` `9557422` (`D:/hr-krt-9557422-2026-11-23/boards/ulx3s*`, kept read-only), cross-checked by re-running KiCad 10.0.8 DRC and SES re-import in an isolated scratch directory, and compared against the retained GitHub Actions PR #83 artifact (`run 45143482009`, `benchmark-krt-boards-hyperroute`) and the historical 170 s capped cloud screen (`bench/sweeps/2026-11-23_krt-boards-first-look/results.json`). No local concurrent router or timing run was executed.

| Run | Commit / Host | Cap / Stopped early | Routed (KiCad / Router) | Expansions | Vias / Track mm | Baseline DRC | Routed DRC | New DRC (`clr / short / hole / mask`) |
|---|---|---|---|---|---|---|---|---|
| **Windows baseline (primary)** | `9557422`, Win 11, Ryzen 9 9950X3D2 (32t), Clang 23.1.6, `--large-pages` | 1200 s / `false` | 609/827 (`645/867`) | 517,951,907 | 217 / 3147.7 | 283 | 303 | **20** (`8 / 1 / 2 / 9`) |
| **CI benchmark (`45143482009`)** | PR #83, Ubuntu 24.04 shared runner, GCC | 1200 s / `false` | 609/827 (`645/867`) | 517,951,907 | 217 / 3147.7 | 283 | 303 | **20** (`8 / 1 / 2 / 9`) |
| **Historical capped screen** | `94b14aa`, 2-core cloud, GCC 13.3 | 170 s / `true` | 259/827 (`272/867`) | 364,316,265 | 80 / 1755.4 | 283 | unrecorded | **12** (`5 / 0 / 1 / 6`) |

Input integrity: `bench/corpus/krt/ulx3s.kicad_pcb` matches `D:/hr-krt-9557422-2026-11-23/inputs/ulx3s.kicad_pcb` byte for byte (`sha256: 93da51391b6931e43b2ce04701de7c04c0f7b214cba0a62093d47e7e3530b1c5`).

### Original vs stripped vs routed vs re-imported DRC matching

| Comparison | UUID signature diff (`only_a / only_b`) | Exact geometry diff (`only_a / only_b`) | Aperture + net diff (`only_a / only_b`) | Classification |
|---|---|---|---|---|
| Original `ulx3s.kicad_pcb` vs stripped `ulx3s.kicad_pcb` | `0 / 0` | `0 / 0` | `0 / 0` | Stripping 32 copper-pour-only rule areas and adding 2 `TMP_KEEPOUT` zones for `U1`'s `F.Mask` lines leaves all 283 baseline violations identical. |
| Windows stripped vs CI stripped (`45143482009`) | `0 / 0` | `0 / 0` | `0 / 0` | Identical baseline DRC across Windows and Ubuntu KiCad 10.0.8. |
| Windows routed (saved) vs scratch DRC re-run on same file | `0 / 0` | `0 / 0` | `0 / 0` | The repeated check of this saved board matched. |
| Windows routed vs scratch re-import of identical `ulx3s.ses` | `17 / 17` | `3 / 3` | `0 / 0` | **17** UUID-signature differences per direction, including the **3** representative-track changes; **3** unchanged-UUID multiplicity increases (`RP1` Pad 1 `1->2`, `RP3` Pad 1 `1->3`); **3** representative-track flips by KiCad on `RP3`'s `solder_mask_bridge` (same aperture `8e50c73c-...`, same net `/power/P3V3`). |
| Windows routed vs CI routed (`45143482009`) | `17 / 17` | `3 / 3` | `0 / 0` | Exact same router search (`517,951,907` expansions, `30,962` searches, 1,397 tracks, 217 vias) and exact same 20 logical violations; differs only in fresh track/via UUIDs and KiCad's choice of representative `/power/P3V3` segment on `RP3`. |

### Independent re-import of the recorded session

Three further KiCad 10.0.8 imports used the same stripped board and SES. All three reproduced the exact multiset of routed segments and vias, including endpoints, widths, copper layers, drill sizes and nets. KiCad reported different items around the same mask aperture on RP3.

| Import | Routed errors | New vs stripped | Gone vs stripped | New mask bridges | Only saved / only re-imported, by aperture and net |
|---|---:|---:|---:|---:|---:|
| 1 | 306 | 24 | 1 | 13 | 6 / 9 |
| 2 | 303 | 20 | 0 | 9 | 2 / 2 |
| 3 | 306 | 24 | 1 | 13 | 6 / 9 |

In imports 1 and 3, RP3's aperture selected a via, pad and track on `+3V3` in place of a pad and track on `/power/P3V3`. Import 2 exchanged the short and zero-clearance labels on the RP1 and RP3 copper pairs. Each import reported eight new copper clearances, one short and two hole clearances. The saved Windows record remains 20 new entries, including nine mask bridges. The input and report hashes and both directional differences are in `review_reimports` in [the identity record](ulx3s_drc_identities.json).

### Distinguishing the 170 s capped screen (12 new) from the 1200 s run (20 new)

Both runs reported 283 violations before routing. The 170 s screen saved counts by type. Its baseline identities and routed DRC total were not retained. The two runs used different commits and budgets.

- At 170 s, HyperRoute stopped early at `364.3M` expansions with `259/827` connections, `80` vias, and `1755.4 mm` of track.
- Without the 170 s cap, HyperRoute ran to completion (`stopped_early: false`) at `518.0M` expansions with `609/827` connections (`2.35x`), `217` vias (`2.71x`), and `3147.7 mm` of track (`1.79x`).
- Between runs, clearance entries rose from 5 to 8, shorts from 0 to 1, hole-clearance entries from 1 to 2 and mask bridges from 6 to 9. Only the 1200 s artifact identifies the specific copper involved.

---

## 2. Complete ledger of all 20 confirmed new violations

Exact machine-readable signatures, UUIDs, endpoints, and cross-run flags are in [ulx3s_drc_identities.json](ulx3s_drc_identities.json).

| ID | Type | Footprint(s) | Net(s) | Required / Actual (mm) | Routed geometry (`B.Cu` seg / via, mm) | Validity & Cause |
|---|---|---|---|---|---|---|
| `ulx3s-01` | `clearance` | `BAT1` Pad 1 | `/power/VBAT` vs `GND` | `0.7000 / 0.5553` | Seg `(168.8797, 104.6) -> (169.9797, 104.6)` w=0.2 | Valid DRC; `BAT1` local `(clearance 0.7)` |
| `ulx3s-02` | `clearance` | `BAT1` Pad 1 | `/power/VBAT` vs `GND` | `0.7000 / 0.3553` | Via `(169.9797, 104.6)` 0.6/0.3 | Valid DRC; `BAT1` local `(clearance 0.7)` |
| `ulx3s-03` | `clearance` | `RP3` `fp_poly` | `<no net>` vs `/power/P3V3` | `0.2000 / 0.0047` | Seg `(150.0797, 77.8) -> (151.1797, 77.8)` w=0.2 | Valid DRC; skipped `B.Cu` `fp_poly` |
| `ulx3s-04` | `clearance` | `RP2` `fp_poly` | `<no net>` vs `/power/P2V5` | `0.2000 / 0.0348` | Seg `(107.0797, 80.0) -> (109.1797, 80.0)` w=0.2 | Valid DRC; skipped `B.Cu` `fp_poly` |
| `ulx3s-05` | `clearance` | `RP1` `fp_poly` | `<no net>` vs `/power/P1V1` | `0.2000 / 0.1780` | Seg `(152.9797, 96.7) -> (153.6797, 96.7)` w=0.2 | Valid DRC; skipped `B.Cu` `fp_poly` |
| `ulx3s-06` | `shorting_items` | `RP1` `fp_poly` | `<no net>` vs `+1V1` | overlap `0.0487` | Seg `(151.6797, 97.8) -> (147.9797, 94.1)` w=0.2 | **Valid physical short**; skipped `B.Cu` `fp_poly` |
| `ulx3s-07` | `clearance` | `BAT1` Pad 1 | `/power/VBAT` vs `/usb/ANT_433MHz` | `0.7000 / 0.5800` | Seg `(174.7797, 111.5) -> (171.5797, 108.3)` w=0.2 | Valid DRC; `BAT1` local `(clearance 0.7)` |
| `ulx3s-08` | `clearance` | `BAT1` Pad 1 | `/power/VBAT` vs `/usb/ANT_433MHz` | `0.7000 / 0.3800` | Via `(171.5797, 108.3)` 0.6/0.3 | Valid DRC; `BAT1` local `(clearance 0.7)` |
| `ulx3s-09` | `clearance` | `RP3` `fp_poly` | `<no net>` vs `+3V3` | `0.2000 / 0.0000` | Seg `(148.3797, 78.1) -> (148.9797, 78.7)` w=0.2 | Valid DRC (touching); skipped `B.Cu` `fp_poly` |
| `ulx3s-10` | `hole_clearance` | `BAT1` Pad 1 | `/power/VBAT` vs `/usb/ANT_433MHz` | `0.7000 / 0.5300` | Via `(171.5797, 108.3)` 0.6/0.3 | Valid DRC; `BAT1` local `(clearance 0.7)` |
| `ulx3s-11` | `hole_clearance` | `BAT1` Pad 1 | `/power/VBAT` vs `GND` | `0.7000 / 0.5053` | Via `(169.9797, 104.6)` 0.6/0.3 | Valid DRC; `BAT1` local `(clearance 0.7)` |
| `ulx3s-12` | `solder_mask_bridge` | `RP1` `B.Mask` | `/power/P1V1` | gap `-0.0013` | Seg `(152.9797, 96.7) -> (153.6797, 96.7)` w=0.2 | Valid DRC; skipped `B.Mask` `fp_line` (1 of 2) |
| `ulx3s-13` | `solder_mask_bridge` | `RP3` `B.Mask` | `/power/P3V3` | gap `-0.0923`† | Seg `(150.0797, 77.8) -> (151.1797, 77.8)` w=0.2† | Valid DRC; skipped `B.Mask` `fp_line` (1 of 3) |
| `ulx3s-14` | `solder_mask_bridge` | `RP3` `B.Mask` | `/power/P3V3` | gap `-0.0923`† | Seg `(150.0797, 77.8) -> (151.1797, 77.8)` w=0.2† | Valid DRC; skipped `B.Mask` `fp_line` (2 of 3) |
| `ulx3s-15` | `solder_mask_bridge` | `RP3` `B.Mask` + Pad 1 | `/power/P3V3` | pre-existing ×1→3 | Pre-existing UUID pair (`+1` of `+2` multiplicity) | Valid DRC multiplicity from bridged tracks |
| `ulx3s-16` | `solder_mask_bridge` | `RP2` `B.Mask` | `/power/P2V5` | gap `-0.0707` | Seg `(107.0797, 80.0) -> (109.1797, 80.0)` w=0.2 | Valid DRC; skipped `B.Mask` `fp_line` |
| `ulx3s-17` | `solder_mask_bridge` | `RP1` `B.Mask` + Pad 1 | `/power/P1V1` | pre-existing ×1→2 | Pre-existing UUID pair (`+1` multiplicity) | Valid DRC multiplicity from bridged tracks |
| `ulx3s-18` | `solder_mask_bridge` | `RP1` `B.Mask` | `/power/P1V1` | gap `-0.0013` | Seg `(152.9797, 96.7) -> (153.6797, 96.7)` w=0.2 | Valid DRC; skipped `B.Mask` `fp_line` (2 of 2) |
| `ulx3s-19` | `solder_mask_bridge` | `RP3` `B.Mask` | `/power/P3V3` | gap `-0.0923`† | Seg `(150.0797, 77.8) -> (151.1797, 77.8)` w=0.2† | Valid DRC; skipped `B.Mask` `fp_line` (3 of 3) |
| `ulx3s-20` | `solder_mask_bridge` | `RP3` `B.Mask` + Pad 1 | `/power/P3V3` | pre-existing ×1→3 | Pre-existing UUID pair (`+2` of `+2` multiplicity) | Valid DRC multiplicity from bridged tracks |

† On `RP3`, KiCad 10.0.8 non-deterministically selects either `/power/P3V3` track `(150.0797, 77.8) -> (151.1797, 77.8)` (Windows baseline, overlaps `B.Mask` capsule by `0.0923 mm`) or `(149.8797, 76.4) -> (149.8797, 76.7)` (CI `45143482009` and Windows scratch re-import, `+0.0345 mm` from the `B.Mask` stroke inside Pad 1's `+0.05 mm` mask expansion).

---

## 3. Split root-cause analysis and rule comparison (step 14)

### 3.1 Rule settings comparison

| Rule source | Value on `ulx3s` | Reaches HyperRoute? |
|---|---|---|
| `.kicad_pro` / `.kicad_dru` | Absent (`project_rules()` passes `[]`) | KiCad applies built-in defaults (`0.20 mm` clearance, `0.20 mm` width, `0.60/0.30 mm` via, `0.25 mm` hole clearance, `0.50 mm` edge clearance). |
| DSN `(structure (rule ...))` & `(class kicad_default ...)` | `width 200`, `clearance 200`, `clearance 50 (type smd_smd)` | Yes (`200 µm` + `10 µm` safety margin = `210 µm`; `hole_clearance = 250 µm`). |
| Embedded `(setup ...)` in `ulx3s.kicad_pcb` | `pad_to_mask_clearance 0.05`, `solder_mask_min_width 0.25`, `allow_soldermask_bridges_in_footprints no` | **No** (DSN carries no solder-mask rules). |
| Per-pad `(clearance 0.7)` on `BAT1` Pad 1 (`21cf6b4c-...` and `a2d75067-...`) | `0.7000 mm` copper & hole clearance | **No** (omitted from `ulx3s.dsn`; `Board::Pad` has no per-pad clearance field). |
| Per-pad `(clearance 0.4)` on `AUDIO1` NPTH holes | `0.4000 mm` hole clearance | **No** (KiCad exports `2200 µm` circle keepout = `1700 + 2×250`, using board default `0.25 mm` instead of `0.40 mm`; unhit in this run). |
| Footprint graphics `fp_poly` (`B.Cu`) & `fp_line` (`B.Mask`) on `RP1`, `RP2`, `RP3`, `D9`, `D51`, `D52` | `<no net>` copper bridge + `1.2 mm` mask opening spanning both pads | **No** (omitted by `ExportSpecctraDSN` and skipped by `tools/kicad_roundtrip.py:678` because their bounding boxes intersect pads of their own footprint). |

### 3.2 Copper clearance and hole clearance on `BAT1` Pad 1 (4 `clearance` + 2 `hole_clearance`)

`BAT1` (`Keystone_3000_1x12mm-CoinCell`, `B.Cu`, at `(164.585, 105.87)` rot `90°`) has rectangular Pad 1 (`21cf6b4c-...`, net `/power/VBAT`) centered at `(172.485, 105.87)` spanning `x ∈ [170.635, 174.335]`, `y ∈ [104.12, 107.62]`, with local `(clearance 0.7)`.

- `Via [GND]` at `(169.9797, 104.6)` (`0.60/0.30 mm`, annular ring `0.15 mm`): edge-to-center is `170.635 - 169.9797 = 0.6553 mm`:
  - Via copper clearance: `0.6553 - 0.3000 = 0.3553 mm` (`ulx3s-02`)
  - Via hole clearance: `0.6553 - 0.1500 = 0.5053 mm` (`ulx3s-11`)
  - Track `[GND]` copper clearance: `0.6553 - 0.1000 = 0.5553 mm` (`ulx3s-01`)
- `Via [/usb/ANT_433MHz]` at `(171.5797, 108.3)` (`0.60/0.30 mm`, annular ring `0.15 mm`): edge-to-center is `108.3 - 107.62 = 0.6800 mm`:
  - Via copper clearance: `0.6800 - 0.3000 = 0.3800 mm` (`ulx3s-08`)
  - Via hole clearance: `0.6800 - 0.1500 = 0.5300 mm` (`ulx3s-10`)
  - Track `[/usb/ANT_433MHz]` copper clearance: `0.6800 - 0.1000 = 0.5800 mm` (`ulx3s-07`)

All six distances exceed KiCad's board defaults (`0.20 mm` copper, `0.25 mm` hole) and satisfy HyperRoute's verifier, because the router never received `(clearance 0.7)`. Notice that **both `hole_clearance` violations share the exact same root cause**: KiCad enforces `max(board_hole_clearance, pad_local_clearance) = 0.7000 mm`, and for any full-annular-ring through-via (`0.60/0.30 mm`), enforcing `0.7000 mm` copper clearance automatically keeps the drill `>= 0.8500 mm` away.

### 3.3 Copper clearance and physical short on `RP1`/`RP2`/`RP3` `<no net>` `fp_poly` (4 `clearance` + 1 `shorting_items`)

Each of `RP1`, `RP2`, `RP3` is a `B.Cu` normally-closed 0805 solder jumper rotated `-90°` with a `<no net>` filled `fp_poly` (`[-0.4, 0.4] × [-0.5, 0.5]`, stroke `0.1 mm`) bridging Pad 1 and Pad 2. Because `ExportSpecctraDSN` omits copper `fp_poly` and `add_graphic_keepouts()` skips any footprint graphic intersecting a pad (`tools/kicad_roundtrip.py:678`), HyperRoute treats the `0.640 mm` gap between Pad 1 and Pad 2 as empty copper and routes pad-exit tracks directly into or beside the invisible polygon:

- **`ulx3s-06` (`shorting_items`, valid physical short)**: `Track [+1V1]` `(151.6797, 97.8) -> (147.9797, 94.1)` (radius `0.1 mm`) reaches `x = 151.7797`, physically overlapping `RP1`'s `<no net>` `fp_poly` (`x_min = 151.731`) by `0.0487 mm`.
- **`ulx3s-09` (`clearance`, actual `0.0000 mm`)**: `Track [+3V3]` `(148.3797, 78.1) -> (148.9797, 78.7)` touches `RP3`'s `<no net>` `fp_poly` corner `(148.972, 78.711)` (+ stroke `0.05 mm`).
- **`ulx3s-03`, `ulx3s-04`, `ulx3s-05` (`clearance`, actual `0.0047 / 0.0348 / 0.1780 mm`)**: `B.Cu` exit segments on `RP3` (`/power/P3V3`), `RP2` (`/power/P2V5`), and `RP1` (`/power/P1V1`) pass within `0.20 mm` of their own jumper's `<no net>` `fp_poly` corner.

### 3.4 Solder mask bridges on `RP1`/`RP2`/`RP3` `B.Mask` `fp_line` (9 `solder_mask_bridge`)

Each of `RP1`, `RP2`, `RP3` also carries `(fp_line (start -1 0) (end 1 0) (stroke (width 1.2)) (layer "B.Mask"))` (radius `0.60 mm` around the jumper spine), which is likewise skipped by `add_graphic_keepouts()`.

- On all three jumpers, routed `B.Cu` tracks enter the `B.Mask` capsule directly (`RP1`: `-0.0013 mm` and `-0.0987 mm`; `RP2`: `-0.0707 mm`; `RP3`: `-0.0923 mm` and `-0.2077 mm`).
- Under `(allow_soldermask_bridges_in_footprints no)`, KiCad enumerates exposed copper pairs across the bridged aperture:
  - Baseline (unrouted): 1 `(B.Mask, Pad 1)` per jumper.
  - `RP2` (1 track into Pad 1, 0 into Pad 2): `+1` `(B.Mask, Track)` = **+1 new**.
  - `RP1` (1 track into Pad 1, 1 into Pad 2): `+2` `(B.Mask, Track)` + `+1` duplicate `(B.Mask, Pad 1)` = **+3 new**.
  - `RP3` (2 tracks into Pad 1, 2 into Pad 2): `+3` `(B.Mask, Track)` + `+2` duplicate `(B.Mask, Pad 1)` = **+5 new**.
  - Total: `1 + 3 + 5 = 9` new `solder_mask_bridge` entries.
- On the synthetic jumper, the outer-corner approach to both pads leaves the mask-bridge count at three, with neither added track reported. Enabling `allow_soldermask_bridges_in_footprints` clears the mask-bridge reports in the rule-toggle case.

---

## 4. Synthetic native KiCad reproductions

The three AGPL-3.0-or-later fixtures in `repros/` isolate the reported mechanisms on small boards with synthetic net names and UUIDs. The jumper uses dimensions from the observed contact geometry. The upstream board and its silkscreen are recorded separately in `bench/corpus/krt/PROVENANCE.json`.

1. [repros/pad_clearance_copper_and_hole.kicad_pcb](repros/pad_clearance_copper_and_hole.kicad_pcb): Isolates `BAT1` Pad 1's `(clearance 0.7)` override on `B.Cu`. Proves `ExportSpecctraDSN` drops `(clearance 0.7)` and KiCad 10.0.8 emits both `clearance (pad clearance 0.7000 mm)` and `hole_clearance (pad clearance 0.7000 mm)` for a `0.60/0.30 mm` through-via and `0.20 mm` track placed at `0.65 mm` center-to-pad-edge.
2. [repros/nc_jumper_copper_short_and_clearance.kicad_pcb](repros/nc_jumper_copper_short_and_clearance.kicad_pcb): Isolates `RP1`/`RP2`/`RP3`'s `<no net>` `B.Cu` `fp_poly` without any `B.Mask` line. Proves `add_graphic_keepouts()` skips it (`0` keepouts added), DSN omits it, and KiCad 10.0.8 emits both `clearance` and physical `shorting_items` for `B.Cu` tracks entering the jumper gap.
3. [repros/nc_jumper_mask_bridge.kicad_pcb](repros/nc_jumper_mask_bridge.kicad_pcb): Isolates `RP1`/`RP2`/`RP3`'s `B.Mask` `fp_line` under `(allow_soldermask_bridges_in_footprints no)`. Proves `add_graphic_keepouts()` skips it, tracks inside the `B.Mask` capsule increase the mask-bridge count from three to four (one pad) or six (both pads). KiCad can select either pad as the representative. Outer-corner tracks leave the count at three, and `(allow_soldermask_bridges_in_footprints yes)` clears all mask bridges.

---

## 5. Classification before proposing fixes (input to step 15)

No router or scorer fix is applied here. For step 15, the two causes map cleanly to owning layers:

1. **Per-pad local clearance (`BAT1` Pad 1: 4 `clearance` + 2 `hole_clearance`; latent `AUDIO1` NPTH `0.4 mm`) → Export bridge + router obstacle model**:
   - A blanket keepout around `BAT1` Pad 1 would block its own net (`/power/VBAT`) from connecting to it. Step 15 should carry per-pad clearance floors from `.kicad_pcb` (via CLI/DSN extension or native `.kicad_pcb` I/O) into `Board::Pad` / `StaticItem::clearance` (`src/obstacles.cpp:55`) and enforce `max(hole_clearance_um, s.clearance)` for via holes against foreign pads (`src/verify.cpp:116`).
2. **NC-jumper footprint copper and mask graphics (`RP1`, `RP2`, `RP3`: 4 `clearance`, 1 `shorting_items`, 9 `solder_mask_bridge`; latent `D9`, `D51`, `D52`) → Export bridge (`tools/kicad_roundtrip.py:add_graphic_keepouts`)**:
   - Line 678 currently skips any footprint graphic whose bounding box intersects any pad of its own footprint. A naive bounding-box keepout over the full `B.Mask` line or `fp_poly` would block legal pad terminals unless either (a) only the portion outside pad outer terminal regions is blocked, or (b) the exact capsule/polygon geometry (not a coarse AABB) is exported as a keepout so outer pad corners remain reachable, as demonstrated on `D9`/`D51`/`D52` and in `repros/nc_jumper_mask_bridge.kicad_pcb`.

## 6. Unresolved differences

1. **KiCad 10.0.8 representative-item non-determinism on `RP3` (`3` of `20` entries)**: Re-importing the exact same `ulx3s.ses` into `ulx3s.kicad_pcb` on the same Windows machine can flip KiCad's reported track item in `RP3`'s 3 `solder_mask_bridge` entries between `/power/P3V3` segment `(150.0797, 77.8) -> (151.1797, 77.8)` (`1.1000 mm`) and `(149.8797, 76.4) -> (149.8797, 76.7)` (`0.3000 mm`). Matching `solder_mask_bridge` by `(mask_aperture_uuid, copper_item_kind, net)` yielded `0 / 0` for the initial re-import and retained CI artifact. The three further imports in section 1 show other outcomes.
2. **Historical 170 s capped screen lacks saved per-violation DRC JSON**: `bench/sweeps/2026-11-23_krt-boards-first-look/results.json` kept only per-type new violation totals (`5 clearance, 1 hole_clearance, 6 solder_mask_bridge, 0 shorting_items`), so reconciliation against the 170 s screen is at the baseline, copper-volume, and per-type count level rather than per-item UUIDs.
