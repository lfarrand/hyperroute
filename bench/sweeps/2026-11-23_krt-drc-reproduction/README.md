# KRT corpus DRC reproduction and root-cause isolation (2026-11-23)

Reproduces, inventories and reduces to minimal KiCad cases every new DRC violation reported on
[bench/corpus/krt](../../corpus/krt/README.md) (`esp_prog`, `watchy` and `ulx3s`) under HyperRoute
default settings. Covers proposed roadmap steps 08 (reproduce KRT DRC identities across original,
stripped, routed and re-imported geometry) and 13 (isolate shorts on `esp_prog` and `watchy`).

**No routing or harness fixes are included here.** No PC timing claim is made here; wall times
remain the responsibility of the KRT PC baseline record.

## Verdict

All **32** new DRC violations across the three boards (`esp_prog` 6, `watchy` 6, `ulx3s` 20)
fall into three groups of physical constraints missing from the routing input at `9557422`.

1. **`fp_copper_polygon_touching_pad_omitted` (15/32: `esp_prog` 4, `watchy` 6, `ulx3s` 5).**
   KiCad's `ExportSpecctraDSN` omits footprint copper polygons (`fp_poly` on `F.Cu`/`B.Cu`), and
   `tools/kicad_roundtrip.py:add_graphic_keepouts()` explicitly skips any footprint graphic whose
   bounding box intersects a pad of its own footprint. Every copper short on `esp_prog` (`U2`) and
   `watchy` (`AE1`), plus 5 violations on `ulx3s` (`RP1`–`RP3`), is caused by this omission.
   - **Shared fault between `esp_prog` and `watchy`:** Yes. The same `add_graphic_keepouts()`
     pad-intersection skip causes 4 of 6 new violations on `esp_prog` and all 6 of 6 on `watchy`
     (on `watchy` `AE1`, 10 of 12 antenna `fp_poly` segments do not touch a pad, were emitted as
     `kr_tmp_keepout`, and had 0 violations; the exact 2 leg polygons touching Pads 1 and 2 were
     skipped and account for all 6 violations).
   - **Two distinct geometric sub-cases:**
     - *Case 1a (avoidable crossing):* tracks or vias passing across or near the omitted polygon
       outside the footprint's own pad (e.g., `esp_prog` `U2` via/tracks at `(134.8, 97.8)` and
       `(135.0, 97.6)`; `watchy` `GND` tracks at `(89.1, 78.8203)`, `(90.2, 79.9203)`,
       `(90.5, 80.2203)`; `ulx3s` `RP1`–`RP3` tracks). Exporting the non-pad polygon area as a
       keepout can prevent these.
     - *Case 1b (unavoidable pad-enclosed `<no net>` polygon):* on `esp_prog` `U2` Pad 2 and
       `watchy` `AE1` Pads 1 and 2, the pad itself lies wholly inside a `<no net>` `F.Cu`
       `fp_poly` (`U2` already fails KiCad DRC before routing with 1 `clearance (0.0000 mm)`
       between Pad 2 and `977551d5`; `AE1` already fails before routing on both pads). Any `F.Cu`
       track or via-in-pad connecting to that pad physically touches the `<no net>` polygon and
       triggers a KiCad `shorting_items` or `clearance (0.0000 mm)` error regardless of routing.
       Keepouts alone cannot clear Case 1b without a footprint or DRC/scoring change.
2. **`per_pad_local_clearance_dropped_by_dsn` (8/32: `esp_prog` 2, `ulx3s` 6).**
   KiCad's `ExportSpecctraDSN` does not export per-pad local `(clearance X)` overrides from
   `.kicad_pcb` (`esp_prog` `Ref*` `Pad Fid1` `(clearance 1.016)`, `ulx3s` `BAT1` `Pad 1`
   `(clearance 0.7)`). Neither board has a `.kicad_pro` or `.kicad_dru` file, and the exported
   DSNs contain only `(clearance 200)` and `(clearance 50 (type smd_smd))`. HyperRoute respects the
   200 µm DSN clearance (actual routed clearances are 0.3000–0.5800 mm copper and 0.5053–0.5300 mm
   hole), so KiCad flags `clearance` and `hole_clearance` against the omitted local pad rule.
