# Automatic Power Planes PR 1 (`c1a0c8af`) — Open-Source KiCad Board Validation (`pico-ice` & `ESP32-C3-DevKit-Lipo`) (2026-12-15)

Live KiCad `10.0.8` refill, connectivity, via-sharing, stackup-thickness, and DRC validation of HyperRoute's newly merged **Automatic Power Planes PR 1** (`origin/main` `c1a0c8af`, PR `#210`) on two real open-source KiCad boards shown in the Copperhead design review:

1. **`pico-ice` (Rev3)** — 4-layer RP2040 + iCE40UP5K FPGA board (`F.Cu`, `In1.Cu`, `In2.Cu`, `B.Cu`) with explicit `0.5 oz` (`15.2 um`) inner-layer copper stackup, full `GND` plane on `In1.Cu`, and multi-rail split power plane on `In2.Cu`.
2. **`ESP32-C3-DevKit-Lipo` (Rev_D)** — 2-layer ESP32-C3 RISC-V + LiPo charger board (`F.Cu`, `B.Cu`) with dense outer `GND` pours, no `(stackup ...)` block (tests `35.0 um` `default` fallback), and `4` known `starved_thermal` PTH/SMD pad edge cases in the original designer's board.

Raw sanitized telemetry for both upstream baselines, stripped baselines, and all **14 live routed + KiCad `10.0.8` refilled arms** (zero local filesystem paths): [results.json](results.json).

> **Slot state (`in use` — no Step M2 timing claims):** All runs were executed during an 8-worker parallel wave (`--threads 4`, ordinary pages). Wall/router seconds are recorded for informational context only and carry **no** Step M2 speed claim. Each arm records a single run's exact connectivity, vias, filled zones, copper islands, KiCad `10.0.8` DRC violations, expansions, and `.ses` SHA-256 hash; repeated-run and multi-thread determinism are verified separately in unit and CI checks.

---

## Executive Summary

- **Licences verified before download:**
  - `tinyvision-ai-inc/pico-ice` (`00e13360969d01fbb9663e4ea17f723c1a8e8400`): **`MIT`** (`Copyright (c) 2023 tinyVision.ai`) — permissive and directly compatible with `bench/corpus/` with standard attribution.
  - `OLIMEX/ESP32-C3-DevKit-Lipo` (`5d93e79d46cf3b05782d9fe0f95a8a2e1ca6abbe`): Hardware **`CERN-OHL-S-2.0`** (strongly reciprocal; software `GPL-3.0`, docs `CC-BY-SA-3.0`), the same licence family as `bench/corpus/krt/`'s `esp_prog` (`OLIMEX/ESP-PROG`). Excluded from HyperRoute's AGPL-3.0; if ever vendored into a fixture corpus, it requires the CERN-OHL-S-2.0 text and Olimex attribution. No third-party board files were added to the repository in this validation sweep.
- **What PR 1 already gets right on real open-source boards:**
  - **Zero new KiCad `10.0.8` DRC errors on `13/14` live arms** (`6/7` on `pico-ice`, `7/7` on `ESP32-C3-DevKit-Lipo`), including **`0` `clearance`**, **`0` `copper_edge_clearance`**, and **`0` `starved_thermal`** across all `4/4` zone-emitting arms of `ESP32-C3-DevKit-Lipo` (the other `3` arms — `baseline`, `--auto-planes`, and `--auto-planes --plane-share 2500` — emit no zones on 2-layer boards; vs `4` `starved_thermal` errors in Olimex's original board) and `5/6` zone-emitting arms of `pico-ice` (`6/7` including zone-free `baseline`; vs `10` `starved_thermal` errors in tinyVision.ai's original board after KiCad 10 refill).
  - **100% live KiCad zone fill** on every emitted plane zone across both boards (`5/5` or `4/4` on `pico-ice`; `1/1` or `2/2` on `ESP32-C3-DevKit-Lipo`).
  - **Exact stackup copper thickness resolution:** `pico-ice` resolved **`15.2 um` (`stackup`)** (`0.5 oz` inner copper) on `In1.Cu` and `In2.Cu`; `ESP32-C3-DevKit-Lipo` cleanly fell back to **`35.0 um` (`default`)** where `(stackup ...)` is absent.
  - **`--plane-share 2500` delivers real via reductions:** **`-43` vias (`-16.8%`, `256 -> 213`)** on `pico-ice` `--auto-planes`, **`-24` vias (`-10.2%`, `236 -> 212`)** plus **`+12` KiCad routed connections (`266 -> 278`)** on `pico-ice` explicit 4-rail split, and **`-19` vias (`-19.4%`, `98 -> 79`)** on `ESP32-C3-DevKit-Lipo` `GND:B.Cu`.
  - **Safe 2-layer `--auto-planes` skip:** On 2-layer `ESP32-C3-DevKit-Lipo`, `--auto-planes` skips inner-plane generation with clear notes and reproduces the `140/140` (`0` new DRC, `62` vias) baseline bit-identically (`.ses` SHA-256 `4c2c4826bc`).
