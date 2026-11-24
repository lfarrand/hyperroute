# Independent Native DRC Reconciliation: `esp_prog` and `ulx3s` (`#103 + #100` `815c83b` Windows PC Qualification)

**Scope.** Offline adjudication of esp_prog and ulx3s on combined source `815c83b852a21fbbaa755bfc38fd2cd0f7c1cbfb` against the protected Windows control `95574227d20cfbbda0810b9f8bbf12538c22bdce`, using the aperture identities recorded at `5bd6e0a`.

**Reproducible offline artifacts (this directory):**
- Script: `reconcile_esp_ulx3s.py` (pure Python S-expression PCB parser + exact 2D geometry + signed DRC comparator + 9 counterexample self-tests; no `pcbnew` or `kicad-cli`).
- Machine-readable output: `reconciliation_data.json`.

---

## 1. Provenance and Protected-Gate Integrity

Verified offline directly from raw files and git objects (`reconcile_esp_ulx3s.py`):

- **Protected `9557422` control gate preserved:** all **89/89** files in the protected Windows control match `control-before.json` and `control-after.json` SHA-256 digests (`0` mismatches).
- **Filed archive integrity:** `145908d:bench/sweeps/2026-11-23_glasgow-fid8/pc-qualification-815c83b.zip` matches receipt SHA-256 `7a4b3149f912d816621f5ba3e41a3a5e8a818fe3e8d15988d3ad9484c0634d1c`, contains 50 members and passes all 49 internal `SHA256SUMS` entries (`0` mismatches), and matches all local `pc-capture` and `krt/*.ses` copies byte for byte (`0` mismatches).
- **DSN isolation (`#103` has zero effect on either board):**
  - `esp_prog`: `0` `(window ...)` records in control or candidate; stripping the `15` `#100` `HR_PAD_V1_*` constants from candidate DSN reproduces control DSN body byte for byte.
  - `ulx3s`: `0` `(window ...)` records in control or candidate; stripping the `4` `#100` `HR_PAD_V1_*` constants from candidate DSN reproduces control DSN body byte for byte.
- **Cross-platform SES identity with hosted run `45246251063` (standalone `#100` arm):**
  - `esp_prog` candidate SES `bc2b0a77f2ec9b6a81f7daf56b4f57fca703324ace06ce3572476d90d71257d2` == hosted `#100` arm; control SES `a5fae0c20300...` == hosted `main`.
  - `ulx3s` candidate SES `cb3ffb102a256ad2f743512d61b4865b673aa65dd15717c8174357f8086cc801` == hosted `#100` arm; control SES `712fbc3dc452...` == hosted `main`.

---

## 2. Existing Adjudications and Why They Held

Three existing checks flagged `esp_prog` and/or `ulx3s`:

1. **`audit-pc.py` (`incremental_check.new_violations_by_place`)** held both boards (`esp_prog`: 2 unmatched, `ulx3s`: 2 unmatched) because `new_violations_by_place()` requires identical `v["type"]` (`bt == t`). Any KiCad 10.0.8 zero-clearance label flip (`shorting_items` ↔ `clearance (actual 0.0000 mm)`) on the exact same physical pair is emitted as unmatched.
2. **`reimport-review.py` & `compare.py` (`native_contacts.classify`) on `esp_prog`** held `original` (`matching_controls: []`) because `native_contacts.py:152` gates its `shorting_items → clearance (actual 0.0000 mm)` replacement rule behind whole-board `same_routed_copper == True`. Because `#100` intentionally rerouted 3 nets to clear `Fid1`, whole-board copper changed (`same_routed_copper = False`), disabling label-flip consumption even on the unchanged `U2` overlaps.
3. **`reimport-review.py` (`native_contacts.classify`) on `ulx3s`** accepted `original` (`matching_controls: ["reimport-2"]`) but held `reimport-1` (300 total) and `reimport-2` (297 total) (`matching_controls: []`) for two structural reasons:
   - **Whole-board `same_routed_copper == False`** (only 6 of 1,614 copper items changed, all around `BAT1`), which disabled `classify()`'s same-aperture mask-track tolerance on `RP2` and `RP3` in `reimport-2` — even though `reimport-2`'s `aperture_net` excess against `ctrl_windows` is already **empty (`{}`)**!
   - **Monolithic single-control matching across independent KiCad non-deterministic sites (`native_contacts.py:145`):** `reimport-1` combined `(RP1=clr0, RP3=short)` (from `ctrl_reimport-2`), `RP2_mask` segment `(110.0797,77.7)->(110.0797,79.0)` (from `ctrl_reimport-3`), and `RP3_mask` `+3V3` side (from `ctrl_reimport-1`/`ctrl_reimport-3`). Every single site matched a Windows control profile byte for byte, but no single control import happened to draw that Cartesian product.

