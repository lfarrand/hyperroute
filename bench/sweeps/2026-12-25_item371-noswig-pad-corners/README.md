# Item 371. Pad corners, `smd_smd` clearance and mask openings in the SWIG-free DSN

The base commit is `6bd19235`. All runs used Ubuntu in WSL2 with KiCad 10.0.9 (`pcbnew` 10.0.9 and `kicad-cli` 10.0.9) and the clean `6bd19235` `hyperroute` binary. The PC was in use. This record checks counts, geometry and KiCad DRC only and makes no timing claims. Full data is in [results.json](results.json).

## KiCad 10.0.9 polygon rules found by black-box probing

1. **Round-rectangle corners (`roundrect` and chamfered corners).**
   - Full-circle segment count: `N = max(16, round(pi / acos(1 - max_error / r)))`, where `max_error` comes from `.kicad_pro` `board.design_settings.rules.max_error` (default `5,000 nm`, and `5,000 nm` when `<= 0`).
   - Circumscribed radius: `R = r / cos(pi / N)` (vertices sit outside the arc).
   - Each rounded corner puts `m = (N - 1) // 4` interior vertices symmetrically around the 45-degree corner bisector with angular step `2 * pi / N`, and clips the chords from `(+-R, 0)` and `(0, +-R)` against the pad edges `x = +-w/2` and `y = +-h/2`.
   - Chamfered corners emit two straight chamfer vertices per corner and remove duplicate adjacent points (for example, `chamfer_ratio = 0.5` on all four corners produces a 6-vertex hexagon).
2. **Circle and oval polygons (`TransformShapeToPolygon` outside error).**
   - Full-circle segment count rounds `N` up to a multiple of 8: `N_8 = ((N + 7) // 8) * 8`.
   - Circumscribed radius is `R = r / cos(pi / N_8)` (`r` when inscribed), with first angle `pi / N_8` (half a step off the axis) so flat sides are tangent at 0, 90, 180 and 270 degrees and the bounding box is exact.
   - An oval splits the same `N_8`-gon into two semicircles of `N_8 / 2` vertices at the two end centres. In DSN padstacks, circles stay `(circle ...)` and ovals stay `(path ...)`.
3. **`smd_smd` clearance.** KiCad 10.0.9 writes `(clearance <default_clearance / 4> (type smd_smd))` in `(structure (rule ...))`, including `0` when the default clearance is `0`.
4. **Mask openings and stroked graphics.**
   - Unfilled circles (`gr_circle` / `fp_circle`) emit one solid disk when `rad <= stroke / 2`, or one fractured annulus polygon (outer circumscribed ring joined to an inner inscribed ring) when `rad > stroke / 2`. On `glasgow_revC`, `U1` mask keepouts drop from 462 to 37, matching KiCad 10.0.9.
   - Filled convex polygons and rectangles with nonzero stroke inflate into one circumscribed polygon instead of a fill plus edge capsules. On `ulx3s`, footprint `B.Cu` keepouts drop from 46 to 22, matching KiCad 10.0.9.
   - Mask graphics (`gr_*`, `fp_*`, `gr_text_box`, excluding `gr_text`, `fp_text`, `property`) use the board solder-mask expansion (`solder_mask_clearance` / `pad_to_mask_clearance`). On `ulx3s`, this removes all 8 new `solder_mask_bridge` DRC violations.

## Summary across all 29 benchmark boards

- **Geometric DSN parity (`tools/dsn_compare.py`, `pcbnew` vs `--no-swig`):**
  - Geometrically equal boards: `0/29` before -> `18/29` after.
  - Maximum non-custom pad edge difference across all 29 boards: `5.9751 um` before -> `0.0071 um` after (zero vertex-count mismatches on all 29 boards).
  - Layer stack, `smd_smd` and default structure rules, net classes, net pins and `HR_PAD_V1` constant counts match on all `29/29` boards.
  - Remaining differences on `11/29` boards come from two non-pad graphic sources:
    - **8 boards** (`interf_u`, `pic_programmer`, `StickHub`, `complex_hierarchy`, `kit-dev-coldfire-xilinx_5213`, `video`, `flat_hierarchy`, `sonde_u`): board or footprint stroke-font text (`gr_text` / `fp_text`) on copper or mask layers. KiCad expands vector glyphs into individual stroke polygons; `kicad_noswig` emits one conservative bounding box without KiCad font data.
    - **3 boards** (`esp_prog`, `orangecrab_ext_pll`, `watchy`): non-convex filled `fp_poly` shapes with nonzero stroke (`10` to `200 um`). KiCad merges fill and stroke into one polygon; `kicad_noswig` emits the fill plus edge capsules (`union_bbox_diff_um <= 5.0 um`).