- **Seven concrete gaps uncovered for Automatic Power Planes PR 2 (`W3`/`W5`):**
  1. **P0 — Outer-layer pour fragmentation causes silent opens (`exit 0` in HyperRoute, `6–10` KiCad `GND` opens)** on `ESP32-C3-DevKit-Lipo` (`B.Cu` splits into `8` islands; `F.Cu`+`B.Cu` splits into `9`+`8` islands with `0` stitching vias).
  2. **P0 — `fill_mask_holes()` re-fills eroded split-plane clearance buffers**, causing `dist_shape_shape` to reject and drop `+1V2` on `pico-ice` (`explicit_4rail_split`).
  3. **P0 — Hard 100% inner `WireKeepout` + single-component Voronoi split cuts 4-layer completion by `-33` to `-45` connections** on `pico-ice` (`311/313` baseline -> `273/313` `--auto-planes`, `278/313` best split arm, `266/313` worst split arm).
  4. **P1 — Starved-thermal PTH pad on pin-header row (`PTH pad 35 [+3V3] of J3`, `1` new DRC)** on `pico-ice` `explicit_designer_split_share_2500`, where adjacent header drill antipads isolate a peninsula (`+3V3@In2.Cu` `outlines=2`).
  5. **P1 — Power-rail auto-classifier misses `VDC` (`8` pads, designer's 3rd largest rail) and `VIO*` (`/VIO_BANK_2`, `6` pads)** on `pico-ice`.
  6. **P1 — `--plane-solid-nets` inadvertently disables `--plane-share`** by forcing all pads of solid nets to `mandatory_leader` in `GridRouter::route_fanout()` (`src/router_search.cpp:3992`), erasing `34` shared vias on `pico-ice`.
  7. **P2 — 2-layer `--auto-planes` outer pours** remain opt-in via `--plane` until P0 island-stitching verification lands.

---

## 1. Upstream Licence, Source Audit & Provenance

| Field | `pico-ice` (Rev3) | `ESP32-C3-DevKit-Lipo` (Rev_D) |
|---|---|---|
| **Repository** | `https://github.com/tinyvision-ai-inc/pico-ice` | `https://github.com/OLIMEX/ESP32-C3-DevKit-Lipo` |
| **Author / Org** | `tinyVision.ai` (`tinyvision-ai-inc`) | `Olimex Ltd.` (`OLIMEX`) |
| **Pinned Commit SHA** | `00e13360969d01fbb9663e4ea17f723c1a8e8400` (`2025-07-04`) | `5d93e79d46cf3b05782d9fe0f95a8a2e1ca6abbe` (`2026-08-26`) |
| **Hardware Licence (SPDX)** | **`MIT`** (`LICENSE`, `Copyright (c) 2023 tinyVision.ai`) | **`CERN-OHL-S-2.0`** (per `README.md`; software `GPL-3.0` in `LICENSE`; docs `CC-BY-SA-3.0`) |
| **PCB File** | `Board/Rev3/pico-ice.kicad_pcb` (`2,337,852` B) | `HARDWARE/ESP32-C3-DevKit-Lipo_Rev_D/ESP32-C3-DevKit-Lipo_Rev_D.kicad_pcb` (`862,423` B) |
| **PCB SHA-256** | `71471afa7c6aea83338bfd1e36d463f3a8efba5c6cce07795d70bea1a53675b8` | `119f879a3b10f798a1772ab4edafe79c7e3406a88e0bfbea981a2c66e268bea2` |
| **Project File** | `Board/Rev3/pico-ice.kicad_pro` (`14,649` B) | `HARDWARE/ESP32-C3-DevKit-Lipo_Rev_D/ESP32-C3-DevKit-Lipo_Rev_D.kicad_pro` (`16,605` B) |
| **Project SHA-256** | `81c42e8aa62c3293eaa01c4ec3ba159b1d25187d2fff7c8affd768d9109e8370` | `de1cc71afdc273abb9550ae4f548233d2312f2d4455ad7573b7d66d3c9499f6a` |
| **KiCad Schema / Generator** | `version 20240108`, `pcbnew 8.0` | `version 20221018`, `pcbnew` (KiCad 7) |
| **Copper Layers** | 4 (`F.Cu`, `In1.Cu`, `In2.Cu`, `B.Cu`) | 2 (`F.Cu`, `B.Cu`) |
| **Stackup Copper Thickness** | Explicit: `F.Cu` `35.0 um`, `In1.Cu` **`15.2 um`**, `In2.Cu` **`15.2 um`**, `B.Cu` `35.0 um` | Absent (`has_stackup = false`; router defaults to `35.0 um`) |
| **Footprints / Nets / Pads** | `101` footprints, `97` named nets, `423` named pads | `61` footprints, `56` named nets, `204` named pads |
| **Project Rules Passed** | `--edge-clearance-um 635.0 --min-clearance-um 127.0 --hole-clearance-um 254.0 --hole-to-hole-um 254.0` | `--edge-clearance-um 254.0 --min-clearance-um 127.0 --hole-clearance-um 254.0 --hole-to-hole-um 304.8` |

### Verbatim Licence Quotes

- **`tinyvision-ai-inc/pico-ice` (`LICENSE`):**
  > `MIT License — Copyright (c) 2023 tinyVision.ai. Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the Software...`
- **`OLIMEX/ESP32-C3-DevKit-Lipo` (`README.md`):**
  > `Hardware is released under CERN Open Hardware Licence Version 2 - Strongly Reciprocal https://spdx.org/licenses/CERN-OHL-S-2.0.html` / `Software is released under GPL3 License` / `Documentation is released under CC BY-SA 3.0`

---

## 2. Build & Test Environment

- **Commit tested:** `c1a0c8afbdbac679595625f5c774eb8e66acd3cc` (`origin/main`, PR `#210`)
- **Compiler & build:** `AMD clang version 24.0.0git (ROCm/llvm-project 522f87a2aede45bb5060a6a1972ac45945c07138)` via `clang-cl` + `lld-link` + Ninja (`-DCMAKE_BUILD_TYPE=Release -DKR_WERROR=ON -DKR_BUILD_TESTS=OFF`, `/clang:-ffp-contract=off`, `--parallel 3`, built outside the clone).
- **Binary:** `hyperroute 0.1.0`, `3,824,128` B (`sha256: 98b7783a194e9ae2db1c1c1666e28cdea4c241aae0b41ac2fa68ffb082c7dd64`).
- **KiCad:** `kicad-cli 10.0.8` + KiCad 10.0 `pcbnew` Python API.
- **Host & slot state:** Windows 11 Pro, AMD Ryzen 9 9950X3D2 (16C/32T), 128 GB RAM; **`in use`** (8-worker parallel wave; `--threads 4`, ordinary pages).
- **Workflow per arm:** Strip tracks/vias/zones via `tools/kicad_roundtrip.py prepare` -> route with `hyperroute --pcb-in ... --pcb-out ... --report ...` + project rules -> strip temporary `kr_tmp_keepout` zones -> run `kicad-cli pcb drc --severity-all --format json` (unconnected **before** refill) -> run `kicad-cli pcb drc --refill-zones --save-board --severity-all --format json` (unconnected **after** refill + DRC) -> inspect filled zone outlines/areas and tracks/vias in `pcbnew`. Companion `.kicad_pro` was copied beside every `.kicad_pcb` so KiCad DRC used each board's real design rules.

*Note on router vs. KiCad connection counts:* On `pico-ice`, DSN lists `326` baseline connections while KiCad counts `313` stripped ratsnest connections; on `ESP32-C3-DevKit-Lipo`, DSN lists `148` while KiCad counts `140`. The difference (`13` and `8`) comes from physically overlapping/touching same-net pads within footprints (e.g., thermal ground pads and multi-pin shield shells) that KiCad already treats as shorted before routing.

---

## 3. Live Results — `pico-ice` Rev3 (4-Layer, `0.5 oz` Inner Planes)

### 3A. Original Designer & Stripped Board Baselines

- **Original designer board (`Board/Rev3/pico-ice.kicad_pcb`):** `1,689` tracks, `189` vias, `9` copper zones (`In1.Cu`: `GND`; `In2.Cu`: `+3V3` prio 0, `VDC` prio 1, `VBUS` prio 2; `F.Cu`: `GND`/`+3V3`/`VBUS`/`VDC`; `B.Cu`: `GND`).
  - KiCad `10.0.8` DRC (as-shipped): `10` errors (`footprint_type_mismatch`: `2`, **`starved_thermal`: `8`**), `109` warnings, `0` unconnected.
  - KiCad `10.0.8` DRC (`--refill-zones`): `12` errors (`footprint_type_mismatch`: `2`, **`starved_thermal`: `10`** — including `PTH pad 35 [+3V3] of J3` on `In2.Cu`), `109` warnings, `0` unconnected.
- **Stripped board baseline:** `2` intrinsic errors (`footprint_type_mismatch`: `2`), `313` unconnected items.
- **Power-like nets by pad count:** `GND` (`95`), `+3V3` (`46`), `VBUS` (`9`), `VDC` (`8`), `/VIO_BANK_2` (`6`), `+1V1` (`6`), `/+3V3_STDBY` (`5`), `/PWR_EN` (`4`, signal suffix `_EN`), `/VCC_PLL` (`4`), `+1V2` (`4`).

### 3B. Seven-Arm Comparison on `pico-ice`

| Arm | Extra CLI Flags | Router Conns | KiCad Unconn (`pre -> post` refill) | KiCad Routed | Total Vias (Δ vs auto / base) | Filled Zones | Expansions | New KiCad DRC Errors | Router s (`in use`) | `.ses` SHA-256 |
|---|---|---:|---:|---:|---:|---:|---:|---|---:|---|
| `baseline` | *(none)* | `324/326` | `2 -> 2` | **`311/313`** (`99.4%`) | `189` (base) | `0/0` | `58,536,372` | **`0`** | `20.21` | `0db962e89b` |
| `auto_planes` | `--auto-planes` | `263/303` | `136 -> 40` | `273/313` (`87.2%`) | `256` (`+67` vs base) | `5/5` | `139,289,873` | **`0`** | `77.72` | `1588d0f2b4` |
| `auto_planes_share_2500` | `--auto-planes --plane-share 2500` | `260/303` | `126 -> 43` | `270/313` (`86.3%`) | `213` (**`-43` / `-16.8%`** vs auto) | `5/5` | `134,947,920` | **`0`** | `68.38` | `3fc4685168` |
| `explicit_4rail_split` | `--plane GND:In1.Cu,+3V3:In2.Cu,+1V2:In2.Cu,+1V1:In2.Cu,VBUS:In2.Cu` | `253/302` | `142 -> 47` | `266/313` (`85.0%`) | `236` (`+47` vs base) | `4/4` (`+1V2` skipped!) | `113,897,104` | **`0`** | `40.94` | `2b79bdcd3c` |
| `explicit_4rail_split_share_2500` | *(same 4-rail split)* `--plane-share 2500` | `267/302` | `110 -> 35` | `278/313` (`88.8%`) | `212` (**`-24` / `-10.2%`** vs unshared) | `4/4` (`+1V2` skipped!) | `125,210,813` | **`0`** | `41.30` | `90b0004be9` |
| `explicit_designer_split_share_2500` | `--plane GND:In1.Cu,+3V3:In2.Cu,VBUS:In2.Cu,VDC:In2.Cu --plane-share 2500` | `257/299` | `127 -> 42` | `271/313` (`86.6%`) | **`188`** (`-1` vs base) | `4/4` | `114,947,141` | **`1` (`starved_thermal`)** | `40.19` | `1e62e10e8d` |
| `auto_planes_share_2500_solid_gnd` | `--auto-planes --plane-share 2500 --plane-solid-nets GND,+3V3` | `257/303` | `135 -> 46` | `267/313` (`85.3%`) | `232` (`+19` vs non-solid share) | `5/5` | `136,782,928` | **`0`** | `69.22` | `921579a5fe` |

### 3C. Per-Zone Accounting & KiCad Fill on `pico-ice`

All inner zones resolved **`15.2 um` (`stackup`)** copper thickness accurately.

| Arm | Zone (`Net @ Layer`) | Topo | Planned Area (`mm²`) | KiCad Filled Area (`mm²`) | KiCad Outlines (Islands) | Pads (`tot / dir / srv / out`) | Via Taps (`shared`) | Pad Conn |
|---|---|---|---:|---:|---:|---|---|---|
| `auto_planes` | `GND @ In1.Cu` | `whole` | `1254.40` | `891.48` | `1` | `95 / 24 / 95 / 0` | `71 (0)` | `thermal` |
| `auto_planes` | `+3V3 @ In2.Cu` | `split` | `728.53` | `484.91` | `1` | `46 / 4 / 46 / 14` | `42 (0)` | `thermal` |
| `auto_planes` | `VBUS @ In2.Cu` | `split` | `54.19` | `45.70` | `1` | `9 / 0 / 9 / 4` | `9 (0)` | `thermal` |
| `auto_planes` | `+1V1 @ In2.Cu` | `split` | `3.87` | `3.20` | `1` | `6 / 0 / 2 / 5` | `2 (0)` | `thermal` |
| `auto_planes` | `/+3V3_STDBY @ In2.Cu` | `split` | `38.45` | `32.47` | `1` | `5 / 0 / 4 / 1` | `4 (0)` | `thermal` |
| `auto_planes_share_2500` | `GND @ In1.Cu` | `whole` | `1254.40` | `900.16` | `1` | `95 / 24 / 95 / 0` | **`48 (23)`** | `thermal` |
| `auto_planes_share_2500` | `+3V3 @ In2.Cu` | `split` | `728.53` | `486.69` | `1` | `46 / 4 / 41 / 14` | **`26 (11)`** | `thermal` |
| `auto_planes_share_2500` | `VBUS @ In2.Cu` | `split` | `54.19` | `47.13` | `1` | `9 / 0 / 9 / 4` | **`6 (3)`** | `thermal` |
| `auto_planes_share_2500` | `+1V1 @ In2.Cu` | `split` | `3.87` | `3.63` | `1` | `6 / 0 / 3 / 5` | **`2 (1)`** | `thermal` |
| `auto_planes_share_2500` | `/+3V3_STDBY @ In2.Cu` | `split` | `38.45` | `34.29` | `1` | `5 / 0 / 4 / 1` | **`3 (1)`** | `thermal` |
| `explicit_designer_split_share_2500` | `GND @ In1.Cu` | `whole` | `1254.40` | `910.75` | `1` | `95 / 24 / 95 / 0` | **`44 (27)`** | `thermal` |
| `explicit_designer_split_share_2500` | `+3V3 @ In2.Cu` | `split` | `897.30` | `622.97` | **`2`** *(island!)* | `46 / 7 / 46 / 0` | **`23 (16)`** | `thermal` |
| `explicit_designer_split_share_2500` | `VDC @ In2.Cu` | `split` | `145.03` | `115.78` | `1` | `8 / 0 / 8 / 1` | **`4 (4)`** | `thermal` |
| `explicit_designer_split_share_2500` | `VBUS @ In2.Cu` | `split` | `54.45` | `48.18` | `1` | `9 / 0 / 5 / 4` | **`3 (2)`** | `thermal` |
| `auto_planes_share_2500_solid_gnd` | `GND @ In1.Cu` | `whole` | `1254.40` | `945.27` | `1` | `95 / 24 / 95 / 0` | **`71 (0)`** *(lost share!)* | `yes` |
| `auto_planes_share_2500_solid_gnd` | `+3V3 @ In2.Cu` | `split` | `728.53` | `501.30` | `1` | `46 / 4 / 46 / 14` | **`42 (0)`** *(lost share!)* | `yes` |

**Exact DRC error on `explicit_designer_split_share_2500`:**
> `starved_thermal`: `Thermal relief connection to zone incomplete (layer In2.Cu; 1 spokes connected to isolated island)` — `Zone 'hyperroute_split_+3V3' [+3V3] on In2.Cu, priority 1` / `PTH pad 35 [+3V3] of J3`.

Notice this is the exact same header PTH pad (`J3` pin 35) that fails KiCad 10 `starved_thermal` in tinyVision.ai's original designer layout when `+3V3` covers the `J3` header row (`outside_pads = 0`, `direct_pads = 7`).

---

## 4. Live Results — `ESP32-C3-DevKit-Lipo` Rev_D (2-Layer Outer Pours)

### 4A. Original Designer & Stripped Board Baselines

- **Original designer board (`ESP32-C3-DevKit-Lipo_Rev_D.kicad_pcb`):** `799` tracks, `88` vias, `2` `GND` pours (`F.Cu` priority `2`, `B.Cu` priority `0`, wide thermal spokes `0.635 mm` / gap `0.508 mm`) plus `154` legacy KiCad teardrop zones (`priority >= 30000`).
  - KiCad `10.0.8` DRC (both as-shipped and `--refill-zones`): `10` errors (`hole_clearance`: `6`, **`starved_thermal`: `4`** — `PTH pad 2 [GND] of EXT2` on `B.Cu`, `Pad 0 [GND] of USB-C1` on `F.Cu`, and `2× PTH pad 0 [GND] of USB-C1` on `F.Cu`), `151` warnings, `0` unconnected.
- **Stripped board baseline:** `6` intrinsic errors (`hole_clearance`: `6`), `140` unconnected items.

### 4B. Seven-Arm Comparison on `ESP32-C3-DevKit-Lipo`

| Arm | Extra CLI Flags | Router Conns (`exit`) | KiCad Unconn (`pre -> post` refill) | KiCad Routed | Total Vias | Filled Zones (KiCad Islands) | Expansions | New KiCad DRC Errors | Router s (`in use`) | `.ses` SHA-256 |
|---|---|---:|---:|---:|---:|---|---:|---|---:|---|
| `baseline` | *(none)* | `148/148` (`0`) | `0 -> 0` | **`140/140`** (`100%`) | `62` | `0/0` | `13,459,166` | **`0`** | `3.98` | `4c2c4826bc` |
| `auto_planes` | `--auto-planes` | `148/148` (`0`) | `0 -> 0` | **`140/140`** (`100%`) | `62` | `0/0` *(skipped 2L)* | `13,459,166` | **`0`** | `3.47` | `4c2c4826bc` |
| `auto_planes_share_2500` | `--auto-planes --plane-share 2500` | `148/148` (`0`) | `0 -> 0` | **`140/140`** (`100%`) | `62` | `0/0` *(skipped 2L)* | `13,459,166` | **`0`** | `3.42` | `4c2c4826bc` |
| `explicit_bcu_gnd` | `--plane GND:B.Cu` | `128/128` (`0`!) | `54 -> 7` | `133/140` (`95.0%`) | `98` | `1/1` (`B.Cu`: **`8` islands**, `500.1 mm²`) | `10,528,793` | **`0`** *(0 starved thermal!)* | `2.77` | `db101e1d97` |
| `explicit_bcu_gnd_share_2500` | `--plane GND:B.Cu --plane-share 2500` | `128/128` (`0`!) | `42 -> 7` | `133/140` (`95.0%`) | `79` (**`-19` / `-19.4%`**) | `1/1` (`B.Cu`: **`8` islands**, `480.8 mm²`) | `10,361,345` | **`0`** | `2.75` | `f00716f67f` |
| `explicit_both_gnd_share_2500` | `--plane GND:F.Cu,GND:B.Cu --plane-share 2500` | `85/85` (`0`!) | `57 -> 10` | `130/140` (`92.9%`) | `61` (`taps=0`!) | `2/2` (`F.Cu`: **`9` isl**, `B.Cu`: **`8` isl**) | `10,045,358` | **`0`** | `2.51` | `7cbdc4e9df` |
| `explicit_both_gnd_share_2500_solid_gnd` | `--plane GND:F.Cu,GND:B.Cu --plane-share 2500 --plane-solid-nets GND` | `85/85` (`0`!) | `57 -> 6` | `134/140` (`95.7%`) | `50` (`taps=0`!) | `2/2` (`F.Cu`: **`7` isl**, `B.Cu`: **`5` isl**) | `11,920,885` | **`0`** | `2.87` | `c037f96341` |

### Key Findings on `ESP32-C3-DevKit-Lipo`

1. **Zero `starved_thermal` errors across all `4` zone-emitting arms (vs. `4` in Olimex's original board):** Across the three explicit thermal-relief outer-layer plane arms (`explicit_bcu_gnd`, `explicit_bcu_gnd_share_2500`, `explicit_both_gnd_share_2500`), PR 1's narrower thermal relief (`150 um` gap / `150 um` bridge vs. Olimex's `508 um` / `635 um`) plus cardinal thermal-spoke reservation in `GridRouter::apply_power_planes()` (`src/router_grid.cpp:276-328`) avoided every `starved_thermal` DRC error on `EXT2` and `USB-C1`; the fourth zone-emitting arm (`explicit_both_gnd_share_2500_solid_gnd`) uses solid pad connections (`--plane-solid-nets GND`), while the remaining three arms (`baseline`, `--auto-planes`, and `--auto-planes --plane-share 2500`) emit no zones on 2-layer boards.
2. **Silent multi-island `GND` opens (`exit 0`, `6–10` KiCad opens):** On every explicit outer-layer `--plane` arm, HyperRoute exited `0` claiming `100%` routed (`128/128` or `85/85`), yet KiCad `10.0.8` reported **`6` to `10` unconnected `GND` items** (`Zone 'hyperroute_whole_GND'` to `Zone 'hyperroute_whole_GND'` across disconnected copper islands, plus isolated pads such as `PTH pad 2 [GND] of EXT2`, `Pad 49/51 [GND] of U3`, `Pad 2 [GND] of C6`, `Pad 2 [GND] of UEXT1`).
3. **Zero stitching vias on dual-layer `GND:F.Cu,GND:B.Cu`:** Because all `64` `GND` pads touched either `F.Cu` (`51` direct) or `B.Cu` (`21` direct), PR 1 emitted **`0` plane vias (`taps=0`)**, leaving `F.Cu`'s `9` islands and `B.Cu`'s `8` islands completely unstitched. Switching to `--plane-solid-nets GND` merged several narrow necks (`9+8 -> 7+5` islands, `10 -> 6` opens) but `6` disconnected island pairs still remained.

---

## 5. Actionable Engineering Specification for Automatic Power Planes PR 2 (`W3`/`W5`)

Each item below is directly grounded in the live `pico-ice` and `ESP32-C3-DevKit-Lipo` measurements above and points to the exact PR 1 code path to modify.

### P0-1. Post-Route Pour-Island Connectivity Verification & Automatic Stitching Vias (`ESP32-C3-DevKit-Lipo`)
- **Evidence:** `explicit_bcu_gnd` (`8` islands, `7` silent `GND` opens), `explicit_both_gnd_share_2500` (`9`+`8` islands, `0` via taps, `10` silent `GND` opens), `explicit_both_gnd_share_2500_solid_gnd` (`7`+`5` islands, `6` silent `GND` opens) — all exited `0` in HyperRoute.
- **Root cause:** `GridRouter::apply_power_planes()` (`src/router_grid.cpp:242-271`) registers outer-layer zones in `work_.planes` without a `WireKeepout` (necessary so signals can route on 2-layer boards), and routing treats the entire zone outline as a single equipotential without verifying whether routed foreign tracks/vias cut the pour into disconnected copper islands. When both `F.Cu` and `B.Cu` hold `GND`, no pad requires a fanout via, so zero cross-layer stitching vias are placed.
- **PR 2 design:**
  1. After negotiation + cleanup, rasterize each planned zone on its layer subtracting routed foreign tracks, vias, and pads inflated by `zone.clearance_um + 0.5 * zone.min_thickness_um`, and run 4-connected component labeling (`flood_fill`) over the surviving pour cells (and union across layers via same-net vias and PTH pads).
  2. For every disconnected copper component containing at least one pad or via, insert a legal stitching via (where another plane layer of the same net exists) or route a short bridging track on the alternate layer between the two closest legal points of disconnected components.
  3. If any component remains isolated, mark its pads unrouted in `RouteResult` (never exit `0` with silent KiCad opens!) and report `plane_islands_disconnected` in `--report`.
- **Acceptance criteria:** `ESP32-C3-DevKit-Lipo` with `--plane GND:B.Cu` and `--plane GND:F.Cu,GND:B.Cu --plane-share 2500` achieves **`140/140` (`0` KiCad unconnected)** and **`0` new DRC** after live KiCad `10.0.8` refill.

### P0-2. Fix `fill_mask_holes()` Eroded-Buffer Re-Fill Bug Dropping Split Rails (`pico-ice` `+1V2`)
- **Evidence:** On `pico-ice` `explicit_4rail_split` and `explicit_4rail_split_share_2500`, PR 1 emitted `power planes: skipped overlapping split candidate for net '+1V2' on In2.Cu`, silently dropping the 4th rail (`4/5` zones emitted).
- **Root cause:** In `build_split_plane_outlines()` (`src/power_planes.cpp:621-635`), `forbid[i] = 1` is set only when `orig_owner[i] != r`. Cells where `orig_owner[i] == r` and `kept_owner[i] == -1` (the clearance erosion buffer!) are **not** forbidden; when enclosed, `fill_mask_holes()` re-fills them right up to the Voronoi boundary, causing `dist_shape_shape(cand, prev) < max_clr + clearance_margin_um` in `plan_power_planes()` (`src/power_planes.cpp:1015`) to reject the polygon — and lines `1020-1025` skip the rail without even attempting the `build_local_pour_outline()` fallback used at line `998`.
- **PR 2 design:**
  1. Set `forbid[i] = 1` whenever `kept_owner[i] != static_cast<int16_t>(r)` (strictly forbidding all eroded clearance-buffer cells from being re-filled).
  2. When a split candidate still fails exact `dist_shape_shape` clearance against `placed_shapes`, fall back to `build_local_pour_outline(..., placed_shapes, split_gap_um)` (matching line `998`) before giving up on the rail.
- **Acceptance criteria:** `pico-ice` with `--plane GND:In1.Cu,+3V3:In2.Cu,+1V2:In2.Cu,+1V1:In2.Cu,VBUS:In2.Cu` emits all **`5/5` clearance-clean filled zones** in KiCad `10.0.8` with `0` skipped rails and `0` new DRC.

### P0-3. Recover 4-Layer Completion Under `--auto-planes` (`pico-ice`: `311/313` -> `273/313`)
- **Evidence:** Baseline 4-layer routing reaches `311/313` (`99.4%`, `189` vias), whereas `--auto-planes` drops to `273/313` (`87.2%`, `40` opens — mostly iCE40 `/ICE_*` signals plus `+1V1` `4` opens) and `explicit_4rail_split_share_2500` reaches `278/313` (`35` opens).
- **Root cause:** Two compounding effects:
  1. `GridRouter::apply_power_planes()` (`src/router_grid.cpp:264-271`) imposes a hard `Keepout::Kind::Wire` across `100%` of both `In1.Cu` and `In2.Cu`, halving signal routing layers from `4` to `2` right under two fine-pitch QFNs (RP2040 + iCE40UP5K).
  2. `build_split_plane_outlines()` (`src/power_planes.cpp:633`, `keep_best_component()`) keeps only a single Voronoi region per split rail, leaving high `outside_pads` fractions (`+3V3`: `14–15/46` outside, `VBUS`: `4/9` outside, `+1V1`: `5/6` outside a `3.6 mm²` sliver), which then compete for scarce `F.Cu`/`B.Cu` routing channels.
- **PR 2 design:**
  1. **Split-rail usefulness floor:** Do not allocate a split plane polygon to a rail unless its polygon covers `>= 50%` of the rail's pads (or `>= 3` pads inside, and `>= 10 mm²`); leave scattered small rails like `+1V1` (`1/6` pads inside, `3.6 mm²`) to normal wide-trace routing so `+3V3` and `VDC` cover `100%` of their pads cleanly.
  2. **Soft slot penalty on split-power `In2.Cu` (or short escape-only allowance):** Keep the primary `GND` reference plane (`In1.Cu`) strictly track-free (`WireKeepout`), while allowing bounded high-cost signal escape/crossover segments on the split-power layer (`In2.Cu`) during endgame/repair (re-verifying zone connectivity via P0-1 so no split zone is severed).
  3. **Multi-zone / Steiner-bridged split regions:** Where a rail has two compact clusters separated by another rail, allow either a narrow corridor or track-bridged dual local pours instead of discarding the smaller cluster.
- **Acceptance criteria:** `pico-ice --auto-planes --plane-share 2500` recovers completion from `270/313` (`86.3%`) to `>= 305/313` (`>= 97.4%`) with `0` new KiCad `10.0.8` DRC errors and `<= 210` vias.

### P1-4. Pre-Flight Starved-Thermal Detection & Pin-Header PTH Pad Handling (`pico-ice` `J3` Pad 35)
- **Evidence:** On `pico-ice` `explicit_designer_split_share_2500`, KiCad `10.0.8` flagged `1` new `starved_thermal` error on `PTH pad 35 [+3V3] of J3` (`In2.Cu`, `1 spokes connected to isolated island`, `+3V3@In2.Cu` `outlines=2`) — reproducing the exact `starved_thermal` failure mode in the original designer's board.
- **Root cause:** `GridRouter::apply_power_planes()` (`src/router_grid.cpp:276-328`) only reserves spokes against *future* routed tracks/vias and skips spoke directions blocked by existing foreign pads (`hits_foreign_pad`). On a `0.1"` pin-header row, adjacent foreign PTH drills/antipads already block 3 of 4 cardinal spokes and pinch off the remaining spoke into an isolated peninsula (`island_removal_mode 0` leaves the tiny copper island attached to the pad).
- **PR 2 design:**
  1. Run a pre-flight thermal-spoke accessibility check for every direct PTH/SMD pad inside each planned zone (evaluating all 4 cardinal spokes against foreign pad copper/drill antipads + zone clearance + outline boundary, and verifying spoke tips reach the main connected zone body in P0-1).
  2. For any pad with `< 2` valid spokes reaching the main zone body, automatically either: (a) emit a pad-level `(zone_connect 2)` solid-connection override (for inner-layer PTH pads where wave-solder heat sinking is minor compared to an open/starved thermal), or (b) route a short copper bridge track on the zone layer (or adjacent layer via a tap) connecting the pad to the main zone body so KiCad sees a solid `>= 2`-path connection and zero isolated-island `starved_thermal` errors.
- **Acceptance criteria:** `pico-ice` `explicit_designer_split_share_2500` drops from `1` `starved_thermal` to **`0` new KiCad `10.0.8` DRC errors**.

### P1-5. Expand Power-Rail Classifier Token Set (`VDC`, `VIO*`, etc.) (`pico-ice`)
- **Evidence:** `pico-ice`'s real `In2.Cu` split rails include `VDC` (`8` pads, designer's 3rd largest rail) and `/VIO_BANK_2` (`6` pads). PR 1's `is_named_power_token()` (`src/power_planes.cpp:107-112`) omits `VDC` and `VIO`, so `--auto-planes` missed both and selected `/+3V3_STDBY` (`5` pads) instead. (Encouragingly, `has_signal_suffix()` correctly rejected `/PWR_EN`.)
- **PR 2 design:** Add `VDC`, `VIO`, `VDDQ`, `VAUX`, `VANA`, `VDIG`, `VUSB`, `VCHG`, `VEXT`, `VMCU`, `VFPGA`, `VINT`, `VMAIN` to `is_named_power_token()`, with unit tests covering `VDC`, `/VIO_BANK_2`, and negative signal-suffix guards (`VDC_SENSE`, `VIO_EN`).

### P1-6. Decouple `--plane-solid-nets` from `--plane-share` Mandatory-Leader Promotion (`pico-ice`)
- **Evidence:** Adding `--plane-solid-nets GND,+3V3` to `pico-ice --auto-planes --plane-share 2500` erased **`34` shared vias** (`GND` taps `48 -> 71`, `+3V3` taps `26 -> 42`; total vias `213 -> 232`).
- **Root cause:** `GridRouter::route_fanout()` (`src/router_search.cpp:3992`) sets `const bool mandatory = is_solid_net || (area_um2 >= 2.0e6) || outside;`, coupling KiCad's zone `connect_pads yes` mode with forcing every small SMD pad of that net to drop a dedicated via.
- **PR 2 design:** Remove `is_solid_net` from `mandatory_leader` (keep `area_um2 >= 2.0e6 || outside` for genuinely large high-current/thermal pads and outside-zone pads); if users want dedicated vias for specific nets, expose an orthogonal `--plane-dedicated-nets` option.

### P2-7. Enable Safe 2-Layer `--auto-planes` Outer `GND` Pours (Post P0-1)
- **Evidence:** On 2-layer `ESP32-C3-DevKit-Lipo`, `--auto-planes` currently skips plane planning in `plan_power_planes()` (`src/power_planes.cpp:829-833`), while explicit `--plane GND:B.Cu --plane-share 2500` reduces expansions (`13.46M -> 10.36M`) and `explicit_both_gnd_share_2500_solid_gnd` reduces vias (`62 -> 50`) — blocked only by P0-1's island-stitching gap.
- **PR 2 design:** Once P0-1 guarantees `0` disconnected pour islands in KiCad `10.0.8`, add an opt-in or automatic 2-layer `GND` outer-pour mode (`B.Cu` primary + `F.Cu` stitched secondary) gated on P0-1 connectivity verification.