3. **`fp_mask_opening_touching_pad_omitted` (9/32: `ulx3s` 9).**
   `ulx3s` jumpers `RP1`, `RP2`, `RP3` each carry a `1.2 mm` `B.Mask` `fp_line` spanning Pads 1
   and 2. KiCad's DSN export omits mask graphics and `add_graphic_keepouts()` skips them because
   they intersect the pads. When routed `B.Cu` copper enters the shared mask opening, KiCad flags
   `solder_mask_bridge`.

## Provenance and retained evidence

All raw numbers, SHA-256 digests, violation lists and fixture outputs are stored in
[evidence.json](evidence.json).

| Source | Commit | KiCad | Retained files | Notes |
|---|---|---|---|---|
| Corpus (`bench/corpus/krt`) | `61565f3` | — | Unmodified `.kicad_pcb` inputs | `esp_prog`, `watchy`, `ulx3s` have no `.kicad_pro` or `.kicad_dru` |
| Historical first look | `94b14aa` | 10.0.8 | [results.json](../2026-11-23_krt-boards-first-look/results.json) | Cloud screen (`--time-limit-s 170`; `ulx3s` hit limit at 259/827). No `.kicad_pcb`/`.dsn`/`.ses`/`.drc.json` retained |
| CI benchmark PR #83 | `7d3f5ab` | 10.0.8 | Run `45143482009`, artifact `14804095573` | Retains `rows-krt-boards-hyperroute.json`, `*.unrouted.drc.json`, `*.routed.drc.json`, `*.route.json` (no `.kicad_pcb`/`.dsn`/`.ses`) |
| CI benchmark at `main` commit | `5e1bcc7` | 10.0.8 | Run `45206927500`, artifact `14834149410` | Same retained file set as PR #83; all 21 processes finished within the cap |
| Sole Windows PC baseline | `9557422` | 10.0.8 | Read-only `D:\hr-krt-9557422-2026-11-23\boards\` | Clang 23.1.6, Ryzen 9 9950X3D2; retains stripped `.kicad_pcb`, `.dsn`, `.ses`, `.routed.kicad_pcb`, `.route.json` and DRC JSONs |

All replay runs (original-board DRC, `.ses` re-imports, repeated DRC runs and synthetic fixture
checks) were written into an isolated scratch folder; the PC baseline folder was read-only.

## Step 08: original vs stripped vs routed inventory and re-import stability

### Original vs stripped vs routed (matched settings, KiCad 10.0.8)

All three corpus `.kicad_pcb` files already contain zero routed copper segments, zero vias and
zero copper pours (`watchy` has 5 keepout zones, `ulx3s` has 32 keepout zones). Stripping and
adding `kr_tmp_keepout` zones in `prepare()` produces **zero** DRC differences against the
original board on all three boards (100% exact UUID and geometry match):

| Board | Routed (KiCad) | Expansions | Original DRC | Stripped DRC | Routed DRC | New (UUID = Geom) | Root-cause split |
|---|---:|---:|---:|---:|---:|---:|---|
| `esp_prog` | 46/46 | 1,011,145 | 1 | 1 | 7 | 6 | 4 polygon, 2 pad clearance |
| `watchy` | 159/192 | 12,496,711 | 219 | 219 | 225 | 6 | 6 polygon |
| `ulx3s` | 609/827 | 517,951,907 | 283 | 283 | 303 | 20 | 5 polygon, 6 pad clearance, 9 mask bridge |

### Why `shorting_items` vs `clearance` splits vary across runs

Earlier screens and CI runs reported different `shorting_items` vs `clearance` splits on the same
routed counts and expansion counts:

| Board | First look `94b14aa` | CI PR #83 `7d3f5ab` | CI `main` `5e1bcc7` | PC baseline `9557422` | Geometry delta across CI #83 / CI `main` / PC |
|---|---|---|---|---|---|
| `esp_prog` | 4 clr, 2 short | 5 clr, 1 short | 5 clr, 1 short | 4 clr, 2 short | **0/6** (all 6 match; 1 zero-contact type flip, 5 UUID-only) |
| `watchy` | 3 clr, 3 short | 5 clr, 1 short | 4 clr, 2 short | 4 clr, 2 short | **0/6** (all 6 match; 3 zero-contact type flips CI #83→`main`, 6 UUID-only `main`→PC) |
| `ulx3s` (non-mask-bridge) | 5 clr, 1 hole *(170 s cap)* | 8 clr, 2 hole, 1 short | 8 clr, 2 hole, 1 short | 8 clr, 2 hole, 1 short | **0/11** (all 11 match; UUID-only differences) |
| `ulx3s` (`solder_mask_bridge`) | 6 *(170 s cap)* | 9 | 9 | 9 | 0 (CI #83→`main`), 3 (`main`→PC, representative segment flip on `RP3` `8e50c73c`) |

Replaying the saved PC baseline geometry directly in KiCad 10.0.8 explains both effects:

1. **UUID-dependent `shorting_items` ↔ `clearance (0.0000 mm)` flip on re-import.**
   - Repeating `kicad-cli pcb drc` three times on the **exact same saved `.routed.kicad_pcb`**
     returned identical UUIDs, types and counts on `esp_prog` (3/3: 4 clearance, 2 shorting) and
     `watchy` (3/3: 4 clearance, 2 shorting).
   - Re-importing the **exact same saved `.ses`** into the **exact same saved stripped
     `.kicad_pcb`** assigns fresh random UUIDs to every imported track and via (`0/6` exact UUID
     matches on `esp_prog` and `watchy`, `0/11` on `ulx3s` non-mask-bridge) while preserving exact
     geometry (`0` geometry deltas on `esp_prog`, `watchy` and all 11 non-mask-bridge `ulx3s`
     items). On `watchy`, that fresh UUID assignment alone flipped **2** zero-contact polygon pairs
     between `shorting_items` and `clearance (actual 0.0000 mm)`; on `ulx3s`, it flipped **1**
     polygon pair between `shorting_items` and `clearance (0.0000 mm)`.
   - The `shorting_items` vs `clearance` split across runs is therefore a KiCad 10.0.8 DRC
     classification artifact driven by track/via UUIDs on zero-clearance touches, not a routing
     change.
2. **`ulx3s` `solder_mask_bridge` representative-segment sensitivity.**
   - Between CI `5e1bcc7` and PC `9557422`, the only 3 geometric differences across all 32
     violations are 3 `solder_mask_bridge` records on `RP3` (`8e50c73c`), where KiCad paired the
     mask opening with `/power/P3V3` segment `(149.8797, 76.4)` in CI vs `(150.0797, 77.8)` on PC
     (two connected segments of the same routed net inside the same mask aperture). Re-importing
     the saved `ulx3s.ses` produced a 1-item `solder_mask_bridge` flip while all 11 copper/hole
     violations matched 11/11.

## Step 13: culprit geometry and fault ownership

| Cause | Boards & count | Culprit footprint / item | Stage where fault enters |
|---|---|---|---|
| `fp_copper_polygon_touching_pad_omitted` (Case 1a crossing) | `esp_prog` 3 (`U2`), `watchy` 3 (`AE1`), `ulx3s` 5 (`RP1`–`RP3`) | `<no net>` copper `fp_poly` touching a pad of its own footprint | **DSN export / harness:** KiCad `ExportSpecctraDSN` omits `fp_poly`; `tools/kicad_roundtrip.py:add_graphic_keepouts()` skips graphics whose bbox intersects a pad of the same footprint |
| `fp_copper_polygon_touching_pad_omitted` (Case 1b pad-enclosed) | `esp_prog` 1 (`U2` Pad 2 via `(133.4, 97.0)`), `watchy` 3 (`AE1` Pad 1 `(88.5, 79.6203)` and Pad 2 `(90.4, 79.7203)` / `(90.4, 79.6203)`) | Footprint pad wholly enclosed by a `<no net>` `fp_poly` | **Footprint geometry + DRC/scoring:** already fails KiCad DRC before routing; any `F.Cu` copper connecting to the pad hits the `<no net>` polygon |
| `per_pad_local_clearance_dropped_by_dsn` | `esp_prog` 2 (`Ref*` `Fid1`, `1.016 mm`), `ulx3s` 6 (`BAT1` `Pad 1`, `0.700 mm`) | Pad-level `(clearance X)` in `.kicad_pcb` | **DSN export / harness:** KiCad `ExportSpecctraDSN` drops per-pad local clearances; `project_rules()` reads only `.kicad_pro`/`.kicad_dru` (neither exists) |
| `fp_mask_opening_touching_pad_omitted` | `ulx3s` 9 (`RP1`–`RP3`, `1.2 mm` `B.Mask` `fp_line`) | Mask opening spanning Pads 1 and 2 of jumper footprint | **DSN export / harness + footprint geometry:** omitted by DSN export and skipped by `add_graphic_keepouts()` |

The reduced cases reproduce these KiCad violations with hand-placed copper. The DRC evidence
identifies the missing constraints. A router or verifier change would need its own qualification.

## Minimal synthetic fixtures and live KiCad verification

Clean-room synthetic boards under [fixtures/](fixtures/) reproduce every independent cause in
KiCad 10.0.8 without modifying `bench/corpus/krt/`:

| Fixture | Cause isolated | `prepare()` `kr_tmp_keepout` | DSN check | Unrouted DRC | Routed DRC | New DRC in KiCad 10.0.8 |
|---|---|---:|---|---:|---:|---|
| [case1a_fp_copper_poly_crossing.kicad_pcb](fixtures/case1a_fp_copper_poly_crossing.kicad_pcb) (+ `.routed.kicad_pcb`, `.ses`) | Cause 1a: avoidable crossing over omitted pad-touching `fp_poly` + double `.ses` re-import UUID check | 0 | `dsn_has_keepout=false` | 2 | 4 | 2× `shorting_items` (double re-import: 0 geom delta, 0/2 exact UUID match) |
| [case1b_pad_enclosed_fp_copper_poly.kicad_pcb](fixtures/case1b_pad_enclosed_fp_copper_poly.kicad_pcb) (+ `.routed.kicad_pcb`) | Cause 1b: unavoidable short when connecting to a pad enclosed by a `<no net>` `fp_poly` | 0 | `dsn_has_keepout=false` | 2 | 3 | 1× `shorting_items` |
| [case2_per_pad_local_clearance.kicad_pcb](fixtures/case2_per_pad_local_clearance.kicad_pcb) (+ `.routed.kicad_pcb`) | Cause 2: local pad `(clearance 1.016)` dropped by DSN export | 0 | `dsn_has_clearance_1016=false`, `project_rules=[]` | 0 | 3 | 2× `clearance`, 1× `hole_clearance` |
| [case3_fp_mask_opening_touching_pad.kicad_pcb](fixtures/case3_fp_mask_opening_touching_pad.kicad_pcb) (+ `.routed.kicad_pcb`) | Cause 3: pad-touching `B.Mask` `fp_line` omitted from DSN / keepouts | 0 | `dsn_has_keepout=false` | 1 | 2 | 2× `solder_mask_bridge` |

### How to run

```sh
# Unit + stored-evidence checks (no KiCad needed; registered in ctest as python_krt_drc_reproduction)
python3 -m unittest -v tests/python/test_krt_drc_reproduction.py

# Require live KiCad 10 verification of all 4 reduced fixtures (use KiCad's python on Windows)
KR_REQUIRE_LIVE=1 python3 -m unittest -v tests/python/test_krt_drc_reproduction.py

# Direct CLI checks
python3 bench/sweeps/2026-11-23_krt-drc-reproduction/reproduce.py verify-fixtures
python3 bench/sweeps/2026-11-23_krt-drc-reproduction/reproduce.py compare \
    --original orig.drc.json --unrouted unrouted.drc.json --routed routed.drc.json
python3 bench/sweeps/2026-11-23_krt-drc-reproduction/reproduce.py diff-runs \
    --base-a a.unrouted.drc.json --run-a a.routed.drc.json \
    --base-b b.unrouted.drc.json --run-b b.routed.drc.json
```

## Not done

- No fixes to `tools/kicad_roundtrip.py`, `src/` or `bench/corpus/krt/` (deferred to the follow-up
  fix step once the policy for Case 1b pad-enclosed `<no net>` footprint polygons is chosen).
- No PC timing runs or benchmark records; this sweep records functional DRC evidence only.