- **Routing and KiCad 10.0.9 DRC (`--no-swig` before vs after):**
  - 8 KiCad demos: `2,796/2,835` -> `2,805/2,835` (`+9` on `video`, matching the `2,805/2,835` `pcbnew` benchmark count).
  - 21 KRT boards: `3,951/4,688` -> `3,931/4,688` (`-20`, including `-22` on `ulx3s` as its 8 illegal `solder_mask_bridge` routes are blocked, `+14` on `orangecrab_ext_pll`).
  - Total (29 boards): `6,747/7,523` -> `6,736/7,523` (`-11`).
  - New KiCad 10.0.9 DRC violations: `8` before (`ulx3s`) -> **`0` after across all 29 boards**.
  - Sessions changed: `16/29`.

## `glasgow_revC` parity investigation

On `6bd19235`, `glasgow_revC` has `879` router connections (`811` KiCad connections).
- `pcbnew` DSN: `807/879` router (`739/811` KiCad), `229,017,623` expansions, `0` new DRC.
- `--no-swig` DSN after Item 371: `806/879` router (`738/811` KiCad), `219,306,475` expansions, `0` new DRC.
- Geometric DSN check: `equal = True`, `1,137/1,137` pins matched, `55/55` keepouts matched (`37` `U1` mask keepouts + `18` hole/rule-area keepouts), max pad edge difference `0.0071 um`.

Controlled section-swap runs on `glasgow_revC` isolated the 1-connection difference to a 1 nm truncation artifact in KiCad 10.0.9's own polygon builder:
- Swapping our `(structure ...)` (37 mask keepouts and `smd_smd`) into `pcbnew`'s DSN gave `807/879` (`229,017,623` expansions, identical to `pcbnew`).
- Swapping our `(parser ...)` into `pcbnew`'s DSN gave `807/879` (`229,017,623` expansions, identical to `pcbnew`).
- On 13 of 26 `RoundRect` padstacks in `glasgow_revC`, KiCad 10.0.9's Clipper intersection snaps the outgoing corner vertex `p_end` `1 nm` inside the true pad edge (`349.999 um` instead of `350.000 um`), while the symmetric incoming vertex `p_start` stays on the true edge (`-300.000 um`).
- Restoring those 13 `p_end` vertices by `+1 nm` inside `pcbnew`'s own DSN (leaving every other byte unchanged) gave `806/879` and `219,282,715` expansions — the exact same routed count and expansion count as our SWIG-free DSN formatted with `%.6g` (`806/879`, `219,282,715` expansions).

HyperRoute does not replicate KiCad's 1 nm asymmetric pad shrinkage. The 1-connection difference on `glasgow_revC` (`738/811` vs `739/811`) is recorded here for review before any baseline update.

## Per-board table