---

## 3. Board 1: `esp_prog`

### Summary metrics
- **Connectivity:** KiCad `46/46` (`0` delta), Router `52/52` (`0` delta), Expansions `1,011,145 → 1,124,719` (`+113,574`).
- **Native DRC:** Stripped `1 → 1` (identical pre-existing `clearance 0.0000 mm` between `U2 Pad 2` `6e34de5f` and `U2 fp_poly` `977551d5`; `0` gone). Routed `7 → 5`. New vs stripped: `6` (`4 clearance, 2 shorting_items`) → `4` (`4 clearance, 0 shorting_items`).
- **Global copper diff:** `149 → 146` items (`34` removed, `31` added) across **3 nets only**: `Net-(R4-Pad2)`, `/+3.3V`, `/DCOM`.
  - **`Net-(C1-Pad1)` is 100% unchanged across the entire board.**
  - Within 2 mm of `U2 fp_poly` (`977551d5`): `5` `Net-(R4-Pad2)` items removed, `3` `/+3.3V` items added; the closest added `F.Cu` item is at **`1.3566 mm`** (`1,356,552 nm`, nearly 7× the `0.200 mm` rule).
  - Exact `< 0.200 mm` contacts with `U2 fp_poly` (`977551d5`, `F.Cu`) and `U2 F.Mask` (`ea372e2b`) are **100% identical** between control and candidate (exact same 4 `Net-(C1-Pad1)` items, each measured at `0.0000 mm` physical overlap).
  - All 15 positive-floor pads satisfy their floors: target `Ref* Fid1` (`a66154ca`, `1.016 mm` floor) minimum foreign gap rose from `0.3000 mm` to **`1.1678 mm`** (`Track [/U0TXD]`); second `Fid1` (`2d155a1a`, `1.016 mm`) stayed at `1.8207 mm`; all 13 `50.8 µm` pads stayed `≥ 0.2959 mm`.

### Signed Before/After Witness Reconciliation (`esp_prog`)

| # | Fixed item (UUID) | Routed item (exact geometry, net, layer) | Actual gap | Control `9557422` (signed) | Candidate `815c83b` (signed) | Classification |
|---:|---|---|---:|---|---|---|
| 1 | `Ref* Fid1` (`a66154ca`, `1.016 mm`) | `Track [Net-(R4-Pad2)] F.Cu 0.2mm (140.3,95.7)->(140.3,97.9)` | `0.3000 mm` → removed | `+1 clearance (pad 1.0160)` | `0` | **Disappeared (fixed by `#100`)** |
| 2 | `Ref* Fid1` (`a66154ca`, `1.016 mm`) | `Track [Net-(R4-Pad2)] F.Cu 0.2mm (139.1,94.5)->(140.3,95.7)` | `0.3220 mm` → removed | `+1 clearance (pad 1.0160)` | `0` | **Disappeared (fixed by `#100`)** |
| 3 | `U2 fp_poly` (`977551d5`, `F.Cu`) | `Track [Net-(C1-Pad1)] F.Cu 0.2mm (135.0,97.6)->(138.0,97.6)` | `0.0000 mm` (same) | `+1 clearance (0.0000)` | `+1 clearance (0.0000)` | **Same physical overlap (exact match)** |
| 4 | `U2 fp_poly` (`977551d5`, `F.Cu`) | `Via [Net-(C1-Pad1)] 0.6/0.3mm @(133.4,97.0)` (Case 1b) | `0.0000 mm` (same) | `+1 clearance (0.0000)` | `+1 clearance (0.0000)` | **Same physical overlap (exact match)** |
| 5 | `U2 fp_poly` (`977551d5`, `F.Cu`) | `Track [Net-(C1-Pad1)] F.Cu 0.2mm (134.8,97.8)->(135.0,97.6)` | `0.0000 mm` (same) | `+1 shorting_items` | `+1 clearance (0.0000)` | **Same physical overlap, KiCad label flip (unstable label)** |
| 6 | `U2 fp_poly` (`977551d5`, `F.Cu`) | `Via [Net-(C1-Pad1)] 0.6/0.3mm @(134.8,97.8)` | `0.0000 mm` (same) | `+1 shorting_items` | `+1 clearance (0.0000)` | **Same physical overlap, KiCad label flip (unstable label)** |
| — | `U2 fp_poly` (`977551d5`) vs `U2 Pad 2` (`6e34de5f`) | Pre-existing stripped violation | `0.0000 mm` | `0` net (`1 → 1`) | `0` net (`1 → 1`) | **Unchanged baseline (0 gone)** |