| Board | Suite | Pad edge before (um) | Pad edge after (um) | Keepouts (sw/ns) before -> after | DSN equal | `--no-swig` before (new DRC) | `--no-swig` after (new DRC) | Delta | Session changed |
|---|---|---:|---:|---|---|---:|---:|---:|---|
| `ecc83-pp` | demos | 0.0000 | 0.0000 | 0/0 -> 0/0 | yes | 20/20 (0) | 20/20 (0) | +0 | no |
| `interf_u` | demos | 0.0000 | 0.0000 | 24/6 -> 24/6 | no | 198/200 (0) | 198/200 (0) | +0 | no |
| `pic_programmer` | demos | 5.9751 | 0.0049 | 163/33 -> 163/33 | no | 125/125 (0) | 125/125 (0) | +0 | no |
| `StickHub` | demos | 4.8899 | 0.0040 | 28/28 -> 28/28 | no | 222/226 (0) | 222/226 (0) | +0 | yes |
| `multichannel_mixer-unrouted` | demos | 5.0954 | 0.0051 | 0/0 -> 0/0 | yes | 160/160 (0) | 160/160 (0) | +0 | yes |
| `complex_hierarchy` | demos | 5.0615 | 0.0059 | 42/2 -> 42/2 | no | 112/112 (0) | 112/112 (0) | +0 | no |
| `kit-dev-coldfire-xilinx_5213` | demos | 4.5988 | 0.0064 | 41/5 -> 41/5 | no | 534/534 (0) | 534/534 (0) | +0 | yes |
| `video` | demos | 4.5988 | 0.0049 | 5/1 -> 5/1 | no | 1425/1458 (0) | 1434/1458 (0) | +9 | yes |
| `cap_chain` | krt | 2.5753 | 0.0014 | 0/0 -> 0/0 | yes | 4/4 (0) | 4/4 (0) | +0 | no |
| `esp_prog` | krt | 0.0000 | 0.0000 | 6/22 -> 6/22 | no | 45/46 (0) | 45/46 (0) | +0 | no |
| `fb_t2q_fresh` | krt | 2.5753 | 0.0014 | 0/0 -> 0/0 | yes | 118/139 (0) | 115/139 (0) | -3 | yes |
| `fb_t2q_human` | krt | 2.5753 | 0.0014 | 0/0 -> 0/0 | yes | 119/139 (0) | 118/139 (0) | -1 | yes |
| `fb_t2q_pairs` | krt | 2.5753 | 0.0014 | 0/0 -> 0/0 | yes | 118/139 (0) | 115/139 (0) | -3 | yes |
| `fb_t2q_pairs2` | krt | 2.5753 | 0.0014 | 0/0 -> 0/0 | yes | 120/139 (0) | 118/139 (0) | -2 | yes |
| `flat_hierarchy` | krt | 2.3901 | 0.0006 | 161/31 -> 161/31 | no | 127/127 (0) | 127/127 (0) | +0 | no |
| `glasgow_revC` | krt | 5.2769 | 0.0071 | 55/480 -> 55/55 | yes | 739/811 (0) | 738/811 (0) | -1 | yes |
| `haasoscope_pro_max_test` | krt | 2.4819 | 0.0010 | 0/0 -> 0/0 | yes | 336/544 (0) | 336/544 (0) | +0 | yes |
| `lvds_converter_dualclk` | krt | 4.5969 | 0.0002 | 0/0 -> 0/0 | yes | 54/54 (0) | 54/54 (0) | +0 | no |
| `orangecrab_ext_pll` | krt | 5.0967 | 0.0049 | 20/1366 -> 20/1366 | no | 541/735 (0) | 555/735 (0) | +14 | yes |
| `qfn_csi_underpad_diff` | krt | 1.2237 | 0.0018 | 0/0 -> 0/0 | yes | 4/4 (0) | 4/4 (0) | +0 | no |
| `qfn_diffpair_escape` | krt | 1.2237 | 0.0018 | 0/0 -> 0/0 | yes | 1/1 (0) | 1/1 (0) | +0 | no |
| `qfn_interior_pads` | krt | 1.2237 | 0.0018 | 0/0 -> 0/0 | yes | 3/3 (0) | 3/3 (0) | +0 | no |
| `qfn_underpad_coupling` | krt | 1.2237 | 0.0018 | 0/0 -> 0/0 | yes | 0/0 (0) | 0/0 (0) | +0 | no |
| `rp2350_fpga_eensy_prePlane` | krt | 4.5969 | 0.0018 | 32/32 -> 32/32 | yes | 186/227 (0) | 185/227 (0) | -1 | yes |
| `sonde_u` | krt | 0.0010 | 0.0010 | 61/8 -> 61/8 | no | 66/66 (0) | 66/66 (0) | +0 | no |
| `splitflap_driver` | krt | 4.5988 | 0.0049 | 4/4 -> 4/4 | yes | 201/201 (0) | 201/201 (0) | +0 | yes |
| `tigard` | krt | 5.2769 | 0.0039 | 25/25 -> 25/25 | yes | 290/290 (0) | 289/290 (0) | -1 | yes |
| `ulx3s` | krt | 5.1606 | 0.0038 | 22/46 -> 22/22 | yes | 701/827 (8) | 679/827 (0) | -22 | yes |
| `watchy` | krt | 4.1366 | 0.0014 | 126/86 -> 126/174 | no | 178/192 (0) | 178/192 (0) | +0 | yes |