- **Genuinely new / ambiguous witnesses:** **0**.
- **Independent confirmation of KiCad 10.0.8 label instability on these exact 4 pairs (`45246251063` + Windows):** across 3 imports of the byte-identical control SES `a5fae0c2` (`windows`, `hosted main`, `hosted alias`), KiCad 10.0.8 independently labelled *every one* of the 4 `U2` overlaps as `shorting_items` in at least one import and `clearance (0.0000 mm)` in at least one import; on candidate SES `bc2b0a77`, Windows reported `0 short / 4 clr0` while hosted Linux (`candidate`, `integrated`) reported `1 short (Via 134.8,97.8) / 3 clr0`.

### Actionable Verdict (`esp_prog`)
- **Verdict:** **CLEAR the `esp_prog` native DRC hold for combined `#103 + #100` (`815c83b`).** Both `Fid1` violations disappeared cleanly; all 4 residual violations are exact unchanged `0.0000 mm` overlaps on `U2` (`977551d5`) with `Net-(C1-Pad1)` unchanged across the board and 1-to-1 multiplicity conserved (`reconcile_site_zero_contact` passed). Pre-existing `U2` `fp_poly` avoidance belongs to `#104` / Step 15 graphic keepouts, not `#103`/`#100`.
- **Smallest missing observation (only if a strict policy requires Windows-only repeated-import proof of the label flip):** `esp_prog` has only 1 Windows import of control SES `a5fae0c2` and 1 Windows import of candidate SES `bc2b0a77`. If cross-OS (`Windows` vs `Linux` KiCad 10.0.8) evidence plus exact `0.0000 mm` geometric overlap is deemed insufficient for policy signoff, run **one offline KiCad 10.0.8 SES re-import + DRC on Windows** on the already-saved `esp_prog.ses` (without rerouting or touching protected control files).

---

## 4. Board 2: `ulx3s`

### Summary metrics
- **Connectivity:** KiCad `609/827` (`0` delta across all 3 candidate imports), Router `645/867` (`0` delta), Expansions `517,951,907 → 517,405,036` (`-546,871`).
- **Native DRC:** Stripped `283 → 283` (identical physical signatures; all 3 candidate imports share identical `1,614`-item copper multiset `4b7f6a55...`).
  - Control (`9557422` + `#96` reimports 1–3, SES `712fbc3d`): routed totals `303, 306, 303, 306` (`+20/-0`, `+24/-1`, `+20/-0`, `+24/-1`).
  - Candidate (`815c83b` `original`, `reimport-1`, `reimport-2`, SES `cb3ffb10`): routed totals `297, 300, 297` (`+14/-0`, `+18/-1`, `+14/-0`).
- **Global copper diff:** Out of **1,614** routed copper items, **only 6 items changed** (`6` removed, `6` added), exclusively on nets **`GND`** and **`/usb/ANT_433MHz`**, all within bounding box `x ∈ [157.9797, 174.7797]`, `y ∈ [94.7, 111.5]` mm around `BAT1`:
  - `Via [GND]` shifted `0.5000 mm` west `(169.9797, 104.6) → (169.4797, 104.6)` (with its two connected `B.Cu`/`F.Cu` segments adjusted); `BAT1 Pad 1` gaps rose from `0.3553 → 0.8553 mm` (copper) and `0.5053 → 1.0053 mm` (hole); `B.Cu` track gap rose `0.5553 → 1.0553 mm`.
  - `Via [/usb/ANT_433MHz]` shifted `(0.5, 0.5) mm` `(171.5797, 108.3) → (172.0797, 108.8)` (with its `B.Cu`/`In2.Cu` segments adjusted); `BAT1 Pad 1` gaps rose from `0.3800 → 0.8800 mm` (copper) and `0.5300 → 1.0300 mm` (hole); `B.Cu` track gap rose `0.5800 → 1.0800 mm`.
  - All other positive-floor pads unchanged and above floor: second `BAT1 Pad 1` (`a2d75067`, `0.700 mm`) at `2.0039 mm`; `AUDIO1` NPTH holes (`0.400 mm`) at `0.4725 mm` (`1c25b3b7`) and `1.0707 mm` (`f733ab8a`).
- **Exact local copper invariance at every jumper site (`RP1`, `RP2`, `RP3`, `D9`, `D51`, `D52`):**
  - Distance from **any** of the 6 changed copper items to `RP1`: **`≥ 4.999 mm`** (`24/24` `B.Cu` items within 5 mm of `RP1_poly` and `27/27` within 5 mm of `RP1_mask` identical).
  - To `RP2`: **`≥ 49.081 mm`** (`35/35` and `39/39` identical).
  - To `RP3`: **`≥ 16.635 mm`** (`49/49` and `56/56` identical).
  - To latent jumpers `D9`/`D51`/`D52`: **`≥ 20.100 / 24.951 / 24.900 mm`** (all identical).
  - Neither changed net (`GND`, `/usb/ANT_433MHz`) appears on `RP1`, `RP2`, or `RP3` (`+1V1`, `/power/P1V1`, `+2V5`, `/power/P2V5`, `+3V3`, `/power/P3V3`).

### Signed Site-by-Site Witness Reconciliation (`ulx3s`)

| Site (fixed UUID) | Control states across 4 Windows imports (`w, r1, r2, r3`) | Candidate `original` (297) | Candidate `reimport-1` (300) | Candidate `reimport-2` (297) | Disposition |
|---|---|---|---|---|---|
| **`BAT1_pad1`** (`21cf6b4c`, `0.700 mm`) | `+4 clearance, +2 hole_clearance` (`w, r1, r2, r3`) | `0` | `0` | `0` | **All 6 disappeared (fixed by `#100`)** |
| **`RP1_copper`** (`8cfecd9d`, `B.Cu`) | `/power/P1V1` clr `0.1780mm` (`+1`, all 4); `+1V1` `0.0000mm` overlap: `short` (`w,r1,r3`) vs `clr 0.0000` (`r2`) | Exact match to `ctrl_reimport-2` (`+1 clr 0.1780`, `+1 clr 0.0000`) | Exact match to `ctrl_reimport-2` (`+1 clr 0.1780`, `+1 clr 0.0000`) | Exact match to `ctrl_w/r1/r3` (`+1 clr 0.1780`, `+1 short`) | **Same physical contacts (1 stable + 1 unstable `0.0000mm` label)** |
| **`RP1_mask`** (`ca44994d`, `B.Mask`) | `+1 Pad 1 [/power/P1V1], +2 Track [/power/P1V1]` (all 4) | Exact match to all 4 controls | Exact match to all 4 controls | Exact match to all 4 controls | **Same physical mask opening & net set (exact match)** |
| **`RP2_copper`** (`e722cc8a`, `B.Cu`) | `+1 clr 0.0348mm` on `/power/P2V5` (all 4) | Exact match to all 4 controls | Exact match to all 4 controls | Exact match to all 4 controls | **Same physical clearance (exact match)** |
| **`RP2_mask`** (`b852323d`, `B.Mask`) | `+1 Track [/power/P2V5]`: seg `(107.0797,80.0)-(109.1797,80.0)` (`w,r1,r2`) vs `(110.0797,77.7)-(110.0797,79.0)` (`r3`) | Exact physical match to `ctrl_w/r1/r2` | Exact physical match to `ctrl_reimport-3` | Exact physical match to `ctrl_reimport-3` | **Same physical mask opening & net set (unstable track pick; both segs `0.0000mm` in capsule)** |
| **`RP3_copper`** (`6e004b07`, `B.Cu`) | `/power/P3V3` clr `0.0047mm` (`+1`, all 4); `+3V3` `0.0000mm` overlap: `clr 0.0000` (`w,r1,r3`) vs `short` (`r2`) | Exact match to `ctrl_reimport-2` (`+1 clr 0.0047`, `+1 short`) | Exact match to `ctrl_reimport-2` (`+1 clr 0.0047`, `+1 short`) | Exact match to `ctrl_w/r1/r3` (`+1 clr 0.0047`, `+1 clr 0.0000`) | **Same physical contacts (1 stable + 1 unstable `0.0000mm` label)** |
| **`RP3_mask`** (`8e50c73c`, `B.Mask`) | **Side A (`/power/P3V3`, net `+5/-0`):** `Pad 1 +2, Track 1.1mm +3` (`w,r2`); **Side B (`+3V3`, net `+9/-1`):** `Pad 2 +3, Track +3, Via +3, Pad 1 -1` (`r1,r3`) | Exact physical & aperture_net match to `ctrl_w/r2` (`+5/-0`) | Exact physical & aperture_net match to `ctrl_r1/r3` (`+9/-1`, explains `300` vs `297` identically to `306` vs `303`) | Exact `aperture_net` match to `ctrl_w/r2` (`+5/-0`); physical track is `(149.8797,76.4)-(149.8797,76.7)` (`0.3000mm`, `0.0345mm` from capsule, inside `0.050mm` pad-to-mask expansion — documented in `#96` `5bd6e0a` on CI `45143482009` & retained Windows reimport) | **Same physical mask opening & bridged net pair (unstable side & track pick; exact multiplicity conserved)** |
| **`OTHER`** (all remaining 283 baseline & board items) | `0 / 0` | `0 / 0` | `0 / 0` | `0 / 0` | **Zero new, zero gone** |

- **Genuinely new / ambiguous witnesses:** **0**.
- **Hosted `45246251063` corroboration (same SES `cb3ffb10`):** all 3 Linux imports scored `+14/-0` (`original` and `reimport-2`: `9 mask, 4 clr, 1 short`; `reimport-1`: `9 mask, 5 clr, 0 short` — showing both `RP1` and `RP3` can simultaneously flip to `clearance 0.0000 mm` on identical copper).

### Actionable Verdict (`ulx3s`)
- **Verdict:** **CLEAR the `ulx3s` native DRC hold for combined `#103 + #100` (`815c83b`).** All 6 `BAT1 Pad 1` violations disappeared cleanly; every residual witness across all 3 Windows imports (`297`, `300`, `297`) lies on `RP1`/`RP2`/`RP3` where the measured 5 mm copper neighborhoods and all involved nets are 100% identical to `9557422`, and every site's exact signed multiplicity matches a documented Windows control / `#96` KiCad 10.0.8 state. The `297` vs `300` delta in `reimport-1` is the exact `RP3_mask` `+5/-0` vs `+9/-1` net-side flip already seen in `9557422` (`303` vs `306`).
- **Smallest missing observation:** **None** for clearing the combined `#103 + #100` DRC hold on `ulx3s`. (Standalone `#100` qualification against its own base and `#104` graphic keepouts for the 14 pre-existing `RP1`/`RP2`/`RP3` violations remain separate open items.)

---

## 5. Limits and Counterexamples of the Matching Rules

Any site-scoped physical-equivalence rule used to clear DRC holds on changed-copper boards has strict boundaries (`reconcile_esp_ulx3s.py` verifies all 9 cases automatically, `all_passed: true`):

1. **Identical copper does NOT equate contacts across different physical apertures:** two `solder_mask_bridge` reports with the same copper net/kind on different `B.Mask`/`F.Mask` UUIDs (`ca44994d` vs `8e50c73c`) are distinct physical mask bridges and **must be rejected** (`reject_cross_aperture_substitution`).
2. **No cross-pair or multiplicity trading for zero-clearance flips:** a lost `shorting_items` on pair `A` may only consume one `clearance (actual 0.0000 mm)` on that **exact same** `(fixed_uuid, copper_geometry)` pair `A` (`reject_cross_pair_trade`, `reject_multiplicity_increase_on_same_pair`). A disappeared `Fid1`/`BAT1` pad clearance can never pay for an extra `U2`/`RP` contact.
3. **Positive actual clearance cannot substitute for a short:** `clearance (actual 0.0047 mm)` is not a measured `0.0000 mm` overlap and must never match `shorting_items` (`reject_nonzero_clearance_replacing_short`, `reject_unmeasured_zero_overlap`).
4. **Signed multiplicity must be preserved (no stripped-only restoration):** on `RP3_mask`, accepting `+9` `+3V3` entries requires the corresponding `-1` stripped `Pad 1 /power/P3V3` entry (`only_left = 1`); a `+18/-0` profile (restoring stripped `Pad 1` while adding `+9` `+3V3`, as in `#100`'s `restored_rp3_mask` probe) **must be rejected** (`reject_restored_stripped_mask_witness`).
5. **Local copper invariance is mandatory for mask-segment equivalence:** if any routed copper touching or inside a mask aperture (or its footprint's pad-mask openings) changes — e.g. `#98`'s `RP1` diagonal-to-horizontal `+1V1` track change — aperture-level matching **must not** auto-clear the site (`reject_mask_match_when_local_copper_changed`); full physical geometric inspection is required.
6. **Site independence limit:** combining control states across disjoint sites (`RP1`, `RP2`, `RP3`) is valid only because those sites are spatially separated (`> 15 mm` apart on `ulx3s`), have disjoint net sets, and share zero copper items; it would be **invalid** across coupled or overlapping apertures/polygons sharing copper items.
